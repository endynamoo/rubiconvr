#pragma once

// M3, the AC's bones as DRAWN (docs/BONE-PALETTE.md): the maths of finding the AC parts' bone palettes in the
// frame's upload memory and of rewriting chosen bones in them. Pure (no Windows, no D3D12): palette_selftest.
//
// Row vectors throughout, as BodyPose.h's Xf (p' = p x M): a palette entry of bone b is
//
//     E = IB x M_b x V            a skinned vertex: p_drawn = p_bind x E
//
//   IB   the part's inverse bind matrix of that bone: constant, and NOT known (a part can be modelled away from
//        where the assembled AC's rest pose has it)
//   M_b  the bone in the AC's model space, from the hkaPose
//   V    model space to the space the shader works in: the AC's place in the world (its turn may be half a turn
//        or a mirror from the physics module's), or nothing (the shader then has a world matrix of its own)
//
// Two proofs that a run of matrices is the AC's palette, and which bone each entry follows:
// - STANDING STILL (MatchStatic): with the skeleton's rest pose for the bind, IB x M_b x V is known. At least
//   four different bones of one run must fit; one fitting matrix, an identity or a repeated one prove nothing.
// - MOVING (Track): IB never changes, so between a first look and a later one
//       E(t) = E(0) x G_b(t),   G_b(t) = (M_b(0) V(0))^-1 x M_b(t) V(t)
//   whatever IB is. A prop, another mech and a wrong bone all fail it as soon as they move differently.
//
// The rewrite needs only what the entries themselves say (FitSpace): V = M_b^-1 x IB^-1 x E, the same from every
// entry when the pose is the one the palette was made from. So the pose is picked by how well the entries agree,
// and the AC's exact place in the drawn frame (interpolated or not) comes out of the palette. A bone put at M'_b
// in model space becomes  E' = IB x M'_b x V  (PlaceEntry): nothing of the game's own animation of it is left, so a
// solve made from another frame's pose does not shake. An entry with a movement of its own keeps that, and takes the
// change D_b = M_b^-1 x M'_b only:  E' = E x V^-1 x D_b x V  (MoveEntry).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "body/BodyPose.h"
#include "body/PerBone.h"

