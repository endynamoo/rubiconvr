#pragma once

// The blade against the enemies near (docs/BLADE.md "The hits"): keeps who they are, reads where each stands when a blade
// comes in, sweeps the blade through them and takes, or only names, the AP. Pure but for the bridge's checked memory:
// blade_sweep_selftest runs it whole over a fake one. The thread, the file and the log are BladeHits.cpp's.

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

#include "blade/BladeSweep.h"
#include "blade/HitsConfig.h"
#include "bridge/TargetObjects.h"
#include "bridge/TargetWrite.h"

namespace rv::blade::hits {

struct HitEvent {
    int arm = 0;
    uint64_t handle = 0;
    uint32_t classRva = 0;
    HitPay pay;
    Contact contact;
    float swing = 0;
    bridge::HurtDone done;
    bool written = false;  // false: what it would have been
    uint32_t number = 0;   // the swing's (Blade::swings)
    bool landed = false;   // not by the sweep: the swing carried the AC here (Land)
    // `rules contact` alone:
    Force force;           // how the blade goes through it now; in a burn that hardly moves, how it went in
    P3 along;              // unit, the blade
    Leaving left;          // `any`: no hit, the blade has left it
};
enum class LandDone : uint8_t { Hit, Swept, NotKnown, NoMore };

// What the look for enemies found, for the log.
struct Census {
    int listed = -1;  // characters in the world; -1: the game's sets were not found
    bool cut = false;
    int whole = 0;    // ... whose every check held
    int refused[16] = {};  // by bridge::TargetNo
    int enemies = 0;  // ... the player's enemies, alive, in range
    bool player = false, teams = false, playerListed = false;
};

class HitEngine {
public:
    static constexpr int kMostNear = 24;
    static constexpr int kMostListed = 1024;

    HitEngine() : list_(kMostListed) {}

    // Who is near: some thirty small reads for each character in the world, so a few times a second.
    Census Refresh(bridge::Memory& m, const bridge::AddressTable& t, const Config& cfg) {
        using namespace bridge;
        Census c;
        found_.clear();
        const Player player = Player::Find(m, t);
        const Teams teams(m, t);
        c.teams = teams.ok();
        c.player = player.Valid() && ReadTarget(m, t, player.Address(), &mine_) == TargetNo::None;
        haveMine_ = c.player;
        RosterCount count;
        c.listed = c.player ? ListCharacters(m, t, list_.data(), kMostListed, &count) : -1;
        c.cut = count.cut;
        for (int i = 0; i < c.listed; ++i) {
            if (list_[i] == mine_.chr) {
                c.playerListed = true;
                continue;
            }
            Target g;
            const TargetNo no = ReadTarget(m, t, list_[i], &g);
            if (no != TargetNo::None) {
                ++c.refused[static_cast<int>(no)];
                continue;
            }
            ++c.whole;
            if (g.dead || !g.loaded || !teams.Hostile(mine_.team, g.team)) continue;
            Near n;
            n.g = g;
            n.away = Len(Place(g) - Place(mine_));
            if (!(n.away <= cfg.range)) continue;
            for (const Near& o : near_)
                if (o.g.chr == g.chr && o.g.handle == g.handle)
                    for (int a = 0; a < kArms; ++a) n.before[a] = o.before[a], n.have[a] = o.have[a], n.past[a] = o.past[a];
            found_.push_back(n);
        }
        c.enemies = static_cast<int>(found_.size());
        std::sort(found_.begin(), found_.end(), [](const Near& a, const Near& b) { return a.away < b.away; });
        if (found_.size() > kMostNear) found_.resize(kMostNear);
        near_.swap(found_);
        return c;
    }

