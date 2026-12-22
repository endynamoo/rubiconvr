#pragma once

// The game bridge's view for the energy blade (docs/BLADE.md "The energy"): the player's energy module, what the EN
// gauge shows and what a boost spends. Read from the exe on disk (1.9.0.0), not yet seen live. Every access checks the
// vtable and that the module still belongs to that player; a value that makes no sense stops it.
//
// The game takes energy for an action in two plain steps (+0x88C0E0): it sets the byte +0x68 and adds the cost to the
// float +0x60. Once a frame (+0x88B550, in ChrIns_PostPhysicsSafe) it takes that sum off the current energy, starts the
// recharge delay again, marks the generator empty at zero, and clears both. Take() below does the same two steps, so the
// delay and the empty state stay the game's own; the current energy itself is never written.
// Pure: blade_energy_selftest.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "bridge/Addresses.h"
#include "bridge/AimObjects.h"
#include "bridge/Memory.h"
#include "bridge/Objects.h"

namespace rv::bridge {

namespace layout {
inline constexpr uint32_t kModuleEnergy = 0x150;     // in the module table: -> CSEnergyModule
inline constexpr uint32_t kPlayerFrameTime = 0x180;  // PlayerIns: the frame's seconds; [guess] 0 while the game is paused
inline constexpr uint32_t kPlayerCosts = 0x3B2;      // PlayerIns, a byte: without it the game takes no energy costs
// CSEnergyModule (0x78 bytes).
inline constexpr size_t kEnergySize = 0x78;
inline constexpr uint32_t kEnergyLocked = 0x10;      // byte: costs are refused, the energy counts as none
inline constexpr uint32_t kEnergyReady = 0x11;       // byte: filled once since it was made
inline constexpr uint32_t kEnergyOwner = 0x18;       // the character again
inline constexpr uint32_t kEnergyMax = 0x20;
inline constexpr uint32_t kEnergyNow = 0x24;
inline constexpr uint32_t kEnergyDelay = 0x30;       // seconds until it recharges
inline constexpr uint32_t kEnergyDelaySet = 0x40;    // ... what a cost sets it to
inline constexpr uint32_t kEnergyDelayEmpty = 0x50;  // ... and running empty
inline constexpr uint32_t kEnergyRecovery = 0x58;    // this frame's recharge (only taken with the delay over)
inline constexpr uint32_t kEnergyAdded = 0x5C;       // this frame's gifts (always taken)
inline constexpr uint32_t kEnergyCost = 0x60;        // this frame's costs, summed: more than 0 is spent
inline constexpr uint32_t kEnergyRestored = 0x64;    // given back when an empty generator starts to recharge
inline constexpr uint32_t kEnergySpent = 0x68;       // byte: a cost was taken this frame, so the delay starts again
inline constexpr uint32_t kEnergyHold = 0x69;        // byte: the delay starts again without a cost
inline constexpr uint32_t kEnergyEmpty = 0x6A;       // byte: it ran empty, until it recharges
inline constexpr uint32_t kEnergyEndless = 0x70;     // bit 0: costs nothing
}  // namespace layout

// The module as read in one piece, and the player's two fields beside it.
struct EnergyState {
    uint8_t bytes[layout::kEnergySize] = {};
    float frameTime = 0;  // the probe's only
    bool costs = false;

    template <class T>
    T At(uint32_t off) const {
        T v;
        std::memcpy(&v, bytes + off, sizeof(T));
        return v;
    }
    float Max() const { return At<float>(layout::kEnergyMax); }
    float Now() const { return At<float>(layout::kEnergyNow); }
    float Delay() const { return At<float>(layout::kEnergyDelay); }
    float DelaySet() const { return At<float>(layout::kEnergyDelaySet); }
    float DelayEmpty() const { return At<float>(layout::kEnergyDelayEmpty); }
    float Recovery() const { return At<float>(layout::kEnergyRecovery); }
    float Added() const { return At<float>(layout::kEnergyAdded); }
    float Cost() const { return At<float>(layout::kEnergyCost); }
    bool Locked() const { return bytes[layout::kEnergyLocked] != 0; }
    bool Spent() const { return bytes[layout::kEnergySpent] != 0; }
    bool Hold() const { return bytes[layout::kEnergyHold] != 0; }
    bool Empty() const { return bytes[layout::kEnergyEmpty] != 0; }
    bool Endless() const { return (bytes[layout::kEnergyEndless] & 1) != 0; }

    // What the game's gauge shows (+0x88A2F0): this frame's changes are in it already.
    float Gauge() const {
        const float v = Now() + (Delay() <= 0 ? Recovery() : 0.0f) + Added() - Cost();
        return std::clamp(v, 0.0f, Max());
    }
    float Share() const { return Gauge() / Max(); }
    // What can still be spent this frame. Without the recharge: a frame with a cost gets none.
    float Left() const { return Now() + Added() - Cost(); }

