// The AC's place from Havok's world (src/body/HavokWorld.h): the hkTransform, hknpBody, hknpMotion and
// hknpCharacterProxy views at the offsets read from the exe's own reflection, a body's yaw, and the
// chase-offset classifier. A simulated chase camera follows an AC that stands, then boosts 30 m and
// turns; among the bodies: the AC, a world fixture, an enemy flying off, a point 18 m straight below the
// camera (run22's load) and a point carried with the camera. Only the AC qualifies, and only once it
// travelled; standing, it holds but does not qualify. Run:
//   build\bin\havok_place_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "body/HavokWorld.h"

using namespace rv::acplace;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) < eps; }
bool Near(V3 a, V3 b, float eps = 1e-3f) { return rv::camwrite::Len(a - b) < eps; }

// An hkTransform turned `deg` about +Y, at `t`: columns x, y, z, then the translation (w lanes junk, as
// Havok leaves them).
void PutXf(uint8_t* p, float deg, V3 t) {
    const float r = deg * 0.017453293f, c = std::cos(r), s = std::sin(r);
    const float f[16] = {c, 0, -s, 7.0f, 0, 1, 0, -3.0f, s, 0, c, 123.0f, t.x, t.y, t.z, 1.0f};
    std::memcpy(p, f, sizeof(f));
}
template <class T>
void Put(std::vector<uint8_t>& b, uint32_t off, T v) {
    std::memcpy(b.data() + off, &v, sizeof(T));
}

// A chase camera behind and above `ac`, looking along `yawDeg`, lagging `lag` metres.
CamPose ChaseCam(V3 ac, float yawDeg, float lag = 0) {
    const float r = yawDeg * 0.017453293f;
    const V3 f{std::sin(r), 0, std::cos(r)};
    CamPose p;
    const V3 back = f * -(12.0f + lag);
    p.pos = ac + back + V3{0, 4, 0};
    V3 look = ac + V3{0, 2, 0} - p.pos;
    look = look * (1.0f / rv::camwrite::Len(look));
    p.fwd = look;
    p.right = rv::camwrite::Cross(V3{0, 1, 0}, look);
    p.right = p.right * (1.0f / rv::camwrite::Len(p.right));
    p.up = rv::camwrite::Cross(look, p.right);
    return p;
}

void TestTransform() {
    uint8_t raw[64];
    HkXf x;
    PutXf(raw, 0, {1, 2, 3});
    Check(ParseHkTransform(raw, &x) && Near(x.t, {1, 2, 3}), "an identity hkTransform parses, translation at +0x30");
    float yaw = 0;
    Check(IdentityRotation(x) && !BodyYaw(x, &yaw), "the identity rotation has no yaw (a proxy's upright capsule)");
    PutXf(raw, 90, {0, 0, 0});
    Check(ParseHkTransform(raw, &x) && BodyYaw(x, &yaw) && Near(yaw, 90, 0.01f), "turned 90 deg: +Z points along +X, yaw 90");
    PutXf(raw, -135, {0, 0, 0});
    Check(ParseHkTransform(raw, &x) && BodyYaw(x, &yaw) && Near(yaw, -135, 0.01f), "turned -135 deg: yaw -135");
    float f[16];
    PutXf(raw, 30, {0, 0, 0});
    std::memcpy(f, raw, 64);
    f[0] *= 1.2f;
    std::memcpy(raw, f, 64);
    Check(!ParseHkTransform(raw, &x), "a stretched axis is not a rotation");
    PutXf(raw, 30, {0, 0, 0});
    std::memcpy(f, raw, 64);
    f[13] = std::nanf("");
    std::memcpy(raw, f, 64);
    Check(!ParseHkTransform(raw, &x), "a NaN translation is refused");
    PutXf(raw, 0, {0, 0, 0});
    std::memcpy(f, raw, 64);
    f[8] = -f[8], f[9] = -f[9], f[10] = -f[10];
    std::memcpy(raw, f, 64);
    Check(!ParseHkTransform(raw, &x), "a mirrored (left-handed) basis is refused");
}