    // One blade as the hand published it. `out`: what it did; how many. `world`: how fast the world runs (KillSlow.h).
    int Step(bridge::Memory& m, const bridge::AddressTable& t, const Config& cfg, int arm, const Blade& b, uint64_t nowMs, HitEvent* out,
             int most, float world = 1) {
        if (arm < 0 || arm >= kArms) return 0;
        if (cfg.contact) return StepContact(m, t, cfg, arm, b, nowMs, out, most, world);
        Stroke k;
        bool restarted = true;
        const bool cuts = tracker_[arm].Next(b, cfg.width * 0.5f + cfg.reach, &k, &restarted);
        const uint64_t gap = last_[arm] && nowMs > last_[arm] ? nowMs - last_[arm] : 0;
        last_[arm] = nowMs;
        touch_[arm] = Contact{};
        if (!cuts) {
            for (Near& n : near_) n.have[arm] = false;
            return 0;
        }
        const float dt = static_cast<float>(std::min<uint64_t>(gap, kMostGapMs)) / 1000;
        HitRules rules;
        rules.full = cfg.Full();
        rules.least = cfg.graze;
        rules.againMs = static_cast<uint32_t>(cfg.again * 1000);
        rules.burn = cfg.burn;
        int count = 0;
        for (Near& n : near_) {
            if (n.g.dead) continue;  // cut down since the last look for enemies
            Target now = n.g;
            if (!bridge::ReadPlace(m, n.g.physics, n.g.chr, now.pos)) {
                n.have[arm] = false;
                continue;
            }
            Body body;
            body.now = Place(now);
            body.before = n.before[arm];
            body.radius = n.g.radius > 0 ? n.g.radius : cfg.radius;
            body.height = n.g.height > 0 ? n.g.height : cfg.height;
            Stroke s = k;
            // A body not seen at the blade's last look, or put elsewhere since, is only cut where it is.
            s.swept = k.swept && n.have[arm] && Len(body.now - body.before) <= kMostSpeed * (dt + 0.016f);
            n.before[arm] = body.now;
            n.have[arm] = true;
            const Contact c = Cut(s, body);
            if (!c.hit) continue;
            if (!touch_[arm].hit || c.depth > touch_[arm].depth) touch_[arm] = c;
            const HitPay p = book_[arm].Step(rules, b, n.g.handle, c, dt, nowMs);
            if (p.kind == HitKind::None || p.ap <= 0 || count >= most) continue;
            HitEvent e;
            e.arm = arm;
            e.handle = n.g.handle;
            e.classRva = n.g.classRva;
            e.pay = p;
            e.contact = c;
            e.swing = b.swing;
            e.number = b.swings;
            Take(m, t, cfg, n, &e);
            out[count++] = e;
        }
        return count;
    }

    // The swing `number` of that arm has carried the AC to the enemy `handle` (push/SwordPush.cpp): it lands there, once.
    // Swept: the blade itself had hit it in that swing. `level`: the swing's best (Blade::swing); `at`: on its hull.
    LandDone Land(bridge::Memory& m, const bridge::AddressTable& t, const Config& cfg, int arm, uint32_t number, float level, uint64_t handle,
                  P3 at, uint64_t nowMs, HitEvent* e) {
        if (arm < 0 || arm >= kArms || !handle || !number) return LandDone::NotKnown;
        Near* n = nullptr;
        for (Near& o : near_)
            if (o.g.handle == handle && !o.g.dead) n = &o;
        if (!n) return LandDone::NotKnown;
        HitRules rules;
        rules.full = cfg.Full();
        rules.least = cfg.graze;
        *e = HitEvent{};
        if (!book_[arm].Land(rules, number, level, handle, nowMs, &e->pay)) return LandDone::Swept;
        if (e->pay.kind == HitKind::None) return LandDone::NoMore;
        e->arm = arm;
        e->handle = handle;
        e->classRva = n->g.classRva;
        e->contact.hit = true;
        e->contact.depth = 1;
        e->contact.at = e->contact.in = at;
        e->swing = level;
        e->number = number;
        e->landed = true;
        if (cfg.contact && beam_[arm].Count()) {
            e->along = beam_[arm].Back(0).dir;
            book_[arm].Open(handle, &e->force.way);
        }
        Take(m, t, cfg, *n, e);
        return LandDone::Hit;
    }

    // Everything forgotten: a menu, a scene, another sortie.
    void Reset() {
        near_.clear();
        haveMine_ = false;
        for (int a = 0; a < kArms; ++a) {
            tracker_[a].Reset();
            book_[a].Reset();
            touch_[a] = Contact{};
            last_[a] = 0;
            beam_[a].Clear();
            at_[a] = -1;
            burns_[a] = false;
        }
    }

