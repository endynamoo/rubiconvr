// Where the shots go, its pure parts (docs/SHOT-AIM.md): the switch file, the ray to the game's shot matrix, the writer of the
// weapon slots over fake memory shaped like the game's (src/aim/AimSlots.h, src/bridge/AimObjects.h), the bullets'
// pools, and the probe's judging and rankings (src/aim/AimProbe.h). Run:
//   build\bin\shot_aim_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <vector>

#include "aim/AimConfig.h"
#include "aim/AimMath.h"
#include "aim/AimProbe.h"
#include "aim/AimSlots.h"
#include "aim/HandRay.h"
#include "bridge/AimObjects.h"
#include "bridge/ShoulderWeapon.h"
#include "bridge/Status.h"
#include "bridge_fake.h"
#include "bridge/ModelPoints.h"

using namespace rv;
using namespace rv::shots;
using namespace rv::bridge;
using bridgetest::Check;

namespace {

bool Near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }
bool Near(V3 a, V3 b, float eps = 1e-3f) { return Len(a - b) <= eps; }

HandRay Ray(V3 o, V3 d, uint64_t tick) { return {true, {o.x, o.y, o.z}, {d.x, d.y, d.z}, tick}; }
bool RayMatrix(const HandRay& r, uint64_t now, V3 ac, float out[12], const char** why) { return AimMatrix(FromRay(r), now, ac, out, why); }
bool Slots(const Config& c, bool la, bool ra, bool ls, bool rs) { return c.slot[0] == la && c.slot[1] == ra && c.slot[2] == ls && c.slot[3] == rs; }

void ConfigTests() {
    ConfigParse p = ParseConfig("");
    Check(!p.config.Any() && p.errors.empty(), "file: empty: nothing");
    p = ParseConfig("\xEF\xBB\xBFprobe   # look\r\n");
    Check(p.config.probe && !p.config.Slots() && p.errors.empty() && p.notes == "probe", "file: probe, a BOM, a comment and CRLF");
    p = ParseConfig("Aim Slots");
    Check(Slots(p.config, true, true, false, false) && p.errors.empty(), "file: aim slots alone: both arms, never a shoulder");
    p = ParseConfig("aim slots right-arm\n");
    Check(Slots(p.config, false, true, false, false) && p.errors.empty(), "file: aim slots, the right arm only");
    p = ParseConfig("aim slots left-shoulder right-shoulder");
    Check(Slots(p.config, false, false, true, true) && p.errors.empty(), "file: aim slots, the shoulders only");
    p = ParseConfig("aim slots left-arm right-foot");
    Check(!p.config.Any() && p.errors.find("right-foot") != std::string::npos, "file: a slot there is not: said, and none of the line taken");
    p = ParseConfig("aim slots\ntest 30\nprobe");
    Check(p.config.Slots() && p.config.probe && p.config.testDeg == 30 && p.notes.find("TEST") != std::string::npos,
          "file: the test ray, said in the notes");
    p = ParseConfig("aim slots\naim off");
    Check(!p.config.Any(), "file: aim off wins when it comes last");
    p = ParseConfig("aim bullet");
    Check(!p.config.Any() && p.errors.find("not built") != std::string::npos, "file: aim bullet is said to be not built, nothing on");
    p = ParseConfig("aim\ntest x\ntest 200\naim up\nshoulders on");
    Check(!p.config.Any() && p.config.testDeg == 0 && p.errors.find("line 1") == 0 && p.errors.find("line 5") != std::string::npos,
          "file: what is not understood is named by its line and changes nothing");
    p = ParseConfig("shoulder reticle");
    Check(Slots(p.config, false, false, true, true) && p.errors.empty() && p.config.reticle.distanceM == 150 && p.config.reticle.limitDeg == 60 &&
              p.notes.find("reticle") != std::string::npos,
          "file: shoulder reticle: both shoulders, no arm");
    p = ParseConfig("shoulder reticle\naim slots right-arm\naim off\naim slots left-arm");
    Check(Slots(p.config, true, false, true, true), "file: shoulder reticle stands whatever aim says of the arms");
    p = ParseConfig("aim slots left-shoulder\nshoulder game");
    Check(!p.config.Any() && p.errors.empty(), "file: shoulder game: the game's own aim");
    p = ParseConfig("aim slots\nassist 5 12\nshoulder reticle\narms reticle\nbend flight");
    Check(p.config.ArmsLook() && Slots(p.config, true, true, true, true) && p.config.Assists(0) && !p.config.Follows() && p.errors.empty() && p.notes.find("THE ARMS TOO") != std::string::npos,
          "file: arms reticle: the arms as the shoulders");
    p = ParseConfig("aim slots\narms reticle\narms hand");
    Check(!p.config.ArmsLook() && p.config.slot[0] && p.errors.empty(), "file: arms hand: the hands' rays again");
    Check(!ParseConfig("aim off\nshoulder reticle\narms reticle").config.ArmsLook() && !ParseConfig("arms up").errors.empty(), "file: no arm to aim, and a word it does not know");
    p = ParseConfig("shoulder reticle\noff");
    Check(!p.config.Any(), "file: off ends the shoulders' too");
    p = ParseConfig("shoulder reticle\nshoulder distance 80\nshoulder limit 45.5");
    Check(p.config.Shoulders() && p.config.reticle.distanceM == 80 && p.config.reticle.limitDeg == 45.5f && p.errors.empty(), "file: distance and limit");
    p = ParseConfig("shoulder distance 5\nshoulder limit x\nshoulder limit\nshoulder up");
    Check(!p.config.Any() && p.config.reticle.distanceM == 150 && p.config.reticle.limitDeg == 60 && p.errors.find("line 1") == 0 &&
              p.errors.find("line 2") != std::string::npos && p.errors.find("line 3") != std::string::npos && p.errors.find("line 4") != std::string::npos,
          "file: a shoulder line that is wrong is named and changes nothing");
}