void TestBody() {
    std::vector<uint8_t> b(kBodySize, 0);
    PutXf(b.data(), 45, {10, 1, -20});
    Put<uint32_t>(b, 0x40, 17);            // motionId
    Put<uint32_t>(b, 0x44, 0x20);          // flags
    Put<uint32_t>(b, 0x6C, 0xABCD);        // collisionFilterInfo
    Put<uint32_t>(b, 0x70, 0x05000123);    // id: index 0x123, high bits set
    Put<uint64_t>(b, 0x90, 0x1234567890ull);
    BodyView v;
    ParseBody(b.data(), &v);
    Check(v.rigid && Near(v.xf.t, {10, 1, -20}), "a body's transform at +0x00");
    Check(v.motionId == 17 && v.flags == 0x20 && v.filter == 0xABCD && v.userData == 0x1234567890ull,
          "a body's motionId +0x40, flags +0x44, filter +0x6C, userData +0x90");
    Check(BodyInUse(v, 0x123) && !BodyInUse(v, 0x124), "a body is in use at the index its id's low 24 bits name");
    Check(BodyMoves(v), "a body with a motion moves");
    Put<uint32_t>(b, 0x70, 0x00FFFFFF);
    ParseBody(b.data(), &v);
    Check(!BodyInUse(v, 0xFFFFFF) && !BodyInUse(v, 0), "an unused body (id 0x00FFFFFF) is not in use");
    Put<uint32_t>(b, 0x70, 5);
    Put<uint32_t>(b, 0x40, 0);
    ParseBody(b.data(), &v);
    Check(BodyInUse(v, 5) && !BodyMoves(v), "a body on the static motion (0) is map collision");
    std::vector<uint8_t> bad(kBodySize, 0);
    Put<uint32_t>(bad, 0x70, 7);
    ParseBody(bad.data(), &v);
    Check(!BodyInUse(v, 7), "a body whose transform is all zeros is not in use");
}

void TestMotionAndProxy() {
    std::vector<uint8_t> m(kMotionSize, 0);
    Put<float>(m, 0x00, 1.0f), Put<float>(m, 0x04, 2.0f), Put<float>(m, 0x08, 3.0f);
    Put<uint32_t>(m, 0x28, 0x77);
    Put<float>(m, 0x40, 30.0f), Put<float>(m, 0x44, -1.0f), Put<float>(m, 0x48, 4.0f), Put<float>(m, 0x4C, 1e30f);
    MotionView mv;
    Check(ParseMotion(m.data(), &mv) && Near(mv.com, {1, 2, 3}) && Near(mv.vel, {30, -1, 4}) && mv.firstBody == 0x77,
          "a motion's centre of mass +0x00, first body +0x28, linear velocity +0x40 (the speed limit in w ignored)");
    Put<float>(m, 0x44, std::nanf(""));
    Check(!ParseMotion(m.data(), &mv), "a NaN velocity is refused");

    std::vector<uint8_t> p(kProxyReadSize, 0);
    Put<uint64_t>(p, 0x30, 0xDEAD0000ull);
    Put<uint32_t>(p, 0x38, 0x42);
    PutXf(p.data() + 0x50, 0, {5, 6, 7});
    Put<float>(p, 0xB0, 1.5f), Put<float>(p, 0xB4, 0.0f), Put<float>(p, 0xB8, -2.5f);
    ProxyView pv;
    Check(ParseProxy(p.data(), &pv) && Near(pv.xf.t, {5, 6, 7}) && Near(pv.vel, {1.5f, 0, -2.5f}) && pv.bodyId == 0x42 &&
              pv.userData == 0xDEAD0000ull,
          "a proxy's userData +0x30, bodyId +0x38, transform +0x50, velocity +0xB0");
    std::vector<uint8_t> z(kProxyReadSize, 0);
    Check(!ParseProxy(z.data(), &pv), "a proxy with no transform does not parse");
}

