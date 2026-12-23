#pragma once

// The enemies `assist` may bend a shot onto (aim/AimAssist.h): the characters of the world that the sword knows too (bridge/TargetObjects.h),
// on the enemy's side, alive, that can be hurt; and the slots' lock targets, on whatever side. Its own list: the sword's is read only
// while a blade is lit. Who there is: a few characters each look, so that no look takes long; where they stand: every look.
// Read-only. Pure over the bridge's memory: aim_assist_selftest.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "aim/AimAssist.h"
#include "bridge/TargetObjects.h"

namespace rv::shots {

// PlayerIns: three floats, the point the game's common lock aims at while there is one; else 6 m over the AC (docs/LOCK-ON.md 1.1) [live, run56].
inline constexpr uint32_t kPlayerLockPoint = bridge::layout::kPlayerPosition;

// How far over its place the game's lock aims at each kind of enemy, seen while one of the kind is locked, and kept: the lock comes by itself with an
// enemy in sight, so a moment of it is enough for all of its kind. The height only: while one flies the point is also some metres aside of
// its place [live, run73: 3 to 15 m at 40 to 90 m/s], and whether that is a lead is not known.
class LockPoints {
public:
    static constexpr int kSeen = 9, kLeast = 3;
    static constexpr double kApart = 0.05;                            // seconds from one look to the next that counts
    static constexpr float kMostAside = 40, kLowest = -30, kHighest = 200;  // metres from its place: else the point is another's

    struct Kind {
        uint32_t classRva = 0;
        int32_t apMost = 0;
        float radius = 0, height = 0;
        bool operator==(const Kind& o) const { return classRva == o.classRva && apMost == o.apMost && radius == o.radius && height == o.height; }
    };
    static Kind KindOf(const bridge::Target& g) { return {g.classRva, g.apMost, g.radius, g.height}; }

    // True when a kind has just become known.
    bool See(const Kind& k, V3 place, V3 point, double sec) {
        const V3 d = point - place;
        if (!Finite(d) || std::hypot(d.x, d.z) > kMostAside || d.y < kLowest || d.y > kHighest) return false;
        One* o = Find(k);
        if (!o) {
            if (all_.size() >= 64) return false;
            all_.push_back({k});
            o = &all_.back();
        }
        if (o->n && sec - o->last < kApart && sec >= o->last) return false;
        o->last = sec;
        o->up[o->n++ % kSeen] = d.y;
        return o->n == kLeast;
    }
    // The middle one of the last few.
    bool Up(const Kind& k, float* up) const {
        const One* o = const_cast<LockPoints*>(this)->Find(k);
        if (!o || o->n < kLeast) return false;
        float s[kSeen];
        const int n = static_cast<int>(std::min<uint32_t>(o->n, kSeen));
        std::copy(o->up, o->up + n, s);
        std::sort(s, s + n);
        *up = s[n / 2];
        return true;
    }

private:
    struct One {
        Kind kind;
        uint32_t n = 0;
        double last = 0;
        float up[kSeen] = {};
    };
    One* Find(const Kind& k) {
        for (One& o : all_)
            if (o.kind == k) return &o;
        return nullptr;
    }
    std::vector<One> all_;
};

class EnemyBook {
public:
    static constexpr uint64_t kEachMs = 250;  // from one count of the characters to the next
    static constexpr int kSlice = 8;          // characters asked about in one look (some fifty small reads each)
    static constexpr int kMost = 24;          // enemies kept: the nearest
    static constexpr int kMostListed = 1024;