    struct Near {
        bridge::Target g;
        float away = 0;  // metres from the AC (not "far": a macro of windows.h)
        P3 before[kArms];
        bool have[kArms] = {};
        BodyPast past[kArms];  // `rules contact`
    };
    const std::vector<Near>& Enemies() const { return near_; }
    const bridge::Target* Mine() const { return haveMine_ ? &mine_ : nullptr; }
    // What the blade of that arm was in at the last Step, the deepest; paid for or not (`hit` false: nothing).
    const Contact& TouchOf(int arm) const { return touch_[arm & 1]; }
    // `rules contact`: at the last Step the blade of that arm was in an enemy it went into with force.
    bool Burns(int arm) const { return burns_[arm & 1]; }

private:
    // `rules contact` (docs/GAME-SWORD.md): the same sweep, and by its side how fast the blade goes into each of them.
    int StepContact(bridge::Memory& m, const bridge::AddressTable& t, const Config& cfg, int arm, const Blade& b, uint64_t nowMs, HitEvent* out,
                    int most, float world) {
        const bool lit = b.there && b.on && b.lit >= 0.5f;
        // The game stands still, or the AC's place could not be read this once: nothing has moved, and no time has gone by.
        if (lit && b.at >= 0 && b.at == at_[arm]) return 0;
        const float dt = lit && at_[arm] >= 0 && b.at > at_[arm] ? static_cast<float>(std::min(b.at - at_[arm], 0.15)) : 0.0f;
        at_[arm] = lit ? b.at : -1;
        touch_[arm] = Contact{};
        burns_[arm] = false;
        int count = 0;
        auto leave = [&](Near& n) {
            const Leaving g = book_[arm].Leave(n.g.handle, nowMs);
            if (!g.any || count >= most) return;
            HitEvent e;
            e.arm = arm;
            e.handle = n.g.handle;
            e.classRva = n.g.classRva;
            e.left = g;
            out[count++] = e;
        };
        Stroke k;
        bool restarted = true;
        if (!tracker_[arm].Next(b, cfg.width * 0.5f + cfg.reach, &k, &restarted)) {
            beam_[arm].Clear();
            for (Near& n : near_) {
                n.have[arm] = false;
                n.past[arm].Clear();
                leave(n);
            }
            return count;
        }
        const P3 blade = b.tip - b.root;
        const float length = Len(blade);
        const P3 along = length > 1e-3f ? blade * (1 / length) : P3{0, 0, 1};
        // The way of a blade that was put elsewhere is no force, nor is that of an arm that is not the player's now.
        if (restarted) beam_[arm].Clear();
        if (b.steady && b.at >= 0) beam_[arm].Add({b.at, b.root, along});
        const HitRules rules = cfg.Rules();
        for (Near& n : near_) {
            if (n.g.dead) continue;  // cut down since the last look for enemies
            Target now = n.g;
            if (!bridge::ReadPlace(m, n.g.physics, n.g.chr, now.pos)) {
                n.have[arm] = false;
                continue;
            }
            Body body;
            body.now = Place(now);
            body.before = n.before[arm];
            body.radius = n.g.radius > 0 ? n.g.radius : cfg.radius;
            body.height = n.g.height > 0 ? n.g.height : cfg.height;
            Stroke s = k;
            const bool there = Len(body.now - body.before) <= kMostSpeed * (dt + 0.016f);
            s.swept = k.swept && n.have[arm] && there;
            if (n.have[arm] && !there) n.past[arm].Clear();
            n.before[arm] = body.now;
            n.have[arm] = true;
            if (b.at >= 0) n.past[arm].Add({b.at, body.now});
            const Contact c = Cut(s, body);
            if (!c.hit) {
                leave(n);
                continue;
            }
            if (!touch_[arm].hit || c.depth > touch_[arm].depth) touch_[arm] = c;
            const Force force = ForceOf(beam_[arm], n.past[arm], c, world);
            const HitPay p = book_[arm].Touch(rules, b, n.g.handle, c, force, dt * std::clamp(world, 0.1f, 1.0f), nowMs);
            P3 in;
            if (book_[arm].Open(n.g.handle, &in)) burns_[arm] = true;
            if (p.kind == HitKind::None || p.ap <= 0 || count >= most) continue;
            HitEvent e;
            e.arm = arm;
            e.handle = n.g.handle;
            e.classRva = n.g.classRva;
            e.pay = p;
            e.contact = c;
            e.swing = p.level;
            e.number = b.swings;
            e.force = force;
            if (p.kind == HitKind::Burn && Len(force.way) < kDrawn) e.force.way = in;  // held still: as it went in
            e.along = along;
            Take(m, t, cfg, n, &e);
            out[count++] = e;
        }
        return count;
    }
    static constexpr float kDrawn = 12;  // m/s: a blade that moves so in a body cuts on, and that is its plane

    // The AP: taken, or only named.
    void Take(bridge::Memory& m, const bridge::AddressTable& t, const Config& cfg, Near& n, HitEvent* e) {
        if (cfg.Writes()) {
            e->done = bridge::Hurt(m, t, n.g.chr, n.g.handle, e->pay.ap, cfg.mode == Mode::Kill);
            e->written = e->done.no == bridge::HurtNo::None;
            n.g.dead = e->done.killed || e->done.no == bridge::HurtNo::Dead || e->done.no == bridge::HurtNo::Gone;
        } else {
            Target g;
            if (!haveMine_) e->done.no = bridge::HurtNo::NoPlayer;
            else if (bridge::ReadTarget(m, t, n.g.chr, &g) != bridge::TargetNo::None || g.handle != n.g.handle) e->done.no = bridge::HurtNo::Gone;
            else e->done = bridge::WouldHurt(bridge::Teams(m, t), mine_, g, e->pay.ap, true);
        }
    }

    using Target = bridge::Target;
    static P3 Place(const Target& g) { return {g.pos[0], g.pos[1], g.pos[2]}; }

    std::vector<uint64_t> list_;
    std::vector<Near> near_, found_;
    Target mine_;
    bool haveMine_ = false;
    StrokeTracker tracker_[kArms];
    HitBook book_[kArms];
    Contact touch_[kArms];
    uint64_t last_[kArms] = {};
    // `rules contact`:
    BeamPast beam_[kArms];
    double at_[kArms] = {-1, -1};  // Blade::at of the last look with a lit blade
    bool burns_[kArms] = {};
};

}  // namespace rv::blade::hits
