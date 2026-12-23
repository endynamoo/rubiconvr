#pragma once

// The game bridge's view of the game's effects (docs/SWORD-SLASH.md "The effects", all [static] from the plain first
// .text of 1.9.0.0 until the probe has seen them): every effect alive is an SfxIns in one list of the effect manager.
//
//   [SfxManager] -> +0x30 the list's head node, +0x38 how many; a node: +0 next, +8 before, +0x10 the SfxIns
//   an SfxIns    +0x08 references, +0x10 state, +0x38 its owner's 0x20 bytes, +0x70 the effect's id, +0x78 its notifier
//   the notifier the location it asks for its matrix, by a node: +0x78 itself, +0x80 the parent's node; +0x98 the SfxIns
//   a location   +0x18 the node its children point at, +0x78 and +0x80 its own parent, as above; a plain one keeps a
//                4x4 matrix at +0xA0: rows X, Y, Z, place
//
// Effects are born and freed all the time, on the game's threads. So every step is checked by what points back: a node's
// next names it as the one before, the notifier names its SfxIns, a parent's node lies in the parent. What does not hold is
// not followed. Only one thing can be written: the matrix of a plain location that a playing effect asks, checked again right
// before the write. sword_effect_selftest walks it on a fake memory; WriteMatrix is not called by anything yet.

#include <cstdint>
#include <cstring>

#include "bridge/Addresses.h"
#include "bridge/Memory.h"
#include "bridge/Objects.h"

