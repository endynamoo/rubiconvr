#pragma once

// The push behind a sword swing, everything that decides (docs/SWORD-PUSH.md): which swing pushes and how hard, at whom,
// in the air or on the ground, how fast from frame to frame, and when it ends. The idea and the shape of the push (fast
// first, eased out, stopped short, one for each swing, growing while the same swing gets faster) are Genkō: Fallen
// Tsushima's (endynamoo/tsushimavr, MIT, same author), src/game/Lunge.h and AirDash.h; its numbers are in PushConfig.h.
//
// Metres, seconds, the game's world axes (Y up). No Windows or game code: sword_push_selftest.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "camwrite/CamMath.h"
#include "push/PushConfig.h"

namespace rv::swordpush {

using camwrite::Dot;
using camwrite::Len;
using camwrite::V3;

inline V3 Flat(V3 v) { return {v.x, 0, v.z}; }
inline V3 Unit(V3 v, V3 without) {
    const float l = Len(v);
    return l > 1e-4f && std::isfinite(l) ? v * (1 / l) : without;
}

// ---- Which swing, and how hard ---------------------------------------------------------------------------------

struct SwingIn {
    bool on = false;      // the sword is out
    uint8_t arm = 0;
    uint32_t swings = 0;  // counts each swing (blade::Blade)
    float tipSpeed = 0;   // m/s against the AC's body
    double now = 0;
};
enum class SwingDo : uint8_t { None, Start, Raise };

// 0 at the slowest swing that pushes, 1 at the fastest that counts.
inline float Strength(const Config& c, float tipSpeed) { return std::clamp((tipSpeed - c.minSpeed) / (c.fullSpeed - c.minSpeed), 0.0f, 1.0f); }

// One push for each swing. A swing is counted early, while it still gets faster: it starts a push once it is fast enough,
// and raises it while it grows.
class SwingTrigger {
public:
    static constexpr float kOver = 14;      // m/s: the swing is over (BladeFlow.h's own)
    static constexpr float kFaster = 1.03f;  // so much faster is worth a raise

    SwingDo Step(const SwingIn& in, const Config& c, float* strength) {
        if (!in.on) {
            known_ = false;
            return SwingDo::None;
        }
        if (!known_ || in.arm != arm_) {  // just out: a swing counted before is none of ours
            known_ = true;
            arm_ = in.arm;
            seen_ = in.swings;
            open_ = false;
            return SwingDo::None;
        }
        if (in.swings != seen_) {
            seen_ = in.swings;
            open_ = true;
            pushed_ = false;
        }
        if (!open_ || !std::isfinite(in.tipSpeed)) return SwingDo::None;
        if (in.tipSpeed < kOver) {
            open_ = false;
            return SwingDo::None;
        }
        if (!pushed_) {
            if (in.tipSpeed < c.minSpeed) return SwingDo::None;
            if (last_ >= 0 && in.now - last_ < c.cooldown) {  // too soon: none for this one, not a late one
                open_ = false;
                ++soon_;
                return SwingDo::None;
            }
            pushed_ = true;
            last_ = in.now;
        } else {
            if (in.tipSpeed < peak_ * kFaster || peak_ >= c.fullSpeed) return SwingDo::None;
            peak_ = in.tipSpeed;
            *strength = Strength(c, peak_);
            return SwingDo::Raise;
        }
        peak_ = in.tipSpeed;
        *strength = Strength(c, peak_);
        return SwingDo::Start;
    }
    float Peak() const { return peak_; }
    uint32_t TooSoon() const { return soon_; }

private:
    bool known_ = false, open_ = false, pushed_ = false;
    uint8_t arm_ = 0;
    uint32_t seen_ = 0, soon_ = 0;
    double last_ = -1;
    float peak_ = 0;
};

// ---- In the air or on the ground ---------------------------------------------------------------------------------

struct AirIn {
    float airTime = 0;  // the game's: seconds since the AC stood on the ground
    V3 real;            // m/s
    float dt = 0;
};
// The game's own count of seconds off the ground; and rising or falling steeply is the air whatever the count says (the game
// also counts as standing while nothing pulls the AC down).
class AirWatch {
public:
    static constexpr float kOff = 0.05f;          // seconds off the ground (a bump is none)
    static constexpr float kSteep = 0.35f, kFast = 2;  // m/s up or down: over a slope's share of the way, and a little
    static constexpr float kCalm = 0.25f;         // seconds level again

