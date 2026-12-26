#pragma once

// The push behind a sword swing, everything that decides (docs/SWORD-PUSH.md): which swing pushes and how hard, at whom,
// in the air or on the ground, how fast from frame to frame, when it ends, and when the swing lands. The idea and the shape
// of the push (fast first, eased out, stopped short, one for each swing, growing while the same swing gets faster) and of
// the magnet (a swing in range goes all the way, and lands as one arrives, once) are Genkō: Fallen Tsushima's
// (endynamoo/tsushimavr, MIT, same author), src/game/Lunge.h, AirDash.h and PunchDash.h; the numbers are PushConfig.h's.
//
// Metres, seconds, the game's world axes (Y up). No Windows or game code: sword_push_selftest.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "camwrite/CamMath.h"
#include "push/PushConfig.h"
#include "push/SoftLunge.h"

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
    bool on = false;      // the sword is out, or has just gone in after its last swing
    uint32_t swings = 0;  // Blade::swings, swingTop, swungAt
    float top = 0;
    double swungAt = -1;
    double now = 0;
};
enum class SwingDo : uint8_t { None, Start, Raise, Skip };
enum class Skipped : uint8_t { None, Soon, Late, Slow, Away };
inline const char* SkippedText(Skipped s) {
    switch (s) {
        case Skipped::None: return "";
        case Skipped::Soon: return "too soon after the last one (cooldown)";
        case Skipped::Late: return "it was seen too late: this thread was held up";
        case Skipped::Slow: return "slower than min_speed";
        case Skipped::Away: return "the sword is away, or not in play";
    }
    return "?";
}

// 0 at the slowest swing that pushes, 1 at the fastest that counts.
inline float Strength(const Config& c, float tipSpeed) { return std::clamp((tipSpeed - c.minSpeed) / (c.fullSpeed - c.minSpeed), 0.0f, 1.0f); }

// One push for each swing. A swing is counted early, while it still gets faster: it starts a push at once, and raises it
// while it grows. It goes by the number, the top speed and the time the blade says, never by the speed of the moment: in
// run66 this thread was held up for some 80 ms now and then, and a short swing was over when it looked again. No swing is
// passed over in silence: Skip, and why.
class SwingTrigger {
public:
    static constexpr float kFaster = 1.03f;  // so much faster is worth a raise
    static constexpr float kLate = 0.4f;     // s after it was counted: too late to begin
    static constexpr float kGrows = 1.5f;    // s: so long a swing may still get faster (its wind-up came first)

