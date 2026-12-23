#pragma once
// Whose grip is it at a hip: the magazine's or the shoulder weapon's (docs/RELOAD.md "A small place to grab"). One hand's judge,
// the same in both flows that ask (ReloadFlow.h, carry/CarryFlow.h). Pure: reload_flow_selftest, reload_replay_selftest.
//
// The owner, 2026-12-22: "The hip magazine clips need smaller grab anchors so they dont squash shoulder fire shots". Until run78 any
// grip within 45 cm of a hip took a magazine while one was wanted. But the pilot's left hand RESTS in front of the belly, 28 to 47 cm
// from the hip, and squeezes there for the shoulder cannon: in runs 76 and 78, 24 of 32 "grabs" were such shots. 20 of them dropped the
// magazine again a moment later, four put it in by accident, and the cannon stayed silent.
//
// 19 real grabs (their magazine ended in the gun) against those 24, runs 71 to 78, places from the hand trace:
//                                             real                         squashed shots
//   from the magazine's place (below)         2 to 19 cm, half within 9    14 to 43 cm, half beyond 25
//   the eyes                                  21 to 59 degrees DOWN        20 of 24 within 10 of straight ahead
//   the hand within the last 0.8 s            went 9 to 29 cm              1 to 19, half under 9
// So a grip is the magazine's only
//   with the eyes down:   within `grab_size` of it, or up to kReachSeen further for a hand that moved
//   with the eyes ahead:  within `grab_size`, for a hand that just came there, however slowly: by feel, with the tick (`hint`)
// and for a moment (kReachStay) while the hand hovers. Everywhere else, and for a hand that lies there, the shoulder weapon has it at
// once. What the replay of those runs gives is in docs/RELOAD.md; the numbers here were set on the same runs. Not one of the 19 was
// made without looking, so the last rule is for those who never look down, and a guess: it asks for the exact spot.
//
// THE PLACE is the middle of the real grabs, 24 out, 42 under and 6 ahead of the neck: the magazine's own at the hip, but halfway back
// to the joint. Beyond it (behind, below, outside) nobody rests a hand: those centimetres count less.

#include <algorithm>
#include <cmath>

#include "body/VrikMath.h"
#include "reload/ReloadConfig.h"
#include "xr/StereoPose.h"