    bool Step(const AirIn& in) {
        const float up = std::fabs(in.real.y);
        steep_ = up > kSteep * Len(Flat(in.real)) + kFast ? steep_ + 1 : 0;
        if (steep_ >= 2) left_ = kCalm;
        else left_ = std::max(0.0f, left_ - in.dt);
        air_ = in.airTime > kOff || left_ > 0;
        return air_;
    }
    bool Air() const { return air_; }

private:
    int steep_ = 0;
    float left_ = 0;
    bool air_ = false;
};

// ---- At whom ----------------------------------------------------------------------------------------------------------

struct Foe {
    V3 at;             // where it stands
    float radius = 0;
    float height = 0;
    uint64_t handle = 0;
};
enum class At : uint8_t { Locked, Near, Ahead };
inline const char* AtText(At a) { return a == At::Locked ? "the locked enemy" : a == At::Near ? "the nearest enemy in view" : "nobody, straight ahead"; }

struct AimIn {
    V3 ac;               // where the AC stands
    float acHeight = 10;
    bool air = false;
    V3 eye, view{0, 0, 1};
    bool locked = false;
    V3 lockPoint;        // a point in the locked enemy (PlayerIns +0x5F0)
};
struct Aim {
    At at = At::Ahead;
    int foe = -1;          // the index; -1: none (or the locked one, known by its point only)
    V3 way{0, 0, 1};       // unit; flat on the ground
    float away = 0;        // from the AC's middle to the enemy's hull
    float room = 1e9f;     // ... less what is kept free
    bool reaches = false;  // an enemy, and near enough
};

inline constexpr float kLockRadius = 5, kLockApart = 15;  // a locked enemy that is not on the list; how far from its point one on it may be

inline V3 Middle(const Foe& f) { return {f.at.x, f.at.y + f.height * 0.5f, f.at.z}; }

// The way and the room to one enemy. On the ground both are flat: the AC is not pushed off it or into it.
inline void WayTo(const AimIn& in, const Foe& f, const Config& c, Aim* a) {
    V3 to = Middle(f) - V3{in.ac.x, in.ac.y + in.acHeight * 0.5f, in.ac.z};
    if (!in.air) to = Flat(to);
    a->way = Unit(to, Unit(Flat(in.view), {0, 0, 1}));
    a->away = Len(to) - f.radius;
    a->room = a->away - c.stopShort;
    a->reaches = a->away <= c.reach;
}

// The locked enemy; else the nearest within the cone round the view; else nobody.
inline Aim Choose(const AimIn& in, const Foe* foes, int n, const Config& c) {
    Aim best;
    best.way = Unit(Flat(in.view), {0, 0, 1});
    if (in.locked) {
        float least = kLockApart;
        for (int i = 0; i < n; ++i) {
            const float d = std::min(Len(foes[i].at - in.lockPoint), Len(Middle(foes[i]) - in.lockPoint));
            if (d < least) least = d, best.foe = i;
        }
        Foe point;
        point.at = in.lockPoint;
        point.radius = kLockRadius;
        best.at = At::Locked;
        WayTo(in, best.foe >= 0 ? foes[best.foe] : point, c, &best);
        return best;
    }
    const V3 view = Unit(in.view, {0, 0, 1});
    const float least = std::cos(c.cone * camwrite::kDegToRad);
    float nearest = 1e9f;
    for (int i = 0; i < n; ++i) {
        const V3 to = Middle(foes[i]) - in.eye;
        if (Dot(Unit(to, view), view) < least) continue;
        Aim a;
        a.at = At::Near;
        a.foe = i;
        WayTo(in, foes[i], c, &a);
        if (a.reaches && a.away < nearest) nearest = a.away, best = a;
    }
    return best;
}

// ---- The push ------------------------------------------------------------------------------------------------------------

enum class End : uint8_t { None, Done, Close, Past, Stuck, Late, Gone, Shut, Taken, Next };
inline const char* EndText(End e) {
    switch (e) {
        case End::None: return "still going";
        case End::Done: return "done";
        case End::Close: return "stopped short of the enemy";
        case End::Past: return "the enemy is behind now";
        case End::Stuck: return "something is in the way";
        case End::Late: return "the game stood still, or this thread was late";
        case End::Gone: return "the AC or the enemy is gone";
        case End::Shut: return "the sword is off, or not in play";
        case End::Taken: return "the game moves the AC this way itself now";
        case End::Next: return "the next swing goes on from here";
    }
    return "?";
}

struct PushIn {
    double now = 0;
    float dt = 0;       // the game's frame
    V3 own, real;       // m/s: the AC's velocity without the push, and what it really travelled
    V3 way;             // to the enemy now, unit
    float room = 1e9f;
};

// How far, for how long: v(t) = 2 D / T (1 - t / T), fast first and eased out, D in all.
class Push {
public:
    static constexpr float kBrake = 0.08f;       // seconds: never so fast that the room is gone within them
    static constexpr float kLeast = 0.5f;        // metres: less is no push
    static constexpr float kStuckAfter = 0.1f, kStuckShare = 0.25f, kStuckLeast = 1.5f;

