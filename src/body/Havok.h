#pragma once

// M3, the AC's eyes (docs/AC-EYES.md): reading the game's objects that name themselves, through the
// bridge's guarded memory (bridge/Memory.h), data only:
// - Havok's hkaSkeleton (vtable from RTTI, docs/VRIK-BODIES.md 2.2): its parent indices, its bones'
//   names and its reference pose. The field layout is Havok's public one for 64-bit builds (after the
//   vtable and the reference count: m_name, then hkArrays of parent indices, bones {name, lock} and
//   reference hkQsTransforms; an hkArray is {data pointer, int32 size, int32 capacity and flags}). The
//   parser does not trust the offset: it tries the arrays at +0x10, +0x18 and +0x20 and takes the one
//   where the parents and the bones have the same count and the parents form a tree.
// - MSVC's RTTI behind a vtable (the complete object locator at vtable - 8, its type descriptor's
//   mangled name ".?AVName@Space@@"): the class of any object the probe walks through.
// - The debug name FromSoftware's pose objects carry at +0x48 (VRIK-BODIES.md 2.2 [guess]: a pointer
//   to UTF-16 text, or the text itself).
// Pure (no Windows code): body_find_selftest, over the bridge's fake memory.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "body/BodyPose.h"
#include "bridge/Memory.h"

namespace rv::body {

using bridge::Memory;
using bridge::PlausiblePointer;

// ---- Text --------------------------------------------------------------------------------------------

// A NUL-terminated ASCII string at `a`, read in small pieces (it may end near the end of a page).
// False when unreadable, empty, longer than `most`, or not printable.
inline bool ReadCString(Memory& m, uint64_t a, std::string* out, size_t most = 96) {
    out->clear();
    if (a < 0x10000ull || a >= 0x00007FFFFFFF0000ull) return false;
    char chunk[16];
    while (out->size() < most) {
        if (!m.ReadBytes(static_cast<uintptr_t>(a + out->size()), chunk, sizeof(chunk))) {
            // The last bytes of a page: one at a time.
            char c = 0;
            if (!m.Read(static_cast<uintptr_t>(a + out->size()), &c)) return false;
            if (c == '\0') return !out->empty();
            if (c < 0x20 || c > 0x7E) return false;
            out->push_back(c);
            continue;
        }
        for (char c : chunk) {
            if (c == '\0') return !out->empty();
            if (c < 0x20 || c > 0x7E) return false;
            out->push_back(c);
            if (out->size() >= most) return false;
        }
    }
    return false;
}

// UTF-16 text of plain ASCII characters (at least 4), NUL-terminated within `most` characters.
inline bool ReadUtf16Ascii(Memory& m, uint64_t a, std::string* out, size_t most = 96) {
    out->clear();
    uint16_t chunk[8];
    while (out->size() < most) {
        if (!m.ReadBytes(static_cast<uintptr_t>(a + out->size() * 2), chunk, sizeof(chunk))) return false;
        for (uint16_t c : chunk) {
            if (c == 0) return out->size() >= 4;
            if (c < 0x20 || c > 0x7E) return false;
            out->push_back(static_cast<char>(c));
            if (out->size() >= most) return false;
        }
    }
    return false;
}

// The debug name at object + 0x48: a pointer to UTF-16 text, or the text itself. "" when neither.
inline std::string DebugName(Memory& m, uint64_t obj) {
    std::string s;
    uint64_t p = 0;
    if (m.Read(static_cast<uintptr_t>(obj + 0x48), &p) && PlausiblePointer(p) && ReadUtf16Ascii(m, p, &s)) return s;
    if (ReadUtf16Ascii(m, obj + 0x48, &s)) return s;
    return {};
}

// ---- RTTI ----------------------------------------------------------------------------------------------

// ".?AVFoo@Bar@CS@@" -> "CS::Bar::Foo" (classes and structs; templates are left as they are).
inline std::string Demangle(const std::string& mangled) {
    if (mangled.size() < 6 || (mangled.compare(0, 4, ".?AV") != 0 && mangled.compare(0, 4, ".?AU") != 0)) return mangled;
    std::string body = mangled.substr(4);
    if (body.size() >= 2 && body.compare(body.size() - 2, 2, "@@") == 0) body.resize(body.size() - 2);
    if (body.find('?') != std::string::npos || body.find('$') != std::string::npos) return mangled;
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= body.size()) {
        const size_t at = body.find('@', start);
        parts.push_back(body.substr(start, at == std::string::npos ? std::string::npos : at - start));
        if (at == std::string::npos) break;
        start = at + 1;
    }
    std::string out;
    for (size_t i = parts.size(); i-- > 0;) {
        if (parts[i].empty()) continue;
        if (!out.empty()) out += "::";
        out += parts[i];
    }
    return out;
}

// The class behind `vtable` (an address in the exe's read-only data). "" when there is no RTTI.
inline std::string RttiName(Memory& m, uint64_t vtable) {
    const bridge::ImageLayout& img = m.Image();
    uint64_t col = 0;
    if (!img.Inside(static_cast<uintptr_t>(vtable)) || !m.Read(static_cast<uintptr_t>(vtable - 8), &col) ||
        !img.Inside(static_cast<uintptr_t>(col)))
        return {};
    uint32_t loc[6] = {};
    if (!m.ReadBytes(static_cast<uintptr_t>(col), loc, sizeof(loc)) || loc[0] != 1) return {};  // x64: signature 1
    const uint64_t td = img.base + loc[3];
    if (!img.Inside(static_cast<uintptr_t>(td))) return {};
    std::string mangled;
    if (!ReadCString(m, td + 0x10, &mangled, 160)) return {};
    if (mangled.compare(0, 2, ".?") != 0) return {};
    return Demangle(mangled);
}