    SwingDo Step(const SwingIn& in, const Config& c, float* strength) {
        const bool fresh = in.now - in.swungAt <= kLate;
        if (!have_) {
            have_ = true;
            number_ = in.swings && fresh ? in.swings - 1 : in.swings;
        }
        if (in.swings != number_) {
            if (open_ && !pushed_) return Skip(Skipped::Slow);  // the one before; this one is next time's
            number_ = in.swings;
            peak_ = in.top;
            pushed_ = false;
            open_ = number_ != 0;  // 0: counted from nothing again
            if (!open_) return SwingDo::None;
            if (!in.on) return Skip(Skipped::Away);
            if (!fresh) return Skip(Skipped::Late);
        }
        if (open_ && !in.on) {  // put away, or a menu: it does not begin or grow behind that
            if (!pushed_) return Skip(Skipped::Away);
            open_ = false;
        }
        if (!open_ || !std::isfinite(in.top)) return SwingDo::None;
        if (!pushed_) {
            peak_ = in.top;
            if (in.top < c.minSpeed) return in.now - in.swungAt > kGrows ? Skip(Skipped::Slow) : SwingDo::None;
            if (last_ >= 0 && in.now - last_ < c.cooldown) return Skip(Skipped::Soon);  // none for this one, not a late one
            pushed_ = true;
            last_ = in.now;
            *strength = Strength(c, peak_);
            return SwingDo::Start;
        }
        if (in.now - last_ > kGrows) open_ = false;
        if (!open_ || in.top < peak_ * kFaster || peak_ >= c.fullSpeed) return SwingDo::None;
        peak_ = in.top;
        *strength = Strength(c, peak_);
        return SwingDo::Raise;
    }
    uint32_t Number() const { return number_; }
    float Peak() const { return peak_; }
    Skipped Why() const { return why_; }

private:
    SwingDo Skip(Skipped why) {
        open_ = false;
        why_ = why;
        return SwingDo::Skip;
    }
    bool have_ = false, open_ = false, pushed_ = false;
    uint32_t number_ = 0;
    double last_ = -1;
    float peak_ = 0;
    Skipped why_ = Skipped::None;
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
//
// The reticle says who is meant (the owner, run66: "the actual aiming for the sword is from the reticle"), not the arm and
// not the lock: the enemy it is on, or nearest to. A lock wins only while the reticle is not clearly on somebody else, and while the sword
// gets to the locked one.

struct Foe {
    V3 at;             // where it stands
    float radius = 0;
    float height = 0;
    uint64_t handle = 0;
};
enum class At : uint8_t { Locked, Reticle, Ahead };
inline const char* AtText(At a) { return a == At::Locked ? "the locked enemy" : a == At::Reticle ? "the enemy at the reticle" : "nobody, straight ahead"; }

struct AimIn {
    V3 ac;               // where the AC stands
    float acHeight = 10;
    bool air = false;
    V3 eye, view{0, 0, 1};  // the line of sight through the reticle
    bool locked = false;
    V3 lockPoint;        // a point in the locked enemy (PlayerIns +0x5F0)
};
struct Aim {
    At at = At::Ahead;
    int foe = -1;          // the index; -1: none (or the locked one, known by its point only)
    V3 way{0, 0, 1};       // unit; flat on the ground
    float away = 0;        // that way, from the AC's middle to the enemy's hull
    float room = 1e9f;     // ... less what is kept free
    float gap = 1e9f;      // from the AC's middle to its hull, whatever the way
    float off = 180;       // degrees between the reticle and its hull
    bool reaches = false;  // an enemy, and near enough
};

inline constexpr float kLockRadius = 5, kLockApart = 15;  // a locked enemy that is not on the list; how far from its point one on it may be
inline constexpr float kLift = 6;      // metres an enemy may hover over the AC's middle before the magnet lifts the AC off the ground
inline constexpr float kOn = 4;        // degrees: the reticle is on it, or as good as
inline constexpr float kAlike = 3;     // degrees: two so alike, and the nearer one is meant
inline constexpr float kMeet = 2;      // metres past the stop at which the blade is in it

// The point of its middle line nearest to that height.
inline V3 Axis(const Foe& f, float y) {
    const float h = std::max(f.height, 0.0f), r = std::min(std::max(f.radius, 0.0f), h * 0.5f);
    return {f.at.x, std::clamp(y, f.at.y + r, f.at.y + h - r), f.at.z};
}

// The way and the room to one enemy. On the ground both are flat: the AC is not pushed off it or into it. Only to an enemy
// that hovers over it, in the magnet's range, does it go up.
inline void WayTo(const AimIn& in, const Foe& f, const Config& c, Aim* a) {
    const V3 me{in.ac.x, in.ac.y + in.acHeight * 0.5f, in.ac.z};
    const V3 all = Axis(f, me.y) - me;
    a->gap = Len(all) - f.radius;
    const bool lift = c.magnet && all.y > kLift && a->gap <= c.magnetGround.most;
    const V3 to = in.air || lift ? all : Flat(all);
    a->way = Unit(to, Unit(Flat(in.view), {0, 0, 1}));
    a->away = Len(to) - f.radius;
    a->room = a->away - c.stopShort;
    a->reaches = a->away <= c.reach;
}

// Degrees from the line of sight to its hull; 0: on it.
inline float OffReticle(const AimIn& in, const Foe& f) {
    const V3 view = Unit(in.view, {0, 0, 1});
    const float flat = Len(Flat(view)), far1 = Len(Flat(f.at - in.eye));
    const V3 to = Axis(f, flat > 0.05f ? in.eye.y + view.y / flat * far1 : in.eye.y) - in.eye;
    const float d = Len(to);
    if (!(d > f.radius)) return 0;
    const float between = std::acos(std::clamp(Dot(to, view) / d, -1.0f, 1.0f)), half = std::asin(std::clamp(f.radius / d, 0.0f, 1.0f));
    return std::max(0.0f, between - half) / camwrite::kDegToRad;
}

inline Aim Choose(const AimIn& in, const Foe* foes, int n, const Config& c) {
    auto look = [&](const Foe& f, int i, At at) {
        Aim a;
        a.at = at;
        a.foe = i;
        WayTo(in, f, c, &a);
        a.off = OffReticle(in, f);
        return a;
    };
    // Those the magnet reaches go first: at the others the sword can only point.
    const float pull = !c.magnet ? 0.0f : in.air ? c.magnetAir.most : c.magnetGround.most;
    Aim best;
    best.way = Unit(Flat(in.view), {0, 0, 1});
    for (const float most : {pull, c.reach}) {
        float least1 = c.cone;
        for (int i = 0; i < n; ++i)
            if (const Aim a = look(foes[i], i, At::Reticle); a.gap <= most) least1 = std::min(least1, a.off);
        for (int i = 0; i < n; ++i) {
            const Aim a = look(foes[i], i, At::Reticle);
            if (a.gap <= most && a.off <= std::min(least1 + kAlike, c.cone) && a.gap < best.gap) best = a;
        }
        if (best.foe >= 0) break;
    }
    if (!in.locked) return best;
    int which = -1;
    float least = kLockApart;
    for (int i = 0; i < n; ++i) {
        const float d = std::max(0.0f, Len(Axis(foes[i], in.lockPoint.y) - in.lockPoint) - foes[i].radius);
        if (d < least) least = d, which = i;
    }
    Foe point;
    point.at = in.lockPoint;
    point.radius = kLockRadius;
    const Aim lock = look(which >= 0 ? foes[which] : point, which, At::Locked);
    const bool clear = best.off <= kOn && lock.off > best.off + kOn;
    const bool nearer = lock.gap > pull && best.gap <= pull;  // the sword does not get to the locked one, but to this one
    return best.foe >= 0 && best.foe != which && (clear || nearer) ? best : lock;
}

// The magnet: this swing goes all the way to it, and lands.
inline bool Pulls(const Config& c, const Aim& a, bool air, float strength) {
    return c.magnet && a.foe >= 0 && a.gap <= (air ? c.magnetAir : c.magnetGround).At(strength);
}

// ---- The push ------------------------------------------------------------------------------------------------------------

enum class End : uint8_t { None, Done, Close, Past, Stuck, Late, Gone, Shut, Taken, Next, Away };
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
        case End::Away: return "the enemy got away";
    }
    return "?";
}

