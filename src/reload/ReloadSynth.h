#pragma once
// The sounds of a manual reload, made by arithmetic: no recording, nothing of the game's. The owner after hearing the first
// set (run71, 2026-12-22): "more metal clunks ... It should sound more like a click, like the nail of the hammer of a
// trigger ... so it goes click, click, click instead of boom, boom, boom." So all of it is steel on steel, and short:
//
//   Click    the hammer's nose on a firing pin, a catch snapping over: three partials of a small hard piece, gone in 40 ms
//   Clunk    a block of steel stopped by another: dense partials from some 400 Hz up, heavier = lower and denser
//   Scrape   steel along steel, sticking and slipping
//   Run      ticks that come closer (the magnet draws it in) or further apart (it lets go)
//   Ring     a bar that was struck, for the perfect ones
//
// No falling sine, no hum, no air, hardly a room, and everything under what a gun's steel has is taken out (Thin). The
// limits are in the self-test: under a tenth of the energy below 150 Hz, most of it from 300 Hz to 5 kHz.
//
//   Grabbed      two catches let the magazine go, the fist closes on it
//   NothingLeft  two hollow ticks
//   OldOut       the bolt thrown back and stopped, a catch, the magazine scraping out and knocking on its way
//   MagnetOn     ticks, closer and closer, and a clunk that locks
//   MagnetOff    ticks, further and further apart
//   Seated       the magazine stops in its well, two catches snap over, the bolt runs home
//   Perfect      the hardest, brightest clank, the bolt right behind it, and a short ring of steel
//   Dropped      let go; then the ground, and two bounces
//   DryFire      click
// The weapon's own parts (docs/RELOAD-PARTS.md). Only what ENDS a reload has the bolt:
//   PartUp       a catch, a short scrape, the cover against its stop
//   PartTouched  a tick
//   PartShut     the cover, a latch, the bolt running home
//   PerfectEnd   ... after a slam: harder, closer, and a ring that climbs an octave
//   Halfway      a seating without its bolt
//   HalfwaySlam  a slam without its bolt and ring
//   StillOpen    the same click as DryFire, and the open cover rattling after it
//
// The struck steel itself (Canvas::Strike, Slide) is sound/Synth.h's, shared with the holsters and the blade.
//
// Every buffer: mono float at 48 kHz, its peak PeakOf(event), silent at both ends. Pure: reload_sound_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "reload/ReloadFeel.h"
#include "sound/Synth.h"

namespace rv::reload::synth {

using namespace rv::sound::synth;  // Canvas, LowPass, kRate, Wav

inline constexpr int kTakes = 3;  // of each event and weight: never the same twice running

inline const char* Name(Event e) {
    switch (e) {
        case Event::Grabbed: return "grabbed";
        case Event::NothingLeft: return "nothing_left";
        case Event::OldOut: return "old_out";
        case Event::MagnetOn: return "magnet_on";
        case Event::MagnetOff: return "magnet_off";
        case Event::Seated: return "seated";
        case Event::Dropped: return "dropped";
        case Event::DryFire: return "dry_fire";
        case Event::Perfect: return "perfect";
        case Event::PartUp: return "part_up";
        case Event::PartTouched: return "part_touched";
        case Event::PartShut: return "part_shut";
        case Event::Halfway: return "halfway";
        case Event::HalfwaySlam: return "halfway_slam";
        case Event::PerfectEnd: return "perfect_end";
        case Event::StillOpen: return "still_open";
        default: return "none";
    }
}
inline const char* Name(Weight w) { return w == Weight::Light ? "light" : w == Weight::Heavy ? "heavy" : "medium"; }

// The loudest sample: what ends a reload is the reward, so it is the loudest: Seated, or PartShut with a part to shut, and
// the perfect ones over both. A click is so short that it needs its peak to be heard at all.
inline float PeakOf(Event e) {
    switch (e) {
        case Event::Grabbed: return 0.62f;
        case Event::NothingLeft: return 0.42f;
        case Event::OldOut: return 0.66f;
        case Event::MagnetOn: return 0.58f;
        case Event::MagnetOff: return 0.36f;
        case Event::Seated: return 0.85f;
        case Event::Dropped: return 0.55f;
        case Event::DryFire: return 0.90f;
        case Event::Perfect: return 0.90f;
        case Event::PartUp: return 0.62f;
        case Event::PartTouched: return 0.20f;  // for the hand: hardly heard
        case Event::PartShut: return 0.88f;
        case Event::Halfway: return 0.60f;
        case Event::HalfwaySlam: return 0.78f;
        case Event::PerfectEnd: return 0.90f;
        case Event::StillOpen: return 0.86f;
        default: return 0.0f;
    }
}

// Seconds, for a medium weight (times Stretch).
inline float SecondsOf(Event e) {
    switch (e) {
        case Event::Grabbed: return 0.26f;
        case Event::NothingLeft: return 0.22f;
        case Event::OldOut: return 0.54f;
        case Event::MagnetOn: return 0.50f;
        case Event::MagnetOff: return 0.30f;
        case Event::Seated: return 0.46f;
        case Event::Dropped: return 0.76f;
        case Event::DryFire: return 0.06f;
        case Event::Perfect: return 0.70f;
        case Event::PartUp: return 0.28f;
        case Event::PartTouched: return 0.05f;
        case Event::PartShut: return 0.40f;
        case Event::Halfway: return 0.24f;
        case Event::HalfwaySlam: return 0.30f;
        case Event::PerfectEnd: return 0.80f;
        case Event::StillOpen: return 0.20f;
        default: return 0.0f;
    }
}

// Which noise an event is made of: its own number for good, so that a new event does not change the sound of an old one.
inline uint32_t SeedOf(Event e) {
    switch (e) {
        case Event::Perfect: return 9;
        case Event::PartUp: return 10;
        case Event::PartTouched: return 11;
        case Event::PartShut: return 12;
        case Event::Halfway: return 13;
        case Event::HalfwaySlam: return 14;
        case Event::PerfectEnd: return 15;
        case Event::StillOpen: return 16;
        default: return static_cast<uint32_t>(e);  // 1 to 8
    }
}

// ---- Steel on steel -------------------------------------------------------------------------------------------------

// A gun's block of steel: many modes near each other, the high ones lasting nearly as long as the lowest. With kBlock's few
// and quickly dying ones a blow is one tone, a wooden "tock"; this one clunks.
inline constexpr Metal kSteel = {{1.0, 1.31, 1.72, 2.19, 2.83, 3.61, 4.74, 6.10}, 8, 0.10};

class Steel {
public:
    // `dense` 0 to 1: how much lower steel is in a clunk (the weight).
    Steel(double seconds, double pitch, double stretch, double dense, uint32_t seed)
        : c_(seconds, pitch, stretch, seed), pitch_(pitch), stretch_(stretch), dense_(dense) {}

