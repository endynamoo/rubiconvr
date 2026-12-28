#pragma once

// Who died, by what, and from where (docs/WRECK.md "The break and the motion"): the enemies near are looked at some eighty times a second,
// and each death becomes one Death (wreck/WreckTypes.h). Read-only: nothing is written into the game.
//
//   its AP is gone, or the game's "it is to die" bit is set, and it was seen alive before   -> a death, once
//   the sword's own hits say that they killed it (blade::hits::Seen)                        -> By::Sword, by the real swing's plane
//   else, who hit it last (the game's m_hLastAttacker) is the player                        -> By::Gun, along the gun's ray;
//     or, in Hybrid mode, By::Sword: a melee weapon's trigger was pulled a moment ago, it died beside the player, and either no gun was
//     fired of late or the blow was heavier than a gun's.
//     The game swings that sword itself, so its plane is ours to choose: level, a little aslant
//   else                                                                                    -> By::Other: nothing is broken
//
// How late. A gun's kill: the next look, 12 ms on, 16 at the most; while the sword is in a swing beside that enemy one look more, as the
// hits' thread may still have the word on its tongue. A sword's kill waits up to 60 ms for the slash's own plane, which the arms' thread
// works out in the frame after the touch: in that time nothing is seen, the enemy stands through a beat anyway.
//
// How strong. The shot's share of the whole AP, by its square root: a rifle's last bullet on an AC 0.4, a bazooka's 0.7, whatever takes a
// small machine with one shot 1. The largest loss of the last second counts, as the last one is only what was left.
//
// Pure: the rule, and the reading over the bridge's checked memory (death_watch_selftest). The thread is DeathWatch.cpp.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "blade/BladeWeapon.h"
#include "bridge/LifeObjects.h"
#include "bridge/MoveObjects.h"
#include "bridge/Objects.h"
#include "bridge/TargetObjects.h"
#include "wreck/GroundTrail.h"
#include "wreck/Roster.h"
#include "wreck/WreckMath.h"
#include "wreck/WreckTypes.h"

namespace rv::wreck {

// One character at one look.
struct DeathLook {
    uint64_t handle = 0;
    int ap = 0, apMost = 0;
    bool dead = false;
    bool gone = false;          // its object is no longer there
    bool hostile = true;        // only asked for when it is dead
    bool rises = false;         // ... the game does not let it die now: its AP comes back (a boss between two halves of its fight)
    uint64_t attacker = 0;      // who hit it last; only asked for when it is dead
    V3 place;                   // its feet, world
    float radius = 0, height = 0;
    float air = 0;              // s since it stood on the ground
};

// The sword's hits have killed one.
struct SwordKill {
    uint64_t tickMs = 0;
    uint64_t handle = 0;        // 0: not said; then it is the one nearest to `at`
    V3 at;                      // on the blade, world
    V3 dir, normal;             // the way the tip went (a stab: the way the blade goes in), and across the cut's plane; 0: not known
    bool stab = false;
    bool planed = false;        // `dir` and `normal` are the slash's own: there is nothing better to wait for
    float level = 1;            // Blade::swing at the hit
};

struct GunRay {
    bool valid = false;
    V3 from, dir;
};
// What is true for all of one look.
struct DeathFrame {
    uint64_t nowMs = 0;
    uint64_t player = 0;        // the player's handle
    V3 playerAt;
    GunRay gun[2];
    bool swinging = false;      // a blade is in a swing now
    V3 blade;                   // where, world
    float worldSpeed = 1;       // slow motion: places move slower than the world's own clock
    bool melee[2] = {};         // the arm holds a melee weapon (left, right)
    bool slash = false;         // the game's own attack with one was asked for within the last kSlashMs, and no blade of ours is there
    bool shot = false;          // a gun or a shoulder weapon was fired within the last kShotMs
};

// The plane a blade cuts between two frames, when nobody else says it: from its turning alone, so that an AC that boosts at 200 m/s
// counts for nothing. False: it hardly turned.
inline bool PlaneOfTurn(V3 root, V3 tip, V3 rootBefore, V3 tipBefore, V3* dir, V3* normal) {
    const V3 blade = Unit(tip - root), step = (tip - tipBefore) - (root - rootBefore);
    if (Len2(blade) < 0.5f || !Finite(step)) return false;
    const V3 across = step - blade * Dot(step, blade);
    if (Len(across) < 0.05f) return false;
    *dir = Unit(across);
    *normal = Unit(Cross(blade, *dir));
    return true;
}

// ... and when no swing made the cut, but the AC's or the enemy's own way with the blade held still (`rules contact`, blade/BladeHits.h
// Killed): `way`, m/s, is how the blade went through the enemy. The plane is that of the blade and this way. A blade that went in along
// itself has none: `stab`, and the way is the blade's. False: neither is known.
inline bool PlaneOfWay(V3 way, V3 blade, bool stab, V3* dir, V3* normal) {
    blade = Unit(blade);
    if (Len2(blade) < 0.5f || !Finite(way) || Len(way) < 1) return false;
    *normal = {};
    *dir = blade;
    if (stab) return true;
    const V3 across = way - blade * Dot(way, blade);
    if (Len(across) < 0.05f * Len(way)) return false;
    *dir = Unit(across);
    *normal = Unit(Cross(blade, *dir));
    return true;
}

class DeathRule {
public:
    static constexpr uint64_t kPlaneMs = 60;    // a sword's kill waits so long for its plane
    static constexpr uint64_t kSwordMs = 24;    // a death beside a swinging sword, for the hits' word
    static constexpr uint64_t kKillMs = 400;    // so old a sword's kill still belongs to a death
    static constexpr uint64_t kHitMs = 1000;    // the largest loss of so long
    static constexpr uint64_t kSlashMs = 1800;  // the game's own attack: the dash at the target, and two strikes
    static constexpr uint64_t kShotMs = 2000;   // a missile is on its way so long
    static constexpr float kSlashReach = 18;    // m from the player to the hull of who died of it: the strike carries the AC past it
    static constexpr float kSlashShare = 0.05f; // of its AP that the blow took at least, when a gun was fired as well. The pulse blade's strike takes 836 of
                                                // an AC's 11250 (7.4 %), a rifle's bullet 31 to 93 (run108)
    static constexpr uint64_t kForgetMs = 30000;
    static constexpr float kAir = 0.15f;        // s off the ground: longer than a step or a small bump

