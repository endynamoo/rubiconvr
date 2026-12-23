#pragma once
// Manual reloads: the glow on a weapon's own part (docs/RELOAD.md "The part to press"). The owner: "The part that needs to be
// pressed to reload should also be highlighted like that when it's empty", "After the mag goes in". So the eye is led from one
// thing to the next: gun empty, the hips' magazines glow (HipRack.h); magazine in, they are gone and the part to work glows, bright
// at once and brighter as the palm comes near; part shut, nothing does. Of several parts only the one whose turn it is.
//
// The game's mesh is not known here, so it is a plate of our own round the part, and of that only its outline and a soft
// glow: no face over the game's. The plate hangs on the part's bone as the game has it now, whoever moves it: our hold, the
// hand, the game's own reload, or the kick of a shot. There is no clock in here.
//
// How large? The plan knows the bone and its way, not the part. The one part ever measured is the rifle 10020100's cover, by
// run71's picture and the gun's pose in its trace, to some 5 cm: 2.94 m long, 0.34 wide, 0.27 thick. Its row is below. Another
// weapon's cover, a part that lifts off the gun and is pressed back, gets the same plate, as long as twice the reach of that
// gun's bones along the barrel, which is right for the rifle and A GUESS for all others. What only slides, is pulled, turned or
// touched: a small one where the hand meets it, A GUESS too.
//
// Words (rubiconvr_reload.txt):
//   part_glow on|off                                       (on)
//   part_box LENGTH WIDE THICK [AHEAD OUT]                 every weapon's plate, metres of the AC's: its size; then its middle, from
//                                                          where a hand meets the part when it is shut: ahead, and out of the gun
//   part_box id N LENGTH WIDE THICK [AHEAD OUT]            the weapon with that id
// Pure: magazine_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "body/BodyPose.h"
#include "body/VrikMath.h"
#include "reload/HipRack.h"
#include "reload/PartTypes.h"
#include "reload/ReloadTypes.h"

