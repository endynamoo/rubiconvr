#pragma once

// `bend flight` in rubiconvr_aim.txt (docs/AIM-ASSIST.md 7): the shot leaves exactly along the barrel, and the help comes on the way. The owner, run90: "Can we make
// it so it doesn't bend but still hits". Each bullet that left an arm's gun by our own shot matrix is turned a little once a game frame, along one even curve that
// leaves the barrel straight and ends in the enemy. Whom it goes to, and how much of the help it gets, was decided as it left, as for a bent shot (AimAssist.h).
//
// The curve: the circle that runs along the bullet's way now and through the place it is to meet the enemy, worked out anew each frame. Of all curves that leave
// straight and arrive, it bends the least at its sharpest. It never turns back, and a bullet that is on its way there already is not touched.
//
// Pure over the bridge's memory: bullet_steer_selftest.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "aim/AimAssist.h"
#include "aim/AimMath.h"
#include "bridge/BulletFlight.h"

namespace rv::shots {

inline constexpr float kMostTurnPerMetre = 0.5f;   // degrees: nothing is turned more sharply (a circle of 115 m)
inline constexpr float kLeastFlight = 100;         // m/s: slower ones are lobbed, or home by themselves
inline constexpr int kHomesItself = 10;            // degrees a second: such a bullet is the game's
inline constexpr float kOnItsWay = 0.2f;           // metres beside the place: that is on it
inline constexpr float kGiveUpDeg = 60;            // the enemy is no longer ahead of it
inline constexpr float kPelletDeg = 12;            // a pellet leaves no further off the barrel than this; what does was not fired along it
inline constexpr float kFromOurs = 1.5f;           // metres: a bullet of ours starts where our shot matrix said

// Whom a shot goes to, and where on or near its body: decided when the shot left, and kept.
struct FlightGoal {
    uint64_t who = 0;   // 0: nobody, the bullet flies dead straight
    V3 off{};           // the place it is to meet, from the enemy's own
    V3 want{};          // unit: the way there from the muzzle (for pellets)
    float metres = 0, share = 0, turnDeg = 0;
};

inline V3 LeadOf(V3 to, V3 velocity, float speed) {
    if (!Finite(velocity)) return {};
    const float t = MeetIn(to, velocity, speed);
    return t > 0 && t <= kMostLeadS ? velocity * t : V3{};
}

// The same enemy, angles, share and place as a bent shot's (BendOnto), but always with the lead: the bullet is watched all the way, so a wrong one is mended on it.
inline FlightGoal GoalOf(V3 muzzle, V3 ray, const AssistEnemy& e, float speed, AssistSettings s) {
    s.lead = true;
    const Bend b = BendOnto(muzzle, ray, e.body, e.velocity, speed, s);
    FlightGoal g;
    if (!(b.share > 0)) return g;
    V3 onRay;
    const V3 seen = detail::NearestOnAxis(e.body, muzzle, ray, &onRay) - muzzle;
    if (!Unit(b.at - muzzle, &g.want)) return g;
    g.who = e.handle;
    g.off = b.at - (e.body.at + LeadOf(seen, e.velocity, speed));
    g.metres = Len(b.at - muzzle);
    g.share = b.share;
    g.turnDeg = AngleDeg(ray, g.want);
    return g;
}

// A pellet that left beside the barrel arrives as far beside the place: the pattern stays a pattern.
inline FlightGoal ForPellet(FlightGoal g, V3 ray, V3 way) {
    V3 axis;
    const float a = AngleDeg(ray, g.want) / kDegPerRad;
    V3 turned = way;
    if (g.who && Unit(Cross(ray, g.want), &axis))
        turned = way * std::cos(a) + Cross(axis, way) * std::sin(a) + axis * (Dot(axis, way) * (1 - std::cos(a)));
    if (g.who) g.off = g.off + (turned - g.want) * g.metres;
    return g;
}

// Where the bullet at `place` with the speed `v` is to go now.
inline V3 GoalNow(const FlightGoal& g, const AssistEnemy& e, V3 place, V3 v) {
    const V3 at = e.body.at + g.off;
    return at + LeadOf(at - place, e.velocity, Len(v));
}

// One frame's turn: the speed `v` of a bullet at `place`, which flies `step` metres in a frame and left along the unit `born`. The answer is as long as `v`; `v`
// itself: no turn. `over`: it is there, or past it: nothing more to do for this one.
struct FlightTurn {
    V3 speed;
    float byDeg = 0;
    bool over = false;
};
inline FlightTurn TurnToward(V3 place, V3 v, float step, V3 goal, V3 born) {
    FlightTurn t{v};
    V3 way, axis;
    const V3 to = goal - place;
    const float metres = Len(to);
    if (!Finite(to) || !(step > 0) || !Unit(v, &way)) return t;
    const float ahead = Dot(to, way), beside = Len(Cross(way, to));
    const float off = std::atan2(beside, ahead);
    if (ahead <= step || off * kDegPerRad > kGiveUpDeg) {
        t.over = true;
        return t;
    }
    if (beside <= kOnItsWay || !Unit(Cross(way, to), &axis)) return t;
    // Never back again: what it has turned so far it keeps.
    const V3 so = Cross(born, way);
    if (Len(so) * kDegPerRad > 0.3f && Dot(so, axis) < 0) return t;
    const float a = std::min({2 * std::sin(off) / metres * step, off, kMostTurnPerMetre / kDegPerRad * step});
    const V3 next = way * std::cos(a) + Cross(axis, way) * std::sin(a);  // (the axis is square to it)
    V3 unit;
    if (!Unit(next, &unit)) return t;
    t.speed = unit * Len(v);
    t.byDeg = a * kDegPerRad;
    return t;
}

// ---- The bullets of the player's arms ------------------------------------------------------------------------------------

struct FlightStats {
    uint32_t followed[2] = {}, turned[2] = {};       // bullets seen to leave an arm; those turned at all
    float turnDeg[2] = {}, mostDeg[2] = {};          // by how much in all: their sum, and the most
    float sharpest = 0;                              // degrees a metre
    uint32_t others = 0;                             // the player's, but not from our matrix
    uint32_t odd = 0;                                // not flying along their own speed: left alone
    uint32_t writes = 0, moved = 0, refused = 0;     // turns written; the game was at it; the bridge said no
    uint32_t obeyed = 0, ignored = 0;                // found so in the next frame, or not
};

class BulletSteer {
public:
    static constexpr int kMostFollowed = 160;
    static constexpr uint64_t kRemember = 300;   // ms: how long a shot's ray is kept
    static constexpr int kMostMisses = 12;       // shots of a weapon without a bullet of ours: a beam
    static constexpr uint32_t kProof = 12;       // turns the game did not take: this is not how it is

