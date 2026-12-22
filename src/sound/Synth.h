#pragma once
// What every sound of the mod is made of: arithmetic, no recording, nothing of the game's. Moved here from
// reload/ReloadSynth.h (2026-12-22) when the holsters and the energy blade came to use it too; the reload's sounds are
// the same to the last bit. New: Paint.
//
// The parts (Canvas): a struck piece of steel is a sum of ringing modes, the high ones dying first, plus a few ms
// of contact noise (modal synthesis); a weight is a sine falling in pitch, driven until its overtones carry it
// (a headset's small speakers play little under 100 Hz); sliding steel is band-passed noise that sticks and slips;
// a small steel room round it all (Schroeder's combs and all-passes, 1962).
//
// Buffers are mono float at 48 kHz. Pure: reload_sound_selftest, carry_sound_selftest.
// The noise, the filters and the WAV writer follow Genko: Fallen Tsushima's (endynamoo/tsushimavr, MIT, same
// author), src/game/JutsuSynth.h.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace rv::sound::synth {

inline constexpr int kRate = 48000;
inline constexpr double kTwoPi = 6.283185307179586;

struct Noise {  // xorshift: the same on every machine
    uint32_t s = 0x1234567u;
    double Next() {  // -1 .. 1
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return static_cast<double>(s) / 2147483648.0 - 1.0;
    }
};

struct LowPass {  // one pole
    double y = 0;
    static double Coefficient(double hz) { return 1.0 - std::exp(-kTwoPi * hz / kRate); }
    double Step(double x, double a) { return y += a * (x - y); }
};

struct BandPass {  // a state-variable filter's band; `damping` lower is narrower
    double low = 0, band = 0;
    double Step(double x, double hz, double damping) {
        const double f = 2.0 * std::sin(kTwoPi * 0.5 * hz / kRate);
        band += f * (x - low - damping * band);
        low += f * band;
        return band;
    }
};

// What is struck: its modes as multiples of the lowest.
struct Metal {
    double ratio[8];
    int modes;
    double damping;  // how much sooner the high modes die
};
inline constexpr Metal kBlock = {{1.0, 1.47, 2.09, 2.56, 3.39, 4.12, 5.21, 6.63}, 8, 0.55};  // thick parts, bolted
inline constexpr Metal kCasing = {{1.0, 1.62, 2.41, 2.83, 3.73, 4.90, 6.20, 8.10}, 8, 0.28};  // a hollow magazine
inline constexpr Metal kLatch = {{1.0, 2.76, 5.40, 8.93, 0, 0, 0, 0}, 4, 0.20};  // a small bar (a free bar's modes)

class Canvas {
public:
    // `pitch` multiplies every frequency, `stretch` every time.
    Canvas(double seconds, double pitch, double stretch, uint32_t seed)
        : b_(static_cast<size_t>(std::lround(seconds * stretch * kRate))), pitch_(pitch), stretch_(stretch) {
        noise_.s = seed * 2654435761u | 1u;
        for (int i = 0; i < 8; ++i) noise_.Next();  // small seeds start alike
    }

    // A strike at `at`: the lowest mode at `hz`, ringing `decay` s; `hard`: how high the contact reaches (Hz).
    void Strike(double at, const Metal& m, double hz, double decay, double hard, double gain) {
        const size_t from = At(at);
        gain *= Vary(0.10);
        hz *= pitch_ * Vary(0.035);
        for (int k = 0; k < m.modes; ++k) {
            const double f = hz * m.ratio[k] * Vary(0.012);
            if (f > 17000.0) break;
            const double tau = decay * stretch_ / (1.0 + m.damping * (m.ratio[k] - 1.0) * 2.0);
            const double amp = gain * (0.75 + 0.25 * noise_.Next()) / std::sqrt(1.0 + (f / hard) * (f / hard)) / (1.0 + 0.25 * k);
            Ring(from, f, tau, noise_.Next() < 0 ? -amp : amp);
        }
        // The contact itself: a few ms of noise, as bright as the parts are hard.
        LowPass lp;
        const double a = LowPass::Coefficient(std::min(hard, 12000.0));
        const double fall = std::exp(-1.0 / (0.0032 * kRate)), rise = std::exp(-1.0 / (0.0003 * kRate));
        double env = 1.0, start = 1.0;
        for (size_t i = from; i < b_.size() && env > 1e-4; ++i) {
            b_[i] += 0.55 * gain * lp.Step(noise_.Next(), a) * env * (1.0 - start);
            env *= fall;
            start *= rise;
        }
    }

