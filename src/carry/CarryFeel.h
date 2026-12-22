#pragma once
// What the hand feels at a holster (docs/HOLSTERS.md "Sound and feel"); the times are the sounds' (CarrySynth.h).
// Pure: carry_sound_selftest.
#include "carry/CarryTypes.h"
#include "reload/ReloadFeel.h"

namespace rv::carry {

namespace feel {
using reload::Pulse;
inline constexpr Pulse kNear[] = {{0, 14, 0.22f, 0}};
inline constexpr Pulse kStowed[] = {{0, 18, 0.60f, 0}, {22, 85, 1.00f, 60}, {120, 170, 0.20f, 50}, {395, 35, 0.40f, 0}};
inline constexpr Pulse kDrawn[] = {{0, 50, 0.85f, 70}, {56, 25, 0.60f, 0}, {90, 130, 0.18f, 90}};
inline constexpr Pulse kRefused[] = {{0, 30, 0.45f, 0}, {150, 30, 0.40f, 0}};
// With the recorded sounds (sound/Pack.h): the blows are theirs. The clamp takes hold a tenth of a second after its first touch.
inline constexpr Pulse kRecStowed[] = {{0, 18, 0.45f, 0}, {42, 14, 0.30f, 0}, {94, 60, 1.00f, 60}, {160, 34, 0.65f, 0}, {202, 40, 0.50f, 70}, {250, 100, 0.18f, 50}};
inline constexpr Pulse kRecDrawn[] = {{0, 50, 0.90f, 70}, {66, 22, 0.50f, 0}, {98, 16, 0.40f, 0}, {118, 100, 0.18f, 90}};
}  // namespace feel

inline reload::Pattern FeelOf(Event e) {
    using reload::feel::Of;
    switch (e) {
        case Event::Near: return Of(feel::kNear);
        case Event::Stowed: return Of(feel::kStowed);
        case Event::Drawn: return Of(feel::kDrawn);
        case Event::Refused: return Of(feel::kRefused);
        default: return {};
    }
}
inline reload::Pattern RecordedFeelOf(Event e) {
    using reload::feel::Rec;
    return e == Event::Stowed ? Rec(feel::kRecStowed) : e == Event::Drawn ? Rec(feel::kRecDrawn) : FeelOf(e);
}

}  // namespace rv::carry
