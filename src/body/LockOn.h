#pragma once

// Lock-on, the pure parts (docs/LOCK-ON.md): where the AC is while PlayerIns +0x5F0 is the target's point,
// who turns the mech's front M (Target Assist or not), whether the game stands still, and the flick of the right
// stick that is passed on to the game under lock. The view's base and the sticks they lead to are in
// body/BodyLock.h; the thread, the reads and the log in body/AcEyes.cpp.
//
// Metres, seconds, degrees in the game's yaw convention (0 = +Z, positive toward +X). No Windows or game code:
// lock_on_selftest.

#include <cmath>
#include <cstdint>

#include "body/BodyLock.h"
#include "camwrite/CamMath.h"

namespace rv::lockon {

using bodylock::Wrap;
using camwrite::V3;

// ---- The AC's place (LOCK-ON.md 1.1, 3.1) --------------------------------------------------------------------

// PlayerIns +0x5F0 without a target: this far over the AC's feet (measured on two legs; AcPlace measures it again).
inline constexpr float kPointUp = 6.0f;

struct PlaceIn {
    bool physOk = false;  // the physics module's position was read, of the player's own character
    V3 phys;              // it: the AC's feet
    V3 point;             // PlayerIns +0x5F0: the AC + kPointUp, or its target
    uint64_t player = 0;  // the player object: a new one starts over
    float dt = 0;         // seconds since the last read
};

struct PlaceOut {
    bool ok = false;      // false: no place that can be the AC's (the read has failed)
    V3 ac;                // the AC, kPointUp over its feet (what +0x5F0 is without a target)
    V3 shift;             // from +0x5F0 to it: for what was placed on +0x5F0
    bool target = false;  // +0x5F0 is a target's point
    V3 at;                // where (with `target`)
    float apart = 0;      // +0x5F0 from the AC's place (0 when the physics was not read)
};

// Run56 (2026-12-22): +0x5F0 is the enemy's point while there is a target, 7.6 to 133 m from the AC, and
// otherwise the AC + 6 m, up to 2.55 m aside at speed. So the physics module's position is the AC's place at any
// distance, and +0x5F0 away from it is a target. The 6 m are one two-legged AC's: whatever stays right over the feet at
// one height is the AC's own point, so other legs cannot be taken for a target that never goes away.
class AcPlace {
public:
    static constexpr float kOver = 0.35f;     // metres aside: the point is right over the feet ...
    static constexpr float kLevel = 0.05f;    // ... at one height ...
    static constexpr float kOverTime = 0.5f;  // ... for this many seconds: it is the AC's own, and that is its height
    static constexpr float kLeastUp = 1.0f, kMostUp = 14.0f;
    static constexpr float kFar = 5.0f;     // metres from the AC's place: a target from here ...
    static constexpr float kNear = 3.5f;    // ... until back within this
    static constexpr float kSpeed = 100.0f;  // m/s the AC may have gone since its last known place

    PlaceOut Tick(const PlaceIn& in) {
        if (in.player != player_) {
            *this = AcPlace{};
            player_ = in.player;
        }
        PlaceOut o;
        if (in.physOk) {
            o.ok = true;
            o.ac = V3{in.phys.x, in.phys.y + kPointUp, in.phys.z};
            o.shift = o.ac - in.point;
            Learn(in);
            o.apart = camwrite::Len(V3{in.phys.x, in.phys.y + up_, in.phys.z} - in.point);
            target_ = o.apart > (target_ ? kNear : kFar);
            o.target = target_;
            o.at = in.point;
            have_ = true;
            last_ = o.ac;
            since_ = 0;
            return o;
        }
        if (in.dt > 0) since_ += in.dt;
        // No physics: +0x5F0, unless it is somewhere the AC cannot have got to.
        o.ok = !have_ || camwrite::Len(in.point - last_) <= kFar + kSpeed * since_;
        if (have_ && target_) o.ok = false;  // it was the target's point a moment ago
        o.ac = in.point;
        return o;
    }