    // A small hard piece on another: `hz` its lowest partial, at its loudest within a fifth of a millisecond, 40 dB down
    // after five times `tau` (s).
    void Click(double at, double hz, double tau, double gain) {
        static constexpr double kRatio[3] = {1.0, 1.62, 2.54}, kLevel[3] = {1.0, 0.80, 0.52}, kLast[3] = {1.0, 0.65, 0.42};
        double turn[3], level[3];
        gain *= c_.Vary(0.06);
        const double all = pitch_ * c_.Vary(0.05);
        for (int k = 0; k < 3; ++k) {
            turn[k] = kTwoPi * hz * kRatio[k] * all * c_.Vary(0.03) * stretch_;
            level[k] = gain * kLevel[k] * c_.Vary(0.25);
        }
        c_.Paint(at, at + 7.0 * tau, [&](double t, double) {
            double y = 0.30 * gain * c_.Random() * std::exp(-t / 0.0005);  // the two faces meeting
            for (int k = 0; k < 3; ++k) y += level[k] * std::sin(turn[k] * t) * std::exp(-t / (tau * kLast[k]));
            return y;
        });
    }

    // A block stopped by another: its lowest partial at `hz`, dying over `decay` s; `hard`: how high the blow reaches (Hz).
    void Clunk(double at, double hz, double decay, double hard, double gain) {
        c_.Strike(at, kSteel, hz, 0.80 * decay, hard, 0.80 * gain);
        c_.Strike(at + 0.0006, kSteel, hz * 1.16, 0.70 * decay, hard, 0.72 * gain);
        c_.Strike(at + 0.0011, kLatch, hz * 3.30, 0.50 * decay, 1.3 * hard, 0.38 * gain);
        if (dense_ > 0) c_.Strike(at + 0.0004, kSteel, hz * 0.84, 0.75 * decay, 0.8 * hard, 0.60 * dense_ * gain);
    }

    // Hollow steel: a magazine's shell, a cover that hangs loose.
    void Knock(double at, double hz, double decay, double hard, double gain) { c_.Strike(at, kCasing, hz, decay, hard, gain); }

    void Scrape(double from, double to, double hz0, double hz1, double gain) { c_.Slide(from, to, hz0, hz1, gain); }

