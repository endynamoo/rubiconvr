#pragma once

// M3, the AC's own head out of the VR view (docs/HEAD-HIDE.md). Pure (no Windows code): the parts the
// probe and the toggle share, over the game bridge's Memory (data reads and writes only, never the exe's
// code). Self-test: head_hide_selftest.
//
// - Names: the engine gives many of its objects a debug name, a wide string at +0x48. Part models are named
//   HD_M_ (head), BD_M_ (core), AM_M_ (arms), LG_M_ (legs) (strings at +0x3AFAA68 on).
// - The part entities (run14, HEAD-HIDE 4): each part model has a CSModelDispEntity whose exporter at
//   +0x210 is named "CSModelDispEntity(<model>).m_aabbExporter". The player's are one array, two steps from
//   the player (run14: player+0x50 -> [0] -> +0x18 -> [head, core, arms, legs, weapons, boosters]). The
//   finder needs no address: an object is an entity when its exporter's name says so, and the player's set
//   is the array holding a head and the most parts.
// - The entity's fields, from its own small setters in the plain code (HEAD-HIDE 4): a translucent flag
//   +0x141, four display states +0x142..+0x145 (-1 = default; the debug view names forceON/forceOFF), a
//   128-bit draw-category mask +0x160 (dirty flag +0x209), the colour +0x170 (alpha +0x17C), the dirty flag
//   +0x208 every setter raises, flags +0x230 (bit 0: drawn), the fade +0x234, a 256-bit draw-group mask
//   +0x250. "Visible" (+0x12C5C90) = bit 0 of +0x230 and +0x234 > 0 and the colour's alpha > 0.
// - The walk and the draw-parameter block's shape (the first try, run14: its "block" was one object shared
//   by every part, not per model): kept for the probe's deep mode.
// - The toggle: switch-file words, each one field of the head's entity (or every part's), the dirty flag
//   raised after each write, the game's values put back when the file goes.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_set>
#include <vector>

#include "bridge/Memory.h"