// ---- hkaSkeleton ---------------------------------------------------------------------------------------

struct HkArray {
    uint64_t data = 0;
    int32_t size = 0;
    uint32_t capacityAndFlags = 0;
};
static_assert(sizeof(HkArray) == 16);

inline constexpr int kMostBones = 2048;

struct Skeleton {
    uint64_t address = 0;
    uint32_t arraysAt = 0;           // where the parents' hkArray was found
    std::string name;                // m_name ("" when unreadable)
    std::vector<int16_t> parents;
    std::vector<std::string> bones;  // "" for a name that could not be read
    std::vector<Qs> reference;       // the rest pose, parent-relative (empty when unreadable)
    std::vector<V3> refT;            // its translations (zeros when unreadable)
    uint64_t refData = 0;            // where the reference pose is (a pose buffer that is not animated)

    int Count() const { return static_cast<int>(parents.size()); }
    int Find(const std::string& bone) const {
        for (size_t i = 0; i < bones.size(); ++i)
            if (bones[i] == bone) return static_cast<int>(i);
        return -1;
    }
    bool Has(const char* bone) const { return Find(bone) >= 0; }
    // The AC's main skeleton has these (VRIK-BODIES.md 2.1).
    bool IsAcBody() const { return Has("Neck") && Has("Pelvis"); }
};

// The parents form a tree: each is -1 or another bone, and following them always ends.
inline bool ParentsAreATree(const std::vector<int16_t>& parents) {
    const int n = static_cast<int>(parents.size());
    int roots = 0;
    for (int i = 0; i < n; ++i) {
        int p = parents[i];
        if (p < -1 || p >= n || p == i) return false;
        if (p == -1) ++roots;
        for (int steps = 0; p >= 0; ++steps) {
            if (steps > n) return false;
            p = parents[p];
        }
    }
    return roots >= 1;
}

inline bool ParseSkeleton(Memory& m, uint64_t obj, Skeleton* out, std::string* why) {
    *out = Skeleton{};
    out->address = obj;
    static constexpr uint32_t kTries[] = {0x18, 0x10, 0x20};
    for (uint32_t at : kTries) {
        HkArray par, bones;
        if (!m.Read(static_cast<uintptr_t>(obj + at), &par) || !m.Read(static_cast<uintptr_t>(obj + at + 0x10), &bones))
            continue;
        if (par.size <= 0 || par.size > kMostBones || bones.size != par.size || !PlausiblePointer(par.data & ~7ull) ||
            !PlausiblePointer(bones.data))
            continue;
        std::vector<int16_t> parents(static_cast<size_t>(par.size));
        if (!m.ReadBytes(static_cast<uintptr_t>(par.data), parents.data(), parents.size() * 2) || !ParentsAreATree(parents))
            continue;
        out->arraysAt = at;
        out->parents = std::move(parents);
        const size_t n = out->parents.size();
        // The bones: {hkStringPtr name (low bit: owned), hkBool lockTranslation}, 0x10 each.
        std::vector<uint64_t> raw(n * 2);
        out->bones.assign(n, std::string());
        int named = 0;
        if (m.ReadBytes(static_cast<uintptr_t>(bones.data), raw.data(), raw.size() * 8)) {
            for (size_t i = 0; i < n; ++i) {
                if (ReadCString(m, raw[i * 2] & ~1ull, &out->bones[i], 64)) ++named;
            }
        }
        if (named * 10 < static_cast<int>(n) * 9) {
            *why = "bone names unreadable (" + std::to_string(named) + " of " + std::to_string(n) + ")";
            continue;
        }
        // The name and the reference pose (both optional).
        uint64_t namePtr = 0;
        if (at >= 0x10 && m.Read(static_cast<uintptr_t>(obj + at - 8), &namePtr)) ReadCString(m, namePtr & ~1ull, &out->name);
        HkArray ref;
        out->refT.assign(n, V3{});
        if (m.Read(static_cast<uintptr_t>(obj + at + 0x20), &ref) && ref.size == par.size && PlausiblePointer(ref.data)) {
            out->refData = ref.data;
            std::vector<uint8_t> bytes(n * kQsSize);
            if (m.ReadBytes(static_cast<uintptr_t>(ref.data), bytes.data(), bytes.size())) {
                out->reference.resize(n);
                for (size_t i = 0; i < n; ++i) {
                    out->reference[i] = LoadQs(bytes.data() + i * kQsSize);
                    out->refT[i] = out->reference[i].t;
                }
            }
        }
        return true;
    }
    if (why->empty()) *why = "no parent/bone arrays of one count at +0x10, +0x18 or +0x20";
    return false;
}

// Bone `i`'s children, in index order.
inline std::vector<int> Children(const Skeleton& s, int i) {
    std::vector<int> out;
    for (int k = 0; k < s.Count(); ++k)
        if (s.parents[k] == i) out.push_back(k);
    return out;
}

// The anchor bone by name, or by default the first of "Head", "head", "Neck".
inline int AnchorBone(const Skeleton& s, const std::string& wanted) {
    if (!wanted.empty()) return s.Find(wanted);
    for (const char* n : {"Head", "head", "HEAD", "Neck"}) {
        const int i = s.Find(n);
        if (i >= 0) return i;
    }
    return -1;
}

}  // namespace rv::body
