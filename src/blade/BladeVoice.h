#pragma once
// The energy blade's hum, made as it plays (docs/BLADE.md "Sound and feel"). There is no loop, so there is no seam:
// the oscillators run on for as long as the blade is lit. Every number that comes in changes smoothly on its way to
// the samples, so a value a hundred times a second leaves no steps in the sound.
//
//   the hum    two voices a hair apart (they beat), a fifth and an octave over them, driven; about 62 Hz at rest,
//              110 in a full swing; a headset's speakers play its overtones
//   the swing  the hum opens and swells, and a band of noise tears over it, higher and louder with the speed
//   the bend   the whole of it bends as the beam comes past the head (sound/Place.h Bend)
//   the burn   while it cuts: a frying hiss and sparks
//   low energy the hum drops out for moments, more often the less there is
//
// The player's thread; no allocation. Pure: carry_sound_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "blade/BladeSynth.h"
#include "sound/Place.h"

namespace rv::blade {

// What the voice is to become, given each turn (BladeWatch.h).
struct HumTarget {
    bool alive = false;  // false: out within 30 ms, whatever the rest says
    float lit = 0;       // 0..1
    float swing = 0;     // 0..1
    float bend = 1;
    float dying = 0;     // 0: energy enough; ..1 none left
    float burn = 0;      // 0..1
    float hum = 1, whoosh = 1, cut = 1;  // the pilot's volumes
};

class BladeVoice {
public:
    static constexpr float kFadeSeconds = 0.030f;

    void Aim(const HumTarget& t, const sound::Ears& e) {
        to_ = t;
        ears_ = e;
        if (Quiet()) {  // from nothing: as it is, no glide from the last time's values
            lit_.Set(0);
            swing_.Set(t.swing);
            bend_.Set(t.bend);
            burn_.Set(0);
            hum_.Set(t.hum);
            for (int i = 0; i < 2; ++i) now_.gain[i] = e.gain[i], now_.late[i] = e.late[i];
        }
    }

    // Nothing to hear, and nothing to come.
    bool Quiet() const { return alive_ <= 0 || (to_.lit <= 0 && lit_.v < 1e-4 && burn_.v < 1e-4); }
    bool Busy() const { return !Quiet() || (to_.alive && (to_.lit > 0 || to_.burn > 0)); }
    void Silence() {
        alive_ = 0;
        to_ = {};
        lit_.Set(0);
        burn_.Set(0);
        std::fill(late_, late_ + kLate, 0.0f);
    }

