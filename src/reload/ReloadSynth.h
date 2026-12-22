#pragma once
// The sounds of a manual reload, made by arithmetic: no recording, nothing of the game's. A mech of ten metres
// handling its own ammunition: heavy steel, hydraulics, a low end, short. reload/ReloadSound.cpp makes them once
// and plays them; the self-test writes them as WAV files (docs/reload-sounds/).
//
//   Grabbed      two latches, the weight coming off its rack, the arm's hydraulics taking it
//   NothingLeft  two dull clicks
//   OldOut       the bolt thrown back, a vent, the magazine sliding out and knocking on its way
//   MagnetOn     a hum rising, faster and faster, that locks with a clank
//   MagnetOff    the hum falling away
//   Seated       the thump at once, two hard clicks, the bolt slamming home
//   Dropped      let go; then the ground, and two bounces
//   DryFire      the hammer on nothing, and its way back
// The weapon's own parts (docs/RELOAD-PARTS.md). Only what ENDS a reload has the bolt and the ring:
//   PartUp       a catch, gas let out, the cover thrown against its stop
//   PartTouched  a tick
//   PartShut     the cover home, a heavy latch, the bolt slamming, a short ring
//   PerfectEnd   ... after a slam: harder, closer, and the ring climbs an octave
//   Halfway      a seating's thump and clicks without its bolt
//   HalfwaySlam  a slam's blow without its bolt and ring
//   StillOpen    a dry clack, and the open cover knocking twice, hollow
//
// The parts (Canvas, the struck steel, the weights, the room) are sound/Synth.h, shared with the holsters and the blade.
//
// Every buffer: mono float at 48 kHz, its peak PeakOf(event), silent at both ends. Pure: reload_sound_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "reload/ReloadFeel.h"
#include "sound/Synth.h"

