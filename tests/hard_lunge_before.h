#pragma once
// The push behind a sword swing as it was before the soft one came (src/push/PushMath.h at fffeaf9, 2026-12-26), word for word: soft_lunge_selftest holds
// the present one against it, bit by bit. The owner flew this one and loves it. Do not touch.
#include "push/PushMath.h"

namespace before {

using namespace rv::swordpush;

struct PushIn {
    double now = 0;
    float dt = 0;       // the game's frame
    V3 own, real;       // m/s: the AC's velocity without the push, and what it really travelled
    V3 way;             // to the enemy now, unit
    float room = 1e9f;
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

    // False: too near to push at all.
    bool Start(const Config& c, float strength, bool air, const Aim& aim, V3 own, double now) {
        Begin(air, aim, own, now);
        share_ = aim.reaches ? 1.0f : c.free;
        Raise(c, strength, aim.room, now);
        run_ = distance_ >= kLeast;
        return run_;
    }
    bool Pull(const Config& c, float strength, bool air, const Aim& aim, V3 own, double now) {
        Begin(air, aim, own, now);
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
            return;
        }
        distance_ = std::min((air_ ? c.air : c.ground).At(strength) * share_, distance_);
        seconds_ = std::max((air_ ? c.airTime : c.groundTime).At(strength), 2 * distance_ / c.most);
    }

    // A plain push that is over, and its swing got faster (the wind-up was counted, and now comes the cut): what the stronger
    // one would have gone further. False: nothing to add.
    bool More(const Config& c, float strength, float room, V3 own, double now) {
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
        return run_ = true;
    }

    // The push never gives more than its own speed, and nothing at all while the AC goes that fast without it (the game's
    // own dash): it does not stack.
    End Step(const PushIn& in, PushOut* out) {
        *out = PushOut{};
        if (!run_) return End::Done;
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

private:
    void Begin(bool air, const Aim& aim, V3 own, double now) {
        *this = Push{};
        air_ = air;
        first_ = aim.way;
        base_ = std::max(0.0f, Dot(own, aim.way));
        t0_ = moved_ = now;
        strength_ = -1;
    }
    bool run_ = false, air_ = false, pull_ = false;
    float share_ = 1, strength_ = 0, distance_ = 0, seconds_ = 1, base_ = 0, most_ = 0;
    float added_ = 0, done_ = 0, asked_ = 0, got_ = 0, gave_ = 0;  // gave_: before More
    double t0_ = 0, moved_ = 0;  // moved_: when the AC last did what was asked
    V3 first_;
};

}  // namespace before
