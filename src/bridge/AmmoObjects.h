#pragma once

// The game bridge's view for manual reloads (docs/RELOAD.md, the game side): the player's weapon module, its four
// weapon slots, what each has in its magazine and the reload the game runs on it. Read from the exe on disk
// (1.9.0.0); the probe is there to prove the fields live before anything is written.
//
//   [PlayerIns +0x320] the module table -> [+0x138] CSChrWeaponModule (vtable +0x3829510, its character at +0x08)
//   slot n at +0x10 + n * 0x480: 0 left arm, 1 right arm, 2 and 3 the shoulders; it holds one or two units (a
//   weapon's modes), 0x110 bytes each, and which is current
//   the unit's row (+0x18): the weapon's parameters, shared by everyone who carries it: never written
//
// Only these can be written, and only in the two ARM slots: the reload's seconds, the rounds in the magazine, the
// rounds put aside, the reserve (only together with the magazine, and never so that there are more rounds in all), and the
// three fields of an overheated weapon. A namespace of its own: the hand aim's views (AimObjects.h) know the same slots.
// Pure: weapon_ammo_selftest.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "bridge/Addresses.h"
#include "bridge/AimObjects.h"
#include "bridge/Memory.h"
#include "bridge/Objects.h"

namespace rv::bridge::ammo {

inline constexpr int kSlots = 4;
inline constexpr int kArmSlots = 2;  // slot 0 and 1, reload::Arm's order
inline const char* SlotName(int slot) {
    constexpr const char* kNames[kSlots] = {"L arm", "R arm", "L shoulder", "R shoulder"};
    return slot >= 0 && slot < kSlots ? kNames[slot] : "?";
}

namespace at {
inline constexpr uint32_t kModules = 0x320;       // PlayerIns: the module table's pointer
inline constexpr uint32_t kWeaponModule = 0x138;  // in the table
inline constexpr uint32_t kModuleOwner = 0x08;
inline constexpr uint32_t kSlot = 0x10;
inline constexpr uint32_t kSlotSize = 0x480;
// A slot.
inline constexpr uint32_t kSlotOwner = 0x00;      // the character, again
inline constexpr uint32_t kSlotIndex = 0x28;      // byte: n
inline constexpr uint32_t kSlotLink = 0x30;       // an object inside the slot; each unit in use points at it
inline constexpr uint32_t kUnit = 0x40;
inline constexpr uint32_t kUnitSize = 0x110;
inline constexpr int kUnits = 2;
inline constexpr uint32_t kUnitCount = 0x260;     // int
inline constexpr uint32_t kUnitCurrent = 0x264;   // int
// A unit.
inline constexpr uint32_t kLink = 0x00;           // == the slot + kSlotLink
inline constexpr uint32_t kWeaponId = 0x14;       // int
inline constexpr uint32_t kRow = 0x18;            // pointer
inline constexpr uint32_t kRounds = 0x58;         // int: in the magazine (-1: without end)
inline constexpr uint32_t kReserve = 0x5C;        // int: the rest (-1: without end)
inline constexpr uint32_t kAside = 0x60;          // int: taken out by a reload before the magazine was empty; they come
                                                  // back with the new one
inline constexpr uint32_t kBurstLeft = 0x68;      // int
inline constexpr uint32_t kFireTimer = 0x78;      // float
inline constexpr uint32_t kReloadKind = 0xA0;     // int: 0 a magazine, 1 comes back by itself, -1 not updated yet
inline constexpr uint32_t kReloadActive = 0xA4;   // byte
inline constexpr uint32_t kReloadTotal = 0xA8;    // float, s: worked out again every frame of a reload
inline constexpr uint32_t kReloadElapsed = 0xB0;  // float, s
inline constexpr uint32_t kReloadProgress = 0xB4; // float, 0..1
inline constexpr uint32_t kNoStartNext = 0xB8;    // byte: an animation asks for no reload; moved to +0xB9 each frame
inline constexpr uint32_t kNoStartNow = 0xB9;     // byte
inline constexpr uint32_t kRecharge = 0xBC;       // float
inline constexpr uint32_t kHeat = 0xD0;           // float, 0..1000
inline constexpr uint32_t kCoolingDelay = 0xD4;   // float
inline constexpr uint32_t kOverheated = 0xD8;     // byte
// A weapon's row.
inline constexpr uint32_t kRowWeight = 0x10;      // float: how heavy the part is [static, +0xB889E9; docs/WEAPON-WEIGHT.md 3]
inline constexpr uint32_t kRowType = 0xE6;        // byte
inline constexpr uint32_t kRowMagazine = 0x244;   // int: the magazine's size (0 or less: no magazine)
inline constexpr uint32_t kRowReload = 0x39C;     // float, s
inline constexpr uint32_t kRowReloadKind = 0x4A3; // byte
inline constexpr uint32_t kRowCooling = 0x58C;    // float, per s: over 0, a weapon that heats
// While it is overheated the game takes that times [row +0x590] / 100, and it is cool again at [row +0x59C] (+0x908810).
inline constexpr size_t kRowBytes = 0x590;        // as much of it as is read
}  // namespace at

inline constexpr int kMostRounds = 10000;       // more than any magazine: a field that says so is not rounds
inline constexpr float kMostReload = 60.0f;     // s
inline constexpr float kFullHeat = 1000.0f;     // an overheated weapon's [live, run64 and run65]

struct Unit {
    int weapon = 0;
    uint64_t row = 0;
    int rounds = 0, reserve = 0, aside = 0, burstLeft = 0;
    float fireTimer = 0;
    int kind = -1;
    bool active = false;
    float total = 0, elapsed = 0, progress = 0;
    bool noStartNext = false, noStartNow = false;
    float recharge = 0, heat = 0, coolingDelay = 0;
    bool overheated = false;
};

// A weapon's parameters, the few we read.
struct Row {
    bool ok = false;
    uint8_t type = 0, reloadKind = 0;
    int magazine = 0;
    float reload = 0, cooling = 0;
    float weight = 0;  // as it stands there: whoever uses it judges it (body/WeaponWeight.h)
};

struct Slot {
    bool ok = false;        // read, and every check held
    const char* why = "";   // the check that did not
    bool empty = false;     // ok, and no weapon in it
    int index = 0, units = 0, current = 0;
    Unit unit;              // the current one
    uint8_t raw[at::kUnitSize] = {};
};

namespace detail {
template <class T>
T From(const uint8_t* p, uint32_t off) {
    T v;
    std::memcpy(&v, p + off, sizeof(T));
    return v;
}
}  // namespace detail

inline Unit DecodeUnit(const uint8_t* p) {
    using detail::From;
    Unit u;
    u.weapon = From<int>(p, at::kWeaponId);
    u.row = From<uint64_t>(p, at::kRow);
    u.rounds = From<int>(p, at::kRounds);
    u.reserve = From<int>(p, at::kReserve);
    u.aside = From<int>(p, at::kAside);
    u.burstLeft = From<int>(p, at::kBurstLeft);
    u.fireTimer = From<float>(p, at::kFireTimer);
    u.kind = From<int>(p, at::kReloadKind);
    u.active = p[at::kReloadActive] != 0;
    u.total = From<float>(p, at::kReloadTotal);
    u.elapsed = From<float>(p, at::kReloadElapsed);
    u.progress = From<float>(p, at::kReloadProgress);
    u.noStartNext = p[at::kNoStartNext] != 0;
    u.noStartNow = p[at::kNoStartNow] != 0;
    u.recharge = From<float>(p, at::kRecharge);
    u.heat = From<float>(p, at::kHeat);
    u.coolingDelay = From<float>(p, at::kCoolingDelay);
    u.overheated = p[at::kOverheated] != 0;
    return u;
}

// The player's CSChrWeaponModule: its vtable and its owner are checked at Find, the vtable again on every call, the
// slot's own marks on every read.
inline Row ReadRowAt(Memory& m, uint64_t row) {
    Row r;
    uint8_t b[at::kRowBytes];
    if (!PlausibleRow(row) || !m.ReadBytes(static_cast<uintptr_t>(row), b, sizeof(b))) return r;
    r.type = b[at::kRowType];
    r.reloadKind = b[at::kRowReloadKind];
    r.magazine = detail::From<int>(b, at::kRowMagazine);
    r.reload = detail::From<float>(b, at::kRowReload);
    r.cooling = detail::From<float>(b, at::kRowCooling);
    r.weight = detail::From<float>(b, at::kRowWeight);
    r.ok = r.magazine >= -1 && r.magazine <= kMostRounds && std::isfinite(r.reload) && std::isfinite(r.cooling);
    return r;
}

class WeaponModule : public ObjectView {
public:
    using ObjectView::ObjectView;
    static WeaponModule Find(Memory& m, const AddressTable& t, uint64_t player) {
        const uint64_t vt = t.Get(Addr::WeaponModuleVtable);
        if (!vt || !PlausiblePointer(player)) return {};
        Chain c;
        c.start = static_cast<uintptr_t>(player + at::kModules);
        c.off[0] = at::kWeaponModule;
        c.steps = 1;
        const ChainResult r = m.Walk(c);
        if (!r.ok()) return {};
        WeaponModule w(&m, r.value, vt);
        uint64_t owner = 0;
        if (!w.Get(at::kModuleOwner, &owner) || owner != player) return {};
        w.player_ = player;
        return w;
    }