namespace rv::palette {

using body::Qs;
using body::Xf;
using camwrite::V3;

inline constexpr int kBones = body::kMostAcBones;
inline constexpr int kMostEntries = 256;  // entries of one palette
inline constexpr float kDeg = 57.29577951308232f;

// ---- Small matrix maths ------------------------------------------------------------------------------------

inline Xf Mul(const Xf& child, const Xf& parent) { return body::Compose(child, parent); }

// The inverse of an affine transform (any axes that are not flat). A flat one gives the identity.
inline Xf Inverse(const Xf& x) {
    using camwrite::Cross;
    using camwrite::Dot;
    const V3 c0 = Cross(x.r1, x.r2), c1 = Cross(x.r2, x.r0), c2 = Cross(x.r0, x.r1);
    const float det = Dot(x.r0, c0);
    if (!(std::fabs(det) > 1e-12f)) return Xf{};
    const float s = 1.0f / det;
    Xf out;
    out.r0 = {c0.x * s, c1.x * s, c2.x * s};
    out.r1 = {c0.y * s, c1.y * s, c2.y * s};
    out.r2 = {c0.z * s, c1.z * s, c2.z * s};
    out.t = body::ApplyDir(out, x.t) * -1.0f;
    return out;
}

// How far apart two sets of axes are: the sum of their squared differences. For two rotations `deg` apart it is
// 4 (1 - cos deg); a rotation against a mirrored one is at least 4.
inline float AxesF2(const Xf& a, const Xf& b) {
    const V3 d0 = a.r0 - b.r0, d1 = a.r1 - b.r1, d2 = a.r2 - b.r2;
    return camwrite::Dot(d0, d0) + camwrite::Dot(d1, d1) + camwrite::Dot(d2, d2);
}
inline float F2OfDeg(float deg) { return 4.0f * (1.0f - std::cos(deg / kDeg)); }
inline float DegOfF2(float f2) {
    const float c = 1.0f - f2 * 0.25f;
    return std::acos(c > 1.0f ? 1.0f : c < -1.0f ? -1.0f : c) * kDeg;
}
inline float Apart(const Xf& a, const Xf& b) { return camwrite::Len(a.t - b.t); }
inline bool Close(const Xf& a, const Xf& b, float f2, float metres) {
    const V3 d = a.t - b.t;
    if (!(camwrite::Dot(d, d) <= metres * metres)) return false;
    const V3 d0 = a.r0 - b.r0;
    if (!(camwrite::Dot(d0, d0) <= f2)) return false;
    return AxesF2(a, b) <= f2;
}
inline bool IsIdentity(const Xf& x) { return AxesF2(x, Xf{}) < 1e-6f && camwrite::Len(x.t) < 1e-4f; }

// ---- How an entry is stored --------------------------------------------------------------------------------

enum class Layout : uint8_t {
    Rows4,  // row vectors, 4x4: X 0 | Y 0 | Z 0 | T 1
    Cols4,  // column vectors, 4x4: the transpose (T in the fourth column, the last row 0 0 0 1)
    Cols3,  // column vectors, 3x4: the first three rows of that (HLSL float3x4 row_major, or float4x3)
    Rows3,  // row vectors packed: X, Y, Z, T as twelve floats
    Count,
};
inline const char* LayoutText(Layout l) {
    switch (l) {
        case Layout::Rows4: return "4x4, row vectors (X, Y, Z, T)";
        case Layout::Cols4: return "4x4, column vectors (T in the fourth column)";
        case Layout::Cols3: return "3x4, column vectors (three rows of axis | T)";
        case Layout::Rows3: return "4x3 packed, row vectors (X, Y, Z, T as 12 floats)";
        case Layout::Count: break;
    }
    return "?";
}
inline constexpr size_t FloatsOf(Layout l) { return l == Layout::Rows4 || l == Layout::Cols4 ? 16 : 12; }

inline bool Near(float v, float want) { return std::fabs(v - want) <= 1e-4f; }

// Three unit axes at right angles, right- or left-handed (a mirrored model), and a place within 100 km.
inline bool RigidAxes(const Xf& x) {
    using camwrite::Dot;
    const float a = Dot(x.r0, x.r0), b = Dot(x.r1, x.r1), c = Dot(x.r2, x.r2);
    if (!(std::fabs(a - 1) < 0.04f) || !(std::fabs(b - 1) < 0.04f) || !(std::fabs(c - 1) < 0.04f)) return false;
    if (!(std::fabs(Dot(x.r0, x.r1)) < 0.02f) || !(std::fabs(Dot(x.r0, x.r2)) < 0.02f) || !(std::fabs(Dot(x.r1, x.r2)) < 0.02f))
        return false;
    return body::Finite(x.t) && std::fabs(x.t.x) < 1e5f && std::fabs(x.t.y) < 1e5f && std::fabs(x.t.z) < 1e5f;
}

// The entry at `m`, whatever its axes are.
inline Xf Unpack(const float* m, Layout l) {
    Xf x;
    switch (l) {
        case Layout::Rows4:
            x.r0 = {m[0], m[1], m[2]}, x.r1 = {m[4], m[5], m[6]}, x.r2 = {m[8], m[9], m[10]}, x.t = {m[12], m[13], m[14]};
            break;
        case Layout::Rows3:
            x.r0 = {m[0], m[1], m[2]}, x.r1 = {m[3], m[4], m[5]}, x.r2 = {m[6], m[7], m[8]}, x.t = {m[9], m[10], m[11]};
            break;
        default:
            x.r0 = {m[0], m[4], m[8]}, x.r1 = {m[1], m[5], m[9]}, x.r2 = {m[2], m[6], m[10]}, x.t = {m[3], m[7], m[11]};
            break;
    }
    return x;
}

// Into `m`; the floats a layout does not use for it (the fourth column or row) stay as they are.
inline void Pack(const Xf& x, Layout l, float* m) {
    switch (l) {
        case Layout::Rows4:
            m[0] = x.r0.x, m[1] = x.r0.y, m[2] = x.r0.z, m[4] = x.r1.x, m[5] = x.r1.y, m[6] = x.r1.z;
            m[8] = x.r2.x, m[9] = x.r2.y, m[10] = x.r2.z, m[12] = x.t.x, m[13] = x.t.y, m[14] = x.t.z;
            break;
        case Layout::Rows3:
            m[0] = x.r0.x, m[1] = x.r0.y, m[2] = x.r0.z, m[3] = x.r1.x, m[4] = x.r1.y, m[5] = x.r1.z;
            m[6] = x.r2.x, m[7] = x.r2.y, m[8] = x.r2.z, m[9] = x.t.x, m[10] = x.t.y, m[11] = x.t.z;
            break;
        default:
            m[0] = x.r0.x, m[4] = x.r0.y, m[8] = x.r0.z, m[1] = x.r1.x, m[5] = x.r1.y, m[9] = x.r1.z;
            m[2] = x.r2.x, m[6] = x.r2.y, m[10] = x.r2.z, m[3] = x.t.x, m[7] = x.t.y, m[11] = x.t.z;
            break;
    }
}

// A rigid entry in this layout at `m` (`left` floats readable). False: not one.
inline bool LoadEntry(const float* m, size_t left, Layout l, Xf* out) {
    if (left < FloatsOf(l)) return false;
    if (l == Layout::Rows4 && !(Near(m[3], 0) && Near(m[7], 0) && Near(m[11], 0) && Near(m[15], 1))) return false;
    if (l == Layout::Cols4 && !(Near(m[12], 0) && Near(m[13], 0) && Near(m[14], 0) && Near(m[15], 1))) return false;
    const Xf x = Unpack(m, l);
    if (!RigidAxes(x)) return false;
    *out = x;
    return true;
}

// ---- Runs: arrays of rigid matrices at one stride -----------------------------------------------------------

struct Run {
    uint32_t off = 0;  // bytes from the block's start
    Layout layout = Layout::Cols3;
    uint32_t stride = 0;
    int count = 0;
};

inline int CountRun(const float* f, size_t n, size_t at, Layout l, uint32_t strideFloats) {
    int count = 0;
    Xf x;
    while (count < kMostEntries && at < n && LoadEntry(f + at, n - at, l, &x)) {
        ++count;
        at += strideFloats;
    }
    return count;
}

// Every run of `minCount` or more in `n` floats, at 16-byte steps. A run is taken in the layout and stride that
// make it longest (the 4x4 forms win a tie: a 4x4 also reads as a 3x4 every 0x40).
inline void FindRuns(const float* f, size_t n, int minCount, size_t most, std::vector<Run>* out) {
    struct Form {
        Layout layout;
        uint32_t stride;
    };
    static constexpr Form kForms[] = {
        {Layout::Rows4, 0x40}, {Layout::Cols4, 0x40}, {Layout::Cols3, 0x30}, {Layout::Cols3, 0x40}, {Layout::Rows3, 0x30}};
    for (size_t i = 0; i + 12 <= n && out->size() < most;) {
        // Every layout starts with a unit axis in its first three floats: most steps end here.
        const float len = f[i] * f[i] + f[i + 1] * f[i + 1] + f[i + 2] * f[i + 2];
        if (!(len > 0.96f && len < 1.04f)) {
            i += 4;
            continue;
        }
        Run best;
        for (const Form& form : kForms) {
            const int c = CountRun(f, n, i, form.layout, form.stride / 4);
            if (c > best.count) best = {static_cast<uint32_t>(i * 4), form.layout, form.stride, c};
        }
        if (best.count < 1) {
            i += 4;
            continue;
        }
        if (best.count >= minCount) out->push_back(best);
        i += static_cast<size_t>(best.count) * (best.stride / 4);
    }
}

// How many different matrices there are (4 degrees or 5 cm apart), counted to `most`.
inline int CountKinds(const std::vector<Xf>& e, int most = 24) {
    std::vector<Xf> kinds;
    for (const Xf& x : e) {
        bool fresh = true;
        for (const Xf& k : kinds) fresh &= !Close(k, x, F2OfDeg(4.0f), 0.05f);
        if (fresh) kinds.push_back(x);
        if (static_cast<int>(kinds.size()) >= most) break;
    }
    return static_cast<int>(kinds.size());
}

// The entries of a run.
inline void LoadRun(const float* f, size_t n, const Run& r, std::vector<Xf>* out) {
    out->clear();
    for (int i = 0; i < r.count; ++i) {
        const size_t at = r.off / 4 + static_cast<size_t>(i) * (r.stride / 4);
        if (at + FloatsOf(r.layout) > n) break;
        out->push_back(Unpack(f + at, r.layout));
    }
}

// ---- A pose, and the spaces a palette can be in --------------------------------------------------------------

struct PoseHead {
    uint64_t frame = 0;  // a counter of the snapshots
    int64_t qpc = 0;
    int n = 0;           // bones
    float speed = 0;     // the AC's, metres a second (from the last snapshot)
    float turn = 0;      // degrees a second
    bool hasCam = false;
    V3 cam;              // the camera's place (for a camera-relative palette)
    Xf world;            // the physics module: its quaternion and its position (the model's origin)
};
struct Pose : PoseHead {
    body::PerBone<Xf> model;  // its `n` bones; what is behind them is nothing
    Pose() = default;
    Pose(const Pose& o) : PoseHead(o) { model.Take(o.model, o.n); }
    Pose& operator=(const Pose& o) {
        PoseHead::operator=(o);
        if (this != &o) model.Take(o.model, o.n);
        return *this;
    }
};

enum class Space : uint8_t {
    World,         // V = the module's matrix
    WorldTurned,   // the model turned half a turn about its up axis first (its front is -Z [live, run51])
    WorldMirrorX,  // ... or mirrored left to right
    WorldMirrorZ,  // ... or front to back
    Model,         // V = nothing: the shader has the world matrix
    CamTurned,     // WorldTurned less the camera's place
    CamWorld,      // World less the camera's place
    Found,         // V = a fixed turn found by RecoverSpace, then the module's matrix
    Count,
};
inline constexpr int kSpaces = static_cast<int>(Space::Count);
inline const char* SpaceText(Space s) {
    switch (s) {
        case Space::World: return "world space (the physics module's matrix)";
        case Space::WorldTurned: return "world space (the model turned 180 deg, then the module's matrix)";
        case Space::WorldMirrorX: return "world space (the model mirrored left-right, then the module's matrix)";
        case Space::WorldMirrorZ: return "world space (the model mirrored front-back, then the module's matrix)";
        case Space::Model: return "model space (the draw has a world matrix of its own)";
        case Space::CamTurned: return "camera-relative (the model turned 180 deg, the module's matrix, less the camera)";
        case Space::CamWorld: return "camera-relative (the module's matrix, less the camera)";
        case Space::Found: return "world space (the model turned by the turn found, then the module's matrix)";
        case Space::Count: break;
    }
    return "?";
}

// V for a pose. `found`: Space::Found's own turn.
inline Xf TurnOf(Space s, const Xf& found) {  // the model against the module
    Xf c;
    if (s == Space::WorldTurned || s == Space::CamTurned) c.r0 = {-1, 0, 0}, c.r2 = {0, 0, -1};
    if (s == Space::WorldMirrorX) c.r0 = {-1, 0, 0};
    if (s == Space::WorldMirrorZ) c.r2 = {0, 0, -1};
    if (s == Space::Found) c = found;
    return c;
}
inline Xf SpaceXf(Space s, const Pose& p, const Xf& found) {
    if (s == Space::Model) return Xf{};
    Xf v = Mul(TurnOf(s, found), p.world);
    if (s == Space::CamTurned || s == Space::CamWorld) v.t = v.t - p.cam;
    return v;
}
inline bool SpaceUsable(Space s, const Pose& p, bool haveFound) {
    if (s == Space::Found) return haveFound;
    if (s == Space::CamTurned || s == Space::CamWorld) return p.hasCam;
    return true;
}

// The theory in one line (the tests, and what a first look expects): E for a bone.
inline Xf Predict(const Xf& inverseBind, const Xf& bone, const Xf& v) { return Mul(Mul(inverseBind, bone), v); }

// Whether the AC moved between two snapshots enough to be new evidence: some bone 2 degrees or 10 cm.
inline bool PoseMoved(const Pose& a, const Pose& b, float deg = 2.0f, float metres = 0.10f) {
    if (a.n != b.n) return true;
    const float f2 = F2OfDeg(deg);
    if (!Close(a.world, b.world, f2, metres)) return true;
    for (int i = 0; i < a.n; ++i)
        if (!Close(a.model[i], b.model[i], f2, metres)) return true;
    return false;
}
// Still enough for a first look: a snapshot a few milliseconds off the drawn frame then makes no difference.
inline bool Quiet(const Pose& p) { return p.speed < 0.5f && p.turn < 5.0f; }
// Whether a pose is one the game has finished. It blends its animations in the same arrays: until the last step every
// place and scale is a weighted sum (run58: 1.5 to 11.8 times too large in 8 of 10 looks at the camera write) while the
// turns are unit length already. `line`: the bones from the hands and the head down to the root, which must all be whole
// (none of the AC's bones is scaled); of the others one in ten may not be.
inline bool WholeBone(const Qs& x) {
    if (!body::PlausibleQs(x)) return false;
    const float q = x.q.x * x.q.x + x.q.y * x.q.y + x.q.z * x.q.z + x.q.w * x.q.w;
    return std::fabs(q - 1.0f) < 0.01f && std::fabs(x.s.x - 1) < 0.01f && std::fabs(x.s.y - 1) < 0.01f && std::fabs(x.s.z - 1) < 0.01f;
}
inline bool WholePose(const Qs* pose, int n, const std::vector<uint8_t>& line) {
    int torn = 0;
    for (int i = 0; i < n; ++i) {
        if (WholeBone(pose[i])) continue;
        if (static_cast<size_t>(i) < line.size() && line[i]) return false;
        ++torn;
    }
    return torn * 10 <= n;
}
// Those bones by name.
inline std::vector<uint8_t> LineToRoot(const std::vector<std::string>& names, const std::vector<int16_t>& parents) {
    const int n = static_cast<int>(std::min(names.size(), parents.size()));
    std::vector<uint8_t> line(static_cast<size_t>(n), 0);
    for (int i = 0; i < n; ++i) {
        if (names[i] != "L_Hand" && names[i] != "R_Hand" && names[i] != "Head") continue;
        for (int b = i, guard = 0; b >= 0 && b < n && guard <= n; b = parents[b], ++guard) line[b] = 1;
    }
    return line;
}

// Slow enough for a later one.
inline bool Slow(const Pose& p) { return p.speed < 6.0f && p.turn < 60.0f; }

// Whether a run's entries put a body at the AC: the image of the model's origin or of its middle (6 m up) lies
// within `metres` of the AC's middle, for 7 entries of 10; or (`modelToo`) near the origin: a palette in model space.
inline bool NearAc(const std::vector<Xf>& e, const Pose& p, bool modelToo = true, float metres = 14.0f) {
    if (e.empty()) return false;
    const V3 mid = p.world.t + V3{0, 6, 0};
    size_t world = 0, model = 0;
    for (const Xf& x : e) {
        const V3 a = x.t, b = body::Apply(x, V3{0, 6, 0});
        if (camwrite::Len(a - mid) < metres || camwrite::Len(b - mid) < metres) ++world;
        if (camwrite::Len(b - V3{0, 6, 0}) < metres) ++model;
    }
    return world * 10 >= e.size() * 7 || (modelToo && model * 10 >= e.size() * 7);
}

// Bones as bits.
struct BoneSet {
    uint64_t w[kBones / 64] = {};
    void Add(int b) {
        if (b >= 0 && b < kBones) w[b >> 6] |= 1ull << (b & 63);
    }
    bool Has(int b) const { return b >= 0 && b < kBones && ((w[b >> 6] >> (b & 63)) & 1); }
    int Count() const {
        int n = 0;
        for (uint64_t v : w)
            for (; v; v &= v - 1) ++n;
        return n;
    }
};

// ---- Standing still: the rest pose for the bind ----------------------------------------------------------------

inline constexpr float kStaticDeg = 1.0f;
inline constexpr float kExactMetres = 0.03f;

struct StaticMatch {
    Space space = Space::Count;
    int matched = 0;   // entries whose turn is some bone's
    int distinct = 0;  // ... different matrices among them (2 degrees apart)
    int exact = 0;     // ... whose place is that bone's too, to 3 cm
    int exactDistinct = 0;
    std::vector<int16_t> bone;  // each entry's best bone (-1: none)
    std::vector<BoneSet> set;   // every bone that fits it as well (to 1 cm): they lie alike in this pose
    // Enough of one run to be the AC's: four different bones, seven entries of ten.
    bool Turns(int n) const { return distinct >= 4 && matched * 10 >= n * 7; }
    bool Exact(int n) const { return exactDistinct >= 4 && exact * 10 >= n * 7; }
};

// The run against IB = the rest pose's inverse. `refInv`: each bone's inverse rest matrix in model space.
inline StaticMatch MatchStatic(const std::vector<Xf>& e, const Pose& p, const Xf* refInv, Space s, const Xf& found) {
    StaticMatch m;
    m.space = s;
    m.bone.assign(e.size(), -1);
    m.set.assign(e.size(), BoneSet{});
    const Xf v = SpaceXf(s, p, found);
    static thread_local std::vector<Xf> want;
    want.resize(static_cast<size_t>(p.n));
    for (int b = 0; b < p.n; ++b) want[b] = Predict(refInv[b], p.model[b], v);
    const float tol = F2OfDeg(kStaticDeg), apart = F2OfDeg(2.0f);
    std::vector<int> kinds, exactKinds;  // entries that stand for the different matrices matched
    for (size_t i = 0; i < e.size(); ++i) {
        float bestM = 1e30f;
        for (int b = 0; b < p.n; ++b) {
            const V3 d0 = e[i].r0 - want[b].r0;
            if (!(camwrite::Dot(d0, d0) <= tol) || !(AxesF2(e[i], want[b]) <= tol)) continue;
            const float m1 = Apart(e[i], want[b]);
            if (m1 < bestM) {
                bestM = m1;
                m.bone[i] = static_cast<int16_t>(b);
            }
        }
        if (m.bone[i] < 0) continue;
        ++m.matched;
        for (int b = 0; b < p.n; ++b)
            if (Close(e[i], want[b], tol, bestM + 0.01f)) m.set[i].Add(b);
        const bool plain = IsIdentity(e[i]);  // an unused entry in a palette in model space
        auto add = [&](std::vector<int>* list) {
            if (plain) return;
            for (int k : *list)
                if (AxesF2(e[k], e[i]) < apart) return;
            list->push_back(static_cast<int>(i));
        };
        add(&kinds);
        if (bestM <= kExactMetres) {
            ++m.exact;
            add(&exactKinds);
        }
    }
    m.distinct = static_cast<int>(kinds.size());
    m.exactDistinct = static_cast<int>(exactKinds.size());
    return m;
}

// The best space for the run, the exact ones first. Not Turns and not Exact: nothing fits standing still.
inline StaticMatch MatchStaticAny(const std::vector<Xf>& e, const Pose& p, const Xf* refInv, const Xf& found, bool haveFound) {
    StaticMatch best;
    for (int s = 0; s < kSpaces; ++s) {
        if (!SpaceUsable(static_cast<Space>(s), p, haveFound)) continue;
        StaticMatch m = MatchStatic(e, p, refInv, static_cast<Space>(s), found);
        if (best.space == Space::Count || m.exactDistinct > best.exactDistinct ||
            (m.exactDistinct == best.exactDistinct && m.distinct > best.distinct))
            best = std::move(m);
    }
    return best;
}

// With no space assumed: the turn V that makes the most different entries fit SOME bone's turn (rest pose for the
// bind). One entry against each bone gives a V to try; the others vote. `turn`: what comes before the module's
// matrix (V = turn x world), its axes only. Returns the different entries that agree (0: none tried).
inline int RecoverSpace(const std::vector<Xf>& e, const Pose& p, const Xf* refInv, Xf* turn) {
    const float apart = F2OfDeg(4.0f), tol = F2OfDeg(1.2f);
    std::vector<Xf> kinds;
    for (const Xf& x : e) {
        bool fresh = true;
        for (const Xf& k : kinds) fresh &= AxesF2(k, x) >= apart;
        if (fresh) kinds.push_back(x);
        if (kinds.size() >= 24) break;
    }
    if (kinds.size() < 4) return 0;
    std::vector<Xf> skin(static_cast<size_t>(p.n));
    for (int b = 0; b < p.n; ++b) skin[b] = Mul(refInv[b], p.model[b]);
    int best = 0;
    for (size_t first = 0; first < 2; ++first) {
        for (int b0 = 0; b0 < p.n; ++b0) {
            const Xf v = Mul(Inverse(skin[b0]), kinds[first]);
            int votes = 0;
            for (const Xf& k : kinds) {
                for (int b = 0; b < p.n; ++b) {
                    const V3 d0 = body::ApplyDir(v, skin[b].r0) - k.r0;  // most bones end here
                    if (!(camwrite::Dot(d0, d0) <= tol) || AxesF2(Mul(skin[b], v), k) > tol) continue;
                    ++votes;
                    break;
                }
            }
            if (votes > best) {
                best = votes;
                Xf c = Mul(v, Inverse(p.world));
                c.t = {};
                *turn = c;
            }
        }
        if (best * 10 >= static_cast<int>(kinds.size()) * 8) break;
    }
    return best;
}

// ---- Moving: which bone each entry follows, whatever its bind ------------------------------------------------------

inline constexpr float kFollowDeg = 1.0f;
inline constexpr float kFollowMetres = 0.08f;
inline constexpr int kFirstEntries = 12;  // entries watched while the space is not known

// What one entry follows.
struct EntryBone {
    int bone = -1;       // the best bone (-1: nothing fits)
    BoneSet set;         // the bones that fit as well (they moved as one so far)
    bool loose = false;  // none fits; `bone` is the nearest on average (a part with a movement of its own)
    bool idle = false;   // one of them has not moved yet, and nor did the entry: no proof
    int fails = 0;
};

// What a look's pose is: one of some snapshots, any of them; the very one the frame was drawn in, proven by the arms' own palette;
// or one made of that palette's entries (PoseOf), when no snapshot caught it: right for the bones it has, a guess for the others.
enum class Seen : uint8_t { Any, Exact, Made };
inline constexpr float kExactDeg = 0.5f;
inline constexpr float kExactFollow = 0.04f;  // metres: what a ring still holds of eight frames ago is further off at 3 m/s

class Track {
public:
    // The first look at a run. `only`: the space, when it is known (every entry is then watched, for every bone);
    // Space::Count: all of them are tried on a few entries.
    // `strict`: `at` is the very pose it was drawn in, and so will be the later looks'.
    void Start(const std::vector<Xf>& e, std::shared_ptr<const Pose> at, Space only, bool strict = false) {
        strict_ = strict;
        lastExplained_ = 0;
        e0_ = e;
        pose0_ = std::move(at);
        last_ = pose0_;
        fixed_ = only;
        obs_ = unexplained_ = explained_ = 0;
        pick_.clear();
        const int n = static_cast<int>(e.size());
        if (only != Space::Count) {
            for (int i = 0; i < n; ++i) pick_.push_back(i);
        } else {
            const int k = std::min(n, kFirstEntries);
            for (int i = 0; i < k; ++i) pick_.push_back(static_cast<int>(static_cast<int64_t>(i) * n / k));
        }
        const size_t cells = pick_.size() * static_cast<size_t>(pose0_->n);
        for (int s = 0; s < kSpaces; ++s) {
            const bool on = only == Space::Count || static_cast<int>(only) == s;
            fails_[s].assign(on ? cells : 0, 0);
            moved_[s].assign(on ? static_cast<size_t>(pose0_->n) : 0, 0);
        }
        error_.assign(only != Space::Count ? cells : 0, 0.0f);
    }
    bool Started() const { return pose0_ != nullptr; }
    int Entries() const { return static_cast<int>(e0_.size()); }
    int Looks() const { return obs_; }
    int Unexplained() const { return unexplained_; }
    bool Strict() const { return strict_; }
    int Explained() const { return lastExplained_; }  // how many entries lay on some bone's way in the last look
    Space Fixed() const { return fixed_; }
    const Pose& First() const { return *pose0_; }
    const Xf& At(int entry) const { return e0_[entry]; }  // as it was in the first look