    float Up() const { return up_; }  // the point over the feet, as measured

private:
    void Learn(const PlaceIn& in) {
        const float aside = std::hypot(in.point.x - in.phys.x, in.point.z - in.phys.z), up = in.point.y - in.phys.y;
        const bool over = aside < kOver && up > kLeastUp && up < kMostUp;
        if (!over || !(std::fabs(up - level_) < kLevel)) {
            level_ = up;
            over_ = 0;
        } else if (in.dt > 0 && in.dt <= bodylock::kMaxDt) {
            over_ += in.dt;
        }
        if (over && over_ >= kOverTime && std::fabs(level_ - up_) > kOver) up_ = level_;  // (two legs: 6 m stay 6 m)
    }
    float up_ = kPointUp, level_ = 0, over_ = 0;
    uint64_t player_ = 0;
    bool have_ = false, target_ = false;
    V3 last_;
    float since_ = 0;
};

// The yaw from `from` toward `to` on the floor.
inline float Bearing(V3 from, V3 to) { return std::atan2(to.x - from.x, to.z - from.z) * 57.29578f; }

// ---- Who turns M (LOCK-ON.md 1.2, 3.2) -----------------------------------------------------------------------

enum class Steer : uint8_t {
    None,     // nobody but the stick
    Turning,  // M turns by itself: the auto-turn waits, nothing else
    Bearing,  // M keeps to the target's bearing with no stick: Target Assist by its behaviour
    Flag,     // the follow camera says so (+0x5AA)
};
inline const char* SteerText(Steer s) {
    switch (s) {
        case Steer::Flag: return "flag +0x5AA";
        case Steer::Bearing: return "M tracks the target";
        case Steer::Turning: return "M turns by itself";
        default: return "-";
    }
}
inline bool Locked(Steer s) { return s == Steer::Flag || s == Steer::Bearing; }

struct SteerIn {
    bool flagOk = false;    // the flag was read
    bool flag = false;
    float mech = 0;         // M
    bool target = false;
    float bearing = 0;      // from the AC to the target
    float stick = 0;        // what turns M by hand: the player's stick or the auto-turn's, whichever is larger
    bool still = false;     // the game stands still: nothing is learned
    float dt = 0;
};

class SteerWatch {
public:
    static constexpr float kFlagTail = 0.1f;     // seconds of 0 that end the flag
    static constexpr float kStick = 0.1f;        // a stick past this turns M by hand ...
    static constexpr float kStickTail = 0.3f;    // ... and for this long after it is let go
    static constexpr float kOnTarget = 6.0f;     // degrees off the bearing: M is on the target
    static constexpr float kTogether = 4.0f;     // the bearing's turn that M must have made too
    static constexpr float kPart = 15.0f;        // degrees off the bearing ...
    static constexpr float kPartTime = 0.3f;     // ... for this long: M has let the target go
    static constexpr float kAlone = 6.0f;        // the bearing's turn without M: the same
    static constexpr float kLostTime = 0.5f;     // seconds without a target
    static constexpr float kPush = 0.5f;         // a stick this far over ...
    static constexpr float kPushTime = 0.6f;     // ... for this long that leaves M on the bearing: it is held there
    static constexpr float kFast = 20.0f;        // deg/s with no stick: M turns by itself ...
    static constexpr float kFastTime = 0.15f;
    static constexpr float kSlow = 5.0f;         // ... until under this ...
    static constexpr float kSlowTime = 0.3f;     // ... for this long

    void Reset() {
        const bool seen = flagSeen_;
        *this = SteerWatch{};
        flagSeen_ = seen;
    }