namespace rv::reload::synth {

using namespace rv::sound::synth;  // Canvas, Noise, LowPass, kRate, Wav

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
// the perfect ones over both.
inline float PeakOf(Event e) {
    switch (e) {
        case Event::Grabbed: return 0.60f;
        case Event::NothingLeft: return 0.38f;
        case Event::OldOut: return 0.66f;
        case Event::MagnetOn: return 0.50f;
        case Event::MagnetOff: return 0.36f;
        case Event::Seated: return 0.85f;
        case Event::Dropped: return 0.62f;
        case Event::DryFire: return 0.74f;
        case Event::Perfect: return 0.90f;
        case Event::PartUp: return 0.62f;
        case Event::PartTouched: return 0.20f;  // for the hand: hardly heard
        case Event::PartShut: return 0.88f;
        case Event::Halfway: return 0.55f;
        case Event::HalfwaySlam: return 0.78f;
        case Event::PerfectEnd: return 0.90f;
        case Event::StillOpen: return 0.64f;
        default: return 0.0f;
    }
}

// Seconds, for a medium weight (times Stretch).
inline float SecondsOf(Event e) {
    switch (e) {
        case Event::Grabbed: return 0.62f;
        case Event::NothingLeft: return 0.34f;
        case Event::OldOut: return 0.78f;
        case Event::MagnetOn: return 0.80f;
        case Event::MagnetOff: return 0.42f;
        case Event::Seated: return 1.05f;
        case Event::Dropped: return 1.10f;
        case Event::DryFire: return 0.26f;
        case Event::Perfect: return 1.19f;
        case Event::PartUp: return 0.56f;
        case Event::PartTouched: return 0.18f;
        case Event::PartShut: return 1.08f;
        case Event::Halfway: return 0.50f;
        case Event::HalfwaySlam: return 0.66f;
        case Event::PerfectEnd: return 1.19f;
        case Event::StillOpen: return 0.40f;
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

// ---- The sounds ----------------------------------------------------------------------------------------------------

// The magnet locks here (s, medium): the clank in MagnetOn, and its pulse in ReloadFeel.h.
inline constexpr double kLockAt = 0.34;

inline std::vector<float> Render(Event e, Weight w, int take) {
    const double pitch = w == Weight::Light ? 1.20 : w == Weight::Heavy ? 0.78 : 1.0;
    const double deep = w == Weight::Light ? 0.70 : w == Weight::Heavy ? 1.35 : 1.0;  // the low end's share
    const uint32_t seed = 1u + SeedOf(e) * 64u + static_cast<uint32_t>(w) * 16u + static_cast<uint32_t>(take);
    Canvas c(SecondsOf(e), pitch, Stretch(w), seed);
    double wet = 0.5, room = 0.45;
    switch (e) {
        case Event::Grabbed:
            c.Strike(0.0, kLatch, 1250, 0.045, 6000, 0.50);
            c.Strike(0.038, kLatch, 930, 0.050, 5000, 0.42);
            c.Thump(0.060, 115, 58, 0.10, 0.80 * deep);
            c.Strike(0.060, kBlock, 185, 0.12, 1800, 0.95);
            c.Pump(0.08, 0.50, 58, 98, 0.20);
            c.Vent(0.10, 0.42, 2600, 0.10);
            c.Strike(0.33, kCasing, 410, 0.05, 2500, 0.13);
            c.Strike(0.40, kCasing, 370, 0.05, 2500, 0.08);
            break;
        case Event::NothingLeft:
            c.Strike(0.0, kBlock, 330, 0.028, 1100, 0.60);
            c.Thump(0.0, 130, 85, 0.020, 0.40 * deep);
            c.Strike(0.135, kBlock, 300, 0.028, 1000, 0.50);
            c.Thump(0.135, 120, 80, 0.020, 0.32 * deep);
            wet = 0.2, room = 0.25;
            break;
        case Event::OldOut:
            c.Strike(0.0, kBlock, 640, 0.06, 7000, 0.70);
            c.Thump(0.0, 150, 80, 0.035, 0.50 * deep);
            c.Slide(0.012, 0.088, 1500, 900, 0.55);
            c.Strike(0.092, kBlock, 300, 0.09, 3500, 0.85);
            c.Thump(0.092, 120, 58, 0.06, 0.75 * deep);
            c.Vent(0.16, 0.44, 3200, 0.30);
            c.Strike(0.18, kLatch, 820, 0.05, 4500, 0.28);
            c.Slide(0.19, 0.365, 700, 380, 0.45);
            c.Strike(0.375, kCasing, 165, 0.16, 1900, 0.80);
            c.Thump(0.375, 92, 52, 0.08, 0.60 * deep);
            break;
        case Event::MagnetOn:
            c.Hum([](double t) { return t < kLockAt ? 44.0 + 54.0 * std::pow(t / kLockAt, 1.7) : 98.0; },
                  [](double t) {
                      return t < kLockAt ? 0.12 + 0.68 * std::pow(t / kLockAt, 1.4)
                                         : 0.80 * std::exp(-(t - kLockAt) / 0.13);
                  },
                  1.15);
            c.Strike(kLockAt, kBlock, 230, 0.07, 3500, 1.10);
            c.Strike(kLockAt + 0.006, kLatch, 1500, 0.04, 7000, 0.28);
            c.Thump(kLockAt, 115, 60, 0.065, 0.95 * deep);
            wet = 0.3, room = 0.35;
            break;
        case Event::MagnetOff:
            c.Strike(0.0, kLatch, 700, 0.03, 3500, 0.30);
            c.Hum([](double t) { return 96.0 - 60.0 * std::min(1.0, t / 0.34); },
                  [](double t) { return t < 0.34 ? 0.8 * std::pow(1.0 - t / 0.34, 1.5) : 0.0; }, 0.60);
            wet = 0.2, room = 0.3;
            break;
        case Event::Seated:
            c.Thump(0.002, 135, 50, 0.14, 1.20 * deep);
            c.Strike(0.002, kBlock, 142, 0.14, 2200, 1.10);
            c.Strike(0.004, kCasing, 255, 0.09, 3000, 0.75);
            c.Strike(0.086, kLatch, 1180, 0.045, 9000, 0.62);
            c.Strike(0.100, kLatch, 1720, 0.040, 9000, 0.42);
            c.Slide(0.20, 0.264, 800, 1700, 0.50);
            c.Strike(0.265, kBlock, 410, 0.10, 7500, 0.95);
            c.Strike(0.267, kLatch, 2100, 0.05, 9000, 0.20);
            c.Thump(0.265, 165, 70, 0.055, 0.85 * deep);
            c.Strike(0.268, kCasing, 196, 0.26, 900, 0.18);
            c.Vent(0.29, 0.66, 2400, 0.14);
            wet = 0.6, room = 0.6;
            break;
        case Event::Dropped:
            c.Strike(0.0, kLatch, 760, 0.04, 3500, 0.24);
            c.Slide(0.004, 0.07, 520, 400, 0.15);
            c.Strike(0.26, kCasing, 132, 0.20, 1900, 1.15);
            c.Thump(0.26, 98, 48, 0.12, 0.95 * deep);
            c.Strike(0.47, kCasing, 131, 0.15, 1300, 0.45);
            c.Thump(0.47, 78, 42, 0.07, 0.40 * deep);
            c.Strike(0.59, kCasing, 143, 0.12, 1200, 0.22);
            wet = 0.9, room = 0.7;
            break;
        case Event::Perfect:
            // One blow where a seating has a thump and then clicks: deeper, everything at once, the bolt right behind it
            // (at 0.118, not 0.265), and then what no seating has: the gun rings, two clear tones a fifth apart.
            c.Thump(0.002, 170, 42, 0.34, 1.60 * deep);
            c.Strike(0.002, kBlock, 118, 0.27, 3200, 1.40);
            c.Strike(0.006, kCasing, 240, 0.16, 5200, 0.80);
            c.Strike(0.010, kLatch, 1450, 0.040, 11000, 0.52);
            c.Strike(0.118, kBlock, 450, 0.11, 9000, 1.05);
            c.Strike(0.120, kLatch, 2250, 0.06, 11000, 0.34);
            c.Thump(0.118, 190, 74, 0.070, 1.00 * deep);
            c.Strike(0.200, kLatch, 660, 0.42, 2600, 0.70);
            c.Strike(0.204, kLatch, 990, 0.38, 3000, 0.58);
            c.Vent(0.22, 0.70, 3000, 0.16);
            wet = 0.65, room = 0.7;
            break;
        case Event::DryFire:
            c.Strike(0.0, kBlock, 560, 0.030, 6500, 0.85);
            c.Thump(0.0, 170, 95, 0.020, 0.50 * deep);
            c.Strike(0.001, kLatch, 2350, 0.025, 9000, 0.34);
            c.Strike(0.062, kBlock, 760, 0.022, 7000, 0.38);
            c.Strike(0.063, kLatch, 1900, 0.022, 8000, 0.22);
            wet = 0.15, room = 0.2;
            break;
        case Event::PartUp:
            c.Strike(0.0, kLatch, 1150, 0.028, 7000, 0.36);
            c.Vent(0.004, 0.42, 3300 * pitch, 0.62);
            c.Slide(0.010, 0.104, 620, 1500, 0.22);
            c.Strike(0.110, kBlock, 320, 0.070, 5000, 0.90);
            c.Thump(0.110, 128, 64, 0.050, 0.60 * deep);
            c.Strike(0.113, kCasing, 520, 0.055, 3500, 0.26);
            c.Strike(0.168, kCasing, 490, 0.035, 2500, 0.13);
            wet = 0.35, room = 0.35;
            break;
        case Event::PartTouched:
            c.Strike(0.0, kLatch, 1750, 0.011, 5000, 0.30);
            c.Strike(0.001, kBlock, 520, 0.010, 2200, 0.24);
            wet = 0.10, room = 0.2;
            break;
        case Event::PartShut:
            // Two blows, the first short, so that the second stands alone: the cover, and the bolt behind it.
            c.Thump(0.002, 165, 70, 0.030, 0.85 * deep);
            c.Strike(0.002, kBlock, 235, 0.034, 5000, 0.95);
            c.Strike(0.004, kCasing, 430, 0.030, 4200, 0.40);
            c.Strike(0.046, kLatch, 1060, 0.040, 9000, 0.50);
            c.Slide(0.056, 0.098, 900, 2100, 0.40);
            c.Strike(0.100, kBlock, 330, 0.120, 9000, 1.55);
            c.Thump(0.100, 190, 58, 0.105, 1.50 * deep);
            c.Strike(0.102, kLatch, 1950, 0.050, 11000, 0.40);
            c.Strike(0.108, kLatch, 740, 0.20, 2600, 0.56);
            c.Vent(0.17, 0.52, 2500 * pitch, 0.13);
            wet = 0.55, room = 0.55;
            break;
        case Event::Halfway:
            c.Thump(0.002, 130, 54, 0.10, 0.95 * deep);
            c.Strike(0.002, kBlock, 150, 0.11, 2200, 0.95);
            c.Strike(0.004, kCasing, 262, 0.07, 3000, 0.60);
            c.Strike(0.086, kLatch, 1180, 0.045, 9000, 0.50);
            c.Strike(0.100, kLatch, 1720, 0.040, 9000, 0.32);
            wet = 0.40, room = 0.40;
            break;
        case Event::HalfwaySlam:
            c.Thump(0.002, 185, 62, 0.13, 1.15 * deep);
            c.Strike(0.002, kBlock, 150, 0.14, 4200, 1.45);
            c.Strike(0.006, kCasing, 275, 0.10, 5200, 0.95);
            c.Strike(0.010, kLatch, 1450, 0.040, 11000, 0.55);
            c.Strike(0.118, kLatch, 1180, 0.045, 9000, 0.50);
            wet = 0.42, room = 0.42;
            break;
        case Event::PerfectEnd:
            // PartShut's two blows, deeper and nearer each other, then the slam's own ring (660 and 990) and, over it, the
            // octave: what Perfect leaves open, this one closes.
            c.Thump(0.002, 180, 60, 0.032, 1.10 * deep);
            c.Strike(0.002, kBlock, 200, 0.036, 6000, 1.10);
            c.Strike(0.004, kCasing, 380, 0.034, 5200, 0.50);
            c.Strike(0.036, kLatch, 1060, 0.040, 10000, 0.55);
            c.Strike(0.084, kBlock, 300, 0.150, 11000, 1.75);
            c.Thump(0.084, 200, 50, 0.200, 1.95 * deep);
            c.Strike(0.086, kLatch, 2150, 0.060, 12000, 0.50);
            c.Strike(0.150, kLatch, 660, 0.44, 2600, 0.98);
            c.Strike(0.200, kLatch, 990, 0.42, 3000, 0.86);
            c.Strike(0.262, kLatch, 1320, 0.46, 3600, 0.92);
            c.Vent(0.24, 0.74, 3000 * pitch, 0.16);
            wet = 0.62, room = 0.72;
            break;
        case Event::StillOpen:
            c.Strike(0.0, kBlock, 500, 0.028, 5500, 0.75);
            c.Thump(0.0, 160, 92, 0.020, 0.42 * deep);
            c.Strike(0.070, kCasing, 640, 0.050, 4200, 0.62);
            c.Strike(0.150, kCasing, 820, 0.055, 4600, 0.74);
            wet = 0.25, room = 0.28;
            break;
        default: return {};
    }
    return c.Finish(wet, room, PeakOf(e));
}

}  // namespace rv::reload::synth