    void Reset() {
        all_.clear();
        kills_.clear();
    }
    void Sword(const SwordKill& k) {
        for (SwordKill& o : kills_)
            if (o.tickMs == k.tickMs && o.handle == k.handle) {  // the same one again, by now with its plane
                if (!o.planed) o = k;
                return;
            }
        if (kills_.size() >= 16) kills_.erase(kills_.begin());
        kills_.push_back(k);
    }

    // Every enemy near, once a look. The deaths that are clear by now are put behind `out`.
    void Step(const DeathFrame& f, const std::vector<DeathLook>& looks, std::vector<Death>* out) {
        if (last_ && f.nowMs > last_ + 2000) Reset();  // our thread slept, or a scene lay between
        last_ = f.nowMs;
        risen_.clear();
        for (const DeathLook& l : looks) See(f, l);
        for (One& o : all_)
            if (o.deadMs && !o.told) Judge(f, &o, out);
        all_.erase(std::remove_if(all_.begin(), all_.end(), [&](const One& o) { return f.nowMs - o.seenMs > (o.deadMs ? kForgetMs : 3000); }), all_.end());
        kills_.erase(std::remove_if(kills_.begin(), kills_.end(), [&](const SwordKill& k) { return f.nowMs > k.tickMs + kKillMs; }), kills_.end());
    }
    // Dead by our word, and it has AP again: whoever has broken it must let the game draw it. Of the last step.
    const std::vector<uint64_t>& Risen() const { return risen_; }
    // Some death waits for the sword's word: look again soon.
    bool Waiting() const {
        return std::any_of(all_.begin(), all_.end(), [](const One& o) { return o.deadMs && !o.told; });
    }

private:
    static constexpr int kPast = 8;
    struct One {
        DeathLook l;
        uint64_t seenMs = 0, deadMs = 0;
        bool alive = false, told = false;
        bool ours = false;              // told as the player's kill
        int ap = 0;                     // at the last look it was alive
        int most = 0;                   // the largest loss of late
        uint64_t mostMs = 0;
        V3 past[kPast];                 // where it was, every 30 ms
        uint64_t pastMs[kPast] = {};
        unsigned put = 0;               // how many places so far
    };