namespace rv::headhide {

using bridge::ImageLayout;
using bridge::Memory;
using bridge::PlausiblePointer;

inline constexpr const wchar_t* kProbeFile = L"rubiconvr_head_probe.txt";
inline constexpr const wchar_t* kProbeLogFile = L"rubiconvr_head_probe.log";
inline constexpr const wchar_t* kHideFile = L"rubiconvr_head_hide.txt";

// A hex number ("1a0" or "0x1a0").
inline bool ParseHex(const std::string& s, uint32_t* out) {
    if (s.empty()) return false;
    char* end = nullptr;
    const unsigned long v = std::strtoul(s.c_str(), &end, 16);
    if (!end || *end) return false;
    *out = static_cast<uint32_t>(v);
    return true;
}

// ---- Parts by model name -------------------------------------------------------------------------------

enum class Part : uint8_t { Unknown, Head, Core, Arms, Legs, Weapon, Booster, Count };
inline constexpr int kPartCount = static_cast<int>(Part::Count);

inline const char* PartText(Part p) {
    switch (p) {
        case Part::Head: return "head";
        case Part::Core: return "core";
        case Part::Arms: return "arms";
        case Part::Legs: return "legs";
        case Part::Weapon: return "weapon";
        case Part::Booster: return "booster";
        default: return "?";
    }
}

// The part a debug name speaks of: HD_M_, BD_M_, AM_M_, LG_M_ anywhere in it (any case); WP_ weapons,
// BS_ boosters.
inline Part PartOfName(const std::string& name) {
    std::string u = name;
    for (char& c : u) c = static_cast<char>((c >= 'a' && c <= 'z') ? c - 'a' + 'A' : c);
    if (u.find("HD_M_") != std::string::npos) return Part::Head;
    if (u.find("BD_M_") != std::string::npos) return Part::Core;
    if (u.find("AM_M_") != std::string::npos) return Part::Arms;
    if (u.find("LG_M_") != std::string::npos) return Part::Legs;
    if (u.find("WP_") != std::string::npos) return Part::Weapon;
    if (u.find("BS_") != std::string::npos) return Part::Booster;
    return Part::Unknown;
}

// The class part of a debug name: "CSModelDispEntity(HD_M_1010).m_aabbExporter" -> "CSModelDispEntity".
inline std::string NameKind(const std::string& name) {
    const size_t paren = name.find('(');
    return paren == std::string::npos ? name : name.substr(0, paren);
}

// ---- Debug names: a wide string's header (MSVC: a 16-byte buffer-or-pointer, the size, the capacity) ---

struct WideHeader {
    bool ok = false;
    bool inlineText = false;  // the text is in the first 16 bytes (capacity under 8)
    uint64_t ptr = 0;         // else here
    uint64_t len = 0;         // in wide chars
};

inline WideHeader ParseWideHeader(const uint8_t raw[32]) {
    WideHeader h;
    uint64_t size = 0, cap = 0, p = 0;
    std::memcpy(&p, raw, 8);
    std::memcpy(&size, raw + 16, 8);
    std::memcpy(&cap, raw + 24, 8);
    if (cap < 7 || cap > 4096 || size > cap || size < 3) return h;
    h.len = size;
    if (cap < 8) {
        h.inlineText = true;
    } else {
        if (!(p >= 0x10000ull && p < 0x00007FFFFFFF0000ull && (p & 1) == 0)) return h;  // a 2-aligned pointer
        h.ptr = p;
    }
    h.ok = true;
    return h;
}

// UTF-16 to ASCII when every char is printable ASCII.
inline bool NarrowPrintable(const uint16_t* w, size_t n, std::string* out) {
    out->clear();
    for (size_t i = 0; i < n; ++i) {
        if (w[i] < 0x20 || w[i] > 0x7E) return false;
        out->push_back(static_cast<char>(w[i]));
    }
    return true;
}

inline constexpr size_t kMostNameChars = 160;

// A debug name at `at`: the header there, or 8 bytes on (an allocator first). Printable, 3+ chars.
inline bool ReadDebugName(Memory& m, uint64_t at, std::string* out) {
    for (uint64_t base : {at, at + 8}) {
        uint8_t raw[32];
        if (!m.ReadBytes(static_cast<uintptr_t>(base), raw, sizeof(raw))) continue;
        const WideHeader h = ParseWideHeader(raw);
        if (!h.ok) continue;
        uint16_t w[kMostNameChars] = {};
        const size_t n = static_cast<size_t>(std::min<uint64_t>(h.len, kMostNameChars));
        if (h.inlineText) {
            if (n > 8) continue;
            std::memcpy(w, raw, n * 2);
        } else if (!m.ReadBytes(static_cast<uintptr_t>(h.ptr), w, n * 2)) {
            continue;
        }
        if (NarrowPrintable(w, n, out)) return true;
    }
    out->clear();
    return false;
}

// ---- The walk -------------------------------------------------------------------------------------------

// Whether `v` points into the exe's read-only data (a vtable's home).
inline bool InReadOnlyData(const ImageLayout& img, uint64_t v) {
    const bridge::Section* s = img.At(static_cast<uintptr_t>(v));
    return s && !(s->flags & bridge::kSecCode) && !(s->flags & bridge::kSecWrite) && (v & 7) == 0;
}

struct WalkLimits {
    int maxDepth = 6;
    uint32_t rootSpan = 0x1000;  // bytes of the player read for pointers
    uint32_t span = 0x300;       // bytes of every other object
    uint32_t blockSpan = 0x100;  // bytes of a plain block (no vtable) passed through
    int maxNodes = 20000;
};

struct Node {
    uint64_t addr = 0;
    uint64_t vtable = 0;
    int parent = -1;
    uint32_t off = 0;        // the pointer's offset in the parent
    int32_t via = -1;        // through a plain block: the offset in it (-1: direct)
    uint8_t depth = 0;
    std::string name;        // its debug name at +0x48, when it has one
};

struct WalkStats {
    int nodes = 0;
    int blocks = 0;          // plain blocks passed through
    int named = 0;
    int capped = 0;          // stopped by maxNodes
    int perDepth[16] = {};
};

// What the walk skips: other characters (their own vtables) and the singletons above the player.
struct WalkSkip {
    uint64_t vtables[4] = {};
    int count = 0;
    bool Has(uint64_t v) const {
        for (int i = 0; i < count; ++i)
            if (vtables[i] == v) return true;
        return false;
    }
};

// Breadth first from `root` (an object with a vtable). Names are read at +0x48 of every object.
inline std::vector<Node> Walk(Memory& m, uint64_t root, const WalkLimits& lim, const WalkSkip& skip,
                              WalkStats* stats) {
    std::vector<Node> nodes;
    WalkStats st;
    std::unordered_set<uint64_t> seen;
    const ImageLayout& img = m.Image();
    uint64_t rootVt = 0;
    if (!PlausiblePointer(root) || !m.Read(static_cast<uintptr_t>(root), &rootVt) || !InReadOnlyData(img, rootVt)) {
        if (stats) *stats = st;
        return nodes;
    }
    Node r;
    r.addr = root;
    r.vtable = rootVt;
    nodes.push_back(r);
    seen.insert(root);
    std::vector<uint8_t> buf;
    std::vector<uint8_t> block;
    // Adds the object at `p` (if it has a vtable) as a child of node `parent`.
    auto consider = [&](uint64_t p, int parent, uint32_t off, int32_t via) -> bool {
        if (static_cast<int>(nodes.size()) >= lim.maxNodes) {
            ++st.capped;
            return false;
        }
        if (!PlausiblePointer(p) || img.Inside(static_cast<uintptr_t>(p)) || seen.count(p)) return false;
        uint64_t vt = 0;
        if (!m.Read(static_cast<uintptr_t>(p), &vt) || !InReadOnlyData(img, vt)) return false;
        if (skip.Has(vt) || vt == rootVt) return false;
        seen.insert(p);
        Node n;
        n.addr = p;
        n.vtable = vt;
        n.parent = parent;
        n.off = off;
        n.via = via;
        n.depth = static_cast<uint8_t>(nodes[parent].depth + 1);
        nodes.push_back(std::move(n));
        return true;
    };
    for (size_t i = 0; i < nodes.size(); ++i) {
        // Its name (the root has none worth reading).
        if (i > 0) {
            std::string name;
            if (ReadDebugName(m, nodes[i].addr + 0x48, &name)) {
                nodes[i].name = name;
                ++st.named;
            }
        }
        if (nodes[i].depth >= lim.maxDepth) continue;
        const uint32_t span = i == 0 ? lim.rootSpan : lim.span;
        buf.assign(span, 0);
        uint32_t got = span;
        if (!m.ReadBytes(static_cast<uintptr_t>(nodes[i].addr), buf.data(), span)) {
            got = std::min<uint32_t>(span, 0x80);
            if (!m.ReadBytes(static_cast<uintptr_t>(nodes[i].addr), buf.data(), got)) continue;
        }
        for (uint32_t off = 8; off + 8 <= got; off += 8) {
            uint64_t p = 0;
            std::memcpy(&p, buf.data() + off, 8);
            if (!PlausiblePointer(p) || img.Inside(static_cast<uintptr_t>(p)) || seen.count(p)) continue;
            uint64_t first = 0;
            if (!m.Read(static_cast<uintptr_t>(p), &first)) continue;
            if (InReadOnlyData(img, first)) {
                consider(p, static_cast<int>(i), off, -1);
                continue;
            }
            // A plain block (an array of pointers?): one level through, never two.
            seen.insert(p);
            block.assign(lim.blockSpan, 0);
            if (!m.ReadBytes(static_cast<uintptr_t>(p), block.data(), lim.blockSpan)) continue;
            ++st.blocks;
            for (uint32_t b = 0; b + 8 <= lim.blockSpan; b += 8) {
                uint64_t q = 0;
                std::memcpy(&q, block.data() + b, 8);
                consider(q, static_cast<int>(i), off, static_cast<int32_t>(b));
            }
        }
    }
    st.nodes = static_cast<int>(nodes.size());
    for (const Node& n : nodes) ++st.perDepth[std::min<int>(n.depth, 15)];
    if (stats) *stats = st;
    return nodes;
}

// "+0xA5A0>+0x18[+0x8]>+0x210": the offsets from the root to node i.
inline std::string PathText(const std::vector<Node>& nodes, int i) {
    std::vector<int> chain;
    for (int k = i; k > 0; k = nodes[k].parent) chain.push_back(k);
    std::string s;
    char t[48];
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        const Node& n = nodes[*it];
        if (n.via >= 0)
            std::snprintf(t, sizeof(t), "%s+0x%X[+0x%X]", s.empty() ? "" : ">", n.off, static_cast<unsigned>(n.via));
        else
            std::snprintf(t, sizeof(t), "%s+0x%X", s.empty() ? "" : ">", n.off);
        s += t;
    }
    return s.empty() ? "root" : s;
}

