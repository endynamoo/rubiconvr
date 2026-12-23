#pragma once
// The reload of a weapon nobody has a plan of (docs/RELOAD-PARTS.md "Every gun"). A plan is learned from how a weapon's bones
// move (PartPlan.h), and some weapons give none: nothing on them moves, they have two magazines, a belt, a drum that turns, or
// their bones are not found. And the first time a weapon is emptied nothing is known of it yet. All of them get the same plain
// reload, so that there is one thing to learn and it always works: the magazine from the hip, then a rack on top of the gun,
// taken with the grip, pulled back and let go.
//
// That rack has no bone (WeaponPlan::plain, PartStep::bone -1). The hands and the glow have it as they have the rifle's; nothing
// is written into the game's bones, so its own animation goes on as the count lets it, and the last piece of the count brings the
// game's own closing with its sound (weaponammo::kPlainLast).
//
// Where it is, is a guess from where the model's bones lie at rest. The learned plan of the rifle 10020100 is the measure: its rack
// is 0.05 m ahead of and 0.55 m above the weapon bone.
//
// Pure: part_plan_selftest, reload_flow_selftest.
#include <algorithm>
#include <cmath>
#include <vector>

#include "body/BodyPose.h"
#include "reload/PartPlan.h"
#include "reload/PartSlide.h"
#include "reload/PartTypes.h"
#include "reload/ReloadTypes.h"

namespace rv::reload {

inline constexpr float kPlainAhead = 0.05f, kPlainUp = 0.55f;  // metres from the weapon bone: the rifle's rack
inline constexpr float kPlainSure = 0.3f;     // of the touched place: the zone round it is wider for that (PartWork.h Way)
// Bones that say how high the gun is: over the grip, near the barrel's line.
inline constexpr float kTopBehind = -0.6f, kTopAhead = 1.4f, kTopAside = 0.4f;
inline constexpr float kTopLow = 0.35f, kTopHigh = 0.9f;

// How high over the weapon bone the top of the gun is: its highest bone there, within reason. `rest`, `toWeapon`: watch::Rig's.
inline float TopOf(const std::vector<body::Xf>& rest, const body::Xf& toWeapon, bool measured, Arm arm) {
    float top = 0;
    for (const body::Xf& x : rest) {
        const V3 p = body::Compose(x, toWeapon).t;
        if (!measured || !body::Finite(p)) break;
        if (p.x >= kTopBehind && p.x <= kTopAhead && std::fabs(p.z) <= kTopAside) top = std::max(top, p.y * planning::UpOf(arm).y);
    }
    return top > 0 ? std::clamp(top, kTopLow, kTopHigh) : kPlainUp;
}

// The plan as the hands get it. `learned`: what the shelf has for this very weapon, already as a slide (PartSlide.h); not ok: none.
// Not ok comes back for a weapon that is not loaded by hand: nothing is ever asked of the hands for that one.
inline WeaponPlan ForHands(const WeaponPlan& learned, const Ammo& a, Arm arm, float top) {
    if (!a.ok || !a.weapon || !ByHand(a.feed)) return {};
    const bool known = learned.ok && learned.weapon == a.weapon;
    if (known && learned.parts > 0) return learned;
    WeaponPlan p;
    p.ok = p.plain = true;
    p.weapon = a.weapon;
    p.seconds = known ? learned.seconds : a.reloading && std::isfinite(a.total) ? std::clamp(a.total, 0.0f, 30.0f) : 0;
    p.closesAt = known ? learned.closesAt : 0;
    p.into = planning::UpOf(arm);
    p.parts = 1;
    PartStep s;
    s.shut.t = {kPlainAhead, top * planning::UpOf(arm).y, 0};
    s.touchSure = kPlainSure;
    p.part[0] = RackOf(s, s.shut.t, 0);
    return p;
}

}  // namespace rv::reload
