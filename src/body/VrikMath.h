#pragma once

// M3, the VRIK body (docs/VRIK-V1-BUILD.md): the maths of posing the AC's arms from the player's hands.
// Pure (no Windows or game code): vrik_math_selftest.
//
// - hkQsTransform (BodyPose.h's Qs: translation, rotation, scale) composed and inverted, a local
//   (parent-relative) pose composed up the parents into model space and back. Translations are scaled by
//   the parent's scale, as BodyPose.h's Compose does; the inverse is exact for a uniform scale only, so the
//   writer refuses a chain whose scales are not 1 (UnitScale).
// - The arm's bones by name (FindArm) and its pieces: upper arm, forearm and hand, each moved as one rigid
//   piece with every bone below it, so twist helpers, armour links, fingers and the weapon bone come along.
// - Two-bone IK (shoulder, elbow, wrist) with an elbow hint, an elbow angle range and a shoulder cone.
// - The player's space (OpenXR LOCAL) to the AC's model space: origin at the headset / the Head bone,
//   scaled by AC arm length / human arm length, turned from the view's base yaw to the model's front.
//
// The game's frame is left-handed (x right, y up, z forward; camwrite/CamMath.h); the quaternion product
// and rotation are the same formulas in either handedness, and every frame here is built from vectors with
// one cross-product rule, so nothing depends on which it is.
//
// The idea of rigid pieces, the elbow kept off the straight and folded ends, the elbow direction made
// perpendicular to the reach and held in the lower half of its circle, and the hand's directions from an
// OpenXR grip pose are Genkō: Fallen Tsushima's (endynamoo/tsushimavr, MIT, same author:
// src/game/NativeArms.h, PoseArm, ElbowDirection, TargetFromGrip, branch test/next). Written anew here:
// Genkō's works on 4x4 rows in centimetres with fixed joint numbers; this one on hkQsTransform in metres
// with bones found by name and lengths measured from the live pose.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "body/BodyPose.h"

namespace rv::vrik {

using body::Qs;
using camwrite::V3;
using stereo::Quat;

inline constexpr float kPi = 3.14159265358979f;
inline constexpr float kRad = 0.017453292519943295f;

// ---- Vectors and quaternions --------------------------------------------------------------------------

using camwrite::Cross;
using camwrite::Dot;
using camwrite::Len;
inline bool Finite(V3 v) { return body::Finite(v); }
inline V3 Lerp(V3 a, V3 b, float t) { return a + (b - a) * t; }

// Unit length; false (unchanged) for a zero or non-finite vector.
inline bool Unit(V3* v) {
    const float l = Len(*v);
    if (!(l > 1e-6f) || !std::isfinite(l)) return false;
    *v = *v * (1.0f / l);
    return true;
}
inline V3 UnitOr(V3 v, V3 fallback) { return Unit(&v) ? v : fallback; }

inline Quat QMul(Quat a, Quat b) { return camwrite::Mul(a, b); }
inline Quat QConj(Quat q) { return stereo::Conjugate(q); }
inline V3 Rot(Quat q, V3 v) { return camwrite::RotateV(q, v); }
inline bool FiniteQ(Quat q) { return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w); }
inline Quat QNorm(Quat q) {
    const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (!(n > 1e-6f) || !std::isfinite(n)) return {};
    return {q.x / n, q.y / n, q.z / n, q.w / n};
}
inline Quat AxisAngle(V3 axis, float radians) {
    if (!Unit(&axis)) return {};
    const float s = std::sin(radians * 0.5f);
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(radians * 0.5f)};
}
// The angle between two rotations, radians (0..pi). From the turn between them (its vector part against its
// w), not from acos of their dot product: near 1 that turns a quaternion's rounding (1e-6) into 0.1 degrees,
// and run51's writer took every bone of the body for a moved one (76 to 122 written where the arms have 54).
inline float QAngle(Quat a, Quat b) {
    const Quat d = QMul(QConj(a), b);
    return 2.0f * std::atan2(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z), std::fabs(d.w));
}
// The angle between two directions, radians.
inline float AngleBetween(V3 a, V3 b) {
    const float l = Len(a) * Len(b);
    if (!(l > 1e-9f)) return 0.0f;
    const float c = Dot(a, b) / l;
    return std::acos(c > 1.0f ? 1.0f : (c < -1.0f ? -1.0f : c));
}
// The shorter way from a to b (not through the far side), normalised; t 0..1.
inline Quat Nlerp(Quat a, Quat b, float t) {
    const float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    const float s = d < 0 ? -1.0f : 1.0f;
    return QNorm({a.x + (b.x * s - a.x) * t, a.y + (b.y * s - a.y) * t, a.z + (b.z * s - a.z) * t, a.w + (b.w * s - a.w) * t});
}

// From a toward b the shorter way, by at most `most` radians; `held` counts one when it was not all the way.
inline Quat TurnToward(Quat a, Quat b, float most, int* held = nullptr) {
    Quat d = QMul(b, QConj(a));  // d a = b
    if (d.w < 0) d = {-d.x, -d.y, -d.z, -d.w};
    const V3 axis{d.x, d.y, d.z};
    const float angle = 2.0f * std::atan2(Len(axis), d.w);
    if (!(angle > most)) return b;
    if (held) ++*held;
    return QNorm(QMul(AxisAngle(axis, most > 0 ? most : 0), a));
}

inline float WrapPi(float a) {
    a = std::fmod(a + kPi, 2 * kPi);
    if (a < 0) a += 2 * kPi;
    return a - kPi;
}