    // A weight landing: a sine falling from `hz0` to `hz1`, dying over `tau` s, driven for its overtones.
    void Thump(double at, double hz0, double hz1, double tau, double gain) {
        hz0 *= pitch_ * Vary(0.04);
        hz1 *= pitch_ * Vary(0.04);
        tau *= stretch_;
        gain *= Vary(0.08);
        const double fall = std::exp(-1.0 / (tau * kRate)), slide = std::exp(-1.0 / (tau * 0.35 * kRate));
        const double rise = std::exp(-1.0 / (0.0012 * kRate));
        double phase = 0, env = 1, glide = 1, start = 1;
        for (size_t i = At(at); i < b_.size() && env > 1e-4; ++i) {
            const double x = std::sin(phase) * env * (1.0 - start);
            b_[i] += gain * (std::tanh(2.2 * x + 0.35) - std::tanh(0.35));
            phase += kTwoPi * (hz1 + (hz0 - hz1) * glide) / kRate;
            env *= fall;
            glide *= slide;
            start *= rise;
        }
    }

    // Steel sliding on steel, its band from `hz0` to `hz1`, sticking and slipping.
    void Slide(double from, double to, double hz0, double hz1, double gain) {
        BandPass band;
        LowPass grip;
        const double a = LowPass::Coefficient(220.0);
        const size_t first = At(from), last = std::min(At(to), b_.size());
        const double n = static_cast<double>(last > first ? last - first : 1);
        double level = 1.0;
        size_t next = first;
        for (size_t i = first; i < last; ++i) {
            const double x = static_cast<double>(i - first) / n;
            if (i >= next) {
                level = 0.55 + 0.45 * noise_.Next();
                next = i + static_cast<size_t>(kRate * (0.006 + 0.003 * noise_.Next()));
            }
            const double hz = pitch_ * (hz0 + (hz1 - hz0) * x);
            b_[i] += 3.0 * gain * band.Step(noise_.Next(), hz, 0.7) * grip.Step(level, a) * Ease(x / 0.08) * Ease((1.0 - x) / 0.3);
        }
    }

    // Pressure let out: bright noise, dying away.
    void Vent(double from, double to, double hz, double gain) {
        BandPass band;
        LowPass air;
        const double a = LowPass::Coefficient(6500.0);
        const size_t first = At(from), last = std::min(At(to), b_.size());
        const double n = static_cast<double>(last > first ? last - first : 1);
        for (size_t i = first; i < last; ++i) {
            const double x = static_cast<double>(i - first) / n;
            const double w = air.Step(noise_.Next(), a);
            b_[i] += 2.2 * gain * (0.35 * w + band.Step(w, hz * (1.15 - 0.4 * x), 0.9)) * std::exp(-3.2 * x) * Ease(x / 0.06) * Ease((1.0 - x) / 0.25);
        }
    }

    // A hydraulic pump taking a load: a rough low tone from `hz0` to `hz1` and the oil's rush over it.
    void Pump(double from, double to, double hz0, double hz1, double gain) {
        BandPass oil;
        const size_t first = At(from), last = std::min(At(to), b_.size());
        const double n = static_cast<double>(last > first ? last - first : 1);
        double phase = 0;
        for (size_t i = first; i < last; ++i) {
            const double x = static_cast<double>(i - first) / n;
            const double hz = pitch_ * (hz0 + (hz1 - hz0) * std::sqrt(x));
            double tone = 0;
            for (int h = 1; h <= 6; ++h) tone += std::sin(phase * h) / h;
            const double rush = oil.Step(noise_.Next(), hz * 9.0, 0.5) * (0.6 + 0.4 * std::sin(phase));
            b_[i] += gain * (0.5 * tone + 2.0 * rush) * Ease(x / 0.2) * Ease((1.0 - x) / 0.35);
            phase += kTwoPi * hz / kRate;
        }
    }

    // An electromagnet: the core's hum (odd overtones strongest), beating faster as `hz` climbs, and the coil's
    // whine. `hz(t)` and `level(t)`: t in seconds of a medium weight.
    template <class Hz, class Level>
    void Hum(const Hz& hzAt, const Level& levelAt, double gain) {
        static constexpr double kOver[8] = {1.0, 0.50, 0.80, 0.25, 0.45, 0.12, 0.25, 0.08};
        double phase = 0, beat = 0, whine = 0;
        const double detune = Vary(0.03);
        for (size_t i = 0; i < b_.size(); ++i) {
            const double t = static_cast<double>(i) / kRate / stretch_;
            const double level = levelAt(t);
            const double hz = pitch_ * detune * hzAt(t);
            if (level > 0) {
                double tone = 0;
                for (int h = 1; h <= 8; ++h) tone += kOver[h - 1] * std::sin(phase * h);
                const double shake = 0.72 + 0.28 * std::sin(beat);
                b_[i] += gain * level * shake * (std::tanh(0.9 * tone) + 0.05 * std::sin(whine) * level);
            }
            phase += kTwoPi * hz / kRate;
            beat += kTwoPi * hz * 0.24 / kRate;
            whine += kTwoPi * hz * 21.0 / kRate;
        }
    }