    // Everything is let go: the bullets fly on as they fly.
    void Reset() {
        flights_.clear();
        for (auto& s : shots_) s.clear();
    }
    size_t Following() const { return flights_.size(); }
    bool Broken() const { return broken_; }
    int Live() const { return live_; }  // bullets in the world at the last count; -1: the list is not as read from the exe

    // The weapon in a hand (its id; 0: not read), and its shots since the last look.
    void Weapon(int side, int id) {
        if (id && id != way_[side].id) way_[side] = {id};
    }
    void Fired(int side, int n, uint64_t nowMs) {
        way_[side].missed += n;
        lastShot_ = nowMs ? nowMs : 1;
    }
    // Whether this hand's bullets can be turned on their way. No: its shots are bent at the muzzle, as before.
    bool Can(int side, const char** why = nullptr) const {
        const Way& w = way_[side];
        const char* no = broken_ ? "the game did not take the turns" : w.homes ? "its bullets home by themselves" : w.slow ? "its bullets are slow" : w.missed >= kMostMisses ? "its shots have no bullets of ours" : nullptr;
        if (why) *why = no ? no : "";
        return !no;
    }
    // What our shot matrix of that hand says now.
    void Aimed(int side, V3 origin, V3 ray, const FlightGoal& goal, uint64_t nowMs) {
        std::vector<Shot>& s = shots_[side];
        if (!s.empty() && s.back().origin.x == origin.x && s.back().origin.y == origin.y && s.back().origin.z == origin.z && s.back().ray.x == ray.x && s.back().ray.y == ray.y &&
            s.back().ray.z == ray.z)
            s.pop_back();  // the same again: the newer goal
        s.push_back({nowMs, origin, ray, goal});
        size_t old = 0;
        while (old < s.size() && nowMs - s[old].ms > kRemember) ++old;
        s.erase(s.begin(), s.begin() + static_cast<ptrdiff_t>(old));
    }