// ---- Anchors: the objects a part's named child says belong to that part -----------------------------------

struct Anchor {
    int named = -1;   // the named node (an exporter or a pose)
    int owner = -1;   // its parent: the part's model object (a CSModelDispEntity, a CSPartsModelIns ...)
    Part part = Part::Unknown;
    std::string kind; // the name's class part
};

inline std::vector<Anchor> FindAnchors(const std::vector<Node>& nodes) {
    std::vector<Anchor> out;
    for (int i = 1; i < static_cast<int>(nodes.size()); ++i) {
        if (nodes[i].name.empty()) continue;
        const Part p = PartOfName(nodes[i].name);
        if (p == Part::Unknown) continue;
        Anchor a;
        a.named = i;
        a.owner = nodes[i].parent;
        a.part = p;
        a.kind = NameKind(nodes[i].name);
        out.push_back(a);
    }
    return out;
}

// ---- The draw-parameter block's shape ----------------------------------------------------------------------

namespace ctx {
inline constexpr uint32_t kReplaceShader = 0x46;
inline constexpr uint32_t kDitherFade = 0x47;
inline constexpr uint32_t kShadowDitherFade = 0x48;
inline constexpr uint32_t kCameraDitherFadeId = 0x58;
inline constexpr uint32_t kDispMaskLo = 0x60;  // "Primitive Display Mask" 0-63
inline constexpr uint32_t kDispMaskHi = 0x68;  // 64-127
inline constexpr uint32_t kColMul = 0x70;
inline constexpr uint32_t kDitherFadeAlpha = 0xEC;
inline constexpr uint32_t kSize = 0xF0;        // the bytes the shape test reads
}  // namespace ctx

struct CtxValues {
    uint8_t ditherFade = 0, shadowDitherFade = 0, replaceShader = 0;
    int32_t camFadeId = 0;
    uint64_t maskLo = 0, maskHi = 0;
    float alpha = 0, colMul = 0;
};

inline CtxValues ReadCtx(const uint8_t* b) {
    CtxValues v;
    v.replaceShader = b[ctx::kReplaceShader];
    v.ditherFade = b[ctx::kDitherFade];
    v.shadowDitherFade = b[ctx::kShadowDitherFade];
    std::memcpy(&v.camFadeId, b + ctx::kCameraDitherFadeId, 4);
    std::memcpy(&v.maskLo, b + ctx::kDispMaskLo, 8);
    std::memcpy(&v.maskHi, b + ctx::kDispMaskHi, 8);
    std::memcpy(&v.alpha, b + ctx::kDitherFadeAlpha, 4);
    std::memcpy(&v.colMul, b + ctx::kColMul, 4);
    return v;
}

// Whether the bytes at `b` (ctx::kSize of them) look like the block: the three bools 0 or 1, the fade
// id small (-1 = none), the alpha a number in [0, 1], the display mask not empty and not a pointer,
// ColMul a plain number.
inline bool LooksLikeCtx(const uint8_t* b) {
    const CtxValues v = ReadCtx(b);
    if (v.replaceShader > 1 || v.ditherFade > 1 || v.shadowDitherFade > 1) return false;
    if (v.camFadeId < -1 || v.camFadeId > 100000) return false;
    if (!std::isfinite(v.alpha) || v.alpha < 0.0f || v.alpha > 1.0f) return false;
    if (v.maskLo == 0 && v.maskHi == 0) return false;
    // A pointer is not a mask (an object's pointers would fit the shape otherwise).
    if (PlausiblePointer(v.maskLo) || PlausiblePointer(v.maskHi)) return false;
    if (!std::isfinite(v.colMul) || v.colMul < 0.0f || v.colMul > 100.0f) return false;
    return true;
}

// A place relative to a part's owner object: the block at `at` in the owner itself (hop -1), or in the
// object the owner points to at `hop`.
struct CtxPlace {
    int32_t hop = -1;
    uint32_t at = 0;
    int maskBits = 0;  // the display mask's bits set where it was found (not part of the place)
    uint64_t addr = 0; // where it was found (not part of the place)
    bool operator==(const CtxPlace& o) const { return hop == o.hop && at == o.at; }
};

inline std::string PlaceText(const CtxPlace& p) {
    char t[48];
    if (p.hop < 0)
        std::snprintf(t, sizeof(t), "owner+0x%X", p.at);
    else
        std::snprintf(t, sizeof(t), "[owner+0x%X]+0x%X", static_cast<unsigned>(p.hop), p.at);
    return t;
}

inline int PopCount(uint64_t v) {
    int n = 0;
    for (; v; v &= v - 1) ++n;
    return n;
}

inline int MaskBits(const uint8_t* b) {
    const CtxValues v = ReadCtx(b);
    return PopCount(v.maskLo) + PopCount(v.maskHi);
}

// Every place in `bytes` (an object's first n bytes) where the shape fits, at 8-aligned offsets.
inline std::vector<uint32_t> ShapeHits(const uint8_t* bytes, size_t n) {
    std::vector<uint32_t> hits;
    for (uint32_t at = 0; at + ctx::kSize <= n; at += 8) {
        if (LooksLikeCtx(bytes + at)) hits.push_back(at);
    }
    return hits;
}

// One part's candidate places (from its owner object and the objects it points to).
struct PartPlaces {
    Part part = Part::Unknown;
    std::string kind;
    std::vector<CtxPlace> places;
};