    // A later look: the same run's entries now, and the poses it may have been made from (newest first; the drawn
    // frame can be one or two behind). Counted only when the AC moved since the last one counted. False: not
    // counted.
    bool Look(const std::vector<Xf>& e, const std::shared_ptr<const Pose>* poses, int nPoses, const Xf& found, bool haveFound, Seen seen = Seen::Any) {
        // Longer than at first or shorter: the buffer goes on with whatever was there before, or it is being built over. An entry
        // that is not there is one that follows nothing.
        const size_t have = e.size();
        if (!Started() || (have < e0_.size() && e0_.size() < 4) || have < 1 || nPoses < 1 || poses[0]->n != pose0_->n) return false;
        if (!PoseMoved(*last_, *poses[0])) return false;
        const int n = pose0_->n;
        const bool any = seen == Seen::Any;
        const float f2 = F2OfDeg(any ? kFollowDeg : kExactDeg), follow = any ? kFollowMetres : kExactFollow, movedF2 = F2OfDeg(3.0f);
        std::vector<Xf> g(static_cast<size_t>(n) * nPoses);
        if (fixed_ != Space::Count && (pick_.size() >= 3 || !any)) {
            // Our threads may come late: the snapshot of the frame this was drawn in was never taken, or the run's place in
            // memory is built over by now. Then every bone misses, the right one like its neighbours, and the look would
            // blur what tells them apart. It is counted apart: a run that is hardly ever explained is not the AC's.
            // One snapshot has to explain it: a lock turns the game's arms several times a frame, and of six snapshots each
            // of its bones would fit some wrong entry.
            const Xf v0 = SpaceXf(fixed_, *pose0_, found);
            std::vector<Xf> to(static_cast<size_t>(n));
            int which = 0, explained = -1;
            float least = 1e30f;
            for (int k = 0; k < nPoses; ++k) {
                const Xf v = SpaceXf(fixed_, *poses[k], found);
                for (int b = 0; b < n; ++b) to[b] = Mul(Inverse(Mul(pose0_->model[b], v0)), Mul(poses[k]->model[b], v));
                int good = 0;
                float sum = 0;
                for (size_t i = 0; i < pick_.size(); ++i) {
                    float err = 1.0f;
                    bool fits = false;
                    for (int b = 0; b < n && static_cast<size_t>(pick_[i]) < have; ++b) {
                        const Xf want = Mul(e0_[pick_[i]], to[b]);
                        if (!Close(e[pick_[i]], want, f2, follow)) continue;
                        fits = true;
                        err = std::min(err, std::sqrt(AxesF2(e[pick_[i]], want)) + Apart(e[pick_[i]], want));
                    }
                    good += fits;
                    sum += err;
                }
                if (good > explained || (good == explained && sum < least)) which = k, explained = good, least = sum;
            }
            lastExplained_ = explained;
            const int all = static_cast<int>(pick_.size());
            // Fewer than at its best: the arms of another moment. (With the very pose there is no other moment: then what lies behind
            // the palette, of an older frame, is explained while the AC stands and not when it moves.)
            if (any ? explained * 10 < all * 4 || explained * 10 < explained_ * 9 : explained < std::min(all, 3)) {
                if (seen != Seen::Made) ++unexplained_;
                return true;
            }
            if (any && explained * 10 > explained_ * 11 && obs_ > 0) {  // so the looks before were not whole ones
                obs_ = 0;
                for (int s = 0; s < kSpaces; ++s) {
                    std::fill(fails_[s].begin(), fails_[s].end(), uint16_t{0});
                    std::fill(moved_[s].begin(), moved_[s].end(), uint16_t{0});
                }
                std::fill(error_.begin(), error_.end(), 0.0f);
            }
            explained_ = std::max(explained_, explained);
            poses += which;
            nPoses = 1;
        }
        last_ = poses[0];
        for (int s = 0; s < kSpaces; ++s) {
            if (fails_[s].empty()) continue;
            const Space space = static_cast<Space>(s);
            if (!SpaceUsable(space, *pose0_, haveFound) || !SpaceUsable(space, *poses[0], haveFound)) {
                fails_[s].clear();
                continue;
            }
            const Xf v0 = SpaceXf(space, *pose0_, found);
            for (int b = 0; b < n; ++b) {
                const Xf inv = Inverse(Mul(pose0_->model[b], v0));
                for (int k = 0; k < nPoses; ++k)
                    g[static_cast<size_t>(k) * n + b] = Mul(inv, Mul(poses[k]->model[b], SpaceXf(space, *poses[k], found)));
                if (!Close(g[b], Xf{}, movedF2, 0.3f)) ++moved_[s][b];
            }
            for (size_t i = 0; i < pick_.size(); ++i) {
                const Xf& a = e0_[pick_[i]];
                const bool there = static_cast<size_t>(pick_[i]) < have;
                const Xf now = there ? e[pick_[i]] : Xf{};
                // Bones that are out: far more misses than the best one while that one still fits (its average
                // error is then never asked for), or, while the space is not known, missing most of the time.
                const uint16_t* f = fails_[s].data() + i * n;
                const int least = *std::min_element(f, f + n);
                const bool good = least * 4 <= obs_;
                for (int b = 0; b < n; ++b) {
                    const size_t cell = i * n + b;
                    if (good && f[b] > least + 6) continue;
                    if (error_.empty() && f[b] >= 4 && f[b] * 2 > obs_) continue;
                    float err = 1e30f;
                    bool ok = false;
                    // With the space known, the best pose's error is kept: the right bone's is nearly nothing, a
                    // neighbour's that moves almost alike is not.
                    for (int k = 0; k < nPoses && (!ok || !error_.empty()); ++k) {
                        const Xf want = Mul(a, g[static_cast<size_t>(k) * n + b]);
                        ok |= there && Close(now, want, f2, follow);
                        if (!error_.empty()) err = std::min(err, there ? std::sqrt(AxesF2(now, want)) + Apart(now, want) : 100.0f);
                    }
                    if (!ok && fails_[s][cell] < 60000) ++fails_[s][cell];
                    if (!error_.empty()) error_[cell] += std::min(err, 100.0f);
                }
            }
        }
        ++obs_;
        return true;
    }

    // What entry `pick` index i follows in `space`: the bones with the fewest misses, at most a quarter of the
    // looks, and (the space known) an average error like the least one's. In at least four of the looks one of them must
    // have moved; else, with the space known, `idle`: it stayed where it was, as those bones did, and that proves
    // nothing. (A bone that never moved must be among them all the same, or an entry on it is given to one that hardly did.)
    EntryBone Follows(Space space, int i) const {
        EntryBone r;
        const int s = static_cast<int>(space), n = pose0_->n;
        if (fails_[s].empty() || i < 0 || static_cast<size_t>(i) >= pick_.size()) return r;
        const uint16_t* f = fails_[s].data() + static_cast<size_t>(i) * n;
        int least = 1 << 30;
        auto moved = [&](int b) { return moved_[s][b] >= kNeedMoved; };
        const bool known = !error_.empty();
        for (int b = 0; b < n; ++b)
            if (known || moved(b)) least = std::min(least, static_cast<int>(f[b]));
        if (least < (1 << 30) && least * 4 <= obs_) {
            float near_ = 1e30f;
            for (int b = 0; b < n; ++b)
                if ((known || moved(b)) && f[b] <= least + 2) near_ = std::min(near_, Error(i, b));
            for (int b = 0; b < n; ++b) {
                if ((!known && !moved(b)) || f[b] > least + 2 || Error(i, b) > near_ * 1.5f + 0.004f) continue;
                if (r.bone < 0 || Error(i, b) < Error(i, r.bone) || (!known && f[b] < f[r.bone])) r.bone = b;
                r.set.Add(b);
                r.idle |= !moved(b);
            }
            r.fails = f[r.bone];
        } else if (!error_.empty() && obs_ > 0) {
            const float* err = error_.data() + static_cast<size_t>(i) * n;
            for (int b = 0; b < n; ++b)
                if (r.bone < 0 || err[b] < err[r.bone]) r.bone = b;
            r.loose = true;
            r.set.Add(r.bone);
            r.fails = f[r.bone];
        }
        return r;
    }
    // How far entry `pick` index i was from following bone b, on average (the fixed space's; huge when not kept).
    float Error(int i, int b) const {
        return error_.empty() || obs_ < 1 ? 1e30f : error_[static_cast<size_t>(i) * pose0_->n + b] / static_cast<float>(obs_);
    }
    int Watched() const { return static_cast<int>(pick_.size()); }
    int EntryAt(int i) const { return pick_[i]; }

    // How many of the watched entries follow a bone in a space. `idle`: and how many stayed where they were, as bones did.
    int Followers(Space space, int* idle = nullptr, int* last = nullptr) const {
        int k = 0;
        for (int i = 0; i < Watched(); ++i) {
            const EntryBone r = Follows(space, i);
            if (r.bone < 0 || r.loose) continue;
            if (last) *last = i + 1;
            if (!r.idle) ++k;
            else if (idle) ++*idle;
        }
        return k;
    }