    Slot Read(int slot) const {
        Slot s;
        s.index = slot;
        auto no = [&](const char* why) {
            s.why = why;
            return s;
        };
        if (slot < 0 || slot >= kSlots) return no("no such slot");
        uint8_t b[at::kSlotSize];
        if (!GetBytes(SlotAt(slot), b, sizeof(b))) return no("the slot could not be read");
        using detail::From;
        if (From<uint64_t>(b, at::kSlotOwner) != player_) return no("the slot is not the player's");
        if (b[at::kSlotIndex] != slot) return no("the slot's number does not match");
        s.units = From<int>(b, at::kUnitCount);
        s.current = From<int>(b, at::kUnitCurrent);
        if (s.units == 0) {
            s.ok = s.empty = true;
            return s;
        }
        if (s.units < 0 || s.units > at::kUnits || s.current < 0 || s.current >= s.units) return no("its count of modes makes no sense");
        const uint8_t* u = b + at::kUnit + s.current * at::kUnitSize;
        std::memcpy(s.raw, u, sizeof(s.raw));
        if (From<uint64_t>(u, at::kLink) != obj_ + SlotAt(slot) + at::kSlotLink) return no("the weapon does not point back at its slot");
        s.unit = DecodeUnit(u);
        if (!s.unit.row) {
            s.ok = s.empty = true;
            return s;
        }
        if (!PlausibleRow(s.unit.row)) return no("the weapon's row is no pointer");
        auto rounds = [](int v) { return v >= -1 && v <= kMostRounds; };
        if (!rounds(s.unit.rounds) || !rounds(s.unit.aside) || s.unit.reserve < -1) return no("its rounds make no sense");
        s.ok = true;
        return s;
    }

