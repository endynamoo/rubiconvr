#pragma once

// The blade's damage (docs/BLADE.md "The hits"): AP taken from one enemy the way the game's own code takes it. The only
// write to a character that is not the player's, behind its own bridge feature (Feature::TargetWrite: the known build only).
//
// What the game does [static]: its AddHp (+0x829720) refuses when nothing may hurt the character, SetHp (+0x82C6A0) holds
// the value between the character's floors and its most and stores it, a plain int. Its kill (+0x739670) stores 0 and sets
// "it is to die"; the character's own next frame (+0x746B30, from +0x747B70) starts the death, the same as for its own
// weapons. Who did it goes to +0x310 first, as in the game's hit (+0x877BE0). The same here, with every check made again
// just before: never the player's own AC, never a side that is not the player's enemy, never one that is dead already.
//
// Two threads: the game may change the AP between our read and our write (some instructions apart); then its change is
// lost, once. Pure: blade_sweep_selftest.

#include <cstdint>

#include "bridge/TargetObjects.h"

namespace rv::bridge {

enum class HurtNo : uint8_t { None, NoPlayer, NoTeams, Gone, Own, NotAnEnemy, NotLoaded, Dead, NoDamage, AtItsLeast, Refused };
inline const char* HurtNoText(HurtNo n) {
    switch (n) {
        case HurtNo::None: return "ok";
        case HurtNo::NoPlayer: return "the player's AC is not read";
        case HurtNo::NoTeams: return "the table of sides is not as known";
        case HurtNo::Gone: return "it is gone, or another one now";
        case HurtNo::Own: return "the player's own AC";
        case HurtNo::NotAnEnemy: return "not an enemy of the player's";
        case HurtNo::NotLoaded: return "not wholly there";
        case HurtNo::Dead: return "dead already";
        case HurtNo::NoDamage: return "nothing may hurt it now";
        case HurtNo::AtItsLeast: return "it goes no lower";
        case HurtNo::Refused: return "the write was refused";
    }
    return "?";
}

struct HurtDone {
    HurtNo no = HurtNo::None;
    int before = 0, after = 0;
    bool killed = false;
    bool held = false;  // it would have died, and was left at 1
};

// What a hit of `ap` would do to it, without writing.
inline HurtDone WouldHurt(const Teams& teams, const Target& mine, const Target& g, int ap, bool mayKill) {
    HurtDone d;
    d.before = d.after = g.ap;
    if (!teams.ok()) d.no = HurtNo::NoTeams;
    else if (g.chr == mine.chr || g.handle == mine.handle) d.no = HurtNo::Own;
    else if (!teams.Hostile(mine.team, g.team)) d.no = HurtNo::NotAnEnemy;
    else if (!g.loaded) d.no = HurtNo::NotLoaded;
    else if (g.dead) d.no = HurtNo::Dead;
    else if (g.noDamage) d.no = HurtNo::NoDamage;
    if (d.no != HurtNo::None) return d;
    if (ap < 0) ap = 0;
    int after = ap >= g.ap ? 0 : g.ap - ap;
    if (after < g.apLeast) after = g.apLeast;
    if (after <= 0 && (g.noDeath || !mayKill)) {
        after = 1;
        d.held = true;
    }
    if (after >= g.ap) {
        d.no = HurtNo::AtItsLeast;
        return d;
    }
    d.after = after;
    d.killed = after == 0;
    return d;
}

// Takes `ap` from the character `chr`, if it still is the one with `handle`. `mayKill` false: it keeps 1.
inline HurtDone Hurt(Memory& m, const AddressTable& t, uint64_t chr, uint64_t handle, int ap, bool mayKill) {
    HurtDone d;
    const Player player = Player::Find(m, t);
    Target mine, g;
    if (!player.Valid() || ReadTarget(m, t, player.Address(), &mine) != TargetNo::None || mine.dead) {
        d.no = HurtNo::NoPlayer;
        return d;
    }
    const Teams teams(m, t);
    if (ReadTarget(m, t, chr, &g) != TargetNo::None || g.handle != handle) {
        d.no = HurtNo::Gone;
        return d;
    }
    d = WouldHurt(teams, mine, g, ap, mayKill);
    if (d.no != HurtNo::None) return d;
    const auto at = static_cast<uintptr_t>(chr);
    const auto apAt = static_cast<uintptr_t>(g.data + layout::kDataAp);
    auto refused = [&] {
        d.no = HurtNo::Refused;
        d.after = d.before;
        d.killed = false;
        return d;
    };
    if (!d.killed) {
        if (!m.Write(apAt, static_cast<int32_t>(d.after))) return refused();
        return d;
    }
    // The kill: all three places must take a write before the first is made.
    uint8_t dying = 0;
    if (m.CheckWrite(at + layout::kChrLastAttacker, 8) != WriteVerdict::Ok || m.CheckWrite(apAt, 4) != WriteVerdict::Ok ||
        m.CheckWrite(at + layout::kChrDying, 1) != WriteVerdict::Ok || !m.Write(at + layout::kChrLastAttacker, mine.handle) ||
        !m.Write(apAt, static_cast<int32_t>(0)))
        return refused();
    if (!m.Read(at + layout::kChrDying, &dying) || !m.Write(at + layout::kChrDying, static_cast<uint8_t>(dying | 1))) {
        // No AP and no death would leave it standing for ever: 1 AP instead.
        m.Write(apAt, static_cast<int32_t>(1));
        d.no = HurtNo::Refused;
        d.after = 1;
        d.killed = false;
    }
    return d;
}

}  // namespace rv::bridge