    // Anything else: `f(t, x)` added between `from` and `to`; t in seconds of a medium weight since `from`, x 0..1.
    template <class F>
    void Paint(double from, double to, F f) {
        const size_t first = At(from), last = std::min(At(to), b_.size());
        const double n = static_cast<double>(last > first ? last - first : 1);
        for (size_t i = first; i < last; ++i) {
            b_[i] += f(static_cast<double>(i - first) / kRate / stretch_, static_cast<double>(i - first) / n);
        }
    }
    double Random() { return noise_.Next(); }  // -1 .. 1
    double Vary(double by) { return 1.0 + by * noise_.Next(); }
    static double Ease(double x) {  // 0 .. 1, smooth at both ends
        x = x < 0 ? 0 : x > 1 ? 1 : x;
        return x * x * (3.0 - 2.0 * x);
    }

    // The room, the drive, the peak, the ends.
    std::vector<float> Finish(double wet, double roomSeconds, float peak) {
        Room(wet, roomSeconds);
        // No DC and nothing under what a speaker plays (the thump's drive leaves an offset).
        LowPass dc[2];
        const double a = LowPass::Coefficient(24.0);
        double most = 1e-9;
        for (double& v : b_) {
            v -= dc[0].Step(v, a);
            v -= dc[1].Step(v, a);
            most = std::max(most, std::fabs(v));
        }
        // A little saturation: the parts pressed into one machine.
        const double drive = 1.4 / most, top = std::tanh(1.4);
        const size_t n = b_.size(), in = std::min<size_t>(n, 24), out = std::min(n, static_cast<size_t>(n * 0.3));
        std::vector<float> r(n);
        for (size_t i = 0; i < n; ++i) {
            double v = std::tanh(b_[i] * drive) / top;
            if (i < in) v *= Ease(static_cast<double>(i) / static_cast<double>(in));
            if (n - 1 - i < out) v *= Ease(static_cast<double>(n - 1 - i) / static_cast<double>(out));
            r[i] = static_cast<float>(v);
        }
        float loud = 1e-9f;
        for (float v : r) loud = std::max(loud, std::fabs(v));
        for (float& v : r) v *= peak / loud;
        return r;
    }

private:
    size_t At(double seconds) const { return static_cast<size_t>(std::lround(seconds * stretch_ * kRate)); }
    void Ring(size_t from, double hz, double tau, double amp) {
        const double r = std::exp(-1.0 / (tau * kRate)), w = kTwoPi * hz / kRate;
        const double c1 = 2.0 * r * std::cos(w), c2 = r * r;
        const size_t end = std::min(b_.size(), from + static_cast<size_t>(9.0 * tau * kRate));
        double y1 = 0, y0 = amp * r * std::sin(w);
        for (size_t i = from + 1; i < end; ++i) {
            b_[i] += y0;
            const double y = c1 * y0 - c2 * y1;
            y1 = y0;
            y0 = y;
        }
    }
    void Room(double wet, double seconds) {
        if (wet <= 0) return;
        static constexpr double kComb[4] = {0.0297, 0.0371, 0.0411, 0.0437};
        static constexpr double kPass[2] = {0.0050, 0.0017};
        std::vector<double> sum(b_.size());
        const double a = LowPass::Coefficient(2600.0);
        for (double delay : kComb) {
            std::vector<double> line(static_cast<size_t>(delay * kRate));
            const double back = std::pow(10.0, -3.0 * delay / seconds);
            LowPass wall;
            size_t k = 0;
            for (size_t i = 0; i < b_.size(); ++i) {
                const double y = line[k];
                line[k] = b_[i] + back * wall.Step(y, a);
                sum[i] += 0.25 * y;
                k = k + 1 == line.size() ? 0 : k + 1;
            }
        }
        for (double delay : kPass) {
            std::vector<double> line(static_cast<size_t>(delay * kRate));
            size_t k = 0;
            for (double& v : sum) {
                const double y = line[k], x = v + 0.6 * y;
                line[k] = x;
                v = y - 0.6 * x;
                k = k + 1 == line.size() ? 0 : k + 1;
            }
        }
        for (size_t i = 0; i < b_.size(); ++i) b_[i] += wet * sum[i];
    }

    std::vector<double> b_;
    double pitch_, stretch_;
    Noise noise_;
};

// A 16-bit WAV file's bytes: mono, or stereo with its samples in turns.
inline std::string Wav(const std::vector<float>& s, int channels = 1) {
    std::string out;
    auto put = [&](uint32_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
    };
    const uint32_t data = static_cast<uint32_t>(s.size() * 2);
    out += "RIFF";
    put(36 + data, 4);
    out += "WAVEfmt ";
    put(16, 4);
    put(1, 2);  // PCM
    put(static_cast<uint32_t>(channels), 2);
    put(kRate, 4);
    put(static_cast<uint32_t>(kRate * 2 * channels), 4);
    put(static_cast<uint32_t>(2 * channels), 2);
    put(16, 2);
    out += "data";
    put(data, 4);
    for (float v : s) {
        const long i = std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f);
        put(static_cast<uint32_t>(i) & 0xFFFFu, 2);
    }
    return out;
}

}  // namespace rv::sound::synth
