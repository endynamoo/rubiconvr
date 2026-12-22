#pragma once
// Is the weapon in an arm a melee weapon? Read from the game's own slot (bridge/AmmoObjects.h, as the reloads by hand
// read it), once per camera write; its parameter row only when the weapon changes. Read-only.
//
// By the type byte in its row (+0xE6), which the game compares itself in some 90 places [static]: the pulse blade on the
// player's left arm is 0x17 [live, run64: weapon 20010000, 1 round of 1, cooling 282; the rifle beside it is 0x11, the
// shoulder weapons 0x15]. Other melee weapons may have other numbers, so what has no magazine, nothing that cools and
// rounds without end (-1) counts too [guess], each weapon's type is logged, and `type N` in rubiconvr_blade.txt takes one
// more kind.
// Pure over the bridge's memory: blade_flow_selftest.

#include <cstdint>

#include "blade/BladeConfig.h"
#include "bridge/AmmoObjects.h"

namespace rv::blade {

inline constexpr int kMeleeType = 0x17;

struct ArmWeapon {
    bool read = false;     // this look; false: nothing below says anything
    const char* why = "";  // ... and why not
    bool empty = true;
    bool melee = false;    // by the rule above
    int id = 0, type = -1, size = 0, rounds = 0;
    float cooling = 0;
    // The mode in use and its heat, for the sword (blade/Sword.h).
    int unit = 0;
    float heat = 0, heatWait = 0;
    bool overheated = false;
    // Seconds until it is cool again.
    float CoolIn() const { return !overheated ? 0 : (heatWait > 0 ? heatWait : 0) + (cooling > 0 ? heat / cooling : 0); }
    bool Same(const ArmWeapon& o) const { return empty == o.empty && id == o.id && type == o.type && melee == o.melee; }
};

// A blade, as the words have it.
inline bool IsBlade(const ArmWeapon& w, int arm, const Config& c) {
    return w.read && !w.empty && (c.arm < 0 || c.arm == arm) && (c.any || w.melee || (c.type >= 0 && w.type == c.type));
}

class WeaponReader {
public:
    void Reset() { *this = WeaponReader{}; }
    // `player`: the PlayerIns of this frame, its vtable already checked.
    void Read(bridge::Memory& m, const bridge::AddressTable& t, uint64_t player, ArmWeapon out[kArms]) {
        const bridge::ammo::WeaponModule module = bridge::ammo::WeaponModule::Find(m, t, player);
        for (int arm = 0; arm < kArms; ++arm) out[arm] = One(module, arm);
    }

private:
    ArmWeapon One(const bridge::ammo::WeaponModule& module, int arm) {
        ArmWeapon w;
        const bridge::ammo::Slot s = module.Read(arm);
        if (!s.ok) {
            w.why = s.why;
            return w;
        }
        if (s.empty) {
            w.read = true;
            return w;
        }
        Kept& k = kept_[arm];
        if (!k.row.ok || k.at != s.unit.row || k.id != s.unit.weapon) k = {s.unit.row, s.unit.weapon, module.ReadRow(s.unit.row)};
        if (!k.row.ok) {
            w.why = "the weapon's row could not be read";
            return w;
        }
        w.read = true;
        w.empty = false;
        w.id = s.unit.weapon;
        w.type = k.row.type;
        w.size = k.row.magazine;
        w.rounds = s.unit.rounds;
        w.cooling = k.row.cooling;
        w.unit = s.current;
        w.heat = s.unit.heat;
        w.heatWait = s.unit.coolingDelay;
        w.overheated = s.unit.overheated;
        w.melee = w.type == kMeleeType || (w.size <= 0 && !(w.cooling > 0) && w.rounds < 0);
        return w;
    }
    struct Kept {
        uint64_t at = 0;
        int id = 0;
        bridge::ammo::Row row;
    };
    Kept kept_[kArms];
};

}  // namespace rv::blade
