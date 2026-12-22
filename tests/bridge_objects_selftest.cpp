// The game bridge's object views (src/bridge/Objects.h) over fake memory shaped like the game's: the
// CSCamera chain and its cameras' matrix and lens, every access checked by the vtable, and the player
// through WorldChrMan. Run:
//   build\bin\bridge_objects_selftest.exe
#include <cstdio>
#include <cstring>

#include "bridge/Objects.h"
#include "bridge_fake.h"

using namespace rv::bridge;
using bridgetest::Check;

int main() {
    const ImageLayout img = bridgetest::Ac6Layout();
    const uintptr_t B = img.base;
    bridgetest::FakeSpace space;
    space.Add(B + 0x4E09000, 0x7000, true, true, false);  // .data around CSCamera's and WorldChrMan's slots
    const uintptr_t heap = 0x2A000000000ull;
    space.Add(heap, 0x20000, true, true, false);
    Memory m(&space, img);

    AddressTable t;
    t.knownBuild = true;
    t.base = B;
    auto ok = [&](Addr a, uint32_t rva) {
        t.at[static_cast<int>(a)].state = AddrState::Ok;
        t.at[static_cast<int>(a)].rva = rva;
    };
    ok(Addr::CSCamera, rva1900::kCSCamera);
    ok(Addr::CSCameraVtable, rva1900::kCSCameraVtable);
    ok(Addr::PerspCameraVtable, rva1900::kPerspCameraVtable);

    // CSCamera at heap+0x100, its four cameras at heap+0x1000 + i*0x200.
    const uint64_t csVt = B + rva1900::kCSCameraVtable, perspVt = B + rva1900::kPerspCameraVtable;
    const uint64_t cs = heap + 0x100;
    space.Put<uint64_t>(B + rva1900::kCSCamera, cs);
    space.Put<uint64_t>(cs, csVt);
    for (size_t i = 0; i < layout::kCameraCount; ++i) {
        const uint64_t cam = heap + 0x1000 + i * 0x200;
        space.Put<uint64_t>(cs + layout::kCameraPtrOffset[i], cam);
        space.Put<uint64_t>(cam, perspVt);
        for (int k = 0; k < 16; ++k) space.Put<float>(cam + layout::kWorldMatrix + k * 4, (k % 5 == 0) ? 1.0f : 0.0f);
        space.Put<float>(cam + layout::kWorldMatrix + 12 * 4, 10.0f + i);  // position x
        space.Put<float>(cam + layout::kFov[0], 0.7854f);
        space.Put<float>(cam + layout::kAspect[0], 1.7778f);
        space.Put<float>(cam + layout::kNear[0], 0.1f);
        space.Put<float>(cam + layout::kFar[0], 10000.0f);
    }

    CameraManager mgr = CameraManager::Find(m, t);
    Check(mgr.Valid() && mgr.Address() == cs, "camera manager: found through its slot, vtable checked");
    Camera c1 = mgr.At(1);
    Check(c1.Valid() && c1.Address() == heap + 0x1200, "camera 1: found, perspective vtable checked");
    float w[16] = {};
    Check(c1.World(w) && w[0] == 1.0f && w[12] == 11.0f && w[15] == 1.0f, "camera 1: its world matrix");
    float fov = 0, aspect = 0, nearZ = 0, farZ = 0;
    Check(c1.FovY(&fov) && c1.Aspect(&aspect) && c1.Near(&nearZ) && c1.Far(&farZ) && fov == 0.7854f &&
              aspect == 1.7778f && nearZ == 0.1f && farZ == 10000.0f,
          "camera 1: FOV, aspect, near, far");
    Check(c1.SetFovY(1.0f), "camera 1: FOV written (a heap object)");
    bool all = true;
    for (uint32_t off : layout::kFov) {
        float v = 0;
        m.Read(static_cast<uintptr_t>(c1.Address() + off), &v);
        all &= v == 1.0f;
    }
    Check(all, "camera 1: all five FOV copies");
    w[12] = 20.0f;
    Check(c1.SetWorld(w) && c1.World(w) && w[12] == 20.0f, "camera 1: matrix written and read back");
    Check(!mgr.At(4).Valid() && !mgr.At(99).Valid(), "cameras past 3: none");
    float nearCopies[Camera::kNearCopies] = {};
    Check(c1.NearCopies(nearCopies) && nearCopies[0] == 0.1f, "camera 1: the near plane's copies read");
    const float pushed[Camera::kNearCopies] = {0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
    bool nearAll = c1.SetNearCopies(pushed);
    for (uint32_t off : layout::kNear) {
        float v = 0;
        m.Read(static_cast<uintptr_t>(c1.Address() + off), &v);
        nearAll &= v == 0.5f;
    }
    Check(nearAll, "camera 1: all five near-plane copies written (M3's near push)");

    // A camera swapped for another class: refused, reads and writes.
    space.Put<uint64_t>(heap + 0x1400, 0x1438D7030ull);  // camera 2 now has the base camera's vtable
    Camera c2 = mgr.At(2);
    Check(!c2.Valid() && !c2.World(w) && !c2.SetFovY(1.0f), "camera 2: wrong vtable, nothing read or written");
    // The same view, its object changing class after it was taken.
    Camera c3 = mgr.At(3);
    Check(c3.Valid(), "camera 3: valid when taken");
    space.Put<uint64_t>(heap + 0x1600, 0);
    float before = 0;
    m.Read(static_cast<uintptr_t>(heap + 0x1600 + layout::kFov[0]), &before);
    Check(!c3.SetFovY(2.0f), "camera 3: freed (vtable gone) after it was taken: the write is refused");
    float after = 0;
    m.Read(static_cast<uintptr_t>(heap + 0x1600 + layout::kFov[0]), &after);
    Check(after == before, "... and nothing changed");
    // A null camera pointer.
    space.Put<uint64_t>(cs + layout::kCameraPtrOffset[0], 0);
    Check(!mgr.At(0).Valid(), "camera 0: null pointer, not valid");

    // A camera that lives inside the exe's image could never be written (the write policy under the view).
    space.Add(B + 0x37D0000, 0x8000, true, false, false);  // .rdata, read-only
    const uint64_t fake = B + 0x37D5000;
    space.Put<uint64_t>(fake, perspVt);
    Camera inImage(&m, fake, perspVt);
    Check(inImage.Valid() && !inImage.SetFovY(1.0f), "a 'camera' in the exe's read-only data: valid, never written");

    // CSCamera gone, or the slot missing from the table.
    space.Put<uint64_t>(cs, 0x1234560ull);
    Check(!mgr.Valid() && !mgr.At(1).Valid(), "manager: wrong vtable, its cameras are not reached");
    AddressTable none;
    Check(!CameraManager::Find(m, none).Valid(), "manager: no addresses, nothing found");

    // The player: [WorldChrMan] -> +0xA5A0, PlayerIns' vtable.
    ok(Addr::WorldChrMan, rva1900::kWorldChrMan);
    ok(Addr::WorldChrManVtable, rva1900::kWorldChrManVtable);
    ok(Addr::PlayerInsVtable, rva1900::kPlayerInsVtable);
    const uint64_t wcm = heap + 0x4000, player = heap + 0x10000;
    space.Put<uint64_t>(B + rva1900::kWorldChrMan, wcm);
    space.Put<uint64_t>(wcm, B + rva1900::kWorldChrManVtable);
    space.Put<uint64_t>(wcm + layout::kWorldChrManPlayer, player);
    space.Put<uint64_t>(player, B + rva1900::kPlayerInsVtable);
    Player p = Player::Find(m, t);
    Check(p.Valid() && p.Address() == player, "player: found through WorldChrMan");
    float pos[3] = {};
    space.Put<float>(player + layout::kPlayerPosition, -166.6f);
    space.Put<float>(player + layout::kPlayerPosition + 4, 6.0f);
    space.Put<float>(player + layout::kPlayerPosition + 8, 240.4f);
    Check(p.Position(pos) && pos[0] == -166.6f && pos[1] == 6.0f && pos[2] == 240.4f, "player: its position at +0x5F0");
    for (int i = 0; i < 3; ++i) space.Put<float>(player + layout::kPlayerPosition + i * 4, 0.74f);
    Check(!p.Position(pos), "player: a splat (x = y = z) is not a position");
    space.Put<float>(player + layout::kPlayerPosition, 1e9f);
    Check(!p.Position(pos), "player: a position 1e9 m out is not one");
    space.Put<uint64_t>(player, B + rva1900::kWorldChrManVtable);
    Check(!Player::Find(m, t).Valid(), "player: another class at +0xA5A0, not the player");
    space.Put<uint64_t>(wcm, 0x1400);
    Check(!Player::Find(m, t).Valid(), "player: WorldChrMan's vtable wrong, nothing");

    std::printf("%s\n", bridgetest::g_failures ? "FAILED" : "all passed");
    return bridgetest::g_failures ? 1 : 0;
}
