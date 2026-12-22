// M3, the AC's eyes: the bone maths (src/body/BodyPose.h): Havok's hkQsTransform and 4x4 rows into
// one transform, local and hierarchical buffers told apart by the skeleton's rest lengths, the chain
// composed up the parents, world or model space by the camera, a model's placement. Run:
//   build\bin\body_pose_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "body/BodyPose.h"

using namespace rv::body;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(V3 a, V3 b, float eps = 1e-4f) { return rv::camwrite::Len(a - b) < eps; }
Quat AxisAngle(V3 axis, float deg) {
    const float h = deg * 0.008726646f, s = std::sin(h);
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(h)};
}
void PutQs(std::vector<uint8_t>& buf, size_t i, V3 t, Quat q, V3 s = {1, 1, 1}) {
    const float f[12] = {t.x, t.y, t.z, 0, q.x, q.y, q.z, q.w, s.x, s.y, s.z, 0};
    std::memcpy(buf.data() + i * kQsSize, f, sizeof(f));
}
void PutMat(std::vector<uint8_t>& buf, size_t i, const Xf& x) {
    const float f[16] = {x.r0.x, x.r0.y, x.r0.z, 0, x.r1.x, x.r1.y, x.r1.z, 0,
                         x.r2.x, x.r2.y, x.r2.z, 0, x.t.x,  x.t.y,  x.t.z,  1};
    std::memcpy(buf.data() + i * kMat4Size, f, sizeof(f));
}
}  // namespace

