#pragma once
// Manual reloads: the magazines that hang at the hips (docs/RELOAD.md "The magazines at the hips"): where, whose, and how
// bright. While an arm weapon needs one, a magazine for it hangs at each hip and glows orange, slowly pulsing; steady and
// brighter as a hand, or the gun's own well, comes near; gone from the hip it was taken from.
//
// The place goes with the player's body (ReloadFlow.h's BodyFrame, the one that says what "at a hip" is), not with a
// controller. It is not the hip joint itself: a picture of the game's ends some 42 degrees under the middle of the view, and
// what hangs at the joint is out of it even for eyes on the floor. Higher and ahead of it, it comes into the picture at some
// 40 degrees down, which is how far the player looked down for all four takes of run71, and stays out of it looking ahead.
//
// Words (rubiconvr_reload.txt):
//   rack need|always|off      need: only while one is needed, glowing. always: plain ones as well, without a glow. off: none
//   rack_at OUT LIFT AHEAD    cm: sideways from the middle, above the hip joint, ahead of it (22 18 30): the magazine's mouth
// Pure: magazine_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "body/VrikMath.h"
#include "reload/ReloadTypes.h"

namespace rv::reload {

enum class RackShow : uint8_t { Off, Need, Always };

struct RackWords {
    RackShow show = RackShow::Need;
    float out = 22, lift = 18, ahead = 30;
};

inline constexpr float kRackLean = 25.0f;    // degrees the mouth leans ahead: as a gun held low has its well
inline constexpr float kRackInward = 10.0f;  // ... and toward the eyes
inline constexpr float kRackGrip = 10.0f;    // cm under the mouth: where a hand takes it
inline constexpr float kRackTall = 12.0f;    // cm: the part of it a gun's well can meet
inline constexpr float kRackFar = 38.0f, kRackNear = 20.0f;  // cm: a hand's way from noticed to there
inline constexpr float kRackPulse = 1.7f;    // s
inline constexpr float kRackLow = 0.42f, kRackHigh = 0.72f;  // the pulse's ends; a hand there: 1
inline constexpr float kRackIn = 0.25f, kRackOut = 0.30f;    // s to come and to go

// What the picture needs, from the arms' thread.
struct RackSide {
    Place at;                 // the mouth, z the way in, in the AC's own space; not ok: not known
    Arm weapon = Arm::Right;  // whose magazine
    float solid = 0;          // 0: none
    float glow = 0;           // 0: plain, 1: as bright as it gets
};
// The part of a weapon whose turn it is to be pressed (PartGlow.h). Never while that weapon still wants a magazine.
struct PartLight {
    int at = -1;              // which of its plan's; -1: none
    uint32_t weapon = 0;
    float solid = 0, glow = 0;
};
struct Racks {
    RackSide side[kArms];     // 0: the left hip's
    PartLight part[kArms];    // by the arm that has the weapon
    float onGun = 1;          // how far the magazine on its way belongs to the gun (Flow::own: it starts at the hip)
};

// Where one hangs: cm from the neck, x right, y up, z ahead, with straight unit axes.
struct RackPose {
    V3 mouth, into, along;    // into: out of its mouth, the way it goes in. along: the way its rounds point
    V3 Grip() const { return mouth - into * kRackGrip; }
};
inline RackPose RackAt(const RackWords& w, float hipDown, float hipBack, int side) {
    const float s = side == 0 ? -1.0f : 1.0f;
    const float lean = kRackLean * vrik::kRad, in = kRackInward * vrik::kRad;
    RackPose p;
    p.mouth = {s * w.out, -hipDown + w.lift, -hipBack + w.ahead};
    p.into = {-s * std::sin(in), std::cos(in) * std::cos(lean), std::cos(in) * std::sin(lean)};
    p.along = V3{0, 0, 1} - p.into * p.into.z;
    vrik::Unit(&p.along);
    return p;
}

// A place to the nearest point of the magazine between its mouth and `tall` under it, in any unit.
inline float ToRack(V3 at, V3 mouth, V3 into, float tall) {
    const V3 d = at - mouth;
    return vrik::Len(d - into * std::clamp(vrik::Dot(d, into), -tall, 0.0f));
}

// 1: there, 0: not near.
inline float RackNearness(float cm) { return std::clamp((kRackFar - cm) / (kRackFar - kRackNear), 0.0f, 1.0f); }

// The two lights.
class RackLights {
public:
    void Reset() { *this = RackLights{}; }
    // The magazine of this hip is in the hand, or on its way into the gun, from this step on.
    void Taken(int side) { solid_[side] = 0; }
    // `need`: the arm's weapon wants a magazine that nobody has yet. `reached`: how near a hand, or a gun for its own, is.
    void Step(const bool need[kArms], const float reached[kArms], RackShow show, float dt, Racks* out) {
        time_ = std::fmod(time_ + dt, kRackPulse);
        const float pulse = kRackLow + (kRackHigh - kRackLow) * Wave();
        for (int i = 0; i < kArms; ++i) {
            // A hand loads the other arm's weapon, so that one's hangs at its own hip; both are for the only one in need.
            const int other = 1 - i;
            const bool wanted = need[0] || need[1];
            if (wanted) weapon_[i] = need[other] ? other : i;
            const float to = show == RackShow::Always || (show == RackShow::Need && wanted) ? 1.0f : 0.0f;
            solid_[i] = Toward(solid_[i], to, dt / (to > solid_[i] ? kRackIn : kRackOut));
            near_[i] = Toward(near_[i], reached[i], dt / 0.12f);
            const float glow = wanted ? pulse + (1 - pulse) * near_[i] : 0.0f;
            glow_[i] = Toward(glow_[i], glow, dt / (glow > glow_[i] ? kRackIn : kRackOut));
            RackSide& s = out->side[i];
            s.weapon = static_cast<Arm>(weapon_[i]);
            s.solid = show == RackShow::Off ? 0 : solid_[i];
            s.glow = glow_[i];
        }
    }

    // The pulse now, 0 to 1.
    float Wave() const { return 0.5f - 0.5f * std::cos(6.2831853f * time_ / kRackPulse); }

private:
    static float Toward(float v, float to, float step) { return v < to ? std::min(to, v + step) : std::max(to, v - step); }
    float time_ = 0;
    float solid_[kArms] = {}, near_[kArms] = {}, glow_[kArms] = {};
    int weapon_[kArms] = {1, 0};
};

}  // namespace rv::reload