void MathTests() {
    float m[12];
    Check(ShotMatrix({1, 2, 3}, {0, 0, 5}, m) && m[0] == 1 && m[5] == 1 && Near(m[10], 1) && m[3] == 1 && m[7] == 2 && m[11] == 3,
          "matrix: along +Z it is the identity, the muzzle in the last column, the length taken out");
    bool square = true, back = true, right = true;
    for (float yaw = -180; yaw < 180; yaw += 17) {
        for (float pitch = -90; pitch <= 90; pitch += 15) {
            const float y = yaw / kDegPerRad, q = pitch / kDegPerRad;
            const V3 d{std::sin(y) * std::cos(q), std::sin(q), std::cos(y) * std::cos(q)};
            if (!ShotMatrix({10, -4, 7}, d, m)) {
                square = false;
                continue;
            }
            square &= IsShotMatrix(m);
            back &= Near(ShotDir(m), d) && Near(ShotOrigin(m), {10, -4, 7});
            const V3 x{m[0], m[4], m[8]}, u{m[1], m[5], m[9]};
            right &= Near(Cross(x, u), ShotDir(m), 2e-3f) && (std::fabs(pitch) > 85 || u.y > 0);
        }
    }
    Check(square && back, "matrix: every way round the sphere: unit, square, and the ray comes back out of it");
    Check(right, "matrix: right-handed, its Y upward");
    const float inf = std::numeric_limits<float>::infinity();
    Check(!ShotMatrix({0, 0, 0}, {0, 0, 0}, m) && !ShotMatrix({inf, 0, 0}, {0, 0, 1}, m) && !ShotMatrix({0, 0, 0}, {NAN, 0, 1}, m),
          "matrix: none from no direction or from nonsense");
    float bad[12] = {};
    Check(!IsShotMatrix(bad), "matrix: zeroes are not one");
    Check(Near(AngleDeg({0, 0, 1}, {0, 1, 1}), 45) && Near(AngleDeg({0, 0, 2}, {0, 0, -1}), 180) && Near(YawDeg({1, 0, 0}), 90) &&
              Near(PitchDeg({0, 1, 1}), 45),
          "angles: between, yaw, pitch");

    // A bone turned 90 degrees about Y in an AC turned another 90 and standing at (100, 0, 50).
    const float h = std::sqrt(0.5f);
    body::Qs bone;
    bone.t = {0, 5, 2};
    bone.q = {0, h, 0, h};
    const body::Xf w = BoneInWorld(bone, {0, h, 0, h}, {100, 0, 50});
    const V3 local{0.2f, -0.1f, 3.0f};
    Check(Near(ToBone(w, body::Apply(w, local)), local), "bone: a world point back in the bone's frame");
    Check(Near(w.t, {102, 5, 50}), "bone: carried by the AC's turn and place");
    Check(Near(AxisInWorld(w, 3), V3{0, 0, -1}) && Near(AxisInWorld(w, -3), V3{0, 0, 1}) && Near(AxisInWorld(w, 1), w.r0) && Near(AxisInWorld(w, -2), w.r1 * -1.0f),
          "barrel: the bone's axis in the world");
    Check(aim::BarrelAxisOf(1) == 1 && aim::BarrelAxisOf(0) == 1 && !std::strcmp(AxisText(1), "+X"), "barrel: +X until the VRIK body says another");
    aim::SetBarrelAxis(-2);
    Check(aim::BarrelAxisOf(1) == -2 && aim::BarrelAxisOf(0) == 2 && !std::strcmp(AxisText(-2), "-Y") && !std::strcmp(AxisText(2), "+Y") && !std::strcmp(AxisText(-3), "-Z") &&
              !std::strcmp(AxisText(0), "?") && !std::strcmp(AxisText(9), "?"),
          "barrel: as the VRIK body has it, the left hand's Y turned round");
    aim::SetBarrelAxis(0);
    aim::SetBarrelAxis(7);
    Check(aim::BarrelAxisOf(1) == -2, "barrel: no axis is not taken");
    aim::SetBarrelAxis(1);
    Check(Near(PitchDeg(Raised({0.3f, -0.9f, 0.4f}, 30)), 30) && Near(YawDeg(Raised({0.3f, -0.9f, 0.4f}, 30)), YawDeg({0.3f, 0, 0.4f}), 0.01f),
          "test ray: the view's heading, raised");

    const char* why = "";
    float out[12];
    const V3 ac{0, 0, 0};
    Check(RayMatrix(Ray({2, 6, -4}, {0, 0, -1}, 1000), 1050, ac, out, &why) && ShotDir(out).z == -1 && !*why, "ray: a fresh one is taken");
    HandRay r = Ray({2, 6, -4}, {0, 0, -1}, 1000);
    r.valid = false;
    Check(!RayMatrix(r, 1050, ac, out, &why) && !std::strcmp(why, "no aim"), "ray: not valid");
    Check(!RayMatrix(Ray({2, 6, -4}, {0, 0, -1}, 1000), 1200, ac, out, &why) && !std::strcmp(why, "the aim is old"), "ray: over 150 ms old");
    Check(!RayMatrix(Ray({2, 6, -4}, {0, 0, -3}, 1000), 1000, ac, out, &why), "ray: not of unit length");
    Check(!RayMatrix(Ray({2, 6, -4}, {NAN, 0, -1}, 1000), 1000, ac, out, &why), "ray: not a number");
    Check(!RayMatrix(Ray({200, 6, -4}, {0, 0, -1}, 1000), 1000, ac, out, &why) && !std::strcmp(why, "its origin is not at the AC"),
          "ray: its origin 200 m from the AC");
    SlotAim p{true, true, {2, 6, -4}, {2, 6, -304}, 1000};
    Check(AimMatrix(p, 1000, ac, out, &why) && Near(ShotDir(out), {0, 0, -1}) && Near(ShotOrigin(out), {2, 6, -4}), "point: from the muzzle to it");
    p.at = {2, 6, -5};
    Check(!AimMatrix(p, 1000, ac, out, &why) && !std::strcmp(why, "the aim point is at the muzzle"), "point: 1 m from the muzzle: none");
    p.at = {NAN, 6, -304};
    Check(!AimMatrix(p, 1000, ac, out, &why), "point: not a number");
}