    enum class Verdict : uint8_t { Watching, Space, Ac, No };
    // Space: the space is decided (`*space`): start again with it. Ac: the AC's palette. No: something else.
    Verdict Judge(Space* space) const {
        const int need = Watched() >= 3 ? 5 : 12;  // one or two matrices alone need more looks
        if (fixed_ != Space::Count) {
            *space = fixed_;
            if (unexplained_ >= 24 && unexplained_ > 4 * obs_) return Verdict::No;
            if (obs_ < need) return Verdict::Watching;
            if (strict_ && moved_[static_cast<int>(fixed_)][0] < kNeedMoved) return Verdict::Watching;  // until the AC itself has moved
            int idle = 0, last = 0;
            const int k = Followers(fixed_, &idle, &last), n = Watched() >= 3 ? last : Watched();  // (behind the last that follows: not of it)
            auto enough = [n](int k) { return n >= 3 ? (k >= 3 && k * 10 >= n * 4) : k > 0 && k == n; };
            if (enough(k)) return Verdict::Ac;
            // Bones that have not moved yet (the head of an AC that stands) say neither yes nor no.
            return obs_ >= (enough(k + idle) ? kIdleLooks : 12) ? Verdict::No : Verdict::Watching;
        }
        if (obs_ < need) return Verdict::Watching;
        int best = -1, second = 0, bestK = 0;
        bool anyMoved = false;
        for (int s = 0; s < kSpaces; ++s) {
            for (uint16_t m : moved_[s]) anyMoved |= m >= kNeedMoved;
            const int k = Followers(static_cast<Space>(s));
            if (k > bestK) {
                second = bestK;
                bestK = k;
                best = s;
            } else {
                second = std::max(second, k);
            }
        }
        if (!anyMoved) return Verdict::Watching;
        if (best < 0 || bestK * 10 < Watched() * 4) return obs_ >= 12 ? Verdict::No : Verdict::Watching;
        if (second * 2 > bestK) return Verdict::Watching;  // walking straight ahead: the turned and mirrored spaces agree
        *space = static_cast<Space>(best);
        return Verdict::Space;
    }

    // The run was longer than the palette (its buffer held something behind it when it was first seen).
    void Shorten(int entries) {
        if (entries < 1 || entries >= Entries()) return;
        e0_.resize(static_cast<size_t>(entries));
        while (!pick_.empty() && pick_.back() >= entries) pick_.pop_back();
        const size_t cells = pick_.size() * static_cast<size_t>(pose0_->n);
        for (auto& f : fails_)
            if (!f.empty()) f.resize(cells);
        if (!error_.empty()) error_.resize(cells);
        explained_ = std::min(explained_, static_cast<int>(pick_.size()));
    }

