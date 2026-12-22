#pragma once
// What the hand with the blade feels (docs/BLADE.md "Sound and feel"); the times are the sounds' (BladeSynth.h).
// Pure: carry_sound_selftest.
#include <algorithm>

#include "blade/BladeSynth.h"
#include "blade/BladeVoice.h"
#include "reload/ReloadFeel.h"

namespace rv::blade {

namespace feel {
using reload::Pulse;
inline constexpr Pulse kIgnite[] = {{0, 50, 1.00f, 0}, {58, 90, 0.50f, 70}, {155, 130, 0.36f, 80}, {290, 130, 0.22f, 90}};
inline constexpr Pulse kHit[] = {{0, 95, 1.00f, 50}, {100, 80, 0.60f, 80}, {185, 120, 0.30f, 80}};
inline constexpr Pulse kOut[] = {{0, 60, 0.35f, 60}, {65, 120, 0.16f, 50}, {300, 25, 0.30f, 0}};
inline constexpr Pulse kRefused[] = {{0, 14, 0.40f, 0}, {62, 12, 0.25f, 0}};
}  // namespace feel

// A swing has none of its own: the hum grows with it.
inline reload::Pattern FeelOf(synth::Cue c) {
    using reload::feel::Of;
    switch (c) {
        case synth::Cue::Ignite: return Of(feel::kIgnite);
        case synth::Cue::Hit: return Of(feel::kHit);
        case synth::Cue::Out: return Of(feel::kOut);
        case synth::Cue::Refused: return Of(feel::kRefused);
        default: return {};
    }
}

// The lit blade in the hand: hardly there at rest (a Touch controller gives little under 0.05), a third of all it has in
// a full swing, more while it burns through something.
inline float HumFeel(const HumTarget& h) {
    if (!h.alive || h.lit <= 0) return 0;
    return std::min(1.0f, h.lit * (0.055f + 0.29f * h.swing * h.swing) + 0.30f * h.burn);
}

}  // namespace rv::blade