    void See(const DeathFrame& f, const DeathLook& l) {
        One* o = nullptr;
        for (One& e : all_)
            if (e.l.handle == l.handle) o = &e;
        if (!o) {
            if (l.gone) return;
            all_.push_back({});
            o = &all_.back();
            o->l = l;
            o->ap = l.ap;
        }
        if (o->told) {
            o->seenMs = f.nowMs;
            if (l.gone || l.dead) return;
            if (o->ours) risen_.push_back(l.handle);
            *o = One{};
            o->l = l;
            o->ap = l.ap;
            o->seenMs = f.nowMs;
        }
        if (l.gone) {
            // Dead between two looks and already taken away: then this is all there will be to see. One that left the world alive is none.
            if (o->alive && !o->deadMs && Known(*o, f)) o->deadMs = f.nowMs, o->l.attacker = f.player;
            return;
        }
        o->seenMs = f.nowMs;
        const V3 was = o->l.place;
        o->l = l;
        if (!l.dead) {
            o->alive = true;
            o->deadMs = 0;
        } else if (!o->deadMs) {
            o->deadMs = f.nowMs;
            if (!Finite(l.place)) o->l.place = was;
            if (!o->alive && !Known(*o, f)) o->told = true;  // it lay there dead when it came in range
        }
        const int now = l.dead ? 0 : l.ap;
        if (now < o->ap && (o->ap - now >= o->most || f.nowMs - o->mostMs > kHitMs)) {
            o->most = o->ap - now;
            o->mostMs = f.nowMs;
        }
        o->ap = now;
        if (!l.dead && Finite(l.place) && (!o->put || f.nowMs - o->pastMs[(o->put - 1) % kPast] >= 30)) {
            o->past[o->put % kPast] = l.place;
            o->pastMs[o->put % kPast] = f.nowMs;
            ++o->put;
        }
    }

    // The sword's word on it.
    const SwordKill* Kill(const One& o, const DeathFrame& f) const {
        const SwordKill* best = nullptr;
        for (const SwordKill& k : kills_) {
            if (f.nowMs > k.tickMs + kKillMs) continue;
            if (k.handle ? k.handle != o.l.handle : Away(o.l, k.at) > 4) continue;
            if (!best || k.planed > best->planed || k.tickMs > best->tickMs) best = &k;
        }
        return best;
    }
    bool Known(const One& o, const DeathFrame& f) const { return Kill(o, f) != nullptr; }

    static float High(const DeathLook& l) { return l.height > 0 ? l.height : 10; }
    static float Wide(const DeathLook& l) { return l.radius > 0 ? l.radius : 3.5f; }
    // How far a place is from its hull; 0 inside.
    static float Away(const DeathLook& l, V3 at) {
        const V3 d = at - l.place;
        const float up = std::max({-d.y, d.y - High(l), 0.0f}), aside = std::max(std::sqrt(d.x * d.x + d.z * d.z) - Wide(l), 0.0f);
        return std::sqrt(up * up + aside * aside);
    }

    void Judge(const DeathFrame& f, One* o, std::vector<Death>* out) {
        const uint64_t waited = f.nowMs - o->deadMs;
        const SwordKill* k = Kill(*o, f);
        if (k && !k->planed && f.nowMs < k->tickMs + kPlaneMs) return;
        if (!k && f.swinging && waited < kSwordMs && Away(o->l, f.blade) < 15) return;
        Death d;
        d.handle = o->l.handle;
        d.tickMs = o->deadMs;
        d.place = o->l.place;
        d.radius = Wide(o->l);
        d.height = High(o->l);
        d.speed = Speed(*o, f);
        d.flying = o->l.air > kAir;
        if (o->l.rises) d.at = d.place + V3{0, d.height * 0.6f, 0};
        else if (k) BySword(f, *o, *k, &d);
        else if (f.player && o->l.attacker == f.player && o->l.hostile) BySlash(f, *o) ? OwnSlash(f, *o, &d) : ByGun(f, *o, &d);
        else d.at = d.place + V3{0, d.height * 0.6f, 0};
        o->told = true;
        o->ours = d.by != By::Other;
        out->push_back(d);
    }

