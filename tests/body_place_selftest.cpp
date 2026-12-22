// M3, the AC's eyes: finding where the AC is by watching it move (src/body/BodyPlace.h). A simulated
// chase camera follows an AC that boosts 36 m, lagging and swinging round it; among the watched objects:
// the AC's position (with a turning yaw quaternion beside it), a part higher on the AC, a world fixture,
// a copy of the camera, a point behind the camera, an enemy flying off, a swinging weapon, and run19's
// failure (a point that moves 0.37 x as far as the AC). The AC's position is chosen, with its turn;
// nothing before it has moved far enough, nor in the garage (a still camera, a splat, a jittering
// value), nor while the camera orbits a standing AC, nor during a load (a point carried below the
// camera, a camera cut); a Havok character wins when it qualifies. Run:
//   build\bin\body_place_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "body/BodyPlace.h"

using namespace rv::body;
using rv::camwrite::CamPose;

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

// A camera at `pos` looking at `target`, +Y up (the game's frame: right x up = forward).
CamPose LookAt(V3 pos, V3 target) {
    CamPose c;
    c.pos = pos;
    const V3 d = target - pos;
    c.fwd = d * (1.0f / rv::camwrite::Len(d));
    c.right = rv::camwrite::Cross(V3{0, 1, 0}, c.fwd);
    c.right = c.right * (1.0f / rv::camwrite::Len(c.right));
    c.up = rv::camwrite::Cross(c.fwd, c.right);
    return c;
}

// The scene at look k: the AC boosts along +X 3 m a look and turns from 0 to 90 deg; the chase camera
// 10-13 m behind it (it lags in the boost), 4 m up, swinging 20 deg round it, aimed at a point 5 m up.
struct Scene {
    V3 ac;
    CamPose cam;
    float yawDeg;
};
Scene At(int k) {
    Scene s;
    s.ac = {100.0f + 3.0f * k, 0, 50};
    s.yawDeg = k * 7.5f;
    const float swing = 0.35f * std::sin(k * 0.5f);
    const float back = 10.0f + 3.0f * std::fabs(std::sin(k * 0.3f));
    const V3 camPos = s.ac + V3{-back * std::cos(swing), 4, back * std::sin(swing)};
    s.cam = LookAt(camPos, s.ac + V3{0, 5, 0});
    return s;
}
}  // namespace

