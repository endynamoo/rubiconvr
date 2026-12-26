#pragma once
// The lunge that begins and ends softly (docs/SWORD-PUSH.md "The soft lunge", docs/COMFORT.md): how fast the push may change, the curve it goes by, and how
// it lets go. The present one (PushMath.h) is at up to 220 m/s in one frame, and stops in one: 27 m/s of the pilot's own. Whether a push is a soft one is
// comfort::SoftLunge's to say (comfort/ComfortConfig.h).
//
// The curve is worked out anew each frame from where the AC is and how fast it really goes, not from the clock. So a frame that was missed, an ask the
// game did not take, a wall, or an enemy that moves makes no jump: the next speed is never further than one frame's change from the last one.
//
//   speed up   evenly (`a`), the first and the last of it rounded over kRound, to `top`
//   go on      at `top`
//   slow down  evenly, and the last metres run out like a spring's
//
// `a` is the least that still gets there as soon as the hard lunge would, and kLater; never over kMost: then it takes a little longer.
//
// In slow motion (blade/KillSlow.h) the pilot sees the AC's speed times the world's: the limits are the pilot's, so everything here is in real seconds.
// Metres and seconds of the game's. Pure: soft_lunge_selftest.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "camwrite/CamMath.h"

namespace rv::swordpush::soft {

using camwrite::Dot;
using camwrite::Len;
using camwrite::V3;

inline constexpr float kYours = 8.19f;    // the AC's metres in one of the pilot's
inline constexpr float kMost = 1600;      // m/s2: 2.7 m/s of the pilot's in one frame at 72 a second (a quick boost of the game's: 8, and 35 at the most)
inline constexpr float kLeast = 200;      // m/s2: no slower than this, however much time there is
inline constexpr float kBrake = 1.25f;    // so much harder it may slow down, for what the curve did not foresee
inline constexpr float kRound = 0.02f;    // s from no change of speed to all of it
inline constexpr float kNear = 22;        // 1/s: the last metres: the speed is so many times the room
inline constexpr float kLater = 0.03f;    // s after the hard lunge the blow may land, for a softer way there
inline constexpr float kThird = 4.5f;     // speeding up, going on and slowing down take a third each: D = a T^2 / 4.5
inline constexpr float kLongest = 1.5f;   // s: further ahead it does not reckon
inline constexpr float kAskMost = 290;    // m/s: the bridge refuses 300 (bridge/MoveObjects.h kFastestAsk)
inline constexpr float kGone = 1.0f;      // m/s: less of a push is none
inline constexpr float kLetGoMost = 0.5f; // s: longer it is not let go of
inline constexpr float kSlowest = 0.1f;   // of the world's own speed (KillSlow.h)

inline V3 Within(V3 v, float most) {
    const float l = Len(v);
    return l > most && l > 0 ? v * (most / l) : v;
}

// The fastest (against the enemy) that `a` can still brake evenly within `room`; the last of it runs out softly.
inline float Toward(float room, float a, float k = kNear) {
    if (!(room > 0)) return 0;
    const float last = a / (k * k);
    return room <= last ? k * room : std::sqrt(2 * a * (room - last * 0.5f));
}

// How the push gets from one frame's velocity to the next: along the way no faster than the curve's `a`, aside (a fall or a strafe is held up) and in all no
// faster than kMost, and never at once at all of it.
class Ease {
public:
    // `now`: what the push really did in the last frame. The push for the next one.
    V3 Next(V3 now, V3 want, V3 way, float a, float dt, float world) {
        want = Within(want, kAskMost);
        const float real = std::max(dt / world, 0.001f);  // a second of the pilot's; `a / world`: the game's m/s in one
        const V3 whole = (want - now) * (1 / real);
        const float along = Dot(whole, way), up = a / world, down = a * kBrake / world, all = std::max(kMost / world, down);
        const V3 to = Within(way * std::clamp(along, -down, up) + Within(whole - way * along, kMost / world), all);
        g_ = g_ + Within(to - g_, all * real / kRound);
        // Never past what is wanted, once that is no further than this frame may go.
        if (Len(whole - to) <= 1e-3f * all && Dot(whole - g_, whole) <= 0) {
            g_ = whole;
            return want;
        }
        return Within(now + g_ * real, kAskMost);
    }

private:
    V3 g_;  // how fast it changes now, m/s in a real second
};

struct Curve {
    float a = kMost;  // m/s2
    float top = 0;    // m/s, against the enemy
};

// The curve that covers `room` with that change of speed, from `from` m/s (against the enemy) on.
inline Curve CurveOf(float a, float room, float from) {
    const float v = std::max(from, 0.0f), seconds = (std::sqrt(v * v + 4 * a * std::max(room, 0.0f) / kThird) - v) * kThird / (2 * a);
    return {a, v + a * seconds / 3};
}

// The speed for the next frame, against the enemy: `room` is what is left, `now` how fast it goes at it.
inline float SpeedFor(const Curve& c, float room, float now, float dt, float world) {
    const float real = dt / world;
    // The ask acts in the next frame, and a change of speed needs kRound: it brakes for where the AC is by then.
    const float seen = Toward(room - std::max(now, 0.0f) * world * (real * 0.5f + kRound * 0.5f), c.a);
    return std::min(c.top, seen) / world;
}

struct Way {
    float room = 0;      // metres
    float now = 0;       // m/s along it, all of it
    float own = 0;       // ... the AC's own: it is never held back
    float foe = 0;       // ... the enemy's, away from us
    float most = 220;    // ... never more than this
    float world = 1;     // the world's speed
    float reach = 2;     // metres before the end: there by then
};

// Real seconds until it is `reach` before the end, and `end` before it (the second one).
struct Times {
    float reach = 0, end = 0;
};
inline Times TimesOf(const Curve& c, const Way& w, float end) {
    constexpr float kStep = 1.0f / 90;
    Ease ease;
    Times t;
    float room = w.room, v = w.now;
    for (float at = 0; at < kLongest; at += kStep) {
        const float dt = kStep * w.world;
        const float want = std::max(std::min(w.foe + SpeedFor(c, room, v - w.foe, dt, w.world), w.most), w.own);
        v = ease.Next({0, 0, v}, {0, 0, want}, {0, 0, 1}, c.a, dt, w.world).z;
        const float goes = (v - w.foe) * dt;
        if (!(t.reach > 0) && room - goes <= w.reach) t.reach = at + (goes > 0 ? kStep * std::clamp((room - w.reach) / goes, 0.0f, 1.0f) : 0);
        room -= goes;
        if (room <= end) {
            t.end = at + kStep;
            return t;
        }
    }
    if (!(t.reach > 0)) t.reach = kLongest;
    t.end = kLongest;
    return t;
}

// When the hard lunge (2 r / (T - t), PushMath.h Push) is `reach` before the end, with every ask taken.
inline float HardBy(const Way& w, float seconds, float tail) {
    constexpr float kStep = 0.005f;
    float room = w.room, at = 0;
    for (; at < kLongest && room > w.reach; at += kStep) room -= std::max(std::min(2 * room / std::max(seconds - at, tail), w.most), w.own) * w.world * kStep;
    return at;
}

// The softest curve that is there by `by`; the hardest that is allowed, if none is.
inline Curve Plan(const Way& w, float by) {
    auto at = [&](float a) { return CurveOf(a, w.room, (w.now - w.foe) * w.world); };
    if (TimesOf(at(kMost), w, 0.3f).reach >= by) return at(kMost);
    float lo = kLeast, hi = kMost;
    for (int i = 0; i < 9; ++i) {
        const float mid = std::sqrt(lo * hi);
        (TimesOf(at(mid), w, 0.3f).reach > by ? lo : hi) = mid;
    }
    return at(hi);
}

// How fast an enemy moves, from its places, evened a little: a lunge at one that flies has to be that much faster.
class Pace {
public:
    static constexpr float kEven = 0.35f;     // of each new look
    static constexpr float kPut = 330;        // m/s: put elsewhere, not moved
    V3 Step(V3 at, uint32_t step, float dt) {
        const uint32_t steps = step - step_;
        if (have_ && steps >= 1 && steps <= 4 && dt > 0.0005f) {
            const V3 v = (at - at_) * (1 / (dt * static_cast<float>(steps)));
            if (Len(v) < kPut) v_ = v_ + (v - v_) * kEven;
        }
        if (!have_ || steps) at_ = at, step_ = step;
        have_ = true;
        return v_;
    }

private:
    bool have_ = false;
    uint32_t step_ = 0;
    V3 at_, v_;
};

// The end of a soft push: what is left of it goes as evenly as it came. True while there is an ask to make.
class LetGo {
public:
    void Begin(const Ease& ease, V3 way, double now) {
        ease_ = ease;
        way_ = way;
        from_ = now;
        on_ = true;
    }
    bool Step(V3 push, float dt, float world, double now, V3* ask) {
        if (!on_) return false;
        const V3 next = ease_.Next(push, {}, way_, kMost, std::clamp(dt, 0.001f, 0.05f), world);
        if (Len(next) < kGone || now - from_ > kLetGoMost) {
            on_ = false;
            return false;
        }
        *ask = next;
        return true;
    }
    void Stop() { on_ = false; }
    bool On() const { return on_; }
    double From() const { return from_; }

private:
    bool on_ = false;
    double from_ = 0;
    V3 way_{0, 0, 1};
    Ease ease_;
};

}  // namespace rv::swordpush::soft