void TestCameraLocal() {
    const CamPose cam = ChaseCam({0, 0, 0}, 0);
    const V3 l = CameraLocal(cam, {0, 2, 0});
    Check(Near(l.x, 0, 1e-3f) && Near(l.y, 0, 1e-3f) && Near(l.z, std::sqrt(12.0f * 12 + 2 * 2), 1e-3f),
          "the AC's middle is straight ahead of the chase camera, 12.2 m");
    Check(InChaseBox(CameraLocal(cam, {0, 0, 0})), "the AC's feet are in the chase box");
    Check(!InChaseBox(CameraLocal(cam, cam.pos + V3{0, -18, 0})), "18 m straight below the camera is not");
    Check(!InChaseBox(CameraLocal(cam, cam.pos + cam.fwd * 1.0f)), "1 m ahead (a camera copy) is not");
}

void TestChase() {
    ChaseTrack ac, fixture, enemy, below, carried;
    // Standing 4 s, the camera swinging 30 deg round the AC.
    V3 pos{100, 5, 200};
    float yaw = 0;
    for (int i = 0; i < 16; ++i) {
        const CamPose cam = ChaseCam(pos, yaw + i * 2.0f);
        ac.Add(cam, pos);
        fixture.Add(cam, {130, 5, 230});
        enemy.Add(cam, pos + V3{static_cast<float>(i) * 3.0f, 0, 20});
        below.Add(cam, cam.pos + V3{0, -18, 0});
        carried.Add(cam, cam.pos + cam.fwd * 0.5f);
    }
    ChaseTrack::Stats s = ac.Get();
    Check(ChaseTrack::Holds(s) && !ChaseTrack::Qualifies(s), "standing: the AC holds (steady in the chase box) but does not qualify");
    Check(!ChaseTrack::Holds(fixture.Get()), "standing: a fixture 42 m off does not hold");
    // Boosting 30 m straight along +Z in 2 s (8 looks), the camera lagging up to 3 m, then turning 90 deg.
    for (int i = 1; i <= 8; ++i) {
        pos = pos + V3{0, 0, 3.75f};
        const CamPose cam = ChaseCam(pos, yaw + 30.0f, (i % 4) * 0.75f);
        ac.Add(cam, pos);
        fixture.Add(cam, {130, 5, 230});
        enemy.Add(cam, pos + V3{static_cast<float>(16 + i) * 3.0f, static_cast<float>(i), 20});
        below.Add(cam, cam.pos + V3{0, -18, 0});
        carried.Add(cam, cam.pos + cam.fwd * 0.5f);
    }
    for (int i = 1; i <= 8; ++i) {
        const CamPose cam = ChaseCam(pos, 30.0f + i * 7.5f, 1.0f);
        ac.Add(cam, pos);
        fixture.Add(cam, {130, 5, 230});
        enemy.Add(cam, pos + V3{static_cast<float>(24 + i) * 3.0f, 8, 20});
        below.Add(cam, cam.pos + V3{0, -18, 0});
        carried.Add(cam, cam.pos + cam.fwd * 0.5f);
    }
    s = ac.Get();
    Check(ChaseTrack::Qualifies(s), "after a 30 m boost and a turn: the AC qualifies");
    std::printf("      (the AC: %d looks, spread %.2f m, travel %.1f m, %.0f%% in the box)\n", s.looks, s.spread, s.travel,
                s.inBox * 100);
    Check(!ChaseTrack::Qualifies(fixture.Get()), "the fixture does not (it drifts through the camera's frame)");
    Check(!ChaseTrack::Qualifies(enemy.Get()), "the enemy flying off does not");
    Check(!ChaseTrack::Qualifies(below.Get()), "the point 18 m below the camera does not (out of the box)");
    Check(!ChaseTrack::Qualifies(carried.Get()), "the point carried with the camera does not (too near)");
    ac.Reset();
    Check(ac.Looks() == 0 && !ChaseTrack::Holds(ac.Get()), "a reset (a camera cut) forgets the looks");
    // The window: 12 looks are needed; 40 are kept, so a long stand after the boost loses the travel but
    // still holds.
    ChaseTrack w;
    V3 q{0, 0, 0};
    for (int i = 0; i < 10; ++i) {
        q = q + V3{0, 0, 3};
        w.Add(ChaseCam(q, 0), q);
    }
    Check(!ChaseTrack::Qualifies(w.Get()), "10 looks of boosting: not yet (12 needed)");
    for (int i = 0; i < 2; ++i) {
        q = q + V3{0, 0, 3};
        w.Add(ChaseCam(q, 0), q);
    }
    Check(ChaseTrack::Qualifies(w.Get()), "12 looks, 36 m: qualifies");
    for (int i = 0; i < ChaseTrack::kWindow; ++i) w.Add(ChaseCam(q, 0), q);
    s = w.Get();
    Check(!ChaseTrack::Qualifies(s) && ChaseTrack::Holds(s) && s.looks == ChaseTrack::kWindow,
          "then 10 s standing: the window holds no travel, the body still holds");
}

