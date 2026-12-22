#pragma once
// The weapon's part on top as a SLIDE (docs/RELOAD-PARTS.md "The slide"). The owner, 2026-12-22, after pressing the rifle's raised
// cover shut: "keep the rack on there instead of it expanding and make the animation a simple rack pull and release".
//
// So where the game's own reload lifts a cover off the gun and lays it down again, ours keeps it at home the whole time; the
// magazine in, the player takes hold of it, pulls it straight back along the barrel and lets go: it springs home, loaded. That
// is what a bolt does already (PartKind::Pull, PartWork.h), so a plan's one part to press is handed out as one to pull; the plan
// itself, as it was learned and is kept in the file, stays the game's. `slide off` in rubiconvr_reload.txt: as the game has it.
//
// Pure: part_plan_selftest.
#include <algorithm>
#include <cmath>

#include "body/VrikMath.h"
#include "reload/PartTypes.h"

namespace rv::reload {

inline constexpr float kSlideMost = 0.45f;   // metres of the AC's it is pulled at most: 5.5 cm of the player's hand
inline constexpr float kSlideLeast = 0.25f;  // ... and at least: 3 cm

// The plan as the hands, the hold and the glow have it. Only a weapon with one part to press; a plan of several, a lever, a
// bolt and a part too short to move stay as they are.
inline WeaponPlan AsSlide(WeaponPlan p) {
    using stereo::Quat;
    if (!p.ok || p.parts != 1) return p;
    PartStep& s = p.part[0];
    if (s.kind != PartKind::Press || s.tap || !vrik::Finite(s.touch) || !vrik::Finite(s.open.t) || !vrik::Finite(s.shut.t) || !std::isfinite(s.travel)) return p;
    const auto turnOf = [](const body::Xf& x) { return vrik::FromAxes(vrik::UnitOr(x.r0, {1, 0, 0}), vrik::UnitOr(x.r1, {0, 1, 0}), vrik::UnitOr(x.r2, {0, 0, 1})); };
    // Where the hand meets it at home: the touched place, carried there.
    const V3 on = s.shut.t + vrik::Rot(turnOf(s.shut), vrik::Rot(vrik::QConj(turnOf(s.open)), s.touch - s.open.t));
    const V3 back{-1, 0, 0};  // x is along the barrel, for either arm
    s.kind = PartKind::Pull;
    s.along = back;
    s.travel = std::clamp(s.travel, kSlideLeast, kSlideMost);
    s.open = s.shut;
    s.open.t = s.shut.t + back * s.travel;
    s.touch = on + back * s.travel;  // a Pull's: where the hand has it when it is all the way out
    s.turnDeg = 0;
    return p;
}

}  // namespace rv::reload
