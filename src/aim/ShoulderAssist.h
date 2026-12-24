#pragma once

// `assist` for the shoulder weapons (docs/AIM-ASSIST.md 3). The owner, run82: "Shoulder weapons need the same auto aim as the gun". The
// hand of a shoulder is the player's line of sight through the reticle: who is under it is judged from the EYES, as the player sees it, and the
// shot then goes from the weapon's own muzzle to the place found, so that it hits there at any distance.
//
// With a target locked the game turns the shot from the AC's front toward it, by the weapon's own limits at most (15 and 20 deg [live]): in run82
// 24 of 30 shoulder shots were such, while the player looked 25 to 75 deg off that front. Here, in this order:
// 1. an enemy clearly under the reticle (off by no more than `assist`'s first angle) that the weapon can turn to gets the shot, the lock's
//    target or another;
// 2. else the lock's target gets it, whole, wherever the player looks: it is what the game would have shot at. Up to `shoulder limit` off the front;
// 3. else (no lock, or its target too far round) an enemy near the reticle gets the arms' share of help;
// 4. else the shot goes to the reticle, as without `assist`.
// The game keeps the slot where its own shot is the better one: a lock's target we cannot read, one that moves while our shells' speed is not known
// yet and that is within the weapon's limits, and whatever leaves slowly under a lock (missiles: they home).
//
// Pure: aim_assist_selftest.

#include "aim/AimAssist.h"
#include "aim/ReticleRay.h"

namespace rv::shots {

inline constexpr float kStandsM = 5;          // m/s: an enemy slower than this needs no lead
inline constexpr float kSlowShell = 150;      // m/s: what leaves slower is lobbed or homes: a lead for a straight flight is wrong for it
inline constexpr float kLimitMargin = 2;      // deg: so far within its limits the game is trusted to reach a target
inline constexpr float kLeastFromMuzzle = 3;  // m: a place nearer to the muzzle, or behind it, gives no direction

// A shoulder's muzzle in the AC's frame (+X its left, -Z its front) until a shot of the game's has shown it, so that the first shot is helped too.
// The tested AC's cannons (35250000 and 30250000) in run73 [live]. The shot starts where we say, so a wrong guess moves its start by a metre or
// two and not what it hits; the one learned from a single shot is as far off as soon as the chest turns.
inline V3 GuessedMuzzle(int side) { return {side == 0 ? 2.16f : -2.16f, 9.33f, -3.90f}; }

enum class ShoulderTo { Game, Reticle, Enemy, Lock };
inline const char* ShoulderToText(ShoulderTo t) {
    switch (t) {
        case ShoulderTo::Reticle: return "the reticle";
        case ShoulderTo::Enemy: return "the enemy at the reticle";
        case ShoulderTo::Lock: return "the lock's target";
        case ShoulderTo::Game: break;
    }
    return "the game's";
}

struct ShoulderIn {
    SightRay sight;
    V3 muzzle, front;  // the game's world; `front`: the AC's
    const AssistEnemy* enemies = nullptr;
    int count = 0;
    uint64_t lock = 0;       // the slot's lock target; 0: none
    float speed = 0;         // its shells', m/s; 0: not known yet
    bool learning = false;   // `speed` is still to be learned; false with 0: it has none (a beam)
    int gameYaw = 0, gamePitch = 0;  // the degrees by which the game would turn the shot to the lock; 0: not read
};

struct ShoulderOut {
    ShoulderTo to = ShoulderTo::Game;
    const char* why = "";    // of the game's
    ReticleAim aim;          // where, when it is not the game's
    Bend bend;               // of an enemy: `at` the place, `offDeg` how far the reticle is off it
    uint64_t who = 0;
    float byDeg = 0;         // the place, off the line of sight as the player sees it
    bool lockTooFar = false; // the lock's target is past the limit
};

// Without motion controls the head aims and nothing else (the owner, 2026-12-24: "make sure you aim with the head and nothing else"). So a lock's target
// draws no shot to itself: `ShoulderIn::lock` is what this gives. Two exceptions: what leaves slowly homes on the lock and is nothing without it, and until
// one shot has shown how fast a weapon's shells are, it may be one of those.
inline uint64_t LockWhenLooking(uint64_t lock, float speed, bool learning) { return (speed > 0 && speed < kSlowShell) || (learning && !(speed > 0)) ? lock : 0; }

class ShoulderHand {
public:
    void Reset() { hand_.Reset(); }