struct PushIn {
    double now = 0;
    float dt = 0;       // the game's frame
    V3 own, real;       // m/s: the AC's velocity without the push, and what it really travelled
    V3 way;             // to the enemy now, unit
    float room = 1e9f;
    // For a soft one only (SoftLunge.h).
    V3 foe;             // m/s: how fast the enemy moves
    float world = 1;    // the world's speed: under 1 in slow motion
};
// A push that begins and ends softly: what the AC is doing as it begins, and the world's speed.
struct Softly {
    V3 push;            // m/s: what a push before this one still does
    float world = 1;
};
struct PushOut {
    V3 ask;             // m/s to put on the AC's own, for the game's next frame
    float add = 0;      // ... along the way
    float total = 0;    // what the AC then goes that way (`way carry`)
};

// Start: so far, for so long: v(t) = 2 D / T (1 - t / T), fast first and eased out, D in all, on top of the AC's own.
// Pull: all of the room to an enemy, wherever it goes meanwhile. The same shape, worked out again each frame from the room
// that is left: r(t) = D (1 - t / T)^2 has the speed 2 r / (T - t). It counts the AC's own speed that way in, and holds
// up what the AC does aside, so that a strafe or a fall does not carry it past.
// Softly: the same way, to the same end and as good as in the same time, by the curve of SoftLunge.h. All of that is in Soften and SoftStep: without it not a
// bit of the two above changes.
class Push {
public:
    static constexpr float kBrake = 0.08f;       // seconds: never so fast that the room is gone within them
    static constexpr float kLeast = 0.5f;        // metres: less is no push
    static constexpr float kStuckAfter = 0.1f, kStuckShare = 0.25f, kStuckLeast = 1.5f;
    static constexpr float kPullStuck = 0.3f;    // a pull tries for longer: the game's own moves may hold the AC for a moment
    static constexpr float kPullTries = 20;      // m/s: asked for less, a pull is not held by anything
    static constexpr float kPullLeast = 0.15f, kPullTail = 0.06f, kPullOver = 0.3f;  // s: the shortest; its last bit; how late it may get there
    static constexpr float kThere = 0.3f;        // metres
    static constexpr float kAside = 60;          // m/s: more than this aside is not held up
    static constexpr float kSoftOver = 0.1f;     // s: a soft one may take so much longer than it reckons, and be so much later than the other before it gives up
    static constexpr float kSoftOff = 15, kSoftSlow = 0.15f;  // m/s of the AC's own or the enemy's, and of the world's speed: further off, and it reckons again
    static constexpr float kSoftHeld = 4;        // m/s: a soft push that does less than half of so much is held by something