// Any unit vector perpendicular to `v` (unit).
inline V3 AnyPerpendicular(V3 v) {
    const V3 other = std::fabs(v.x) < 0.8f ? V3{1, 0, 0} : V3{0, 1, 0};
    return UnitOr(Cross(v, other), V3{0, 0, 1});
}

// The shortest turn carrying direction a onto b.
inline Quat Arc(V3 a, V3 b) {
    if (!Unit(&a) || !Unit(&b)) return {};
    const float d = Dot(a, b);
    if (d < -0.99999f) return AxisAngle(AnyPerpendicular(a), kPi);
    const V3 c = Cross(a, b);
    return QNorm({c.x, c.y, c.z, 1.0f + d});
}

// The rotation whose images of the x, y and z axes are e0, e1 and e2 (orthonormal, e2 = e0 x e1).
inline Quat FromAxes(V3 e0, V3 e1, V3 e2) {
    // m[i][j]: row i, column j; the columns are the axes' images.
    const float m00 = e0.x, m10 = e0.y, m20 = e0.z, m01 = e1.x, m11 = e1.y, m21 = e1.z, m02 = e2.x, m12 = e2.y, m22 = e2.z;
    const float tr = m00 + m11 + m22;
    Quat q;
    if (tr > 0) {
        const float s = std::sqrt(tr + 1.0f) * 2.0f;
        q = {(m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25f * s};
    } else if (m00 > m11 && m00 > m22) {
        const float s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
        q = {0.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s};
    } else if (m11 > m22) {
        const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
        q = {(m01 + m10) / s, 0.25f * s, (m12 + m21) / s, (m02 - m20) / s};
    } else {
        const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
        q = {(m02 + m20) / s, (m12 + m21) / s, 0.25f * s, (m10 - m01) / s};
    }
    return QNorm(q);
}

// A frame from a direction and a hint: e0 along `axis`, e1 as near `hint` as it can be, e2 = e0 x e1.
// False when the hint lies along the axis (or either is zero).
inline bool MakeFrame(V3 axis, V3 hint, V3 e[3]) {
    if (!Unit(&axis)) return false;
    V3 h = hint - axis * Dot(hint, axis);
    if (!(Len(h) > 1e-3f * Len(hint)) || !Unit(&h)) return false;
    e[0] = axis;
    e[1] = h;
    e[2] = Cross(axis, h);
    return true;
}

// The turn carrying the frame (a0, h0) onto (a1, h1); the shortest arc from a0 to a1 when a hint is of no use.
inline Quat PieceTurn(V3 a0, V3 h0, V3 a1, V3 h1) {
    V3 f0[3], f1[3];
    if (!MakeFrame(a0, h0, f0) || !MakeFrame(a1, h1, f1)) return Arc(a0, a1);
    return QNorm(QMul(FromAxes(f1[0], f1[1], f1[2]), QConj(FromAxes(f0[0], f0[1], f0[2]))));
}

// ---- hkQsTransform ---------------------------------------------------------------------------------------

inline V3 MulPer(V3 a, V3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }

// `child` (in its parent's space) into the space `parent` is in.
inline Qs Mul(const Qs& parent, const Qs& child) {
    Qs out;
    out.t = parent.t + Rot(parent.q, MulPer(parent.s, child.t));
    out.q = QNorm(QMul(parent.q, child.q));
    out.s = MulPer(parent.s, child.s);
    return out;
}

// Mul(Inverse(a), a) is the identity (exact for a uniform scale).
inline Qs Inverse(const Qs& a) {
    Qs out;
    out.q = QConj(a.q);
    out.s = {1.0f / a.s.x, 1.0f / a.s.y, 1.0f / a.s.z};
    out.t = MulPer(out.s, Rot(out.q, a.t)) * -1.0f;
    return out;
}

inline Qs LocalFromModel(const Qs& parentModel, const Qs& model) { return Mul(Inverse(parentModel), model); }

inline bool UnitScale(const Qs& x, float eps = 2e-3f) {
    return std::fabs(x.s.x - 1) < eps && std::fabs(x.s.y - 1) < eps && std::fabs(x.s.z - 1) < eps;
}

// How far apart two transforms are: metres and radians.
struct QsDiff {
    float metres = 0, radians = 0;
};
inline QsDiff Diff(const Qs& a, const Qs& b) { return {Len(a.t - b.t), QAngle(a.q, b.q)}; }

// Bone i in model space from a local pose, composed up its parents. False on a bad parent or a loop.
inline bool ModelFromLocal(const std::vector<Qs>& local, const std::vector<int16_t>& parents, int i, Qs* out) {
    const int n = static_cast<int>(std::min(local.size(), parents.size()));
    if (i < 0 || i >= n) return false;
    Qs x = local[i];
    int p = parents[i];
    for (int guard = 0; p >= 0; ++guard) {
        if (p >= n || guard > n) return false;
        x = Mul(local[p], x);
        p = parents[p];
    }
    *out = x;
    return true;
}

// The ten floats of an hkQsTransform (0x30 bytes) that carry it; floats 3 and 11 (the padding of the
// translation and the scale) stay as they are in `p`.
inline void StoreQs(uint8_t* p, const Qs& x) {
    const float t[3] = {x.t.x, x.t.y, x.t.z}, q[4] = {x.q.x, x.q.y, x.q.z, x.q.w}, s[3] = {x.s.x, x.s.y, x.s.z};
    std::memcpy(p, t, sizeof(t));
    std::memcpy(p + 16, q, sizeof(q));
    std::memcpy(p + 32, s, sizeof(s));
}

// Finite, a unit quaternion, a sane scale and place: what may be written.
inline bool Writable(const Qs& x) { return body::PlausibleQs(x) && Len(x.t) < 1e4f; }

// ---- The skeleton's tree ------------------------------------------------------------------------------------

inline bool IsUnder(const std::vector<int16_t>& parents, int bone, int root) {
    const int n = static_cast<int>(parents.size());
    for (int guard = 0; bone >= 0 && bone < n && guard <= n; ++guard) {
        if (bone == root) return true;
        bone = parents[bone];
    }
    return false;
}

// `root` and every bone below it, in index order.
inline std::vector<int> Subtree(const std::vector<int16_t>& parents, int root) {
    std::vector<int> out;
    for (int i = 0; i < static_cast<int>(parents.size()); ++i)
        if (IsUnder(parents, i, root)) out.push_back(i);
    return out;
}

// `x` (model space) turned by `turn` about `pivot`, the pivot then carried to `toPivot`.
inline Qs MoveRigid(const Qs& x, Quat turn, V3 pivot, V3 toPivot) {
    Qs out = x;
    out.t = toPivot + Rot(turn, x.t - pivot);
    out.q = QNorm(QMul(turn, x.q));
    return out;
}

// ---- The arm's bones ------------------------------------------------------------------------------------------

inline constexpr int kFingers = 5;
inline constexpr int kFingerJoints = 3;

struct ArmBones {
    int side = 0;          // 0 left, 1 right
    int clavicle = -1;     // L_Clavicle
    int joint = -1;        // L_ArmJoint: the shoulder joint the arm part hangs from
    int upper = -1;        // L_UpperArm: the shoulder of the IK
    int fore = -1;         // L_ForeArm: the elbow
    int wrist = -1;        // L_Wrist when it carries the hand, else the hand: the wrist of the IK
    int hand = -1;         // L_Hand: the grip point
    int weapon = -1;       // L_Weapon_00
    int finger[kFingers][kFingerJoints];  // L_Finger0, L_Finger01, L_Finger02 ... L_Finger42 (-1: none)
    int fingerBones = 0;

    ArmBones() {
        for (auto& f : finger)
            for (int& j : f) j = -1;
    }
    bool Usable() const { return upper >= 0 && fore >= 0 && wrist >= 0 && hand >= 0; }
};

inline int FindBone(const std::vector<std::string>& names, const std::string& name) {
    for (size_t i = 0; i < names.size(); ++i)
        if (names[i] == name) return static_cast<int>(i);
    return -1;
}

// The arm by the AC skeleton's names (run32's bone list: ... L_ArmJoint < Root_L_UpperArm < L_UpperArm <
// L_ForeArm < L_Wrist < Root_L_Hand < L_Hand < L_Finger0 < L_Finger01 < L_Finger02 ...). The chain must be
// one line of parents: upper above fore above wrist above (or equal to) hand.
inline ArmBones FindArm(const std::vector<std::string>& names, const std::vector<int16_t>& parents, int side) {
    ArmBones a;
    a.side = side;
    const std::string p = side == 0 ? "L_" : "R_";
    a.clavicle = FindBone(names, p + "Clavicle");
    a.joint = FindBone(names, p + "ArmJoint");
    a.upper = FindBone(names, p + "UpperArm");
    a.fore = FindBone(names, p + "ForeArm");
    a.hand = FindBone(names, p + "Hand");
    a.weapon = FindBone(names, p + "Weapon_00");
    const int w = FindBone(names, p + "Wrist");
    a.wrist = w >= 0 && a.hand >= 0 && IsUnder(parents, a.hand, w) ? w : a.hand;
    for (int f = 0; f < kFingers; ++f) {
        for (int j = 0; j < kFingerJoints; ++j) {
            char name[24];
            if (j == 0) std::snprintf(name, sizeof(name), "%sFinger%d", p.c_str(), f);
            else std::snprintf(name, sizeof(name), "%sFinger%d%d", p.c_str(), f, j);
            a.finger[f][j] = FindBone(names, name);
            if (a.finger[f][j] >= 0) ++a.fingerBones;
        }
    }
    const bool line = a.upper >= 0 && a.fore >= 0 && a.wrist >= 0 && a.upper != a.fore && a.fore != a.wrist &&
                      IsUnder(parents, a.fore, a.upper) && IsUnder(parents, a.wrist, a.fore);
    if (!line) a.upper = a.fore = a.wrist = -1;
    return a;
}

// ---- Two-bone IK -------------------------------------------------------------------------------------------------

struct ArmLimits {
    float elbowMinDeg = 20.0f;    // the elbow's inner angle: never folded past this ...
    float elbowMaxDeg = 175.0f;   // ... never quite straight (the elbow's plane stays defined)
    float shoulderDeg = 150.0f;   // the upper arm stays within this of the cone's axis (180: no cone)
};

// The elbow's direction: `pole` made perpendicular to the unit `reach`, its upward part (along the unit
// `up`) at most `maxUp` (0: the lower half of its circle). False when the pole lies along the reach.
// After Genkō's NativeArms.h ElbowDirection.
inline bool ElbowDirection(V3 pole, V3 reach, V3 up, float maxUp, V3* out) {
    V3 d = pole - reach * Dot(pole, reach);
    if (!(Dot(d, d) > 1e-4f * Dot(pole, pole)) || !Unit(&d)) return false;
    if (Dot(d, up) > maxUp) {
        // Down the circle on the same side, to the limit.
        V3 level = Cross(up, reach);
        if (Unit(&level)) {
            const V3 rising = Cross(reach, level);  // unit: the steepest way up on the circle
            const float steepest = Dot(rising, up);
            const float rise = steepest > 1e-4f ? std::min(maxUp / steepest, 1.0f) : 0.0f;
            const float flat = std::sqrt(std::max(0.0f, 1.0f - rise * rise)) * (Dot(d, level) >= 0 ? 1.0f : -1.0f);
            d = level * flat + rising * rise;
        }
    }
    *out = d;
    return true;
}

struct TwoBone {
    V3 elbow, wrist;
    bool clamped = false;  // the target was out of the arm's range: the wrist is not on it
    float short_ = 0;      // metres from the wrist to the target
};

// A reach eased toward the arm's whole length: unchanged up to `soft` short of it, then ever closer to it and
// never there. Without it the elbow snaps as the arm comes straight: its angle changes by 9 rad for each metre
// of the hand at 175 degrees (this AC's lengths), under 1 with 7 % of the arm to ease over.
inline float SoftReach(float d, float whole, float soft) {
    const float from = whole - soft;
    if (!(soft > 1e-4f) || !(d > from)) return d;
    return from + soft * (1.0f - std::exp(-(d - from) / soft));
}

// The distance from shoulder to wrist for an elbow inner angle.
inline float ReachFor(float l1, float l2, float elbowDeg) {
    return std::sqrt(std::max(0.0f, l1 * l1 + l2 * l2 - 2 * l1 * l2 * std::cos(elbowDeg * kRad)));
}

// The elbow and wrist for a shoulder, two lengths and a target; the elbow on the side `elbowDir` (unit,
// perpendicular to the reach or not: its perpendicular part is used). False when the numbers are of no use.
inline bool SolveTwoBone(V3 shoulder, float l1, float l2, V3 target, V3 elbowDir, const ArmLimits& lim, TwoBone* out) {
    if (!Finite(shoulder) || !Finite(target) || !(l1 > 1e-3f) || !(l2 > 1e-3f) || !std::isfinite(l1) || !std::isfinite(l2))
        return false;
    V3 reach = target - shoulder;
    const float wanted = Len(reach);
    if (!std::isfinite(wanted)) return false;
    if (!Unit(&reach)) reach = UnitOr(elbowDir * -1.0f, V3{0, -1, 0});  // the target on the shoulder: any way
    const float lo = ReachFor(l1, l2, lim.elbowMinDeg), hi = ReachFor(l1, l2, lim.elbowMaxDeg);
    const float d = std::clamp(wanted, std::min(lo, hi), std::max(lo, hi));
    const float along = (l1 * l1 - l2 * l2 + d * d) / (2 * d);
    const float outward = std::sqrt(std::max(0.0f, l1 * l1 - along * along));
    V3 e = elbowDir - reach * Dot(elbowDir, reach);
    if (!Unit(&e)) e = AnyPerpendicular(reach);
    out->elbow = shoulder + reach * along + e * outward;
    out->wrist = shoulder + reach * d;
    out->short_ = std::fabs(wanted - d);
    out->clamped = out->short_ > 1e-4f;
    return true;
}

// `dir` (unit) held within `maxDeg` of `axis` (unit): unchanged inside the cone, else on its edge, on the
// side it was.
inline V3 ClampToCone(V3 dir, V3 axis, float maxDeg, bool* clamped = nullptr) {
    if (clamped) *clamped = false;
    if (maxDeg >= 179.9f) return dir;
    const float limit = maxDeg * kRad;
    if (AngleBetween(dir, axis) <= limit) return dir;
    V3 side = dir - axis * Dot(dir, axis);
    if (!Unit(&side)) side = AnyPerpendicular(axis);
    if (clamped) *clamped = true;
    return axis * std::cos(limit) + side * std::sin(limit);
}

// ---- One arm ---------------------------------------------------------------------------------------------------------

struct ArmGoal {
    V3 grip;                 // where the hand bone should be, model space
    bool haveHand = false;   // the hand's turn from the two directions below (else it goes with the forearm)
    V3 fingers, thumb;       // unit, model space: along the open fingers, and from the little finger to the thumb
    bool haveTurn = false;   // the hand bone's rotation itself, model space, instead of the two directions
    Quat turn;
    V3 pole{0, -1, 0};       // where the elbow should point, model space
    bool haveElbow = false;  // the elbow's direction itself (ElbowField, ElbowKeeper), instead of the pole
    V3 elbowDir;             // unit, model space; the part across the reach is used
    V3 up{0, 1, 0};          // the model's up
    bool haveCone = false;   // the shoulder cone's axis, model space (unit)
    V3 coneAxis;
    bool haveHinge = false;  // the elbow's hinge in the upper arm's own frame (unit), when it is known
    V3 hingeLocal;
    float weight = 1.0f;     // 0: the game's pose; 1: the goal
};

struct ArmSolved {
    bool ok = false;
    const char* why = "";    // when not ok (a constant)
    float l1 = 0, l2 = 0;
    V3 shoulder, elbow, wrist, grip;  // after the solve, model space
    bool clamped = false;    // out of reach or folded: the hand is not on the goal
    bool coned = false;      // the shoulder cone held the upper arm
    float miss = 0;          // metres from the hand bone to the goal
    float elbowDeg = 0;      // the elbow's inner angle
    int moved = 0;           // bones changed
};

inline float InnerAngleDeg(V3 shoulder, V3 elbow, V3 wrist) { return AngleBetween(shoulder - elbow, wrist - elbow) / kRad; }

// The hand's own directions from the pose: along the fingers (the hand bone to the middle finger's first
// joint) and from the little finger's first joint to the index's. False without those finger bones.
inline bool HandAxes(const std::vector<Qs>& model, const ArmBones& a, V3* fingers, V3* across) {
    const int mid = a.finger[2][0], index = a.finger[1][0], little = a.finger[4][0];
    if (a.hand < 0 || mid < 0 || index < 0 || little < 0) return false;
    V3 f = model[mid].t - model[a.hand].t, x = model[index].t - model[little].t;
    if (!Unit(&f) || !Unit(&x)) return false;
    *fingers = f;
    *across = x;
    return true;
}

// Poses one arm of a model-space pose so its hand bone meets the goal: the upper arm's, the forearm's and
// the hand's bones (each with everything below it) are moved in `model`; nothing else is touched, and no
// bone changes its distance to its parent. Out of reach, the arm points at the goal. Returns false,
// changing nothing, when the arm or the goal is of no use (`why` says which).
inline ArmSolved SolveArm(std::vector<Qs>* model, const std::vector<int16_t>& parents, const ArmBones& a, const ArmGoal& g,
                          const ArmLimits& lim) {
    ArmSolved r;
    const int n = static_cast<int>(std::min(model->size(), parents.size()));
    if (!a.Usable() || a.upper >= n || a.fore >= n || a.wrist >= n || a.hand >= n) {
        r.why = "the arm's bones are not all there";
        return r;
    }
    std::vector<Qs>& m = *model;
    const V3 s0 = m[a.upper].t, e0 = m[a.fore].t, w0 = m[a.wrist].t, grip0 = m[a.hand].t;
    r.l1 = Len(e0 - s0);
    r.l2 = Len(w0 - e0);
    if (!Finite(s0) || !Finite(e0) || !Finite(w0) || !(r.l1 > 0.02f) || !(r.l2 > 0.02f) || r.l1 > 100 || r.l2 > 100) {
        r.why = "the arm's lengths are not an arm's";
        return r;
    }
    if (!Finite(g.grip) || !Finite(g.pole) || !(g.weight > 0)) {
        r.why = "no goal";
        return r;
    }
    const float weight = std::min(g.weight, 1.0f);
    const V3 goal = Lerp(grip0, g.grip, weight);
    const V3 u0 = e0 - s0, f0 = w0 - e0;

    // The hand's turn, when the goal says how it is held and the pose shows how it lies now.
    Quat handTurn;
    bool ownHand = false;
    V3 fingers0, across0;
    if (g.haveTurn && FiniteQ(g.turn)) {
        handTurn = Nlerp(Quat{}, QMul(QNorm(g.turn), QConj(m[a.hand].q)), weight);
        ownHand = true;
    } else if (g.haveHand && HandAxes(m, a, &fingers0, &across0)) {
        V3 f1[3], f0f[3];
        if (MakeFrame(g.fingers, g.thumb, f1) && MakeFrame(fingers0, across0, f0f)) {
            handTurn = Nlerp(Quat{}, PieceTurn(fingers0, across0, g.fingers, g.thumb), weight);
            ownHand = true;
        }
    }

    // The hinge now: the upper arm's own axis when it is known, else the plane the arm is bent in.
    V3 hinge0;
    bool haveHinge0 = false;
    if (g.haveHinge) {
        hinge0 = Rot(m[a.upper].q, g.hingeLocal);
        haveHinge0 = Unit(&hinge0);
    }
    if (!haveHinge0) {
        hinge0 = Cross(u0, f0);
        haveHinge0 = Len(hinge0) > 0.05f * r.l1 * r.l2 && Unit(&hinge0);  // bent by 3 degrees or more
    }

    // The wrist's target is the goal less the wrist-to-grip offset as the hand will be turned, which, when the
    // hand goes with the forearm, is only known after a solve: solved again until it settles (the offset is
    // short against the arm, so a few passes do).
    TwoBone tb;
    Quat upperTurn, foreTurn;
    V3 wristOffset = ownHand ? Rot(handTurn, grip0 - w0) : grip0 - w0;
    for (int pass = 0; pass < (ownHand ? 1 : 8); ++pass) {
        const V3 wristGoal = goal - wristOffset;
        V3 reach = wristGoal - s0;
        if (!Unit(&reach)) reach = UnitOr(u0, V3{0, -1, 0});
        V3 elbowDir;
        if (g.haveElbow) {
            elbowDir = g.elbowDir - reach * Dot(g.elbowDir, reach);
            if (!Unit(&elbowDir)) elbowDir = AnyPerpendicular(reach);
        } else if (!ElbowDirection(g.pole, reach, g.up, 0.0f, &elbowDir) && !ElbowDirection(u0, reach, g.up, 0.0f, &elbowDir)) {
            elbowDir = AnyPerpendicular(reach);
        }
        if (!SolveTwoBone(s0, r.l1, r.l2, wristGoal, elbowDir, lim, &tb)) {
            r.why = "the goal is of no use";
            return r;
        }
        r.clamped = tb.clamped;
        // The shoulder cone: the upper arm held on its edge, the forearm then pointed at the goal.
        bool coned = false;
        if (g.haveCone) {
            const V3 dir = ClampToCone(UnitOr(tb.elbow - s0, reach), g.coneAxis, lim.shoulderDeg, &coned);
            if (coned) {
                r.coned = true;
                tb.elbow = s0 + dir * r.l1;
                V3 fore = wristGoal - tb.elbow;
                if (!Unit(&fore)) fore = dir;
                // The elbow's own range still holds.
                const float inner = AngleBetween(dir * -1.0f, fore) / kRad;
                if (inner < lim.elbowMinDeg) {
                    V3 axis = Cross(dir * -1.0f, fore);
                    if (!Unit(&axis)) axis = AnyPerpendicular(dir);
                    fore = Rot(AxisAngle(axis, lim.elbowMinDeg * kRad), dir * -1.0f);
                }
                tb.wrist = tb.elbow + fore * r.l2;
                r.clamped = Len(tb.wrist - wristGoal) > 1e-4f;
            }
        }
        const V3 u1 = tb.elbow - s0, f1 = tb.wrist - tb.elbow;
        // The hinge then: from the elbow's own direction, which stays exact however straight the arm is (the
        // cross product of two bones nearly in line is mostly rounding).
        V3 hinge1 = coned ? Cross(u1, f1) : Cross(elbowDir, reach);
        if (haveHinge0 && Unit(&hinge1)) {
            upperTurn = PieceTurn(u0, hinge0, u1, hinge1);
            foreTurn = PieceTurn(f0, hinge0, f1, hinge1);
        } else {
            upperTurn = Arc(u0, u1);
            foreTurn = Arc(f0, f1);
        }
        if (!ownHand) {
            handTurn = foreTurn;
            const V3 next = Rot(handTurn, grip0 - w0);
            const bool settled = Len(next - wristOffset) < 1e-4f;
            if (settled) break;  // the pose just solved is for this offset
            wristOffset = next;
        }
    }
    if (!FiniteQ(upperTurn) || !FiniteQ(foreTurn) || !FiniteQ(handTurn) || !Finite(tb.elbow) || !Finite(tb.wrist)) {
        r.why = "the solve was not finite";
        return r;
    }

    for (int i = 0; i < n; ++i) {
        if (!IsUnder(parents, i, a.upper)) continue;
        if (IsUnder(parents, i, a.wrist)) m[i] = MoveRigid(m[i], handTurn, w0, tb.wrist);
        else if (IsUnder(parents, i, a.fore)) m[i] = MoveRigid(m[i], foreTurn, e0, tb.elbow);
        else m[i] = MoveRigid(m[i], upperTurn, s0, s0);
        ++r.moved;
    }
    r.ok = true;
    r.shoulder = s0;
    r.elbow = m[a.fore].t;
    r.wrist = m[a.wrist].t;
    r.grip = m[a.hand].t;
    r.miss = Len(r.grip - g.grip);
    r.elbowDeg = InnerAngleDeg(r.shoulder, r.elbow, r.wrist);
    return r;
}

// One bone of a model-space pose turned about its own place, with everything below it: the test write's
// pose (and a finger joint's curl). Returns the bones changed.
inline int TurnSubtree(std::vector<Qs>* model, const std::vector<int16_t>& parents, int bone, Quat turn, bool withChildren = true) {
    const int n = static_cast<int>(std::min(model->size(), parents.size()));
    if (bone < 0 || bone >= n) return 0;
    const V3 pivot = (*model)[bone].t;
    int moved = 0;
    for (int i = 0; i < n; ++i) {
        if (i != bone && (!withChildren || !IsUnder(parents, i, bone))) continue;
        (*model)[i] = MoveRigid((*model)[i], turn, pivot, pivot);
        ++moved;
    }
    return moved;
}

// The fingers closed by `curl` (0: as the game has them .. 1): every joint of fingers 1 to 4 turned by
// curl x `maxDeg`, the thumb's (finger 0) by half of it, all about the hand's hinge (across the fingers: from
// the little finger's first joint to the index's, made perpendicular to the fingers). `flip` turns the other
// way (which way a joint closes is not known until it is seen). A first hold pose, not Genkō's contact
// fingers (FingerPose.h needs the world's surfaces). Returns the bones changed; 0 without finger bones.
inline int CurlFingers(std::vector<Qs>* model, const std::vector<int16_t>& parents, const ArmBones& a, float curl,
                       float maxDeg, bool flip) {
    V3 fingers, across;
    if (!(curl > 1e-3f) || !HandAxes(*model, a, &fingers, &across)) return 0;
    V3 hinge = across - fingers * Dot(across, fingers);
    if (!Unit(&hinge)) return 0;
    const float sign = flip ? -1.0f : 1.0f;
    int moved = 0;
    for (int f = 0; f < kFingers; ++f) {
        const float deg = std::min(curl, 1.0f) * maxDeg * (f == 0 ? 0.5f : 1.0f) * sign;
        for (int j = 0; j < kFingerJoints; ++j) {
            if (a.finger[f][j] < 0) continue;
            // Each joint turns with the ones above it and then by its own share, about the same direction.
            moved += TurnSubtree(model, parents, a.finger[f][j], AxisAngle(hinge, deg * kRad));
        }
    }
    return moved;
}

// ---- The player's space to the AC's ------------------------------------------------------------------------------

// The model's own directions from the skeleton: up (+Y), right (from the left shoulder to the right one,
// level), forward = right x up (the game's rule, CamMath.h). False without both shoulders apart.
struct ModelAxes {
    V3 right{1, 0, 0}, up{0, 1, 0}, fwd{0, 0, 1};
};
inline bool AxesFromShoulders(V3 leftShoulder, V3 rightShoulder, ModelAxes* out) {
    V3 r = rightShoulder - leftShoulder;
    r.y = 0;
    if (!Unit(&r)) return false;
    out->right = r;
    out->up = {0, 1, 0};
    out->fwd = Cross(r, out->up);
    return true;
}

struct MapSettings {
    float scale = 6.0f;       // AC metres per player metre for the hand's offset from the origin
    float moveScale = 1.0f;   // ... for the head's own movement from its reference (the head camera's scale)
    float yawRad = 0;         // the view's base yaw minus the model's yaw, the game's convention (atan2(x, z))
    bool flipX = false;       // the model's right is -X
    bool fromShoulder = false;  // the origin: the player's shoulder onto the AC's, not the headset onto Head
    V3 shoulderInHead{0.18f, -0.22f, -0.08f};  // the player's right shoulder from the headset, metres, in the
                                               // head's yaw frame (x right, y up, z forward); x mirrored left
};

struct HandGoal {
    V3 grip;          // model space
    V3 fingers, thumb;  // unit, model space
};

// A vector of the view-base frame (x right, y up, z forward of the view's base) in the model's frame.
inline V3 BaseToModel(V3 v, const MapSettings& s) {
    V3 m = camwrite::YawVec(v, std::cos(s.yawRad), std::sin(s.yawRad));
    if (s.flipX) m.x = -m.x;
    return m;
}

// ... and back.
inline V3 ModelToBase(V3 v, const MapSettings& s) {
    if (s.flipX) v.x = -v.x;
    return camwrite::YawVec(v, std::cos(s.yawRad), -std::sin(s.yawRad));
}

// One hand's goal. `ref`: the head's reference pose (the pose the view's base yaw belongs to); `head` and
// `grip`: the headset and the hand's OpenXR grip pose now, all LOCAL. `anchor`: the Head bone in model
// space (the eyes), or with fromShoulder the AC's shoulder for this side (0 left, 1 right).
// The grip pose's axes are OpenXR's: -Z from the little finger to the thumb, +X the palm's normal, so the
// open fingers point along -Y on both hands (after Genkō's TargetFromGrip).
inline HandGoal MapHand(const stereo::Pose& ref, const stereo::Pose& head, const stereo::Pose& grip, V3 anchor, int side,
                        const MapSettings& s) {
    const V3 headMove = camwrite::InStartFrame(ref, stereo::Sub(head.p, ref.p));
    V3 offset;
    if (s.fromShoulder) {
        // The player's shoulder: under the headset, turned with the head's own yaw.
        const stereo::Pose headYaw{camwrite::XrYawOnly(head.q), head.p};
        const V3 sh = s.shoulderInHead;
        const stereo::Vec3 local{side == 0 ? -sh.x : sh.x, sh.y, -sh.z};  // OpenXR: -Z forward
        const stereo::Vec3 shoulder = stereo::ToParent(headYaw, local);
        offset = camwrite::InStartFrame(ref, stereo::Sub(grip.p, shoulder)) * s.scale;
    } else {
        offset = headMove * s.moveScale + camwrite::InStartFrame(ref, stereo::Sub(grip.p, head.p)) * s.scale;
    }
    HandGoal g;
    g.grip = anchor + BaseToModel(offset, s);
    g.fingers = UnitOr(BaseToModel(camwrite::InStartFrame(ref, stereo::Rotate(grip.q, {0, -1, 0})), s), V3{0, 0, 1});
    g.thumb = UnitOr(BaseToModel(camwrite::InStartFrame(ref, stereo::Rotate(grip.q, {0, 0, -1})), s), V3{0, 1, 0});
    return g;
}

// The elbow's hint for a side: out, down and back of the model, by the three weights.
inline V3 ElbowPole(const ModelAxes& ax, int side, float out, float down, float back) {
    const V3 outward = side == 0 ? ax.right * -1.0f : ax.right;
    return UnitOr(outward * out + ax.up * -down + ax.fwd * -back, V3{0, -1, 0});
}

// ---- The elbow's direction ---------------------------------------------------------------------------------------------

// Where the elbow goes for a reach (unit, model space), from the chest's axes and the pole's three weights: the
// pole's direction for an arm held down and ahead, carried to every other reach by the shortest turn. A pole
// made perpendicular to the reach (ElbowDirection) has no answer along the pole and none along its opposite,
// and the elbow whips round near both; here only one such reach is left, up and behind the shoulder.
inline V3 ElbowField(const ModelAxes& ax, int side, V3 reach, float out, float down, float back) {
    const V3 home = UnitOr(ax.fwd - ax.up, V3{0, -1, 0});
    const V3 pole = ElbowPole(ax, side, out, down, back);
    V3 e = pole - home * Dot(pole, home);
    if (!Unit(&e)) e = UnitOr((ax.fwd + ax.up) * -1.0f, AnyPerpendicular(home));
    return Rot(Arc(home, reach), e);
}

// The elbow's direction from frame to frame, in the chest's own frame: last frame's is carried along with the
// reach, then turned about it toward the wanted one, no faster than `speed`. When the wanted one is about
// opposite, it keeps going round the way it was going (no dithering between the two ways).
struct ElbowKeeper {
    bool have = false;
    V3 reach, elbow;   // unit, in the chest's frame
    float way = 0;     // the sign of the last turn
    void Reset() { have = false; }
    V3 Step(V3 newReach, V3 want, float speed, float dt) {
        want = want - newReach * Dot(want, newReach);
        if (!Unit(&want)) want = AnyPerpendicular(newReach);
        V3 e = want;
        if (have) {
            V3 t = Rot(Arc(reach, newReach), elbow);
            t = t - newReach * Dot(t, newReach);
            if (Unit(&t)) {
                float a = std::atan2(Dot(Cross(t, want), newReach), Dot(t, want));
                if (std::fabs(a) > 150 * kRad && way != 0 && a * way < 0) a += way > 0 ? 2 * kPi : -2 * kPi;
                const float most = speed * std::max(dt, 0.0f);
                const float step = std::clamp(a, -most, most);
                way = a > 0 ? 1.0f : a < 0 ? -1.0f : 0.0f;
                e = Rot(AxisAngle(newReach, step), t);
            }
        }
        have = true;
        reach = newReach;
        elbow = e;
        return e;
    }
};

// ---- The chest under the head --------------------------------------------------------------------------------------------

// The head's yaw in the view base's frame, radians (positive to the right), from its right axis: it holds when
// the player looks straight down at the chest, where the forward direction has none. After Genkō's
// src/game/NativeSpine.h GazeHeading. False when the head lies on its side.
inline bool HeadYaw(const stereo::Pose& ref, const stereo::Pose& head, float* out) {
    const Quat rel = camwrite::FromXr(QMul(QConj(camwrite::XrYawOnly(ref.q)), head.q));
    const V3 r = Rot(rel, V3{1, 0, 0});
    if (!(r.x * r.x + r.z * r.z > 0.04f)) return false;
    *out = std::atan2(-r.z, r.x);
    return true;
}

struct TorsoLimits {
    float limit = 100 * kRad;   // the chest's most turn from the body's front (180 deg: all the way round)
    float smooth = 0.15f;       // seconds for 63 % of the way
    float slack = 20 * kRad;    // the head turns this far before the chest goes along at once
};
inline constexpr float kTorsoSettle = 1.5f;         // seconds: inside the slack the chest comes under the head this slowly
inline constexpr float kTorsoSpeed = 240 * kRad;    // the chest's fastest turn against the VIEW
inline constexpr float kTorsoSide = 30 * kRad;      // past straight behind by this before the chest changes sides

// The chest's turn against the legs. Everything is kept in the VIEW's frame, where the player is: when the
// game turns the body under the view the chest stays where it is, and only its turn against the legs changes.
// Past the limit the chest stops there and the rest of the angle is the arms' (they reach for the hands, which
// stay in the view). Genkō's chest eases back to the front when the gaze passes behind (NativeSpine.h
// TwistGoal); this one stays on its side until the view is 30 degrees past straight behind, because an AC
// stands still with its legs the other way for as long as the player only looks and aims.
struct TorsoFollow {
    bool have = false;
    float follow = 0;   // the yaw the shoulders want, in the view base's frame
    float twist = 0;    // the chest against the body's front
    float front = 0;    // the body's front in the view base's frame, last frame
    float want = 0;     // the turn asked for, before the limit (for the log)
    void Reset() { *this = TorsoFollow{}; }
    float Step(float headYaw, float bodyFront, float dt, const TorsoLimits& l) {
        const bool turret = l.limit >= kPi - 1e-3f;
        if (!have) {
            have = true;
            follow = headYaw;
            front = bodyFront;
            want = WrapPi(follow - bodyFront);
            twist = std::clamp(want, -l.limit, l.limit);
            return twist;
        }
        twist -= WrapPi(bodyFront - front);
        front = bodyFront;
        if (std::fabs(twist) > kPi + kTorsoSide || turret) twist = WrapPi(twist);
        const float off = WrapPi(headYaw - follow);
        float go = off * (1.0f - std::exp(-dt / kTorsoSettle));
        const float past = std::fabs(off) - l.slack;
        if (past > std::fabs(go)) go = off > 0 ? past : -past;
        follow = WrapPi(follow + go);
        want = WrapPi(follow - bodyFront);
        float step;
        if (turret) {
            step = WrapPi(want - twist);
        } else {
            if (twist > 0 && want < 0 && want + 2 * kPi < kPi + kTorsoSide) want += 2 * kPi;
            else if (twist < 0 && want > 0 && want - 2 * kPi > -kPi - kTorsoSide) want -= 2 * kPi;
            step = std::clamp(want, -l.limit, l.limit) - twist;
        }
        if (l.smooth > 1e-4f) step *= 1.0f - std::exp(-dt / l.smooth);
        twist += std::clamp(step, -kTorsoSpeed * dt, kTorsoSpeed * dt);
        return twist;
    }
};

// ---- A fade that time drives ------------------------------------------------------------------------------------------------

inline constexpr double kHoldSeconds = 0.25;   // a loss shorter than this changes nothing
inline constexpr float kFadeSeconds = 0.25f;   // in, and out after the hold

struct TimedFade {
    float f = 0;
    double lastGood = -1e9;
    // `now` in seconds, `dt` since the last step. Good: toward 1. Lost for up to kHoldSeconds: as it was. Longer: toward 0.
    float Step(bool good, double now, float dt) {
        if (good) {
            lastGood = now;
            f += dt / kFadeSeconds;
        } else if (now - lastGood > kHoldSeconds) {
            f -= dt / kFadeSeconds;
        }
        f = std::clamp(f, 0.0f, 1.0f);
        return f;
    }
};

// ---- Smoothing (optional) --------------------------------------------------------------------------------------------

// One-pole smoothing of a goal: `seconds` is the time to cover 63 % of a step (0: none).
struct GoalSmoother {
    bool have = false;
    HandGoal g;
    HandGoal Step(const HandGoal& in, float dt, float seconds) {
        if (!have || !(seconds > 1e-4f) || !(dt >= 0) || dt > 0.25f) {
            g = in;
            have = true;
            return g;
        }
        const float a = 1.0f - std::exp(-dt / seconds);
        g.grip = Lerp(g.grip, in.grip, a);
        g.fingers = UnitOr(Lerp(g.fingers, in.fingers, a), in.fingers);
        g.thumb = UnitOr(Lerp(g.thumb, in.thumb, a), in.thumb);
        return g;
    }
    void Reset() { have = false; }
};

}  // namespace rv::vrik
