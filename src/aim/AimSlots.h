#pragma once

// `aim slots` (docs/HAND-AIM.md 2): the arm weapons fire along our rays. The game's fire function takes a slot's
// precomputed shot matrix instead of its own aim whenever the slot's valid byte is set, and for the player it
// leaves those entries alone while it precomputes nothing itself; so the entry is ours to keep filled. Slots 0 and
// 1 (the arms) only. The valid byte is set after the matrix and cleared before it is put back: a stale matrix
// never stays behind. Pure, over the bridge's memory: hand_aim_selftest.

#include <cmath>
#include <cstdint>
#include <cstring>

#include "aim/AimMath.h"
#include "aim/HandRay.h"
#include "bridge/AimObjects.h"

namespace rv::aim {

inline constexpr uint64_t kRayMaxAgeMs = 150;
inline constexpr float kMuzzleReach = 40.0f;  // metres from the AC: farther is not its gun

// The hand's ray as a shot matrix. False (with a constant reason) when it must not be used.
inline bool RayMatrix(const HandRay& r, uint64_t nowMs, V3 acPos, float out[12], const char** why) {
    const V3 o{r.origin[0], r.origin[1], r.origin[2]}, d{r.dir[0], r.dir[1], r.dir[2]};
    *why = "no ray";
    if (!r.valid) return false;
    *why = "the ray is old";
    if (r.tickMs > nowMs + kRayMaxAgeMs || nowMs > r.tickMs + kRayMaxAgeMs) return false;
    *why = "the ray is not a direction";
    if (!Finite(d) || std::fabs(Len(d) - 1) > 0.05f) return false;
    *why = "the ray's origin is not at the AC";
    if (!Finite(o) || !(Len(o - acPos) < kMuzzleReach)) return false;
    *why = "";
    return ShotMatrix(o, d, out);
}

struct ArmWant {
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
    // `module` as found now (may be none), and what each arm's shot is to be.
    void Tick(const bridge::ShootModule& module, const ArmWant want[2], SlotStats* s) {
        if (module.Address() != held_.Address() || module.Owner() != held_.Owner()) {
            Release(s);
            held_ = module;
        }
        for (int a = 0; a < 2; ++a) {
            if (want[a].on && held_.Address()) Hold(a, want[a].matrix, s);
            else LetGo(a, s);
        }
    }
    // Everything of ours goes: the word is gone, the gate shut.
    void Release(SlotStats* s) {
        for (int a = 0; a < 2; ++a) LetGo(a, s);
    }
    bool Holding(int arm) const { return arm_[arm].held; }
    // What we last wrote for that arm.
    bool Ours(int arm, float out[12]) const {
        if (!arm_[arm].held) return false;
        std::memcpy(out, arm_[arm].ours, 48);
        return true;
    }

private:
    struct Arm {
        bool held = false;
        float before[12] = {};  // the entry's matrix as the game had it
        float ours[12] = {};
    };

    void Hold(int slot, const float m[12], SlotStats* s) {
        Arm& a = arm_[slot];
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
        if (!held_.SetArmMatrix(slot, m)) {
            ++s->refused;
            LetGo(slot, s);
            return;
        }
        std::memcpy(a.ours, m, 48);
        a.held = true;
        if (e.Valid() || held_.SetArmValid(slot, true)) {
            ++s->writes;
        } else {
            ++s->refused;
            LetGo(slot, s);
        }
    }

    void LetGo(int slot, SlotStats* s) {
        Arm& a = arm_[slot];
        if (!a.held) return;
        a.held = false;
        // The valid byte first: a shot between the two takes the game's own aim.
        if (held_.SetArmValid(slot, false) && held_.SetArmMatrix(slot, a.before)) ++s->restored;
    }

    bridge::ShootModule held_;
    Arm arm_[2];
};

}  // namespace rv::aim