struct RankedPlace {
    CtxPlace place;
    std::string kind;
    int parts = 0;      // distinct parts it was found in
    bool head = false;  // found in the head
    int headMaskBits = 0;
    bool shared = false; // the same address for two parts: one object for all, not per model (run14)
};

// Places found in the same owner kind in the most parts first, then the head's fuller display mask (all
// groups shown is the likely default), then in the owner itself, then the lower offset; the head must have it.
inline std::vector<RankedPlace> RankPlaces(const std::vector<PartPlaces>& all) {
    std::vector<RankedPlace> out;
    for (const PartPlaces& pp : all) {
        for (const CtxPlace& pl : pp.places) {
            const bool known = std::any_of(out.begin(), out.end(), [&](const RankedPlace& r) {
                return r.place == pl && r.kind == pp.kind;
            });
            if (!known) {
                RankedPlace r;
                r.place = pl;
                r.kind = pp.kind;
                out.push_back(r);
            }
        }
    }
    for (RankedPlace& r : out) {
        bool seen[kPartCount] = {};
        for (const PartPlaces& pp : all) {
            if (pp.kind != r.kind) continue;
            if (std::find(pp.places.begin(), pp.places.end(), r.place) == pp.places.end()) continue;
            seen[static_cast<int>(pp.part)] = true;
            if (pp.part == Part::Head)
                for (const CtxPlace& q : pp.places)
                    if (q == r.place) r.headMaskBits = std::max(r.headMaskBits, q.maskBits);
        }
        // Shared: two different parts' owners lead to one address.
        std::vector<std::pair<uint64_t, int>> at;
        for (const PartPlaces& pp : all) {
            if (pp.kind != r.kind) continue;
            for (const CtxPlace& q : pp.places) {
                if (!(q == r.place) || !q.addr) continue;
                for (const auto& e : at)
                    if (e.first == q.addr && e.second != static_cast<int>(pp.part)) r.shared = true;
                at.push_back({q.addr, static_cast<int>(pp.part)});
            }
        }
        for (int k = 1; k < kPartCount; ++k) r.parts += seen[k] ? 1 : 0;
        r.head = seen[static_cast<int>(Part::Head)];
    }
    out.erase(std::remove_if(out.begin(), out.end(), [](const RankedPlace& r) { return !r.head; }), out.end());
    std::stable_sort(out.begin(), out.end(), [](const RankedPlace& a, const RankedPlace& b) {
        if (a.shared != b.shared) return !a.shared;
        if (a.parts != b.parts) return a.parts > b.parts;
        if (a.headMaskBits != b.headMaskBits) return a.headMaskBits > b.headMaskBits;  // a fuller mask first
        if ((a.place.hop < 0) != (b.place.hop < 0)) return a.place.hop < 0;  // in the owner itself first
        return a.place.at < b.place.at;
    });
    return out;
}

// The place the toggle trusts: found in three or more parts (head included).
inline constexpr int kTrustParts = 3;

inline constexpr uint32_t kOwnerSpan = 0x400;  // bytes of a part's owner object searched for the block
inline constexpr uint32_t kHopSpan = 0x300;    // bytes of each object it points to

// Every place around `owner` where the block's shape fits: in the owner, and one pointer away.
inline std::vector<CtxPlace> FindPlaces(Memory& m, uint64_t owner) {
    std::vector<CtxPlace> out;
    std::vector<uint8_t> own(kOwnerSpan), hop(kHopSpan);
    if (!m.ReadBytes(static_cast<uintptr_t>(owner), own.data(), kOwnerSpan)) return out;
    for (uint32_t at : ShapeHits(own.data(), kOwnerSpan))
        out.push_back({-1, at, MaskBits(own.data() + at), owner + at});
    const ImageLayout& img = m.Image();
    for (uint32_t off = 8; off + 8 <= kOwnerSpan; off += 8) {
        uint64_t p = 0;
        std::memcpy(&p, own.data() + off, 8);
        if (!PlausiblePointer(p) || img.Inside(static_cast<uintptr_t>(p)) || p == owner) continue;
        if (!m.ReadBytes(static_cast<uintptr_t>(p), hop.data(), kHopSpan)) continue;
        for (uint32_t at : ShapeHits(hop.data(), kHopSpan))
            out.push_back({static_cast<int32_t>(off), at, MaskBits(hop.data() + at), p + at});
    }
    return out;
}

// The block's address for `place` around `owner` (0 when a pointer on the way is not readable).
inline uint64_t PlaceAddress(Memory& m, uint64_t owner, const CtxPlace& place) {
    if (place.hop < 0) return owner + place.at;
    uint64_t p = 0;
    if (!m.Read(static_cast<uintptr_t>(owner + static_cast<uint32_t>(place.hop)), &p) || !PlausiblePointer(p))
        return 0;
    return p + place.at;
}

// The probe's switch file: "deep" adds the full walk of run14 (every named object, the block's places),
// with "depth <n>", "nodes <n>", "span <hex>", "rootspan <hex>" for it; empty: the part entities only.
struct ProbeConfig {
    bool deep = false;
    WalkLimits lim;
};

inline std::vector<std::string> Words(const std::string& text) {
    std::vector<std::string> w;
    std::string cur;
    for (char ch : text) {
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == ',') {
            if (!cur.empty()) w.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(static_cast<char>((ch >= 'A' && ch <= 'Z') ? ch - 'A' + 'a' : ch));
        }
    }
    if (!cur.empty()) w.push_back(cur);
    return w;
}