namespace rv::bridge::sfx {

namespace at {
inline constexpr uint32_t kListHead = 0x30, kListCount = 0x38;
inline constexpr uint32_t kLooseHead[2] = {0x48, 0x60}, kLooseCount[2] = {0x50, 0x68};  // the two lists of ForEachLoose
inline constexpr uint32_t kLooseLibrary = 0x18;  // in their node: the handle's (at +0x10) library instance
inline constexpr uint32_t kNodeNext = 0x00, kNodeBefore = 0x08, kNodeSfx = 0x10;
inline constexpr uint32_t kRefs = 0x08, kState = 0x10, kFlags = 0x14, kOwner = 0x38, kId = 0x70, kNotifier = 0x78, kOwnLocation = 0x80;
inline constexpr uint32_t kHandle = 0x90, kLibrary = 0x98, kBlock = 0xC0;  // the effect library's part, and the numbers it is given
inline constexpr uint32_t kSfxBytes = 0x90, kBlockBytes = 0x2B0;
inline constexpr uint32_t kTraceCount = 0x370, kTraceRows = 0x378;         // a trace's places: count, and 3x4 matrices
inline constexpr uint32_t kChildren = 0x18, kParent = 0x78, kNotified = 0x98;
inline constexpr uint32_t kMatrix = 0xA0;
inline constexpr uint32_t kPointA = 0x98, kPointB = 0x9C;                  // a dummy point's location: its number
// The character: whose effect it is.
inline constexpr uint32_t kChrControl = 0x58, kControlOwner = 0x18, kOwnerBytes = 0x250;
inline constexpr uint32_t kChrModel = 0x80, kModelLocation = 0x540;
}  // namespace at

inline constexpr int kMostSfx = 4096;
inline constexpr int kMostSteps = 8;  // from an effect up to its root
inline constexpr int kPlaying = 1, kEnding = 2;

enum class Class : uint8_t { Other, Single, Trace };

struct Owner {
    uint8_t b[0x20] = {};
    bool Same(const Owner& o) const { return std::memcmp(b, o.b, sizeof(b)) == 0; }
    bool Any() const {
        for (uint8_t v : b)
            if (v) return true;
        return false;
    }
};

// Who the player is, for the effects: read once a look.
struct Player {
    bool ok = false;
    Owner owner;
    uint64_t root = 0;  // the location everything on the AC hangs on
};
inline Player ReadPlayer(Memory& m, uint64_t player) {
    Player p;
    uint64_t control = 0, owner = 0, model = 0;
    if (!PlausiblePointer(player)) return p;
    if (m.Read(static_cast<uintptr_t>(player + at::kChrControl), &control) && PlausiblePointer(control) &&
        m.Read(static_cast<uintptr_t>(control + at::kControlOwner), &owner) && PlausiblePointer(owner))
        p.ok = m.ReadBytes(static_cast<uintptr_t>(owner + at::kOwnerBytes), p.owner.b, sizeof(p.owner.b));
    if (m.Read(static_cast<uintptr_t>(player + at::kChrModel), &model) && PlausiblePointer(model)) {
        uint64_t root = 0;
        if (m.Read(static_cast<uintptr_t>(model + at::kModelLocation), &root) && PlausiblePointer(root)) p.root = root;
    }
    return p;
}

struct Step {
    uint64_t location = 0;
    uint32_t vtable = 0;  // RVA
    int point = -1;       // its two numbers at +0x98: a dummy point's, for the log
    int pointB = -1;
};

struct Sfx {
    uint64_t address = 0;
    Class kind = Class::Other;
    uint32_t vtable = 0;  // RVA
    int refs = 0, state = 0, id = 0;
    uint32_t flags = 0;
    Owner owner;
    uint64_t notifier = 0, ownLocation = 0, library = 0;
    Step step[kMostSteps];  // from the location it asks, up
    int steps = 0;
    bool whole = false;     // the way up ended at a location without a parent
    uint64_t matrixAt = 0;  // the location it asks keeps a plain matrix; 0: it works one out itself
};

// The list as it is now: calls f(node, sfx) for each. False: it broke off (the game changed it under us, or it is not
// what we take it for).
template <class F>
bool ForEach(Memory& m, const AddressTable& t, F&& f, int* count = nullptr) {
    const uintptr_t slot = t.Get(Addr::SfxManager);
    uint64_t manager = 0, head = 0, size = 0;
    if (count) *count = 0;
    if (!slot || !m.Read(slot, &manager) || !PlausiblePointer(manager)) return false;
    if (!m.Read(static_cast<uintptr_t>(manager + at::kListHead), &head) || !PlausiblePointer(head)) return false;
    if (!m.Read(static_cast<uintptr_t>(manager + at::kListCount), &size) || size > kMostSfx) return false;
    if (count) *count = static_cast<int>(size);
    uint64_t before = head, node = 0;
    if (!m.Read(static_cast<uintptr_t>(head + at::kNodeNext), &node)) return false;
    for (uint64_t i = 0; node != head; ++i) {
        if (i > size + 16 || !PlausiblePointer(node)) return false;
        uint64_t n[3];
        if (!m.ReadBytes(static_cast<uintptr_t>(node), n, sizeof(n)) || n[1] != before) return false;
        if (PlausiblePointer(n[2])) f(node, n[2]);
        before = node;
        node = n[0];
    }
    return true;
}

// The effects the game starts and forgets: two more lists of the manager, whose nodes hold only the handle itself, no SfxIns. Calls
// f(list, node, the library's instance; 0 when that has ended). False: a list broke off.
template <class F>
bool ForEachLoose(Memory& m, const AddressTable& t, F&& f) {
    const uintptr_t slot = t.Get(Addr::SfxManager);
    uint64_t manager = 0;
    if (!slot || !m.Read(slot, &manager) || !PlausiblePointer(manager)) return false;
    bool whole = true;
    for (int l = 0; l < 2; ++l) {
        uint64_t head = 0, size = 0, node = 0;
        if (!m.Read(static_cast<uintptr_t>(manager + at::kLooseHead[l]), &head) || !PlausiblePointer(head) ||
            !m.Read(static_cast<uintptr_t>(manager + at::kLooseCount[l]), &size) || size > kMostSfx || !m.Read(static_cast<uintptr_t>(head), &node)) {
            whole = false;
            continue;
        }
        uint64_t before = head;
        for (uint64_t i = 0; node != head; ++i) {
            uint64_t n[4];
            if (i > size + 16 || !PlausiblePointer(node) || !m.ReadBytes(static_cast<uintptr_t>(node), n, sizeof(n)) || n[1] != before) {
                whole = false;
                break;
            }
            f(l, node, PlausiblePointer(n[3]) ? n[3] : 0);
            before = node;
            node = n[0];
        }
    }
    return whole;
}

namespace detail {
template <class T>
T From(const uint8_t* p, uint32_t off) {
    T v;
    std::memcpy(&v, p + off, sizeof(T));
    return v;
}
// The vtable's RVA, 0 when it is not one of the exe's read-only data.
inline uint32_t VtableOf(Memory& m, uint64_t object) {
    uint64_t v = 0;
    if (!PlausiblePointer(object) || !m.Read(static_cast<uintptr_t>(object), &v)) return 0;
    const Section* s = m.Image().At(static_cast<uintptr_t>(v));
    return s && !(s->flags & (kSecCode | kSecWrite)) ? static_cast<uint32_t>(v - m.Image().base) : 0;
}
// The parent of a location (or of a notifier). 0: none. `bad`: what is there is not a parent.
inline uint64_t ParentOf(Memory& m, uint64_t location, bool* bad) {
    uint64_t n[2] = {};
    *bad = true;
    if (!m.ReadBytes(static_cast<uintptr_t>(location + at::kParent), n, sizeof(n))) return 0;
    if (n[0] != location) return 0;  // its own node names it
    *bad = false;
    if (!n[1]) return 0;
    uint64_t parent = 0;
    *bad = true;
    if (!PlausiblePointer(n[1]) || !m.Read(static_cast<uintptr_t>(n[1]), &parent) || parent + at::kChildren != n[1]) return 0;
    *bad = false;
    return parent;
}
inline bool PlainMatrix(const AddressTable& t, uint32_t vtableRva) {
    if (!vtableRva) return false;
    const uintptr_t v = t.base + vtableRva;
    return v == t.Get(Addr::LocMatrixVtable) || v == t.Get(Addr::LocChrMatrixVtable);
}
}  // namespace detail

// One effect. False: what is there is none, or is being made or freed.
inline bool Read(Memory& m, const AddressTable& t, uint64_t address, Sfx* out) {
    using detail::From;
    Sfx s;
    uint8_t b[at::kSfxBytes + 0x10];
    s.address = address;
    s.vtable = detail::VtableOf(m, address);
    if (!s.vtable || !m.ReadBytes(static_cast<uintptr_t>(address), b, sizeof(b))) return false;
    const uintptr_t v = t.base + s.vtable;
    s.kind = v == t.Get(Addr::SfxSingleVtable) ? Class::Single : v == t.Get(Addr::SfxTraceVtable) ? Class::Trace : Class::Other;
    s.refs = From<int>(b, at::kRefs);
    s.state = From<int>(b, at::kState);
    s.flags = From<uint32_t>(b, at::kFlags);
    s.id = From<int>(b, at::kId);
    std::memcpy(s.owner.b, b + at::kOwner, sizeof(s.owner.b));
    s.notifier = From<uint64_t>(b, at::kNotifier);
    s.ownLocation = From<uint64_t>(b, at::kOwnLocation);
    s.library = From<uint64_t>(b, at::kLibrary);
    if (s.refs <= 0 || s.refs > 1000 || s.state < 0 || s.state > 3) return false;
    uint64_t back = 0;
    if (!PlausiblePointer(s.notifier) || !m.Read(static_cast<uintptr_t>(s.notifier + at::kNotified), &back) || back != address) return false;
    uint64_t from = s.notifier;
    for (; s.steps < kMostSteps; ++s.steps) {
        bool bad = false;
        const uint64_t up = detail::ParentOf(m, from, &bad);
        if (!up) {
            s.whole = !bad && s.steps > 0;
            break;
        }
        Step& e = s.step[s.steps];
        e.location = up;
        e.vtable = detail::VtableOf(m, up);
        if (!e.vtable) break;
        int points[2];
        if (m.ReadBytes(static_cast<uintptr_t>(up + at::kPointA), points, sizeof(points))) {
            e.point = points[0];
            e.pointB = points[1];
        }
        from = up;
    }
    if (s.steps > 0 && detail::PlainMatrix(t, s.step[0].vtable)) s.matrixAt = s.step[0].location;
    *out = s;
    return true;
}

// Whose it is. By the way up: it ends in the AC's own location. By the owner's bytes: they are the player's, and say
// something at all (whether an enemy's can be the same is for the probe to show).
inline bool HangsOn(const Sfx& s, const Player& p) {
    for (int i = 0; p.root && i < s.steps; ++i)
        if (s.step[i].location == p.root) return true;
    return false;
}
inline bool OwnedBy(const Sfx& s, const Player& p) { return p.ok && p.owner.Any() && s.owner.Same(p.owner); }

inline bool ReadMatrix(Memory& m, const Sfx& s, float out[16]) {
    return s.matrixAt && m.ReadBytes(static_cast<uintptr_t>(s.matrixAt + at::kMatrix), out, 64);
}

enum class No : uint8_t { None, Gone, Ending, NoMatrix, NotThePlayers, NoPlace, Refused };
inline const char* NoText(No n) {
    switch (n) {
        case No::None: return "written";
        case No::Gone: return "it is gone, or something else is there";
        case No::Ending: return "it is not playing (any more)";
        case No::NoMatrix: return "it has no matrix of its own: it is worked out from a point of the AC";
        case No::NotThePlayers: return "it is not the player's";
        case No::NoPlace: return "what is there is no effect's matrix";
        case No::Refused: return "the bridge refused the write";
    }
    return "?";
}

// The one write: the matrix of the plain location this effect asks. Everything is read again first: the effect, its way
// up, whose it is, and what is there now. `plausible`: the caller's look at both matrices.
template <class P>
No WriteMatrix(Memory& m, const AddressTable& t, uint64_t address, int id, const Player& player, const float now[16], P&& plausible) {
    Sfx s;
    if (!Read(m, t, address, &s) || s.id != id) return No::Gone;
    if (s.state >= kEnding || (s.flags & 3)) return No::Ending;
    if (!HangsOn(s, player) && !OwnedBy(s, player)) return No::NotThePlayers;
    if (!s.matrixAt) return No::NoMatrix;
    float is[16];
    if (!ReadMatrix(m, s, is) || !plausible(is) || !plausible(now)) return No::NoPlace;
    if (!m.HasVtable(s.matrixAt, t.base + s.step[0].vtable)) return No::Gone;
    return m.WriteBytes(static_cast<uintptr_t>(s.matrixAt + at::kMatrix), now, 64) ? No::None : No::Refused;
}

// The classes' own names, for the log (1.9.0.0; the exe's own names, found by their name functions).
inline const char* LocationName(uint32_t vtableRva) {
    struct Named {
        uint32_t rva;
        const char* name;
    };
    static constexpr Named kNames[] = {
        {0x3A78D00, "a plain matrix"},       {0x382D908, "a matrix of the character's"}, {0x3A78940, "a row of matrices"},
        {0x3A78B68, "Mtx44Chr"},             {0x3A7AF58, "DmypolyId"},                   {0x3A79B80, "ChrAsmDmypolyId"},
        {0x3A79A48, "ChrAsmDmypolyIdJiggler"}, {0x3A79C88, "ChrAsmMdlDmypolyProxy"},     {0x3A79F90, "ChrAsmMdlObjDmyPolyMapper"},
        {0x3A7A0E8, "ChrAsmMdlObjMapper"},   {0x3A7A3A0, "ChrEquipMdlObjDmyPolyMapper"}, {0x3A7A830, "DmypolyCenter"},
        {0x3A7AD90, "DmypolyToDmypoly"},     {0x3A7AE20, "DmypolyToDmypoly_forParts"},   {0x3A7B2F8, "ExternalParticle"},
        {0x3A7BDD0, "MdlDmypoly"},           {0x3A7BE78, "MdlDmypolyImpl"},              {0x3A7BF28, "MdlDmypolyWraper"},
        {0x3A7BA58, "HkaPoseImporter"},      {0x3A7BB50, "JigglerExt"},                  {0x3A7C348, "ModelSpaceToWorldSpace"},
        {0x3A7C500, "MsbPartsPose"},         {0x3A7C600, "Offset"},                      {0x3A7C7D0, "ProcessingDmypoly"},
        {0x3A7CC90, "SfxSlot"},              {0x3A7CE30, "SfxSlotMoveTurnDir"},          {0x3A79248, "BoosterSlotMoveTurnDir"},
        {0x3A7D868, "a pose"},               {0x382F1E0, "the trace's two points"},      {0x382F240, "the trace's two points, stopped by walls"},
        {0x3A7B6B0, "GrabAttach"},           {0x3A79968, "ExternalRigidArray"},          {0x3A7B420, "ExternalRigidArray"},
    };
    for (const Named& n : kNames)
        if (n.rva == vtableRva) return n.name;
    return nullptr;
}

}  // namespace rv::bridge::sfx
