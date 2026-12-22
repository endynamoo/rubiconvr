#pragma once

// How the weapon in a slot sends its shots off (docs/SHOULDER-AIM.md 2), read from its parameters. Pure over the
// bridge's memory: shot_aim_selftest. Offsets [static], armoredcore6.exe 1.9.0.0.

#include <cstdint>

#include "bridge/AimObjects.h"

namespace rv::bridge {

namespace layout {
inline constexpr uint32_t kWeaponMode = 0x264;       // int: the weapon's current mode
inline constexpr uint32_t kWeaponModes = 0x48;       // each mode's parameters, in place (+0x9057C0)
inline constexpr uint32_t kWeaponModeSize = 0x110;
inline constexpr int32_t kMostWeaponModes = 2;       // what fits before +0x264
inline constexpr uint32_t kModeUsed = 0x00;          // byte
inline constexpr uint32_t kModeLaunch = 0x40;        // -> its launch row (none: along the barrel)
inline constexpr uint32_t kLaunchKind = 0x11;        // byte (+0x158E200): 1 straight up, 2 the bare barrel
}  // namespace layout

// The game's own numbers (+0x749BF0).
enum Launch : int32_t {
    kLaunchLook = 0,          // the character's look: no weapon asks for it by itself
    kLaunchBarrelTurned = 2,  // the barrel, turned toward the lock's point within the weapon's limits
    kLaunchUp = 3,            // straight up
    kLaunchBarrelBare = 4,    // the barrel, never turned
};

inline const char* LaunchText(int32_t launch) {
    switch (launch) {
        case kLaunchLook: return "along the look";
        case kLaunchBarrelTurned: return "along the barrel";
        case kLaunchUp: return "straight up";
        case kLaunchBarrelBare: return "along the bare barrel";
    }
    return "in a way we do not know";
}

struct ShoulderWeapon {
    uint64_t row = 0;     // its parameter row: another one is another weapon
    int32_t launch = -1;
};

// The weapon in `slot` and how its next shot leaves: what an action asked for, else the weapon's own way. False: the
// slot is empty or unreadable.
inline bool ReadShoulderWeapon(Memory& m, const AddressTable& t, const ShootModule& module, int slot, ShoulderWeapon* out) {
    WeaponSlot w;
    int32_t asked = -1, mode = 0;
    uint8_t used = 0, kind = 0;
    uint64_t row = 0;
    if (!FindWeaponSlot(m, t, module.Owner(), slot, &w) || !module.LaunchType(slot, &asked) ||
        !m.Read(static_cast<uintptr_t>(w.object + layout::kWeaponMode), &mode) || mode < 0 || mode >= layout::kMostWeaponModes)
        return false;
    const uint64_t at = w.object + layout::kWeaponModes + static_cast<uint64_t>(mode) * layout::kWeaponModeSize;
    if (!m.Read(static_cast<uintptr_t>(at + layout::kModeUsed), &used) || !used ||
        !m.Read(static_cast<uintptr_t>(at + layout::kModeLaunch), &row))
        return false;
    if (row && (!PlausiblePointer(row) || !m.Read(static_cast<uintptr_t>(row + layout::kLaunchKind), &kind))) return false;
    out->row = w.row;
    out->launch = asked != -1 ? asked : kind == 1 ? kLaunchUp : kind == 2 ? kLaunchBarrelBare : kLaunchBarrelTurned;
    return true;
}

}  // namespace rv::bridge
