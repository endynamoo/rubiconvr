// M3, the AC's eyes: finding where the AC is by watching it move (src/body/BodyPlace.h). A simulated
// chase camera follows an AC that boosts 36 m; among the watched objects: the AC's position (with a
// turning yaw quaternion beside it), a world fixture, a copy of the camera, a point behind the camera,
// an enemy flying off and a weapon that swings about the AC. The AC's position is chosen, with its turn;
// nothing is chosen before it has moved far enough, nor in the garage (run17: a still camera, a splat
// triple), nor while the camera orbits a standing AC. Run:
//   build\bin\body_place_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "body/BodyPlace.h"

using namespace rv::body;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(V3 a, V3 b, float eps = 1e-3f) { return rv::camwrite::Len(a - b) < eps; }
Quat Yaw(float deg) {
    const float h = deg * 0.008726646f;
    return {0, std::sin(h), 0, std::cos(h)};
}
void PutV(std::vector<uint8_t>& b, uint32_t off, V3 v) { std::memcpy(b.data() + off, &v, 12); }
void PutQ(std::vector<uint8_t>& b, uint32_t off, Quat q) {
    const float f[4] = {q.x, q.y, q.z, q.w};
    std::memcpy(b.data() + off, f, 16);
}
void PutRows(std::vector<uint8_t>& b, uint32_t off, const Xf& x) {
    const float f[16] = {x.r0.x, x.r0.y, x.r0.z, 0, x.r1.x, x.r1.y, x.r1.z, 0, x.r2.x, x.r2.y, x.r2.z, 0, x.t.x, x.t.y, x.t.z, 1};
    std::memcpy(b.data() + off, f, 64);
}

// The scene at look k: the AC boosts along +X 3 m a look and turns from 0 to 90 deg; the camera 10 m
// behind (along -X) and 4 m up, looking at it.
struct Scene {
    V3 ac, cam, camFwd;
    float yawDeg;
};
Scene At(int k) {
    Scene s;
    s.ac = {100.0f + 3.0f * k, 0, 50};
    s.yawDeg = k * 7.5f;
    s.cam = s.ac + V3{-10, 4, 0};
    const V3 d = s.ac - s.cam;
    s.camFwd = d * (1.0f / rv::camwrite::Len(d));
    return s;
}
}  // namespace