    // False: too near to push at all.
    bool Start(const Config& c, float strength, bool air, const Aim& aim, V3 own, double now, const Softly* softly = nullptr) {
        Begin(air, aim, own, now, softly);
        most_ = c.most;
        share_ = aim.reaches ? 1.0f : c.free;
        Raise(c, strength, aim.room, now);
        run_ = distance_ >= kLeast;
        return run_;
    }
    bool Pull(const Config& c, float strength, bool air, const Aim& aim, V3 own, double now, const Softly* softly = nullptr) {
        Begin(air, aim, own, now, softly);
        pull_ = true;
        most_ = c.most;
        Raise(c, strength, aim.room, now);
        run_ = aim.room >= kLeast;
        return run_;
    }
    // The same swing got faster.
    void Raise(const Config& c, float strength, float room, double now) {
        if (strength <= strength_) return;
        const bool first = strength_ < 0;
        strength_ = strength;
        distance_ = done_ + std::max(0.0f, room);
        if (pull_) {
            const float t = static_cast<float>(now - t0_), to = t + std::max(kPullLeast, 2 * std::max(0.0f, room) / c.magnetSpeed.At(strength));
            seconds_ = first ? to : std::min(seconds_, to);
            if (soft_) {
                hard_ = first ? to : std::min(hard_, to);
                Soften(std::max(0.0f, room), hard_ - t);
            }
            return;
        }
        distance_ = std::min((air_ ? c.air : c.ground).At(strength) * share_, distance_);
        seconds_ = std::max((air_ ? c.airTime : c.groundTime).At(strength), 2 * distance_ / c.most);
        if (soft_) Soften(distance_ - done_, seconds_ - static_cast<float>(now - t0_));
    }

    // A plain push that is over, and its swing got faster (the wind-up was counted, and now comes the cut): what the stronger
    // one would have gone further. False: nothing to add.
    bool More(const Config& c, float strength, float room, V3 own, double now, const Softly* softly = nullptr) {
        if (run_ || pull_ || strength <= strength_) return false;
        const float left = std::min((air_ ? c.air : c.ground).At(strength) * share_ - gave_ - done_, room);
        if (left < kLeast) return false;
        gave_ += done_;
        done_ = added_ = asked_ = got_ = 0;
        base_ = std::max(0.0f, Dot(own, first_));
        t0_ = moved_ = now;
        strength_ = strength;
        distance_ = left;
        seconds_ = std::max((air_ ? c.airTime : c.groundTime).At(strength), 2 * left / c.most);
        if (soft_ && softly) {
            gone_ = 0;
            Doing(own, *softly);
            Soften(left, seconds_);
        }
        return run_ = true;
    }

