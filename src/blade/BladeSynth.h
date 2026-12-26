#pragma once
// The energy blade's sounds, made by arithmetic (sound/Synth.h): no recording, nothing of the game's. Plasma nine
// metres long: electric, deep, hissing. The hum is not here: it is made as it plays (blade/BladeVoice.h).
//
//   Ignite    a hard electric crack, then a roar that climbs with the beam and leaves the hum behind
//   Swing     over the hum's own swell: the air torn open
//   Stab      the same air, driven through one hole: short, climbing, a crack at its end
//   Hit       a huge hissing cut: the thump, the plasma's tear, sparks raining off
//   Out       the roar falls, a fizz over it
//   Refused   no energy: a dry click
//
// Mono float at 48 kHz, the peak PeakOf, silent at both ends. Pure: carry_sound_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "sound/Mixer.h"
#include "sound/Synth.h"

namespace rv::blade::synth {

using namespace rv::sound::synth;

enum class Cue : int { Ignite, Swing, Hit, Out, Refused, Stab, Count };
inline constexpr int kCues = static_cast<int>(Cue::Count);
inline constexpr int kTakes = 3;

inline const char* Name(Cue c) {
    static constexpr const char* kNames[kCues] = {"ignite", "swing", "hit", "out", "refused", "stab"};
    return c < Cue::Count ? kNames[static_cast<int>(c)] : "none";
}
inline float PeakOf(Cue c) {
    static constexpr float kPeaks[kCues] = {0.62f, 0.30f, 0.68f, 0.38f, 0.26f, 0.36f};
    return kPeaks[static_cast<int>(c)];
}

// Electricity through air: bursts of noise, each a few thousandths of a second, with a falling shriek in it.
inline void Arc(Canvas* c, double at, double seconds, double hz, double gain) {
    LowPass low;
    const double a = LowPass::Coefficient(900.0), start = hz * c->Vary(0.15);
    double phase = 0;
    c->Paint(at, at + 7.0 * seconds, [&, c](double t, double) {
        const double n = c->Random(), bright = n - low.Step(n, a);
        const double fall = std::exp(-t / seconds), rise = std::min(1.0, t / 0.0002);
        phase += kTwoPi * (300.0 + start * std::exp(-t / (0.4 * seconds))) / kRate;
        return gain * rise * fall * (0.75 * bright + 0.45 * std::sin(phase));
    });
}

// Sparks: `count` of them from `from` on, most of them early, each a tick of a few thousandths.
inline void Sparks(Canvas* c, double from, double over, int count, double gain) {
    for (int i = 0; i < count; ++i) {
        const double x = 0.5 + 0.5 * c->Random();
        const double at = from + over * x * x, hz = 2600.0 + 5200.0 * (0.5 + 0.5 * c->Random());
        const double tau = 0.0018 + 0.004 * (0.5 + 0.5 * c->Random()), loud = gain * (0.35 + 0.65 * std::fabs(c->Random())) * (1.0 - 0.7 * x);
        BandPass band;
        c->Paint(at, at + 7.0 * tau, [&, c](double t, double) {
            return 2.4 * loud * std::min(1.0, t / 0.0002) * std::exp(-t / tau) * band.Step(c->Random(), hz, 0.45);
        });
    }
}

// The plasma's own voice: two sawtooths a little apart, driven. `hz(t)`, `level(t)`.
template <class Hz, class Level>
void Plasma(Canvas* c, double from, double to, const Hz& hzAt, const Level& levelAt, double drive, double gain) {
    double p = 0, q = 0.7;
    c->Paint(from, to, [&](double t, double x) {
        const double hz = hzAt(t);
        double y = 0;
        for (int h = 1; h <= 14; ++h) {
            const double k = 1.0 / std::pow(h, 0.85);
            y += k * (std::sin(p * h) + 0.8 * std::sin(q * h));
        }
        p += kTwoPi * hz / kRate;
        q += kTwoPi * (hz * 1.013 + 0.9) / kRate;
        return gain * levelAt(t) * std::tanh(drive * y * 0.4) * Canvas::Ease((1.0 - x) / 0.1);
    });
}

// Air and plasma torn: noise in a band that moves, cut up at `rough` Hz.
template <class Hz, class Level>
void Tear(Canvas* c, double from, double to, const Hz& hzAt, const Level& levelAt, double rough, double gain) {
    BandPass low, high;
    double phase = 0;
    c->Paint(from, to, [&, c](double t, double x) {
        const double hz = hzAt(x), n = c->Random();
        const double cut = 0.5 + 0.5 * std::sin(phase + 0.8 * std::sin(0.37 * phase));
        phase += kTwoPi * rough / kRate;
        const double y = low.Step(n, hz, 0.55) + 0.5 * high.Step(n, std::min(hz * 2.7, 9000.0), 0.8);
        return 1.8 * gain * levelAt(t) * (0.45 + 0.55 * cut * cut) * y;
    });
}

inline sound::Pcm Render(Cue cue, int take) {
    const uint32_t seed = 7001u + static_cast<uint32_t>(cue) * 16u + static_cast<uint32_t>(take);
    const auto ease = [](double x) { return Canvas::Ease(x); };
    switch (cue) {
        case Cue::Ignite: {
            Canvas c(1.30, 1.0, 1.0, seed);
            Arc(&c, 0.0, 0.0060, 7000, 1.70);
            Arc(&c, 0.011 * c.Vary(0.2), 0.0040, 5200, 1.10);
            Arc(&c, 0.026 * c.Vary(0.2), 0.0070, 6000, 1.25);
            Arc(&c, 0.058 * c.Vary(0.2), 0.0050, 4500, 0.70);
            c.Thump(0.0, 170, 50, 0.09, 1.00);
            c.Strike(0.002, kBlock, 205, 0.09, 5200, 0.50);
            // The roar: up as the beam comes out (0.35 s), then into the hum.
            const auto level = [&](double t) { return ease(t / 0.30) * (t < 0.40 ? 1.0 : std::exp(-(t - 0.40) / 0.20)); };
            Plasma(&c, 0.03, 1.25, [](double t) { return 42.0 + 72.0 * (1.0 - std::exp(-t / 0.18)); }, level, 2.6, 0.55);
            Tear(&c, 0.03, 1.15, [](double x) { return 260.0 + 2100.0 * std::min(1.0, x / 0.40); },
                 [&](double t) { return level(t) * (0.4 + 0.6 * ease(t / 0.35)); }, 61.0, 1.10);
            Sparks(&c, 0.02, 0.45, 20, 0.55);
            return c.Finish(0.35, 0.5, PeakOf(cue));
        }
        case Cue::Swing: {
            // Rises, passes, falls: the bend is in it, and the pilot's own movement bends it again.
            Canvas c(0.62, 1.0, 1.0, seed);
            const double top = 0.17 * c.Vary(0.12);
            const auto bell = [&, top](double t) { return t < top ? std::pow(t / top, 1.8) : std::exp(-(t - top) / 0.095); };
            Tear(&c, 0.0, 0.60, [&, top](double x) {
                     const double t = x * 0.60;
                     return t < top ? 420.0 + 1500.0 * std::pow(t / top, 1.6) : 380.0 + 1540.0 * std::exp(-(t - top) / 0.12);
                 }, bell, 88.0, 0.95);
            Plasma(&c, 0.0, 0.60, [&, top](double t) { return 74.0 + 58.0 * bell(t); }, bell, 1.8, 0.42);
            return c.Finish(0.25, 0.4, PeakOf(cue));
        }
        case Cue::Stab: {
            Canvas c(0.50, 1.0, 1.0, seed);
            const double top = 0.075 * c.Vary(0.10);
            const auto push = [&, top](double t) { return t < top ? std::pow(t / top, 1.3) : std::exp(-(t - top) / 0.060); };
            Tear(&c, 0.0, 0.48, [&, top](double x) {
                     const double t = x * 0.48;
                     return t < top ? 700.0 + 3000.0 * (t / top) : 900.0 + 2800.0 * std::exp(-(t - top) / 0.07);
                 }, push, 132.0, 0.95);
            Plasma(&c, 0.0, 0.40, [&, top](double t) { return 88.0 + 96.0 * push(t); }, push, 2.2, 0.50);
            Arc(&c, top, 0.0040, 6200, 0.80);
            c.Thump(top, 150, 62, 0.07, 0.70);
            return c.Finish(0.22, 0.4, PeakOf(cue));
        }
        case Cue::Hit: {
            Canvas c(1.45, 1.0, 1.0, seed);
            Arc(&c, 0.0, 0.0060, 5200, 0.95);
            c.Thump(0.0, 135, 40, 0.24, 1.60);
            c.Strike(0.002, kBlock, 118, 0.20, 2600, 0.70);
            c.Strike(0.012, kCasing, 226, 0.22, 2200, 0.22);
            // The cut: a hiss as wide as the armour, burning down.
            Tear(&c, 0.0, 0.85, [](double x) { return 900.0 + 3600.0 * std::exp(-x / 0.22); },
                 [&](double t) { return ease(t / 0.004) * (0.55 * std::exp(-t / 0.12) + 0.45 * std::exp(-t / 0.30)); }, 97.0, 2.30);
            Plasma(&c, 0.0, 0.60, [](double t) { return 118.0 - 60.0 * std::min(1.0, t / 0.35); },
                   [](double t) { return std::exp(-t / 0.13); }, 2.4, 0.55);
            Sparks(&c, 0.03, 1.00, 60, 0.75);
            return c.Finish(0.55, 0.8, PeakOf(cue));
        }
        case Cue::Out: {
            Canvas c(0.95, 1.0, 1.0, seed);
            Plasma(&c, 0.0, 0.55, [](double t) { return 24.0 + 66.0 * std::exp(-t / 0.16); },
                   [](double t) { return std::exp(-t / 0.15); }, 1.5, 0.75);
            Tear(&c, 0.0, 0.80, [](double x) { return 900.0 + 4200.0 * x; },
                 [&](double t) { return 0.20 + 0.80 * std::exp(-t / 0.20) - 0.20 * ease(t / 0.75); }, 43.0, 0.34);
            Sparks(&c, 0.05, 0.75, 18, 0.22);
            c.Strike(0.30, kLatch, 700, 0.04, 3200, 0.22);
            c.Thump(0.30, 95, 55, 0.05, 0.35);
            return c.Finish(0.35, 0.45, PeakOf(cue));
        }
        case Cue::Refused: {
            Canvas c(0.22, 1.0, 1.0, seed);
            c.Strike(0.0, kLatch, 1500, 0.012, 7000, 0.60);
            c.Strike(0.001, kBlock, 480, 0.018, 3500, 0.50);
            Arc(&c, 0.030, 0.0014, 3500, 0.22);
            c.Strike(0.062, kLatch, 1150, 0.010, 5000, 0.28);
            return c.Finish(0.10, 0.15, PeakOf(cue));
        }
        default: return {};
    }
}

}  // namespace rv::blade::synth