    static V3 Speed(const One& o, const DeathFrame& f) {
        // From the oldest place of the last quarter second to the newest: a single step of 12 ms is all noise.
        int first = -1, last = -1;
        for (int i = 0; i < kPast; ++i) {
            if (!o.pastMs[i] || f.nowMs - o.pastMs[i] > 300) continue;
            if (first < 0 || o.pastMs[i] < o.pastMs[first]) first = i;
            if (last < 0 || o.pastMs[i] > o.pastMs[last]) last = i;
        }
        if (first < 0 || o.pastMs[last] < o.pastMs[first] + 40) return {};
        const float dt = static_cast<float>(o.pastMs[last] - o.pastMs[first]) * 0.001f;
        const V3 v = (o.past[last] - o.past[first]) * (1 / (dt * std::clamp(f.worldSpeed, 0.1f, 1.0f)));
        // Faster than anything flies: it was put elsewhere.
        return Finite(v) && Len(v) < 250 ? v : V3{};
    }

    static void BySword(const DeathFrame& f, const One& o, const SwordKill& k, Death* d) {
        d->by = By::Sword;
        d->stab = k.stab;
        d->strength = std::clamp(std::isfinite(k.level) ? k.level : 1.0f, 0.0f, 1.0f);
        d->at = Finite(k.at) && Away(o.l, k.at) < 15 ? k.at : d->place + V3{0, d->height * 0.6f, 0};
        const V3 ahead = Unit(V3{d->place.x - f.playerAt.x, 0, d->place.z - f.playerAt.z}, {0, 0, 1});
        d->dir = Unit(Finite(k.dir) ? k.dir : V3{}, k.stab ? ahead : Cross({0, 1, 0}, ahead));
        if (!k.stab && Finite(k.normal) && Len2(k.normal) > 0.25f) d->normal = Unit(k.normal);
    }

    static bool BySlash(const DeathFrame& f, const One& o) {
        if (!f.slash || Away(o.l, f.playerAt + V3{0, 0.5f * High(o.l), 0}) > kSlashReach) return false;
        // Nothing else was fired: then it was the sword, however little was left for the last strike to take.
        if (!f.shot) return true;
        return o.l.apMost > 0 && f.nowMs - o.mostMs <= kHitMs + 100 && static_cast<float>(o.most) >= kSlashShare * static_cast<float>(o.l.apMost);
    }
    static void OwnSlash(const DeathFrame& f, const One& o, Death* d) {
        d->by = By::Sword;
        d->strength = 1;
        d->at = d->place + V3{0, d->height * 0.6f, 0};
        const V3 ahead = Unit(V3{d->place.x - f.playerAt.x, 0, d->place.z - f.playerAt.z}, {0, 0, 1}), aside = Cross({0, 1, 0}, ahead);
        const float slant = o.l.handle & 1 ? 0.35f : -0.35f;
        d->dir = Unit(aside + V3{0, -slant, 0});
        d->normal = Unit(V3{0, 1, 0} + aside * slant);
    }

    static void ByGun(const DeathFrame& f, const One& o, Death* d) {
        d->by = By::Gun;
        const float share = o.l.apMost > 0 && f.nowMs - o.mostMs <= kHitMs + 100 ? static_cast<float>(o.most) / static_cast<float>(o.l.apMost) : 0.05f;
        d->strength = std::clamp(0.3f + 0.9f * std::sqrt(std::max(share, 0.0f)), 0.0f, 1.0f);
        const V3 mid = d->place + V3{0, d->height * 0.6f, 0};
        // The gun that points at it: its shot came that way. A shot flies for a while: then only where it came from is known.
        const GunRay* by = nullptr;
        float least = 1.5f * d->radius + 2;
        V3 hit;
        for (const GunRay& g : f.gun) {
            if (!g.valid || !Finite(g.from) || !Finite(g.dir) || std::fabs(Len2(g.dir) - 1) > 0.1f) continue;
            const float along = Dot(mid - g.from, g.dir);
            if (along < 0) continue;
            const V3 p = g.from + g.dir * along;
            const V3 off = p - d->place;
            const float aside = std::sqrt(off.x * off.x + off.z * off.z), up = std::max({-off.y, off.y - d->height, 0.0f}), away = aside + up;
            if (away < least) {
                least = away;
                by = &g;
                hit = {p.x, std::clamp(p.y, d->place.y + 0.15f * d->height, d->place.y + 0.95f * d->height), p.z};
            }
        }
        if (by) {
            d->dir = by->dir;
            d->at = hit - d->dir * std::min(d->radius * 0.8f, Len(hit - by->from) * 0.5f);
        } else {
            const V3 from = f.gun[0].valid && Finite(f.gun[0].from) ? f.gun[0].from : f.gun[1].valid && Finite(f.gun[1].from) ? f.gun[1].from : f.playerAt + V3{0, 6, 0};
            d->dir = Unit(mid - from, {0, 0, 1});
            d->at = mid - d->dir * std::min(d->radius * 0.8f, Len(mid - from) * 0.5f);
        }
    }