    Steer Tick(const SteerIn& in) {
        const float dt = in.dt > 0 && in.dt <= bodylock::kMaxDt ? in.dt : 0;
        const float mech = Wrap(in.mech);
        const float turned = have_ ? Wrap(mech - lastMech_) : 0;
        const float moved = have_ && in.target && hadTarget_ ? Wrap(in.bearing - lastBearing_) : 0;
        lastMech_ = mech;
        lastBearing_ = in.bearing;
        hadTarget_ = in.target;
        have_ = true;
        if (in.still) {
            ClearTrack();
            fast_ = slow_ = pushed_ = 0;
            return by_;
        }

        if (in.flagOk && in.flag) {
            flagSeen_ = true;
            flagOff_ = 0;
            ClearTrack();
            return by_ = Steer::Flag;
        }
        if (by_ == Steer::Flag) {
            flagOff_ += dt;
            if (flagOff_ < kFlagTail) return by_;
            by_ = Steer::None;
            fast_ = slow_ = 0;
        }

        hand_ = std::fabs(in.stick) > kStick ? kStickTail : hand_ - dt;
        const bool byHand = hand_ > 0;
        const float rate = dt > 0 ? std::fabs(turned) / dt : 0;
        const float off = std::fabs(Wrap(mech - in.bearing));

        if (by_ == Steer::Bearing) {
            lost_ = in.target ? 0 : lost_ + dt;
            part_ = in.target && off > kPart ? part_ + dt : 0;
            sumBearing_ += moved;
            sumMech_ += turned;
            const bool alone = std::fabs(sumBearing_) >= kAlone && std::fabs(sumMech_) < 0.2f * std::fabs(sumBearing_);
            if (std::fabs(sumBearing_) >= kAlone && !alone) sumBearing_ = sumMech_ = 0;  // still together: look afresh
            if (lost_ >= kLostTime || part_ >= kPartTime || alone) {
                by_ = Steer::None;
                ClearTrack();
            }
            return by_;
        }

        // The bearing: M and the target's bearing turn together with nobody's stick. Only while the flag has never
        // been seen; once it has, it is the answer.
        if (!flagSeen_ && !byHand && in.target && off <= kOnTarget) {
            sumBearing_ += moved;
            sumMech_ += turned;
            if (std::fabs(sumBearing_) >= kTogether) {
                const bool together = std::fabs(sumMech_ - sumBearing_) <= 0.35f * std::fabs(sumBearing_);
                ClearTrack();
                if (together) return by_ = Steer::Bearing;
            }
        } else {
            ClearTrack();
        }

        // Or M stays on the bearing however hard the stick is pushed (the head is far off, so the auto-turn pushes).
        pushed_ = !flagSeen_ && in.target && off <= kOnTarget && std::fabs(in.stick) >= kPush ? pushed_ + dt : 0;
        if (pushed_ >= kPushTime) {
            pushed_ = 0;
            return by_ = Steer::Bearing;
        }

        // M turning by itself.
        fast_ = !byHand && rate > kFast ? fast_ + dt : 0;
        slow_ = rate < kSlow ? slow_ + dt : 0;
        if (byHand) by_ = Steer::None;
        else if (fast_ >= kFastTime) by_ = Steer::Turning;
        else if (by_ == Steer::Turning && slow_ >= kSlowTime) by_ = Steer::None;
        return by_;
    }

    Steer by() const { return by_; }
    bool flagSeen() const { return flagSeen_; }

private:
    void ClearTrack() { sumBearing_ = sumMech_ = part_ = lost_ = 0; }
    Steer by_ = Steer::None;
    bool have_ = false, hadTarget_ = false, flagSeen_ = false;
    float lastMech_ = 0, lastBearing_ = 0, flagOff_ = 0, hand_ = 0;
    float sumBearing_ = 0, sumMech_ = 0, part_ = 0, lost_ = 0, fast_ = 0, slow_ = 0, pushed_ = 0;
};

// ---- The game stands still (LOCK-ON.md 3.5) ------------------------------------------------------------------

// `sceneStill`: native stereo saw the game draw no scene. Until that was ever seen, a stand-in: Start was pressed
// and then nothing moved; over when something moves.
class StillWatch {
public:
    static constexpr float kQuiet = 0.15f;  // seconds nothing moved after Start: a menu
    static constexpr float kArmed = 5.0f;   // seconds after Start in which it may begin
    static constexpr float kOpening = 0.5f;  // the world may move on for this long as the menu opens

    bool Tick(bool sceneStill, bool start, bool moved, float dt) {
        if (!(dt > 0) || dt > bodylock::kMaxDt) dt = 0;
        const bool pressed = start && !was_;
        was_ = start;
        if (sceneStill) {
            sceneSeen_ = true;
            armed_ = hint_ = false;
            return true;
        }
        if (sceneSeen_) return false;
        if (pressed) {
            armed_ = true;
            since_ = quiet_ = 0;
        }
        since_ += dt;
        if (moved) {
            quiet_ = 0;
            if (hint_ || since_ > kOpening) armed_ = hint_ = false;
        } else {
            quiet_ += dt;
        }
        if (armed_ && !hint_) {
            if (quiet_ >= kQuiet) hint_ = true;
            else if (since_ > kArmed) armed_ = false;
        }
        return hint_;
    }

private:
    bool was_ = false, sceneSeen_ = false, armed_ = false, hint_ = false;
    float since_ = 0, quiet_ = 0;
};

}  // namespace rv::lockon