int main() {
    // ---- One bone ----
    std::vector<uint8_t> one(kQsSize);
    PutQs(one, 0, {1, 2, 3}, AxisAngle({0, 1, 0}, 90));
    Xf x;
    Check(LoadBone(one.data(), BoneRep::Qs, &x), "an hkQsTransform loads");
    Check(Near(x.t, {1, 2, 3}) && Near(x.r2, {1, 0, 0}) && Near(x.r0, {0, 0, -1}) && Near(x.r1, {0, 1, 0}),
          "90 deg about +Y: z to +x, x to -z; translation kept");
    Check(Near(Apply(x, {0, 0, 1}), {2, 2, 3}), "a point one metre along the bone's z: one metre along +x from it");
    PutQs(one, 0, {0, 0, 0}, {0, 0, 0, 2});
    Check(!LoadBone(one.data(), BoneRep::Qs, &x), "a quaternion of length 2: refused");
    PutQs(one, 0, {0, 0, 0}, {}, {0, 1, 1});
    Check(!LoadBone(one.data(), BoneRep::Qs, &x), "a zero scale: refused");
    PutQs(one, 0, {NAN, 0, 0}, {});
    Check(!LoadBone(one.data(), BoneRep::Qs, &x), "a NaN translation: refused");
    PutQs(one, 0, {0, 0, 0}, {}, {2, 2, 2});
    Check(LoadBone(one.data(), BoneRep::Qs, &x) && Near(x.r0, {2, 0, 0}), "a scale of 2 scales the axes");

    std::vector<uint8_t> m4(kMat4Size);
    Xf rot;
    rot.r0 = {0, 0, -1};
    rot.r2 = {1, 0, 0};
    rot.t = {5, 0, 5};
    PutMat(m4, 0, rot);
    Check(LoadBone(m4.data(), BoneRep::Mat4, &x) && Near(x.r2, {1, 0, 0}) && Near(x.t, {5, 0, 5}), "a 4x4 row matrix loads");
    float bad[16];
    std::memcpy(bad, m4.data(), 64);
    bad[15] = 0;
    std::memcpy(m4.data(), bad, 64);
    Check(!LoadBone(m4.data(), BoneRep::Mat4, &x), "a 4x4 without (0,0,0,1) in its w column: refused");

    // ---- A small skeleton: root, pelvis, spine, neck, head, an arm ----
    const std::vector<int16_t> parents = {-1, 0, 1, 2, 3, 2};
    const std::vector<V3> refT = {{0, 0, 0}, {0, 3, 0}, {0, 1.5f, 0}, {0, 1.2f, 0.1f}, {0, 0.6f, 0.2f}, {1.4f, 1, 0}};
    std::vector<Xf> local(6);
    for (size_t i = 0; i < 6; ++i) local[i] = FromQs({refT[i], {}, {1, 1, 1}});
    local[0] = FromQs({{0, 0, 0}, AxisAngle({0, 1, 0}, 30), {1, 1, 1}});  // the root turned
    local[2] = FromQs({refT[2], AxisAngle({1, 0, 0}, 20), {1, 1, 1}});    // the spine bent
    local[5] = FromQs({refT[5], AxisAngle({0, 0, 1}, -40), {1, 1, 1}});   // the arm turned
    PoseFit f = FitPose(local, parents, refT);
    Check(f.space == PoseSpace::Local && f.checked == 5 && f.localOk == 5, "a local buffer: every bone at its rest offset");

    std::vector<Xf> model(6);
    bool composed = true;
    for (int i = 0; i < 6; ++i) composed &= ModelFromLocal(local, parents, i, &model[i]);
    Check(composed, "every bone composed up its parents");
    f = FitPose(model, parents, refT);
    Check(f.space == PoseSpace::Hierarchical && f.hierOk == 5, "a model-space buffer: every bone its rest length from its parent");
    const float neckLen = rv::camwrite::Len(model[3].t - model[2].t);
    Check(std::fabs(neckLen - rv::camwrite::Len(refT[3])) < 1e-4f, "the composed neck sits its rest length from the spine");
    Check(model[3].t.y > 4.5f && model[3].t.y < 5.8f, "the neck at about 5.6 m less the spine's bend");

    Xf viaFrame;
    Check(BoneInFrame(model, parents, PoseSpace::Hierarchical, 4, &viaFrame) && Near(viaFrame.t, model[4].t),
          "BoneInFrame: a hierarchical buffer as stored");
    Check(BoneInFrame(local, parents, PoseSpace::Local, 4, &viaFrame) && Near(viaFrame.t, model[4].t),
          "BoneInFrame: a local buffer composed");
    Check(!BoneInFrame(local, parents, PoseSpace::Unknown, 4, &viaFrame) && !BoneInFrame(local, parents, PoseSpace::Local, 9, &viaFrame),
          "BoneInFrame: unknown space or a bone past the end: no");
    const std::vector<int16_t> loop = {1, 0};
    Check(!ModelFromLocal({Xf{}, Xf{}}, loop, 0, &viaFrame), "a parent loop: refused, no hang");

    // In the world: the same pose placed 100 m away, turned.
    Xf place;
    place.r0 = {0, 0, -1};
    place.r2 = {1, 0, 0};
    place.t = {100, 10, -50};
    std::vector<Xf> world(6);
    for (int i = 0; i < 6; ++i) world[i] = Compose(model[i], place);
    f = FitPose(world, parents, refT);
    Check(f.space == PoseSpace::Hierarchical, "a world-space buffer is hierarchical too (lengths do not care where)");
    const V3 cam = place.t + V3{-8, 6, 0};
    Check(FrameByCamera(world[3].t, cam) == Frame::World, "the neck 10 m from the camera, 110 from the origin: world");
    Check(FrameByCamera(model[3].t, cam) == Frame::Model, "the neck 5 m from the origin, 110 from the camera: model");
    Check(FrameByCamera({500, 0, 0}, cam) == Frame::Unknown, "far from both: unknown");
    Check(FrameByCamera(world[3].t, world[3].t + V3{0, 0.5f, 0.8f}) == Frame::World,
          "our camera at the AC's head (under a metre): world");
    Check(PlacesNearCamera(place, model[3].t, cam) && !PlacesNearCamera(Xf{}, model[3].t, cam),
          "the placement puts the neck near the camera; the identity does not");

    // Garbage: neither.
    std::vector<Xf> junk(6);
    for (int i = 0; i < 6; ++i) junk[i].t = {static_cast<float>(i * i * 7 % 5), static_cast<float>(i * 3), -static_cast<float>(i)};
    Check(FitPose(junk, parents, refT).space == PoseSpace::Unknown, "a buffer of other numbers: unknown");
    Check(FitPose({}, parents, refT).space == PoseSpace::Unknown, "an empty buffer: unknown");

    // A whole buffer from bytes, 95 % plausible needed.
    std::vector<uint8_t> buf(20 * kQsSize);
    for (size_t i = 0; i < 20; ++i) PutQs(buf, i, {0, static_cast<float>(i), 0}, {});
    std::vector<Xf> bones;
    Check(LoadBones(buf.data(), 20, BoneRep::Qs, &bones) && bones.size() == 20 && Near(bones[19].t, {0, 19, 0}),
          "20 bones from bytes");
    PutQs(buf, 3, {0, 0, 0}, {0, 0, 0, 0});
    Check(LoadBones(buf.data(), 20, BoneRep::Qs, &bones) && Near(bones[3].t, {0, 0, 0}), "one bad bone of 20: still a buffer");
    PutQs(buf, 4, {0, 0, 0}, {0, 0, 0, 0});
    Check(!LoadBones(buf.data(), 20, BoneRep::Qs, &bones), "two bad of 20 (90 %): not a buffer");

    // A placement: rigid, not the identity's origin, no scale.
    std::vector<uint8_t> pm(kMat4Size);
    PutMat(pm, 0, place);
    Xf got;
    Check(LoadPlacement(pm.data(), &got) && Near(got.t, place.t), "a turned, moved rigid matrix: a placement");
    PutMat(pm, 0, Xf{});
    Check(!LoadPlacement(pm.data(), &got), "the identity at the origin: not a placement");
    Xf scaled = place;
    scaled.r0 = scaled.r0 * 2;
    PutMat(pm, 0, scaled);
    Check(!LoadPlacement(pm.data(), &got), "a scaled axis: not a placement");
    Xf mirrored = place;
    mirrored.r2 = mirrored.r2 * -1;
    PutMat(pm, 0, mirrored);
    Check(!LoadPlacement(pm.data(), &got), "a mirrored basis: not a placement");

    // Yaws for the log.
    Check(std::fabs(YawDeg({1, 0, 0}) - 90) < 1e-3f && std::fabs(YawDeg({0, 0, 1})) < 1e-3f, "yaw: +Z is 0, +X is 90");
    Check(std::fabs(YawDiffDeg(170, -170) + 20) < 1e-3f && std::fabs(YawDiffDeg(-170, 170) - 20) < 1e-3f,
          "yaw difference wraps across 180");

    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "PASSED", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
