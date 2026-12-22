// Where the AC is, read the way the chase camera reads it (src/body/CamRig.h): the physics module's
// place (the height offset, the facing from its quaternion), the chain from WorldChrMan over fake memory
// shaped like the game's, the AC in the camera's frame, the chase check, the rig's own copies of its
// target, the pointer search and the "chase camera drawn" test. Run:
//   build\bin\cam_rig_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>

#include "body/CamRig.h"
#include "bridge/Addresses.h"
#include "bridge_fake.h"

using namespace rv::acplace;
using bridgetest::Check;
using rv::camwrite::Len;

namespace {
bool Near(V3 a, V3 b, float eps = 1e-3f) { return Len(a - b) < eps; }

void PutF(uint8_t* b, uint32_t off, float v) { std::memcpy(b + off, &v, 4); }
void PutU(uint8_t* b, uint32_t off, uint32_t v) { std::memcpy(b + off, &v, 4); }

// A physics module's bytes: position, a yaw-only quaternion, velocity.
void Physics(uint8_t* b, V3 pos, float yawDeg, V3 vel) {
    std::memset(b, 0, rig::kPhysRead);
    const float h = yawDeg * 0.017453292f * 0.5f;
    PutF(b, rig::kPhysRot + 4, std::sin(h));  // about +Y
    PutF(b, rig::kPhysRot + 12, std::cos(h));
    PutF(b, rig::kPhysPos, pos.x);
    PutF(b, rig::kPhysPos + 4, pos.y);
    PutF(b, rig::kPhysPos + 8, pos.z);
    PutF(b, rig::kPhysPos + 12, 1);
    PutF(b, rig::kPhysVel, vel.x);
    PutF(b, rig::kPhysVel + 4, vel.y);
    PutF(b, rig::kPhysVel + 8, vel.z);
    PutU(b, rig::kPhysState, 1);
    PutU(b, rig::kPhysStateMatch, 2);
    PutF(b, rig::kPhysYOffset, 0.75f);
}

// A camera at `pos` looking along yaw `yawDeg`, level.
CamPose Cam(V3 pos, float yawDeg) {
    const float y = yawDeg * 0.017453292f;
    CamPose c;
    c.fwd = {std::sin(y), 0, std::cos(y)};
    c.right = {std::cos(y), 0, -std::sin(y)};
    c.up = {0, 1, 0};
    c.pos = pos;
    return c;
}
}  // namespace