namespace rv::reload {

struct PartBox {
    float length = 0, wide = 0, thick = 0;  // metres; length 0: worked out from the plan
    float ahead = 0, out = 0;
};
struct PartBoxRow {
    uint32_t weapon = 0;
    PartBox box;
    int bone = -1;  // -1: whichever it is
};
inline constexpr PartBoxRow kPartBoxes[] = {{10020100, {2.94f, 0.34f, 0.27f, 0.34f, 0.235f}, 6}};

inline constexpr float kPartLine = 0.032f;   // metres: the outline, as wide as the magazines'
inline constexpr float kPartHalo = 0.55f;    // metres beside it that glow
inline constexpr float kPartHidden = 0.45f;  // how solid behind the gun itself, or a hand
inline constexpr float kPartLifts = 0.1f;    // metres out of the gun: a cover, not a bolt
inline constexpr float kPartFarthest = 8.0f; // metres from the weapon bone: further out is no part of this gun

// What the picture knows of an arm's part this frame, beside its light (Racks::part).
struct PartNow {
    bool ok = false;
    PartStep step;       // the plan's
    float reach = 0;     // metres along the barrel from the gun's hindmost bone to its foremost
    body::Xf bone;       // the part's bone as the game has it now, in the weapon's frame
};

// No size of its own: by what the plan says.
inline PartBox GuessBox(const PartStep& s, float reach) {
    const V3 way = s.open.t - s.shut.t;
    if (s.kind != PartKind::Press || s.tap || !(way.y * way.y + way.z * way.z > kPartLifts * kPartLifts)) return {0.55f, 0.34f, 0.34f, 0, 0};
    const float length = std::clamp(std::isfinite(reach) ? 2 * reach : 0.0f, 0.8f, 3.2f);
    return {length, 0.34f, 0.27f, 0.115f * length, 0.235f};
}

// The plate's middle and axes in the weapon's frame now: y along the barrel, z out of the gun. Not ok: no place to be sure of.
inline Place PlateAt(const PartNow& p, Arm arm, const PartBox& box) {
    using camwrite::Cross;
    using vrik::Finite, vrik::FromAxes, vrik::Len, vrik::QConj, vrik::Rot, vrik::Unit, vrik::UnitOr;
    Place o;
    const PartStep& s = p.step;
    if (!p.ok || !Finite(s.touch) || !Finite(s.shut.t) || !Finite(s.open.t) || !Finite(p.bone.t) || Len(p.bone.t) > kPartFarthest) return o;
    const auto turnOf = [](const body::Xf& x) { return FromAxes(UnitOr(x.r0, {1, 0, 0}), UnitOr(x.r1, {0, 1, 0}), UnitOr(x.r2, {0, 0, 1})); };
    const stereo::Quat shut = turnOf(s.shut), open = turnOf(s.open), now = turnOf(p.bone);
    // From a point of the part while it is open to the same one while it is shut, and as it is now.
    const V3 on = s.shut.t + Rot(shut, Rot(QConj(open), s.touch - s.open.t));
    // Out of the gun: the way it opens, across the barrel; for one that only slides along it, the side of the barrel it lies on.
    const V3 barrel{1, 0, 0};
    const auto across = [&](V3 v) { return V3{0, v.y, v.z}; };
    V3 out = across(s.open.t - s.shut.t);
    if (Len(out) < kPartLifts) out = across(on);
    if (Len(out) < 0.1f) out = {0, arm == Arm::Left ? -1.0f : 1.0f, 0};
    Unit(&out);
    const V3 middle = on + barrel * box.ahead + out * box.out;
    const auto moved = [&](V3 v) { return Rot(now, Rot(QConj(shut), v)); };
    o.pos = p.bone.t + moved(middle - s.shut.t);
    o.y = moved(barrel);
    o.z = moved(out);
    o.x = Cross(o.y, o.z);
    o.ok = Finite(o.pos) && Len(o.pos) < 2 * kPartFarthest;
    return o;
}
// Its size along those axes.
inline V3 PlateSize(const PartBox& b) { return {b.wide, b.length, b.thick}; }

// ---- The light ------------------------------------------------------------------------------------------------------------

inline constexpr float kPartFar = 30.0f, kPartNear = 8.0f;    // cm: the palm's way from noticed to there
inline constexpr float kPartLow = 0.70f, kPartHigh = 0.90f;   // the pulse's ends: brighter than a magazine nobody reaches for
inline constexpr float kPartIn = 0.15f;                       // s to come. It goes at once: shut is shut

class PartLights {
public:
    void Reset() { *this = PartLights{}; }
    // `at`: the part whose turn it is, -1: none. `cm`: the palm to it, -1: not known. `wave`: RackLights::Wave, so all pulse as one.
    void Step(const int at[kArms], const uint32_t weapon[kArms], const float cm[kArms], const bool touched[kArms], float wave, float dt, PartLight out[kArms]) {
        for (int i = 0; i < kArms; ++i) {
            if (at[i] != at_[i]) solid_[i] = near_[i] = 0;
            at_[i] = at[i];
            out[i] = PartLight{};
            if (at[i] < 0) continue;
            solid_[i] = std::min(1.0f, solid_[i] + dt / kPartIn);
            const float reached = touched[i] ? 1.0f : cm[i] < 0 ? 0.0f : std::clamp((kPartFar - cm[i]) / (kPartFar - kPartNear), 0.0f, 1.0f);
            near_[i] += std::clamp(reached - near_[i], -dt / 0.12f, dt / 0.12f);
            const float pulse = kPartLow + (kPartHigh - kPartLow) * wave;
            out[i].at = at[i];
            out[i].weapon = weapon[i];
            out[i].solid = solid_[i];
            out[i].glow = pulse + (1 - pulse) * near_[i];
        }
    }

private:
    int at_[kArms] = {-1, -1};
    float solid_[kArms] = {}, near_[kArms] = {};
};

}  // namespace rv::reload
