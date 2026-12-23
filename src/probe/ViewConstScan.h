#pragma once

// Native stereo, step 1 (docs/NATIVE-STEREO-RESEARCH.md section 8b): where the game's VIEW CONSTANTS live
// on the GPU side. The probe (render/NsProbe.cpp) keeps the main camera's world matrix for the last
// frames (CSCamera cam0, data reads) and scans every CPU-visible buffer the game made (upload heaps, mapped
// by the probe) for numbers only a view constant built from that camera would hold. Pure (no Windows or D3D
// code): tests/ns_viewconst_selftest.cpp.
//
// The camera (run6, [live]): a row-vector world matrix W, rows R (right), U (up), F (forward), P (position).
// Its view matrix V = W^-1: the 3x3 part transposed, row 3 T = (-P.R, -P.U, -P.F). A shader constant holds
// V, W, or the view-projection VP = V x Proj, stored as rows or transposed (HLSL's column-major packing).
// What survives every one of those, whatever the projection (its jitter, reversed-Z, the FOV):
//   - P, the camera's position (W's row 3, and camera-relative shaders' "camera position" vector);
//   - T, V's translation row;
//   - R and F, the axes (W's rows; V's columns when V is stored transposed);
//   - VP's w column = V's z column = (F.x, F.y, F.z, T.z): a perspective projection copies view z into w.
// Each is looked for as three floats next to each other (a row) and three floats 4 apart (a column of a
// 4x4 stored the other way). Zero-ish triples are skipped (camera-relative data would match anything).

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace rv::probe::viewconst {

enum Kind : uint8_t {
    kPosition = 0,  // P
    kTranslation,   // T = V's row 3
    kRight,         // R
    kForward,       // F (also VP's w column)
    kKindCount,
};

inline const char* KindName(uint8_t k) {
    switch (k) {
        case kPosition: return "camera position";
        case kTranslation: return "view translation";
        case kRight: return "camera right axis";
        case kForward: return "camera forward axis / VP's w column";
    }
    return "?";
}

struct Signature {
    float v[3] = {};
    uint8_t kind = 0;
    uint8_t stride = 1;  // 1: a row (contiguous); 4: a column of a 4x4 stored the other way
    uint16_t age = 0;    // which camera of the history (0: the newest)
};

// W as 16 floats, rows R, U, F, P (the camera object's +0x10).
inline void AddSignatures(const float w[16], uint16_t age, std::vector<Signature>* out) {
    const float* r = w;
    const float* u = w + 4;
    const float* f = w + 8;
    const float* p = w + 12;
    const float t[3] = {-(p[0] * r[0] + p[1] * r[1] + p[2] * r[2]), -(p[0] * u[0] + p[1] * u[1] + p[2] * u[2]),
                        -(p[0] * f[0] + p[1] * f[1] + p[2] * f[2])};
    auto add = [&](const float* v, uint8_t kind) {
        if (std::fabs(v[0]) + std::fabs(v[1]) + std::fabs(v[2]) < 0.05f) return;  // too common to mean anything
        for (uint8_t stride : {uint8_t{1}, uint8_t{4}}) {
            Signature s;
            std::memcpy(s.v, v, sizeof(s.v));
            s.kind = kind;
            s.stride = stride;
            s.age = age;
            out->push_back(s);
        }
    };
    add(p, kPosition);
    add(t, kTranslation);
    add(r, kRight);
    add(f, kForward);
}

// The tolerance for a value: unit axes to 2e-4, positions to 1e-3 relative (float32 rounding of a value
// computed on the CPU from the same camera, or a frame's small motion that is not in the history).
inline float Tolerance(uint8_t kind, float v) {
    if (kind == kRight || kind == kForward) return 2e-4f;
    return 1e-3f * std::max(1.0f, std::fabs(v));
}

inline bool Near(float a, float b, float tol) { return std::fabs(a - b) <= tol; }

struct Hit {
    size_t offset = 0;  // bytes from the blob's start, the first float of the triple
    uint8_t kind = 0;
    uint8_t stride = 1;
    uint16_t age = 0;
};

// The signatures sorted by their first value, for the scan's range search.
class Matcher {
public:
    explicit Matcher(std::vector<Signature> sigs) : sigs_(std::move(sigs)) {
        std::sort(sigs_.begin(), sigs_.end(), [](const Signature& a, const Signature& b) { return a.v[0] < b.v[0]; });
        first_.reserve(sigs_.size());
        for (const Signature& s : sigs_) first_.push_back(s.v[0]);
    }

    size_t Size() const { return sigs_.size(); }

    // Every hit in `floats` (count floats, the blob's start at float 0; `base` added to each offset).
    // Stops after `maxHits`.
    void Scan(const float* floats, size_t count, size_t base, std::vector<Hit>* hits, size_t maxHits) const {
        if (sigs_.empty()) return;
        for (size_t i = 0; i < count; ++i) {
            const float x = floats[i];
            if (!(std::fabs(x) < 1e7f)) continue;  // NaN, infinity, huge
            const float window = 1e-3f * std::max(1.0f, std::fabs(x)) + 2e-4f;
            auto it = std::lower_bound(first_.begin(), first_.end(), x - window);
            for (; it != first_.end() && *it <= x + window; ++it) {
                const Signature& s = sigs_[static_cast<size_t>(it - first_.begin())];
                const size_t last = i + 2 * s.stride;
                if (last >= count) continue;
                if (!Near(x, s.v[0], Tolerance(s.kind, s.v[0])) ||
                    !Near(floats[i + s.stride], s.v[1], Tolerance(s.kind, s.v[1])) ||
                    !Near(floats[i + 2 * s.stride], s.v[2], Tolerance(s.kind, s.v[2])))
                    continue;
                Hit h;
                h.offset = base + i * sizeof(float);
                h.kind = s.kind;
                h.stride = s.stride;
                h.age = s.age;
                hits->push_back(h);
                if (hits->size() >= maxHits) return;
                break;  // one hit per float
            }
        }
    }

private:
    std::vector<Signature> sigs_;
    std::vector<float> first_;
};

// A buffer's hits summed up, for the report: which kinds, the lowest offset, the newest camera.
struct BufferHits {
    uint64_t va = 0;
    uint64_t size = 0;
    uint32_t count[kKindCount] = {};
    uint32_t total = 0;
    size_t firstOffset = SIZE_MAX;
    uint16_t newestAge = 0xFFFF;

    int Kinds() const {
        int k = 0;
        for (uint32_t c : count) k += c ? 1 : 0;
        return k;
    }
    void Add(const Hit& h) {
        ++count[h.kind];
        ++total;
        firstOffset = std::min(firstOffset, h.offset);
        newestAge = std::min(newestAge, h.age);
    }
};

// The best candidates first: more kinds (a whole view block matches several), then the newest camera, then
// more hits.
inline void RankBuffers(std::vector<BufferHits>* list) {
    std::sort(list->begin(), list->end(), [](const BufferHits& a, const BufferHits& b) {
        if (a.Kinds() != b.Kinds()) return a.Kinds() > b.Kinds();
        if (a.newestAge != b.newestAge) return a.newestAge < b.newestAge;
        return a.total > b.total;
    });
}

// A constant buffer view the game made over [loc, loc + size).
struct Cbv {
    uint64_t loc = 0;
    uint32_t size = 0;
};

// The CBVs covering address `va`: how many, and the most recent one's start and size.
struct CbvCover {
    uint32_t count = 0;
    uint64_t loc = 0;
    uint32_t size = 0;
};

inline CbvCover CoverOf(const std::vector<Cbv>& cbvs, uint64_t va) {
    CbvCover c;
    for (const Cbv& v : cbvs) {
        if (va >= v.loc && va < v.loc + v.size) {
            ++c.count;
            c.loc = v.loc;
            c.size = v.size;
        }
    }
    return c;
}

}  // namespace rv::probe::viewconst