    // An entry's inverse bind for a bone, from the first look.
    Xf InverseBind(int entry, int bone, Space space, const Xf& found) const {
        return Mul(e0_[entry], Inverse(Mul(pose0_->model[bone], SpaceXf(space, *pose0_, found))));
    }

private:
    static constexpr int kNeedMoved = 4;
    static constexpr int kIdleLooks = 2000;
    std::vector<Xf> e0_;
    std::shared_ptr<const Pose> pose0_, last_;
    Space fixed_ = Space::Count;
    bool strict_ = false;
    int obs_ = 0, unexplained_ = 0, lastExplained_ = 0;
    int explained_ = 0;  // how many entries one snapshot explained at best
    std::vector<int> pick_;
    std::vector<uint16_t> fails_[kSpaces];  // pick x bone
    std::vector<uint16_t> moved_[kSpaces];  // bone: looks where it had moved from the first
    std::vector<float> error_;              // pick x bone, the fixed space's
};

// ---- A palette learned ------------------------------------------------------------------------------------------

enum class How : uint8_t {
    None,   // follows nothing known
    Sure,   // one bone, or bones that moved as one
    Rest,   // fits standing still (the rest pose for the bind)
    Loose,  // follows no bone exactly: carried with the nearest one
};

struct Learned {
    Layout layout = Layout::Cols3;
    uint32_t stride = 0x30;
    int count = 0;
    Space space = Space::Count;
    std::vector<int16_t> bone;
    std::vector<Xf> ib;
    std::vector<How> how;
    std::vector<BoneSet> set;   // the bones that fit as well as the one kept
    std::vector<uint8_t> named; // 1: the part's own bind names the bone kept, whatever moved as one with it
    bool moving = false;        // proven while the AC moved
    float bindMetres = 0, bindDeg = 0;  // the median distance of its binds from the rest pose's
    int tests[4] = {-1, -1, -1, -1};    // the entries FitSpace reads; the first is the one nearest the root
    // Of three bones at most, none of them the skeleton's root: what a hand holds or what hangs on an arm or on the chest. It goes where
    // that bone goes, with every movement of its own (a gun's slide).
    bool held = false;
    int nTests = 0;
    int nBones = 0;  // the different bones among them: three or more tell one pose from another
    // The first test entry is on the skeleton's root itself (a bone that never moves in the model, or its child).
    bool rooted = false;
    // More entries on the root, spread over the run: they say that all of it is this palette and not another part's, which
    // may begin with the root as well.
    int still[6] = {-1, -1, -1, -1, -1, -1};
    int nStill = 0;
    std::vector<Xf> at;           // the pose the binds are from (each bone there), for the other bones of `set`
    std::vector<int16_t> below;   // for each entry another on a bone its own carries (-1: none)
    std::vector<int16_t> anchor;  // for each Loose entry an exact one of the bone it is carried with (-1: none)
    // How far a test entry's bone can get from the bone that carries its arm (or the neck), whatever the pose; SetReach.
    int pivot[4] = {-1, -1, -1, -1};
    float reach[4] = {};
    // Modelled in the skeleton's own rest pose, perhaps a little way off (the arms: 0.45 m [live, run62]); else about an
    // origin of its own (a weapon), and its binds say nothing about its bones.
    bool RestLike() const { return bindDeg < 1.0f && bindMetres < 2.0f; }
    int Counted(How h) const { return static_cast<int>(std::count(how.begin(), how.end(), h)); }
    int Tied() const {  // entries that more than one bone fits
        int n = 0;
        for (const BoneSet& s : set) n += s.Count() > 1 ? 1 : 0;
        return n;
    }
    int Doubt() const {  // how many bones too many fit, over the entries whose own bind does not name one
        int n = 0;
        for (size_t i = 0; i < set.size(); ++i) n += i < named.size() && named[i] ? 0 : std::max(0, set[i].Count() - 1);
        return n;
    }
};

// The entry nearest the skeleton's root, by an exact bone: it moves least between two frames, so it says best where
// the AC is when no snapshot is the drawn frame's. -1: none.
inline int AnchorEntry(const Learned& l, const std::vector<int16_t>& parents) {
    int best = -1, bestDepth = 1 << 30;
    const int n = static_cast<int>(parents.size());
    for (int i = 0; i < l.count; ++i) {
        if (l.bone[i] < 0 || l.bone[i] >= n || (l.how[i] != How::Sure && l.how[i] != How::Rest)) continue;
        int depth = 0;
        for (int b = l.bone[i]; b >= 0 && depth <= n; b = parents[b]) ++depth;
        if (depth < bestDepth) bestDepth = depth, best = i;
    }
    return best;
}

// Up to four entries that say where the AC is and which pose it was drawn from: the one nearest the root, then exact ones
// on different bones, those only one bone fits first, as far apart in the run as can be. With fewer than four bones (a
// weapon in the hand) more entries of the same bone: how those lie to each other never changes, so they say whether
// the matrices are this palette at all, whatever the pose.
inline void PickTests(Learned* l, const std::vector<int16_t>& parents) {
    l->nTests = l->nBones = 0;
    const int root = AnchorEntry(*l, parents);
    if (root < 0) return;
    std::vector<int> good;
    for (int most = 1; most <= kBones && good.size() < 3; most = most == 1 ? 3 : kBones + (most == kBones)) {
        for (int i = 0; i < l->count; ++i) {
            if ((l->how[i] != How::Sure && l->how[i] != How::Rest) || l->set[i].Count() > most) continue;
            bool fresh = l->bone[i] != l->bone[root];
            for (int k : good) fresh &= l->bone[k] != l->bone[i];
            if (fresh) good.push_back(i);
        }
    }
    l->tests[l->nTests++] = root;
    const int n = static_cast<int>(good.size()), k = std::min(n, 3);
    for (int i = 0; i < k; ++i) l->tests[l->nTests++] = good[k == 1 ? 0 : static_cast<size_t>(i) * (n - 1) / (k - 1)];
    l->nBones = l->nTests;
    for (int i = 0; i < l->count && l->nTests < 4; ++i) {
        if (l->how[i] != How::Sure && l->how[i] != How::Rest) continue;
        bool same = false, fresh = true;
        for (int t = 0; t < l->nTests; ++t) {
            same |= l->bone[l->tests[t]] == l->bone[i];
            fresh &= l->tests[t] != i && !Close(l->ib[l->tests[t]], l->ib[i], F2OfDeg(3.0f), 0.05f);
        }
        if (same && fresh) l->tests[l->nTests++] = i;
    }
}

// What the entries are to each other by the skeleton (after PickTests).
inline void Relate(Learned* l, const std::vector<int16_t>& parents) {
    const int n = static_cast<int>(parents.size());
    auto depth = [&](int b) {
        int d = 0;
        for (; b >= 0 && b < n && d <= n; b = parents[b]) ++d;
        return d;
    };
    auto exact = [&](int i) { return l->bone[i] >= 0 && l->bone[i] < n && (l->how[i] == How::Sure || l->how[i] == How::Rest); };
    const size_t count = static_cast<size_t>(l->count);
    l->below.assign(count, -1);
    l->anchor.assign(count, -1);
    std::vector<int16_t> on(static_cast<size_t>(n), -1);  // a bone's first exact entry
    for (int i = l->count - 1; i >= 0; --i)
        if (exact(i)) on[l->bone[i]] = static_cast<int16_t>(i);
    for (int b = 0; b < n; ++b) {  // to the nearest one above that has entries
        if (on[b] < 0) continue;
        for (int a = parents[b], guard = 0; a >= 0 && a < n && guard < n; a = parents[a], ++guard) {
            if (on[a] < 0) continue;
            for (int i = 0; i < l->count; ++i)
                if (l->bone[i] == a && l->below[i] < 0) l->below[i] = on[b];
            break;
        }
    }
    for (int i = 0; i < l->count; ++i)
        if (l->how[i] == How::Loose && l->bone[i] >= 0 && l->bone[i] < n) l->anchor[i] = on[l->bone[i]];
    l->rooted = l->nTests > 0 && depth(l->bone[l->tests[0]]) <= 2;
    l->nStill = 0;
    if (!l->rooted) return;
    std::vector<int> root;
    for (int i = 0; i < l->count; ++i)
        if (i != l->tests[0] && exact(i) && depth(l->bone[i]) <= 2) root.push_back(i);
    const int have = static_cast<int>(root.size()), k = std::min(have, 6);
    for (int i = 0; i < k; ++i) l->still[l->nStill++] = root[k == 1 ? have - 1 : static_cast<size_t>(i) * (have - 1) / (k - 1)];
}

// `limb[b]`: not 0 for a bone an arm or the neck carries. The arm's bones can be anywhere around the joint it hangs on: a
// lock turns the game's own arm far from the snapshot's, several times a frame, so its pose says nothing about whose it is.
inline void SetReach(Learned* l, const std::vector<int16_t>& parents, const std::vector<uint8_t>& arm, const std::vector<uint8_t>& head,
                     const Pose& p) {
    const int n = std::min(static_cast<int>(parents.size()), p.n);
    for (int k = 0; k < l->nTests; ++k) {
        const int b = l->bone[l->tests[k]];
        l->pivot[k] = -1;
        if (b < 0 || b >= n) continue;
        auto limb = [&](int x) { return (static_cast<size_t>(x) < arm.size() && arm[x]) || (static_cast<size_t>(x) < head.size() && head[x]); };
        int at = b;
        float far_ = 0;
        for (int guard = 0; at >= 0 && at < n && limb(at) && parents[at] >= 0 && guard < n; at = parents[at], ++guard)
            far_ += Apart(p.model[at], p.model[parents[at]]);
        l->pivot[k] = at;
        l->reach[k] = at == b ? 2.0f : far_ * 1.35f + 1.0f;  // (longer arms, and a chest that turned since)
    }
}

inline void NoteBind(Learned* l, const Xf* refInv) {
    std::vector<float> m, d;
    for (int i = 0; i < l->count; ++i) {
        if (l->bone[i] < 0 || l->how[i] == How::Loose) continue;
        m.push_back(Apart(l->ib[i], refInv[l->bone[i]]));
        d.push_back(DegOfF2(AxesF2(l->ib[i], refInv[l->bone[i]])));
    }
    if (m.empty()) return;
    std::nth_element(m.begin(), m.begin() + m.size() / 2, m.end());
    std::nth_element(d.begin(), d.begin() + d.size() / 2, d.end());
    l->bindMetres = m[m.size() / 2];
    l->bindDeg = d[d.size() / 2];
}

// Which of the bones that moved as one each entry is on, when `bind(entry, bone)` is the bind it has on each:
// - a part modelled in the rest pose names it by that: the bone whose rest pose the bind is nearest (run62: right for
//   every entry of the arms while most still had up to 17 bones to choose from);
// - where that does not decide (the hand's twist helper lies where the wrist does), or the part has an origin of its
//   own (a weapon), a bone on the way from the root to a hand or the head (`line`) before a helper beside it, and of
//   several of those the one furthest from the root (the chest, not a link of the spine; the hand, not its root).
// - and before that one that keeps, with the entries beside it, the skeleton's order: a part has them in that. (Both shoulders stand
//   still against the chest most of the time: left and right are the same till then.)
// `named`: the bind alone says it, by a clear margin, so nothing is left to wait for.
template <class Bind>
void NameBones(Learned* l, int bones, const Xf* refInv, const std::vector<uint8_t>& line, Bind&& bind) {
    l->named.assign(static_cast<size_t>(l->count), 0);
    const bool rest = l->RestLike();
    auto onLine = [&](int b) { return static_cast<size_t>(b) < line.size() && line[b]; };
    struct Could {
        std::vector<std::pair<float, int>> off;  // the bones it may be on: how far from the rest pose's, in metres and tenths of a radian
        float tie = 0;                           // those up to here are as good as the best
        int from = -1, till = -1;                // the first and the last of them that keep the skeleton's order
    };
    auto find = [](const Could& x, auto&& better) {
        int r = -1;
        for (const auto& [far_, b] : x.off)
            if (far_ <= x.tie && better(b, r)) r = b;
        return r;
    };
    std::vector<Could> could(static_cast<size_t>(l->count));
    for (int i = 0; i < l->count; ++i) {
        if (l->bone[i] < 0 || (l->how[i] != How::Sure && l->how[i] != How::Rest)) continue;
        Could& x = could[i];
        if (l->set[i].Count() < 2) {
            l->named[i] = 1;
            x.off.push_back({0.0f, l->bone[i]});
            continue;
        }
        for (int b = 0; b < bones; ++b) {
            if (!l->set[i].Has(b)) continue;
            const Xf ib = bind(i, b);
            x.off.push_back({std::sqrt(AxesF2(ib, refInv[b])) * 10.0f + Apart(ib, refInv[b]), b});
        }
        std::sort(x.off.begin(), x.off.end());
        x.tie = rest ? x.off[0].first + 0.05f : 1e30f;
    }
    // Forwards the first bone each can have that is not before the last entry's, backwards the last one. Where there is none the order
    // ends (a part need not keep it all through), and begins anew.
    int last = -1;
    for (Could& x : could) {
        if (x.off.empty()) continue;
        x.from = find(x, [&](int b, int r) { return b >= last && (r < 0 || b < r); });
        if (x.from < 0) x.from = find(x, [](int b, int r) { return r < 0 || b < r; });
        last = x.from;
    }
    last = bones;
    for (size_t i = could.size(); i-- > 0;) {
        Could& x = could[i];
        if (x.off.empty()) continue;
        x.till = find(x, [&](int b, int r) { return b <= last && b > r; });
        if (x.till < 0) x.till = find(x, [](int b, int r) { return b > r; });
        last = x.till;
    }
    for (int i = 0; i < l->count; ++i) {
        const Could& x = could[i];
        if (x.off.size() < 2) continue;
        const bool order = x.from <= x.till;
        int bone = -1;
        for (const auto& [far_, b] : x.off) {
            if (far_ > x.tie || (order && (b < x.from || b > x.till))) continue;
            if (bone < 0 || (onLine(b) && (!onLine(bone) || b > bone))) bone = b;
        }
        const bool alone = x.off[1].first > x.tie;
        l->named[i] = rest && alone && x.off[0].first < l->bindMetres + 0.5f;
        l->bone[i] = static_cast<int16_t>(bone);
        l->ib[i] = bind(i, bone);
    }
}

// From a match standing still.
inline Learned LearnStatic(const std::vector<Xf>& e, const Run& r, const StaticMatch& m, const Pose& p, const Xf* refInv,
                           const Xf& found, const std::vector<int16_t>& parents, const std::vector<uint8_t>& line) {
    Learned l;
    l.layout = r.layout;
    l.stride = r.stride;
    l.count = static_cast<int>(e.size());
    l.space = m.space;
    l.bone = m.bone;
    l.ib.resize(e.size());
    l.how.assign(e.size(), How::None);
    l.set = m.set;
    l.at.assign(&p.model[0], &p.model[0] + p.n);
    const Xf v = SpaceXf(m.space, p, found);
    auto bind = [&](int i, int b) { return Mul(e[i], Inverse(Mul(p.model[b], v))); };
    for (size_t i = 0; i < e.size(); ++i) {
        if (m.bone[i] < 0) continue;
        l.ib[i] = bind(static_cast<int>(i), m.bone[i]);
        l.how[i] = How::Rest;
    }
    NoteBind(&l, refInv);
    NameBones(&l, p.n, refInv, line, bind);
    PickTests(&l, parents);
    Relate(&l, parents);
    return l;
}

// From a track judged Ac. Of the bones that fit an entry equally NameBones keeps one (they moved as one so far; all of
// them stay in `set`). An entry that follows no bone (a spinning barrel, an armour plate with a movement of its own)
// goes with the nearest of the bones the others follow.
inline Learned LearnMoving(const Track& t, const Run& r, const Xf* refInv, const Xf& found, const std::vector<int16_t>& parents,
                           const std::vector<uint8_t>& line) {
    Learned l;
    l.layout = r.layout;
    l.stride = r.stride;
    l.count = t.Entries();
    l.space = t.Fixed();
    l.moving = true;
    l.at.assign(&t.First().model[0], &t.First().model[0] + t.First().n);
    l.bone.assign(static_cast<size_t>(l.count), -1);
    l.ib.resize(static_cast<size_t>(l.count));
    l.how.assign(static_cast<size_t>(l.count), How::None);
    l.set.assign(static_cast<size_t>(l.count), BoneSet{});
    for (int i = 0; i < t.Watched(); ++i) {
        const int entry = t.EntryAt(i);
        const EntryBone f = t.Follows(l.space, i);
        if (f.bone < 0) continue;
        int bone = f.bone;
        if (!f.loose && f.set.Count() > 1) {
            float best = 1e30f;
            for (int b = 0; b < t.First().n; ++b) {
                if (!f.set.Has(b)) continue;
                const Xf ib = t.InverseBind(entry, b, l.space, found);
                const float off = std::sqrt(AxesF2(ib, refInv[b])) * 10.0f + Apart(ib, refInv[b]);
                if (off < best) best = off, bone = b;
            }
        }
        l.bone[entry] = static_cast<int16_t>(bone);
        l.ib[entry] = t.InverseBind(entry, bone, l.space, found);
        l.how[entry] = f.loose ? How::Loose : f.idle ? How::Rest : How::Sure;
        l.set[entry] = f.set;
    }
    BoneSet used;
    for (int i = 0; i < l.count; ++i)
        if (l.how[i] == How::Sure || l.how[i] == How::Rest) used.Add(l.bone[i]);
    for (int i = 0; i < t.Watched(); ++i) {
        const int entry = t.EntryAt(i);
        if (l.how[entry] != How::Loose) continue;
        int bone = -1;
        for (int b = 0; b < t.First().n; ++b)
            if (used.Has(b) && (bone < 0 || t.Error(i, b) < t.Error(i, bone))) bone = b;
        if (bone < 0) continue;
        l.bone[entry] = static_cast<int16_t>(bone);
        l.ib[entry] = t.InverseBind(entry, bone, l.space, found);
        l.set[entry] = BoneSet{};
        l.set[entry].Add(bone);
    }
    // What lies behind the palette in its buffer, and followed nothing.
    for (int i = t.Watched() - 1; i >= 0 && t.EntryAt(i) == l.count - 1 && l.count > 3; --i) {
        if (l.how.back() != How::None && !(l.how.back() == How::Loose && t.Error(i, l.bone.back()) > 0.5f)) break;
        --l.count;
        l.bone.pop_back();
        l.ib.pop_back();
        l.how.pop_back();
        l.set.pop_back();
    }
    NoteBind(&l, refInv);
    NameBones(&l, t.First().n, refInv, line, [&](int entry, int b) { return t.InverseBind(entry, b, l.space, found); });
    PickTests(&l, parents);
    Relate(&l, parents);
    return l;
}

// ---- The rewrite ----------------------------------------------------------------------------------------------------

// What a palette's own entries say about V for one pose.
struct Fit {
    bool ok = false;
    bool rough = false;         // near it: the pose is a frame or two off the drawn one (PickPose's second choice)
    Xf v;
    float metres = 0, deg = 0;  // how far the entries disagree
    float eachM[4] = {}, eachDeg[4] = {};  // ... each test entry from the first
    bool read = false;          // the entries are matrices a palette can have
    bool alien = false;         // two entries of one bone do not lie to each other as they always do: another palette
    bool here = false;          // the AC the pose is of stands there
    float offV = 0, offDeg = 0; // from the V the pose expects (the AC interpolated, or another AC)
    float Score() const { return metres + deg * 0.1f; }
    // The snapshot is the drawn frame's, not one a frame off: the entries agree on one place.
    bool Exact() const { return ok && metres <= 0.02f && deg <= 0.3f; }
};
inline constexpr float kFitMetres = 0.08f;
inline constexpr float kFitDeg = 1.5f;
inline constexpr float kFitPlace = 6.0f;
inline constexpr float kRoughMetres = 1.0f;  // what a frame or two of a fast move changes; another AC's pose is further off
inline constexpr float kRoughDeg = 20.0f;

// How far the AC may be drawn from where the snapshot has it: it flies at up to 229 m/s [live, run62], and the snapshot
// can be some frames off.
struct Slack {
    float metres = kFitPlace, deg = 20.0f;
};
inline Slack SlackOf(const Pose& p) {
    constexpr float kLate = 0.05f;  // seconds
    return {kFitPlace + std::min(std::max(p.speed, 0.0f), 400.0f) * kLate, 20.0f + std::min(std::max(p.turn, 0.0f), 400.0f) * kLate};
}

// `test[k]`: the entry l.tests[k] as the palette has it.
inline Fit FitSpace(const Learned& l, const Xf* test, const Pose& p, const Xf& found, const Slack& slack = {}) {
    Fit f;
    if (l.nTests < 1) return f;
    Xf v[4];
    bool alien = false;
    for (int k = 0; k < l.nTests; ++k) {
        const int i = l.tests[k], b = l.bone[i];
        if (b < 0 || b >= p.n) return f;
        v[k] = Mul(Inverse(Mul(l.ib[i], p.model[b])), test[k]);
        if (!RigidAxes(v[k])) return f;
        for (int j = 0; j < k; ++j)  // on one bone: apart as ever, whatever the pose, or it is another palette
            if (l.bone[l.tests[j]] == b) alien |= !Close(v[j], v[k], F2OfDeg(1.0f), 0.05f);
        f.eachM[k] = Apart(v[0], v[k]);
        f.eachDeg[k] = DegOfF2(AxesF2(v[0], v[k]));
        f.metres = std::max(f.metres, f.eachM[k]);
        f.deg = std::max(f.deg, f.eachDeg[k]);
    }
    f.v = v[0];
    f.read = true;
    f.alien = alien;
    const Xf want = SpaceXf(l.space, p, found);
    f.offV = Apart(f.v, want);
    f.offDeg = DegOfF2(AxesF2(f.v, want));
    f.here = f.offV <= slack.metres && f.offDeg <= slack.deg;
    f.ok = !alien && f.here && f.metres <= kFitMetres && f.deg <= kFitDeg;
    f.rough = !alien && f.here && f.metres <= kRoughMetres && f.deg <= kRoughDeg;
    return f;
}

// How far a place lies from the AC's way: through the places of its last snapshots (newest first) and on at either end
// for `on` seconds of its speed (three frames). Another AC with the same arms stands beside that way, however fast ours flies.
inline float OffWay(const std::shared_ptr<const Pose>* poses, int n, Space space, const Xf& found, V3 at, float on = 0.033f) {
    auto place = [&](int k) { return SpaceXf(space, *poses[k], found).t; };
    auto off = [&](V3 a, V3 b) {
        const V3 d = b - a, x = at - a;
        const float dd = d.x * d.x + d.y * d.y + d.z * d.z;
        const float t = dd > 1e-8f ? std::clamp((x.x * d.x + x.y * d.y + x.z * d.z) / dd, 0.0f, 1.0f) : 0.0f;
        return camwrite::Len(x - d * t);
    };
    float best = 1e30f;
    int last = 0;  // the snapshot before this one that stood elsewhere
    for (int k = 0; k < n; ++k) {
        const V3 a = place(k);
        best = std::min(best, off(a, a));
        if (k == 0) continue;
        const V3 b = place(last), d = b - a;
        const float far_ = camwrite::Len(d);
        if (far_ < 0.01f) continue;
        const float more = std::min(std::max(poses[0]->speed, 0.0f), 400.0f) * on / far_;
        // Between the two, and on at the newest end and the oldest (a middle one's end lies along the way as well).
        best = std::min(best, off(a - d * more, b + d * more));
        last = k;
    }
    return best;
}

// The AC's place as it was at a camera write, read on the writing thread itself: it is there whatever our own threads are
// kept from. The game sets it once a frame, before that write [live, run63], so each frame it draws has one of these.
struct Mark {
    uint64_t frame = 0;  // the camera write's (the VRIK body's answer solved at it has the same)
    uint64_t seq = 0;    // which one it is: two frames' writes can come between two Presents, and have one number then
    Xf world;            // as Pose::world
};
inline constexpr int kMarks = 24;

// Which camera write's place a palette was made at (`v`: the AC's place by it). Newest first; `at` the newest that fits and
// `last` the oldest in a row with it (an AC that stands was there at several). Or it lies between two of them, one frame and
// the next: `at` is then the newer. -1: at none, so it is another AC's, or of a frame long gone.
struct MarkFit {
    int at = -1, last = -1;
    bool between = false;
    bool exact = false;  // it lies there to the centimetre: else that write's place may be missing among them
};
inline MarkFit MarkOf(const Mark* marks, int n, Space space, const Xf& found, const Xf& v, float tie = 0.012f) {
    MarkFit f;
    if (space == Space::Model || space == Space::CamTurned || space == Space::CamWorld || space == Space::Count) return f;
    const Xf turn = TurnOf(space, found);
    Xf at[kMarks];
    n = std::min(n, kMarks);
    // The nearest one, and those that are as near, by `tie` metres or ten times the degrees: the AC stood or crept, and which of
    // them it is cannot be told from `v`. A walk moves it by less than the slack, but by more than that, from one to the next.
    float off[kMarks], best = 1e30f;
    for (int k = 0; k < n; ++k) {
        at[k] = Mul(turn, marks[k].world);
        off[k] = Close(v, at[k], F2OfDeg(0.5f), 0.05f) ? Apart(v, at[k]) + 0.1f * DegOfF2(AxesF2(v, at[k])) : 1e30f;
        best = std::min(best, off[k]);
    }
    for (int k = 0; k < n && best < 1e30f; ++k) {
        if (off[k] <= best + tie) f.at = f.at < 0 ? k : f.at, f.last = k;
        else if (f.at >= 0) break;
    }
    f.exact = f.at >= 0 && best <= 0.012f;
    if (f.at >= 0) return f;
    for (int k = 0; k + 1 < n; ++k) {
        const Xf &to = at[k], &from = at[k + 1];
        const V3 d = to.t - from.t, x = v.t - from.t;
        const float len = camwrite::Len(d), deg = DegOfF2(AxesF2(from, to));
        if ((len < 0.02f && deg < 0.2f) || marks[k].seq - marks[k + 1].seq > 3) continue;
        const float t = len >= 0.02f ? camwrite::Dot(x, d) / (len * len) : DegOfF2(AxesF2(from, v)) / deg;
        if (!(t >= 0.0f && t <= 1.0f) || deg > 90.0f) continue;
        Xf mix;
        auto row = [t](V3 a, V3 b) {
            const V3 r = a * (1.0f - t) + b * t;
            return r * (1.0f / std::max(camwrite::Len(r), 1e-6f));
        };
        mix.r0 = row(from.r0, to.r0), mix.r1 = row(from.r1, to.r1), mix.r2 = row(from.r2, to.r2);
        mix.t = from.t + d * t;
        if (!Close(v, mix, F2OfDeg(1.0f + 0.05f * deg), 0.05f + 0.02f * len)) continue;
        f.at = f.last = k;
        f.between = true;
        return f;
    }
    return f;
}

// How many entries are on a wrong bone, by the pose the palette was made from: such a one does not lie where its bone is,
// though what that bone carries does. `off`: all that lie elsewhere. (With both off it is the pose that differs: a lock rewrites the arms in between.)
template <class EntryOf>
inline int WrongBones(const Learned& l, const Pose& p, const Xf& v, const uint8_t* on, int n, EntryOf entry, int* first = nullptr, int* off = nullptr) {
    auto fits = [&](int i) { return Close(entry(i), Predict(l.ib[i], p.model[l.bone[i]], v), F2OfDeg(3.0f), 0.10f); };
    int wrong = 0;
    if (off) *off = 0;
    for (int i = 0; i < l.count; ++i) {
        const int b = l.bone[i], under = static_cast<size_t>(i) < l.below.size() ? l.below[i] : -1;
        if (b < 0 || b >= std::min(n, p.n) || !on[b] || l.how[i] == How::Loose || l.how[i] == How::None) continue;
        if (fits(i)) continue;
        if (off) ++*off;
        if (under < 0 || !fits(under)) continue;
        if (!wrong++ && first) *first = i;
    }
    return wrong;
}

// How a palette lies on the pose its frame is known to be drawn in. `measured`: the bones that pose is certain of (null: all).
struct Lies {
    int seen = 0;       // entries looked at
    int off = 0;        // ... that do not lie where their bone is
    int tied = 0;       // ... but where another one is that had moved like it
    int bones = 0;      // bones none of whose entries lies on them: a bind from another moment, or the wrong bone
    int first = -1;     // the first such entry
    bool soft = false;  // one lies elsewhere whose bone the pose is not certain of
};
// `to` (when asked for): the entry and the bone it lies on, for each of `tied`.
template <class EntryOf>
inline Lies LiesOn(const Learned& l, const Pose& p, const BoneSet* measured, const Xf& v, const uint8_t* on, int n, EntryOf entry,
                   std::vector<std::pair<int, int>>* to = nullptr) {
    Lies r;
    BoneSet used, fits;
    std::vector<int> off;
    const float f2 = F2OfDeg(3.0f);
    n = std::min(n, p.n);
    for (int i = 0; i < l.count; ++i) {
        const int b = l.bone[i];
        if (b < 0 || b >= n || !on[b] || l.how[i] == How::Loose || l.how[i] == How::None) continue;
        ++r.seen;
        if (Close(entry(i), Predict(l.ib[i], p.model[b], v), f2, 0.10f)) fits.Add(b);
        else if (measured && !measured->Has(b)) r.soft = true;
        else off.push_back(i), used.Add(b);
    }
    for (int i : off) {
        const int b = l.bone[i];
        ++r.off;
        if (r.first < 0) r.first = i;
        if (!fits.Has(b) && used.Has(b)) ++r.bones, used.w[b >> 6] &= ~(1ull << (b & 63));
        const Xf rest = Mul(l.ib[i], l.at[b]);
        for (int o = 0; o < n; ++o) {
            if (o == b || !l.set[i].Has(o) || (measured && !measured->Has(o))) continue;
            if (!Close(entry(i), Predict(Mul(rest, Inverse(l.at[o])), p.model[o], v), f2, 0.10f)) continue;
            ++r.tied;
            if (to) to->push_back({i, o});
            break;
        }
    }
    return r;
}

// Entries onto the bones they were seen to lie on, now that those no longer move as the ones they were given.
inline void Rename(Learned* l, const std::vector<std::pair<int, int>>& to, const Xf* refInv, const std::vector<int16_t>& parents) {
    for (const auto& [i, o] : to) {
        const int b = l->bone[i];
        l->ib[i] = Mul(Mul(l->ib[i], l->at[b]), Inverse(l->at[o]));
        l->bone[i] = static_cast<int16_t>(o);
        l->set[i].w[b >> 6] &= ~(1ull << (b & 63));
    }
    NoteBind(l, refInv);
    PickTests(l, parents);
    Relate(l, parents);
}

// Entries that have a finger's name and lie on another bone, one that is none, by the pose the palette was made from. (What a
// finger's own entry does within the hand matters to nobody: it is written by the hand's, as the frame has both.)
template <class EntryOf>
inline void NotOfTheHand(const Learned& l, const Pose& p, const Xf& v, const std::vector<uint8_t>& finger, const int (&palm)[2], EntryOf entry,
                         std::vector<std::pair<int, int>>* to) {
    const int n = std::min(p.n, static_cast<int>(finger.size()));
    for (int i = 0; i < l.count; ++i) {
        const int b = l.bone[i];
        if (b < 0 || b >= n || !finger[b] || b == palm[finger[b] - 1] || (l.how[i] != How::Sure && l.how[i] != How::Rest)) continue;
        const Xf e = entry(i);
        if (Close(e, Predict(l.ib[i], p.model[b], v), F2OfDeg(3.0f), 0.10f)) continue;
        const Xf rest = Mul(l.ib[i], l.at[b]);
        for (int o = 0; o < n; ++o) {
            if (finger[o] || !l.set[i].Has(o) || !Close(e, Predict(Mul(rest, Inverse(l.at[o])), p.model[o], v), F2OfDeg(3.0f), 0.10f)) continue;
            to->push_back({i, o});
            break;
        }
    }
}

// Fingers that lie on none of the bones they could be: a hand that was closed from the start and named by a guess, or one that
// bent after the snapshot was taken (run67: the arms' palette was thrown away for one). They go along with an entry of the same
// hand that does lie right, and keep the bend the game gives them. `to`: entries that have found their bone (Rename) and are
// left to that. False, and nothing changed: one that is no finger is off, or a hand has no entry that lies right.
template <class EntryOf>
inline bool CarryFingers(Learned* l, const Pose& p, const Xf& v, const uint8_t* on, int n, EntryOf entry, const std::vector<std::pair<int, int>>& to,
                         const std::vector<uint8_t>& finger, const int (&palm)[2]) {
    n = std::min({n, p.n, static_cast<int>(finger.size())});
    int anchor[2] = {-1, -1};
    std::vector<int> off;
    for (int i = 0; i < l->count; ++i) {
        const int b = l->bone[i];
        if (b < 0 || b >= n || !on[b] || (l->how[i] != How::Sure && l->how[i] != How::Rest)) continue;
        if (std::any_of(to.begin(), to.end(), [&](const auto& t) { return t.first == i; })) continue;
        const int side = finger[b] - 1;
        if (!Close(entry(i), Predict(l->ib[i], p.model[b], v), F2OfDeg(3.0f), 0.10f)) {
            if (side < 0) return false;
            off.push_back(i);
        } else if (side >= 0 && (anchor[side] < 0 || (b == palm[side] && l->bone[anchor[side]] != b))) {
            anchor[side] = i;
        }
    }
    for (int i : off)
        if (anchor[finger[l->bone[i]] - 1] < 0) return false;
    for (int i : off) {
        const int with = l->bone[anchor[finger[l->bone[i]] - 1]];
        l->ib[i] = Mul(entry(i), Inverse(Mul(p.model[with], v)));
        l->bone[i] = static_cast<int16_t>(with);
        l->how[i] = How::Loose;
        l->set[i] = BoneSet{};
        l->set[i].Add(with);
        if (static_cast<size_t>(i) < l->named.size()) l->named[i] = 0;
    }
    return !off.empty();
}

// Which bones the pose is right about in the drawn frame: each has an entry that lies on it, or on one it carries (two steps down at
// most). `but`: not by this one.
struct SeenBones {
    std::vector<int> right;  // entries
    const Learned* l = nullptr;
    const std::vector<int16_t>* parents = nullptr;
    bool At(int bone, int but) const {
        for (int j : right) {
            if (j == but) continue;
            int b = l->bone[j];
            for (int up = 0; up <= 2 && b >= 0 && b < static_cast<int>(parents->size()); ++up, b = (*parents)[b])
                if (b == bone) return true;
        }
        return false;
    }
};

// Entries with another bone's name, for certain: the pose is right about that bone in this very frame, as another entry says (or
// `measured`, from another palette: all of its bones; `sure` without it: all there are), and this one does not lie on it, but on one
// that had moved alike in every look before. (That it lies there is what says that the pose is right about that one. A hand that was
// closed from the start has all its fingers named as the hand, and they part from it together.) (A whole hand that lies elsewhere is a pose that is not the drawn one's, and says nothing
// of the names. run72: one of 106 had the name of a bone of the collar that moved as its own did until a shot, and both arms were taken
// off for it.) The old name stays among those it may have. One that lies on none of them keeps its name: it is drawn where the player
// has that bone in any case, and one frame is no reason. How many were changed.
template <class EntryOf>
inline int ReHome(Learned* l, const Pose& p, const BoneSet* measured, const Xf& v, const uint8_t* on, int n, bool sure, EntryOf entry,
                  const Xf* refInv, const std::vector<int16_t>& parents) {
    const float f2 = F2OfDeg(3.0f);
    n = std::min({n, p.n, static_cast<int>(parents.size())});
    SeenBones seen;
    seen.l = l;
    seen.parents = &parents;
    std::vector<int> off;
    for (int i = 0; i < l->count; ++i) {
        const int b = l->bone[i];
        if (b < 0 || b >= n || (l->how[i] != How::Sure && l->how[i] != How::Rest) || (measured && !measured->Has(b))) continue;
        if (Close(entry(i), Predict(l->ib[i], p.model[b], v), f2, 0.10f)) seen.right.push_back(i);
        else if (on[b]) off.push_back(i);
    }
    auto certain = [&](int bone, int but) { return measured ? measured->Has(bone) : sure || seen.At(bone, but); };
    std::vector<std::pair<int, int>> to, old;
    for (int i : off) {
        const int b = l->bone[i];
        if (!certain(b, i)) continue;
        const Xf e = entry(i), rest = Mul(l->ib[i], l->at[b]);
        int best = -1, bestGap = 0;
        float least = 1e30f;
        for (int o = 0; o < n; ++o) {
            if (o == b || !l->set[i].Has(o) || (measured && !measured->Has(o))) continue;
            const Xf want = Predict(Mul(rest, Inverse(l->at[o])), p.model[o], v);
            if (!Close(e, want, f2, 0.10f)) continue;
            const float cost = Apart(e, want) + 0.1f * DegOfF2(AxesF2(e, want));
            // Of those that lie there as well, the one nearest in the skeleton to the entry before it: they come in its order.
            const int before = i < 1 ? -1 : !to.empty() && to.back().first == i - 1 ? to.back().second : l->bone[i - 1];
            const int gap = before < 0 ? 0 : o > before ? o - before : 2 * (before - o) + 1;
            if (best >= 0 && (cost > least + 0.02f || (cost > least - 0.02f && gap >= bestGap))) continue;
            best = o, bestGap = gap, least = std::min(least, cost);
        }
        if (best >= 0) to.push_back({i, best}), old.push_back({i, b});
    }
    if (to.empty()) return 0;
    Rename(l, to, refInv, parents);
    for (const auto& [i, b] : old) l->set[i].Add(b);
    return static_cast<int>(to.size());
}

// Entries that followed nothing, however often they were looked at: carried with an entry beside them that does.
inline bool CarryRest(Learned* l, const std::vector<int16_t>& parents) {
    bool any = false;
    for (int i = 0; i < l->count; ++i) {
        if (l->how[i] != How::None) continue;
        int with = -1;
        for (int j = 0; j < l->count; ++j)
            if ((l->how[j] == How::Sure || l->how[j] == How::Rest) && l->bone[j] >= 0 && (with < 0 || std::abs(j - i) < std::abs(with - i))) with = j;
        if (with < 0) return any;
        l->bone[i] = l->bone[with];
        l->ib[i] = l->ib[with];
        l->set[i] = BoneSet{};
        l->set[i].Add(l->bone[with]);
        l->how[i] = How::Loose;
        any = true;
    }
    if (any) PickTests(l, parents), Relate(l, parents);
    return any;
}

// The pose a palette of many bones was drawn in, from its own entries, the AC standing at `v`. `p` comes with the nearest
// snapshot: a bone the palette does not have stays to its parent as it is there. `measured`: those it has.
template <class EntryOf>
inline void PoseOf(const Learned& l, const Xf& v, const std::vector<int16_t>& parents, EntryOf entry, Pose* p, BoneSet* measured) {
    const int n = std::min(p->n, static_cast<int>(parents.size()));
    const Xf back = Inverse(v);
    const std::vector<Xf> old(&p->model[0], &p->model[0] + n);
    std::vector<uint8_t> done(static_cast<size_t>(n), 0);
    std::vector<Xf> first(static_cast<size_t>(n));
    *measured = BoneSet{};
    for (int i = 0; i < l.count; ++i) {
        const int b = l.bone[i];
        if (b < 0 || b >= n || done[b] == 2 || (l.how[i] != How::Sure && l.how[i] != How::Rest) || !l.named[i]) continue;
        const Xf at = Mul(Mul(Inverse(l.ib[i]), entry(i)), back);
        if (!RigidAxes(at)) continue;
        if (!done[b]) first[b] = p->model[b] = at, done[b] = 1;
        else if (Close(at, first[b], F2OfDeg(0.5f), 0.02f)) done[b] = 2;       // two say the same
        else if (!Close(p->model[b], at, F2OfDeg(0.5f), 0.02f)) p->model[b] = at;  // one of them has a movement of its own
        measured->Add(b);
    }
    for (int b = 0; b < n; ++b)
        if (done[b] == 2) p->model[b] = first[b];
    // A wrist that has moved as its hand so far has no entry that is surely its own. One that goes by its name is still a
    // better guess at it than its parent (a swing turns it by more than any snapshot shows): used, not vouched for.
    for (int i = 0; i < l.count; ++i) {
        const int b = l.bone[i];
        if (b < 0 || b >= n || done[b] || (l.how[i] != How::Sure && l.how[i] != How::Rest)) continue;
        const Xf at = Mul(Mul(Inverse(l.ib[i]), entry(i)), back);
        if (RigidAxes(at)) p->model[b] = at, done[b] = 1;
    }
    for (bool more = true; more;) {
        more = false;
        for (int b = 0; b < n; ++b) {
            if (done[b]) continue;
            const int up = parents[b];
            if (up >= 0 && up < n && !done[up]) {
                more = true;
                continue;
            }
            if (up >= 0 && up < n) p->model[b] = Mul(Mul(old[b], Inverse(old[up])), p->model[up]);
            done[b] = 1;
        }
    }
}

// Whether a run is this palette by the entries on the root, the AC standing at `v`. Only by those on bones that stand still in
// the model just now (`steady`): the skeleton's `Root` bobs and leans under its `Master`, and a snapshot may be some frames old.
template <class EntryOf, class SteadyOf>
inline bool StillFit(const Learned& l, const Pose& p, const Xf& v, EntryOf entry, SteadyOf steady) {
    for (int k = 0; k < l.nStill; ++k)
        if (!steady(l.bone[l.still[k]])) continue;
        else
        if (!Close(entry(l.still[k]), Predict(l.ib[l.still[k]], p.model[l.bone[l.still[k]]], v), F2OfDeg(1.0f), 0.05f)) return false;
    return true;
}
// Whether every test entry's bone is where the AC at `v` can have it, whatever its arms do. `off`: how far the furthest is from its joint.
inline bool InReach(const Learned& l, const Pose& p, const Xf& v, const Xf* test, float* off = nullptr) {
    const Xf back = Inverse(v);
    float most = 0;
    for (int k = 0; k < l.nTests; ++k) {
        const int at = l.pivot[k];
        if (at < 0 || at >= p.n) return false;
        const Xf bone = Mul(Mul(Inverse(l.ib[l.tests[k]]), test[k]), back);
        const float m = Apart(bone, p.model[at]);
        if (m > l.reach[k]) return false;
        most = std::max(most, m);
    }
    if (off) *off = most;
    return true;
}

// Whether a bone stays where it is in the model through the snapshots (the root ones do): an entry on it then says where
// the AC is drawn whatever pose it is drawn in.
inline bool Steady(const std::shared_ptr<const Pose>* poses, int n, int bone) {
    if (n < 1 || bone < 0 || bone >= poses[0]->n) return false;
    for (int k = 1; k < n; ++k)
        if (!Close(poses[k]->model[bone], poses[0]->model[bone], F2OfDeg(0.1f), 0.003f)) return false;
    return true;
}

// Whether a run has the form of this palette (another draw of the same part has a copy of its own), whatever moment it is
// of: what lies on one bone lies to each other as ever, and each bone roughly where the snapshot has it.
inline bool SamePalette(const Learned& l, const std::vector<Xf>& e, const Pose& p, const Xf& found) {
    // More of them: the buffer goes on, with whatever was there before. (Of a few matrices alone that says too little.)
    const int n = static_cast<int>(e.size());
    if (n < l.count || (n > l.count && l.count < 5) || l.nTests < 1) return false;
    Xf test[4];
    for (int k = 0; k < l.nTests; ++k) test[k] = e[l.tests[k]];
    const Fit f = FitSpace(l, test, p, found, SlackOf(p));
    if (!f.ok && !f.rough) return false;
    int all = 0, good = 0, exact = 0;
    std::vector<int> first(static_cast<size_t>(p.n), -1);
    for (int i = 0; i < l.count; ++i) {
        const int b = l.bone[i];
        if (b < 0 || b >= p.n || l.how[i] == How::Loose) continue;
        ++all;
        const Xf want = Predict(l.ib[i], p.model[b], f.v);
        exact += Close(e[i], want, F2OfDeg(1.5f), 0.10f) ? 1 : 0;
        if (!Close(e[i], want, F2OfDeg(kRoughDeg), kRoughMetres)) continue;
        if (first[b] < 0) {
            first[b] = i;
            ++good;
            continue;
        }
        const Xf there = Mul(Inverse(l.ib[first[b]]), e[first[b]]);
        good += Close(e[i], Mul(l.ib[i], there), F2OfDeg(1.0f), 0.05f) ? 1 : 0;
    }
    if (all < 1) return false;
    if (exact * 10 >= all * 9) return true;
    // No snapshot is its moment's: many bones, or more entries than bones, say the same.
    return l.nBones >= 3 && all >= 12 && good * 10 >= all * 9;
}

// Which of the poses (newest first) the palette was made from: the best fit; a newer pose wins when it fits as well
// to 1 cm (the AC stands still). When none fits, the nearest rough one: the arms a hand's breadth off for one frame
// are not seen, the game's own arms for one frame are a flicker. -1: not even that; nothing may be written.
inline int PickPose(const Fit* fits, int n) {
    int best = -1;
    for (int k = 0; k < n; ++k) {
        if (!fits[k].ok) continue;
        if (best < 0 || fits[k].Score() < fits[best].Score() - 0.01f) best = k;
    }
    if (best >= 0) return best;
    for (int k = 0; k < n; ++k)
        if (fits[k].rough && (best < 0 || fits[k].Score() < fits[best].Score())) best = k;
    return best;
}

// One frame's moved bones: where each goes in model space (M'), and the change that is (D = M^-1 x M').
struct MovesHead {
    bool ok = false;
    int n = 0;
    int moved = 0;
    uint8_t curled = 0;  // the left hand's fingers (1), the right's (2) are bent by the answer: else they go with the hand as drawn
};
struct Moves : MovesHead {
    // Its `n` bones; what is behind them is nothing.
    body::PerBone<uint8_t> on;
    body::PerBone<Xf> to, d;
    Moves() = default;
    Moves(const Moves& o) : MovesHead(o) { Take(o); }
    Moves& operator=(const Moves& o) {
        MovesHead::operator=(o);
        if (this != &o) Take(o);
        return *this;
    }

private:
    void Take(const Moves& o) {
        on.Take(o.on, o.n);
        to.Take(o.to, o.n);
        d.Take(o.d, o.n);
    }
};
// From the pose an arm solve started from and the pose it made (both in model space).
inline void MakeMoves(const Qs* source, const Qs* solved, int n, Moves* out) {
    out->n = std::min(n, kBones);
    out->moved = 0;
    out->ok = false;
    for (int b = 0; b < out->n; ++b) {
        out->on[b] = 0;
        if (!body::PlausibleQs(source[b]) || !body::PlausibleQs(solved[b])) {
            if (std::memcmp(&source[b], &solved[b], sizeof(Qs)) != 0) return;  // a broken solve: nothing of it is used
            continue;
        }
        const Xf a = body::FromQs(source[b]), c = body::FromQs(solved[b]);
        if (Close(a, c, 1e-8f, 1e-5f)) continue;
        out->on[b] = 1;
        out->to[b] = c;
        out->d[b] = Mul(Inverse(a), c);
        ++out->moved;
    }
    out->ok = true;
}
// From the drawn frame's pose to an answer solved elsewhere (the VRIK body's: `moved[b]` nonzero for the bones it
// placed), whatever pose that was solved from.
inline void MovesTo(const Pose& drawn, const Qs* solved, const uint8_t* moved, int n, Moves* out) {
    out->n = std::min({n, drawn.n, kBones});
    out->moved = 0;
    out->ok = false;
    for (int b = 0; b < out->n; ++b) {
        out->on[b] = 0;
        if (!moved[b]) continue;
        if (!body::PlausibleQs(solved[b])) return;  // a broken solve: nothing of it is used
        out->on[b] = 1;
        out->to[b] = body::FromQs(solved[b]);
        out->d[b] = Mul(Inverse(drawn.model[b]), out->to[b]);
        ++out->moved;
    }
    out->ok = true;
}

inline Xf MoveEntry(const Xf& e, const Xf& v, const Xf& d) { return Mul(e, Mul(Mul(Inverse(v), d), v)); }
inline Xf PlaceEntry(const Xf& ib, const Xf& to, const Xf& v) { return Mul(Mul(ib, to), v); }
// Every vertex of the entry onto one point of the model (the neck): no area, so nothing is drawn.
inline Xf CollapseEntry(const Xf& v, V3 modelPoint) {
    Xf x;
    x.r0 = x.r1 = x.r2 = V3{};
    x.t = body::Apply(v, modelPoint);
    return x;
}
// What may be written into the game's palette.
inline bool Writable(const Xf& x) {
    for (V3 r : {x.r0, x.r1, x.r2})
        if (!body::Finite(r) || camwrite::Len(r) > 4.0f) return false;
    return body::Finite(x.t) && camwrite::Len(x.t) < 1e5f;
}

// ---- What was written where: each palette once a frame, and never on top of itself --------------------------------

// A palette's bytes in upload memory are written once between two Presents: every later list of the frame that
// uses them (the pre-pass, the shadows, the scene, and the right eye's replay) sees the same ones. When the same
// address comes up in a later frame still holding OUR bytes, the game did not build it again: the next write
// starts from the game's own bytes, kept here, and `Restore` can put those back.
struct Written {
    uint64_t va = 0;
    uint32_t present = 0;
    uint32_t palette = 0;
    size_t floats = 0;              // of each entry kept
    std::vector<uint16_t> entry;    // which entries
    std::vector<float> game, ours;  // floats x entries
};

class Ledger {
public:
    Written* Find(uint64_t va) {
        const auto it = at_.find(va);
        return it == at_.end() ? nullptr : &rec_[it->second];
    }
    // A record for this address (an old one is emptied).
    Written* Take(uint64_t va, uint32_t present, uint32_t palette, size_t floats) {
        Written* w = Find(va);
        if (!w) {
            size_t i;
            if (!free_.empty()) {
                i = free_.back();
                free_.pop_back();
            } else {
                i = rec_.size();
                rec_.emplace_back();
            }
            at_[va] = i;
            w = &rec_[i];
        }
        w->va = va;
        w->present = present;
        w->palette = palette;
        w->floats = floats;
        w->entry.clear();
        w->game.clear();
        w->ours.clear();
        return w;
    }
    static void Add(Written* w, int entry, const float* game, const float* ours) {
        w->entry.push_back(static_cast<uint16_t>(entry));
        w->game.insert(w->game.end(), game, game + w->floats);
        w->ours.insert(w->ours.end(), ours, ours + w->floats);
    }
    // The kept entry's index in `w`, or -1.
    static int Index(const Written& w, int entry) {
        for (size_t k = 0; k < w.entry.size(); ++k)
            if (w.entry[k] == entry) return static_cast<int>(k);
        return -1;
    }
    void Drop(uint64_t va) {
        const auto it = at_.find(va);
        if (it == at_.end()) return;
        free_.push_back(it->second);
        at_.erase(it);
    }
    // Forgets what was last written more than `keep` Presents ago (its memory is the game's again).
    void Age(uint32_t present, uint32_t keep) {
        for (auto it = at_.begin(); it != at_.end();) {
            if (present - rec_[it->second].present > keep) {
                free_.push_back(it->second);
                it = at_.erase(it);
            } else {
                ++it;
            }
        }
    }
    void Clear() {
        at_.clear();
        free_.clear();
        rec_.clear();
    }
    size_t Size() const { return at_.size(); }

private:
    std::unordered_map<uint64_t, size_t> at_;
    std::vector<Written> rec_;
    std::vector<size_t> free_;
};

// ---- What a palette is a part of ------------------------------------------------------------------------------------

// The bones by what the writer does with them.
struct BoneGroups {
    std::vector<uint8_t> arm;   // 1 left, 2 right: under UpperArm
    std::vector<uint8_t> hand;  // 1 left, 2 right: under Wrist (else Hand)
    std::vector<uint8_t> finger;  // 1 left, 2 right: Hand itself and all under it, which goes where the hand goes
    int palm[2] = {-1, -1};       // the Hand bones
    std::vector<uint8_t> head;  // 1: Neck and everything under it (else Head)
    std::vector<uint8_t> leg;   // 1: a Thigh, a Calf, a Foot, or under one
    std::vector<uint8_t> upper; // 1: the chest and all it carries
    int neck = -1;
};
inline bool Under(const std::vector<int16_t>& parents, int bone, int root) {
    const int n = static_cast<int>(parents.size());
    for (int guard = 0; root >= 0 && bone >= 0 && bone < n && guard <= n; ++guard) {
        if (bone == root) return true;
        bone = parents[bone];
    }
    return false;
}
inline BoneGroups GroupBones(const std::vector<std::string>& names, const std::vector<int16_t>& parents) {
    BoneGroups g;
    const int n = static_cast<int>(std::min(names.size(), parents.size()));
    auto find = [&](const char* name) {
        for (int i = 0; i < n; ++i)
            if (names[i] == name) return i;
        return -1;
    };
    g.arm.assign(n, 0);
    g.hand.assign(n, 0);
    g.finger.assign(n, 0);
    g.head.assign(n, 0);
    g.leg.assign(n, 0);
    g.neck = find("Neck");
    const int head = find("Head");
    if (g.neck < 0) g.neck = head;
    for (int side = 0; side < 2; ++side) {
        const std::string p = side == 0 ? "L_" : "R_";
        const int upper = find((p + "UpperArm").c_str());
        int wrist = find((p + "Wrist").c_str());
        if (wrist < 0) wrist = find((p + "Hand").c_str());
        for (int i = 0; i < n; ++i) {
            if (Under(parents, i, upper)) g.arm[i] = static_cast<uint8_t>(side + 1);
            if (Under(parents, i, wrist)) g.hand[i] = static_cast<uint8_t>(side + 1);
        }
        g.palm[side] = find((p + "Hand").c_str());
        for (int i = 0; i < n; ++i)
            if (Under(parents, i, g.palm[side])) g.finger[i] = static_cast<uint8_t>(side + 1);
    }
    // The chest and all it carries: the player's body turns it as one (body/VrikFrame.h), so its palettes go together.
    int chest = find("Spine");
    for (int b = find("L_UpperArm"), right = find("R_UpperArm"), guard = 0; chest < 0 && right >= 0 && b >= 0 && guard <= n; b = parents[b], ++guard)
        if (Under(parents, right, b)) chest = b;
    g.upper.assign(n, 0);
    for (int i = 0; i < n; ++i) g.upper[i] = chest >= 0 ? Under(parents, i, chest) : g.arm[i] != 0;
    for (int i = 0; i < n; ++i) {
        if (Under(parents, i, g.neck)) g.head[i] = 1;
        for (int b = i, guard = 0; b >= 0 && b < n && guard <= n; b = parents[b], ++guard)
            if (names[b].find("Thigh") != std::string::npos || names[b].find("Calf") != std::string::npos ||
                names[b].find("Foot") != std::string::npos)
                g.leg[i] = 1;
    }
    return g;
}

struct Part {
    int arm = 0, hand = 0, head = 0, leg = 0, body = 0, none = 0;
    int headTied = 0;  // entries put on the head that a bone outside it fits as well
    const char* name = "";
    bool Head() const { return head > 0 && headTied == 0 && arm + leg + body == 0; }
};
inline Part NamePart(const Learned& l, const BoneGroups& g) {
    Part p;
    const int n = static_cast<int>(g.arm.size());
    for (int i = 0; i < l.count; ++i) {
        const int b = l.bone[i];
        if (b < 0 || b >= n) {
            ++p.none;
        } else if (g.arm[b]) {
            ++p.arm;
            if (g.hand[b]) ++p.hand;
        } else if (g.head[b]) {
            ++p.head;
            for (int k = 0; k < n; ++k)
                if (l.set[i].Has(k) && !g.head[k]) {
                    ++p.headTied;
                    break;
                }
        } else if (g.leg[b]) {
            ++p.leg;
        } else {
            ++p.body;
        }
    }
    const int all = p.arm + p.head + p.leg + p.body;
    p.name = !all                          ? "nothing known"
             : p.Head()                    ? "the head"
             : p.hand == all               ? "a hand or what it holds"
             : p.arm * 2 > all             ? "an arm"
             : p.leg * 2 > all             ? "the legs"
             : p.head && p.head * 2 > all  ? "the head, or the chest (not told apart yet)"
                                           : "the core";
    return p;
}

// ---- The switch file ---------------------------------------------------------------------------------------------------

// rubiconvr_palette.txt, next to the game's exe. The file must be there when the game starts (its presence arms
// the descriptor hooks); its words are re-read live:
//   learn               read-only: find the AC's palettes and log them
//   arms [test]         write the arms' bones into them: from the VRIK body's solve, or with `test` a fixed pose
//                       (the right upper arm turned 60 degrees about the model's z, with everything below it)
//   pose                leave the VRIK body's own write into the AC's pose (rubiconvr_vrik.txt `at ...`) on as well.
//                       Without it `arms` and `learn` hold that write back: one writer, and the palettes the game
//                       builds are of its own pose alone
//   hide head           the head part's entries onto the neck, in the view's passes, when the shadow passes have a
//                       copy of their own; `hide head shadows`: whatever the shadows do
//   hide head draws     its draws left out of the view's passes instead (the shadow keeps the head)
//   sweep               read all of the game's upload memory once for the palettes, whatever binds them
//   list                every palette's entries in the log again
struct Config {
    bool learn = false, arms = false, test = false;
    bool hide = false, hideShadows = false, hideDraws = false;
    bool sweep = false, list = false;
    bool hold = false;
    bool HoldsPose() const { return arms && hold; }
    bool Writes() const { return arms || (hide && !hideDraws); }
    bool Any() const { return learn || arms || hide || sweep; }
};
struct ConfigParse {
    Config config;
    std::string errors;
};
inline ConfigParse ParseConfig(std::string_view text) {
    ConfigParse r;
    std::vector<std::string> w;
    std::string cur;
    bool comment = false;
    for (size_t i = 0; i <= text.size(); ++i) {
        const char ch = i < text.size() ? text[i] : '\n';
        const bool eol = ch == '\n';
        if (ch == '#') comment = true;
        if (eol || ch == ' ' || ch == '\t' || ch == '\r' || ch == ',' || ch == '=' || comment) {
            if (!cur.empty()) w.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch);
        }
        if (eol) comment = false;
    }
    Config& c = r.config;
    auto error = [&](const std::string& s) { r.errors += (r.errors.empty() ? "" : "; ") + s; };
    for (size_t i = 0; i < w.size(); ++i) {
        const std::string next = i + 1 < w.size() ? w[i + 1] : "";
        if (w[i] == "learn") c.learn = true;
        else if (w[i] == "sweep") c.sweep = true;
        else if (w[i] == "list") c.list = true;
        else if (w[i] == "hold") c.hold = true;
        else if (w[i] == "pose") {}  // what it did is so without it now
        else if (w[i] == "arms") {
            c.arms = next != "off";
            c.test = next == "test";
            if (next == "test" || next == "on" || next == "off") ++i;
        } else if (w[i] == "hide") {
            if (next != "head") {
                error("hide takes head");
                if (next == "off") ++i;
                continue;
            }
            c.hide = true;
            ++i;
            while (i + 1 < w.size() && (w[i + 1] == "draws" || w[i + 1] == "shadows")) {
                (w[i + 1] == "draws" ? c.hideDraws : c.hideShadows) = true;
                ++i;
            }
        } else {
            error("'" + w[i] + "' is not a word");
        }
    }
    return r;
}

