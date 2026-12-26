#pragma once
// Where the sign of a gun stands (docs/RELOAD.md "The sign at the gun"): beside the gun, on the outer side of it as the pilot sees it, a little
// nearer to the eyes than the gun, turned to the pilot and upright. It goes with the gun, not with the head.
//
// Two things it must not do. It must not be in the way: in the middle of the view, and wherever a gun is aimed at, it fades. And it must not be
// where nobody sees it: hands that rest hold their guns 50 to 75 degrees under the horizon (runs 85 to 96: half of the time), and a picture of the
// game's ends 42 degrees down. So a gun that is out of the picture leaves its sign at the edge nearest to it, inside of what a headset shows
// both eyes. There it goes with the head; it is softly held, so nothing jumps as the gun comes up.
//
// Places are the game's world, metres; angles are degrees from the middle of the view. Pure: reload_sign_selftest.
#include <algorithm>
#include <cmath>

#include "body/VrikMath.h"
#include "reload/ReloadTypes.h"

namespace rv::reload::sign {

// Between the eyes.
struct Sight {
    V3 eye, right{1, 0, 0}, up{0, 1, 0}, forward{0, 0, 1};
    float tanH = 1, tanV = 1;
};
struct GunAt {
    bool ok = false;
    V3 grip;         // the weapon bone
    V3 up{0, 1, 0}, forward{0, 0, 1};  // forward along the barrel
};
struct Where {
    bool ok = false;
    V3 at, x{1, 0, 0}, y{0, 1, 0};  // its middle, and its own axes
    float half = 0;  // metres: half its height
    float keep = 1;  // how much of it may be seen there
    bool edge = false;
};

inline constexpr float kBack = 0.25f, kOver = 0.35f;     // the gun's back, from its bone: behind the grip, above it
inline constexpr float kBeside = 0.95f;                  // from there outward: clear of a rifle seen from behind
inline constexpr float kHalf = 0.40f;                    // 10 cm across, for the pilot: the palm of a hand
inline constexpr float kNearer = 0.90f;                  // of the gun's distance: before it, not in it
inline constexpr float kLeastDeg = 4.2f, kMostDeg = 6.2f;  // half its height as the pilot sees it, whatever the arm does
inline constexpr float kNearest = 2.0f, kFarthest = 5.0f;  // from the eyes: a quarter of a metre and 60 cm, for the pilot
// The edge: as far out as it goes, and how softly it stops there.
inline constexpr float kSideDeg = 33, kDownDeg = 30, kUpDeg = 24, kSoftDeg = 4;
inline constexpr float kInside = 0.95f;                  // of the picture: all of it is in there
inline constexpr float kRestDeg = 28;                    // where the sign of a gun that hangs straight down is: sideways
// What must stay free.
inline constexpr float kMiddleDeg = 10;                  // the middle 20 degrees
inline constexpr float kFadeDeg = 5;                     // ... over which it goes
inline constexpr float kLineDeg = 1.5f, kLineFade = 3;   // beside a line of fire
inline constexpr float kAimedAt = 60;                    // metres before the gun
inline constexpr float kAimsWithin = 26;                 // a gun that points further from where the pilot looks is not aimed

inline float SmoothTo(float from, float to, float v) {
    const float t = std::clamp((v - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}
// Never past `most`, and slower and slower over the last `soft` before it.
inline float Held(float v, float most, float soft) {
    const float from = most - soft;
    return v <= from ? v : from + soft * (1 - std::exp(-(v - from) / soft));
}
inline float DegBetween(V3 a, V3 b) { return std::atan2(vrik::Len(vrik::Cross(a, b)), vrik::Dot(a, b)) / vrik::kRad; }

// `scale`: the picture's own size (SizeOf). `words`: the word `size`.
inline Where PlaceOf(const GunAt gun[kArms], int arm, const Sight& s, float scale, float words, bool edge) {
    using vrik::Dot, vrik::Finite, vrik::Len, vrik::UnitOr;
    Where w;
    const GunAt& g = gun[arm];
    if (!g.ok || !Finite(g.grip) || !Finite(g.forward) || !Finite(g.up)) return w;
    const float side = arm == static_cast<int>(Arm::Left) ? -1.0f : 1.0f;
    const V3 back = g.grip - g.forward * kBack + g.up * kOver, to = back - s.eye;
    const float far_ = Len(to);
    if (!(far_ > 0.05f) || far_ > 60) return w;
    // Outward as seen from the eyes and level: the same when the head turns or the gun rolls.
    const V3 way = to * (1 / far_), out = UnitOr(vrik::Cross({0, 1, 0}, way), s.right);
    const V3 seen = to + out * (side * kBeside);
    const float x = Dot(seen, s.right), y = Dot(seen, s.up), z = Dot(seen, s.forward);
    float across = std::atan2(x * side, z) / vrik::kRad;  // outward is over 0, for either hand
    float up = std::atan2(y, std::hypot(x, z)) / vrik::kRad;
    if (across < -90) across += 360;  // behind the pilot, on whatever side: its own edge
    const float distance = std::clamp(far_ * kNearer, kNearest, kFarthest);
    const float halfDeg = std::clamp(std::atan(kHalf / distance) / vrik::kRad, kLeastDeg, kMostDeg) * scale * words;
    // Straight under the eyes sideways means nothing.
    const float hangs = SmoothTo(50, 74, -up);
    across += (kRestDeg - across) * hangs;
    const float sideMost = std::min(kSideDeg, std::atan(kInside * s.tanH) / vrik::kRad - halfDeg);
    const float held = across < 0 ? -Held(-across, sideMost, kSoftDeg) : Held(across, sideMost, kSoftDeg);
    // A flat picture's lower corners are nearer than its lower edge.
    const float corner = std::cos((std::min(std::fabs(held), sideMost) + halfDeg) * vrik::kRad);
    const float downMost = std::min(kDownDeg, std::atan(kInside * s.tanV * corner) / vrik::kRad - halfDeg), upMost = std::min(kUpDeg, downMost);
    w.edge = across > sideMost || across < -sideMost || -up > downMost || up > upMost;
    if (edge) {
        across = held;
        up = up < 0 ? -Held(-up, downMost, kSoftDeg) : Held(up, upMost, kSoftDeg);
    }
    const float a = across * side * vrik::kRad, e = up * vrik::kRad;
    const V3 look = s.right * (std::sin(a) * std::cos(e)) + s.up * std::sin(e) + s.forward * (std::cos(a) * std::cos(e));
    w.at = s.eye + look * distance;
    // Upright; for eyes that look straight down, as the head is.
    const V3 level = vrik::Cross({0, 1, 0}, look) + s.right * (0.3f * look.y * look.y);
    w.x = UnitOr(level - look * Dot(level, look), s.right);
    w.y = vrik::Cross(look, w.x);
    w.half = distance * std::tan(halfDeg * vrik::kRad);
    // What must stay free: its nearest edge counts.
    w.keep = SmoothTo(kMiddleDeg - kFadeDeg, kMiddleDeg, DegBetween(look, s.forward) - halfDeg);
    for (int i = 0; i < kArms; ++i) {
        if (!gun[i].ok) continue;
        const V3 line = gun[i].grip + gun[i].forward * kAimedAt - s.eye;
        const float aimed = 1 - SmoothTo(kAimsWithin - 6, kAimsWithin, DegBetween(line, s.forward));
        if (aimed > 0) w.keep *= 1 - aimed * (1 - SmoothTo(kLineDeg, kLineDeg + kLineFade, DegBetween(line, look) - halfDeg));
    }
    w.ok = Finite(w.at) && std::isfinite(w.half) && w.half > 0 && std::isfinite(w.keep);
    return w;
}

}  // namespace rv::reload::sign