namespace rv::reload::hands {

inline constexpr float kReachBack = 0.8f;    // s: what the hand did in this time says what it is up to
inline constexpr float kReachMoved = 12.0f;  // cm it went in that time, or it lies there; a third less with the eyes down
inline constexpr float kReachSeen = 9.0f;    // cm more room for a hand that moves with the eyes down
inline constexpr float kReachFrom = 6.0f;    // cm outside `grab_size`: a hand that was there comes from somewhere else
inline constexpr float kReachStay = 1.5f;    // s a hand that came may lie there; one that still feels its way has all its time
inline constexpr float kReachFeels = 5.0f;   // cm in kReachBack: it does
inline constexpr float kReachLeave = 2.0f;   // cm past `grab_size` it has left
inline constexpr float kReachStill = 0.75f;  // of `grab_size`: a hand that lies there with the eyes on it
inline constexpr float kEyesFrom = -15.0f, kEyesDown = -35.0f;  // degrees: ahead, and on the hip

// Where the headset looks, degrees over the horizon.
inline float PitchOf(stereo::Quat q) { return std::asin(std::clamp(vrik::Rot(q, {0, 0, -1}).y, -1.0f, 1.0f)) / vrik::kRad; }
// 0: the eyes are ahead, 1: they look down at what hangs at the hips.
inline float EyesDown(float pitch) { return std::isfinite(pitch) ? std::clamp((kEyesFrom - pitch) / (kEyesFrom - kEyesDown), 0.0f, 1.0f) : 0.0f; }

// How far a hand went within kReachBack from where it is now.
class Moves {
public:
    void Reset() { *this = Moves{}; }
    void Step(V3 at, float dt) {
        if (!std::isfinite(dt) || dt < 0 || !vrik::Finite(at)) return;
        for (int i = 0; i < n_; ++i) was_[(first_ + i) % kMost].age += dt;
        while (n_ > 0 && was_[first_].age > kReachBack) first_ = (first_ + 1) % kMost, --n_;
        since_ += dt;
        if (n_ == 0 || since_ >= kEvery) {
            if (n_ == kMost) first_ = (first_ + 1) % kMost, --n_;
            was_[(first_ + n_++) % kMost] = {at, 0};
            since_ = 0;
        }
        far_ = 0;
        for (int i = 0; i < n_; ++i) far_ = std::max(far_, vrik::Len(at - was_[(first_ + i) % kMost].at));
    }
    float Far() const { return far_; }

private:
    static constexpr int kMost = 64;
    static constexpr float kEvery = 0.015f;  // s between two that are kept
    struct Was {
        V3 at;
        float age = 0;
    };
    Was was_[kMost];
    int first_ = 0, n_ = 0;
    float since_ = 0, far_ = 0;
};

class HipReach {
public:
    // After a gap: whatever it did before, the hand lies where it is.
    void Rest() { *this = HipReach{}; }
    // `body`: from the neck, cm, x right, y up, z ahead (BodyFrame). `pitch`: of the eyes, degrees, down is less than 0.
    void Step(bool tracked, V3 body, float pitch, const Config& c, float dt) {
        const bool was = for_;
        began_ = false;
        looks_ = EyesDown(pitch);
        time_ += dt;
        if (!tracked) {  // the hips are where a headset's cameras lose the hands: as it was, for a moment
            stay_ += dt;
            for_ = for_ && stay_ <= kReachStay;
            return;
        }
        // Either hand at either hip.
        const RackPose rack = RackAt(c.rack, HipDown(c), c.hipBack, 1);
        const V3 hangs = rack.Grip(), at{std::fabs(body.x), body.y, body.z};
        const V3 d = at - V3{hangs.x, hangs.y, (hangs.z - c.hipBack) * 0.5f};
        cm_ = vrik::Len({d.x > 0 ? d.x * 0.7f : d.x, d.y < 0 ? d.y * 0.7f : d.y, d.z < 0 ? d.z * 0.5f : d.z});
        moves_.Step(body, dt);
        // Where the eyes see it: anywhere from the hip to the magazine itself.
        const V3 s = at - V3{hangs.x, hangs.y, std::clamp(at.z, std::min(-c.hipBack, hangs.z), std::max(-c.hipBack, hangs.z))};
        const float room = c.grab + kReachSeen * looks_;
        const bool seen = looks_ >= 0.5f && std::min(vrik::Len(s), cm_) <= kReachStill * c.grab;
        if (cm_ > c.grab + kReachFrom) away_ = true;
        const bool came = cm_ <= room && moves_.Far() >= kReachMoved * (1 - looks_ / 3);
        const bool felt = cm_ <= c.grab && away_;
        if (cm_ <= c.grab) away_ = false;
        if (seen || came || felt) {
            for_ = true;
            stay_ = 0;
        } else if (for_) {
            if (moves_.Far() < kReachFeels) stay_ += dt;
            for_ = stay_ <= kReachStay && cm_ <= c.grab + kReachLeave;
        }
        began_ = for_ && !was;
        if (began_) time_ = 0, open_ = true;
        open_ = open_ && for_;
    }
    bool For() const { return for_; }      // a grip that closes now is the magazine's
    bool Began() const { return began_; }  // ... since this step
    // Once a reach, `after` seconds in and not much later: for a grip that was closed all the way there.
    bool Arrival(float after, float late) {
        if (!open_ || time_ < after) return false;
        open_ = false;
        return time_ < after + late;
    }
    float Cm() const { return cm_; }       // to the place, as above
    float Moved() const { return moves_.Far(); }
    float Looks() const { return looks_; }

private:
    Moves moves_;
    bool for_ = false, began_ = false, open_ = false;
    bool away_ = false;  // it was somewhere else since it was last there
    float cm_ = 1e6f, stay_ = 0, looks_ = 0, time_ = 0;
};

}  // namespace rv::reload::hands
