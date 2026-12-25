#pragma once
// What the hand with the blade feels (docs/BLADE.md "Sound and feel"); the times are the sounds' (BladeSynth.h).
// Pure: carry_sound_selftest.
#include <algorithm>
#include <cmath>

#include "blade/BladeRide.h"
#include "blade/BladeSynth.h"
#include "blade/BladeVoice.h"
#include "reload/ReloadFeel.h"

namespace rv::blade {

namespace feel {
using reload::Pulse;
inline constexpr Pulse kIgnite[] = {{0, 50, 1.00f, 0}, {58, 90, 0.50f, 70}, {155, 130, 0.36f, 80}, {290, 130, 0.22f, 90}};
// After run67 (the owner: "it needs to feel more satisfying, maybe some vibration"): the swing kicks as it is counted, a hit is a
// thump, a gap and a second thump that rolls out, and the other hand gets its share of it. A kill rolls on.
inline constexpr Pulse kSwing[] = {{0, 45, 0.90f, 120}};
inline constexpr Pulse kStab[] = {{0, 28, 0.55f, 0}, {30, 50, 1.00f, 90}, {85, 70, 0.35f, 90}};  // the push, then the arm's stop
inline constexpr Pulse kHit[] = {{0, 70, 1.00f, 50}, {95, 110, 1.00f, 50}, {205, 110, 0.60f, 70}, {315, 170, 0.28f, 80}};
inline constexpr Pulse kHitOther[] = {{0, 70, 0.70f, 50}, {95, 110, 0.55f, 60}, {205, 110, 0.25f, 80}};
inline constexpr Pulse kKill[] = {{0, 80, 1.00f, 50}, {110, 130, 1.00f, 50}, {270, 180, 0.85f, 60}, {450, 220, 0.50f, 70}, {670, 280, 0.24f, 80}};
inline constexpr Pulse kBoost[] = {{0, 80, 0.75f, 60}, {80, 150, 0.42f, 80}};
inline constexpr Pulse kOut[] = {{0, 60, 0.35f, 60}, {65, 120, 0.16f, 50}, {300, 25, 0.30f, 0}};
inline constexpr Pulse kRefused[] = {{0, 14, 0.40f, 0}, {62, 12, 0.25f, 0}};
}  // namespace feel

inline reload::Pattern FeelOf(synth::Cue c) {
    using reload::feel::Of;
    switch (c) {
        case synth::Cue::Ignite: return Of(feel::kIgnite);
        case synth::Cue::Swing: return Of(feel::kSwing);
        case synth::Cue::Stab: return Of(feel::kStab);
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
    return std::min(1.0f, h.lit * (0.055f + 0.45f * h.swing * h.swing) + 0.30f * h.burn);
}

// The blade held in something, an enemy or the ground: it saws. A shake that comes and goes 11 times a second, never evenly, in the hand
// with the blade; `grind` 0..1 how hard (sparks/SparkStory.h). It never stops while the blade is in, so it is not taken for a hit.
inline float GrindFeel(float grind, uint64_t now) {
    if (!(grind > 0)) return 0;
    const float t = static_cast<float>(now % 60000) * 0.001f, saw = 0.5f + 0.5f * std::sin(69.1f * t + 1.6f * std::sin(17.0f * t));
    return std::min(grind, 1.0f) * (0.24f + 0.42f * saw);
}

// Both hands while a swing carries the AC to the enemy: it grows with the way, so the hit comes at its top; and the assault
// boost under everything, low enough to be flown for minutes.
inline float PullFeel(float share) { return share < 0 ? 0.0f : 0.35f + 0.50f * std::min(share, 1.0f); }
inline constexpr float kBoostFeel = 0.13f;

}  // namespace rv::blade
