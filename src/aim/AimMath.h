#pragma once

// The hand aim's maths (docs/SHOT-AIM.md 2): a ray to the game's shot matrix and back, angles, and which axis of
// the weapon bone is the barrel. Pure: shot_aim_selftest.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "body/BodyPose.h"
#include "camwrite/CamMath.h"

namespace rv::shots {

using camwrite::Cross;
using camwrite::Dot;
using camwrite::Len;
using camwrite::V3;

inline constexpr float kDegPerRad = 57.29577951308232f;

inline bool Finite(V3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// `v` at unit length; false when it has none.
inline bool Unit(V3 v, V3* out) {
    const float l = Len(v);
    if (!std::isfinite(l) || l < 1e-6f) return false;
    *out = v * (1.0f / l);
    return true;
}

// The angle between two directions, degrees (any lengths). Exact for small angles too.
inline float AngleDeg(V3 a, V3 b) { return std::atan2(Len(Cross(a, b)), Dot(a, b)) * kDegPerRad; }

inline float YawDeg(V3 d) { return std::atan2(d.x, d.z) * kDegPerRad; }
inline float PitchDeg(V3 d) { return std::atan2(d.y, std::sqrt(d.x * d.x + d.z * d.z)) * kDegPerRad; }

// The game's shot matrix: three rows of four, columns X, Y, Z (the shot's direction) and the muzzle's place.
// X = up x Z, so X, Y, Z are right-handed as the identity is.
inline bool ShotMatrix(V3 origin, V3 dir, float out[12]) {
    V3 z, x;
    if (!Finite(origin) || !Unit(dir, &z)) return false;
    const V3 up = std::fabs(z.y) > 0.999f ? V3{1, 0, 0} : V3{0, 1, 0};
    if (!Unit(Cross(up, z), &x)) return false;
    const V3 y = Cross(z, x);
    const float m[12] = {x.x, y.x, z.x, origin.x, x.y, y.y, z.y, origin.y, x.z, y.z, z.z, origin.z};
    for (int i = 0; i < 12; ++i) out[i] = m[i];
    return true;
}

inline V3 ShotDir(const float m[12]) { return {m[2], m[6], m[10]}; }
inline V3 ShotOrigin(const float m[12]) { return {m[3], m[7], m[11]}; }

// A shot matrix the game made: finite, its three axes unit and square.
inline bool IsShotMatrix(const float m[12]) {
    for (int i = 0; i < 12; ++i)
        if (!std::isfinite(m[i])) return false;
    const V3 x{m[0], m[4], m[8]}, y{m[1], m[5], m[9]}, z = ShotDir(m);
    for (V3 a : {x, y, z})
        if (std::fabs(Len(a) - 1) > 0.02f) return false;
    return std::fabs(Dot(x, y)) < 0.03f && std::fabs(Dot(y, z)) < 0.03f && std::fabs(Dot(x, z)) < 0.03f;
}

// ---- The weapon bone ----------------------------------------------------------------------------------------

// A bone of the model's space in the world: the AC's rotation and place carry the model as it is.
inline body::Xf BoneInWorld(const body::Qs& bone, stereo::Quat acRot, V3 acPos) {
    const body::Xf b = body::FromQs(bone);
    body::Xf w;
    w.r0 = camwrite::RotateV(acRot, b.r0);
    w.r1 = camwrite::RotateV(acRot, b.r1);
    w.r2 = camwrite::RotateV(acRot, b.r2);
    w.t = camwrite::RotateV(acRot, b.t) + acPos;
    return w;
}

// A world point in the bone's own frame (its scale taken out).
inline V3 ToBone(const body::Xf& bone, V3 p) {
    const V3 d = p - bone.t;
    auto along = [&](V3 r) { return Dot(d, r) / (std::max)(Dot(r, r), 1e-9f); };
    return {along(bone.r0), along(bone.r1), along(bone.r2)};
}

// The barrel, from the muzzle's place in the weapon bone's frame: the bone's axis nearest to it (0..5: +X -X +Y
// -Y +Z -Z). -1 when the muzzle is too near the bone, or not clearly along one axis.
inline int BarrelAxis(V3 muzzle) {
    const float l = Len(muzzle);
    if (!(l > 0.3f) || !std::isfinite(l)) return -1;
    const float a[3] = {muzzle.x, muzzle.y, muzzle.z};
    int best = 0;
    for (int i = 1; i < 3; ++i)
        if (std::fabs(a[i]) > std::fabs(a[best])) best = i;
    if (std::fabs(a[best]) / l < 0.8f) return -1;
    return best * 2 + (a[best] < 0 ? 1 : 0);
}
inline const char* AxisText(int axis) {
    static const char* const names[6] = {"+X", "-X", "+Y", "-Y", "+Z", "-Z"};
    return axis >= 0 && axis < 6 ? names[axis] : "?";
}
inline V3 AxisInWorld(const body::Xf& bone, int axis) {
    const V3 r = axis / 2 == 0 ? bone.r0 : axis / 2 == 1 ? bone.r1 : bone.r2;
    return axis & 1 ? r * -1.0f : r;
}

// `fwd`'s heading, raised `upDeg` above the horizon (the writer's test ray).
inline V3 Raised(V3 fwd, float upDeg) {
    V3 f{fwd.x, 0, fwd.z};
    if (!Unit(f, &f)) f = {0, 0, 1};
    const float a = upDeg / kDegPerRad;
    return f * std::cos(a) + V3{0, std::sin(a), 0};
}

}  // namespace rv::shots
