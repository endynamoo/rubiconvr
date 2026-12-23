#pragma once

// How long a weapon is, from the dummy points of its own model (bridge/ModelPoints.h), for where it hangs on the back
// (carry/CarryPose.h): a long gun on a tank's low shoulders would go through the ground. Pure: carry_pose_selftest.
//
// - A gun's model looks along its -Z with its grip at the origin: so rifle 10020100 stands in the hand [live, runs 72 to 77]; that
//   the others do as well is a guess. Its end is the point furthest ahead: 3.58 m on that rifle [live, run71].
// - Any other weapon may stand in the hand in any way (the pulse blade's model is turned by 177 degrees [live]). So only how far its furthest
//   point is from its origin is taken, as if all of that hung straight down: it is never longer than that.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

#include "bridge/ModelPoints.h"
#include "camwrite/CamMath.h"

namespace rv::carry {

struct WeaponSize {
    bool known = false;
    bool gun = false;         // its end was seen ahead of the grip; else `end` is the most it can be
    camwrite::V3 end;         // in the barrel's frame, from the grip: ahead, toward its upper side, across
    int point = 0;            // which of its points
};

inline constexpr float kLeastWeapon = 0.3f, kMostWeapon = 9.0f;  // metres ahead of the grip (marks at 10 to 40 m are no weapon's)
inline constexpr float kMostBeside = 1.5f;                       // a gun's end lies no further off the line than this

inline WeaponSize SizeOfWeapon(const bridge::ModelPiece& p, bool gun) {
    WeaponSize r;
    float most = kLeastWeapon;
    for (const bridge::ModelPoint& q : p.points) {
        const float beside = std::hypot(q.at[0], q.at[1]), ahead = -q.at[2], off = std::hypot(beside, ahead);
        const float reach = gun ? ahead : off;
        // (Written so that a number that is none is refused.)
        if (!(off < kMostWeapon) || !(reach > most) || (gun && !(beside < kMostBeside))) continue;
        most = reach;
        r.known = true;
        r.gun = gun;
        r.point = q.id;
        r.end = gun ? camwrite::V3{ahead, q.at[1], q.at[0]} : camwrite::V3{off, 0, 0};
    }
    return r;
}

// One hand's, looked at a few times a second until two looks on end agree (a weapon that is just being put together has its
// bones anywhere); then not again until another weapon is there.
class SizeWatch {
public:
    static constexpr int kTries = 60;         // a quarter of a second apart
    static constexpr float kSame = 0.01f;     // metres

    // Whether this look's points are wanted: `weapon` the game's id, `model` where its model is. A look that saw neither (0) says
    // nothing about the one that is known.
    bool Wants(int weapon, uint64_t model, bool gun) {
        if (!weapon || !model) return false;
        if (weapon != weapon_ || model != model_ || gun != gun_) {
            *this = SizeWatch{};
            weapon_ = weapon;
            model_ = model;
            gun_ = gun;
        }
        return !done_ && tries_ < kTries;
    }
    // The points, or null when they could not be read. True once: Now() is known from here on.
    bool Look(const bridge::ModelPiece* p) {
        ++tries_;
        const WeaponSize s = p ? SizeOfWeapon(*p, gun_) : WeaponSize{};
        done_ = s.known && last_.known && camwrite::Len(s.end - last_.end) <= kSame;
        last_ = s;
        return done_;
    }
    WeaponSize Now() const { return done_ ? last_ : WeaponSize{}; }
    bool GaveUp() const { return !done_ && tries_ >= kTries; }

private:
    int weapon_ = 0, tries_ = 0;
    uint64_t model_ = 0;
    bool gun_ = false, done_ = false;
    WeaponSize last_;
};

inline std::string SizeText(const WeaponSize& s) {
    if (!s.known) return "how long it is, is not known";
    char t[128];
    std::snprintf(t, sizeof(t), s.gun ? "%.2f m from its grip to its end (its point %d)" : "at most %.2f m long (its point %d)", s.end.x, s.point);
    return t;
}

}  // namespace rv::carry