int main() {
    // ---- The physics module.
    {
        uint8_t b[rig::kPhysRead];
        Physics(b, {10, 2, -30}, 90, {3, 0, 4});
        PhysPlace p;
        Check(FromPhysics(b, sizeof(b), &p), "physics: a place");
        Check(Near(p.pos, {10, 2, -30}) && !p.offsetOn, "physics: +0x60 is the position; no height offset when the states differ");
        Check(p.hasRot && std::fabs(p.yawDeg - 90) < 0.01f && Near(p.fwd, {1, 0, 0}), "physics: the quaternion's +Z, yaw 90 = +X");
        Check(Near(p.vel, {3, 0, 4}), "physics: +0x210 the velocity");
        PutU(b, rig::kPhysState, 2);
        Check(FromPhysics(b, sizeof(b), &p) && p.offsetOn && Near(p.pos, {10, 2.75f, -30}) && Near(p.raw, {10, 2, -30}),
              "physics: +0x310 == +0x6EC adds +0x6F0 to the height (as +0x8C8470)");
        Physics(b, {0, 0, 0}, -45, {});
        Check(FromPhysics(b, sizeof(b), &p) && std::fabs(p.yawDeg + 45) < 0.01f, "physics: yaw -45");
        PutF(b, rig::kPhysRot + 12, 3.0f);
        Check(FromPhysics(b, sizeof(b), &p) && !p.hasRot, "physics: not a unit quaternion: no facing, still a place");
        PutF(b, rig::kPhysPos, NAN);
        Check(!FromPhysics(b, sizeof(b), &p), "physics: a NaN position is no place");
        Physics(b, {2e6f, 0, 0}, 0, {});
        Check(!FromPhysics(b, sizeof(b), &p), "physics: 2000 km away is no place");
        Check(!FromPhysics(b, 0x100, &p), "physics: too few bytes");
    }

    // ---- The chain over fake memory.
    {
        using namespace rv::bridge;
        const ImageLayout img = bridgetest::Ac6Layout();
        const uintptr_t B = img.base;
        bridgetest::FakeSpace space;
        space.Add(B + 0x4E09000, 0x7000, true, true, false);
        space.Add(B + 0x3700000, 0x200000, true, false, false);  // .rdata: the vtables
        const uintptr_t heap = 0x2A000000000ull;
        space.Add(heap, 0x40000, true, true, false);
        Memory m(&space, img);
        const uint64_t wcmVt = B + rva1900::kWorldChrManVtable, playerVt = B + rva1900::kPlayerInsVtable,
                       camVt = B + rva1900::kChrCamVtable;
        const uintptr_t slot = B + rva1900::kWorldChrMan;
        const uint64_t wcm = heap + 0x100, player = heap + 0x10000, ctrl = heap + 0x12000, modules = heap + 0x13000,
                       phys = heap + 0x14000, chrCam = heap + 0x20000;
        RigRead r;
        Check(ReadRig(m, slot, wcmVt, playerVt, camVt, &r) == RigFail::NoWorldChrMan, "chain: no WorldChrMan yet");
        space.Put<uint64_t>(slot, wcm);
        space.Put<uint64_t>(wcm, wcmVt);
        Check(ReadRig(m, slot, wcmVt, playerVt, camVt, &r) == RigFail::NoPlayer, "chain: no player");
        space.Put<uint64_t>(wcm + rig::kWcmPlayer, player);
        space.Put<uint64_t>(player, playerVt);
        Check(ReadRig(m, slot, wcmVt, playerVt, camVt, &r) == RigFail::NoChr, "chain: no +0x80");
        space.Put<uint64_t>(player + rig::kChrToCtrl, ctrl);
        space.Put<uint64_t>(ctrl + rig::kCtrlToChr, player);
        Check(ReadRig(m, slot, wcmVt, playerVt, camVt, &r) == RigFail::NoModules, "chain: no modules");
        space.Put<uint64_t>(player + rig::kModules, modules);
        Check(ReadRig(m, slot, wcmVt, playerVt, camVt, &r) == RigFail::NoPhysics, "chain: no physics module");
        space.Put<uint64_t>(modules + rig::kPhysicsModule, phys);
        uint8_t b[rig::kPhysRead];
        Physics(b, {-17.5f, 3.3f, 12.5f}, 30, {});
        for (size_t i = 0; i < sizeof(b); ++i) space.Put<uint8_t>(phys + i, b[i]);
        Check(ReadRig(m, slot, wcmVt, playerVt, camVt, &r) == RigFail::None && Near(r.place.pos, {-17.5f, 3.3f, 12.5f}) &&
                  r.chrIsPlayer && r.chrIsPlayerClass && r.physics == phys,
              "chain: [[[[player +0x80] +0x10] +0x320] +0x68] +0x60, the character is the player");
        Check(r.chrCam == 0, "chain: no ChrCam at WorldChrMan +0xA790 yet");
        space.Put<uint64_t>(wcm + rig::kWcmChrCam, chrCam);
        space.Put<uint64_t>(chrCam, camVt + 8);
        Check(ReadRig(m, slot, wcmVt, playerVt, camVt, &r) == RigFail::None && r.chrCam == 0 && r.chrCamRaw == chrCam,
              "chain: a ChrCam pointer with another vtable is refused");
        space.Put<uint64_t>(chrCam, camVt);
        Check(ReadRig(m, slot, wcmVt, playerVt, camVt, &r) == RigFail::None && r.chrCam == chrCam, "chain: ChrCam by its vtable");
        space.Put<uint64_t>(ctrl + rig::kCtrlToChr, 0);
        Check(ReadRig(m, slot, wcmVt, playerVt, camVt, &r) == RigFail::NoChr, "chain: a null character");
    }

    // ---- The camera's frame and the chase check.
    {
        const CamPose cam = Cam({0, 5, 0}, 90);  // looking along +X
        Check(Near(CamLocal(cam, {20, 0, 1}), {-1, -5, 20}), "frame: (right, up, forward)");
        Check(ChaseSpot({0, -5.5f, 26.2f}) && !ChaseSpot({0, 0, 3}) && !ChaseSpot({0, 0, -10}) && !ChaseSpot({15, 0, 20}),
              "frame: a chase camera's spot (run27's (0, -5.5, 26.2) is one)");

        ChaseCheck c;
        // The AC boosts 30 m along +Z, the camera 20 m behind it, then the camera orbits it.
        for (int i = 0; i < 20; ++i) {
            const V3 ac{0, 0, i * 1.5f};
            c.Add(Cam({0, 5, ac.z - 20}, 0), ac);
        }
        ChaseCheck::Stats s = c.Get();
        Check(s.moved && s.steady && s.ahead && s.consistent && s.spread < 0.01f, "chase: a boost under a chase camera is consistent");
        for (int i = 0; i < 20; ++i) {
            const float a = i * 9.0f * 0.017453292f;
            const V3 ac{0, 0, 28.5f};
            c.Add(Cam({ac.x - 20 * std::sin(a), 5, ac.z - 20 * std::cos(a)}, i * 9.0f), ac);
        }
        s = c.Get();
        Check(s.consistent && s.camTurn > 170 && s.looks == ChaseCheck::kWindow, "chase: and an orbit round it (window of 40)");
        ChaseCheck fixed;
        for (int i = 0; i < 20; ++i) fixed.Add(Cam({0, 5, i * 1.5f - 20}, 0), {0, 0, 0});
        s = fixed.Get();
        Check(!s.consistent && !s.moved, "chase: a world fixture never moved");
        ChaseCheck drift;
        for (int i = 0; i < 20; ++i) drift.Add(Cam({0, 5, -20}, 0), {0, 0, i * 1.5f});
        s = drift.Get();
        Check(s.moved && !s.steady && !s.consistent, "chase: moving away from a still camera is not steady");
        drift.Reset();
        Check(drift.Looks() == 0, "chase: reset");
    }

    // ---- The rig's own copies, pointers, the drawn camera.
    {
        FollowScan f;
        uint8_t obj[0x100] = {};
        for (int i = 0; i < 12; ++i) {
            const V3 ac{i * 2.0f, 0, 0};
            const float target[3] = {ac.x, 2.0f, 0.5f};                  // the AC + (0, 2, 0.5)
            const float still[3] = {5, 1, 0};                            // a fixture
            const float splat[3] = {1.0f + i * 0.1f, 1.0f + i * 0.1f, 1.0f + i * 0.1f};
            std::memcpy(obj + 0x40, target, 12);
            std::memcpy(obj + 0x80, still, 12);
            std::memcpy(obj + 0xC0, splat, 12);
            f.Add(obj, sizeof(obj), ac);
        }
        const auto top = f.Top(4);
        Check(f.Looks() == 12 && std::fabs(f.Travelled() - 22) < 0.01f, "followers: looks and the AC's travel");
        Check(top.size() == 1 && top[0].off == 0x40 && Near(top[0].meanRel, {0, 2, 0.5f}) && top[0].spread < 1e-3f,
              "followers: only the slot that moves with the AC (the fixture left 15 m behind, the splat and zeros out)");

        uint8_t p[0x40] = {};
        const uint64_t v = 0x2A000010000ull;
        std::memcpy(p + 0x18, &v, 8);
        std::memcpy(p + 0x30, &v, 8);
        const auto at = FindQword(p, sizeof(p), v);
        Check(at.size() == 2 && at[0] == 0x18 && at[1] == 0x30, "pointers: where an object holds the player");

        const CamPose a = Cam({1, 2, 3}, 40);
        CamPose b = a;
        Check(SameCamera(a, b), "drawn: the same camera");
        b.pos.x += 0.2f;
        Check(!SameCamera(a, b), "drawn: 20 cm apart is another camera");
        Check(!SameCamera(a, Cam({1, 2, 3}, 45)), "drawn: 5 deg apart is another camera");
    }

    // ---- Freshness and yaw maths.
    {
        RigPlace pl;
        Check(!Fresh(pl, 1000), "fresh: never read");
        pl.tick = 1000;
        Check(Fresh(pl, 1100) && !Fresh(pl, 1101), "fresh: 100 ms");
        Check(std::fabs(YawDiff(170, -170) + 20) < 1e-3f && std::fabs(YawOf({1, 0, 0}) - 90) < 1e-3f, "yaw: wraps, +X is 90");
    }

    std::printf("%s\n", bridgetest::g_failures ? "FAILED" : "all passed");
    return bridgetest::g_failures ? 1 : 0;
}
