#pragma once

// `aim slots` (docs/SHOT-AIM.md 2): a weapon slot fires where we say. The game's fire function takes a slot's
// precomputed shot matrix instead of its own aim whenever the slot's valid byte is set, and for the player it
// leaves those entries alone while it precomputes nothing itself; so the entry is ours to keep filled. Each
// of the four slots is on or off by itself. The valid byte is set after the matrix and cleared before it is put back: a stale matrix
// never stays behind. Pure, over the bridge's memory: shot_aim_selftest.

#include <cmath>
#include <cstdint>
#include <cstring>

#include "aim/AimMath.h"
#include "aim/HandRay.h"
#include "bridge/AimObjects.h"

namespace rv::shots {

using aim::HandRay;

inline constexpr uint64_t kRayMaxAgeMs = 150;
inline constexpr float kMuzzleReach = 40.0f;  // metres from the AC: farther is not its gun

// Where one slot's shots are to go: from `origin` (the muzzle) along `at` (unit), or, with `point`, to the place
// `at`. The game's world, metres.
struct SlotAim {
    bool valid = false;
    bool point = false;
    V3 origin{}, at{};
    uint64_t tickMs = 0;  // GetTickCount64 when it was made
};
inline constexpr float kPointNear = 2.0f;  // metres: an aim point nearer to the muzzle than this gives no direction

inline SlotAim FromRay(const HandRay& r) {
    return {r.valid, false, {r.origin[0], r.origin[1], r.origin[2]}, {r.dir[0], r.dir[1], r.dir[2]}, r.tickMs};
}

// It as a shot matrix. `acPos`: the AC's own place (the physics module's: PlayerIns' +0x5F0 is the TARGET's while
// one is locked). False (with a constant reason) when it must not be used.
inline bool AimMatrix(const SlotAim& a, uint64_t nowMs, V3 acPos, float out[12], const char** why) {
    *why = "no aim";
    if (!a.valid) return false;
    *why = "the aim is old";
    if (a.tickMs > nowMs + kRayMaxAgeMs || nowMs > a.tickMs + kRayMaxAgeMs) return false;
    *why = "its origin is not at the AC";
    if (!Finite(a.origin) || !Finite(acPos) || !(Len(a.origin - acPos) < kMuzzleReach)) return false;
    const V3 d = a.point ? a.at - a.origin : a.at;
    *why = a.point ? "the aim point is at the muzzle" : "the aim is not a direction";
    if (!Finite(d) || (a.point ? Len(d) < kPointNear : std::fabs(Len(d) - 1) > 0.05f)) return false;
    *why = "";
    return ShotMatrix(a.origin, d, out);
}

struct SlotWant {
    bool on = false;
    float matrix[12] = {};
};

struct SlotStats {
    uint32_t writes = 0;     // matrices written
    uint32_t cleared = 0;    // our valid byte was found cleared (the game's own precompute ran)
    uint32_t games = 0;      // the game's own matrix stood there: left alone, or written over while held
    uint32_t refused = 0;    // the bridge refused, or the module was gone
    uint32_t restored = 0;   // entries put back
};

class SlotWriter {
public:
    // `module` as found now (may be none), and where each slot's shots are to go.
    void Tick(const bridge::ShootModule& module, const SlotWant want[bridge::kSlots], SlotStats* s) {
        if (module.Address() != held_.Address() || module.Owner() != held_.Owner()) {
            Release(s);
            held_ = module;
        }
        for (int i = 0; i < bridge::kSlots; ++i) {
            if (want[i].on && held_.Address()) Hold(i, want[i].matrix, s);
            else LetGo(i, s);
        }
    }
    // Everything of ours goes: the word is gone, the gate shut.
    void Release(SlotStats* s) {
        for (int i = 0; i < bridge::kSlots; ++i) LetGo(i, s);
    }
    bool Holding(int slot) const { return slot_[slot].held; }
    // What we last wrote for that slot.
    bool Ours(int slot, float out[12]) const {
        if (!slot_[slot].held) return false;
        std::memcpy(out, slot_[slot].ours, 48);
        return true;
    }

private:
    struct Slot {
        bool held = false;
        float before[12] = {};  // the entry's matrix as the game had it
        float ours[12] = {};
    };

    void Hold(int slot, const float m[12], SlotStats* s) {
        Slot& a = slot_[slot];
        bridge::ShootEntry e;
        if (!held_.Entry(slot, &e)) {
            a.held = false;  // the module is gone, and what we wrote with it
            ++s->refused;
            return;
        }
        float now[12];
        e.Matrix(now);
        const bool same = a.held && std::memcmp(now, a.ours, 48) == 0;
        if (!a.held) {
            if (e.Valid()) {
                ++s->games;
                return;
            }
            std::memcpy(a.before, now, 48);
        } else {
            if (!e.Valid()) ++s->cleared;
            if (!same) ++s->games;
        }
        if (same && e.Valid() && std::memcmp(m, a.ours, 48) == 0) return;
        if (!held_.SetMatrix(slot, m)) {
            ++s->refused;
            LetGo(slot, s);
            return;
        }
        std::memcpy(a.ours, m, 48);
        a.held = true;
        if (e.Valid() || held_.SetValid(slot, true)) {
            ++s->writes;
        } else {
            ++s->refused;
            LetGo(slot, s);
        }
    }

    void LetGo(int slot, SlotStats* s) {
        Slot& a = slot_[slot];
        if (!a.held) return;
        a.held = false;
        // The valid byte first: a shot between the two takes the game's own aim.
        if (held_.SetValid(slot, false) && held_.SetMatrix(slot, a.before)) ++s->restored;
    }

    bridge::ShootModule held_;
    Slot slot_[bridge::kSlots];
};

}  // namespace rv::shots