    // The first thing that makes no sense, or null.
    const char* Nonsense(uint64_t owner) const {
        using namespace layout;
        if (At<uint64_t>(kEnergyOwner) != owner) return "its second owner field is not the player";
        for (uint32_t off : {kEnergyMax, kEnergyNow, kEnergyDelay, kEnergyDelaySet, kEnergyDelayEmpty, kEnergyRecovery, kEnergyAdded,
                             kEnergyCost, kEnergyRestored})
            if (!std::isfinite(At<float>(off))) return "one of its numbers is not a number";
        for (uint32_t off : {kEnergyLocked, kEnergyReady, kEnergySpent, kEnergyHold, kEnergyEmpty})
            if (bytes[off] > 1) return "one of its flags is not 0 or 1";
        if (!bytes[kEnergyReady]) return "the game has not filled it yet";
        const float most = Max();
        if (!(most >= 1.0f && most <= 1e6f)) return "its maximum is not between 1 and 1000000";
        if (!(Now() <= most * 1.001f && Now() >= -most)) return "the energy is outside its maximum";
        if (!(Delay() >= -1.0f && Delay() <= 60.0f)) return "its recharge delay is not between 0 and 60 s";
        if (!(DelaySet() >= 0 && DelaySet() <= 60.0f && DelayEmpty() >= 0 && DelayEmpty() <= 60.0f))
            return "its delays' lengths are not between 0 and 60 s";
        if (!(std::fabs(Cost()) <= most * 10 && std::fabs(Recovery()) <= most * 10 && std::fabs(Added()) <= most * 10))
            return "this frame's cost or recharge is many times its maximum";
        return nullptr;
    }
};

// The player's energy module: [player +0x320] +0x150, its vtable and its owner checked on every call.
class EnergyModule : public ObjectView {
public:
    using ObjectView::ObjectView;
    static EnergyModule Find(Memory& m, const AddressTable& t, uint64_t player, const char** why) {
        uint64_t table = 0, p = 0;
        const uint64_t vt = t.Get(Addr::EnergyModuleVtable);
        *why = "no player";
        if (!player || !vt || !m.HasVtable(player, t.Get(Addr::PlayerInsVtable))) return {};
        *why = "the player has no energy module";
        if (!m.Read(static_cast<uintptr_t>(player + layout::kPlayerModules), &table) || !PlausiblePointer(table) ||
            !m.Read(static_cast<uintptr_t>(table + layout::kModuleEnergy), &p) || !PlausiblePointer(p))
            return {};
        *why = "what is at the energy module's place is not one of this player's";
        EnergyModule e(&m, p, vt);
        e.owner_ = player;
        if (!e.Owned()) return {};
        *why = "";
        return e;
    }
    // Still that player's module.
    bool Owned() const {
        uint64_t o = 0;
        return owner_ && Get(layout::kModuleOwner, &o) && o == owner_;
    }
    // False with `why` when it cannot be read or a value makes no sense (`out` then holds what was read).
    bool Read(EnergyState* out, const char** why) const {
        *why = "the energy module is gone";
        uint8_t costs = 0;
        if (!Owned() || !GetBytes(0, out->bytes, sizeof(out->bytes)) ||
            !m_->Read(static_cast<uintptr_t>(owner_ + layout::kPlayerCosts), &costs) ||
            !m_->Read(static_cast<uintptr_t>(owner_ + layout::kPlayerFrameTime), &out->frameTime))
            return false;
        out->costs = costs != 0;
        const char* wrong = out->Nonsense(owner_);
        *why = wrong ? wrong : "";
        return !wrong;
    }

    // The one write: up to `want` more energy spent this frame, never more than is left. Returns what was taken; 0 with
    // `why` when nothing was. `after`: the module as it is with it.
    float Take(float want, EnergyState* after, const char** why) const {
        *why = "nothing was asked for";
        if (!(want > 0) || !std::isfinite(want)) return 0;
        for (int tries = 0; tries < 4; ++tries) {
            EnergyState s;
            if (!Read(&s, why)) return 0;
            *why = "the game refuses costs now";
            if (s.Locked() || s.Endless() || !s.costs) return 0;
            *why = "nothing is left";
            const float take = std::min(want, s.Left());
            if (!(take > 0)) return 0;
            const float cost = s.Cost(), sum = cost + take;
            *why = "too small to count";
            if (!(sum > cost)) return 0;
            // The byte first, as the game does: with the frame ending between the two, the byte alone does nothing.
            *why = "the bridge refused the write";
            const uint8_t one = 1;
            if (!Set(layout::kEnergySpent, one)) return 0;
            // Only over the very sum that was read: a cost of the game's in between, or its clearing, is never undone.
            uint32_t was = 0, now = 0, seen = 0;
            std::memcpy(&was, &cost, 4);
            std::memcpy(&now, &sum, 4);
            if (!m_->Swap32(static_cast<uintptr_t>(obj_ + layout::kEnergyCost), was, now, &seen)) return 0;
            if (seen == was) {
                std::memcpy(s.bytes + layout::kEnergyCost, &sum, 4);
                s.bytes[layout::kEnergySpent] = 1;
                *after = s;
                *why = "";
                return take;
            }
            *why = "the game was changing it at that moment";
        }
        return 0;
    }

private:
    uint64_t owner_ = 0;
};

}  // namespace rv::bridge