// The game's memory: a player, its module table, its shoot and weapon modules, the bullet manager.
struct World {
    static constexpr uintptr_t kHeap = 0x2A000000000ull;
    static constexpr uint64_t kPlayer = kHeap + 0x1000, kTable = kHeap + 0x8000, kShoot = kHeap + 0x9000, kWeapon = kHeap + 0xA000,
                              kRow = kHeap + 0xC000, kMgr = kHeap + 0xD000, kPlayer2 = kHeap + 0x10000, kShoot2 = kHeap + 0x18000;
    static constexpr uintptr_t kPools = 0x2B000000000ull;
    static constexpr uint64_t kBullets = kPools, kEmitters = kPools + 0x700000;
    ImageLayout img = bridgetest::Ac6Layout();
    bridgetest::FakeSpace space;
    AddressTable t;
    Memory m;

    World() : m(&space, img) {
        space.Add(img.base + 0x4E09000, 0x1000, true, true, false);
        space.Add(kHeap, 0x20000, true, true, false);
        space.Add(kPools, 0xA00000, true, true, false);
        t.knownBuild = true;
        t.base = img.base;
        for (int i = 0; i < kAddrCount; ++i) t.at[i] = {AddrState::Ok, Defs()[i].rva, ""};
        PutPlayer(kPlayer, kTable, kShoot);
        space.Put<uint64_t>(kTable + layout::kModuleWeapon, kWeapon);
        space.Put<uint64_t>(kWeapon, img.base + rva1900::kWeaponModuleVtable);
        space.Put<uint64_t>(kWeapon + 8, kPlayer);
        for (int s = 0; s < kSlots; ++s)
            space.Put<uint64_t>(kWeapon + 0x10 + s * 0x480ull + 0x18, s == 3 ? 0 : kRow + s * 0x400ull);
        space.Put<uint8_t>(kRow + 0x400 + 0xA1, 12);
        space.Put<uint8_t>(kRow + 0x400 + 0x278, 8);
        space.Put<uint64_t>(img.base + rva1900::kBulletManager, kMgr);
        space.Put<uint64_t>(kMgr, kBullets);
        space.Put<uint64_t>(kMgr + 0x20, kEmitters);
    }
    void PutPlayer(uint64_t player, uint64_t table, uint64_t shoot) {
        space.Put<uint64_t>(player, img.base + rva1900::kPlayerInsVtable);
        space.Put<uint64_t>(player + 8, 0x11112222ull);
        space.Put<uint64_t>(player + 0x320, table);
        space.Put<uint64_t>(player + 0x2F0, ~0ull);
        space.Put<uint64_t>(player + 0x4A60, ~0ull);
        space.Put<uint64_t>(player + 0x4A80, ~0ull);
        space.Put<uint64_t>(table + 0x130, shoot);
        space.Put<uint64_t>(shoot, img.base + rva1900::kShootModuleVtable);
        space.Put<uint64_t>(shoot + 8, player);
        for (int s = 0; s < 32; ++s) {
            const float id[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
            for (int i = 0; i < 12; ++i) space.Put<float>(shoot + 0x140 + s * 0x40ull + 0x10 + i * 4ull, id[i]);
        }
    }
    template <class T>
    T At(uint64_t a) {
        T v{};
        m.Read(static_cast<uintptr_t>(a), &v);
        return v;
    }
    std::vector<uint8_t> ShootBytes(uint64_t shoot = kShoot) {
        std::vector<uint8_t> b(layout::kShootSize);
        m.ReadBytes(static_cast<uintptr_t>(shoot), b.data(), b.size());
        return b;
    }
    void SlotMatrix(int slot, float out[12], uint64_t shoot = kShoot) {
        m.ReadBytes(static_cast<uintptr_t>(shoot + 0x140 + slot * 0x40ull + 0x10), out, 48);
    }
    uint8_t ValidByte(int slot, uint64_t shoot = kShoot) { return At<uint8_t>(shoot + 0x144 + slot * 0x40ull); }
};

void ObjectTests() {
    World w;
    ShootModule s = ShootModule::Find(w.m, w.t, World::kPlayer);
    Check(s.Address() == World::kShoot && s.Owned(), "shoot module: from the player's table, vtable and owner checked");
    Check(IsArmSlot(0) && IsArmSlot(1) && !IsArmSlot(2) && !IsArmSlot(3) && !IsArmSlot(-1) && !std::strcmp(SlotText(0), "L arm") &&
              !std::strcmp(SlotText(1), "R arm") && !std::strcmp(SlotText(2), "L shoulder") && !std::strcmp(SlotText(3), "R shoulder"),
          "slots: 0 and 1 the arms (left, right), 2 and 3 the shoulders");
    const float m[12] = {1, 0, 0, 9, 0, 1, 0, 9, 0, 0, 1, 9};
    const auto before = w.ShootBytes();
    bool refused = true;
    for (int slot : {-1, 4, 16, 17, 31, 32}) refused &= !s.SetMatrix(slot, m) && !s.SetValid(slot, true);
    Check(refused && w.ShootBytes() == before, "slots: no write to any but the four weapon slots goes through");
    w.space.Put<int32_t>(World::kShoot + 0xB0 + 4, 7);
    w.space.Put<int32_t>(World::kShoot + 0x28, 9);
    int32_t c[kSlots], total;
    Check(s.Counts(c, &total) && c[0] == 0 && c[1] == 7 && total == 9, "shoot module: the shots by slot");
    int32_t launch = 0;
    w.space.Put<int32_t>(World::kShoot + 0xBC0 + 4, -1);
    w.space.Put<int32_t>(World::kShoot + 0xBC0 + 8, 3);
    Check(s.LaunchType(1, &launch) && launch == -1 && s.LaunchType(2, &launch) && launch == 3 && !s.LaunchType(4, &launch),
          "shoot module: the launch type by slot");
    int yaw = 0, pitch = 0;
    Check(TurnLimits(w.m, w.t, World::kPlayer, 1, &yaw, &pitch) && yaw == 12 && pitch == 8, "weapon slot: how far its shots are turned");
    Check(!TurnLimits(w.m, w.t, World::kPlayer, 3, &yaw, &pitch), "weapon slot: an empty one has no row");
    WeaponSlot ws;
    Check(FindWeaponSlot(w.m, w.t, World::kPlayer, 1, &ws) && ws.module == World::kWeapon && ws.object == World::kWeapon + 0x490 &&
              ws.row == World::kRow + 0x400 && !FindWeaponSlot(w.m, w.t, World::kPlayer, 4, &ws) && !FindWeaponSlot(w.m, w.t, World::kPlayer2, 1, &ws),
          "weapon slot: its object and its row; no fifth, and none of another player's");
    uint64_t h = 0;
    bool own = true;
    Check(!LockTarget(w.m, World::kPlayer, 0, &h, &own), "lock: none");
    w.space.Put<uint64_t>(World::kPlayer + 0x2F0, 0x55ull);
    Check(LockTarget(w.m, World::kPlayer, 0, &h, &own) && h == 0x55 && !own, "lock: the common target");
    w.space.Put<uint64_t>(World::kPlayer + 0x4A80, 0x66ull);
    Check(LockTarget(w.m, World::kPlayer, 1, &h, &own) && h == 0x66 && own && LockTarget(w.m, World::kPlayer, 2, &h, &own) && h == 0x55,
          "lock: the right side's own target is the right slots' only");
    w.space.Put<uint64_t>(World::kShoot + 8, World::kPlayer2);
    Check(!s.Owned() && !s.SetValid(0, true) && !ShootModule::Find(w.m, w.t, World::kPlayer).Address(),
          "shoot module: another character's is refused");
    w.space.Put<uint64_t>(World::kShoot + 8, World::kPlayer);
    w.space.Put<uint64_t>(World::kShoot, 0x1234ull);
    Check(!s.SetMatrix(0, m) && !ShootModule::Find(w.m, w.t, World::kPlayer).Address(), "shoot module: a freed one is refused");

    // Features.
    AddressTable t = w.t;
    Check((Available(t, Defs()) & Bit(Feature::AimWrite)) && (Available(t, Defs()) & Bit(Feature::ShotRead)), "features: aim on");
    t.knownBuild = false;
    Check((Available(t, Defs()) & Bit(Feature::AimRead)) && !(Available(t, Defs()) & Bit(Feature::AimWrite)),
          "features: an unknown build may look, never write");
}

// The shoulder slots laid out as bridge/AmmoObjects.h (feat/reload-game) reads them: units at +0x40, 0x110 bytes each, their
// row at +0x18, how many at +0x260 and which at +0x264; the launch row is the game's +0x158E770's, at the unit's +0x48.
void ShoulderTests() {
    World w;
    const ShootModule s = ShootModule::Find(w.m, w.t, World::kPlayer);
    const uint64_t slot = World::kWeapon + 0x10 + 2 * 0x480ull, unit = slot + 0x40, launch = World::kRow + 0x904;  // on 4 bytes, not 8
    const uint64_t row = World::kRow + 0x80C;
    w.space.Put<int32_t>(World::kShoot + 0xBC0 + 8, -1);
    w.space.Put<uint64_t>(slot + 0x18, row);
    w.space.Put<int32_t>(slot + 0x260, 2);
    for (int i = 0; i < 2; ++i) {
        w.space.Put<uint64_t>(unit + i * 0x110ull, slot + 0x30);
        w.space.Put<uint8_t>(unit + i * 0x110ull + 8, 1);
        w.space.Put<uint64_t>(unit + i * 0x110ull + 0x18, row);
    }
    ShoulderWeapon k;
    int yaw = 0, pitch = 0;
    Check(TurnLimits(w.m, w.t, World::kPlayer, 2, &yaw, &pitch), "row: one that does not start on 8 bytes is a row (run63)");
    Check(ReadShoulderWeapon(w.m, w.t, s, 2, &k) && k.launch == kLaunchBarrelTurned && k.row == row && !k.assumed && k.used == 1 && k.mode == 0,
          "shoulder: no launch row: along the barrel, as the game has it");
    w.space.Put<uint64_t>(unit + 0x48, launch);
    int32_t got[4] = {};
    bool read = true;
    for (uint8_t kind = 0; kind < 4; ++kind) {
        w.space.Put<uint8_t>(launch + 0x11, kind);
        read &= ReadShoulderWeapon(w.m, w.t, s, 2, &k) && !k.assumed && k.kind == kind && k.launchRow == launch;
        got[kind] = k.launch;
    }
    Check(read && got[0] == 2 && got[1] == 3 && got[2] == 4 && got[3] == 2, "shoulder: its launch row: 1 straight up, 2 the bare barrel, else the barrel");
    w.space.Put<uint8_t>(launch + 0x11, 1);
    w.space.Put<int32_t>(slot + 0x264, 1);
    Check(ReadShoulderWeapon(w.m, w.t, s, 2, &k) && k.launch == 2 && k.mode == 1, "shoulder: its other mode's own launch");
    w.space.Put<int32_t>(slot + 0x264, 0);
    Check(ReadShoulderWeapon(w.m, w.t, s, 2, &k) && k.launch == 3 && !k.assumed, "shoulder: straight up is read, never assumed away");

    // Not readable: along the barrel, and said.
    for (uint64_t bad : {~0ull, 1ull, 0x7000000000ull}) {
        w.space.Put<uint64_t>(unit + 0x48, bad);
        read &= ReadShoulderWeapon(w.m, w.t, s, 2, &k) && k.launch == 2 && k.assumed && *k.why && k.launchRow == bad && k.kind == -1;
    }
    Check(read, "shoulder: a launch row that is no address: the barrel, assumed");
    w.space.Put<int32_t>(slot + 0x264, 2);
    Check(ReadShoulderWeapon(w.m, w.t, s, 2, &k) && k.launch == 2 && k.assumed && k.mode == 2 && !std::strcmp(k.why, "the mode"), "shoulder: no such mode: the barrel, assumed");
    w.space.Put<int32_t>(World::kShoot + 0xBC0 + 8, 3);
    Check(ReadShoulderWeapon(w.m, w.t, s, 2, &k) && k.launch == 3 && !k.assumed && !*k.why, "shoulder: what an action asks for comes first, whatever else is not read");
    Check(!ReadShoulderWeapon(w.m, w.t, s, 3, &k) && !k.row && *k.why && !ReadShoulderWeapon(w.m, w.t, ShootModule{}, 2, &k) && !k.row,
          "shoulder: an empty slot or no module: no weapon, and said");
}

void WriterTests() {
    World w;
    const auto clean = w.ShootBytes();
    ShootModule s = ShootModule::Find(w.m, w.t, World::kPlayer);
    SlotWriter wr;
    SlotStats st;
    SlotWant want[kSlots];
    ShotMatrix({-2, 6, -4}, {0.6f, 0, -0.8f}, want[0].matrix);
    ShotMatrix({2, 6, -4}, {-0.6f, 0, -0.8f}, want[1].matrix);
    wr.Tick(s, want, &st);
    Check(w.ShootBytes() == clean && st.writes == 0, "writer: nothing wanted, nothing written");

    want[1].on = true;
    wr.Tick(s, want, &st);
    float m[12];
    w.SlotMatrix(1, m);
    Check(w.ValidByte(1) == 1 && !std::memcmp(m, want[1].matrix, 48) && w.ValidByte(0) == 0 && st.writes == 1,
          "writer: the right arm alone: its matrix and its valid byte");
    want[0].on = true;
    wr.Tick(s, want, &st);
    float l[12];
    w.SlotMatrix(0, l);
    w.SlotMatrix(1, m);
    Check(w.ValidByte(0) == 1 && w.ValidByte(1) == 1 && Near(ShotDir(l), {0.6f, 0, -0.8f}) && Near(ShotDir(m), {-0.6f, 0, -0.8f}),
          "writer: each arm its own way");
    Check(st.writes == 2, "writer: an unchanged ray is not written again");
    // Only the two entries changed.
    auto now = w.ShootBytes();
    bool others = true;
    for (size_t i = 0; i < now.size(); ++i) {
        const bool entry = i >= 0x140 && i < 0x140 + 2 * 0x40 && ((i & 0x3F) == 4 || (i & 0x3F) >= 0x10);
        others &= entry || now[i] == clean[i];
    }
    Check(others, "writer: not a byte outside the two arms' valid bytes and matrices (the shoulders as they were)");

    // The game clears every valid byte (its own precompute ran): ours again at the next wake.
    st = SlotStats{};
    w.space.Put<uint8_t>(World::kShoot + 0x144, 0);
    wr.Tick(s, want, &st);
    Check(w.ValidByte(0) == 1 && st.cleared == 1 && st.writes == 1, "writer: cleared by the game: counted, and set again");
    // The game writes its own matrix over ours.
    st = SlotStats{};
    float theirs[12];
    ShotMatrix({0, 1, 0}, {1, 0, 0}, theirs);
    for (int i = 0; i < 12; ++i) w.space.Put<float>(World::kShoot + 0x150 + i * 4ull, theirs[i]);
    wr.Tick(s, want, &st);
    w.SlotMatrix(0, l);
    Check(st.games == 1 && Near(ShotDir(l), {0.6f, 0, -0.8f}), "writer: the game's own matrix over ours: counted, ours again");

    // The left ray stops: that arm goes back, the other stays.
    want[0].on = false;
    wr.Tick(s, want, &st);
    w.SlotMatrix(0, l);
    Check(w.ValidByte(0) == 0 && w.ValidByte(1) == 1 && Near(ShotDir(l), {0, 0, 1}) && !wr.Holding(0) && wr.Holding(1),
          "writer: no ray for the left arm: its valid byte cleared and its bytes back, the right arm kept");
    wr.Release(&st);
    Check(w.ShootBytes() == clean, "writer: off: every byte as the game had it");

    // A shoulder by itself, the arms the game's.
    want[0].on = want[1].on = false;
    want[3].on = true;
    ShotMatrix({3, 9, 1}, {0, 0.6f, -0.8f}, want[3].matrix);
    wr.Tick(s, want, &st);
    w.SlotMatrix(3, m);
    Check(w.ValidByte(3) == 1 && Near(ShotDir(m), {0, 0.6f, -0.8f}) && w.ValidByte(0) == 0 && w.ValidByte(1) == 0 && w.ValidByte(2) == 0 &&
              wr.Holding(3) && !wr.Holding(1),
          "writer: the right shoulder alone");
    want[3].on = false;
    wr.Tick(s, want, &st);
    Check(w.ShootBytes() == clean, "writer: the shoulder put back");

    // The game's own precompute stands there before us: left alone.
    st = SlotStats{};
    want[0].on = true;
    want[1].on = false;
    w.space.Put<uint8_t>(World::kShoot + 0x144, 1);
    wr.Tick(s, want, &st);
    w.SlotMatrix(0, l);
    Check(st.writes == 0 && st.games == 1 && Near(ShotDir(l), {0, 0, 1}) && !wr.Holding(0), "writer: a slot the game precomputed itself is left alone");
    w.space.Put<uint8_t>(World::kShoot + 0x144, 0);

    // Another player object (a restart): the old module is put back, the new one written.
    wr.Tick(s, want, &st);
    w.PutPlayer(World::kPlayer2, World::kTable + 0x400, World::kShoot2);
    ShootModule s2 = ShootModule::Find(w.m, w.t, World::kPlayer2);
    wr.Tick(s2, want, &st);
    Check(w.ValidByte(0) == 0 && w.ValidByte(0, World::kShoot2) == 1, "writer: a new player: the old module put back, the new one held");
    // The player is gone for a moment: nothing stays.
    wr.Tick(ShootModule{}, want, &st);
    Check(w.ValidByte(0, World::kShoot2) == 0 && !wr.Holding(0), "writer: no module found: put back");

    // The module is freed under us: refused, never written.
    wr.Tick(s2, want, &st);
    w.space.Put<uint64_t>(World::kShoot2, 0xDEADull);
    auto freed = w.ShootBytes(World::kShoot2);
    st = SlotStats{};
    ShotMatrix({0, 0, 0}, {0, 1, 0}, want[0].matrix);
    wr.Tick(s2, want, &st);
    wr.Release(&st);
    Check(w.ShootBytes(World::kShoot2) == freed && st.refused == 1 && st.writes == 0 && !wr.Holding(0), "writer: a freed module: refused, not touched");

    // A read-only page: nothing half-done stays.
    World ro;
    ShootModule rs = ShootModule::Find(ro.m, ro.t, World::kPlayer);
    ro.space.Find(World::kHeap)->writable = false;
    ro.space.now += 1000;  // past the region cache
    SlotWriter rw;
    st = SlotStats{};
    rw.Tick(rs, want, &st);
    Check(st.refused == 1 && !rw.Holding(0) && ro.ValidByte(0) == 0, "writer: a page that takes no writes: refused");
}

void BulletTests() {
    World w;
    const uint32_t id = (5u << 14) | 37u;
    const uint64_t e = World::kEmitters + 37 * 0xBA0ull;
    for (uint64_t i = 0; i < layout::kPoolCount; ++i) w.space.Put<uint32_t>(World::kEmitters + i * 0xBA0 + 0x418, 0xFFFFFFFFu);
    Bullets b = Bullets::Find(w.m, w.t);
    uint32_t got = 0;
    Check(b.ok() && !b.EmitterId(37, &got), "bullets: the pools found, a free emitter is none");
    w.space.Put<uint32_t>(e + 0x418, id);
    w.space.Put<uint8_t>(e + 0x434, 3);
    w.space.Put<uint64_t>(e + 0x490, 0x11112222ull);
    w.space.Put<uint8_t>(e + 0xAA8, 1);
    float m[12];
    ShotMatrix({2, 6, -4}, {0, 0.6f, 0.8f}, m);
    for (int i = 0; i < 12; ++i) w.space.Put<float>(e + 0xA70 + i * 4ull, m[i]);
    Bullets::Emitter em;
    uint64_t h = 0;
    Check(b.ReadEmitter(37, &em) && em.id == id && em.slot == 1 && em.owner == 0x11112222 && IsShotMatrix(em.matrix) &&
              Near(ShotDir(em.matrix), {0, 0.6f, 0.8f}),
          "bullets: an emitter: whose, which slot, which way");
    Check(b.NewestBullet(em, &h) == 0, "bullets: none made yet");
    const uint64_t handle = 0x700000000ull | (9u << 14) | 11u, bullet = World::kBullets + 11 * 0x1920ull;
    w.space.Put<uint64_t>(bullet, w.img.base + rva1900::kBulletInsVtable);
    w.space.Put<uint64_t>(bullet + 8, handle);
    w.space.Put<float>(bullet + 0x30, 2);
    w.space.Put<float>(bullet + 0x34, 6);
    w.space.Put<float>(bullet + 0x38, -4);
    w.space.Put<uint64_t>(e + 0x18, handle);
    w.space.Put<uint32_t>(e + 0x420, 1);
    float p[3] = {};
    Check(b.NewestBullet(em, &h) == bullet && h == handle && b.BulletPos(bullet, h, p) && p[1] == 6, "bullets: its newest bullet and its place");
    w.space.Put<uint64_t>(bullet + 8, handle + (1ull << 14));
    Check(!b.BulletPos(bullet, h, p) && b.NewestBullet(em, &h) == 0, "bullets: the place taken by another bullet: refused");
    w.space.Put<uint32_t>(e + 0x418, id + (1u << 14));
    Check(b.NewestBullet(em, &h) == 0, "bullets: the emitter used again: refused");
    w.space.Put<uint32_t>(e + 0x418, 12u);
    Check(!b.EmitterId(37, &got), "bullets: an id that is not that place's is none");
}

void JudgeTests() {
    Shot s;
    s.slot = 1;
    Check(Judge(s) == Follows::Unknown, "judge: no direction read: unknown");
    s.haveDir = true;
    s.barrel = 1;
    s.camera = 1.5f;
    s.hand = 1;
    Check(Judge(s) == Follows::Barrel, "judge: the barrel before the camera when both agree");
    s.locked = s.haveLimits = true;
    s.limitYaw = 15;
    s.limitPitch = 15;
    s.barrel = 9;
    s.camera = 20;
    s.hand = 9;
    Check(Judge(s) == Follows::BarrelTurned, "judge: locked, 9 degrees off the barrel with a limit of 15: turned onto the target");
    s.barrel = 15;
    Check(Judge(s) == Follows::AtLimit, "judge: at the limit: turned as far as it goes");
    s.barrel = 40;
    s.camera = 2;
    Check(Judge(s) == Follows::Camera, "judge: far off the barrel, along the camera: the reticle");
    s.locked = false;
    s.barrel = 9;
    Check(Judge(s) == Follows::Camera, "judge: without a lock nothing turns the barrel: the camera");
    s.view = 0.5f;
    Check(Judge(s) == Follows::View, "judge: the view when it is nearer than the camera");
    s.view = s.camera = 50;
    s.hand = 0.4f;
    Check(Judge(s) == Follows::Hand, "judge: our hand's ray");
    s.hand = 30;
    Check(Judge(s) == Follows::Unknown, "judge: none of them");
    s.matrixOurs = true;
    Check(Judge(s) == Follows::OurMatrix, "judge: our own matrix first");

    Check(ArmAtShot(0.05f, 2.4f) == ArmPose::Ours && ArmAtShot(1.9f, 0.1f) == ArmPose::Games && ArmAtShot(0.1f, 0.15f) == ArmPose::Unknown &&
              ArmAtShot(5, 9) == ArmPose::Unknown && ArmAtShot(NAN, 1) == ArmPose::Unknown,
          "arm: ours or the game's in the pose, unclear when they are one place or neither");

    SlotTally t;
    Shot a;
    a.slot = 0;
    a.haveDir = true;
    a.barrel = 1;
    a.camera = 10;
    a.arm = ArmPose::Ours;
    t.Add(a);
    t.Add(a);
    a.barrel = 30;
    a.camera = 1;
    a.arm = ArmPose::Games;
    t.Add(a);
    Check(t.shots == 3 && t.Most() == Follows::Barrel && t.ours == 2 && t.games == 1 && Near(t.Mean(0), 32.0f / 3) && Near(t.Mean(2), 7) && t.Mean(1) == -1,
          "tally: two along the barrel, one from the game's arm along the reticle");
    SlotTally none;
    none.Add(Shot{});
    Check(none.Most() == Follows::Unknown && none.Mean(0) == -1, "tally: nothing read stays unknown");
}

void ScanTests() {
    // 40 floats: a constant direction, a direction with the camera, a point 100 m along its ray, noise.
    RayScan scan;
    scan.Resize(40);
    for (int i = 0; i < 20; ++i) {
        const float y = i * 5 / kDegPerRad;
        const V3 f{std::sin(y), 0, std::cos(y)}, pos{10, 5, static_cast<float>(i)};
        std::vector<float> v(40, 0.25f);
        v[4] = 0;
        v[5] = 0;
        v[6] = 1;
        v[12] = f.x;
        v[13] = f.y;
        v[14] = f.z;
        const V3 p = pos + f * 100.0f;
        v[20] = p.x;
        v[21] = p.y;
        v[22] = p.z;
        v[30] = NAN;
        v[33] = std::sin(i * 1.7f);
        v[34] = std::cos(i * 1.7f);
        v[35] = 0;
        scan.Sample(v.data(), pos, f);
        if (i == 5) Check(!scan.Sample(v.data(), pos, f), "rays: a camera that has not turned is no look");
    }
    const auto best = scan.Best(10);
    bool dir = false, point = false, constant = false;
    for (const auto& h : best) {
        dir |= h.index == 12 && !h.point && h.hits == 19;
        point |= h.index == 20 && h.point && h.hits == 19;
        constant |= h.index == 4 || h.index == 33;
    }
    Check(scan.Looks() == 19 && best.size() == 2 && dir && point && !constant, "rays: the direction and the point on the camera's ray, and nothing else");
    Check(scan.Best(1).size() == 1, "rays: cut to what is asked for");

    FlightScan flight(0x100);
    for (int i = 0; i < 4; ++i) {
        const V3 d{std::sin(i * 1.0f), 0.2f, std::cos(i * 1.0f)};
        float f[64] = {};
        f[4] = d.x * 300;
        f[5] = d.y * 300;
        f[6] = d.z * 300;
        f[20] = 1;
        uint8_t bytes[0x100];
        std::memcpy(bytes, f, sizeof(bytes));
        flight.Add(bytes, d * 40.0f);
    }
    const auto along = flight.Best(5);
    Check(flight.Bullets() == 4 && along.size() == 1 && along[0].off == 0x10 && along[0].hits == 4 && Near(along[0].length, 306, 1),
          "flight: the bullet's velocity found by its direction");
    flight.Add(nullptr, {});
    Check(flight.Bullets() == 4, "flight: a bullet that has not moved says nothing");
}

// A rifle's model in part 0xA: three points by two numbers, on two bones, the whole model lying anywhere in the world.
void ModelPointTests() {
    World w;
    constexpr uint64_t kModel = 0x2C000000000ull, kPart = kModel + 0x1000, kPiece = kModel + 0x2000, kItem = kModel + 0x3000, kBones = kModel + 0x4000,
                       kPoints = kModel + 0x5000, kSet = kModel + 0x6000, kMats = kModel + 0x7000, kRecs = kModel + 0x8000, kIds = kModel + 0x9000;
    w.space.Add(kModel, 0x10000, true, true, false);
    w.space.Put<uint64_t>(World::kPlayer + layout::kPlayerModel, kModel);
    w.space.Put<uint64_t>(kModel + 0xA8 + 0xA * 8, kPart);
    w.space.Put<uint64_t>(kPart + 8, kPiece);
    w.space.Put<uint64_t>(kPiece + 0x10, kItem);
    w.space.Put<uint64_t>(kItem + 0x640, kBones);
    w.space.Put<uint64_t>(kItem + 0x650, kPoints);
    w.space.Put<uint64_t>(kBones, w.img.base + rva1900::kBonesPoseVtable);
    w.space.Put<uint32_t>(kBones + 0x98, 2);
    w.space.Put<uint64_t>(kBones + 0xA0, kMats);
    w.space.Put<uint64_t>(kPoints, w.img.base + rva1900::kPointsPoseVtable);
    w.space.Put<uint64_t>(kPoints + 0x98, kSet);
    w.space.Put<int32_t>(kSet, 3);
    w.space.Put<int32_t>(kSet + 4, 2);
    w.space.Put<uint64_t>(kSet + 8, kRecs);
    w.space.Put<uint64_t>(kSet + 0x10, kIds);
    const int32_t ids[6] = {100, 0, 231, 2, -1, 3};
    for (int i = 0; i < 6; ++i) w.space.Put<int32_t>(kIds + i * 4ull, ids[i]);
    // The root turned a quarter about Y and 500 m away; the second bone 2 m ahead of it (the root's own -Z), turned as it is.
    const float root[12] = {0, 0, 1, 500, 0, 1, 0, 20, -1, 0, 0, -300}, second[12] = {0, 0, 1, 498, 0, 1, 0, 20, -1, 0, 0, -300};
    for (int i = 0; i < 12; ++i) {
        w.space.Put<float>(kMats + i * 4ull, root[i]);
        w.space.Put<float>(kMats + 0x30 + i * 4ull, second[i]);
    }
    // Axes X, Y, Z, then the place. The muzzle: 1.6 m ahead and 0.37 up in the second bone, its Z along the bone's -Z.
    const float ahead[16] = {-1, 0, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0.37f, -1.6f, 1};
    const float grip[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0.2f, -0.1f, 0.3f, 1};
    for (int k = 0; k < 3; ++k) {
        w.space.Put<int32_t>(kRecs + k * 0x50ull + 4, k == 2 ? 1 : 0);
        for (int i = 0; i < 16; ++i) w.space.Put<float>(kRecs + k * 0x50ull + 0x10 + i * 4ull, k == 1 ? grip[i] : ahead[i]);
    }
    const auto all = ReadModelPoints(w.m, w.t, World::kPlayer);
    Check(all.size() == 1 && all[0].part == 0xA && all[0].piece == 0 && all[0].bones == 2 && all[0].points.size() == 3 && all[0].points[0].id == 100 &&
              all[0].points[1].id == 100 && all[0].points[2].id == 231,
          "model points: found by the game's own way, each with its number");
    const ModelPoint* muzzle = all.empty() ? nullptr : LikelyMuzzle(all[0]);
    Check(muzzle && muzzle->id == 231 && Near(muzzle->at[2], -3.6f, 0.001f) && Near(muzzle->at[1], 0.37f, 0.001f) && Near(muzzle->at[0], 0, 0.001f) &&
              Near(muzzle->along[2], -1, 0.001f),
          "... in the frame of the model's first bone, through the point's own bone; the furthest along the barrel is the likely muzzle");
    auto piece = [](std::initializer_list<ModelPoint> points) {
        ModelPiece p;
        p.points = points;
        return p;
    };
    // As run71's log has them.
    const ModelPiece rifle = piece({{10, 0, {0, 0.81f, -0.32f}}, {100, 0, {-0.11f, 0.56f, -0.01f}}, {200, 0, {0, 0.5f, -3.58f}}, {300, 0, {0, 0.5f, -3.58f}}, {800, 0, {0, -0.35f, -1.47f}}});
    const ModelPiece shoulder = piece({{200, 0, {0.83f, 4.69f, -2.47f}}, {300, 0, {0.83f, 4.69f, -2.47f}}, {800, 0, {0.83f, 1.42f, 0.12f}}});
    const ModelPiece marks = piece({{1, 0, {0, 0, -10}}, {2, 0, {0, 0, -20}}, {4, 0, {0, 0, -40}}, {10, 0, {0, 0, 0}}});
    Check(LikelyMuzzle(rifle) && LikelyMuzzle(rifle)->id == 200 && !LikelyMuzzle(shoulder) && !LikelyMuzzle(marks),
          "... run71's rifle: point 200, 3.58 m ahead; none on a shoulder, none among the marks at 10 to 40 m");
    auto broken = [&](uint64_t a, auto bad, auto good) {
        w.space.Put(a, bad);
        const bool none = ReadModelPoints(w.m, w.t, World::kPlayer).empty();
        w.space.Put(a, good);
        return none;
    };
    Check(broken(kPoints, uint64_t{0}, w.img.base + rva1900::kPointsPoseVtable) && broken(kBones, uint64_t{0}, w.img.base + rva1900::kBonesPoseVtable) &&
              broken(kSet, int32_t{70000}, int32_t{3}) && broken(kIds + 12, int32_t{9}, int32_t{2}) && broken(kSet + 8, uint64_t{8}, kRecs) &&
              broken(kModel + 0xA8 + 0xA * 8, uint64_t{0}, kPart),
          "... another object, a count or an address that cannot be: nothing");
    w.t.knownBuild = false;
    Check(ReadModelPoints(w.m, w.t, World::kPlayer).empty(), "... and nothing on another exe");
}

}  // namespace

int main() {
    ModelPointTests();
    ConfigTests();
    MathTests();
    ObjectTests();
    ShoulderTests();
    WriterTests();
    BulletTests();
    JudgeTests();
    ScanTests();
    std::printf("%s: %d failure(s)\n", bridgetest::g_failures ? "FAILED" : "passed", bridgetest::g_failures);
    return bridgetest::g_failures ? 1 : 0;
}