    // The push never gives more than its own speed, and nothing at all while the AC goes that fast without it (the game's
    // own dash): it does not stack.
    End Step(const PushIn& in, PushOut* out) {
        *out = PushOut{};
        if (!run_) return End::Done;
        if (soft_) return SoftStep(in, out);
        const float dt = std::clamp(in.dt, 0.001f, 0.05f), t = static_cast<float>(in.now - t0_);
        // What the last frames gave, against what was asked of them.
        asked_ += added_ * dt;
        got_ += std::max(0.0f, Dot(in.real, in.way)) * dt;
        if (added_ < kPullTries || Dot(in.real, in.way) >= kStuckShare * added_) moved_ = in.now;
        const bool stuck = pull_ ? in.now - moved_ > kPullStuck : t > kStuckAfter && asked_ > kStuckLeast && got_ < kStuckShare * asked_;
        const float own = Dot(in.own, in.way);
        End end = End::None;
        if (Dot(in.way, first_) < 0) end = End::Past;
        else if (in.room <= (!pull_ ? 0.0f : t < seconds_ ? kThere : kMeet)) end = End::Close;  // one that moves is never quite reached
        else if (t >= seconds_ + (pull_ ? kPullOver : 0.0f)) end = pull_ ? End::Away : End::Done;
        else if (stuck) end = End::Stuck;
        if (end != End::None) {
            run_ = false;
            return end;
        }
        if (pull_) {
            const float want = std::min({2 * in.room / std::max(seconds_ - t, kPullTail), in.room / dt, most_});
            added_ = std::max(0.0f, want - own);
            V3 aside = in.own - in.way * own;
            if (!(std::fabs(in.way.y) > 1e-3f) && !air_) aside.y = 0;  // on the ground, up and down are the floor's
            const float a = Len(aside);
            if (a > kAside) aside = aside * (kAside / a);
            out->ask = in.way * added_ - aside;
            out->total = std::max(want, own);
        } else {
            // The middle of the frame it is for, so that the steps add up to the distance.
            const float v = 2 * distance_ / seconds_ * std::max(0.0f, 1 - (t + dt * 0.5f) / seconds_);
            const float most = std::max(0.0f, in.room / kBrake - std::max(0.0f, own));
            added_ = std::min(std::clamp(base_ + v - own, 0.0f, v), most);
            out->ask = in.way * added_;
            out->total = std::min(base_ + v, in.room / kBrake);  // not on top of `own`: with `way carry` that has the push in it
        }
        done_ += added_ * dt;
        out->add = added_;
        return End::None;
    }
    bool Runs() const { return run_; }
    bool Pulling() const { return pull_; }
    void Stop() { run_ = false; }
    float Distance() const { return distance_; }
    float Seconds() const { return seconds_; }
    float Base() const { return base_; }
    float Given() const { return done_; }  // metres the push itself has asked for
    float Gone() const { return got_; }    // metres the AC went that way meanwhile
    bool Air() const { return air_; }
    bool Soft() const { return soft_; }
    const soft::Ease& Easing() const { return ease_; }  // for what lets go of it (soft::LetGo)

private:
    // The curve for what is left, so that it is there when the present push would be. `left`: that one's seconds.
    void Soften(float room, float left) {
        soft::Way w;
        w.room = room;
        w.world = world_;
        w.most = most_;
        if (pull_) {
            w.now = own_ + did_, w.own = own_, w.foe = foe_;
            w.reach = room > 2 * kMeet ? kMeet : room * 0.5f;  // the blow lands from there on
        } else {
            w.now = did_, w.reach = 0.1f * room;  // the push by itself, whatever the AC does besides
        }
        const float hard = pull_ ? soft::HardBy(w, std::max(left, kPullTail), kPullTail) + soft::kLater : 0.75f * std::max(left, 0.05f);  // (its last tenth is slow)
        const soft::Curve c = soft::Plan(w, hard);
        curve_.a = std::max(planned_ ? curve_.a : 0.0f, c.a);  // a swing that got faster takes nothing back
        curve_.top = std::max(planned_ ? curve_.top : 0.0f, c.top);
        planned_ = true;
        seconds_ = gone_ + soft::TimesOf(curve_, w, kThere).end + kSoftOver;
        ownThen_ = own_, foeThen_ = foe_, worldThen_ = world_;
    }