    std::vector<One> all_;
    std::vector<SwordKill> kills_;
    std::vector<uint64_t> risen_;
    uint64_t last_ = 0;
};

// The looks themselves, over the bridge: who is in the world comes from Roster.h, slowly; whether each still lives is a few small reads.
// Whoever stands on the ground leaves the place in `trail`.
class DeathReader {
public:
    GroundTrail trail;

    // False: not in play. `f`: the player's handle and place are filled in.
    bool Look(bridge::Memory& m, const bridge::AddressTable& t, float range, DeathFrame* f, std::vector<DeathLook>* out) {
        out->clear();
        const std::vector<Person>& people = roster_.Step(m, t, f->nowMs, range);
        if (people.empty()) return false;
        f->player = people[0].c.handle;
        f->playerAt = people[0].c.at;
        if (people[0].chr && f->nowMs - armed_ >= 500) {
            armed_ = f->nowMs;
            blade::ArmWeapon w[blade::kArms];
            weapons_.Read(m, t, people[0].chr, w);
            for (int arm = 0; arm < 2; ++arm)
                if (w[arm].read) melee_[arm] = w[arm].melee && !w[arm].empty;
        }
        for (int arm = 0; arm < 2; ++arm) f->melee[arm] = melee_[arm];
        // Ten times a second is often enough for feet.
        feet_ = f->nowMs - trailed_ >= 100;
        if (feet_) trailed_ = f->nowMs;
        Air(m, people[0]);
        for (size_t i = 1; i < people.size(); ++i) {
            const Person& p = people[i];
            DeathLook l;
            l.handle = p.c.handle;
            l.apMost = p.c.apMost;
            l.place = p.c.at;
            l.radius = p.c.radius;
            l.height = p.c.height;
            l.gone = p.goneMs != 0;
            if (!l.gone) {
                const bridge::Life now = bridge::ReadLife(m, p.chr);
                l.ap = now.ap;
                // Once dead for the roster it stays dead there; here it may get up again.
                l.dead = now.ok ? now.Down() : p.deadMs != 0;
                l.air = Air(m, p);
            } else {
                l.dead = p.deadMs != 0;
            }
            if (l.dead && !l.gone && p.deadMs && f->nowMs - p.deadMs < 1000) {
                bridge::Target g;
                if (!bridge::detail::At(m, p.chr, bridge::layout::kChrLastAttacker, &l.attacker)) l.attacker = 0;
                l.rises = bridge::ReadTarget(m, t, p.chr, &g) == bridge::TargetNo::None && g.noDeath;
                uint8_t side = 0, mine = 0;
                const bridge::Teams teams(m, t);
                l.hostile = bridge::SideNow(m, p.chr, &side) && bridge::SideNow(m, people[0].chr, &mine) && teams.Hostile(mine, side);
            }
            out->push_back(l);
        }
        return true;
    }
    void Reset() {
        roster_.Reset();
        weapons_.Reset();
        melee_[0] = melee_[1] = false;
        armed_ = 0;
    }

private:
    blade::WeaponReader weapons_;
    bool melee_[2] = {};
    uint64_t armed_ = 0;
    // Seconds since it stood on the ground; where it does, that is the ground.
    float Air(bridge::Memory& m, const Person& p) {
        float s = 0;
        uint8_t touches = 0;
        if (!bridge::detail::At(m, p.physics, bridge::layout::kPhysicsAirTime, &s) || !std::isfinite(s) || s < 0) return 0;
        if (feet_ && s < 0.01f && bridge::detail::At(m, p.physics, bridge::layout::kPhysicsTouches, &touches) && touches == 1) trail.Stand(p.c.at);
        return s;
    }

    Roster roster_;
    uint64_t trailed_ = 0;
    bool feet_ = false;
};

}  // namespace rv::wreck