    // `frames` stereo frames added to `out`.
    void Render(float* out, int frames) {
        if (!Busy()) return;
        const Tables& w = Waves();
        const bool on = to_.alive;
        const double kFast = synth::LowPass::Coefficient(22.0), kGate = synth::LowPass::Coefficient(70.0),
                     kSlow = synth::LowPass::Coefficient(9.0), kSway = synth::LowPass::Coefficient(1.5),
                     kDc = synth::LowPass::Coefficient(12.0);
        for (int i = 0; i < frames; ++i) {
            alive_ = std::clamp(alive_ + (on ? 1.0f : -1.0f) / (kFadeSeconds * synth::kRate), 0.0f, 1.0f);
            const double lit = lit_.Step(to_.lit, kFast);
            // Up at once, down a little slower: a swing's sound outlives it.
            const double swing = swing_.Step(to_.swing, to_.swing > swing_.v ? kFast : kSlow);
            const double bend = bend_.Step(to_.bend, kFast);
            const double burn = burn_.Step(to_.burn, kFast);
            const double hum = hum_.Step(to_.hum, kFast), whoosh = whoosh_.Step(to_.whoosh, kFast), cut = cut_.Step(to_.cut, kFast);
            const double gate = gate_.Step(Gate(), kGate);

            // The pitch: climbs with the beam, with the swing; sags as the energy goes.
            if (--drift_ < 0) {
                drift_ = 2400;
                wander_ = noise_.Next();
            }
            const double sway = sway_.Step(wander_, kSway);
            const double hz = (40.0 + 22.0 * lit + 46.0 * std::pow(swing, 0.8)) * bend * (1.0 + 0.010 * sway) * (0.90 + 0.10 * gate);
            Turn(&a_, hz);
            Turn(&b_, hz * 1.0065 + 0.45);
            Turn(&c_, hz * 1.4985);
            Turn(&d_, hz * 2.006);
            const double open = std::min(1.0, 0.46 + 0.50 * swing + 0.20 * burn);
            double tone = w.At(a_, open) + 0.85 * w.At(b_, open) + 0.34 * w.At(c_, open) + 0.26 * w.At(d_, open);
            tone = std::tanh((1.1 + 1.3 * swing) * tone);

            // The air and the plasma torn: two bands of noise, cut up by the hum's own turns.
            const double n = noise_.Next();
            if ((i & 7) == 0) {
                const double f = (260.0 + 1500.0 * std::pow(swing, 1.3)) * bend;
                low_.Tune(f, 0.75);
                high_.Tune(std::min(9000.0, f * 2.9), 0.9);
                fry_.Tune(3800.0, 1.0);
            }
            const double teeth = 0.5 + 0.5 * std::cos(synth::kTwoPi * a_), teeth3 = teeth * teeth * teeth;
            const double air = low_.Band(n) + 0.45 * high_.Band(n);
            const double tear = air * (0.40 + 0.60 * teeth3);

            // The burn: a frying band, sparks in it.
            if (noise_.Next() > 1.0 - 2.0 * 110.0 / synth::kRate) spark_ = 1.0;
            spark_ *= 0.9930;
            const double fry = fry_.Band(noise_.Next()) * (0.30 + 0.25 * teeth3 + 1.6 * spark_);

            const double alive = alive_ * alive_ * (3.0 - 2.0 * alive_);
            const double loud = lit * (0.120 + 0.180 * swing);
            double y = hum * gate * loud * tone;
            y += hum * gate * lit * 0.040 * teeth3 * air;                      // it crackles a little, always
            y += whoosh * lit * 0.52 * std::pow(swing, 1.35) * tear;            // the swing
            y += cut * burn * (0.30 * fry + 0.05 * tone);
            y *= alive;
            y -= dc_.Step(y, kDc);

            late_[at_] = static_cast<float>(y);
            for (int ear = 0; ear < 2; ++ear) {
                now_.gain[ear] += (ears_.gain[ear] - now_.gain[ear]) * 0.003f;
                now_.late[ear] += (ears_.late[ear] - now_.late[ear]) * 0.003f;
                const float back = std::clamp(now_.late[ear], 0.0f, sound::kMostLate);
                const int whole = static_cast<int>(back);
                const float x = back - static_cast<float>(whole);
                const float p = late_[(at_ - whole) & (kLate - 1)], q = late_[(at_ - whole - 1) & (kLate - 1)];
                out[2 * i + ear] += (p + (q - p) * x) * now_.gain[ear];
            }
            at_ = (at_ + 1) & (kLate - 1);
            if (alive_ <= 0 && !on) {
                Silence();
                return;
            }
        }
    }

private:
    // A value on its way: two one-pole filters, so not even its slope jumps.
    struct Glide {
        double mid = 0, v = 0;
        void Set(double to) { mid = v = to; }
        double Step(double to, double k) {
            mid += (to - mid) * k;
            return v += (mid - v) * k;
        }
    };
    // A state-variable filter that may be tuned while it runs (Simper's trapezoidal form).
    struct Svf {
        double g = 0, a = 0, s1 = 0, s2 = 0;
        void Tune(double hz, double damping) {
            g = std::tan(0.5 * synth::kTwoPi * hz / synth::kRate);
            a = 1.0 / (1.0 + g * (g + damping));
        }
        double Band(double x) {
            const double v1 = a * (s1 + g * (x - s2)), v2 = s2 + g * v1;
            s1 = 2.0 * v1 - s1;
            s2 = 2.0 * v2 - s2;
            return v1;
        }
    };
    // One turn of the plasma's wave, closed and open: sums of whole overtones, so the last sample leads into the first.
    // Under 48 of them at 130 Hz: nothing folds back.
    struct Tables {
        static constexpr int kSize = 2048;
        float closed[kSize + 1], open[kSize + 1];
        Tables() {
            double top[2] = {1e-9, 1e-9};
            for (int pass = 0; pass < 2; ++pass) {
                for (int i = 0; i <= kSize; ++i) {
                    double dark = 0, bright = 0;
                    for (int h = 1; h <= 44; ++h) {
                        // The phases spread (Schroeder): full, without a spike in each turn.
                        const double s = std::sin(synth::kTwoPi * h * i / kSize + 1.3 * h * h / 44.0);
                        const double body = h >= 2 && h <= 7 ? 2.2 : 1.0;  // what small speakers do play
                        dark += body * std::pow(h, -1.35) * s;
                        bright += body * std::pow(h, -0.80) * s;
                    }
                    if (pass == 0) {
                        top[0] = std::max(top[0], std::fabs(dark));
                        top[1] = std::max(top[1], std::fabs(bright));
                    } else {
                        closed[i] = static_cast<float>(dark / top[0]);
                        open[i] = static_cast<float>(bright / top[1]);
                    }
                }
            }
        }
        double At(double phase, double mix) const {
            const double at = phase * kSize;
            const int k = static_cast<int>(at);
            const double x = at - k;
            return (closed[k] + (closed[k + 1] - closed[k]) * x) * (1.0 - mix) + (open[k] + (open[k + 1] - open[k]) * x) * mix;
        }
    };

public:
    static const Tables& Waves() {  // once, before it plays (BladeSound's MakeOne)
        static const Tables t;
        return t;
    }

private:
    static void Turn(double* phase, double hz) {
        *phase += hz / synth::kRate;
        if (*phase >= 1.0) *phase -= 1.0;
    }
    // Low energy: the hum lets go for 20 to 90 ms at a time, up to nearly half of the time.
    double Gate() {
        if (!(to_.dying > 0)) {
            holding_ = 0;
            closed_ = false;
            return 1.0;
        }
        if (--holding_ < 0) {
            closed_ = !closed_;
            const double r = 0.5 + 0.5 * noise_.Next();
            const double seconds = closed_ ? 0.020 + 0.070 * r * (0.4 + 0.6 * to_.dying) : 0.05 + (0.55 - 0.45 * to_.dying) * r;
            holding_ = static_cast<int>(seconds * synth::kRate);
        }
        return closed_ ? 0.12 : 1.0;
    }

    static constexpr int kLate = 64;
    HumTarget to_;
    sound::Ears ears_, now_;
    float alive_ = 0;
    Glide lit_, swing_, bend_{1, 1}, burn_, hum_{1, 1}, whoosh_{1, 1}, cut_{1, 1}, gate_{1, 1}, sway_;
    double a_ = 0, b_ = 0.31, c_ = 0.62, d_ = 0.17;
    double wander_ = 0, spark_ = 0;
    Svf low_, high_, fry_;
    synth::LowPass dc_;
    synth::Noise noise_;
    int drift_ = 0, holding_ = 0;
    bool closed_ = false;
    float late_[kLate] = {};
    int at_ = 0;
};

}  // namespace rv::blade
