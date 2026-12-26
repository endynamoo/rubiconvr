#pragma once
// How much the pilot's view is being moved by anything but the pilot's own head (docs/COMFORT.md, "The measure"): one look at each camera
// write in, `Motion` (comfort/ComfortTypes.h) out. The running part is MotionLive.h. Pure: comfort_motion_selftest, with stretches of real flights.
//
// The speed.   The AC goes on by the same way every frame; only the moments we look at it are uneven (run76: 10 ms, 2.3 more or less). The way over
//              the time between two looks is 18 to 32 % off, the way over the evened frame time 2 to 4 %. So: that one, and `push` needs little evening.
// The shares.  Speed that stays counts little, and less the longer it stays; a change of speed counts much; a turn of the view most.
// The level.   Up within 0.08 s. Down slowly, later after an assault boost, and not at all between the hops of a pilot who keeps hopping: what opens and
//              closes all the time is worse than what stays.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "comfort/ComfortTypes.h"

namespace rv::comfort {

// One camera write at the AC's eyes.
struct Look {
    uint64_t frame = 0;    // the present count
    double at = 0;         // seconds
    V3 ac;                 // where the AC stands, world metres
    V3 eyes;               // the view's base there: the eyes without the pilot's own head
    float yaw = 0;         // of the view's base, radians, 0 = +Z, over 0 toward +X
    bool play = false;
    bool ownStep = false;  // the AC walks after a step of the pilot's own (docs/ROOM-SCALE.md): their motion, not the game's
};

namespace level {

inline constexpr float kStart = 8.0f;            // m/s: slower is standing
inline constexpr float kSpeedMost = 0.55f;       // the share of speed alone: 0.14 walking (29 m/s), 0.38 boosting (90), 0.53 in the fastest assault boost (229)
inline constexpr float kSpeedAt = 70.0f;         // m/s
inline constexpr float kPushFree = 80.0f;        // m/s2: under it is no push: falling (45), leaning into a bend while boosting, the measure's own noise
inline constexpr float kPushFull = 420.0f;       // ... all of it. Starting to walk 130, letting go of a boost 100 to 220, a boost 450 and more
inline constexpr float kTurnFree = 8.0f;         // degrees a second
inline constexpr float kTurnFull = 120.0f;
inline constexpr float kUsed = 0.65f;            // what is left of a speed's share when it has stayed the same ...
inline constexpr float kUsedIn = 2.0f;           // ... for some of these seconds
inline constexpr float kUp = 0.08f;              // seconds, as every time below: what is left of a gap after it is a third
inline constexpr float kDown = 0.35f;
inline constexpr float kDownBoost = 0.35f;       // more after a long assault boost
inline constexpr float kHold = 0.10f;            // it waits before it goes down ...
inline constexpr float kHoldBusy = 0.7f;         // ... and this much longer while one push follows the other
inline constexpr float kFast = 130.0f;           // m/s: only an assault boost stays over it
inline constexpr float kPushEven = 0.05f, kTurnEven = 0.04f;
inline constexpr float kSnap = 12.0f;            // degrees in one frame: a snap turn or a new start, nothing the eye can follow
inline constexpr float kFar = 20.0f;             // metres in one frame: a load
inline constexpr double kGap = 0.25;             // seconds without a look: it begins again
inline constexpr uint64_t kStaleFrom = 100, kStaleEnd = 250;  // ms: between them all goes to 0 while nobody measures (ComfortTypes.h: 250)

inline float Clamp01(float v) { return v > 0 ? (v < 1 ? v : 1.0f) : 0.0f; }  // NaN: 0
inline float Len(V3 v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
inline V3 Sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 Mul(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
inline V3 Mix(V3 a, V3 b, float k) { return {a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k, a.z + (b.z - a.z) * k}; }
inline float Ease(float dt, float over) { return 1.0f - std::exp(-dt / over); }
inline bool Finite(V3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

inline float SpeedShare(float speed) { return speed > kStart ? kSpeedMost * (1.0f - std::exp((kStart - speed) / kSpeedAt)) : 0.0f; }
inline float PushShare(float push) { return Clamp01((push - kPushFree) / (kPushFull - kPushFree)); }
inline float TurnShare(float degreesASecond) { return Clamp01((std::fabs(degreesASecond) - kTurnFree) / (kTurnFull - kTurnFree)); }

}  // namespace level

class MotionLevel {
public:
    // Once a frame. `tickMs`: GetTickCount64, only handed on.
    const Motion& Tick(const Look& l, uint64_t tickMs) {
        using namespace level;
        if (!Finite(l.ac) || !Finite(l.eyes) || !std::isfinite(l.yaw)) return out_;
        const double gap = have_ ? l.at - last_.at : kGap;
        if (have_ && (gap <= 0.002 || (l.frame == last_.frame && gap < 0.05))) return out_;  // the same frame's
        const float dt = static_cast<float>(std::min(gap, kGap));
        const uint64_t frames = have_ && l.frame > last_.frame ? std::min<uint64_t>(l.frame - last_.frame, 8) : 1;
        const V3 way = Sub(l.ac, last_.ac);
        const bool goesOn = have_ && gap < kGap && l.play && last_.play && Len(way) < kFar * static_cast<float>(frames);

        // What moved, a second.
        V3 seat;                 // the change of speed since the look before, world
        float turnNow = 0, sway = 0;
        if (goesOn) {
            const float each = dt / static_cast<float>(frames);
            // One long frame is no new pace; several are. (Left out always, they made run76 10 % too fast.)
            const bool odd = beats_ > 0 && (each > beat_ * 1.6f || each < beat_ * 0.6f);
            odd_ = odd_ * (1.0f - Ease(dt, 0.7f)) + (odd ? 1.0f : 0.0f);
            if (!odd || odd_ > 1.3f)
                beat_ += (beats_ ? std::clamp(each, beat_ * 0.5f, beat_ * 2.0f) - beat_ : each - beat_) * (beats_ < 12 ? 1.0f / static_cast<float>(++beats_) : Ease(beat_, 0.2f));  // every frame counts the same, or the long ones win
            const float even = beat_ * static_cast<float>(frames);
            // A frame that took much longer or shorter: nobody knows whether the game went on by its time or by the usual one. What fits the speed before.
            float over = even;
            if (dt > even * 1.6f || dt < even * 0.6f) {
                const float was = Len(v_), a = Len(way) / even, b = Len(way) / dt;
                over = std::fabs(a - was) < std::fabs(b - was) ? even : dt;
            }
            const V3 v = Mul(way, 1.0f / over);
            seat = fresh_ ? V3{} : Sub(v, v_);
            v_ = v;
            if (fresh_) slow_ = v;
            fresh_ = false;
            slow_ = Mix(slow_, v_, Ease(dt, kPushEven));
            const float turned = std::remainder(l.yaw - last_.yaw, 6.2831853f);
            if (std::fabs(turned) * 57.29578f <= kSnap * static_cast<float>(frames)) turnNow = turned / over;
            // The eyes against the AC's own place: what its animations and hits do to its head.
            sway = Len(Sub(Sub(l.eyes, l.ac), Sub(last_.eyes, last_.ac))) / over;
            if (sway > 60.0f) sway = 0;  // it faces another way at once
        } else {
            v_ = slow_ = {};
            fresh_ = true;
            turn_ = 0;
            beats_ = 0;
            odd_ = 0;
            back_ = 0;
            net_ = {};
        }
        const V3 push = Mul(Sub(v_, slow_), 1.0f / kPushEven);
        turn_ += (turnNow - turn_) * Ease(dt, kTurnEven);

        // Unsteady: the speed goes back and forth (its changes together are more than what came of them), or a fall ends at once.
        const float speed = Len(v_), changed = Len(seat);
        const float leave = 1.0f - Ease(dt, 0.25f);
        back_ = back_ * leave + std::max(0.0f, changed - 1.0f - speed * 0.04f);
        net_ = Mul(net_, leave);
        net_ = {net_.x + seat.x, net_.y + seat.y, net_.z + seat.z};
        const float stopped = std::max(0.0f, std::fabs(seat.y) - 10.0f) / 60.0f;
        const float shakeNow = Clamp01(std::max({(back_ - Len(net_)) / 60.0f, stopped, (sway - 3.0f) / 12.0f}));
        shake_ = std::max(shake_ * (1.0f - Ease(dt, 0.25f)), goesOn ? shakeNow : 0.0f);

        // The shares. A step of the pilot's own counts as nothing, nor does the last stride the AC takes after it (up to 0.6 s).
        ownFor_ = l.ownStep ? 0.5f : ownFor_ - dt;
        own_ = ownFor_ > 0 ? 1.0f : own_ * (1.0f - Ease(dt, 0.2f));
        const float theirs = 1.0f - own_;
        const float pushed = PushShare(Len(push)) * theirs, turning = TurnShare(turn_ * 57.29578f);
        steady_ += ((pushed < 0.1f && turning < 0.1f ? 1.0f : 0.0f) - steady_) * Ease(dt, pushed < 0.1f && turning < 0.1f ? kUsedIn : 0.25f);
        const float moving = SpeedShare(speed) * (1.0f - (1.0f - kUsed) * steady_) * theirs;
        Follow(&moving_, moving, dt);
        Follow(&pushing_, pushed, dt);
        Follow(&turning_, turning, dt);

        // The level.
        const float now = 1.0f - (1.0f - moving) * (1.0f - pushed) * (1.0f - turning) * (1.0f - 0.5f * shake_ * theirs);
        boost_ = std::clamp(boost_ + (speed > kFast ? dt : -dt * 0.6f), 0.0f, 1.0f);
        busy_ *= 1.0f - Ease(dt, 4.0f);
        if (gap > static_cast<double>(kStaleFrom) * 0.001) level_ *= Fresh(static_cast<uint64_t>(gap * 1000.0));  // as Aged showed it meanwhile
        if (now >= level_ - 0.02f) {
            if (fell_ && now > level_ + 0.08f) busy_ = std::min(1.0f, busy_ + 0.4f), fell_ = false;  // one more, before it was over
            level_ += (now - level_) * Ease(dt, kUp);
            hold_ = kHold + kHoldBusy * std::max(0.0f, busy_ - 0.3f) / 0.7f;
        } else if (hold_ > 0) {
            hold_ -= dt;
            fell_ = fell_ || now < level_ - 0.15f;
        } else {
            fell_ = true;
            level_ += (now - level_) * Ease(dt, kDown + kDownBoost * boost_ + 0.4f * busy_);
        }
        if (level_ < 0.004f && now < level_) level_ = 0;
        if (level_ < 0.02f) fell_ = false;

        const float s = std::sin(l.yaw), c = std::cos(l.yaw);
        const auto toSeat = [&](V3 w) { return V3{w.x * c - w.z * s, w.y, w.x * s + w.z * c}; };
        out_ = Motion{};
        out_.frame = l.frame;
        out_.tickMs = tickMs;
        out_.play = l.play;
        out_.velocity = toSeat(v_);
        out_.push = toSeat(push);
        out_.turn = turn_;
        out_.shake = shake_;
        out_.moving = moving_;
        out_.pushing = pushing_;
        out_.turning = turning_;
        out_.amount = Clamp01(level_);
        have_ = true;
        last_ = l;
        return out_;
    }

    // What is left `ageMs` after the last look (Aged).
    static float Fresh(uint64_t ageMs) {
        using namespace level;
        if (ageMs <= kStaleFrom) return 1;
        if (ageMs >= kStaleEnd) return 0;
        const float x = static_cast<float>(ageMs - kStaleFrom) / static_cast<float>(kStaleEnd - kStaleFrom);
        return 1.0f - x * x * (3.0f - 2.0f * x);
    }

private:
    static void Follow(float* v, float to, float dt) { *v += (to - *v) * level::Ease(dt, to > *v ? 0.03f : 0.2f); }

    Motion out_;
    Look last_;
    bool have_ = false, fresh_ = true, fell_ = false;
    int beats_ = 0;
    float beat_ = 1.0f / 72, odd_ = 0;
    V3 v_, slow_, net_;
    float turn_ = 0, back_ = 0, shake_ = 0, own_ = 0, ownFor_ = 0, steady_ = 0;
    float moving_ = 0, pushing_ = 0, turning_ = 0;
    float level_ = 0, hold_ = 0, busy_ = 0, boost_ = 0;
};

// As a reader gets it: what nobody measures any more goes to 0 by itself (a load, the pause menu, the headset off).
inline Motion Aged(Motion m, uint64_t nowMs) {
    const float k = MotionLevel::Fresh(nowMs > m.tickMs ? nowMs - m.tickMs : 0);
    if (k >= 1) return m;
    m.velocity = level::Mul(m.velocity, k);
    m.push = level::Mul(m.push, k);
    for (float* v : {&m.turn, &m.shake, &m.moving, &m.pushing, &m.turning, &m.amount}) *v *= k;
    if (k <= 0) m.play = false;
    return m;
}

// The word `test <0..1>`: the level held, to look at what it does to the picture.
inline Motion Held(Motion m, float test) {
    if (test >= 0 && m.play) m.amount = level::Clamp01(test);
    return m;
}

}  // namespace rv::comfort