    // `n` clicks from `from` on, the gaps going from `gap0` to `gap1` s and the strength from `gain0` to `gain1`.
    void Run(double from, int n, double gap0, double gap1, double hz, double gain0, double gain1) {
        double at = from;
        for (int i = 0; i < n; ++i) {
            const double x = n > 1 ? static_cast<double>(i) / (n - 1) : 1.0;
            Click(at, hz * (i % 2 ? 1.13 : 1.0), 0.0035, gain0 * std::pow(gain1 / gain0, x));
            at += gap0 * std::pow(gap1 / gap0, x);
        }
    }

    // A struck bar ringing on.
    void Ring(double at, double hz, double decay, double gain) { c_.Strike(at, kLatch, hz, decay, 9000, gain); }

    // `press`: the blow pressed against its peak, so that a hard one is dense and bright and not one thin spike (0: as it is).
    std::vector<float> Finish(double wet, double room, double press, double lowest, float peak) {
        std::vector<float> s = c_.Finish(wet, room, 1.0f);
        if (press > 0) {
            for (float& v : s) v = static_cast<float>(std::tanh(press * v) / std::tanh(press));
        }
        return Thin(std::move(s), lowest * pitch_, peak);
    }

private:
    // What is under `hz` taken out (24 dB an octave: Butterworth's fourth order), the peak and the ends set again.
    static std::vector<float> Thin(std::vector<float> s, double hz, float peak) {
        for (const double q : {0.54119610, 1.30656296}) {
            const double w = kTwoPi * hz / kRate, alpha = std::sin(w) / (2.0 * q), cosw = std::cos(w), a0 = 1.0 + alpha;
            const double b0 = (1.0 + cosw) / 2.0 / a0, b1 = -(1.0 + cosw) / a0, a1 = -2.0 * cosw / a0, a2 = (1.0 - alpha) / a0;
            double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
            for (float& v : s) {
                const double x = v, y = b0 * x + b1 * x1 + b0 * x2 - a1 * y1 - a2 * y2;
                x2 = x1;
                x1 = x;
                y2 = y1;
                y1 = y;
                v = static_cast<float>(y);
            }
        }
        const size_t n = s.size(), out = std::min<size_t>(n, 240);
        for (size_t i = 0; i < out; ++i) s[n - 1 - i] *= static_cast<float>(Canvas::Ease(static_cast<double>(i) / static_cast<double>(out)));
        float loud = 1e-9f;
        for (float v : s) loud = std::max(loud, std::fabs(v));
        for (float& v : s) v *= peak / loud;
        return s;
    }