int main() {
    // Object 0 (two steps in): the AC's position at +0x70, its yaw at +0x50, a fixture at +0x10.
    // Object 1 (one step in): a camera copy at +0x00, a point behind the camera at +0x20, an enemy at
    // +0x40, a swinging weapon at +0x60.
    std::vector<uint8_t> o0(0x100), o1(0x100);
    auto fill = [&](int k) {
        const Scene s = At(k);
        PutV(o0, 0x70, s.ac);
        PutQ(o0, 0x50, Yaw(s.yawDeg));
        PutV(o0, 0x10, {110, 0, 55});
        PutV(o1, 0x00, s.cam);
        PutV(o1, 0x20, s.cam + V3{-5, 0, 0});
        PutV(o1, 0x40, s.ac + V3{6.0f * k, 0, 8});
        PutV(o1, 0x60, s.ac + V3{0, 3, 3.0f * std::sin(k * 1.7f)});
    };
    fill(0);
    PlaceSearch search;
    search.AddObject(7, 2, o0.data(), o0.size());
    search.AddObject(3, 1, o1.data(), o1.size());
    Check(search.Objects() == 2 && search.Slots() > 8, "two objects watched, their 16-byte-aligned triples as candidates");

    PlaceChoice c;
    for (int k = 0; k <= 4; ++k) {
        fill(k);
        const Scene s = At(k);
        search.Sample(s.cam, s.camFwd, {o0.data(), o1.data()});
    }
    Check(!search.Best(&c), "after 12 m and 5 looks: nothing chosen yet");
    for (int k = 5; k <= 12; ++k) {
        fill(k);
        const Scene s = At(k);
        search.Sample(s.cam, s.camFwd, {o0.data(), o1.data()});
    }
    Check(search.Best(&c), "after 36 m and 13 looks: a choice");
    Check(c.obj == 0 && c.off == 0x70, "the AC's position chosen (not the camera copy, the point behind, the enemy or the weapon)");
    Check(c.rot == RotKind::Quat && c.rotOff == 0x50, "its turn: the yaw quaternion beside it, which turned");
    Check(std::fabs(c.travel - 36) < 0.01f && c.residual < 0.01f && c.samples == 13,
          "it moved 36 m, exactly with the camera, in 13 looks");
    const std::vector<PlaceChoice> top = search.Top(3);
    Check(top.size() == 3 && top[0].travel >= top[1].travel, "the probe's list: the most travelled first");

    // The weapon is on the AC but swings 3 m about it each look: too loose to be the AC.
    bool weaponSeen = false, weaponQualifies = true;
    for (const PlaceChoice& t : search.Top(10))
        if (t.obj == 1 && t.off == 0x60) {
            weaponSeen = true;
            weaponQualifies = t.qualified != 0;
        }
    Check(weaponSeen && !weaponQualifies, "the swinging weapon: watched, does not qualify (its moves do not follow the camera's)");
    Check(c.camTravel > 35 && c.coMoves == 12, "the choice moved with the camera: 36 m in 12 looks");

    // A row matrix ending at the position wins over a quaternion.
    std::vector<uint8_t> o2(0x100);
    PlaceSearch s2;
    auto fill2 = [&](int k) {
        const Scene s = At(k);
        Xf x = FromQs({s.ac, Yaw(s.yawDeg), {1, 1, 1}});
        PutRows(o2, 0x40, x);  // rows at +0x40, position at +0x70
    };
    fill2(0);
    s2.AddObject(1, 1, o2.data(), o2.size());
    for (int k = 0; k <= 12; ++k) {
        fill2(k);
        const Scene s = At(k);
        s2.Sample(s.cam, s.camFwd, {o2.data()});
    }
    Check(s2.Best(&c) && c.off == 0x70 && c.rot == RotKind::Matrix && c.rotOff == 0x40, "a row matrix ending at the position");

    // An object that cannot be read any more: its candidates are gone.
    PlaceSearch s3;
    fill(0);
    s3.AddObject(7, 2, o0.data(), o0.size());
    for (int k = 0; k <= 12; ++k) {
        fill(k);
        const Scene s = At(k);
        s3.Sample(s.cam, s.camFwd, {k == 6 ? nullptr : o0.data()});
    }
    Check(!s3.Best(&c), "an object unreadable once: its candidates are dropped");

    // The garage: the camera and the AC stand still; nothing is chosen.
    PlaceSearch s4;
    fill(0);
    s4.AddObject(7, 2, o0.data(), o0.size());
    for (int k = 0; k < 40; ++k) s4.Sample(At(0).cam, At(0).camFwd, {o0.data()});
    Check(!s4.Best(&c), "nothing moves (the garage): nothing chosen");

    // run17's garage: the camera stands still; a scalar splat (x = y = z) swings 0..1 and a real-looking
    // triple wanders 15 m about. Nothing is chosen: the camera never moved with them.
    std::vector<uint8_t> g(0x40);
    PlaceSearch s5;
    auto fillG = [&](int k) {
        const float a = 0.5f + 0.5f * std::sin(k * 0.9f);
        PutV(g, 0x00, {a, a, a});
        PutV(g, 0x10, {-3.0f + 2.0f * std::sin(k * 1.3f), 1, -8.0f + 2.0f * std::cos(k * 1.1f)});
    };
    const V3 garageCam{-17.476f, 3.308f, 12.525f};
    const V3 garageFwd = V3{0.867f, 0.108f, -0.487f};
    fillG(0);
    s5.AddObject(2, 1, g.data(), g.size());
    for (int k = 0; k < 40; ++k) {
        fillG(k);
        s5.Sample(garageCam, garageFwd, {g.data()});
    }
    Check(!s5.Best(&c), "the garage: a splat and a wandering triple, the camera still: nothing chosen");
    Check(Splat({0.74f, 0.74f, 0.74f}) && !Splat({0, 0, 0}) && !Splat({0.74f, 0.74f, 0.75f}), "splat: x = y = z, not zero");
    std::vector<uint8_t> sp(16);
    PutV(sp, 0, {0.74f, 0.74f, 0.74f});
    Placement junk;
    Check(!ReadPlacementBytes(sp.data(), sp.size(), 0, RotKind::None, 0, &junk), "a splat is never read as the AC's position");

    // The camera orbits a standing AC (the garage's turntable, or the right stick at rest): the camera
    // travels 40 m, the AC none: not chosen.
    PlaceSearch s6;
    std::vector<uint8_t> st(0x20);
    PutV(st, 0, {5, 0, 5});
    s6.AddObject(1, 1, st.data(), st.size());
    for (int k = 0; k < 20; ++k) {
        const float a = k * 0.25f;
        const V3 camPos = V3{5 + 12 * std::sin(a), 5, 5 - 12 * std::cos(a)};
        const V3 d = V3{5, 0, 5} - camPos;
        s6.Sample(camPos, d * (1.0f / rv::camwrite::Len(d)), {st.data()});
    }
    Check(!s6.Best(&c), "the camera orbits a standing AC: nothing chosen until the AC itself moves");

    // Reading the placement every frame, and a model-space point through it.
    fill(12);
    Placement p;
    Check(ReadPlacementBytes(o0.data(), o0.size(), 0x70, RotKind::Quat, 0x50, &p) && p.hasRot && Near(p.pos, At(12).ac),
          "placement from bytes: position and turn");
    const V3 head{0, 8, -0.1f};
    const V3 turned = rv::camwrite::RotateV(Yaw(90), head);
    Check(Near(PlaceModelPoint(p, head), p.pos + turned) && Near(turned, {-0.1f, 8, 0}), "the head turned 90 deg with the AC");
    Placement flat = p;
    flat.hasRot = false;
    Check(Near(PlaceModelPoint(flat, head), p.pos + V3{0, 8, 0}), "no turn known: the head's height above the AC");
    Check(!ReadPlacementBytes(o0.data(), o0.size(), 0xF8, RotKind::None, 0, &p), "a position past the object's end: refused");
    Quat q;
    std::vector<uint8_t> tilt(16);
    PutQ(tilt, 0, {0.3f, 0.2f, 0, std::sqrt(1 - 0.13f)});
    Check(!YawQuat(tilt.data(), &q), "a quaternion that tilts: not a yaw");

    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "PASSED", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