    // One look: new bullets of ours, and one turn for each that has flown a frame since the last. `write` false: all but the writing.
    void Tick(const bridge::LiveBullets& bullets, uint64_t player, const AssistEnemy* enemies, int count, uint64_t nowMs, bool write, FlightStats* st) {
        if (!bullets.ok() || !player || player != player_ || bullets.Pool() != pool_) {
            flights_.clear();
            player_ = player;
            pool_ = bullets.Pool();
            std::memset(known_, 0, sizeof(known_));
            if (!bullets.ok() || !player) return;
        }
        write &= !broken_;
        if (lastShot_ && nowMs - lastShot_ < 500) Look(bullets, st);
        for (size_t i = 0; i < flights_.size();) {
            if (Fly(bullets, flights_[i], enemies, count, write, st)) {
                ++i;
            } else {
                Done(flights_[i], st);
                flights_[i] = flights_.back();
                flights_.pop_back();
            }
        }
        if (st->ignored) {
            bad_ += st->ignored - toldBad_;
            toldBad_ = st->ignored;
        }
        good_ += st->obeyed - toldGood_;
        toldGood_ = st->obeyed;
        if (!broken_ && bad_ >= kProof && bad_ > good_) broken_ = true, Reset();
    }
    // The second's numbers begin anew.
    void Told() { toldGood_ = toldBad_ = 0; }

    // The first bullets of a weapon, for the log: what is only read from the exe, checked by what they do.
    struct Fact {
        bool have = false;
        int side = 0, weapon = 0, homing = -1;
        bridge::FlyingBullet b;
        float startOff = 0, wayOff = 0;  // metres and degrees off our matrix
        float flown = 0, says = 0;       // metres since its start, and what its speed and age make of it
    };
    Fact TakeFact() {
        const Fact f = fact_;
        fact_ = {};
        return f;
    }

private:
    struct Shot {
        uint64_t ms = 0;
        V3 origin, ray;
        FlightGoal goal;
    };
    struct Way {
        int id = 0;
        bool homes = false, slow = false;
        int missed = 0, told = 0;
    };
    struct Flight {
        uint64_t address = 0, handle = 0;
        int side = 0;
        V3 place, born;
        float age = 0;
        FlightGoal goal;
        bool wrote = false;
        V3 before, written;
        float turned = 0;
        int odd = 0, lost = 0;
    };
    static V3 Vec(const float f[3]) { return {f[0], f[1], f[2]}; }