int main() {
    // Object 0 (two steps in): the AC's position at +0x70, its yaw at +0x50, a fixture at +0x10, a part
    // on the AC 5 m up at +0x90 (as steady: loses as the higher one).
    // Object 1 (one step in): a camera copy at +0x00, a point behind the camera at +0x20, an enemy at
    // +0x40, a weapon swinging 5 m about the AC at +0x60, run19's 0.37 x mover at +0x80.
    std::vector<uint8_t> o0(0x100), o1(0x100);
    auto fill = [&](int k) {
        const Scene s = At(k);
        PutV(o0, 0x70, s.ac);
        PutQ(o0, 0x50, Yaw(s.yawDeg));
        PutV(o0, 0x10, {110, 0, 55});
        PutV(o0, 0x90, s.ac + V3{0, 5, 0});
        PutV(o1, 0x00, s.cam.pos);
        PutV(o1, 0x20, s.cam.pos - s.cam.fwd * 5.0f);
        PutV(o1, 0x40, s.ac + V3{6.0f * k, 0, 8});
        PutV(o1, 0x60, s.ac + V3{0, 3, 5.0f * std::sin(k * 1.7f)});
        PutV(o1, 0x80, At(0).ac + (s.ac - At(0).ac) * 0.37f + V3{0, 2, 0});
    };
    fill(0);
    PlaceSearch search;
    search.AddObject(7, 2, o0.data(), o0.size());
    search.AddObject(3, 1, o1.data(), o1.size());
    Check(search.Objects() == 2 && search.Slots() > 8, "two objects watched, their 16-byte-aligned triples as candidates");

    PlaceChoice c;
    for (int k = 0; k <= 4; ++k) {
        fill(k);
        search.Sample(At(k).cam, {o0.data(), o1.data()});
    }
    Check(!search.Best(&c), "after 12 m and 5 looks: nothing chosen yet");
    for (int k = 5; k <= 12; ++k) {
        fill(k);
        search.Sample(At(k).cam, {o0.data(), o1.data()});
    }
    Check(search.Best(&c), "after 36 m and 13 looks: a choice");
    Check(c.obj == 0 && c.off == 0x70,
          "the AC's position chosen: not the part above it, the camera copy, the point behind, the enemy, the weapon or the 0.37 x mover");
    Check(c.rot == RotKind::Quat && c.rotOff == 0x50, "its turn: the yaw quaternion beside it, which turned");
    Check(std::fabs(c.extent - 36) < 0.01f && c.spread < 4 && c.spread > 0.1f && c.samples == 13 && c.camLocal.z > 8,
          "it got 36 m away, wandered a little in the camera's frame (the lag and the swing), in front of the camera");
    Check(c.qualified >= 2, "the part above the AC qualified too (as steady), and lost as the higher one");

    bool weapon = true, mover = true;
    for (const PlaceChoice& t : search.Top(20)) {
        if (t.obj == 1 && t.off == 0x60) weapon = t.qualified != 0;
        if (t.obj == 1 && t.off == 0x80) mover = t.qualified != 0;
    }
    Check(!weapon, "the swinging weapon: too unsteady in the camera's frame");
    Check(!mover, "run19's failure, a point moving 0.37 x as far as the AC: drifts in the camera's frame, refused");
    const std::vector<PlaceChoice> top = search.Top(3);
    Check(!top.empty() && top[0].spread <= c.spread + 0.01f, "the probe's list: the steadiest first");

    // A far look (a camera cut) does not kill the AC's candidate; it counts against it.
    PlaceSearch sCut;
    fill(0);
    sCut.AddObject(7, 2, o0.data(), o0.size());
    for (int k = 0; k <= 20; ++k) {
        fill(k);
        CamPose cam = At(k).cam;
        if (k == 6) cam.pos = cam.pos + V3{0, 0, 50};
        sCut.Sample(cam, {o0.data()});
        if (k == 10) Check(!sCut.Best(&c), "a camera cut (a 50 m jump) forgets the looks before it: not yet");
    }
    Check(sCut.Cuts() == 2 && sCut.Best(&c) && c.off == 0x70, "after the cut, 14 more looks: the AC is found");

    // run22's load: a point 18 m straight below the camera, perfectly steady, carried 30 m: not where a
    // chase camera has the AC.
    std::vector<uint8_t> ld(0x20);
    PlaceSearch sLoad;
    auto fillL = [&](int k) { PutV(ld, 0, At(k).cam.pos + V3{0, -18, 1}); };
    fillL(0);
    sLoad.AddObject(4, 4, ld.data(), ld.size());
    for (int k = 0; k <= 16; ++k) {
        fillL(k);
        sLoad.Sample(At(k).cam, {ld.data()});
    }
    Check(!sLoad.Best(&c), "a point 18 m below the camera, steady and carried along (run22's load): refused");

    // A Havok character (preferred) wins over a steadier plain candidate.
    std::vector<uint8_t> pa(0x20), pb(0x20);
    PlaceSearch sPref;
    auto fillP = [&](int k) {
        PutV(pa, 0, At(k).ac);                                        // plain, exactly on the AC
        PutV(pb, 0, At(k).ac + V3{0, 1.2f + 0.5f * std::sin(k * 1.0f), 0});  // the proxy's capsule centre, bobbing
    };
    fillP(0);
    sPref.AddObject(1, 1, pa.data(), pa.size());
    sPref.AddObject(9, 7, pb.data(), pb.size(), true);
    for (int k = 0; k <= 14; ++k) {
        fillP(k);
        sPref.Sample(At(k).cam, {pa.data(), pb.data()});
    }
    Check(sPref.Best(&c) && c.obj == 1 && c.qualified == 2, "a Havok character that qualifies wins over a steadier plain one");

    // A row matrix ending at the position wins over a quaternion.
    std::vector<uint8_t> o2(0x100);
    PlaceSearch s2;
    auto fill2 = [&](int k) {
        const Scene s = At(k);
        PutRows(o2, 0x40, FromQs({s.ac, Yaw(s.yawDeg), {1, 1, 1}}));  // rows at +0x40, position at +0x70
    };
    fill2(0);
    s2.AddObject(1, 1, o2.data(), o2.size());
    for (int k = 0; k <= 12; ++k) {
        fill2(k);
        s2.Sample(At(k).cam, {o2.data()});
    }
    Check(s2.Best(&c) && c.off == 0x70 && c.rot == RotKind::Matrix && c.rotOff == 0x40, "a row matrix ending at the position");

    // An object that cannot be read any more: its candidates are gone.
    PlaceSearch s3;
    fill(0);
    s3.AddObject(7, 2, o0.data(), o0.size());
    for (int k = 0; k <= 12; ++k) {
        fill(k);
        s3.Sample(At(k).cam, {k == 6 ? nullptr : o0.data()});
    }
    Check(!s3.Best(&c), "an object unreadable once: its candidates are dropped");

    // run17's garage: the camera stands still; a splat (x = y = z) swings 0..1 and a triple jitters 2 m
    // about (its path adds up, it never gets far). Nothing is chosen.
    std::vector<uint8_t> g(0x40);
    PlaceSearch s5;
    auto fillG = [&](int k) {
        const float a = 0.5f + 0.5f * std::sin(k * 0.9f);
        PutV(g, 0x00, {a, a, a});
        PutV(g, 0x10, {-3.0f + 2.0f * std::sin(k * 1.3f), 1, -8.0f + 2.0f * std::cos(k * 1.1f)});
    };
    const CamPose garage = LookAt({-17.476f, 3.308f, 12.525f}, {-3, 1, -8});
    fillG(0);
    s5.AddObject(2, 1, g.data(), g.size());
    for (int k = 0; k < 60; ++k) {
        fillG(k);
        s5.Sample(garage, {g.data()});
    }
    Check(!s5.Best(&c), "the garage: a splat and a jittering triple, the camera still: nothing chosen");
    Check(Splat({0.74f, 0.74f, 0.74f}) && !Splat({0, 0, 0}) && !Splat({0.74f, 0.74f, 0.75f}), "splat: x = y = z, not zero");
    std::vector<uint8_t> sp(16);
    PutV(sp, 0, {0.74f, 0.74f, 0.74f});
    Placement junk;
    Check(!ReadPlacementBytes(sp.data(), sp.size(), 0, RotKind::None, 0, &junk), "a splat is never read as the AC's position");

    // The camera orbits a standing AC (the garage's turntable, or the right stick at rest): the AC is
    // steady in the camera's frame but never gets anywhere: not chosen.
    PlaceSearch s6;
    std::vector<uint8_t> st(0x20);
    PutV(st, 0, {5, 0, 5});
    s6.AddObject(1, 1, st.data(), st.size());
    for (int k = 0; k < 20; ++k) {
        const float a = k * 0.25f;
        s6.Sample(LookAt({5 + 12 * std::sin(a), 5, 5 - 12 * std::cos(a)}, {5, 0, 5}), {st.data()});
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
