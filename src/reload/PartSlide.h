#pragma once
// Which part of a weapon is its RACK (docs/RACK.md). The owner, 2026-12-22, after pressing the rifle's raised cover shut: "keep
// the rack on there instead of it expanding and make the animation a simple rack pull and release".
//
// So where the game's own reload lifts a cover off the gun and lays it down again, ours keeps it at home the whole time; the
// magazine in, the player takes hold of it, pulls it straight back along the barrel and lets go: it springs home, loaded. That
// is what a bolt does already (PartKind::Pull, PartWork.h), so a plan is handed out with ONE part to pull, its last:
//
//   1. one the game itself draws back and lets go once the magazine is in: as the game has it;
//   2. else what it opens and shuts on top of the gun or at its side, the one furthest out from the barrel's line: straight back,
//      as far as every shot throws it, which cannot leave the gun nor cut into it (not known: 0.3 m, a guess);
//   3. else, when its reload opens nothing, the slide its shots show;
//   4. else none, and the plan stays as it is: the magazine loads it, or the part under the barrel is pressed.
//
// What TURNS has to stand open for the magazine: it stays the player's to shut, before the rack. All else stays at home, held
// there (WeaponPlan::still), a bolt that the game would cycle meanwhile too. The plan itself, as it was learned and is kept in the file, stays the game's. `slide off` in
// rubiconvr_reload.txt: as the game has it.
//
// Pure: reload_flow_selftest, part_plan_selftest.
#include <algorithm>
#include <cmath>
#include <utility>

#include "body/VrikMath.h"
#include "reload/PartTypes.h"

namespace rv::reload {

inline constexpr float kSlideMost = 0.45f;   // metres of the AC's it is pulled at most: 5.5 cm of the player's hand
inline constexpr float kSlideLeast = 0.2f;   // ... and at least
inline constexpr float kSlideGuess = 0.3f;   // ... when no shot has shown it
inline constexpr float kDrawnBack = 0.7f;    // of a unit way: it goes back rather than up or out

// Where a hand meets the part when it is at home: the touched place, carried there.
inline V3 TouchedAtHome(const PartStep& s) {
    const auto turnOf = [](const body::Xf& x) { return vrik::FromAxes(vrik::UnitOr(x.r0, {1, 0, 0}), vrik::UnitOr(x.r1, {0, 1, 0}), vrik::UnitOr(x.r2, {0, 0, 1})); };
    return s.shut.t + vrik::Rot(turnOf(s.shut), vrik::Rot(vrik::QConj(turnOf(s.open)), s.touch - s.open.t));
}

inline PartStep RackOf(PartStep s, V3 on, float back) {
    const V3 way{-1, 0, 0};  // x is along the barrel, for either arm
    s.kind = PartKind::Pull;
    s.along = way;
    s.travel = std::clamp(back > 0 ? back : kSlideGuess, kSlideLeast, kSlideMost);
    s.open = s.shut;
    s.open.t = s.shut.t + way * s.travel;
    s.touch = on + way * s.travel;  // a Pull's: where the hand has it when it is all the way out
    s.turnDeg = 0;
    s.tap = false;
    return s;
}

// The plan as the hands, the hold and the glow have it.
inline WeaponPlan AsSlide(const WeaponPlan& p, Arm arm) {
    if (!p.ok || p.parts < 0 || p.parts > kMostParts) return p;
    WeaponPlan out = p;
    if (p.parts == 0) {
        if (p.slideBone < 0 || !vrik::Finite(p.slideAt.t) || !(p.slideBack > 0)) return p;
        PartStep s;
        s.bone = p.slideBone;
        s.shut = p.slideAt;
        s.with = p.slideWith;
        s.back = p.slideBack;
        s.touchSure = 0.6f;
        out.part[out.parts++] = RackOf(s, s.shut.t, s.back);
        out.still = p.itsOwn & ~(1ull << s.bone | s.with);
        return out;
    }
    const V3 up{0, arm == Arm::Left ? -1.0f : 1.0f, 0};
    int rack = -1;
    float most = -1;
    for (int i = 0; i < p.parts; ++i) {
        const PartStep& s = p.part[i];
        if (!vrik::Finite(s.touch) || !vrik::Finite(s.open.t) || !vrik::Finite(s.shut.t) || !std::isfinite(s.travel)) return p;
        if (s.kind != PartKind::Press && s.kind != PartKind::Pull) continue;
        const V3 on = TouchedAtHome(s), off = V3{0, on.y, on.z} - up * 0.2f;  // from the barrel's line, some 0.2 over the bone
        const bool drawn = s.kind == PartKind::Pull && s.along.x < -kDrawnBack;
        if (!drawn && vrik::Dot(off, up) < -0.5f * vrik::Len(off)) continue;  // under the barrel
        const float is = vrik::Len(off) + (drawn ? 100.0f : 0.0f);
        if (is > most) most = is, rack = i;
    }
    if (rack < 0) return p;
    out.parts = 0;
    out.still = p.itsOwn;
    for (int i = 0; i < p.parts; ++i) {
        if (i == rack) continue;
        if (p.part[i].kind == PartKind::Turn) out.part[out.parts++] = p.part[i];
        else if (p.part[i].bone >= 0) out.still |= 1ull << (p.part[i].bone & 63) | p.part[i].with;
    }
    PartStep s = p.part[rack];
    if (s.kind == PartKind::Pull && s.along.x < -kDrawnBack) s.tap = false;  // the hand's way is long enough (hands::kRackHand)
    else s = RackOf(s, TouchedAtHome(s), s.back);
    out.part[out.parts++] = s;
    for (int i = out.parts; i < kMostParts; ++i) out.part[i] = PartStep{};
    return out;
}

}  // namespace rv::reload