    Row ReadRow(uint64_t row) const { return m_ ? ReadRowAt(*m_, row) : Row{}; }

    // The writes, each only in an arm's slot and within its range.
    bool SetElapsed(int slot, int unit, float seconds) const {
        return seconds >= 0 && seconds <= kMostReload + 1 && SetArm(slot, unit, at::kReloadElapsed, seconds);
    }
    bool SetRounds(int slot, int unit, int rounds) const {
        return rounds >= 0 && rounds <= kMostRounds && SetArm(slot, unit, at::kRounds, rounds);
    }
    bool SetAside(int slot, int unit, int rounds) const {
        return rounds >= 0 && rounds <= kMostRounds && SetArm(slot, unit, at::kAside, rounds);
    }
    // Rounds moved between the reserve and the magazine, both in one step and only over the very pair that was read: a shot
    // of the game's in between is never undone, and no round is there twice. False: refused, or the game was quicker.
    bool MoveRounds(int slot, int unit, int wasRounds, int wasReserve, int rounds, int reserve) const {
        static_assert(at::kReserve == at::kRounds + 4);
        if (slot < 0 || slot >= kArmSlots || unit < 0 || unit >= at::kUnits || wasRounds < 0 || wasReserve < -1) return false;
        if (rounds < 0 || rounds > kMostRounds) return false;
        // Out of a reserve without end (-1) come rounds without a count; out of any other, exactly as many as it loses.
        if (wasReserve < 0 ? reserve != wasReserve : reserve < 0 || rounds + reserve != wasRounds + wasReserve) return false;
        if (!Valid()) return false;
        auto both = [](int a, int b) { return static_cast<uint64_t>(static_cast<uint32_t>(a)) | static_cast<uint64_t>(static_cast<uint32_t>(b)) << 32; };
        const uint64_t was = both(wasRounds, wasReserve);
        const uint64_t at = obj_ + SlotAt(slot) + at::kUnit + static_cast<uint32_t>(unit) * at::kUnitSize + at::kRounds;
        uint64_t seen = 0;
        return m_->Swap64(static_cast<uintptr_t>(at), was, both(rounds, reserve), &seen) && seen == was;
    }

    // What the game's own attack leaves in a weapon that heats: full heat, `wait` seconds until it cools, and the mark
    // that it is overheated (docs/GAME-SWORD.md). In this order: while the wait runs the game's update (+0x908810) does
    // nothing else, so a half-made state is never taken for a cool weapon. From then on the game cools it by itself.
    bool Overheat(int slot, int unit, float wait) const {
        const uint8_t one = 1;
        return wait >= 0 && wait <= 10 && SetArm(slot, unit, at::kCoolingDelay, wait) && SetArm(slot, unit, at::kHeat, kFullHeat) &&
               SetArm(slot, unit, at::kOverheated, one);
    }

private:
    static uint32_t SlotAt(int slot) { return at::kSlot + static_cast<uint32_t>(slot) * at::kSlotSize; }
    template <class T>
    bool SetArm(int slot, int unit, uint32_t off, T v) const {
        if (slot < 0 || slot >= kArmSlots || unit < 0 || unit >= at::kUnits) return false;
        return Set(SlotAt(slot) + at::kUnit + static_cast<uint32_t>(unit) * at::kUnitSize + off, v);
    }
    uint64_t player_ = 0;
};

}  // namespace rv::bridge::ammo