inline ProbeConfig ParseProbeConfig(const std::string& text, std::string* error) {
    ProbeConfig c;
    WalkLimits& lim = c.lim;
    const std::vector<std::string> w = Words(text);
    error->clear();
    for (size_t i = 0; i < w.size(); ++i) {
        const std::string& k = w[i];
        if (k == "deep") {
            c.deep = true;
            continue;
        }
        if (i + 1 >= w.size()) {
            *error = "'" + k + "' needs a value";
            break;
        }
        const std::string& v = w[++i];
        uint32_t x = 0;
        if (k == "depth") {
            const long d = std::strtol(v.c_str(), nullptr, 10);
            if (d >= 1 && d <= 12) lim.maxDepth = static_cast<int>(d);
            else *error = "depth must be 1..12";
        } else if (k == "nodes") {
            const long n = std::strtol(v.c_str(), nullptr, 10);
            if (n >= 100 && n <= 200000) lim.maxNodes = static_cast<int>(n);
            else *error = "nodes must be 100..200000";
        } else if (k == "span" && ParseHex(v, &x) && x >= 0x40 && x <= 0x2000) {
            lim.span = x & ~7u;
        } else if (k == "rootspan" && ParseHex(v, &x) && x >= 0x100 && x <= 0x10000) {
            lim.rootSpan = x & ~7u;
        } else {
            *error = "unknown or bad '" + k + " " + v + "'";
        }
    }
    return c;
}

// ---- The part entities (CSModelDispEntity) ----------------------------------------------------------------

namespace disp {
inline constexpr uint32_t kTranslucent = 0x141;  // byte, 0/1 (set by the colour setter when alpha is low)
inline constexpr uint32_t kState = 0x142;        // 4 signed bytes, -1 = default
inline constexpr int kStates = 4;
inline constexpr uint32_t kCatMask = 0x160;      // 128 bits
inline constexpr uint32_t kColor = 0x170;        // float4, alpha at +0x17C
inline constexpr uint32_t kColorAlpha = 0x17C;
inline constexpr uint32_t kDirty = 0x208;        // byte every setter sets to 1
inline constexpr uint32_t kDirtyCat = 0x209;     // the category mask's own
inline constexpr uint32_t kExporter = 0x210;     // its AABB exporter, named "CSModelDispEntity(<model>)..."
inline constexpr uint32_t kFlags = 0x230;        // bit 0: drawn
inline constexpr uint32_t kFade = 0x234;         // float, > 0 to be drawn
inline constexpr uint32_t kGroupMask = 0x250;    // 256 bits
inline constexpr uint32_t kSize = 0x280;         // the bytes read for the checks and the log
}  // namespace disp

inline bool IsDispEntityName(const std::string& n) { return n.rfind("CSModelDispEntity(", 0) == 0; }

// "CSModelDispEntity(HD_M_4010).m_aabbExporter" -> "HD_M_4010".
inline std::string ModelOfName(const std::string& n) {
    const size_t a = n.find('('), b = n.find(')');
    return (a == std::string::npos || b == std::string::npos || b < a) ? std::string() : n.substr(a + 1, b - a - 1);
}

struct Entity {
    uint64_t addr = 0;
    uint64_t vtable = 0;
    std::string model;
    Part part = Part::Unknown;
    uint64_t holder = 0;   // the object whose pointer (or array) led to it
    uint32_t holderOff = 0;
    int32_t via = -1;      // its slot in that array (-1: a direct pointer)
};

// Whether `obj` is a CSModelDispEntity: a vtable in .rdata, and an exporter at +0x210 (with a vtable) whose
// debug name says so. No address of the game is needed.
inline bool ReadEntity(Memory& m, uint64_t obj, Entity* out) {
    uint64_t vt = 0, exp = 0, expVt = 0;
    const ImageLayout& img = m.Image();
    if (!PlausiblePointer(obj) || !m.Read(static_cast<uintptr_t>(obj), &vt) || !InReadOnlyData(img, vt)) return false;
    if (!m.Read(static_cast<uintptr_t>(obj + disp::kExporter), &exp) || !PlausiblePointer(exp) ||
        img.Inside(static_cast<uintptr_t>(exp)) || !m.Read(static_cast<uintptr_t>(exp), &expVt) ||
        !InReadOnlyData(img, expVt))
        return false;
    std::string name;
    if (!ReadDebugName(m, exp + 0x48, &name) || !IsDispEntityName(name)) return false;
    out->addr = obj;
    out->vtable = vt;
    out->model = ModelOfName(name);
    out->part = PartOfName(out->model);
    return true;
}

struct EntityValues {
    uint8_t translucent = 0;
    int8_t state[disp::kStates] = {};
    uint64_t cat[2] = {};
    float color[4] = {};
    uint8_t dirty = 0, dirtyCat = 0;
    uint32_t flags = 0;
    float fade = 0;
    uint64_t groups[4] = {};
};

inline EntityValues ReadEntityValues(const uint8_t* b) {
    EntityValues v;
    v.translucent = b[disp::kTranslucent];
    std::memcpy(v.state, b + disp::kState, sizeof(v.state));
    std::memcpy(v.cat, b + disp::kCatMask, sizeof(v.cat));
    std::memcpy(v.color, b + disp::kColor, sizeof(v.color));
    v.dirty = b[disp::kDirty];
    v.dirtyCat = b[disp::kDirtyCat];
    std::memcpy(&v.flags, b + disp::kFlags, 4);
    std::memcpy(&v.fade, b + disp::kFade, 4);
    std::memcpy(v.groups, b + disp::kGroupMask, sizeof(v.groups));
    return v;
}

// The layout check before any write: "" when every field holds what its setter can put there.
inline std::string EntityLayoutProblem(const EntityValues& v) {
    if (v.translucent > 1) return "translucent flag not 0/1";
    for (int8_t s : v.state)
        if (s < -1 || s > 3) return "a display state outside -1..3";
    for (float c : v.color)
        if (!std::isfinite(c) || c < 0.0f || c > 16.0f) return "colour not a plain number";
    if (v.color[3] > 1.0f) return "colour alpha over 1";
    if (!std::isfinite(v.fade) || v.fade < 0.0f || v.fade > 1.0f) return "fade outside 0..1";
    if (v.dirty > 1 || v.dirtyCat > 1) return "dirty flags not 0/1";
    if (PlausiblePointer(v.cat[0]) || PlausiblePointer(v.cat[1])) return "category mask looks like a pointer";
    return "";
}