    // One frame of a soft one. What the game really did is `real`, and all that is new goes on from there.
    End SoftStep(const PushIn& in, PushOut* out) {
        const float dt = std::clamp(in.dt, 0.001f, 0.05f);
        world_ = std::clamp(in.world, soft::kSlowest, 1.0f);
        const float real = dt / world_;
        const V3 push = in.real - in.own;  // an ask the game did not take, and a wall, are in it
        own_ = Dot(in.own, in.way);
        did_ = Dot(push, in.way);
        foe_ = Dot(in.foe, in.way);
        if (stepped_) {
            gone_ += real * std::min(1.0f, world_ / worldThen_);  // while the world has got slower since, it has longer
            asked_ += added_ * dt;
            got_ += std::max(0.0f, Dot(in.real, in.way)) * dt;
            done_ += std::max(0.0f, did_) * dt;
        }
        stepped_ = true;
        if (added_ < kSoftHeld || did_ >= 0.5f * added_) moved_ = in.now;
        const bool stuck = pull_ ? in.now - moved_ > kPullStuck : gone_ > kStuckAfter && asked_ > kStuckLeast && got_ < kStuckShare * asked_;
        const float left = pull_ ? in.room : distance_ - done_;
        End end = End::None;
        if (Dot(in.way, first_) < 0) end = End::Past;
        else if (in.room <= (!pull_ ? 0.0f : gone_ < seconds_ ? kThere : kMeet)) end = End::Close;
        else if (gone_ >= (pull_ ? hard_ + kPullOver + kSoftOver : seconds_) || (!pull_ && left <= 0.1f)) end = pull_ ? End::Away : End::Done;
        else if (stuck) end = End::Stuck;
        if (end != End::None) {
            run_ = false;
            return end;
        }
        // The boost it came on has ended, the enemy has begun to run, the world has got slow: not as reckoned any more.
        if (pull_ && (std::fabs(own_ - ownThen_) > kSoftOff || std::fabs(foe_ - foeThen_) > kSoftOff || std::fabs(world_ - worldThen_) > kSoftSlow))
            Soften(in.room, hard_ - static_cast<float>(in.now - t0_));
        V3 want;
        if (pull_) {
            const float u = std::max(own_, std::min(foe_ + soft::SpeedFor(curve_, left, own_ + did_ - foe_, dt, world_), most_));
            V3 aside = in.own - in.way * own_;
            if (!(std::fabs(in.way.y) > 1e-3f) && !air_) aside.y = 0;  // on the ground, up and down are the floor's
            want = in.way * (u - own_) - soft::Within(aside, kAside);
        } else {
            const float v = std::min(soft::SpeedFor(curve_, left, did_, dt, world_), most_);
            const float most = std::max(0.0f, soft::Toward(in.room, curve_.a) / world_ - std::max(0.0f, own_));
            want = in.way * std::min(std::clamp(base_ + v - own_, 0.0f, v), most);  // it does not stack
        }
        out->ask = ease_.Next(push, want, in.way, curve_.a, dt, world_);
        added_ = std::max(0.0f, Dot(out->ask, in.way));
        out->add = added_;
        out->total = own_ + added_;
        return End::None;
    }

    void Begin(bool air, const Aim& aim, V3 own, double now, const Softly* softly) {
        *this = Push{};
        air_ = air;
        first_ = aim.way;
        base_ = std::max(0.0f, Dot(own, aim.way));
        t0_ = moved_ = now;
        strength_ = -1;
        if (!softly) return;
        soft_ = true;
        Doing(own, *softly);
    }
    void Doing(V3 own, const Softly& s) {
        world_ = std::clamp(s.world, soft::kSlowest, 1.0f);
        own_ = Dot(own, first_);
        did_ = Dot(s.push, first_);
    }
    bool run_ = false, air_ = false, pull_ = false;
    float share_ = 1, strength_ = 0, distance_ = 0, seconds_ = 1, base_ = 0, most_ = 0;
    float added_ = 0, done_ = 0, asked_ = 0, got_ = 0, gave_ = 0;  // gave_: before More
    double t0_ = 0, moved_ = 0;  // moved_: when the AC last did what was asked
    V3 first_;
    // A soft one's.
    bool soft_ = false, planned_ = false, stepped_ = false;
    soft::Curve curve_;
    soft::Ease ease_;
    float own_ = 0, did_ = 0, foe_ = 0;       // m/s along the way: the AC's own, what the push did in the last frame, the enemy's
    float world_ = 1;                         // the world's speed
    float ownThen_ = 0, foeThen_ = 0, worldThen_ = 1;  // the three when the curve was made
    float hard_ = 0;                          // seconds the present pull would take
    float gone_ = 0;                          // seconds it runs
};

// ---- The swing lands ----------------------------------------------------------------------------------------------------
//
// A swing is over in a quarter of a second, the way may take longer. So a swing that the magnet takes is owed to that enemy,
// with its strength, and given once as the AC gets there (blade::hits::Land, which knows whether the blade's own sweep was
// first). Near enough from the start, the blade has a moment to do it by itself.
class Meetings {
public:
    static constexpr int kMost = 2;           // the sword's two swings may both be on their way
    static constexpr float kSweepFor = 0.2f;  // s from the swing's start that the blade's own sweep may take

