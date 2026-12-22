#pragma once

// M3, the AC's own head out of the view at the DRAW level (docs/HEAD-HIDE.md 9, route (b)). The entity's
// fields did not hide it in play (run41/42), so this route needs no field of the game's: the list mirror's
// detours in D3D12Core.dll (render/ListMirror.cpp) see every draw the game records, and a draw that is not
// forwarded is not drawn, in the game's own list (the left eye) and in its mirror (the right eye) alike.
//
// Which draws are the head's: a draw is known by its index buffer's GPU address, its index count and its
// first index (its KEY). While the AC eyes' gate is on, a few draws a pass are LOOKED AT: the constant
// buffers bound for them (root CBVs, and the first CBVs of the root tables) are read from the game's upload
// memory (the probe's own mapping) and searched for a world matrix; one whose translation lies within
// `radius` of the AC's 'Head' bone (body/AcEyes.h) is a hit. A key that hits in 3 of 4 looks is the head's;
// the verdict is kept per key, so a draw costs one table look-up. The camera sits AT the head bone, so its own
// matrices are never an object's: a translation equal to a camera position the mod or the game wrote lately
// is left out, and so is any place that is within the radius in most draws' constants.
//
// Where they are skipped: only in passes that draw the view WITH a depth target (colour and depth, or depth
// only in the screen's proportions); a depth-only pass at another shape is a shadow map and keeps the head,
// so its shadow stays (`shadows hide` skips there too); a pass with no depth target (post-processing, the
// HUD) is never looked at, so a full-screen pass can never be taken for the head.
//
// Words in rubiconvr_head_hide.txt (re-read live; the entity words of body/HeadHide.h share the file):
//   learn                 once a second, the nearest keys in rubiconvr.log (count, index buffer, distance)
//   draws on|off          skip the head's draws (off by default)
//   radius <m>            0.05..20, default 1.2
//   shadows keep|hide     default keep
//   key <hex ib> <count>  a key skipped whatever its matrix (up to 16; from the learn log)
//   keep <hex ib> <count> a key never skipped (up to 16: something else the radius catches)
// Never active while the AC eyes' gate is off (the garage, menus), and only with native stereo's hooks
// (rubiconvr_native.txt): without the list mirror nothing here runs.
//
// This header is pure (no Windows, no D3D12): draw_hide_selftest.

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "nstereo/ReplayPlan.h"