    // False: too near to push at all.
    bool Start(const Config& c, float strength, bool air, const Aim& aim, V3 own, double now) {
        *this = Push{};
        air_ = air;
        share_ = aim.reaches ? 1.0f : c.free;
        first_ = aim.way;
        base_ = std::max(0.0f, Dot(own, aim.way));
        t0_ = now;
        strength_ = -1;
        Raise(c, strength, aim.room);
        run_ = distance_ >= kLeast;
        return run_;
    }
    // The same swing got faster.
    void Raise(const Config& c, float strength, float room) {
        if (strength <= strength_) return;
        strength_ = strength;
        distance_ = std::min((air_ ? c.air : c.ground).At(strength) * share_, done_ + std::max(0.0f, room));
        seconds_ = std::max((air_ ? c.airTime : c.groundTime).At(strength), 2 * distance_ / c.most);
    }

    // For the game's next frame. `add`: m/s to put on the AC's own along in.way; `total`: what it then has that way.
    // The push never gives more than its own speed, and nothing at all while the AC goes that fast without it (the game's
    // own dash): it does not stack.
    End Step(const PushIn& in, float* add, float* total) {
        *add = *total = 0;
        if (!run_) return End::Done;
        const float dt = std::clamp(in.dt, 0.001f, 0.05f), t = static_cast<float>(in.now - t0_);
        // What the last frames gave, against what was asked of them.
        asked_ += added_ * dt;
        got_ += std::max(0.0f, Dot(in.real, in.way)) * dt;
        const float own = Dot(in.own, in.way);
        End end = End::None;
        if (Dot(in.way, first_) < 0) end = End::Past;
        else if (in.room <= 0) end = End::Close;
        else if (t >= seconds_) end = End::Done;
        else if (t > kStuckAfter && asked_ > kStuckLeast && got_ < kStuckShare * asked_) end = End::Stuck;
        if (end != End::None) {
            run_ = false;
            return end;
        }
        // The middle of the frame it is for, so that the steps add up to the distance.
        const float v = 2 * distance_ / seconds_ * std::max(0.0f, 1 - (t + dt * 0.5f) / seconds_);
        const float most = std::max(0.0f, in.room / kBrake - std::max(0.0f, own));
        added_ = std::min(std::clamp(base_ + v - own, 0.0f, v), most);
        done_ += added_ * dt;
        *add = added_;
        *total = std::min(base_ + v, in.room / kBrake);  // not on top of `own`: with `way carry` that has the push in it
        return End::None;
    }
    bool Runs() const { return run_; }
    void Stop() { run_ = false; }
    float Distance() const { return distance_; }
    float Seconds() const { return seconds_; }
    float Base() const { return base_; }
    float Given() const { return done_; }  // metres the push itself has asked for
    float Gone() const { return got_; }    // metres the AC went that way meanwhile
    bool Air() const { return air_; }

private:
    bool run_ = false, air_ = false;
    float share_ = 1, strength_ = 0, distance_ = 0, seconds_ = 1, base_ = 0;
    float added_ = 0, done_ = 0, asked_ = 0, got_ = 0;
    double t0_ = 0;
    V3 first_;
};

// ---- Is it the velocity? ----------------------------------------------------------------------------------------------

// Nothing is written before the movement module's velocity has been the AC's: over 30 frames on the move, what it says
// against how far the AC really came. A place on the exe's say-so alone is not enough.
class Proof {
public:
    static constexpr int kEnough = 30, kWindow = 40, kLost = 60;
    static constexpr float kMoving = 3;                      // m/s: slower frames tell nothing
    static constexpr float kApart = 0.03f, kShare = 0.12f;   // metres, and this much of the way
    static constexpr float kPutElsewhere = 25;               // metres in a frame: placed, not moved

    void Step(uint32_t step, V3 at, V3 real, float dt) {
        const bool next = have_ && step == step_ + 1;
        const V3 went = at - at_;
        have_ = true;
        step_ = step;
        at_ = at;
        const float came = std::max(Len(went), Len(real) * dt);
        if (!next || !(dt > 0.0005f) || came < kMoving * dt || came > kPutElsewhere) return;
        const float off = Len(went - real * dt);
        const bool ok = off <= kApart + kShare * came;
        bits_ = (bits_ << 1) | (ok ? 1u : 0u);
        seen_ = std::min(seen_ + 1, kWindow);
        wrong_ = ok ? 0 : wrong_ + 1;
        went_ = went;
        said_ = real * dt;
        int good = 0;
        for (int i = 0; i < seen_; ++i) good += static_cast<int>((bits_ >> i) & 1);
        good_ = good;
        if (good >= kEnough) proven_ = true;
        if (wrong_ >= kLost) proven_ = false;
    }
    bool Proven() const { return proven_; }
    int Good() const { return good_; }
    int Seen() const { return seen_; }
    V3 Went() const { return went_; }  // the last frame looked at: how far it came, and what the velocity said
    V3 Said() const { return said_; }

private:
    bool have_ = false, proven_ = false;
    uint32_t step_ = 0;
    V3 at_, went_, said_;
    uint64_t bits_ = 0;
    int seen_ = 0, good_ = 0, wrong_ = 0;
};

}  // namespace rv::swordpush
