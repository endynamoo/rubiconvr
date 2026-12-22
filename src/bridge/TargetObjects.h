#pragma once

// The game bridge's view of the characters near the player (docs/BLADE.md "The hits"): who is in the world, on whose side,
// where, how big, and how much AP is left. Read-only; the one thing that writes is bridge/TargetWrite.h. Read from the
// exe on disk (1.9.0.0); every character is checked before a field of it is believed: a class table in the exe's
// read-only data, a handle, a module table, the data module's own class, and that module and the physics module pointing
// back at the character. Pure: blade_sweep_selftest.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "bridge/Addresses.h"
#include "bridge/Memory.h"
#include "bridge/Objects.h"

namespace rv::bridge {

namespace layout {
// WorldChrMan's sets of characters: how many, and the table of them (0x18 bytes each, the set's pointer first).
inline constexpr uint32_t kWcmSetCount = 0xA558;
inline constexpr uint32_t kWcmSets = 0xA568;
inline constexpr uint32_t kSetEntrySize = 0x18;
// A set (its class' first functions, +0x919570 and +0x919560): how many places, and them (0x10 bytes each, the character first).
inline constexpr uint32_t kSetCount = 0x10;
inline constexpr uint32_t kSetPlaces = 0x18;
inline constexpr uint32_t kSetPlaceSize = 0x10;
inline constexpr int kMostSets = 256, kMostPlaces = 4096;
// A character.
inline constexpr uint32_t kChrHandle = 0x08;         // 8 bytes; the low half -1: none
inline constexpr uint32_t kChrEntry = 0x10;          // its place in its set
inline constexpr uint32_t kChrCtrl = 0x80;           // -> its control
inline constexpr uint32_t kChrTeam = 0xA0;           // byte: its side (the names at +0x4CB0C60)
// A side it has for a while instead: a list, looked through as +0x73E240 and +0x323BA50 do.
inline constexpr uint32_t kChrStates = 0x4100;       // -> the first
inline constexpr uint32_t kStateNext = 0x10, kStateLive = 0x18, kStateKind = 0x0C, kStateWhich = 0x08;
inline constexpr uint32_t kStateRows = 0x30, kStateRowCount = 0x38, kRowSide = 0x14;
inline constexpr uint32_t kKindSide = 0x24;
inline constexpr uint32_t kChrEffects = 0x308;       // -> its special effects (looked through as +0x967D20 does)
inline constexpr uint32_t kEffectsFirst = 0x08, kEffectsMask = 0x28;
inline constexpr uint32_t kEffectRow = 0x08, kEffectNext = 0x38, kEffectBits = 0x64, kRowState = 0x15E;
inline constexpr uint32_t kEffectAsleep = 0x800C0003;
inline constexpr uint16_t kEffectCannotDie = 0x8F;
inline constexpr uint32_t kChrLastAttacker = 0x310;  // the handle of who hit it last (the game's m_hLastAttacker)
inline constexpr uint32_t kChrModules = 0x320;
inline constexpr uint32_t kChrFlags = 0x364;         // eight bytes, to +0x36B
inline constexpr uint32_t kChrDying = 0x366;         // bit 0: it is to die (+0x739670 sets it, +0x746B30 carries it out)
inline constexpr uint32_t kEntryLoad = 0x08;         // byte: 4 when it is wholly loaded
inline constexpr uint32_t kEntryBits = 0x0A;         // byte: bit 0 away, bit 1 held
inline constexpr uint8_t kEntryLoaded = 4;
inline constexpr uint32_t kCtrlState = 0xC8;         // the control -> its state
inline constexpr uint32_t kStateNoDead = 0x20;       // bit 1: cannot die
inline constexpr uint32_t kStateNoKill = 0x28;       // bit 0: the kill is not carried out
// Its modules, each with its character at +0x08.
inline constexpr uint32_t kModuleData = 0x00;
inline constexpr uint32_t kModuleAction = 0x08;
inline constexpr uint32_t kModuleStagger = 0x40;
inline constexpr uint32_t kModulePhysics = 0x68;
inline constexpr uint32_t kModuleStand = 0x90;        // may be none; with a kind (+0x10, -1: none) it gets up again at 1 AP
inline constexpr uint32_t kStandKind = 0x10;
inline constexpr uint32_t kModuleChr = 0x08;
inline constexpr uint32_t kActionInvincible = 0x148;  // bits 0 and 1
// The data module (CSChrDataModule): the game's own debug lines "HP : [%d / %d]", "No Dead", "No Damage" name them.
inline constexpr uint32_t kDataAp = 0x278;
inline constexpr uint32_t kDataApMax = 0x27C;
inline constexpr uint32_t kDataLeast = 0x2C4;         // int: AP it cannot go under, with kDataHasLeast
inline constexpr uint32_t kDataLeastShare = 0x2C8;    // float, of the most: the same, with kDataHasLeastShare
inline constexpr uint32_t kDataFlags = 0x384;
inline constexpr uint8_t kDataCannotDie = 0x01, kDataNoLoss = 0x02, kDataHasLeast = 0x04, kDataHasLeastShare = 0x08, kDataNoDead = 0x10,
                         kDataNoDamage = 0x20;
// The stagger module: what is left before it breaks, and the most.
inline constexpr uint32_t kStaggerNow = 0x10;
inline constexpr uint32_t kStaggerMost = 0x14;
// The physics module (AC-PLACE-CAMRIG.md 2; BladeHits.cpp asserts they are body/CamRig.h's).
inline constexpr uint32_t kPhysicsPos = 0x60;
inline constexpr uint32_t kPhysicsState = 0x310;
inline constexpr uint32_t kPhysicsStateMatch = 0x6EC;
inline constexpr uint32_t kPhysicsLift = 0x6F0;
// The capsule it walks with, on its place: +0x8D03D0 sets the two, and keeps the height at twice the radius or more.
inline constexpr uint32_t kPhysicsHeight = 0x56C;
inline constexpr uint32_t kPhysicsRadius = 0x570;
// Sides: 34 by 34 pointers to one of three rules (no hit, a friend, an enemy), the attacker's side first.
inline constexpr int kTeams = 0x22;
inline constexpr int kTeamHost = 1, kTeamSupport = 3, kTeamEnemy = 5;
}  // namespace layout

inline constexpr int kMostAp = 100000000;  // more is not AP

// Which sides are enemies, by the game's own table.
class Teams {
public:
    Teams(Memory& m, const AddressTable& t) : m_(&m), at_(t.Get(Addr::TeamTable)) {
        uint64_t friends = 0, none = 0, enemy = 0;
        // The table must tell the player's own side, an ally's and an enemy's apart as it does in 1.9.0.0.
        ok_ = at_ && Rule(layout::kTeamHost, layout::kTeamEnemy, &enemy) && Rule(layout::kTeamHost, layout::kTeamSupport, &friends) &&
              Rule(0, 0, &none) && PlausiblePointer(enemy) && enemy != friends && enemy != none && friends != none;
        enemy_ = ok_ ? enemy : 0;
    }
    bool ok() const { return ok_; }
    bool Hostile(uint8_t from, uint8_t to) const {
        uint64_t r = 0;
        return ok_ && Rule(from, to, &r) && r == enemy_;
    }

private:
    bool Rule(int from, int to, uint64_t* r) const {
        return from >= 0 && from < layout::kTeams && to >= 0 && to < layout::kTeams &&
               m_->Read(at_ + static_cast<uintptr_t>(from * layout::kTeams + to) * 8, r);
    }
    Memory* m_;
    uintptr_t at_;
    uint64_t enemy_ = 0;
    bool ok_ = false;
};

// One character as it is now.
struct Target {
    uint64_t chr = 0, handle = 0, data = 0, physics = 0, stagger = 0;
    uint32_t classRva = 0;       // its class table
    uint8_t team = 0;
    int32_t ap = 0, apMost = 0;
    int32_t apLeast = 0;         // the game lets it go no lower (0: it may die)
    bool loaded = false;         // wholly there
    bool dead = false;           // no AP, or dying already
    bool noDamage = false;       // nothing hurts it now
    bool noDeath = false;        // it stays at 1
    float staggerNow = -1, staggerMost = -1;  // -1: not read
    float pos[3] = {};
    float radius = 0, height = 0;  // the capsule it stands in; 0: not read
};

enum class TargetNo : uint8_t { None, NotAnObject, NoHandle, NoModules, NoData, NotItsData, NoPhysics, NotAPlace, NotAp, Unreadable };
inline const char* TargetNoText(TargetNo n) {
    switch (n) {
        case TargetNo::None: return "ok";
        case TargetNo::NotAnObject: return "no object of the game's";
        case TargetNo::NoHandle: return "no handle";
        case TargetNo::NoModules: return "no modules";
        case TargetNo::NoData: return "no data module";
        case TargetNo::NotItsData: return "the data module is another's";
        case TargetNo::NoPhysics: return "no physics module of its own";
        case TargetNo::NotAPlace: return "its place is no place";
        case TargetNo::NotAp: return "its AP is no AP";
        case TargetNo::Unreadable: return "unreadable";
    }
    return "?";
}

namespace detail {
template <class T>
bool At(Memory& m, uint64_t object, uint32_t off, T* out) {
    return m.Read(static_cast<uintptr_t>(object + off), out);
}
inline bool PointerAt(Memory& m, uint64_t object, uint32_t off, uint64_t* out) { return At(m, object, off, out) && PlausiblePointer(*out); }
// A module that points back at its character.
inline bool ModuleOf(Memory& m, uint64_t table, uint32_t slot, uint64_t chr, uint64_t* out) {
    uint64_t owner = 0;
    return PointerAt(m, table, slot, out) && At(m, *out, layout::kModuleChr, &owner) && owner == chr;
}
// An object whose class table is in the exe's read-only data.
inline bool ClassOf(Memory& m, uint64_t object, uint32_t* rva) {
    uint64_t vt = 0;
    if (!PlausiblePointer(object) || !At(m, object, 0, &vt) || (vt & 7)) return false;
    const Section* s = m.Image().At(static_cast<uintptr_t>(vt));
    if (!s || (s->flags & (kSecCode | kSecWrite))) return false;
    if (rva) *rva = static_cast<uint32_t>(vt - m.Image().base);
    return true;
}
}  // namespace detail

// Where a character stands now: the physics module's place, and the height the game adds in one state.
inline bool ReadPlace(Memory& m, uint64_t physics, uint64_t chr, float out[3]) {
    uint64_t owner = 0;
    float p[3];
    if (!detail::At(m, physics, layout::kModuleChr, &owner) || owner != chr ||
        !m.ReadBytes(static_cast<uintptr_t>(physics + layout::kPhysicsPos), p, sizeof(p)))
        return false;
    uint32_t state = 0, match = 1;
    float lift = 0;
    if (detail::At(m, physics, layout::kPhysicsState, &state) && detail::At(m, physics, layout::kPhysicsStateMatch, &match) && state == match &&
        detail::At(m, physics, layout::kPhysicsLift, &lift) && std::isfinite(lift))
        p[1] += lift;
    for (float f : p)
        if (!std::isfinite(f) || std::fabs(f) > 1e5f) return false;
    std::memcpy(out, p, sizeof(p));
    return true;
}

// The side a character is on now: another for a while, or its own. False when that cannot be told.
inline bool SideNow(Memory& m, uint64_t chr, uint8_t* side) {
    using namespace layout;
    uint64_t s = 0;
    if (!detail::At(m, chr, kChrTeam, side) || !detail::At(m, chr, kChrStates, &s)) return false;
    for (int i = 0; s; ++i) {
        uint8_t live = 0;
        uint32_t kind = 0, which = 0, value = 0;
        uint64_t rows = 0, row = 0, count = 0;
        if (i >= 256 || !PlausiblePointer(s) || !detail::At(m, s, kStateLive, &live) || !detail::At(m, s, kStateKind, &kind) ||
            !detail::At(m, s, kStateWhich, &which))
            return false;
        if (live && kind == kKindSide && !which) {
            if (!detail::At(m, s, kStateRowCount, &count)) return false;
            if (count && (!detail::PointerAt(m, s, kStateRows, &rows) || !detail::PointerAt(m, rows, 0, &row) || !detail::At(m, row, kRowSide, &value)))
                return false;
            *side = static_cast<uint8_t>(value);
            return true;
        }
        if (!detail::At(m, s, kStateNext, &s)) return false;
    }
    return true;
}

// Whether a special effect that gives `state` is on it. What cannot be read counts as "yes".
inline bool HasEffect(Memory& m, uint64_t chr, uint16_t state) {
    using namespace layout;
    uint64_t effects = 0, mask = 0, e = 0;
    if (!detail::PointerAt(m, chr, kChrEffects, &effects) || !detail::At(m, effects, kEffectsMask, &mask)) return true;
    if (!(mask & (0xFull << ((state % 15 + (state ? 1 : 0)) * 4)))) return false;
    if (!detail::At(m, effects, kEffectsFirst, &e)) return true;
    for (int i = 0; e; ++i) {
        uint32_t bits = 0;
        uint16_t gives = 0;
        uint64_t row = 0;
        if (i >= 512 || !PlausiblePointer(e) || !detail::At(m, e, kEffectBits, &bits)) return true;
        if (!(bits & kEffectAsleep)) {
            if (!detail::PointerAt(m, e, kEffectRow, &row) || !detail::At(m, row, kRowState, &gives)) return true;
            if (gives == state) return true;
        }
        if (!detail::At(m, e, kEffectNext, &e)) return true;
    }
    return false;
}

// Everything about one character, each step checked. The answer is why not, None when it is whole.
inline TargetNo ReadTarget(Memory& m, const AddressTable& t, uint64_t chr, Target* out) {
    using namespace layout;
    using detail::At;
    Target g;
    g.chr = chr;
    if (!detail::ClassOf(m, chr, &g.classRva)) return TargetNo::NotAnObject;
    if (!At(m, chr, kChrHandle, &g.handle) || !g.handle || static_cast<uint32_t>(g.handle) == 0xFFFFFFFFu) return TargetNo::NoHandle;
    uint64_t table = 0;
    if (!detail::PointerAt(m, chr, kChrModules, &table)) return TargetNo::NoModules;
    if (!detail::PointerAt(m, table, kModuleData, &g.data) || !m.HasVtable(g.data, t.Get(Addr::ChrDataVtable))) return TargetNo::NoData;
    uint64_t owner = 0;
    if (!At(m, g.data, kModuleChr, &owner) || owner != chr) return TargetNo::NotItsData;
    if (!detail::ModuleOf(m, table, kModulePhysics, chr, &g.physics)) return TargetNo::NoPhysics;
    if (!ReadPlace(m, g.physics, chr, g.pos)) return TargetNo::NotAPlace;

    uint8_t flags[8] = {}, data = 0, load = 0, bits = 0;
    int32_t least = 0;
    float share = 0;
    if (!SideNow(m, chr, &g.team) || !m.ReadBytes(static_cast<uintptr_t>(chr + kChrFlags), flags, sizeof(flags)) ||
        !At(m, g.data, kDataAp, &g.ap) || !At(m, g.data, kDataApMax, &g.apMost) || !At(m, g.data, kDataFlags, &data) ||
        !At(m, g.data, kDataLeast, &least) || !At(m, g.data, kDataLeastShare, &share))
        return TargetNo::Unreadable;
    if (g.apMost <= 0 || g.apMost > kMostAp || g.ap > g.apMost || g.ap < -kMostAp) return TargetNo::NotAp;

    // What the game asks before it lets a character be hurt (+0x740CF0, +0x82A250) or die (+0x82A290, +0x739670). What
    // cannot be read counts as "no".
    uint64_t entry = 0, ctrl = 0, state = 0, action = 0, invincible = 3;
    uint32_t noDead = 2, noKill = 1;
    if (detail::PointerAt(m, chr, kChrEntry, &entry) && At(m, entry, kEntryLoad, &load) && At(m, entry, kEntryBits, &bits))
        g.loaded = load == kEntryLoaded && !(bits & 1);
    if (detail::PointerAt(m, chr, kChrCtrl, &ctrl) && detail::PointerAt(m, ctrl, kCtrlState, &state)) {
        At(m, state, kStateNoDead, &noDead);
        At(m, state, kStateNoKill, &noKill);
    }
    if (detail::ModuleOf(m, table, kModuleAction, chr, &action)) At(m, action, kActionInvincible, &invincible);
    g.dead = g.ap <= 0 || (flags[2] & 1);
    g.noDamage = (data & (kDataNoLoss | kDataNoDamage)) || (flags[1] & 0x20) || (flags[3] & 4) || (flags[6] & 0x10) || (invincible & 3) ||
                 ((bits & 2) && !(noKill & 1));
    g.noDeath = (data & (kDataCannotDie | kDataNoDead)) || (noDead & 2) || (noKill & 1);
    uint64_t stand = 0;
    int32_t kind = 0;
    if (!At(m, table, kModuleStand, &stand) || (stand && (!PlausiblePointer(stand) || !At(m, stand, kStandKind, &kind) || kind != -1)))
        g.noDeath = true;
    if (!g.noDeath && HasEffect(m, chr, kEffectCannotDie)) g.noDeath = true;
    // A size that is none leaves the words' own.
    float height = 0, radius = 0;
    if (At(m, g.physics, kPhysicsHeight, &height) && At(m, g.physics, kPhysicsRadius, &radius) && radius >= 0.1f && radius <= 200 &&
        height >= 0.1f && height <= 1000) {
        g.radius = radius;
        g.height = height;
    }
    // The floors, as SetHp (+0x82C6A0) works them out; the second one wins.
    auto floorAt = [&](int32_t v) { return v < 0 ? 0 : v > g.ap ? g.ap : v; };
    if (data & kDataHasLeast) g.apLeast = floorAt(least);
    if (data & kDataHasLeastShare) {
        const float v = static_cast<float>(g.apMost) * share;
        g.apLeast = std::isfinite(v) && std::fabs(v) < 2e9f ? floorAt(static_cast<int32_t>(v)) : g.ap;
    }
    if (detail::ModuleOf(m, table, kModuleStagger, chr, &g.stagger)) {
        float now = 0, most = 0;
        if (At(m, g.stagger, kStaggerNow, &now) && At(m, g.stagger, kStaggerMost, &most) && std::isfinite(now) && std::isfinite(most)) {
            g.staggerNow = now;
            g.staggerMost = most;
        }
    } else {
        g.stagger = 0;
    }
    *out = g;
    return TargetNo::None;
}

// Is it still the same one, alive? Four small reads, for whoever has it from ReadTarget and looks many times a second.
inline bool StillUp(Memory& m, const Target& g) {
    using namespace layout;
    uint64_t handle = 0, owner = 0;
    int32_t ap = 0;
    uint8_t dying = 1;
    return g.chr && g.data && detail::At(m, g.chr, kChrHandle, &handle) && handle == g.handle && detail::At(m, g.data, kModuleChr, &owner) &&
           owner == g.chr && detail::At(m, g.data, kDataAp, &ap) && ap > 0 && detail::At(m, g.chr, kChrDying, &dying) && !(dying & 1);
}

// Every character in the world, by the game's own sets. How many were put in `out`; -1 when the sets are not found.
struct RosterCount {
    int sets = 0, places = 0;
    bool cut = false;  // there were more than fit
};
inline int ListCharacters(Memory& m, const AddressTable& t, uint64_t* out, int most, RosterCount* count = nullptr) {
    using namespace layout;
    RosterCount c;
    uint64_t wcm = 0, table = 0;
    int32_t sets = 0;
    const uintptr_t slot = t.Get(Addr::WorldChrMan);
    if (!slot || !m.Read(slot, &wcm) || !m.HasVtable(wcm, t.Get(Addr::WorldChrManVtable)) || !detail::At(m, wcm, kWcmSetCount, &sets) ||
        sets < 0 || sets > kMostSets || !detail::PointerAt(m, wcm, kWcmSets, &table))
        return -1;
    int n = 0;
    for (int s = 0; s < sets; ++s) {
        uint64_t set = 0, places = 0;
        int32_t held = 0;
        if (!detail::PointerAt(m, table, static_cast<uint32_t>(s) * kSetEntrySize, &set) || !detail::ClassOf(m, set, nullptr) ||
            !detail::At(m, set, kSetCount, &held) || held <= 0 || held > kMostPlaces || !detail::PointerAt(m, set, kSetPlaces, &places))
            continue;
        ++c.sets;
        for (int i = 0; i < held;) {
            uint64_t part[64 * 2];
            const int now = held - i < 64 ? held - i : 64;
            if (!m.ReadBytes(static_cast<uintptr_t>(places + static_cast<uint64_t>(i) * kSetPlaceSize), part,
                             static_cast<size_t>(now) * kSetPlaceSize))
                break;
            for (int k = 0; k < now; ++k) {
                const uint64_t chr = part[k * 2];
                if (!PlausiblePointer(chr)) continue;
                ++c.places;
                if (n < most) out[n++] = chr;
                else c.cut = true;
            }
            i += now;
        }
    }
    if (count) *count = c;
    return n;
}

}  // namespace rv::bridge
