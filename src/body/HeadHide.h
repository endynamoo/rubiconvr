#pragma once

// M3, the AC's own head out of the VR view (docs/HEAD-HIDE.md). Pure (no Windows code): the parts the
// probe and the first toggle share, over the game bridge's Memory (data reads and writes only, never the
// exe's code). Self-test: head_hide_selftest.
//
// - Names: the engine gives many of its objects a debug name, a wide string at +0x48 ("CSModelDispEntity
//   (%s).m_aabbExporter", "CSPartsModelIns(%s).locateAnimPose"; RE-NOTES / HEAD-HIDE 2). The %s of a part
//   model is its model name, and AC6's part models are named HD_M_ (head), BD_M_ (core), AM_M_ (arms),
//   LG_M_ (legs) (strings at +0x3AFAA68 on).
// - The walk: from the player (bridge::Player), breadth first through pointers to objects with a vtable in
//   the exe's .rdata (and one level through plain blocks, e.g. a vector's array), with caps.
// - The draw-parameter block: the engine's material debug panel (code +0x2355B51..+0x2356B86) edits one
//   struct with ReplaceShader +0x46, DitherFade +0x47 (bool), ShadowDitherFade +0x48 (bool),
//   CameraDitherFadeID +0x58 (int), a 128-bit "Primitive Display Mask" +0x60/+0x68, ColMul +0x70,
//   DitherFadeAlpha +0xEC (float 0..1). Where it lives is not known statically: the probe looks for that
//   shape in every part's objects, and trusts a place found the same way in three or more parts.
// - The toggle: on the head's block, dither fade on for the view, off for the shadow, alpha 0 ("fade"); or
//   the display mask cleared ("mask", which should take the shadow too: a check we have the head).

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
        for (int k = 1; k < kPartCount; ++k) r.parts += seen[k] ? 1 : 0;
        r.head = seen[static_cast<int>(Part::Head)];
    }
    out.erase(std::remove_if(out.begin(), out.end(), [](const RankedPlace& r) { return !r.head; }), out.end());
    std::stable_sort(out.begin(), out.end(), [](const RankedPlace& a, const RankedPlace& b) {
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
    for (uint32_t at : ShapeHits(own.data(), kOwnerSpan)) out.push_back({-1, at, MaskBits(own.data() + at)});
    const ImageLayout& img = m.Image();
    for (uint32_t off = 8; off + 8 <= kOwnerSpan; off += 8) {
        uint64_t p = 0;
        std::memcpy(&p, own.data() + off, 8);
        if (!PlausiblePointer(p) || img.Inside(static_cast<uintptr_t>(p)) || p == owner) continue;
        if (!m.ReadBytes(static_cast<uintptr_t>(p), hop.data(), kHopSpan)) continue;
        for (uint32_t at : ShapeHits(hop.data(), kHopSpan))
            out.push_back({static_cast<int32_t>(off), at, MaskBits(hop.data() + at)});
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

// The probe's switch file: words "depth <n>", "nodes <n>", "span <hex>", "rootspan <hex>"; empty: the
// defaults (WalkLimits).
inline WalkLimits ParseProbeConfig(const std::string& text, std::string* error) {
    WalkLimits lim;
    std::vector<std::string> w;
    std::string cur;
    for (char ch : text) {
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            if (!cur.empty()) w.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(static_cast<char>((ch >= 'A' && ch <= 'Z') ? ch - 'A' + 'a' : ch));
        }
    }
    if (!cur.empty()) w.push_back(cur);
    error->clear();
    for (size_t i = 0; i < w.size(); ++i) {
        const std::string& k = w[i];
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
    return lim;
}

// ---- The toggle's switch file --------------------------------------------------------------------------

enum class HideMode : uint8_t { Fade, Mask, Raw };

struct HideConfig {
    HideMode mode = HideMode::Fade;
    float alpha = 0.0f;      // fade: DitherFadeAlpha
    bool allParts = false;   // every part, not just the head (to see the whole AC go: the field is right)
    bool placeGiven = false; // "place <hop|-> <at>": use this place, not the ranked one
    CtxPlace place;
    // raw <hexoff> <u8|u32|f32> <value>: one field of the head's owner object
    uint32_t rawOff = 0;
    uint8_t rawSize = 0;
    uint32_t rawBits = 0;
    std::string error;       // a word not understood ("" when all were)
};

inline constexpr uint32_t kMostRawOffset = 0x400;

// Words separated by spaces or new lines: fade | mask | alpha <0..1> | all | place <hop|-> <at> |
// raw <hexoff> <u8|u32|f32> <value>. Empty: fade, the head only, the ranked place.
inline HideConfig ParseHideConfig(const std::string& text) {
    HideConfig c;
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
    for (size_t i = 0; i < w.size(); ++i) {
        const std::string& k = w[i];
        if (k == "fade") {
            c.mode = HideMode::Fade;
        } else if (k == "mask") {
            c.mode = HideMode::Mask;
        } else if (k == "all") {
            c.allParts = true;
        } else if (k == "alpha" && i + 1 < w.size()) {
            const float a = std::strtof(w[++i].c_str(), nullptr);
            if (a >= 0.0f && a <= 1.0f) c.alpha = a;
            else c.error = "alpha must be 0..1";
        } else if (k == "place" && i + 2 < w.size()) {
            uint32_t hop = 0, at = 0;
            const std::string& h = w[++i];
            const bool hopOk = h == "-" || ParseHex(h, &hop);
            if (hopOk && ParseHex(w[++i], &at) && at < kMostRawOffset && (at & 7) == 0) {
                c.placeGiven = true;
                c.place.hop = h == "-" ? -1 : static_cast<int32_t>(hop);
                c.place.at = at;
            } else {
                c.error = "place <hop|-> <at> (hex, at 8-aligned under 0x400)";
            }
        } else if (k == "raw" && i + 3 < w.size()) {
            uint32_t off = 0;
            const std::string& type = w[i + 2];
            const std::string& val = w[i + 3];
            i += 3;
            if (!ParseHex(w[i - 2], &off) || off >= kMostRawOffset) {
                c.error = "raw offset must be hex under 0x400";
                continue;
            }
            c.mode = HideMode::Raw;
            c.rawOff = off;
            if (type == "u8" || type == "u32") {
                uint32_t v = 0;
                if (!ParseHex(val, &v)) {
                    c.error = "raw value must be hex";
                    continue;
                }
                c.rawSize = type == "u8" ? 1 : 4;
                c.rawBits = type == "u8" ? (v & 0xFF) : v;
            } else if (type == "f32") {
                const float f = std::strtof(val.c_str(), nullptr);
                c.rawSize = 4;
                std::memcpy(&c.rawBits, &f, 4);
            } else {
                c.error = "raw type must be u8, u32 or f32";
            }
            if (c.rawSize && (off % c.rawSize)) c.error = "raw offset not aligned to its size";
        } else {
            c.error = "unknown word '" + k + "'";
        }
    }
    return c;
}

// ---- The writes ------------------------------------------------------------------------------------------

// One field the toggle owns: where, the game's value before (restored at the end), ours.
struct WriteOp {
    uint64_t object = 0;   // the object holding it, and its vtable (checked before every write)
    uint64_t vtable = 0;
    uint64_t address = 0;
    uint8_t size = 0;      // 1, 4 or 8
    uint64_t before = 0;
    uint64_t ours = 0;
    const char* what = "";
};

// The fields for a block at `block` in `object` (vtable `vt`), from the block's current bytes.
inline std::vector<WriteOp> OpsForBlock(const HideConfig& c, uint64_t object, uint64_t vt, uint64_t block,
                                        const uint8_t* bytes) {
    std::vector<WriteOp> ops;
    auto add = [&](uint32_t off, uint8_t size, uint64_t ours, const char* what) {
        WriteOp op;
        op.object = object;
        op.vtable = vt;
        op.address = block + off;
        op.size = size;
        std::memcpy(&op.before, bytes + off, size);
        op.ours = ours;
        op.what = what;
        ops.push_back(op);
    };
    if (c.mode == HideMode::Fade) {
        uint32_t bits = 0;
        std::memcpy(&bits, &c.alpha, 4);
        add(ctx::kDitherFade, 1, 1, "DitherFade");
        add(ctx::kShadowDitherFade, 1, 0, "ShadowDitherFade");
        add(ctx::kDitherFadeAlpha, 4, bits, "DitherFadeAlpha");
    } else if (c.mode == HideMode::Mask) {
        add(ctx::kDispMaskLo, 8, 0, "DispMask 0-63");
        add(ctx::kDispMaskHi, 8, 0, "DispMask 64-127");
    }
    return ops;
}

// The raw field on the owner itself.
inline WriteOp RawOp(const HideConfig& c, uint64_t object, uint64_t vt, const uint8_t* ownerBytes) {
    WriteOp op;
    op.object = object;
    op.vtable = vt;
    op.address = object + c.rawOff;
    op.size = c.rawSize;
    std::memcpy(&op.before, ownerBytes + c.rawOff, c.rawSize);
    op.ours = c.rawBits;
    op.what = "raw";
    return op;
}

struct HoldStats {
    uint64_t writes = 0;
    uint64_t reverted = 0;  // found changed back by the game before our next write
    uint64_t refused = 0;   // the bridge refused, or the object's vtable changed
};

// Writes `op` if needed: reads the field first (a change since our last write counts as reverted).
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
    if (now == op.ours) return true;
    if (!first) ++st->reverted;
    if (!m.WriteBytes(static_cast<uintptr_t>(op.address), &op.ours, op.size)) {
        ++st->refused;
        return false;
    }
    ++st->writes;
    return true;
}

// Puts the game's value back, if the object is still there and still of its class.
inline bool Restore(Memory& m, const WriteOp& op) {
    if (!m.HasVtable(op.object, op.vtable)) return false;
    return m.WriteBytes(static_cast<uintptr_t>(op.address), &op.before, op.size);
}

// ---- The probe's change log: dwords that changed between two reads of the same object ---------------------

struct Change {
    uint32_t off = 0;
    uint32_t was = 0, now = 0;
};

inline std::vector<Change> Diff(const uint8_t* a, const uint8_t* b, size_t n, size_t most) {
    std::vector<Change> out;
    for (uint32_t off = 0; off + 4 <= n && out.size() < most; off += 4) {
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
