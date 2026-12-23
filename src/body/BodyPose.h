#pragma once

// M3, the AC's eyes (docs/AC-EYES.md): the maths of the AC's bones. A bone transform is read from the
// game either as Havok's hkQsTransform (0x30 bytes: translation, rotation quaternion, scale, each four
// floats) or as a 4x4 row-vector matrix (0x40 bytes, rows: three axes and the translation, as the
// camera's). Both become an Xf (three axis rows and a translation). A buffer of them is told apart by
// how it fits the skeleton (docs/VRIK-BODIES.md 2.2):
// - local: each bone's translation is its rest offset from its parent (the animation's input);
// - hierarchical: each bone sits its rest length away from its parent (model or world space: the
//   distance between a bone and its parent does not depend on rotations, so no axis convention is
//   assumed);
// and a hierarchical buffer is in the world when its bones are at the AC's placement, in model space
// when they are near the origin (BodyFind.h FrameByPlacement). Pure (no Windows or game code): body_pose_selftest.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "camwrite/CamMath.h"

namespace rv::body {

using camwrite::V3;
using stereo::Quat;

inline constexpr size_t kQsSize = 0x30;
inline constexpr size_t kMat4Size = 0x40;

// How a buffer stores one bone.
enum class BoneRep : uint8_t { Qs, Mat4 };

inline const char* RepText(BoneRep r) { return r == BoneRep::Qs ? "hkQsTransform (0x30)" : "4x4 row-vector (0x40)"; }
inline size_t Stride(BoneRep r) { return r == BoneRep::Qs ? kQsSize : kMat4Size; }

// A bone transform: p' = p.x * r0 + p.y * r1 + p.z * r2 + t (row vectors, as the camera's matrix).
struct Xf {
    V3 r0{1, 0, 0}, r1{0, 1, 0}, r2{0, 0, 1};
    V3 t{};
};

inline bool Finite(V3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

inline V3 ApplyDir(const Xf& x, V3 d) { return x.r0 * d.x + x.r1 * d.y + x.r2 * d.z; }
inline V3 Apply(const Xf& x, V3 p) { return ApplyDir(x, p) + x.t; }

// `child` (in its parent's space) into the space `parent` maps to.
inline Xf Compose(const Xf& child, const Xf& parent) {
    Xf out;
    out.r0 = ApplyDir(parent, child.r0);
    out.r1 = ApplyDir(parent, child.r1);
    out.r2 = ApplyDir(parent, child.r2);
    out.t = Apply(parent, child.t);
    return out;
}

// ---- Reading one bone ----------------------------------------------------------------------------

struct Qs {
    V3 t;
    Quat q;
    V3 s{1, 1, 1};
};

inline Qs LoadQs(const uint8_t* p) {
    float f[12];
    std::memcpy(f, p, sizeof(f));
    Qs out;
    out.t = {f[0], f[1], f[2]};
    out.q = {f[4], f[5], f[6], f[7]};
    out.s = {f[8], f[9], f[10]};
    return out;
}

// Finite, a unit quaternion (to 2 %), a positive scale under 100 on each axis, under 1e6 m from 0.
inline bool PlausibleQs(const Qs& x) {
    if (!Finite(x.t) || !Finite(x.s) || !std::isfinite(x.q.x) || !std::isfinite(x.q.y) || !std::isfinite(x.q.z) ||
        !std::isfinite(x.q.w))
        return false;
    const float qn = std::sqrt(x.q.x * x.q.x + x.q.y * x.q.y + x.q.z * x.q.z + x.q.w * x.q.w);
    if (std::fabs(qn - 1.0f) > 0.02f) return false;
    if (x.s.x < 0.01f || x.s.y < 0.01f || x.s.z < 0.01f || x.s.x > 100 || x.s.y > 100 || x.s.z > 100) return false;
    return camwrite::Len(x.t) < 1e6f;
}

inline Xf FromQs(const Qs& x) {
    Xf out;
    out.r0 = camwrite::RotateV(x.q, V3{1, 0, 0}) * x.s.x;
    out.r1 = camwrite::RotateV(x.q, V3{0, 1, 0}) * x.s.y;
    out.r2 = camwrite::RotateV(x.q, V3{0, 0, 1}) * x.s.z;
    out.t = x.t;
    return out;
}

// A 4x4 row-vector matrix: finite, w column (0,0,0,1), axes of length 0.01..100, under 1e6 m from 0.
inline bool LoadMat4Xf(const uint8_t* p, Xf* out) {
    float f[16];
    std::memcpy(f, p, sizeof(f));
    for (float v : f)
        if (!std::isfinite(v)) return false;
    if (std::fabs(f[3]) > 1e-3f || std::fabs(f[7]) > 1e-3f || std::fabs(f[11]) > 1e-3f || std::fabs(f[15] - 1) > 1e-3f)
        return false;
    Xf x;
    x.r0 = {f[0], f[1], f[2]};
    x.r1 = {f[4], f[5], f[6]};
    x.r2 = {f[8], f[9], f[10]};
    x.t = {f[12], f[13], f[14]};
    for (V3 r : {x.r0, x.r1, x.r2}) {
        const float l = camwrite::Len(r);
        if (l < 0.01f || l > 100) return false;
    }
    if (camwrite::Len(x.t) >= 1e6f) return false;
    *out = x;
    return true;
}

// One bone from its bytes.
inline bool LoadBone(const uint8_t* p, BoneRep rep, Xf* out) {
    if (rep == BoneRep::Mat4) return LoadMat4Xf(p, out);
    const Qs q = LoadQs(p);
    if (!PlausibleQs(q)) return false;
    *out = FromQs(q);
    return true;
}

// `n` bones from a buffer of n * Stride(rep) bytes; false when fewer than 95 % are plausible (an
// implausible bone becomes the identity).
inline bool LoadBones(const uint8_t* data, size_t n, BoneRep rep, std::vector<Xf>* out) {
    out->assign(n, Xf{});
    size_t good = 0;
    const size_t stride = Stride(rep);
    for (size_t i = 0; i < n; ++i) {
        if (LoadBone(data + i * stride, rep, &(*out)[i])) ++good;
    }
    return n > 0 && good * 100 >= n * 95;
}

// ---- Which space a buffer is in ----------------------------------------------------------------------

enum class PoseSpace : uint8_t { Unknown, Local, Hierarchical };

inline const char* SpaceText(PoseSpace s) {
    switch (s) {
        case PoseSpace::Local: return "local (parent-relative)";
        case PoseSpace::Hierarchical: return "hierarchical (model or world)";
        case PoseSpace::Unknown: return "unknown";
    }
    return "?";
}

struct PoseFit {
    PoseSpace space = PoseSpace::Unknown;
    int checked = 0;     // bones with a rest offset over 1 cm
    int localOk = 0;     // ... whose translation is their rest offset
    int hierOk = 0;      // ... that sit their rest length from their parent
};

// `refT`: each bone's rest translation from its parent (the skeleton's reference pose). A test passes
// for a bone within 2 cm + 5 % of its rest length; a buffer is that space when 80 % of the bones pass.
inline PoseFit FitPose(const std::vector<Xf>& bones, const std::vector<int16_t>& parents, const std::vector<V3>& refT) {
    PoseFit f;
    const size_t n = std::min({bones.size(), parents.size(), refT.size()});
    for (size_t i = 0; i < n; ++i) {
        const float rest = camwrite::Len(refT[i]);
        const int p = parents[i];
        if (rest < 0.01f || p < 0 || static_cast<size_t>(p) >= n || static_cast<size_t>(p) == i) continue;
        ++f.checked;
        const float tol = 0.02f + 0.05f * rest;
        if (camwrite::Len(bones[i].t - refT[i]) < tol) ++f.localOk;
        if (std::fabs(camwrite::Len(bones[i].t - bones[p].t) - rest) < tol) ++f.hierOk;
    }
    if (f.checked < 3) return f;
    const bool hier = f.hierOk * 10 >= f.checked * 8;
    const bool local = f.localOk * 10 >= f.checked * 8;
    if (hier && (!local || f.hierOk >= f.localOk)) f.space = PoseSpace::Hierarchical;
    else if (local) f.space = PoseSpace::Local;
    return f;
}

// Bone `i` in the space its root's parent is in, from a local (parent-relative) buffer: its transform
// composed up the chain of parents. False on a loop or a bad parent.
inline bool ModelFromLocal(const std::vector<Xf>& local, const std::vector<int16_t>& parents, int i, Xf* out) {
    const int n = static_cast<int>(std::min(local.size(), parents.size()));
    if (i < 0 || i >= n) return false;
    Xf x = local[i];
    int p = parents[i];
    for (int guard = 0; p >= 0; ++guard) {
        if (p >= n || guard > n) return false;
        x = Compose(x, local[p]);
        p = parents[p];
    }
    *out = x;
    return true;
}

// Bone `i`'s transform in the buffer's own frame (model or world): as stored when hierarchical,
// composed up the chain when local.
inline bool BoneInFrame(const std::vector<Xf>& bones, const std::vector<int16_t>& parents, PoseSpace space, int i,
                        Xf* out) {
    if (i < 0 || static_cast<size_t>(i) >= bones.size()) return false;
    if (space == PoseSpace::Hierarchical) {
        *out = bones[i];
        return true;
    }
    if (space == PoseSpace::Local) return ModelFromLocal(bones, parents, i, out);
    return false;
}

// ---- hkaPose: the model pose is filled lazily (docs/HEAD-TRANSFORM.md 2) ------------------------------------
//
// Havok's hkaPose keeps a skeleton pointer, the local pose, the model pose and one flag word per bone, each an
// hkArray 0x10 apart (the game's instance: local at +0x68, model at +0x78 of its owner, run32). A bone whose
// model transform has not been recomputed since its local one changed carries F_BONE_MODEL_DIRTY, and its
// entry in the model array is then an OLD value (Havok's public hkaPose.h: F_BONE_LOCAL_DIRTY = 1,
// F_BONE_MODEL_DIRTY = 2). Read from outside, the model array alone can therefore jump between this frame's
// and an older frame's head.
inline constexpr uint32_t kBoneLocalDirty = 1, kBoneModelDirty = 2;
inline constexpr uint32_t kPoseLocalBefore = 0x10;  // the local array's hkArray, before the model array's
inline constexpr uint32_t kPoseFlagsAfter = 0x10;   // the flags' hkArray, after it

// Whether `flags` can be hkaPose bone flags: every word a small set of bits.
inline bool PlausibleBoneFlags(const std::vector<uint32_t>& flags) {
    for (uint32_t f : flags)
        if (f > 0x1F) return false;
    return !flags.empty();
}

// Bone `i` in model space as Havok itself would give it: the model array's entry when it is in sync, else the
// nearest ancestor that is in sync with the local transforms composed down from it (the root: the locals
// alone). `composed`: how many local transforms were composed (0: the model array's own entry). False on a
// bad index, a loop, or arrays of different sizes.
inline bool PoseBoneModel(const std::vector<Xf>& local, const std::vector<Xf>& model, const std::vector<uint32_t>& flags,
                          const std::vector<int16_t>& parents, int i, Xf* out, int* composed = nullptr) {
    const int n = static_cast<int>(std::min({local.size(), model.size(), flags.size(), parents.size()}));
    if (i < 0 || i >= n) return false;
    int steps = 0;
    Xf x;
    bool have = false;
    // Up the chain: the locals of the dirty bones, bone first.
    int at = i;
    for (int guard = 0; at >= 0; ++guard) {
        if (at >= n || guard > n) return false;
        if (!(flags[at] & kBoneModelDirty)) break;
        x = have ? Compose(x, local[at]) : local[at];
        have = true;
        ++steps;
        at = parents[at];
    }
    if (at >= 0) x = have ? Compose(x, model[at]) : model[at];
    if (composed) *composed = steps;
    *out = x;
    return true;
}

// ---- The character's own matrix (docs/HEAD-TRANSFORM.md 3) ---------------------------------------------------

// A position and a unit quaternion (x, y, z, w) as a transform: the character's world matrix from its
// physics module (body/CamRig.h: +0x60 and +0x50), the frame the model-space pose is in.
// The quaternion is made unit first (the game's is within 2 %: 2 % of a head 9 m up is 18 cm).
inline Xf PlaceXf(V3 pos, const float q[4]) {
    const float n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    const float k = n > 1e-6f && std::isfinite(n) ? 1.0f / n : 0.0f;
    if (k == 0.0f) return FromQs({pos, Quat{0, 0, 0, 1}, V3{1, 1, 1}});
    return FromQs({pos, Quat{q[0] * k, q[1] * k, q[2] * k, q[3] * k}, V3{1, 1, 1}});
}

// A world vector in a rigid transform's own axes.
inline V3 ToLocalDir(const Xf& x, V3 v) { return {camwrite::Dot(v, x.r0), camwrite::Dot(v, x.r1), camwrite::Dot(v, x.r2)}; }
// The inverse of a rigid transform (unit, orthogonal axes).
inline Xf InvRigid(const Xf& x) {
    Xf out;
    out.r0 = {x.r0.x, x.r1.x, x.r2.x};
    out.r1 = {x.r0.y, x.r1.y, x.r2.y};
    out.r2 = {x.r0.z, x.r1.z, x.r2.z};
    out.t = ToLocalDir(x, x.t) * -1.0f;
    return out;
}
// `child` (a world transform) in `parent`'s frame: Compose(RelTo(child, parent), parent) == child.
inline Xf RelTo(const Xf& child, const Xf& parent) { return Compose(child, InvRigid(parent)); }

// Unit, orthogonal axes to `eps` (a scale or a shear fails).
inline bool IsRigid(const Xf& x, float eps = 0.05f) {
    for (V3 r : {x.r0, x.r1, x.r2})
        if (!Finite(r) || std::fabs(camwrite::Len(r) - 1) > eps) return false;
    return std::fabs(camwrite::Dot(x.r0, x.r1)) <= eps && std::fabs(camwrite::Dot(x.r0, x.r2)) <= eps &&
           std::fabs(camwrite::Dot(x.r1, x.r2)) <= eps && Finite(x.t);
}

// ---- World or model space, by the camera --------------------------------------------------------------

enum class Frame : uint8_t { Unknown, Model, World };

inline const char* FrameText(Frame f) {
    switch (f) {
        case Frame::Model: return "model space";
        case Frame::World: return "world space";
        case Frame::Unknown: return "unknown space";
    }
    return "?";
}

// A rigid row matrix (unit, orthogonal axes, right x up = forward, w column 0,0,0,1), anywhere (the
// AC test starts at the origin).
inline bool LoadRigid(const uint8_t* p, Xf* out) {
    Xf x;
    if (!LoadMat4Xf(p, &x)) return false;
    const float eps = 2e-3f;
    for (V3 r : {x.r0, x.r1, x.r2})
        if (std::fabs(camwrite::Len(r) - 1) > eps) return false;
    if (std::fabs(camwrite::Dot(x.r0, x.r1)) > eps || std::fabs(camwrite::Dot(x.r0, x.r2)) > eps ||
        std::fabs(camwrite::Dot(x.r1, x.r2)) > eps)
        return false;
    if (camwrite::Len(camwrite::Cross(x.r0, x.r1) - x.r2) > 4 * eps) return false;
    *out = x;
    return true;
}

// The yaw of a direction on the floor (degrees, 0 = +Z, positive toward +X), for the log.
inline float YawDeg(V3 d) { return std::atan2(d.x, d.z) * 57.29578f; }

// The signed difference a - b in degrees, wrapped to -180..180.
inline float YawDiffDeg(float a, float b) {
    float d = std::fmod(a - b + 540.0f, 360.0f) - 180.0f;
    return d;
}

}  // namespace rv::body