    void Reset() {
        list_.clear();
        next_ = 0;
        counted_ = 0;
        kept_.clear();
        coming_.clear();
        out_.clear();
    }
    // `at`: the AC's place. `lock`: the two arms' lock targets (0: none). `sec`: a fine clock. `common`: the common lock's target (0: none), whose
    // point PlayerIns has.
    const std::vector<AssistEnemy>& Look(bridge::Memory& m, const bridge::AddressTable& t, uint64_t player, V3 at, const uint64_t lock[2], float range, uint64_t nowMs,
                                         double sec, uint64_t common = 0) {
        Ask(m, t, player, at, lock, range, nowMs);
        out_.clear();
        learned_ = nullptr;
        float point[3];
        const bool pointed = common && m.ReadBytes(static_cast<uintptr_t>(player + kPlayerLockPoint), point, sizeof(point));
        for (Kept& k : kept_) {
            float p[3];
            k.up = bridge::StillUp(m, k.g) && bridge::ReadPlace(m, k.g.physics, k.g.chr, p);
            if (!k.up) continue;
            AssistEnemy e;
            e.handle = k.g.handle;
            e.body.at = {p[0], p[1], p[2]};
            if (k.g.radius > 0 && k.g.height > 0) e.body.radius = k.g.radius, e.body.height = k.g.height;
            k.motion.See(e.body.at, sec);
            e.velocity = k.motion.Speed(sec);
            const LockPoints::Kind kind = LockPoints::KindOf(k.g);
            if (pointed && k.g.handle == common && points_.See(kind, e.body.at, {point[0], point[1], point[2]}, sec)) learned_ = &k.g;
            e.body.known = points_.Up(kind, &e.body.up);
            out_.push_back(e);
        }
        const uint64_t learned = learned_ ? learned_->handle : 0;
        kept_.erase(std::remove_if(kept_.begin(), kept_.end(), [](const Kept& k) { return !k.up; }), kept_.end());
        learned_ = nullptr;
        for (const Kept& k : kept_)
            if (learned && k.g.handle == learned) learned_ = &k.g;  // (the list has moved)
        return out_;
    }
    // An enemy whose kind's lock point has just become known; null: none in the last look.
    const bridge::Target* Learned() const { return learned_; }
    int Listed() const { return listed_; }  // characters in the world; -1: the game's sets were not found
    bool Sides() const { return sides_; }
    // What an enemy had left when it was last asked about; -1: not among them.
    int Ap(uint64_t handle) const {
        for (const Kept& k : kept_)
            if (k.g.handle == handle) return k.g.ap;
        return -1;
    }

private:
    struct Kept {
        bridge::Target g;
        Motion motion;
        float away = 0;
        bool up = true;
    };
    void Ask(bridge::Memory& m, const bridge::AddressTable& t, uint64_t player, V3 at, const uint64_t lock[2], float range, uint64_t nowMs) {
        if (next_ >= list_.size()) {
            if (counted_ && nowMs - counted_ < kEachMs && nowMs >= counted_) return;
            counted_ = nowMs ? nowMs : 1;
            next_ = 0;
            coming_.clear();
            list_.resize(kMostListed);
            listed_ = bridge::ListCharacters(m, t, list_.data(), kMostListed);
            list_.resize(static_cast<size_t>(std::max(listed_, 0)));
            if (list_.empty()) {
                kept_.clear();
                return;
            }
        }
        const bridge::Teams teams(m, t);
        uint8_t mine = 0;
        sides_ = teams.ok() && bridge::SideNow(m, player, &mine);
        for (int i = 0; i < kSlice && next_ < list_.size(); ++i, ++next_) {
            if (list_[next_] == player) continue;
            Kept k;
            if (bridge::ReadTarget(m, t, list_[next_], &k.g) != bridge::TargetNo::None || k.g.dead || !k.g.loaded) continue;
            const bool locked = k.g.handle == lock[0] || k.g.handle == lock[1];
            if (!locked && (k.g.noDamage || !sides_ || !teams.Hostile(mine, k.g.team))) continue;
            k.away = locked ? 0 : Len(V3{k.g.pos[0], k.g.pos[1], k.g.pos[2]} - at);
            if (k.away <= range * 1.25f) coming_.push_back(k);
        }
        if (next_ < list_.size()) return;
        // All asked: these are they. One known from before keeps what is known of its flight.
        std::sort(coming_.begin(), coming_.end(), [](const Kept& a, const Kept& b) { return a.away < b.away; });
        if (coming_.size() > kMost) coming_.resize(kMost);
        for (Kept& k : coming_)
            for (const Kept& o : kept_)
                if (o.g.chr == k.g.chr && o.g.handle == k.g.handle) k.motion = o.motion;
        kept_.swap(coming_);
        coming_.clear();
    }

    std::vector<uint64_t> list_;
    size_t next_ = 0;
    uint64_t counted_ = 0;
    int listed_ = 0;
    bool sides_ = false;
    std::vector<Kept> kept_, coming_;
    std::vector<AssistEnemy> out_;
    LockPoints points_;  // kept through Reset: a kind stays what it is
    const bridge::Target* learned_ = nullptr;
};

}  // namespace rv::shots
