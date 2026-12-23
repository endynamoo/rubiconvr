#pragma once

// The game bridge's views for the hand aim (docs/SHOT-AIM.md): the player's shoot module (which weapon slot
// fires, and the per-slot shot matrix), its weapon slots, and the bullets. Read from the exe on disk (1.9.0.0);
// every access checks the vtable and, for the player's modules, that the module still belongs to that player.
// Only the four weapon slots' matrices can be written here, no body weapon's. Pure: shot_aim_selftest.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "bridge/Addresses.h"
#include "bridge/Memory.h"
#include "bridge/Objects.h"

namespace rv::bridge {

namespace layout {
inline constexpr uint32_t kInsHandle = 0x08;          // a character's or a bullet's own handle (8 bytes)
inline constexpr uint32_t kPlayerModules = 0x320;     // the module table's pointer
inline constexpr uint32_t kModuleShoot = 0x130;       // -> CSChrShootModule
inline constexpr uint32_t kModuleWeapon = 0x138;      // -> CSChrWeaponModule
inline constexpr size_t kModuleTableBytes = 0x260;
inline constexpr uint32_t kModuleOwner = 0x08;        // a module's character
// The lock targets (8-byte handles; the low half -1: none): an arm or shoulder of a side takes its side's when
// there is one, else the common one (PlayerIns' vtable +0x6B0).
inline constexpr uint32_t kPlayerLock = 0x2F0;
inline constexpr uint32_t kPlayerLockSide[2] = {0x4A60, 0x4A80};
// PlayerIns, a byte: with both bits 0xC the player's shot is aimed along a 1000 m line from +0x2A0 instead.
inline constexpr uint32_t kPlayerAimFlags = 0x365;
// CSChrShootModule (0xCC0 bytes).
inline constexpr size_t kShootSize = 0xCC0;
inline constexpr uint32_t kShootTotal = 0x28;         // bullets made so far
inline constexpr uint32_t kShootCount = 0xB0;         // int[32]: shots so far, by slot
inline constexpr uint32_t kShootAny = 0x130;          // byte: the game precomputed some slot's matrix
inline constexpr uint32_t kShootWanted = 0x134;       // the slots it is to precompute
inline constexpr uint32_t kShootEntry = 0x140;        // the slot entries
inline constexpr uint32_t kShootEntrySize = 0x40;
inline constexpr uint32_t kShootLaunch = 0xBC0;       // int[]: the slot's launch type; -1: the weapon's own
inline constexpr uint32_t kEntryValid = 0x04;         // byte: fire uses the matrix below, not its own aim
inline constexpr uint32_t kEntryMatrix = 0x10;        // 3x4, columns X, Y, Z (the shot's direction), position
// CSChrWeaponModule: one weapon object per slot, in place; its parameter row at +0x18 (shared: every character's
// weapon of that kind reads the same row, so never write one).
inline constexpr uint32_t kWeaponSlot = 0x10;
inline constexpr uint32_t kWeaponSlotSize = 0x480;
inline constexpr uint32_t kSlotRow = 0x18;
inline constexpr uint32_t kRowTurnYaw = 0xA1;         // byte, degrees: how far a shot is turned off the barrel ...
inline constexpr uint32_t kRowTurnPitch = 0x278;      // ... toward the lock's point, sideways and up or down
// CSBulletManager: two pools of 0x400.
inline constexpr uint32_t kPoolCount = 0x400;
inline constexpr uint32_t kMgrBullets = 0x00;         // -> bullets
inline constexpr uint32_t kMgrEmitters = 0x20;        // -> emitters: what a shot makes; it makes the bullets
inline constexpr uint32_t kBulletSize = 0x1920;
inline constexpr uint32_t kEmitterSize = 0xBA0;
inline constexpr uint32_t kEmitterBullets = 0x18;     // the bullets' handles (8 bytes each)
inline constexpr uint32_t kEmitterId = 0x418;         // low 14 bits: its place in the pool
inline constexpr uint32_t kEmitterMade = 0x420;       // how many handles
inline constexpr uint32_t kEmitterState = 0x434;      // bits 0-1: in use
inline constexpr uint32_t kEmitterOwner = 0x490;      // the shooter's handle
inline constexpr uint32_t kEmitterMatrix = 0xA70;     // the shot's matrix, as above
inline constexpr uint32_t kEmitterSlot = 0xAA8;       // byte: the weapon slot
inline constexpr uint32_t kBulletPos = 0x30;
inline constexpr uint32_t kBulletMatrix = 0x12C0;     // the matrix it was made with
inline constexpr uint32_t kBulletSlot = 0x12F8;
inline constexpr int kHandlesPerEmitter = 0x80;
}  // namespace layout

// The weapon slots, in the game's own order (its table at +0x4CAFE70 names them in Japanese).
inline constexpr int kSlotLeftArm = 0, kSlotRightArm = 1, kSlotLeftShoulder = 2, kSlotRightShoulder = 3;
inline constexpr int kSlots = 4;
inline bool IsWeaponSlot(int slot) { return slot >= 0 && slot < kSlots; }
inline bool IsArmSlot(int slot) { return slot == kSlotLeftArm || slot == kSlotRightArm; }
inline const char* SlotText(int slot) {
    switch (slot) {
        case kSlotLeftArm: return "L arm";
        case kSlotRightArm: return "R arm";
        case kSlotLeftShoulder: return "L shoulder";
        case kSlotRightShoulder: return "R shoulder";
    }
    return "other";
}

// One slot entry of the shoot module, as bytes.
struct ShootEntry {
    uint8_t bytes[layout::kShootEntrySize] = {};
    bool Valid() const { return bytes[layout::kEntryValid] != 0; }
    void Matrix(float out[12]) const { std::memcpy(out, bytes + layout::kEntryMatrix, 48); }
};

// The player's shoot module: [player +0x320] +0x130, its vtable and its owner checked on every call.
class ShootModule : public ObjectView {
public:
    using ObjectView::ObjectView;
    static ShootModule Find(Memory& m, const AddressTable& t, uint64_t player) {
        uint64_t table = 0, p = 0;
        const uint64_t vt = t.Get(Addr::ShootModuleVtable);
        if (!player || !vt || !m.HasVtable(player, t.Get(Addr::PlayerInsVtable)) ||
            !m.Read(static_cast<uintptr_t>(player + layout::kPlayerModules), &table) || !PlausiblePointer(table) ||
            !m.Read(static_cast<uintptr_t>(table + layout::kModuleShoot), &p) || !PlausiblePointer(p))
            return {};
        ShootModule s(&m, p, vt);
        s.owner_ = player;
        return s.Owned() ? s : ShootModule{};
    }
    // Still that player's module.
    bool Owned() const {
        uint64_t o = 0;
        return owner_ && Get(layout::kModuleOwner, &o) && o == owner_;
    }
    uint64_t Owner() const { return owner_; }
    bool Counts(int32_t out[kSlots], int32_t* total) const {
        return Owned() && GetBytes(layout::kShootCount, out, sizeof(int32_t) * kSlots) && Get(layout::kShootTotal, total);
    }
    bool Precompute(uint8_t* any, uint32_t* wanted) const {
        return Owned() && Get(layout::kShootAny, any) && Get(layout::kShootWanted, wanted);
    }
    bool LaunchType(int slot, int32_t* type) const {
        return IsWeaponSlot(slot) && Owned() && Get(layout::kShootLaunch + static_cast<uint32_t>(slot) * 4, type);
    }
    bool Entry(int slot, ShootEntry* out) const {
        return IsWeaponSlot(slot) && Owned() && GetBytes(EntryOff(slot), out->bytes, sizeof(out->bytes));
    }
    // The four weapon slots only.
    bool SetMatrix(int slot, const float m[12]) const {
        return IsWeaponSlot(slot) && Owned() && SetBytes(EntryOff(slot) + layout::kEntryMatrix, m, 48);
    }
    bool SetValid(int slot, bool on) const {
        const uint8_t v = on ? 1 : 0;
        return IsWeaponSlot(slot) && Owned() && Set(EntryOff(slot) + layout::kEntryValid, v);
    }

private:
    static uint32_t EntryOff(int slot) { return layout::kShootEntry + static_cast<uint32_t>(slot) * layout::kShootEntrySize; }
    uint64_t owner_ = 0;
};

// A row of the game's parameter tables. They lie packed in their file, so a row need not start on 8 bytes as an object
// does (run63: PlausiblePointer turned away the left arm's row and both shoulders' launch rows).
inline bool PlausibleRow(uint64_t p) { return PlausiblePointer(p & ~7ull); }

// The weapon in `slot`: [player +0x320] +0x138, the module's vtable and owner checked, then the slot's object
// (kWeaponSlotSize bytes, inside the module) and its parameter row. False when the slot is empty or unreadable.
struct WeaponSlot {
    uint64_t module = 0, object = 0, row = 0;
};
inline bool FindWeaponSlot(Memory& m, const AddressTable& t, uint64_t player, int slot, WeaponSlot* out) {
    uint64_t table = 0, mod = 0, owner = 0, row = 0;
    if (!IsWeaponSlot(slot) || !player || !m.Read(static_cast<uintptr_t>(player + layout::kPlayerModules), &table) ||
        !PlausiblePointer(table) || !m.Read(static_cast<uintptr_t>(table + layout::kModuleWeapon), &mod) ||
        !m.HasVtable(mod, t.Get(Addr::WeaponModuleVtable)) ||
        !m.Read(static_cast<uintptr_t>(mod + layout::kModuleOwner), &owner) || owner != player)
        return false;
    const uint64_t at = mod + layout::kWeaponSlot + static_cast<uint64_t>(slot) * layout::kWeaponSlotSize;
    if (!m.Read(static_cast<uintptr_t>(at + layout::kSlotRow), &row) || !PlausibleRow(row)) return false;
    *out = {mod, at, row};
    return true;
}

// How far the weapon in `slot` lets its shot be turned off the barrel toward the lock's point (degrees).
inline bool TurnLimits(Memory& m, const AddressTable& t, uint64_t player, int slot, int* yawDeg, int* pitchDeg) {
    WeaponSlot w;
    uint8_t yaw = 0, pitch = 0;
    if (!FindWeaponSlot(m, t, player, slot, &w) || !m.Read(static_cast<uintptr_t>(w.row + layout::kRowTurnYaw), &yaw) ||
        !m.Read(static_cast<uintptr_t>(w.row + layout::kRowTurnPitch), &pitch))
        return false;
    *yawDeg = yaw;
    *pitchDeg = pitch;
    return true;
}

// The slot's lock target: the side's own, else the common one. False: no target.
inline bool LockTarget(Memory& m, uint64_t player, int slot, uint64_t* handle, bool* ownSide) {
    uint64_t h = ~0ull;
    *ownSide = false;
    if (slot < 0) return false;
    if (m.Read(static_cast<uintptr_t>(player + layout::kPlayerLockSide[slot & 1]), &h) && static_cast<uint32_t>(h) != 0xFFFFFFFFu) {
        *ownSide = true;
        *handle = h;
        return true;
    }
    if (!m.Read(static_cast<uintptr_t>(player + layout::kPlayerLock), &h) || static_cast<uint32_t>(h) == 0xFFFFFFFFu) return false;
    *handle = h;
    return true;
}

// The bullet manager's pools, read-only.
class Bullets {
public:
    struct Emitter {
        uint64_t address = 0;
        uint32_t id = 0;
        uint32_t made = 0;
        uint64_t owner = 0;
        uint8_t slot = 0xFF;
        float matrix[12] = {};
    };
    static Bullets Find(Memory& m, const AddressTable& t) {
        Bullets b;
        uint64_t mgr = 0;
        const uintptr_t at = t.Get(Addr::BulletManager);
        if (!at || !m.Read(at, &mgr) || !PlausiblePointer(mgr)) return b;
        if (!m.Read(static_cast<uintptr_t>(mgr + layout::kMgrBullets), &b.bullets_) || !PlausiblePointer(b.bullets_) ||
            !m.Read(static_cast<uintptr_t>(mgr + layout::kMgrEmitters), &b.emitters_) || !PlausiblePointer(b.emitters_))
            return Bullets{};
        b.m_ = &m;
        b.vt_ = t.Get(Addr::BulletInsVtable);
        return b;
    }
    bool ok() const { return m_ != nullptr; }
    // The emitter in place `i`: false when it is free or unreadable.
    bool EmitterId(uint32_t i, uint32_t* id) const {
        return m_ && i < layout::kPoolCount && m_->Read(static_cast<uintptr_t>(EmitterAt(i) + layout::kEmitterId), id) &&
               *id != 0xFFFFFFFFu && (*id & 0x3FFFu) == i;
    }
    bool ReadEmitter(uint32_t i, Emitter* out) const {
        Emitter e;
        uint8_t state = 0;
        if (!EmitterId(i, &e.id)) return false;
        e.address = EmitterAt(i);
        const auto a = static_cast<uintptr_t>(e.address);
        if (!m_->Read(a + layout::kEmitterState, &state) || !(state & 3) || !m_->Read(a + layout::kEmitterMade, &e.made) ||
            !m_->Read(a + layout::kEmitterOwner, &e.owner) || !m_->Read(a + layout::kEmitterSlot, &e.slot) ||
            !m_->ReadBytes(a + layout::kEmitterMatrix, e.matrix, sizeof(e.matrix)))
            return false;
        *out = e;
        return true;
    }
    // The emitter's newest bullet, checked by its vtable and handle: its address, 0 when there is none yet.
    uint64_t NewestBullet(const Emitter& e, uint64_t* handle) const {
        uint32_t id = 0, made = 0;
        const auto a = static_cast<uintptr_t>(e.address);
        if (!m_ || !m_->Read(a + layout::kEmitterId, &id) || id != e.id || !m_->Read(a + layout::kEmitterMade, &made) || !made ||
            made > layout::kHandlesPerEmitter)
            return 0;
        uint64_t h = 0;
        if (!m_->Read(a + layout::kEmitterBullets + (made - 1) * 8ull, &h)) return 0;
        const uint32_t i = static_cast<uint32_t>(h) & 0x3FFFu;
        if (i >= layout::kPoolCount) return 0;  // the overflow list: not followed
        const uint64_t b = bullets_ + static_cast<uint64_t>(i) * layout::kBulletSize;
        if (!IsBullet(b, h)) return 0;
        *handle = h;
        return b;
    }
    bool IsBullet(uint64_t bullet, uint64_t handle) const {
        uint64_t h = 0;
        return m_ && m_->HasVtable(bullet, vt_) && m_->Read(static_cast<uintptr_t>(bullet + layout::kInsHandle), &h) && h == handle;
    }
    bool BulletBytes(uint64_t bullet, uint64_t handle, uint8_t out[layout::kBulletSize]) const {
        return IsBullet(bullet, handle) && m_->ReadBytes(static_cast<uintptr_t>(bullet), out, layout::kBulletSize);
    }
    bool BulletPos(uint64_t bullet, uint64_t handle, float out[3]) const {
        return IsBullet(bullet, handle) && m_->ReadBytes(static_cast<uintptr_t>(bullet + layout::kBulletPos), out, 12);
    }

private:
    uint64_t EmitterAt(uint32_t i) const { return emitters_ + static_cast<uint64_t>(i) * layout::kEmitterSize; }
    Memory* m_ = nullptr;
    uint64_t bullets_ = 0, emitters_ = 0, vt_ = 0;
};

}  // namespace rv::bridge