    Canvas c_;
    double pitch_, stretch_, dense_;
};

// ---- The sounds ----------------------------------------------------------------------------------------------------

// The magnet locks here (s, medium): the clunk in MagnetOn, and its pulse in ReloadFeel.h.
inline constexpr double kLockAt = 0.34;
// The hammer: its nose's lowest partial (Hz) and how it dies (s). The same click with a part still up.
inline constexpr double kHammer = 2150, kHammerDies = 0.0062;

inline std::vector<float> Render(Event e, Weight w, int take) {
    if (SecondsOf(e) <= 0) return {};
    const double pitch = w == Weight::Light ? 1.20 : w == Weight::Heavy ? 0.78 : 1.0;
    const double dense = w == Weight::Light ? 0.0 : w == Weight::Heavy ? 1.0 : 0.45;
    const uint32_t seed = 1u + SeedOf(e) * 64u + static_cast<uint32_t>(w) * 16u + static_cast<uint32_t>(take);
    Steel c(SecondsOf(e), pitch, Stretch(w), dense, seed);
    double wet = 0.12, room = 0.16, press = 0, lowest = 240;
    switch (e) {
        case Event::DryFire:
            c.Click(0.0, kHammer, kHammerDies, 1.0);
            wet = 0, press = 1.5, lowest = 700;
            break;
        case Event::StillOpen:
            c.Click(0.0, kHammer, kHammerDies, 1.0);
            c.Knock(0.070, 1150, 0.014, 6000, 0.34);
            c.Knock(0.122, 1330, 0.012, 6000, 0.24);
            wet = 0.05, press = 1.5, lowest = 500;
            break;
        case Event::NothingLeft:
            c.Knock(0.0, 900, 0.013, 5000, 0.60);
            c.Knock(0.135, 820, 0.013, 5000, 0.50);
            wet = 0.05;
            break;
        case Event::Grabbed:
            c.Click(0.0, 2300, 0.0050, 0.55);
            c.Click(0.038, 1900, 0.0055, 0.50);
            c.Clunk(0.060, 520, 0.036, 6500, 0.90);
            c.Knock(0.122, 1250, 0.012, 5000, 0.16);
            break;
        case Event::OldOut:
            c.Clunk(0.0, 780, 0.022, 8000, 0.60);
            c.Scrape(0.010, 0.088, 2500, 1800, 0.30);
            c.Clunk(0.092, 480, 0.036, 6500, 0.92);
            c.Click(0.180, 2100, 0.0055, 0.42);
            c.Scrape(0.188, 0.366, 1900, 1300, 0.34);
            c.Knock(0.375, 440, 0.045, 5000, 0.80);
            break;
        case Event::MagnetOn:
            c.Run(0.0, 11, 0.056, 0.014, 2700, 0.10, 0.34);
            c.Clunk(kLockAt, 450, 0.040, 7000, 1.05);
            c.Click(kLockAt + 0.005, 2700, 0.0055, 0.45);
            break;
        case Event::MagnetOff:
            c.Click(0.0, 1900, 0.0060, 0.60);
            c.Run(0.022, 6, 0.022, 0.066, 2500, 0.36, 0.07);
            wet = 0.05;
            break;
        case Event::Seated:
            c.Clunk(0.002, 420, 0.046, 6000, 1.10);
            c.Knock(0.003, 700, 0.030, 5000, 0.45);
            c.Click(0.086, 2050, 0.0060, 0.62);
            c.Click(0.100, 1700, 0.0060, 0.46);
            c.Scrape(0.196, 0.263, 1600, 2900, 0.34);
            c.Clunk(0.265, 590, 0.040, 9000, 1.05);
            c.Click(0.267, 3000, 0.0060, 0.42);
            break;
        case Event::Perfect:
            c.Clunk(0.002, 500, 0.055, 12000, 1.50);
            c.Click(0.003, 2500, 0.0080, 1.10);
            c.Clunk(0.118, 680, 0.045, 12000, 1.20);
            c.Click(0.119, 3200, 0.0070, 0.80);
            c.Ring(0.121, 1240, 0.130, 0.60);
            c.Ring(0.124, 1860, 0.110, 0.46);
            wet = 0.16, room = 0.25, press = 3.0;
            break;
        case Event::Dropped:
            c.Click(0.0, 1500, 0.0060, 0.26);
            c.Clunk(0.260, 440, 0.046, 5000, 0.85);
            c.Knock(0.261, 610, 0.034, 4500, 0.50);
            c.Clunk(0.470, 480, 0.034, 4500, 0.40);
            c.Knock(0.590, 640, 0.028, 4000, 0.26);
            break;
        case Event::PartUp:
            c.Click(0.0, 2200, 0.0055, 0.52);
            c.Scrape(0.008, 0.105, 1500, 3100, 0.30);
            c.Clunk(0.110, 560, 0.036, 7000, 0.98);
            c.Knock(0.112, 980, 0.026, 5000, 0.30);
            c.Knock(0.166, 1080, 0.014, 4500, 0.14);
            break;
        case Event::PartTouched:
            c.Click(0.0, 2400, 0.0045, 0.60);
            wet = 0, lowest = 500;
            break;
        case Event::PartShut:
            // Two blows: the cover, short, and the bolt behind it, which stands alone.
            c.Clunk(0.002, 640, 0.020, 7500, 0.82);
            c.Click(0.046, 2100, 0.0055, 0.56);
            c.Scrape(0.054, 0.098, 1900, 3200, 0.34);
            c.Clunk(0.100, 450, 0.050, 10000, 1.50);
            c.Click(0.102, 3000, 0.0065, 0.62);
            c.Ring(0.104, 1500, 0.050, 0.26);
            press = 1.8;
            break;
        case Event::Halfway:
            c.Clunk(0.002, 430, 0.040, 5500, 1.00);
            c.Knock(0.003, 720, 0.028, 4500, 0.42);
            c.Click(0.086, 2050, 0.0060, 0.56);
            c.Click(0.100, 1700, 0.0060, 0.40);
            break;
        case Event::HalfwaySlam:
            c.Clunk(0.002, 490, 0.048, 9000, 1.50);
            c.Click(0.003, 2500, 0.0070, 0.80);
            c.Click(0.118, 2050, 0.0060, 0.52);
            press = 1.2;
            break;
        case Event::PerfectEnd:
            // PartShut's two blows, harder and nearer each other, then Perfect's ring and, over it, the octave.
            c.Clunk(0.002, 680, 0.020, 9000, 1.05);
            c.Click(0.036, 2200, 0.0055, 0.66);
            c.Clunk(0.084, 470, 0.058, 13000, 1.80);
            c.Click(0.085, 3300, 0.0080, 1.15);
            c.Ring(0.088, 1240, 0.150, 0.66);
            c.Ring(0.128, 1860, 0.140, 0.58);
            c.Ring(0.172, 2480, 0.150, 0.60);
            wet = 0.16, room = 0.25, press = 3.4;
            break;
        default: return {};
    }
    return c.Finish(wet, room, press, lowest, PeakOf(e));
}

}  // namespace rv::reload::synth