// One line of the values, for the logs.
inline std::string EntityValuesText(const EntityValues& v) {
    char t[320];
    std::snprintf(t, sizeof(t),
                  "translucent %u state %d %d %d %d cat %016llX %016llX colour %.2f %.2f %.2f %.2f dirty %u/%u flags "
                  "%08X fade %.3f groups %016llX..%016llX",
                  v.translucent, v.state[0], v.state[1], v.state[2], v.state[3],
                  static_cast<unsigned long long>(v.cat[1]), static_cast<unsigned long long>(v.cat[0]), v.color[0],
                  v.color[1], v.color[2], v.color[3], v.dirty, v.dirtyCat, v.flags, v.fade,
                  static_cast<unsigned long long>(v.groups[3]), static_cast<unsigned long long>(v.groups[0]));
    return t;
}

// The entities one array (or one object) holds.
struct EntitySet {
    uint64_t holder = 0;
    uint32_t off = 0;
    bool array = false;
    std::vector<Entity> ents;
    int frameParts = 0;  // of head, core, arms, legs
    bool head = false;
    bool oneVtable = true;
};

// From the player: a short walk (depth 2) and every object reached checked for being an entity, grouped by
// the array (or object) holding them; the set with a head and the most frame parts first.
inline std::vector<EntitySet> FindEntitySets(Memory& m, uint64_t player, const WalkSkip& skip, WalkStats* stats) {
    WalkLimits lim;
    lim.maxDepth = 2;
    lim.rootSpan = 0x200;
    lim.span = 0x100;
    lim.blockSpan = 0x100;
    lim.maxNodes = 6000;
    const std::vector<Node> nodes = Walk(m, player, lim, skip, stats);
    std::vector<EntitySet> sets;
    for (int i = 1; i < static_cast<int>(nodes.size()); ++i) {
        Entity e;
        if (!ReadEntity(m, nodes[i].addr, &e)) continue;
        const Node& holder = nodes[nodes[i].parent];
        e.holder = holder.addr;
        e.holderOff = nodes[i].off;
        e.via = nodes[i].via;
        const bool array = e.via >= 0;
        auto it = std::find_if(sets.begin(), sets.end(), [&](const EntitySet& s) {
            return s.holder == e.holder && s.array == array && (!array || s.off == e.holderOff);
        });
        if (it == sets.end()) {
            EntitySet s;
            s.holder = e.holder;
            s.off = e.holderOff;
            s.array = array;
            sets.push_back(s);
            it = sets.end() - 1;
        }
        it->ents.push_back(e);
    }
    for (EntitySet& s : sets) {
        bool seen[kPartCount] = {};
        for (const Entity& e : s.ents) {
            seen[static_cast<int>(e.part)] = true;
            s.oneVtable &= e.vtable == s.ents[0].vtable;
        }
        s.head = seen[static_cast<int>(Part::Head)];
        s.frameParts = (seen[static_cast<int>(Part::Head)] ? 1 : 0) + (seen[static_cast<int>(Part::Core)] ? 1 : 0) +
                       (seen[static_cast<int>(Part::Arms)] ? 1 : 0) + (seen[static_cast<int>(Part::Legs)] ? 1 : 0);
    }
    std::stable_sort(sets.begin(), sets.end(), [](const EntitySet& a, const EntitySet& b) {
        if (a.head != b.head) return a.head;
        return a.frameParts > b.frameParts;
    });
    return sets;
}

// The player's own AC: the first set, if it has a head and three of the four frame parts, all of one class.
inline bool IsPlayerSet(const EntitySet& s) { return s.head && s.frameParts >= 3 && s.oneVtable; }

// ---- The probe's extras (2026-12-22, after run41/42: the states are kept but the head stays) -----------

// The sets of one walk, to compare with the next: do the entities drawn in play stay the same objects?
struct SetMark {
    uint64_t holder = 0;
    std::vector<uint64_t> ents;
};
inline std::vector<SetMark> MarksOf(const std::vector<EntitySet>& sets) {
    std::vector<SetMark> out;
    for (const EntitySet& s : sets) {
        SetMark m;
        m.holder = s.holder;
        for (const Entity& e : s.ents) m.ents.push_back(e.addr);
        out.push_back(std::move(m));
    }
    return out;
}

// One phrase per set of `now` against `before` (matched by holder, else by its place in the list).
inline std::string SetsChange(const std::vector<SetMark>& before, const std::vector<SetMark>& now) {
    if (before.empty()) return "the first walk with a player";
    std::string text;
    for (size_t k = 0; k < now.size(); ++k) {
        const SetMark* was = nullptr;
        for (const SetMark& b : before)
            if (b.holder == now[k].holder) was = &b;
        const bool sameHolder = was != nullptr;
        if (!was && k < before.size()) was = &before[k];
        char t[160];
        if (!was) {
            std::snprintf(t, sizeof(t), "set %zu NEW (holder 0x%llX, %zu entities)", k,
                          static_cast<unsigned long long>(now[k].holder), now[k].ents.size());
        } else {
            size_t same = 0;
            for (uint64_t e : now[k].ents) same += std::find(was->ents.begin(), was->ents.end(), e) != was->ents.end() ? 1 : 0;
            if (sameHolder && same == now[k].ents.size() && same == was->ents.size())
                std::snprintf(t, sizeof(t), "set %zu the same (%zu entities)", k, same);
            else
                std::snprintf(t, sizeof(t), "set %zu CHANGED: holder %s, %zu of %zu entities at the same addresses (%zu before)", k,
                              sameHolder ? "the same" : "NEW", same, now[k].ents.size(), was->ents.size());
        }
        text += (text.empty() ? "" : "; ") + std::string(t);
    }
    if (now.size() < before.size()) text += "; " + std::to_string(before.size() - now.size()) + " set(s) GONE";
    return text.empty() ? "no sets now" : text;
}

