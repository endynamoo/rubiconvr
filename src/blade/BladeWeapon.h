#pragma once
// Is the weapon in an arm a melee weapon? Read from the game's own slot (bridge/AmmoObjects.h, as the reloads by hand
// read it), once per camera write; its parameter row only when the weapon changes. Read-only.
//
// A gun is not (many fly with one in each hand), and neither is every left arm's weapon. Two things tell:
//   the type byte in its row (+0xE6): 0x17 is the pulse blade's [live, run64: weapon 20010000; the rifle beside it, 10020100,
//     is 0x11, the shoulder weapons 0x15]; 0x0C and 0x1A the game takes together as one kind of thing, no gun and no blade
//     [static, +0x93A0D0], the shields [guess];
//   its id: the exe holds a list of melee weapons, 20000100 and 20010000, 20020000 ... to 20060000, 20080000 and 20090000
//     [static, +0x9A2D01 to +0x9A2DBD], the pulse blade among them. So 2000 to 2009 in front is melee, each number a kind.
//
// Not every melee weapon is one to swing: a lance and a pile bunker are thrust, by a dash of the game's own. Which number is
// which the exe does not say; only the pulse blade (2001) has been in the hand. So only that one is a sword from the start,
// every other melee weapon keeps its trigger and the game's own attack, the log names its kind, and `kind 2005 swing` in
// rubiconvr_sword.txt makes it one. The word `weapons` in rubiconvr_sword_push.txt lists them all by name (WeaponRows.h).
// Pure over the bridge's memory: blade_flow_selftest.

#include <cstdint>

#include "blade/BladeConfig.h"
#include "bridge/AmmoObjects.h"

namespace rv::blade {

inline constexpr int kMeleeType = 0x17, kShieldType = 0x0C, kShieldType2 = 0x1A;

inline constexpr int KindOf(int id) { return id / 10000; }
inline constexpr bool IsMelee(int id, int type) {
    if (type == kShieldType || type == kShieldType2) return false;
    return type == kMeleeType || (KindOf(id) >= sword::kKindFirst && KindOf(id) <= sword::kKindLast);
}

struct ArmWeapon {
    bool read = false;     // this look; false: nothing below says anything
    const char* why = "";  // ... and why not
    bool empty = true;
    bool melee = false;    // by the rules above
    int id = 0, type = -1, size = 0, rounds = 0;
    float cooling = 0;
    float weight = 0;      // the part's, as the game has it (body/WeaponWeight.h)
    // The mode in use and its heat, for the sword (blade/Sword.h).
    int unit = 0;
    float heat = 0, heatWait = 0;
    bool overheated = false;
    // Seconds until it is cool again.
    float CoolIn() const { return !overheated ? 0 : (heatWait > 0 ? heatWait : 0) + (cooling > 0 ? heat / cooling : 0); }
    bool Same(const ArmWeapon& o) const { return empty == o.empty && id == o.id && type == o.type && melee == o.melee; }
};

// A blade, as the words have it. With the sword's rules (rubiconvr_sword.txt) only a melee weapon that is one to swing.
inline bool IsBlade(const ArmWeapon& w, int arm, const Config& c) {
    if (!w.read || w.empty || (c.arm >= 0 && c.arm != arm)) return false;
    return c.any || (c.type >= 0 && w.type == c.type) || (w.melee && (!c.sword.on || c.sword.Swings(KindOf(w.id))));
}

// Which arm's weapon is the blade: the one it is in, while it is one; else the first that is. With one in each hand it is the
// one in the hand rather than in its holster, and while none is out, the one whose trigger is pulled.
struct Pick {
    int arm = 0;
    bool pulled = false;  // another arm than before, by its trigger: that pull is a pull
};
inline Pick PickArm(const ArmWeapon (&w)[kArms], const bool (&inHand)[kArms], const float (&trigger)[kArms], int now, bool out, const Config& c) {
    const int other = now == 0 ? 1 : 0;
    const bool is = IsBlade(w[now], now, c), isOther = IsBlade(w[other], other, c);
    if (!isOther || (is && out)) return {now, false};
    if (!is) return {other, false};
    if (!inHand[other]) return {now, false};
    if (!inHand[now]) return {other, false};
    if (trigger[other] >= c.press && !(trigger[now] >= c.release)) return {other, true};
    return {now, false};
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
        w.weight = k.row.weight;
        w.unit = s.current;
        w.heat = s.unit.heat;
        w.heatWait = s.unit.coolingDelay;
        w.overheated = s.unit.overheated;
        w.melee = IsMelee(w.id, w.type);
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