    void Look(const bridge::LiveBullets& bullets, FlightStats* st) {
        live_ = bullets.Walk([&](uint32_t i, uint64_t address, uint64_t handle) {
            if (known_[i] == handle || flights_.size() >= kMostFollowed) return;
            bridge::FlyingBullet b;
            if (!bullets.Read(address, handle, &b) || !b.flies || !(b.age > 0)) return;  // not begun yet: the next look
            known_[i] = handle;
            uint64_t owner = 0;
            int slot = -1;
            if (!bullets.Shooter(b, &owner, &slot) || owner != player_ || !bridge::IsArmSlot(slot)) return;
            New(bullets, b, slot, st);
        });
    }
    void New(const bridge::LiveBullets& bullets, const bridge::FlyingBullet& b, int side, FlightStats* st) {
        const V3 start = Vec(b.start), v = Vec(b.speed);
        V3 way, given;
        const Shot* from = nullptr;
        float least = 1e9f;
        // The way the gun gave it, before what it takes along of the AC's own speed: only that says whether it is a pellet beside the barrel's line.
        const bool sound = Unit(v, &way);
        if (!Unit(Vec(b.own), &given)) given = way;
        if (sound)
            for (const Shot& s : shots_[side]) {
                const float metres = Len(s.origin - start), deg = AngleDeg(s.ray, given);
                if (metres > kFromOurs || deg > kPelletDeg || metres * 5 + deg >= least) continue;
                least = metres * 5 + deg;
                from = &s;
            }
        if (!from) {
            ++st->others;
            return;
        }
        Way& w = way_[side];
        w.missed = 0;
        int homing = -1;
        if (!bullets.Homing(b, &homing)) homing = -1;
        w.homes = homing >= kHomesItself;
        w.slow = Len(v) < kLeastFlight;
        ++st->followed[side];
        if (!fact_.have && w.told < 3) {
            ++w.told;
            fact_ = {true, side, w.id, homing, b, Len(from->origin - start), AngleDeg(from->ray, given), Len(Vec(b.place) - start), Len(v) * b.age};
        }
        Flight f;
        f.address = b.address;
        f.handle = b.handle;
        f.side = side;
        f.place = start;  // it has flown from there since, so its first turn can come now
        f.born = way;
        f.goal = ForPellet(from->goal, from->ray, given);
        if (!f.goal.who || w.homes || w.slow) return;  // dead straight, or the game's: never touched
        flights_.push_back(f);
    }
    // False: over with this one.
    bool Fly(const bridge::LiveBullets& bullets, Flight& f, const AssistEnemy* enemies, int count, bool write, FlightStats* st) {
        bridge::FlyingBullet b;
        if (!bullets.Read(f.address, f.handle, &b) || !b.flies || b.age < f.age) return false;
        if (b.age == f.age) return true;  // the same frame still, or the game stands still
        const V3 place = Vec(b.place), v = Vec(b.speed), flown = place - f.place;
        const float over = b.age - f.age, speed = Len(v), went = Len(flown);
        // Did the game fly on with our turn, or with what stood there before it?
        if (f.wrote) ++(Len(v - f.written) < Len(v - f.before) ? st->obeyed : st->ignored);
        f.wrote = false;
        f.place = place;
        f.age = b.age;
        // It must go where its speed says: else something else moves it, and it is not ours to turn.
        const float says = speed * over;
        if (!(speed >= kLeastFlight) || !(went > 0.4f * says) || !(went < 2.5f * says + 1) || AngleDeg(flown, v) > 3) {
            if (++f.odd < 2) return true;
            ++st->odd;
            return false;
        }
        f.odd = 0;
        const AssistEnemy* e = nullptr;
        for (int i = 0; i < count; ++i)
            if (enemies[i].handle == f.goal.who) e = &enemies[i];
        if (!e) return ++f.lost < 3;  // dead, or gone: straight on
        f.lost = 0;
        const float step = std::min(went, says * 1.5f);
        const FlightTurn t = TurnToward(place, v, step, GoalNow(f.goal, *e, place, v), f.born);
        if (t.over) return false;
        if (!(t.byDeg > 0.005f)) return true;
        if (write) {
            const float to[3] = {t.speed.x, t.speed.y, t.speed.z};
            const auto done = bullets.Steer(b, to);
            if (done == bridge::LiveBullets::Turn::Gone) return false;
            if (done == bridge::LiveBullets::Turn::Moved) ++st->moved;
            if (done == bridge::LiveBullets::Turn::Refused) ++st->refused;
            if (done != bridge::LiveBullets::Turn::Done) return true;
            ++st->writes;
            f.wrote = t.byDeg > 0.05f;  // (less is not to be told from a bullet's own fall)
            f.before = v;
            f.written = t.speed;
        }
        f.turned += t.byDeg;
        st->sharpest = std::max(st->sharpest, t.byDeg / step);
        return true;
    }
    static void Done(const Flight& f, FlightStats* st) {
        if (!(f.turned > 0)) return;
        ++st->turned[f.side];
        st->turnDeg[f.side] += f.turned;
        st->mostDeg[f.side] = std::max(st->mostDeg[f.side], f.turned);
    }

    uint64_t player_ = 0, pool_ = 0, lastShot_ = 0;
    uint64_t known_[bridge::layout::kPoolCount] = {};  // the handle each place had when it was last asked about
    std::vector<Shot> shots_[2];
    std::vector<Flight> flights_;
    Way way_[2];
    Fact fact_;
    uint32_t good_ = 0, bad_ = 0, toldGood_ = 0, toldBad_ = 0;
    bool broken_ = false;
    int live_ = 0;
};

}  // namespace rv::shots