// Where each pointer of an entity leads: the entity's per-part draw parameters, if it has any, are behind one
// of them (the block of section 2, or a class the render side reads).
struct EntityPointer {
    uint32_t off = 0;
    uint64_t target = 0;
    uint64_t vtable = 0;         // the target's, when it has one in the exe's read-only data
    std::string name;            // its debug name at +0x48, when it has one
    std::vector<uint32_t> ctxAt; // where the draw-parameter block's shape fits in its first kHopSpan bytes
    uint8_t first[0x40] = {};
};
inline std::vector<EntityPointer> EntityPointers(Memory& m, uint64_t entity, uint32_t span = kOwnerSpan) {
    std::vector<EntityPointer> out;
    std::vector<uint8_t> own(span), hop(kHopSpan);
    if (!m.ReadBytes(static_cast<uintptr_t>(entity), own.data(), span)) return out;
    const ImageLayout& img = m.Image();
    for (uint32_t off = 8; off + 8 <= span; off += 8) {
        uint64_t p = 0;
        std::memcpy(&p, own.data() + off, 8);
        if (!PlausiblePointer(p) || img.Inside(static_cast<uintptr_t>(p)) || p == entity) continue;
        if (!m.ReadBytes(static_cast<uintptr_t>(p), hop.data(), kHopSpan)) continue;
        EntityPointer e;
        e.off = off;
        e.target = p;
        uint64_t vt = 0;
        std::memcpy(&vt, hop.data(), 8);
        if (InReadOnlyData(img, vt)) e.vtable = vt;
        ReadDebugName(m, p + 0x48, &e.name);
        e.ctxAt = ShapeHits(hop.data(), kHopSpan);
        std::memcpy(e.first, hop.data(), sizeof(e.first));
        out.push_back(std::move(e));
    }
    return out;
}

// ---- The toggle's switch file --------------------------------------------------------------------------

inline constexpr uint32_t kMostRawOffset = 0x400;

// One field the file asks for: `mask` says which bits of it are ours (the rest stay the game's).
struct FieldEdit {
    uint32_t off = 0;
    uint8_t size = 0;  // 1, 4 or 8
    uint64_t value = 0;
    uint64_t mask = ~0ull;
    uint32_t dirty = disp::kDirty;  // the dirty flag raised after a write (0: none)
    std::string what;
};

struct HideConfig {
    bool allParts = false;  // every part of the player's AC, not only the head (the whole AC: proof of the field)
    std::vector<FieldEdit> fields;
    std::string error;      // a word not understood ("" when all were)
};

inline bool ParseHex64(const std::string& s, uint64_t* out) {
    if (s.empty()) return false;
    char* end = nullptr;
    const unsigned long long v = std::strtoull(s.c_str(), &end, 16);
    if (!end || *end) return false;
    *out = v;
    return true;
}

inline bool ParseUnit(const std::string& s, float* out) {
    char* end = nullptr;
    const float f = std::strtof(s.c_str(), &end);
    if (!end || *end || !(f >= 0.0f && f <= 1.0f)) return false;
    *out = f;
    return true;
}

inline uint64_t FloatBits(float f) {
    uint32_t b = 0;
    std::memcpy(&b, &f, 4);
    return b;
}

// Words (any case, spaces or new lines), each adding fields:
//   all                          every part of the player's AC, not only the head
//   state <0..3|all> <-1..3>     the display state(s) +0x142+i (signed byte)
//   translucent <0|1>            +0x141
//   coloralpha <0..1>            the colour's alpha +0x17C
//   fade <0..1>                  +0x234
//   drawn <0|1>                  bit 0 of the flags +0x230
//   catmask <hex lo> <hex hi>    the draw-category mask +0x160/+0x168 (its own dirty flag +0x209)
//   groups <0|1>                 the 256-bit draw-group mask +0x250 all clear or all set
//   raw <hexoff> <u8|u32|f32> <value>  any field under 0x400 (dirty +0x208)
inline HideConfig ParseHideConfig(const std::string& text) {
    HideConfig c;
    const std::vector<std::string> w = Words(text);
    auto need = [&](size_t i, size_t n) { return i + n < w.size(); };
    auto add = [&](uint32_t off, uint8_t size, uint64_t value, const std::string& what, uint64_t mask = ~0ull,
                   uint32_t dirty = disp::kDirty) {
        FieldEdit f;
        f.off = off;
        f.size = size;
        f.value = value;
        f.mask = mask;
        f.dirty = dirty;
        f.what = what;
        c.fields.push_back(f);
    };
    for (size_t i = 0; i < w.size(); ++i) {
        const std::string& k = w[i];
        float f = 0;
        uint64_t x = 0, y = 0;
        if (k == "all") {
            c.allParts = true;
        } else if (k == "state" && need(i, 2)) {
            const std::string& idx = w[i + 1];
            const long v = std::strtol(w[i + 2].c_str(), nullptr, 10);
            i += 2;
            if (v < -1 || v > 3) {
                c.error = "state value must be -1..3";
                continue;
            }
            const uint64_t b = static_cast<uint8_t>(static_cast<int8_t>(v));
            if (idx == "all") {
                for (int s = 0; s < disp::kStates; ++s) add(disp::kState + s, 1, b, "state[" + std::to_string(s) + "]");
            } else if (idx.size() == 1 && idx[0] >= '0' && idx[0] <= '3') {
                add(disp::kState + (idx[0] - '0'), 1, b, "state[" + idx + "]");
            } else {
                c.error = "state index must be 0..3 or all";
            }
        } else if (k == "translucent" && need(i, 1)) {
            const std::string& v = w[++i];
            if (v == "0" || v == "1") add(disp::kTranslucent, 1, v == "1" ? 1 : 0, "translucent");
            else c.error = "translucent must be 0 or 1";
        } else if (k == "coloralpha" && need(i, 1)) {
            if (ParseUnit(w[++i], &f)) add(disp::kColorAlpha, 4, FloatBits(f), "colour alpha");
            else c.error = "coloralpha must be 0..1";
        } else if (k == "fade" && need(i, 1)) {
            if (ParseUnit(w[++i], &f)) add(disp::kFade, 4, FloatBits(f), "fade");
            else c.error = "fade must be 0..1";
        } else if (k == "drawn" && need(i, 1)) {
            const std::string& v = w[++i];
            if (v == "0" || v == "1") add(disp::kFlags, 4, v == "1" ? 1 : 0, "drawn (flags bit 0)", 1);
            else c.error = "drawn must be 0 or 1";
        } else if (k == "catmask" && need(i, 2)) {
            const bool ok = ParseHex64(w[i + 1], &x) && ParseHex64(w[i + 2], &y);
            i += 2;
            if (!ok) {
                c.error = "catmask <hex lo> <hex hi>";
                continue;
            }
            add(disp::kCatMask, 8, x, "category mask lo", ~0ull, disp::kDirtyCat);
            add(disp::kCatMask + 8, 8, y, "category mask hi", ~0ull, disp::kDirtyCat);
        } else if (k == "groups" && need(i, 1)) {
            const std::string& v = w[++i];
            if (v != "0" && v != "1") {
                c.error = "groups must be 0 or 1";
                continue;
            }
            for (int q = 0; q < 4; ++q)
                add(disp::kGroupMask + q * 8, 8, v == "1" ? ~0ull : 0, "group mask " + std::to_string(q));
        } else if (k == "raw" && need(i, 3)) {
            uint32_t off = 0;
            const std::string& type = w[i + 2];
            const std::string& val = w[i + 3];
            const bool offOk = ParseHex(w[i + 1], &off) && off < kMostRawOffset;
            i += 3;
            if (!offOk) {
                c.error = "raw offset must be hex under 0x400";
                continue;
            }
            uint32_t v = 0;
            if (type == "u8" && ParseHex(val, &v) && v <= 0xFF) {
                add(off, 1, v, "raw u8");
            } else if (type == "u32" && ParseHex(val, &v) && (off % 4) == 0) {
                add(off, 4, v, "raw u32");
            } else if (type == "f32" && (off % 4) == 0) {
                char* end = nullptr;
                const float g = std::strtof(val.c_str(), &end);
                if (end && !*end && std::isfinite(g)) add(off, 4, FloatBits(g), "raw f32");
                else c.error = "raw f32 value not a number";
            } else {
                c.error = "raw <hexoff> <u8|u32|f32> <value> (u32/f32 4-aligned)";
            }
        } else {
            c.error = "unknown or incomplete '" + k + "'";
        }
    }
    return c;
}