namespace rv::drawhide {

struct P3 {
    float x = 0, y = 0, z = 0;
};
inline float Dist(P3 a, P3 b) {
    const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// ---- The switch file's words -----------------------------------------------------------------------------

inline constexpr float kDefaultRadius = 1.2f;
inline constexpr size_t kMostForced = 16;

struct ForcedKey {
    uint64_t ib = 0;
    uint32_t count = 0;
    bool operator==(const ForcedKey& o) const { return ib == o.ib && count == o.count; }
};

struct Config {
    bool learn = false;
    bool draws = false;
    bool hideShadows = false;
    float radius = kDefaultRadius;
    std::vector<ForcedKey> forced;
    std::vector<ForcedKey> kept;  // never skipped
    std::string error;  // a draw word not understood ("" when all were)
    std::string rest;   // the file's other words, for the entity toggle (HeadHide.h ParseHideConfig)
    bool Active() const { return learn || draws; }
    // The same matching (the verdicts kept so far still hold).
    bool SameMatching(const Config& o) const { return radius == o.radius && forced == o.forced && kept == o.kept; }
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

// The draw words are taken out; every other word goes to `rest` in order (the entity toggle reads those).
inline Config ParseConfig(const std::string& text) {
    Config c;
    const std::vector<std::string> w = Words(text);
    auto keep = [&](const std::string& s) { c.rest += (c.rest.empty() ? "" : " ") + s; };
    for (size_t i = 0; i < w.size(); ++i) {
        const std::string& k = w[i];
        const bool more = i + 1 < w.size();
        if (k == "learn") {
            c.learn = true;
        } else if (k == "draws") {
            if (more && (w[i + 1] == "on" || w[i + 1] == "off")) c.draws = w[++i] == "on";
            else c.error = "draws on|off";
        } else if (k == "shadows") {
            if (more && (w[i + 1] == "keep" || w[i + 1] == "hide")) c.hideShadows = w[++i] == "hide";
            else c.error = "shadows keep|hide";
        } else if (k == "radius") {
            char* end = nullptr;
            const float r = more ? std::strtof(w[i + 1].c_str(), &end) : 0.0f;
            if (more && end && !*end && r >= 0.05f && r <= 20.0f) c.radius = r;
            else c.error = "radius must be 0.05..20 (metres)";
            if (more) ++i;
        } else if (k == "key" || k == "keep") {
            // key|keep <hex index buffer> <index count>
            std::vector<ForcedKey>& list = k == "key" ? c.forced : c.kept;
            char *e1 = nullptr, *e2 = nullptr;
            const bool two = i + 2 < w.size();
            const uint64_t ib = two ? std::strtoull(w[i + 1].c_str(), &e1, 16) : 0;
            const unsigned long n = two ? std::strtoul(w[i + 2].c_str(), &e2, 10) : 0;
            if (two && e1 && !*e1 && e2 && !*e2 && ib && n && list.size() < kMostForced)
                list.push_back({ib, static_cast<uint32_t>(n)});
            else c.error = two ? k + " <hex index buffer> <index count> (at most 16)" : k + " needs two values";
            i += two ? 2 : (w.size() - i - 1);
        } else {
            keep(k);
        }
    }
    return c;
}

// ---- A world matrix in a draw's constants -----------------------------------------------------------------

// How 16 (or 12) floats hold a rigid transform. The game's buffers hold both conventions (run42's dump: the
// camera's world as rows R, U, F, P; its view with the translation in the fourth column).
enum Form : uint8_t {
    kRows = 0,   // row vectors: rows X, Y, Z, T; the fourth column (0, 0, 0, 1)
    kCols = 1,   // column vectors: the translation is the fourth column; the fourth row (0, 0, 0, 1)
    kCols3 = 2,  // a float3x4: three rows (axis | translation), other data after them
    kForms = 3,
};
inline const char* FormText(int f) {
    return f == kRows ? "rows" : f == kCols ? "cols" : f == kCols3 ? "3 rows" : "?";
}

inline bool Finite3(const float* v) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }
inline float Dot3(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// Three axes of a rotation with a scale: finite, each 0.01..100 long, at right angles (to 5 %). A projection,
// a view-projection or colour data fail this.
inline bool Axes(const float* a, const float* b, const float* c) {
    if (!Finite3(a) || !Finite3(b) || !Finite3(c)) return false;
    const float la = Dot3(a, a), lb = Dot3(b, b), lc = Dot3(c, c);
    const auto ok = [](float l) { return l >= 1e-4f && l <= 1e4f; };
    if (!ok(la) || !ok(lb) || !ok(lc)) return false;
    const auto square = [](float d, float l1, float l2) { return d * d <= 0.0025f * l1 * l2; };
    return square(Dot3(a, b), la, lb) && square(Dot3(a, c), la, lc) && square(Dot3(b, c), lb, lc);
}

inline bool Near(float v, float want) { return std::fabs(v - want) <= 1e-4f; }

// The transform at `m` (`left` floats readable from there) in `form`: its translation. False: not one. A
// translation of exactly (0, 0, 0) is refused (an identity, or the same floats read in the other convention).
inline bool TransformAt(const float* m, size_t left, int form, P3* t) {
    if (left < 12 || !Axes(m, m + 4, m + 8)) return false;
    float tr[3];
    if (form == kRows) {
        if (left < 16 || !Near(m[3], 0) || !Near(m[7], 0) || !Near(m[11], 0) || !Near(m[15], 1)) return false;
        tr[0] = m[12], tr[1] = m[13], tr[2] = m[14];
    } else {
        const bool four = left >= 16 && Near(m[12], 0) && Near(m[13], 0) && Near(m[14], 0) && Near(m[15], 1);
        if ((form == kCols) != four) return false;  // with the fourth row: kCols; without: kCols3
        tr[0] = m[3], tr[1] = m[7], tr[2] = m[11];
    }
    if (!Finite3(tr) || (tr[0] == 0 && tr[1] == 0 && tr[2] == 0)) return false;
    *t = {tr[0], tr[1], tr[2]};
    return true;
}

// Every transform in `n` floats, at 16-byte steps: fn(byte offset, form, translation).
template <class F>
inline void ForEachTransform(const float* f, size_t n, F&& fn) {
    for (size_t i = 0; i + 12 <= n; i += 4) {
        for (int form = 0; form < kForms; ++form) {
            P3 t;
            if (TransformAt(f + i, n - i, form, &t)) fn(static_cast<uint32_t>(i * 4), form, t);
        }
    }
}

// ---- Places: where in the bound constants a matrix sits ------------------------------------------------

// A draw's constants come from up to 16 root CBVs and from the first kTableCbvs CBVs of up to 16 root tables.
inline constexpr int kRoots = 16;
inline constexpr int kTableCbvs = 4;
inline constexpr int kSources = kRoots + kRoots * kTableCbvs;  // 0..15: root CBV i; 16 + 4 i + k: table i's CBV k
inline constexpr uint32_t kReadBytes = 1024;                    // of each buffer, from its start
inline constexpr int kSteps = kReadBytes / 16;
inline constexpr int kPlaces = kSources * kSteps * kForms;

inline int SourceOfRoot(int root) { return root; }
inline int SourceOfTable(int root, int k) { return kRoots + root * kTableCbvs + k; }
inline int PlaceOf(int source, uint32_t offset, int form) { return (source * kSteps + static_cast<int>(offset / 16)) * kForms + form; }
inline std::string PlaceText(int place) {
    const int form = place % kForms, step = (place / kForms) % kSteps, source = place / kForms / kSteps;
    char t[64];
    if (source < kRoots) std::snprintf(t, sizeof(t), "root CBV %d +0x%X %s", source, step * 16, FormText(form));
    else
        std::snprintf(t, sizeof(t), "table %d CBV %d +0x%X %s", (source - kRoots) / kTableCbvs, (source - kRoots) % kTableCbvs,
                      step * 16, FormText(form));
    return t;
}

// A source's first looks only teach the places: a draw's verdict waits for them.
inline constexpr uint32_t kRipeLooks = 32;
inline bool Ripe(uint32_t sourceLooks) { return sourceLooks >= kRipeLooks; }
// A place that is within the radius in over half of its source's looks holds the camera (it sits on the head
// bone and is in every draw's view constants), not one object's matrix.
inline bool CommonPlace(uint32_t hits, uint32_t sourceLooks) { return Ripe(sourceLooks) && hits * 2ull > sourceLooks; }

// ---- A key's verdict -------------------------------------------------------------------------------------

inline constexpr uint32_t kMinLooks = 4;
inline constexpr uint32_t kHalveAt = 64;  // looks and hits are halved there: an old verdict can change

enum class Verdict : uint8_t { Undecided, Head, NotHead };
inline Verdict Judge(uint32_t looks, uint32_t hits) {
    if (looks < kMinLooks) return Verdict::Undecided;
    return hits * 4ull >= looks * 3ull ? Verdict::Head : Verdict::NotHead;
}

// ---- The pass a draw is in ---------------------------------------------------------------------------------

enum class Pass : uint8_t { Unknown, View, Shadow, Flat, Count };
inline const char* PassText(Pass p) {
    return p == Pass::View ? "view" : p == Pass::Shadow ? "shadow" : p == Pass::Flat ? "flat" : "unknown";
}

// From the targets bound. No depth target: a flat pass (post-processing, the HUD; never looked at). Colour and
// depth: the view (the scene, its G-buffer, a reflection). Depth only: in the screen's proportions the view's
// depth (the pre-pass, its halves), any other shape a shadow or light map (nstereo::ShadowTarget,
// NATIVE-STEREO-RESEARCH 8q); of unknown size, or no screen size yet: unknown (never skipped).
inline Pass ClassifyPass(unsigned colourTargets, bool hasDepth, bool depthKnown, uint32_t w, uint32_t h, uint32_t screenW,
                         uint32_t screenH) {
    if (!hasDepth) return colourTargets > 0 ? Pass::Flat : Pass::Unknown;
    if (colourTargets > 0) return Pass::View;
    if (!depthKnown || !screenW || !screenH) return Pass::Unknown;
    return nstereo::ShadowTarget(w, h, screenW, screenH) ? Pass::Shadow : Pass::View;
}

// Whether a head's draw is left out of a pass of this kind.
inline bool SkipIn(Pass p, bool hideShadows) { return p == Pass::View || (p == Pass::Shadow && hideShadows); }
// Whether draws in a pass of this kind are looked at at all (a kept shadow pass needs no verdicts).
inline bool Watched(Pass p, bool hideShadows) { return SkipIn(p, hideShadows); }

// ---- The head's movement ---------------------------------------------------------------------------------

// The constants a draw binds may be a frame older than the head bone just read. Looks are taken only while
// that lag (the head's speed over one frame at 45 fps) stays under a quarter of the radius, so a look never
// misses the head because the AC is boosting. `step` metres in `ms`.
inline bool Steady(float step, uint64_t ms, float radius) {
    if (ms == 0) return false;
    const float speed = step * 1000.0f / static_cast<float>(ms);
    return speed / 45.0f <= radius * 0.25f;
}

// ---- The keys' table (lock-free: the game records on several threads) ------------------------------------

inline uint64_t KeyId(uint64_t ib, uint32_t count, uint32_t first) {
    uint64_t x = ib ^ ((static_cast<uint64_t>(count) << 32 | first) * 0x9E3779B97F4A7C15ull);
    x ^= x >> 31;
    x *= 0xBF58476D1CE4E5B9ull;
    x ^= x >> 29;
    x *= 0x94D049BB133111EBull;
    x ^= x >> 32;
    return x ? x : 1;
}

inline constexpr uint8_t kFlagHead = 1, kFlagForced = 2, kFlagDecided = 4, kFlagKept = 8;
// Whether a key with these flags is left out: forced or the head's, unless kept.
inline bool SkipKey(uint8_t flags) { return (flags & (kFlagHead | kFlagForced)) && !(flags & kFlagKept); }

struct KeyStat {
    std::atomic<uint64_t> ib{0};
    std::atomic<uint32_t> count{0}, first{0};
    std::atomic<uint32_t> seen{0};                 // draws (counted only while `learn` is on)
    std::atomic<uint32_t> looks{0}, hits{0};       // halved together at kHalveAt
    std::atomic<uint32_t> allLooks{0}, blind{0};   // every look; looks that found no readable constants
    std::atomic<float> nearest{1e30f}, last{1e30f};  // metres from the head bone to the nearest matrix
    std::atomic<int32_t> place{-1};                // where the nearest one was
};

class KeyTable {
public:
    static constexpr size_t kSize = 16384;  // a power of two
    static constexpr size_t kProbe = 24;

    // The key's slot, made when new. -1: the table is full around it (the caller counts; Rebuild frees it).
    int Find(uint64_t id, bool* made = nullptr) {
        size_t at = static_cast<size_t>(id) & (kSize - 1);
        for (size_t k = 0; k < kProbe; ++k, at = (at + 1) & (kSize - 1)) {
            uint64_t have = ids_[at].load(std::memory_order_acquire);
            if (have == id) return static_cast<int>(at);
            if (have == 0) {
                if (ids_[at].compare_exchange_strong(have, id, std::memory_order_acq_rel)) {
                    used_.fetch_add(1, std::memory_order_relaxed);
                    if (made) *made = true;
                    return static_cast<int>(at);
                }
                if (have == id) return static_cast<int>(at);
            }
        }
        return -1;
    }
    uint8_t Flags(int at) const { return flags_[at].load(std::memory_order_relaxed); }
    void SetFlags(int at, uint8_t f) { flags_[at].store(f, std::memory_order_relaxed); }
    void OrFlags(int at, uint8_t f) { flags_[at].fetch_or(f, std::memory_order_relaxed); }
    KeyStat& Stat(int at) { return stats_[at]; }
    uint64_t Id(int at) const { return ids_[at].load(std::memory_order_acquire); }
    size_t Used() const { return used_.load(std::memory_order_relaxed); }

    // One look's result into the key's verdict.
    void Count(int at, bool hit) {
        KeyStat& s = stats_[at];
        uint32_t looks = s.looks.fetch_add(1, std::memory_order_relaxed) + 1;
        uint32_t hits = hit ? s.hits.fetch_add(1, std::memory_order_relaxed) + 1 : s.hits.load(std::memory_order_relaxed);
        if (looks >= kHalveAt) {
            looks /= 2;
            hits /= 2;
            s.looks.store(looks, std::memory_order_relaxed);
            s.hits.store(hits, std::memory_order_relaxed);
        }
        const Verdict v = Judge(looks, hits);
        if (v == Verdict::Undecided) return;
        uint8_t f = flags_[at].load(std::memory_order_relaxed);
        f = static_cast<uint8_t>((f & (kFlagForced | kFlagKept)) | kFlagDecided | (v == Verdict::Head ? kFlagHead : 0));
        flags_[at].store(f, std::memory_order_relaxed);
    }

    // Everything forgotten (new settings, a new sortie). Draws recorded meanwhile only miss a look.
    void Clear() {
        for (size_t i = 0; i < kSize; ++i) {
            ids_[i].store(0, std::memory_order_release);
            flags_[i].store(0, std::memory_order_relaxed);
            Reset(stats_[i]);
        }
        used_.store(0, std::memory_order_relaxed);
    }

    // The table is filling (meshes streamed in and out leave their keys behind): only the head's and the forced
    // keys are kept, with their verdicts, so the head does not flash back while the rest is learned again.
    size_t Rebuild() {
        struct Kept {
            uint64_t id, ib;
            uint32_t count, first, looks, hits;
            uint8_t flags;
        };
        std::vector<Kept> kept;
        for (size_t i = 0; i < kSize; ++i) {
            const uint8_t f = flags_[i].load(std::memory_order_relaxed);
            const uint64_t id = ids_[i].load(std::memory_order_acquire);
            if (!id || !(f & (kFlagHead | kFlagForced | kFlagKept))) continue;
            const KeyStat& s = stats_[i];
            kept.push_back({id, s.ib.load(), s.count.load(), s.first.load(), s.looks.load(), s.hits.load(), f});
        }
        Clear();
        for (const Kept& k : kept) {
            const int at = Find(k.id);
            if (at < 0) continue;
            KeyStat& s = stats_[at];
            s.ib.store(k.ib);
            s.count.store(k.count);
            s.first.store(k.first);
            s.looks.store(k.looks);
            s.hits.store(k.hits);
            flags_[at].store(k.flags, std::memory_order_relaxed);
        }
        return kept.size();
    }

private:
    static void Reset(KeyStat& s) {
        s.ib.store(0, std::memory_order_relaxed);
        s.count.store(0, std::memory_order_relaxed);
        s.first.store(0, std::memory_order_relaxed);
        s.seen.store(0, std::memory_order_relaxed);
        s.looks.store(0, std::memory_order_relaxed);
        s.hits.store(0, std::memory_order_relaxed);
        s.allLooks.store(0, std::memory_order_relaxed);
        s.blind.store(0, std::memory_order_relaxed);
        s.nearest.store(1e30f, std::memory_order_relaxed);
        s.last.store(1e30f, std::memory_order_relaxed);
        s.place.store(-1, std::memory_order_relaxed);
    }

    std::atomic<uint64_t> ids_[kSize]{};
    std::atomic<uint8_t> flags_[kSize]{};
    KeyStat stats_[kSize];
    std::atomic<size_t> used_{0};
};

// Which draws are looked at: an undecided key always; the head's keys often (they are few, and a wrong one
// hides something); any other key rarely. `drawNo`: the list's own draw counter. The frame's budget
// (kLooksPerFrame) bounds the cost whatever this says.
inline constexpr int kLooksPerFrame = 32;
inline constexpr uint32_t kRecheckHead = 16, kRecheckOther = 509;
inline bool WantsLook(uint8_t flags, uint32_t drawNo) {
    if (!(flags & kFlagDecided)) return true;
    return (drawNo % ((flags & kFlagHead) ? kRecheckHead : kRecheckOther)) == 0;
}

// ---- One look, as the pure part of the running module does it ------------------------------------------

// What the bound constants say about one draw: the nearest transform to the head that is not at a common
// place, over every block the caller feeds in.
struct Look {
    float nearest = 1e30f;
    int place = -1;
    bool anyRipe = false;    // a block from a source whose places are learned
    bool anyUnripe = false;  // a hit at a place whose source is still learning: the look is not counted
    int blocks = 0;
};

// The places' counters (the running module's are atomics of the same shape).
struct PlaceStats {
    std::atomic<uint32_t> sourceLooks[kSources]{};
    std::atomic<uint32_t> hits[kPlaces]{};
    void Clear() {
        for (auto& a : sourceLooks) a.store(0, std::memory_order_relaxed);
        for (auto& a : hits) a.store(0, std::memory_order_relaxed);
    }
};

// A translation this close to a camera position is the camera's own matrix (its world, a sky dome centred on
// it), whatever buffer it is in.
inline constexpr float kCameraSame = 0.002f;
inline constexpr size_t kMostCameras = 8;
inline bool AtCamera(P3 t, const P3* cameras, size_t n) {
    for (size_t i = 0; i < n; ++i)
        if (Dist(t, cameras[i]) <= kCameraSame) return true;
    return false;
}

// One block of a draw's constants (`n` floats read from `source`'s buffer) into the look and the places.
// `cameras`: the newest camera positions written (ours and the game's).
inline void LookAt(const float* f, size_t n, int source, P3 head, float radius, const P3* cameras, size_t nCameras,
                   PlaceStats* places, Look* look) {
    if (source < 0 || source >= kSources || n < 12) return;
    if (n > kReadBytes / 4) n = kReadBytes / 4;
    ++look->blocks;
    const uint32_t looks = places->sourceLooks[source].fetch_add(1, std::memory_order_relaxed) + 1;
    const bool ripe = Ripe(looks);
    if (ripe) look->anyRipe = true;
    ForEachTransform(f, n, [&](uint32_t offset, int form, P3 t) {
        if (AtCamera(t, cameras, nCameras)) return;
        const float d = Dist(t, head);
        const int place = PlaceOf(source, offset, form);
        uint32_t hits = places->hits[place].load(std::memory_order_relaxed);
        if (d <= radius) hits = places->hits[place].fetch_add(1, std::memory_order_relaxed) + 1;
        if (!ripe) {
            if (d <= radius) look->anyUnripe = true;
            return;
        }
        if (CommonPlace(hits, looks)) return;
        if (d < look->nearest) {
            look->nearest = d;
            look->place = place;
        }
    });
}

// The look's outcome for the key: counted or not, and as a hit or not.
inline bool Counts(const Look& l) { return l.blocks == 0 || (l.anyRipe && !l.anyUnripe); }
inline bool IsHit(const Look& l, float radius) { return l.nearest <= radius; }

// ---- The running module (render/DrawHide.cpp) ------------------------------------------------------------

// From the loader's thread: starts the module's own thread (the switch file, the gate, the log). The detours
// call in only while a draw word is in the file and the AC eyes' gate is on.
void Start();
// From the Present hook, at each real Present: the next frame's looks.
void OnPresent();

}  // namespace rv::drawhide