    ShoulderOut Step(const ShoulderIn& in, AssistSettings s, bool lead, const ReticleSettings& r) {
        ShoulderOut o;
        s.lead = lead;
        V3 sight;
        o.why = kBehind;
        if (!Unit(in.sight.dir, &sight)) return o;
        ReticleAim plain;
        const bool havePlain = AimAtReticle(in.sight, in.muzzle, in.front, 0, r, &plain);
        const float speed = in.speed >= kSlowShell ? in.speed : 0;

        const AssistEnemy* locked = nullptr;
        for (int i = 0; in.lock && i < in.count; ++i)
            if (in.enemies[i].handle == in.lock) locked = &in.enemies[i];
        o.why = "a target is locked that we cannot read: the game aims at it";
        if (in.lock && !locked) return Reset(), o;
        o.why = "a target is locked and its shells leave slowly (they home, or are lobbed): the game's";
        if (locked && in.speed > 0 && in.speed < kSlowShell) return Reset(), o;

        const Bend seen = hand_.Step(in.sight.origin, sight, in.enemies, in.count, in.lock, speed, s);
        const uint64_t under = seen.share > 0 ? hand_.Held() : 0;
        const auto take = [&](const Bend& b, uint64_t who) {
            o.bend = b;
            o.who = who;
            o.to = who == in.lock ? ShoulderTo::Lock : ShoulderTo::Enemy;
        };
        // (With a lock, one the weapon cannot turn to is no reason to miss both.)
        ReticleAim turned;
        if (under && (!locked || (seen.offDeg <= s.fullDeg && Reaches(in, seen.at, r, &turned) && !turned.limited))) take(seen, under);
        if (locked && !o.who) {
            // Its middle, or the height the game's lock aims at; led.
            const AssistBody& b = locked->body;
            V3 there;
            ReticleAim a;
            if (Unit(b.at + V3{0, b.known ? b.up : b.height * 0.5f, 0} - in.sight.origin, &there)) {
                Bend whole = BendOnto(in.sight.origin, there, b, locked->velocity, speed, s);
                whole.offDeg = AngleDeg(sight, there);
                if (whole.share > 0 && Reaches(in, whole.at, r, &a) && !a.limited) take(whole, in.lock);
            }
            o.lockTooFar = !o.who;
            if (!o.who && under) take(seen, under);
        }
        if (o.who && Reaches(in, o.bend.at, r, &o.aim)) {
            V3 to;
            if (Unit(o.bend.at - in.sight.origin, &to)) o.byDeg = AngleDeg(sight, to);
            if (o.who == in.lock && lead && in.learning && !(in.speed > 0) && Len(locked->velocity) > kStandsM && GameReaches(in, o.bend.at)) {
                o.to = ShoulderTo::Game;
                o.why = "a target is locked and moves, and how fast the shells fly is not known yet: this shot is the game's, and shows it";
            }
            return o;
        }
        o.who = 0;
        o.bend = Bend{};
        o.to = havePlain ? ShoulderTo::Reticle : ShoulderTo::Game;
        o.aim = plain;
        o.why = havePlain ? "" : kBehind;
        return o;
    }

private:
    static constexpr const char* kBehind = "the reticle is straight behind the AC";
    static bool Reaches(const ShoulderIn& in, V3 place, const ReticleSettings& r, ReticleAim* a) {
        const V3 to = place - in.muzzle;
        return Len(to) >= kLeastFromMuzzle && Dot(to, place - in.sight.origin) > 0 && AimAtPlace(place, in.muzzle, in.front, r, a);
    }
    // Within what the game turns a shot by, from the AC's front.
    static bool GameReaches(const ShoulderIn& in, V3 place) {
        const V3 to = place - in.muzzle;
        float yaw = YawDeg(to) - YawDeg(in.front);
        yaw -= 360 * std::round(yaw / 360);
        return std::fabs(yaw) <= static_cast<float>(in.gameYaw) - kLimitMargin && std::fabs(PitchDeg(to) - PitchDeg(in.front)) <= static_cast<float>(in.gamePitch) - kLimitMargin;
    }
    AssistHand hand_;
};

// ---- The weapon as the slot shows it -----------------------------------------------------------------------------------

// A charged shot swaps the slot's parameter row for 10 to 16 ms as it leaves, and back [live, run82 20:51:31.760 to .801, right then left]: no other weapon, and
// what is known of the slot stays. Another row for a second is one.
class SteadyRow {
public:
    static constexpr uint64_t kMs = 1000;
    uint64_t See(uint64_t row, uint64_t nowMs) {
        if (!row || row == row_) {
            other_ = 0;
        } else if (!row_) {
            row_ = row;
        } else if (row != other_ || nowMs < since_) {
            other_ = row;
            since_ = nowMs;
        } else if (nowMs - since_ >= kMs) {
            row_ = row;
            other_ = 0;
        }
        return row_;
    }
    uint64_t Row() const { return row_; }

private:
    uint64_t row_ = 0, other_ = 0, since_ = 0;
};

// The speed of the shells of each row the slot has shown: a charged shot's may be another.
class ShellBook {
public:
    static constexpr int kRows = 4;
    bool Wants(uint64_t row) const {
        const int i = Find(row);
        return row && (i >= 0 ? of_[i].book.Wants() : n_ < kRows);
    }
    void Add(uint64_t row, float speed) {
        int i = Find(row);
        if (i < 0) {
            if (!row || n_ >= kRows) return;
            i = n_++;
            of_[i].row = row;
            of_[i].book.Weapon(i + 1);
        }
        of_[i].book.Add(i + 1, speed);
    }
    float Speed(uint64_t row) const {
        const int i = Find(row);
        return i >= 0 ? of_[i].book.Speed() : 0;
    }

private:
    int Find(uint64_t row) const {
        for (int i = 0; i < n_; ++i)
            if (of_[i].row == row) return i;
        return -1;
    }
    struct One {
        uint64_t row = 0;
        SpeedBook book;
    };
    One of_[kRows];
    int n_ = 0;
};

}  // namespace rv::shots