// ---- The writes ------------------------------------------------------------------------------------------

// One field the toggle owns: where, the game's value before (restored at the end), ours, which bits.
struct WriteOp {
    uint64_t object = 0;   // the object holding it, and its vtable (checked before every write)
    uint64_t vtable = 0;
    uint64_t address = 0;
    uint8_t size = 0;      // 1, 4 or 8
    uint64_t before = 0;
    uint64_t ours = 0;
    uint64_t mask = ~0ull;
    uint64_t dirty = 0;    // the dirty flag's address (0: none)
    std::string what;
};

inline uint64_t SizeMask(uint8_t size) { return size >= 8 ? ~0ull : ((1ull << (size * 8)) - 1); }

// The fields of `c` on one entity, from its current bytes (disp::kSize of them, or kMostRawOffset for raw).
inline std::vector<WriteOp> OpsForEntity(const HideConfig& c, uint64_t object, uint64_t vt, const uint8_t* bytes,
                                         size_t n) {
    std::vector<WriteOp> ops;
    for (const FieldEdit& f : c.fields) {
        if (f.off + f.size > n) continue;
        WriteOp op;
        op.object = object;
        op.vtable = vt;
        op.address = object + f.off;
        op.size = f.size;
        std::memcpy(&op.before, bytes + f.off, f.size);
        op.mask = f.mask & SizeMask(f.size);
        op.ours = f.value & op.mask;
        op.dirty = f.dirty ? object + f.dirty : 0;
        op.what = f.what;
        ops.push_back(op);
    }
    return ops;
}

struct HoldStats {
    uint64_t writes = 0;
    uint64_t reverted = 0;  // found changed back by the game before our next write
    uint64_t refused = 0;   // the bridge refused, or the object's vtable changed
};

inline void RaiseDirty(Memory& m, uint64_t dirty) {
    if (!dirty) return;
    const uint8_t one = 1;
    m.WriteBytes(static_cast<uintptr_t>(dirty), &one, 1);
}

// Writes `op` if needed: reads the field first (a change since our last write counts as reverted), keeps the
// bits that are not ours, and raises the dirty flag as the game's own setters do.
inline bool Enforce(Memory& m, const WriteOp& op, bool first, HoldStats* st) {
    if (!m.HasVtable(op.object, op.vtable)) {
        ++st->refused;
        return false;
    }
    uint64_t now = 0;
    if (!m.ReadBytes(static_cast<uintptr_t>(op.address), &now, op.size)) {
        ++st->refused;
        return false;
    }
    if ((now & op.mask) == op.ours) return true;
    if (!first) ++st->reverted;
    const uint64_t want = (now & ~op.mask) | op.ours;
    if (!m.WriteBytes(static_cast<uintptr_t>(op.address), &want, op.size)) {
        ++st->refused;
        return false;
    }
    RaiseDirty(m, op.dirty);
    ++st->writes;
    return true;
}

// Puts the game's bits back, if the object is still there and still of its class.
inline bool Restore(Memory& m, const WriteOp& op) {
    if (!m.HasVtable(op.object, op.vtable)) return false;
    uint64_t now = 0;
    if (!m.ReadBytes(static_cast<uintptr_t>(op.address), &now, op.size)) return false;
    const uint64_t back = (now & ~op.mask) | (op.before & op.mask);
    if (!m.WriteBytes(static_cast<uintptr_t>(op.address), &back, op.size)) return false;
    RaiseDirty(m, op.dirty);
    return true;
}

// ---- The probe's change log: dwords that changed between two reads of the same object ---------------------

struct Change {
    uint32_t off = 0;
    uint32_t was = 0, now = 0;
};

inline std::vector<Change> Diff(const uint8_t* a, const uint8_t* b, size_t n, size_t most, uint32_t base = 0) {
    std::vector<Change> out;
    for (uint32_t off = base; off + 4 <= n && out.size() < most; off += 4) {
        uint32_t x = 0, y = 0;
        std::memcpy(&x, a + off, 4);
        std::memcpy(&y, b + off, 4);
        if (x != y) out.push_back({off, x, y});
    }
    return out;
}

}  // namespace rv::headhide

namespace rv::headhide {
// The probe's and the toggle's thread (HeadHide.cpp), from the loader after bridge::Start. Off without
// its switch files; reads need the bridge's player read, writes also the known build.
void Start();
}  // namespace rv::headhide