    struct One {
        uint32_t swing = 0;       // 0: none
        int arm = 0;
        uint64_t handle = 0;
        float level = 0;          // the swing's best so far (Blade::swing)
        float given = -1;         // ... and as it was given
        float way = 0;            // metres to the hull when it started
        double from = 0, until = 0;
    };
    // `until`: when it must have got there.
    int Owe(uint32_t swing, int arm, uint64_t handle, float level, float way, double now, double until) {
        One* o = Find(swing);
        if (!o) o = !of_[0].swing ? &of_[0] : !of_[1].swing ? &of_[1] : of_[0].swing < of_[1].swing ? &of_[0] : &of_[1];
        *o = One{swing, arm, handle, level, -1, way, now, until};
        return static_cast<int>(o - of_);
    }
    void Level(uint32_t swing, float level) {
        if (One* o = Find(swing)) o->level = std::max(o->level, level);
    }
    // Is it due now? `gap`: the AC's middle to that enemy's hull. `still`: the blade is at rest, or a later swing's. A swing
    // that was given and got stronger since (its cut came after its wind-up) is due once more: only the rest is paid.
    static bool Due(const One& o, float gap, bool still, double now, const Config& c) {
        return o.swing && c.meet && gap <= c.stopShort + kMeet && (still || now - o.from >= kSweepFor) && o.level > o.given + 0.03f;
    }
    One* Find(uint32_t swing) {
        for (One& o : of_)
            if (o.swing && o.swing == swing) return &o;
        return nullptr;
    }
    One (&All())[kMost] { return of_; }
    bool Any() const { return of_[0].swing || of_[1].swing; }
    void Clear() { of_[0] = of_[1] = One{}; }

private:
    One of_[kMost];
};

// ---- Is it the velocity? ----------------------------------------------------------------------------------------------

// Nothing is written before the movement module's velocity has been the AC's: over ten frames at a time, what it says
// against how far the AC really came. A place on the exe's say-so alone is not enough. Ten, not one: in run66 single frames
// agreed only half the time (14 to 28 of 40) while each second agreed well. The place seems to be a frame behind [guess];
// over ten that is a tenth.
class Proof {
public:
    static constexpr int kFrames = 10;                       // ... for one look
    static constexpr int kEnough = 30, kWindow = 40, kLost = 60;  // looks: so many of the last so many; so many wrong ones in a row
    static constexpr float kMoving = 3;                      // m/s: slower frames tell nothing
    static constexpr float kApart = 0.03f, kShare = 0.15f;   // metres, and this much of the way
    static constexpr float kPutElsewhere = 25;               // metres in a frame: placed, not moved

    void Step(uint32_t step, V3 at, V3 real, float dt) {
        const bool next = n_ && step == step_ + 1 && dt > 0.0005f && Len(at - at_[(n_ - 1) % kFrames]) < kPutElsewhere;
        step_ = step;
        if (!next) n_ = 0;  // a frame was missed, or the AC was placed: from here again
        const V3 back = at_[n_ % kFrames];  // ten frames ago
        const bool whole = n_ >= kFrames;
        at_[n_ % kFrames] = at;
        // What the velocity makes of the last ten frames; the first one's belongs to the frame before.
        said_[n_ % kFrames] = next ? real * dt : V3{};
        time_[n_ % kFrames] = next ? dt : 0;
        ++n_;
        if (!whole) return;
        V3 said;
        float time = 0;
        for (int i = 0; i < kFrames; ++i) said = said + said_[i], time += time_[i];
        const V3 went = at - back;
        const float came = std::max(Len(went), Len(said));
        if (came < kMoving * time) return;
        const bool ok = Len(went - said) <= kApart + kShare * came;
        bits_ = (bits_ << 1) | (ok ? 1u : 0u);
        seen_ = std::min(seen_ + 1, kWindow);
        wrong_ = ok ? 0 : wrong_ + 1;
        lastWent_ = went;
        lastSaid_ = said;
        int good = 0;
        for (int i = 0; i < seen_; ++i) good += static_cast<int>((bits_ >> i) & 1);
        good_ = good;
        if (good >= kEnough) proven_ = true;
        if (wrong_ >= kLost) proven_ = false;
    }
    bool Proven() const { return proven_; }
    int Good() const { return good_; }
    int Seen() const { return seen_; }
    V3 Went() const { return lastWent_; }  // the last look: how far it came, and what the velocity said
    V3 Said() const { return lastSaid_; }

private:
    bool proven_ = false;
    uint32_t step_ = 0;
    int n_ = 0;
    V3 at_[kFrames], said_[kFrames], lastWent_, lastSaid_;
    float time_[kFrames] = {};
    uint64_t bits_ = 0;
    int seen_ = 0, good_ = 0, wrong_ = 0;
};

}  // namespace rv::swordpush
