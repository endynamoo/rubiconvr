#pragma once
// The pilot's own turning, for those it makes sick (docs/COMFORT.md, "Turning"): snap turns and the turning speed. It stands between the stick and
// the body lock (body/BodyLock.h), whose view base B is what the pilot sees and whose auto-turn brings the AC after it.
//
//   snap 45        a flick of the right stick steps B by that at once. The game never gets the stick; the AC comes after the view by its own
//                  turning, as it does after the head, and the view stands still meanwhile
//   repeat on      held to the side it steps again and again
//   turnspeed 0.5  the stick reaches the game weaker: AC and view turn together, slower. Over 1 the game gets as much as it takes, and what is
//                  over that only the view turns: it goes ahead, and the AC comes after it
//
// With snap 0 and turnspeed 1 not one bit of what the body lock gets is changed. Pure (no Windows, no game code): turning_selftest. The thread, the
// words and the log: comfort/TurningLive.*.
#include <cmath>
#include <cstdint>

#include "body/BodyLock.h"
#include "comfort/ComfortTypes.h"
#include "comfort/TurnStick.h"

namespace rv::comfort {

// ---- The flick -----------------------------------------------------------------------------------------------------------------------------

// The numbers are Genkō's (endynamoo/tsushimavr, MIT, same author; src/xr/Comfort.h SnapTurn), but for the angle: here the stick's up and down are the
// repair kit and the scan, so a flick has to be plainly sideways.
class SnapStick {
public:
    static constexpr float kOut = 0.7f;        // this far to the side: a step
    static constexpr float kBack = 0.35f;      // back in the middle: the next may come
    static constexpr float kAskew = 0.6f;      // at most this much up or down for each part sideways (31 degrees)
    static constexpr uint64_t kApartMs = 250;  // between two flicks
    static constexpr uint64_t kAgainMs = 350;  // between two steps of a stick that is held (`repeat on`)

    // 1 a step to the right, -1 to the left, 0 none.
    int Look(float x, float y, bool click, bool repeat, uint64_t ms) {
        if (!std::isfinite(x) || !std::isfinite(y) || click) {  // pressed in it is Target Assist: a thumb slides doing that
            Forget();
            return 0;
        }
        const float side = std::fabs(x), up = std::fabs(y);
        if (std::hypot(x, y) <= kBack) {
            armed_ = true;
            held_ = 0;
            return 0;
        }
        if (up >= kOut && up > side) Forget();  // the kit's or the scan's push: rolled over to the side it is no step
        const int way = x > 0 ? 1 : -1;
        if (side < kOut || up > kAskew * side) {
            held_ = 0;
            return 0;
        }
        if (armed_ && (!last_ || ms - last_ >= kApartMs)) armed_ = false;
        else if (!(repeat && held_ == way && ms - last_ >= kAgainMs)) return 0;
        held_ = way;
        last_ = ms;
        return way;
    }
    // A menu, a scene, the controls gone: a stick still out has to come back first.
    void Forget() {
        armed_ = false;
        held_ = 0;
    }

private:
    bool armed_ = false;  // from the start: a stick held out as this is switched on does nothing
    int held_ = 0;
    uint64_t last_ = 0;
};

// ---- The turning speed ---------------------------------------------------------------------------------------------------------------------

// What the game is to read so that it turns `speed` times as fast: only what is over its dead zone turns it.
using bodylock::kGameDead;
inline float ScaledStick(float x, float speed) {
    const float a = std::fabs(x);
    if (speed == 1.0f || !(a > kGameDead)) return x;
    const float to = std::fmin(kGameDead + (a - kGameDead) * speed, 1.0f);
    return x > 0 ? to : -to;
}
// How much more than the game turns with that the view has to: 1 until the game's full stick is not enough.
inline float ViewShare(float x, float speed) {
    const float a = std::fmin(std::fabs(x), 1.0f), want = (a - kGameDead) * speed;
    return speed > 1.0f && a > kGameDead && want > 1.0f - kGameDead ? want / (1.0f - kGameDead) : 1.0f;
}

// ---- Between the stick and the body lock ----------------------------------------------------------------------------------------------------

class Turner {
public:
    static constexpr uint64_t kTailMs = 250;  // the mech turns on a little after the stick is let go (bodylock::kPlayerTail): the view's share stays