// What the frames showed of the player's AC, one after the other, and the flashes among them: the player's arms, then the game's
// (all of them or some) for ten frames at most, then the player's again [live, run69: seen as a flicker].
struct FrameCount {
    enum class Kind { None, Player, Game, Mixed };  // None: nothing of the AC was drawn
    static constexpr uint32_t kFlashMost = 10;
    uint64_t player = 0, game = 0, mixed = 0, none = 0, flashes = 0;
    uint32_t length = 0;    // the last flash's frames
    const char* why = "";   // ... and why its last frame was not the player's

    // `at`: the Present count of the frame. True when a flash ended with it.
    bool Take(Kind k, uint32_t at, const char* reason = "") {
        player += k == Kind::Player, game += k == Kind::Game, mixed += k == Kind::Mixed, none += k == Kind::None;
        if (k == Kind::Game || k == Kind::Mixed) away_ = true, reason_ = reason;
        if (k != Kind::Player) return false;
        const uint32_t gap = at - last_ - 1;
        const bool flash = seen_ && away_ && gap >= 1 && gap <= kFlashMost;
        if (flash) ++flashes, length = gap, why = reason_;
        seen_ = true, away_ = false, last_ = at;
        return flash;
    }

private:
    bool seen_ = false, away_ = false;
    uint32_t last_ = 0;
    const char* reason_ = "";
};

}  // namespace rv::palette
