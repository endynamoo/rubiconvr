// M2 P2: the camera write's math (src/camwrite/CamMath.h). Run:
//   build\bin\cam_math_selftest.exe
#include <cmath>
#include <cstdio>

#include "camwrite/CamMath.h"

using namespace rv::camwrite;
namespace st = rv::stereo;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) <= eps; }
bool Near(V3 a, V3 b, float eps = 1e-4f) { return Near(a.x, b.x, eps) && Near(a.y, b.y, eps) && Near(a.z, b.z, eps); }

// The garage camera from run6's probe log (cam0, frame 0 of burst 2).
CamMatrix Garage() {
    CamMatrix m;
    const float f[16] = {-0.4897f, -0.0000f, -0.8719f, 0.0f, -0.0940f, 0.9942f, 0.0528f, 0.0f,
                         0.8668f,  0.1078f,  -0.4869f, 0.0f, -17.4755f, 3.3075f, 12.5248f, 1.0f};
    for (int i = 0; i < 16; ++i) m.f[i] = f[i];
    return m;
}

st::Quat AxisAngle(float x, float y, float z, float rad) {
    const float s = std::sin(rad * 0.5f);
    return {x * s, y * s, z * s, std::cos(rad * 0.5f)};
}
}  // namespace

int main() {
    // ---- The layout read from the log ----
    const CamMatrix g = Garage();
    const CamPose p = FromMatrix(g);
    Check(IsRigid(g), "run6's garage camera is rigid (orthonormal rows, right x up = forward)");
    Check(IsLiveCamera(g) && !IsLiveCamera(CamMatrix{}), "identity (cam2) is not a live camera");
    Check(Near(Cross(p.right, p.up), p.fwd, 2e-3f), "right x up = forward (DirectX's left-handed frame)");
    Check(Near(p.pos, {-17.4755f, 3.3075f, 12.5248f}), "row 3 is the position");
    CamMatrix bad = g;
    bad.f[0] = 2.0f;
    Check(!IsRigid(bad), "a scaled row is not rigid");
    bad = g;
    bad.f[5] = NAN;
    Check(!IsRigid(bad), "a NaN is not rigid");
    Check(SameBits(ToMatrix(p, g), g), "pose -> matrix round trip keeps every bit");

    // ---- offset ----
    const CamPose o = Offset(p, {0.5f, 0, 0});
    Check(Near(o.pos - p.pos, p.right * 0.5f), "offset 0.5 0 0 moves half a metre along the camera's right");
    Check(Near(o.fwd, p.fwd) && Near(o.up, p.up), "offset keeps the orientation");
    const CamPose o2 = Offset(p, {0, 1, 2});
    Check(Near(o2.pos - p.pos, p.up + p.fwd * 2.0f), "offset 0 1 2: up 1, forward 2");

    // ---- yaw ----
    CamPose level;  // looking down +Z
    const CamPose y90 = YawWorld(level, 90 * kDegToRad);
    Check(Near(y90.fwd, {1, 0, 0}) && Near(y90.right, {0, 0, -1}) && Near(y90.up, {0, 1, 0}),
          "yaw +90 turns right: forward becomes the old right (+X)");
    const CamPose y15 = YawWorld(p, 15 * kDegToRad);
    Check(IsRigid(ToMatrix(y15, g)), "yaw keeps the matrix rigid");
    Check(Near(y15.pos, p.pos), "yaw keeps the position");
    const float flatOld = std::atan2(p.fwd.x, p.fwd.z), flatNew = std::atan2(y15.fwd.x, y15.fwd.z);
    Check(Near(flatNew - flatOld, 15 * kDegToRad, 1e-3f), "yaw 15 turns the heading by 15 degrees");
    Check(Near(y15.fwd.y, p.fwd.y), "yaw keeps the pitch");

    // ---- handedness: OpenXR (RH, -Z forward) to the game (LH, +Z forward) ----
    // OpenXR: turning the head right is a NEGATIVE rotation about +Y.
    const st::Quat xrRight = AxisAngle(0, 1, 0, -30 * kDegToRad);
    const V3 fwdRight = RotateV(FromXr(xrRight), V3{0, 0, 1});
    Check(fwdRight.x > 0.49f && Near(fwdRight.y, 0) && fwdRight.z > 0.86f, "head turned right looks toward +X in the game");
    const st::Quat xrUp = AxisAngle(1, 0, 0, 20 * kDegToRad);  // OpenXR: looking up is positive about +X
    const V3 fwdUp = RotateV(FromXr(xrUp), V3{0, 0, 1});
    Check(fwdUp.y > 0.34f && fwdUp.z > 0.93f, "head looking up looks toward +Y in the game");
    Check(Near(FromXr(st::Vec3{0.1f, 0.2f, -0.3f}), {0.1f, 0.2f, 0.3f}), "a step forward (-Z in OpenXR) is +Z in the game");

    // ---- the head relative to its start ----
    st::Pose start;
    start.q = AxisAngle(0, 1, 0, 40 * kDegToRad);  // facing 40 degrees left at the start
    start.p = {1, 1.6f, -2};
    HeadDelta d = HeadFromXr(start, start);
    Check(Near(d.pos, {}) && Near(d.q.w, 1, 1e-5f), "no movement from the start: identity");
    st::Pose leaned = start;
    leaned.p = st::Add(start.p, st::Rotate(start.q, {0.2f, 0, 0}));  // 20 cm to the start's right
    d = HeadFromXr(start, leaned);
    Check(Near(d.pos, {0.2f, 0, 0}), "a lean to the start facing's right is +X in the start's frame");
    st::Pose stepped = start;
    stepped.p = st::Add(start.p, st::Rotate(start.q, {0, 0, -0.5f}));  // half a metre forward
    d = HeadFromXr(start, stepped);
    Check(Near(d.pos, {0, 0, 0.5f}), "a step forward is +Z");
    st::Pose pitchedStart = start;
    pitchedStart.q = st::Quat{};
    pitchedStart.q = AxisAngle(1, 0, 0, 30 * kDegToRad);  // looking up at the start: only yaw is the reference
    d = HeadFromXr(pitchedStart, pitchedStart);
    Check(RotateV(d.q, V3{0, 0, 1}).y > 0.49f, "the start's pitch is not taken away (only its yaw is the reference)");

    // ---- the head camera ----
    HeadDelta none;
    const CamPose h0 = HeadCamera(p, none, 1.0f);
    CamPose yaw;
    Check(YawFrame(p, &yaw), "the garage camera has a yaw frame");
    Check(Near(h0.fwd, yaw.fwd, 1e-4f) && Near(h0.up, {0, 1, 0}), "a still head: the game's yaw, level");
    Check(Near(h0.pos, p.pos), "a still head: the game's position");
    Check(IsRigid(ToMatrix(h0, g)), "the head camera is rigid");
    HeadDelta turned;
    turned.q = FromXr(AxisAngle(0, 1, 0, -90 * kDegToRad));  // head turned 90 right
    const CamPose h1 = HeadCamera(p, turned, 1.0f);
    Check(Near(h1.fwd, yaw.right, 1e-4f), "head turned 90 right: the camera looks along the game's right");
    HeadDelta moved;
    moved.pos = {0, 0, 1};  // a metre forward
    const CamPose h2 = HeadCamera(p, moved, 2.0f);
    Check(Near(h2.pos - p.pos, yaw.fwd * 2.0f), "a metre forward, scale 2: two units along the game's level forward");
    CamPose straightDown;
    straightDown.fwd = {0, -1, 0};
    straightDown.up = {0, 0, 1};
    straightDown.right = {1, 0, 0};
    CamPose ignored;
    Check(!YawFrame(straightDown, &ignored), "a camera looking straight down has no yaw frame");
    Check(Near(HeadCamera(straightDown, turned, 1).fwd, straightDown.fwd), "and the head camera leaves it as the game's");

    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "PASSED", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