    // `play`: the stick is the pilot's, not a menu's or a failed mission's. `locked`: Target Assist holds the mech. `in`: as the body lock is to
    // get it, all of it filled in.
    void Look(const Config& c, const turnstick::Stick& s, bool play, bool locked, uint64_t ms, bodylock::Inputs* in) {
        const bool snap = c.on && c.snap > 0;
        const float speed = c.on ? c.turnSpeed : 1.0f;
        const bool live = play && in->active && s.live;
        if (!snap || !live) stick_.Forget();
        if (!live || speed == 1.0f || snap) share_ = 1;
        if (snap) in->stick = 0;  // it never turns the mech, so the view never follows it; not for the moment after a menu either
        if (!live) return;
        if (snap) {
            in->mine = true;
            if (const int way = stick_.Look(s.x, s.y, s.click, c.repeat, ms)) {
                in->snap = static_cast<float>(way * c.snap);
                stepped_ += way * c.snap;
            }
            return;
        }
        if (speed == 1.0f) return;
        if (locked) {  // the view turns by itself there (`turnrate`)
            in->share = speed;
            return;
        }
        if (std::fabs(in->stick) > bodylock::kPlayerStick) {
            share_ = ViewShare(in->stick, speed);
            pushed_ = ms;
        } else if (ms - pushed_ > kTailMs) {
            share_ = 1;
        }
        in->stick = in->pass = ScaledStick(in->stick, speed);
        in->share = share_;
        in->mine = true;
    }
    void Forget() { stick_.Forget(); }  // no play: a stick pushed there does not step here
    // All steps so far, in degrees: what of the base's turning was a step and no motion.
    int stepped() const { return stepped_; }

private:
    SnapStick stick_;
    float share_ = 1;
    uint64_t pushed_ = 0;
    int stepped_ = 0;
};

// ---- One picture, one base ------------------------------------------------------------------------------------------------------------------

// The game writes three cameras 40 microseconds apart and the anchor thread reads in between (docs/CAMERA-PATH.md): a step taken there would be in
// the frame's last camera and not in its first. So a step waits for the next frame's first write.
class StepLatch {
public:
    static constexpr double kFrameMs = 2;  // the writes of one frame lie closer together, those of two frames farther apart
    // The game has written a camera; `stepped`: all steps so far, as the newest read has them.
    void Write(int stepped, double nowMs) {
        if (!have_ || !(nowMs - at_ >= 0 && nowMs - at_ < kFrameMs)) shown_ = stepped;
        have_ = true;
        at_ = nowMs;
    }
    // Degrees of the base that this frame does not show yet.
    float Early(int stepped) const { return have_ ? static_cast<float>(stepped - shown_) : 0.0f; }
    int shown() const { return shown_; }

private:
    bool have_ = false;
    int shown_ = 0;
    double at_ = 0;
};

// ---- For the log and the blink ----------------------------------------------------------------------------------------------------------------

// Whether the AC comes after the view.
class ComesAfter {
public:
    static constexpr float kThere = 15.0f;  // the body lock's own threshold: from here on it is as behind the head
    static constexpr float kMoves = 5.0f;   // degrees of turning ...
    static constexpr float kWait = 2.0f;    // ... that have to come within this many seconds
    enum class Say : uint8_t { Nothing, There, Stuck };

    // `may`: it could turn (no lock, no menu). `off`: the view and head against the mech.
    Say Look(bool stepped, bool may, float off, float mech, float dt) {
        if (stepped) {
            if (!on_) seconds_ = 0;
            on_ = true;
            still_ = 0;
            from_ = mech;
        }
        if (!on_) return Say::Nothing;
        seconds_ += dt;
        if (std::fabs(off) <= kThere) {
            on_ = false;
            return Say::There;
        }
        still_ = may ? still_ + dt : 0;
        if (std::fabs(bodylock::Wrap(mech - from_)) >= kMoves) {
            still_ = 0;
            from_ = mech;
        }
        if (still_ < kWait) return Say::Nothing;
        on_ = false;
        return Say::Stuck;
    }
    float seconds() const { return seconds_; }  // since the first of these steps

private:
    bool on_ = false;
    float seconds_ = 0, still_ = 0, from_ = 0;
};

// The view's base jumped and no stick of the pilot's did it: a menu that closes on another shot, a retry, a teleport. (Runs 73 to 96: 15 times in
// 8487 seconds. In the same time the game never once turned the view smoothly.)
class JumpWatch {
public:
    static constexpr float kJump = 10.0f;    // degrees at once ...
    static constexpr float kTurn = 500.0f;   // ... and what a turn may make meanwhile, a second
    static constexpr float kGone = 1.0f;     // seconds without a base: what comes after is another place, not a jump

    bool Look(bool have, float base, float step, float dt) {
        since_ += dt;
        if (!have) return false;
        const bool jumped = have_ && since_ < kGone && std::fabs(bodylock::Wrap(base - base_ - step)) > kJump + kTurn * since_;
        have_ = true;
        base_ = base;
        since_ = 0;
        return jumped;
    }

private:
    bool have_ = false;
    float base_ = 0, since_ = 0;
};

}  // namespace rv::comfort