// PlayerIns's own turn near +0x5F0: a yaw quaternion and a rotation's rows are found, with their yaws;
// the identity, a non-unit quaternion and a position are not.
void TestTurns() {
    std::vector<uint8_t> b(0x200, 0);
    const float h = 60.0f * 0.008726646f;
    const float yawQ[4] = {0, std::sin(h), 0, std::cos(h)};
    std::memcpy(b.data() + 0x40, yawQ, 16);
    const float ident[4] = {0, 0, 0, 1};
    std::memcpy(b.data() + 0x60, ident, 16);
    const float notUnit[4] = {0, 0.9f, 0, 0.9f};
    std::memcpy(b.data() + 0x70, notUnit, 16);
    PutXf(b.data() + 0xC0, -100, {0, 0, 0});  // rows at 0xC0..0xEF, then a position at 0xF0
    const float pos[4] = {120, 5, 300, 1};
    std::memcpy(b.data() + 0xF0, pos, 16);
    TurnCandidate c[16];
    const int n = TurnCandidates(b.data(), b.size(), 0x500, c, 16);
    bool quat = false, rows = false, wrong = false;
    for (int i = 0; i < n; ++i) {
        if (c[i].off == 0x540 && c[i].kind == TurnKind::Quat && Near(c[i].yawDeg, 60, 0.05f)) quat = true;
        else if (c[i].off == 0x5C0 && c[i].kind == TurnKind::Rows && Near(c[i].yawDeg, -100, 0.05f)) rows = true;
        else if (c[i].off == 0x560 || c[i].off == 0x570) wrong = true;
    }
    Check(quat, "a 60 deg yaw quaternion at +0x540 is a candidate, yaw 60");
    Check(rows, "three rotation rows at +0x5C0 (ending before the position at +0x5F0) are a candidate, yaw -100");
    Check(!wrong, "the identity quaternion and a non-unit one are not");
    const float q90[4] = {0, std::sin(45 * 0.017453293f), 0, std::cos(45 * 0.017453293f)};
    Check(Near(QuatForward(q90), {1, 0, 0}, 1e-4f), "a 90 deg yaw quaternion turns +Z to +X");
}

}  // namespace

int main() {
    TestTransform();
    TestBody();
    TestMotionAndProxy();
    TestCameraLocal();
    TestChase();
    TestTurns();
    if (g_failures) {
        std::printf("havok_place_selftest: %d FAILED\n", g_failures);
        return 1;
    }
    std::printf("havok_place_selftest: all passed\n");
    return 0;
}
