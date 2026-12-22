#pragma once
// The holsters' sounds, made by arithmetic (sound/Synth.h): no recording, nothing of the game's. A weapon as long as a
// bus going onto the back of a machine as high as a house: a servo, a magnet, a clunk that rings out in the frame.
//
//   Near      a hand came to a holster: one soft tick of its servo
//   Pull      the magnet takes the weapon to the back (0.2 s): a servo running up over the magnet's hum, cut by Seat
//   Seat      it is in: the clamp snaps, the weight lands, the frame rings, the servo locks it
//   Release   the clamps let go, steel slides, a servo rises with the weight
//   Arrive    the weapon is in the hand: a short hard lock
//   Refused   nothing to draw, or the holster is taken: a dull double knock
//
// Mono float at 48 kHz, the peak PeakOf, silent at both ends. Pure: carry_sound_selftest.
#include <cmath>
#include <cstdint>

#include "sound/Mixer.h"
#include "sound/Synth.h"

namespace rv::carry::synth {

using namespace rv::sound::synth;

enum class Cue : int { Near, Pull, Seat, Release, Arrive, Refused, Count };
inline constexpr int kCues = static_cast<int>(Cue::Count);
inline constexpr int kTakes = 3;

inline const char* Name(Cue c) {
    static constexpr const char* kNames[kCues] = {"near", "pull", "seat", "release", "arrive", "refused"};
    return c < Cue::Count ? kNames[static_cast<int>(c)] : "none";
}
inline float PeakOf(Cue c) {
    static constexpr float kPeaks[kCues] = {0.14f, 0.26f, 0.64f, 0.46f, 0.42f, 0.34f};
    return kPeaks[static_cast<int>(c)];
}

// An electric servo under load: its gears' whine (a buzz at `hz`, a purer tone five times over it) and their grit.
// `hz(x)` and `level(x)` over the time from..to.
template <class Hz, class Level>
void Servo(Canvas* c, double from, double to, const Hz& hzAt, const Level& levelAt, double gain) {
    double phase = 0, whine = 0;
    BandPass grit;
    const double tune = c->Vary(0.03);
    c->Paint(from, to, [&, c](double, double x) {
        const double hz = tune * hzAt(x);
        double buzz = 0;
        for (int h = 1; h <= 7; ++h) buzz += std::sin(phase * h) / (h + 0.6);
        const double teeth = 0.65 + 0.35 * std::sin(phase);
        const double y = 0.55 * std::tanh(1.1 * buzz) + 0.16 * std::sin(whine) + 0.9 * teeth * grit.Step(c->Random(), hz * 7.0, 0.5);
        phase += kTwoPi * hz / kRate;
        whine += kTwoPi * hz * 5.02 / kRate;
        return gain * levelAt(x) * y;
    });
}

inline sound::Pcm Render(Cue cue, int take) {
    const uint32_t seed = 4001u + static_cast<uint32_t>(cue) * 16u + static_cast<uint32_t>(take);
    const auto ease = [](double x) { return Canvas::Ease(x); };
    switch (cue) {
        case Cue::Near: {
            Canvas c(0.16, 1.0, 1.0, seed);
            c.Strike(0.0, kLatch, 620, 0.016, 2600, 0.30);
            Servo(&c, 0.006, 0.085, [](double x) { return 150.0 + 90.0 * x; },
                  [&](double x) { return ease(x / 0.15) * ease((1.0 - x) / 0.5); }, 0.30);
            c.Strike(0.078, kLatch, 480, 0.014, 2200, 0.16);
            return c.Finish(0.25, 0.2, PeakOf(cue));
        }
        case Cue::Pull: {
            Canvas c(0.90, 1.0, 1.0, seed);
            c.Hum([](double t) { return 46.0 + 50.0 * std::min(1.0, t / 0.22); },
                  [](double t) { return 0.75 * std::min(1.0, t / 0.10) * (t < 0.5 ? 1.0 : std::exp(-(t - 0.5) / 0.1)); }, 0.55);
            Servo(&c, 0.0, 0.80, [](double x) { return 90.0 + 170.0 * std::min(1.0, x / 0.28); },
                  [&](double x) { return ease(x / 0.06) * ease((1.0 - x) / 0.4); }, 0.55);
            return c.Finish(0.35, 0.35, PeakOf(cue));
        }
        case Cue::Seat: {
            Canvas c(1.70, 1.0, 1.0, seed);
            // The clamp's snap, and the weight right behind it.
            c.Strike(0.0, kLatch, 980, 0.045, 7000, 0.42);
            c.Strike(0.003, kBlock, 330, 0.07, 4200, 0.65);
            c.Thump(0.022, 128, 44, 0.17, 1.45);
            c.Strike(0.022, kBlock, 96, 0.30, 1500, 1.35);
            c.Strike(0.024, kCasing, 171, 0.42, 1300, 0.62);
            // It rings out in the frame: long, low, dying.
            c.Strike(0.026, kCasing, 118, 0.62, 700, 0.30);
            // Two bolts, and the servo that pulls them tight.
            Servo(&c, 0.13, 0.40, [](double x) { return 210.0 - 95.0 * x; },
                  [&](double x) { return ease(x / 0.1) * ease((1.0 - x) / 0.25); }, 0.13);
            c.Strike(0.395, kBlock, 240, 0.08, 3600, 0.34);
            c.Thump(0.395, 110, 62, 0.05, 0.34);
            return c.Finish(0.75, 0.9, PeakOf(cue));
        }
        case Cue::Release: {
            Canvas c(1.05, 1.0, 1.0, seed);
            c.Strike(0.0, kBlock, 420, 0.06, 6500, 0.80);
            c.Strike(0.018, kLatch, 1240, 0.05, 8000, 0.40);
            c.Thump(0.0, 140, 70, 0.05, 0.75);
            c.Vent(0.02, 0.30, 2700, 0.22);
            c.Slide(0.035, 0.30, 560, 1450, 0.62);
            c.Strike(0.25, kCasing, 205, 0.30, 2600, 0.42);
            Servo(&c, 0.05, 0.78, [](double x) { return 85.0 + 235.0 * std::pow(x, 0.8); },
                  [&](double x) { return ease(x / 0.15) * std::pow(1.0 - x, 0.8); }, 0.42);
            return c.Finish(0.55, 0.6, PeakOf(cue));
        }
        case Cue::Arrive: {
            Canvas c(0.60, 1.0, 1.0, seed);
            c.Thump(0.0, 150, 62, 0.07, 1.00);
            c.Strike(0.0, kBlock, 188, 0.11, 3400, 1.00);
            c.Strike(0.055, kLatch, 1100, 0.04, 8000, 0.42);
            c.Strike(0.058, kBlock, 520, 0.05, 6000, 0.35);
            return c.Finish(0.45, 0.45, PeakOf(cue));
        }
        case Cue::Refused: {
            Canvas c(0.50, 1.0, 1.0, seed);
            c.Strike(0.0, kBlock, 138, 0.040, 750, 0.90);
            c.Thump(0.0, 105, 68, 0.035, 0.80);
            c.Strike(0.150, kBlock, 122, 0.045, 650, 0.80);
            c.Thump(0.150, 96, 60, 0.040, 0.72);
            return c.Finish(0.25, 0.3, PeakOf(cue));
        }
        default: return {};
    }
}

}  // namespace rv::carry::synth
