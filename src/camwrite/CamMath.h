#pragma once

// M2 step P2, the first camera WRITE (docs/NATIVE-STEREO-RESEARCH.md section 6): the math that turns the
// game's camera matrix into ours. Pure (no Windows or game code): cam_math_selftest.
//
// The game's camera (run6's probe log, 2026-12-21, [live]): a perspective camera holds a 4x4 float
// world matrix at +0x10, row-vector convention, rows = right, up, forward, position (w column 0,0,0,1).
// right x up = forward, with +Y up: DirectX's left-handed frame (x right, y up, z forward), units look
// like metres. Example from the garage: right (-0.490, 0, -0.872), up (-0.094, 0.994, 0.053), forward
// (0.867, 0.108, -0.487), position (-17.48, 3.31, 12.52).
//
// OpenXR's poses (StereoPose.h) are right-handed with -Z forward; FromXr below mirrors Z.

#include <cmath>
#include <cstdint>
#include <cstring>

#include "xr/StereoMath.h"

namespace rv::camwrite {

struct V3 {
    float x = 0, y = 0, z = 0;
};

inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float Len(V3 a) { return std::sqrt(Dot(a, a)); }

// The camera as the game stores it: 16 floats, rows right, up, forward, position.
struct CamMatrix {
    float f[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

inline bool SameBits(const CamMatrix& a, const CamMatrix& b) { return std::memcmp(a.f, b.f, sizeof(a.f)) == 0; }

struct CamPose {
    V3 right{1, 0, 0}, up{0, 1, 0}, fwd{0, 0, 1}, pos{};
};

inline CamPose FromMatrix(const CamMatrix& m) {
    CamPose p;
    p.right = {m.f[0], m.f[1], m.f[2]};
    p.up = {m.f[4], m.f[5], m.f[6]};
    p.fwd = {m.f[8], m.f[9], m.f[10]};
    p.pos = {m.f[12], m.f[13], m.f[14]};
    return p;
}

// The w column stays the game's (0, 0, 0, 1 on a rigid matrix).
inline CamMatrix ToMatrix(const CamPose& p, const CamMatrix& like) {
    CamMatrix m = like;
    const V3 rows[4] = {p.right, p.up, p.fwd, p.pos};
    for (int r = 0; r < 4; ++r) {
        m.f[r * 4 + 0] = rows[r].x;
        m.f[r * 4 + 1] = rows[r].y;
        m.f[r * 4 + 2] = rows[r].z;
    }
    return m;
}

// Orthonormal axes (to eps), right x up = forward, w column 0,0,0,1, finite.
inline bool IsRigid(const CamMatrix& m, float eps = 1e-3f) {
    for (float v : m.f)
        if (!std::isfinite(v)) return false;
    if (std::fabs(m.f[3]) > eps || std::fabs(m.f[7]) > eps || std::fabs(m.f[11]) > eps ||
        std::fabs(m.f[15] - 1.0f) > eps)
        return false;
    const CamPose p = FromMatrix(m);
    if (std::fabs(Len(p.right) - 1) > eps || std::fabs(Len(p.up) - 1) > eps || std::fabs(Len(p.fwd) - 1) > eps)
        return false;
    if (std::fabs(Dot(p.right, p.up)) > eps || std::fabs(Dot(p.right, p.fwd)) > eps || std::fabs(Dot(p.up, p.fwd)) > eps)
        return false;
    const V3 c = Cross(p.right, p.up);
    return Len(c - p.fwd) < 4 * eps;
}

inline bool IsIdentity(const CamMatrix& m) { return SameBits(m, CamMatrix{}); }

// A camera the game is using: rigid and not the constructor's identity (cam2 stays at identity).
inline bool IsLiveCamera(const CamMatrix& m) { return IsRigid(m) && !IsIdentity(m); }

// ---- The test edits (rubiconvr_cam_test.txt) ----------------------------------------------------

// Moves the camera by `local` metres in its own frame: x along right, y along up, z along forward.
inline CamPose Offset(CamPose p, V3 local) {
    p.pos = p.pos + p.right * local.x + p.up * local.y + p.fwd * local.z;
    return p;
}

// Turns the camera about the WORLD's up axis (+Y) by `radians`: positive turns right (forward toward
// the old right). Each axis is rotated as a vector: x' = x c + z s, z' = -x s + z c.
inline V3 YawVec(V3 v, float c, float s) { return {v.x * c + v.z * s, v.y, -v.x * s + v.z * c}; }

inline CamPose YawWorld(CamPose p, float radians) {
    const float c = std::cos(radians), s = std::sin(radians);
    p.right = YawVec(p.right, c, s);
    p.up = YawVec(p.up, c, s);
    p.fwd = YawVec(p.fwd, c, s);
    return p;
}

// ---- The head (rubiconvr_cam_head.txt) ----------------------------------------------------------

// Game handedness (left-handed, +Z forward) from OpenXR's (right-handed, -Z forward): mirror Z. A
// rotation's quaternion mirrors as (-x, -y, z, w).
inline V3 FromXr(stereo::Vec3 v) { return {v.x, v.y, -v.z}; }
inline stereo::Quat FromXr(stereo::Quat q) { return {-q.x, -q.y, q.z, q.w}; }

inline stereo::Quat Mul(stereo::Quat a, stereo::Quat b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

inline V3 RotateV(stereo::Quat q, V3 v) {
    const stereo::Vec3 r = stereo::Rotate(q, {v.x, v.y, v.z});
    return {r.x, r.y, r.z};
}

// The yaw-only part of an OpenXR pose (about +Y), from where its forward (-Z) points on the floor.
inline stereo::Quat XrYawOnly(stereo::Quat q) {
    const stereo::Vec3 f = stereo::Rotate(q, {0, 0, -1});
    if (f.x * f.x + f.z * f.z < 1e-8f) return {};  // straight up or down: no yaw
    // Forward (-sin a, 0, -cos a) for a turn of a about +Y.
    const float a = std::atan2(-f.x, -f.z);
    return {0, std::sin(a * 0.5f), 0, std::cos(a * 0.5f)};
}

// The head relative to where it was when head mode began (its yaw only: looking up at the start does
// not tilt the world), in the game's handedness: rotation and position in the start's yaw frame.
struct HeadDelta {
    stereo::Quat q;  // game handedness
    V3 pos;          // metres, x right, y up, z forward of the start's facing
};

inline HeadDelta HeadFromXr(const stereo::Pose& start, const stereo::Pose& now) {
    const stereo::Quat yaw0 = XrYawOnly(start.q);
    const stereo::Quat inv = stereo::Conjugate(yaw0);
    const stereo::Quat rel = Mul(inv, now.q);
    const stereo::Vec3 d = stereo::Rotate(inv, stereo::Sub(now.p, start.p));
    return {FromXr(rel), FromXr(d)};
}

// An OpenXR vector (LOCAL, e.g. an eye's offset from the head) in the start's yaw frame, game handedness:
// HeadFromXr's rule for positions, without the start's own position.
inline V3 InStartFrame(const stereo::Pose& start, stereo::Vec3 v) {
    return FromXr(stereo::Rotate(stereo::Conjugate(XrYawOnly(start.q)), v));
}

// The game camera's yaw frame: its forward flattened onto the floor, +Y up, right = up x forward
// (the game's frame: right x up = forward). False when the camera looks straight up or down.
inline bool YawFrame(const CamPose& game, CamPose* out) {
    V3 f{game.fwd.x, 0, game.fwd.z};
    const float l = Len(f);
    if (l < 1e-4f) return false;
    f = f * (1.0f / l);
    out->fwd = f;
    out->up = {0, 1, 0};
    out->right = Cross(out->up, f);
    out->pos = game.pos;
    return true;
}

// The head-tracked camera: the game's position plus the head's movement (scaled), turned with the
// game camera's yaw; orientation = the game camera's yaw, then the head's rotation (yaw, pitch, roll).
// The game camera's own pitch and roll are dropped: the head looks up and down.
inline CamPose HeadCamera(const CamPose& game, const HeadDelta& head, float scale) {
    CamPose yaw;
    if (!YawFrame(game, &yaw)) return game;
    auto toWorld = [&](V3 v) { return yaw.right * v.x + yaw.up * v.y + yaw.fwd * v.z; };
    CamPose out;
    out.right = toWorld(RotateV(head.q, V3{1, 0, 0}));
    out.up = toWorld(RotateV(head.q, V3{0, 1, 0}));
    out.fwd = toWorld(RotateV(head.q, V3{0, 0, 1}));
    out.pos = game.pos + toWorld(head.pos) * scale;
    return out;
}

// --- Room scale (roomscale/RoomScale.h, docs/ROOM-SCALE.md) ---
// The head camera with room scale: the head's centre at `room` (RoomScale's Output.view: AC metres in the
// base's yaw frame, already scaled, held inside the reach) and the eye `eyeOffset` from it (the same frame:
// zero for the head file alone, the eye's offset times the eyes' scale in stereo); turned by `q` (the head's
// or the eye's rotation, HeadDelta.q). The room offset is the same for both eyes, so native stereo's right
// eye (this camera moved by the eye distance along its right axis) carries it as the left does.
inline CamPose RoomCamera(const CamPose& base, stereo::Quat q, V3 room, V3 eyeOffset) {
    return HeadCamera(base, HeadDelta{q, room + eyeOffset}, 1.0f);
}
// --- end Room scale ---

inline constexpr float kDegToRad = 0.017453292519943295f;

}  // namespace rv::camwrite
