// The arm weapons' own bones (docs/RELOAD-PARTS.md "The watch"): the way to them on a fake memory, laid out as the exe has it
// (src/reload/PartFind.h): found, pinned, lost, found again, two arms with one model, another weapon, another sortie; a bone
// out of date, hidden or unreadable; one reload cut out of the stream, and the trace's lines (PartTrack.h). Run:
//   build\bin\part_watch_selftest.exe
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "bridge_fake.h"
#include "reload/PartFind.h"
#include "reload/PartTrack.h"

using bridgetest::Check;
using namespace rv::reload;
using namespace rv::reload::watch;
namespace br = rv::bridge;
namespace bd = rv::body;
using rv::camwrite::V3;

namespace {

constexpr uint64_t kHeap = 0x2A000000000ull;
constexpr uint64_t kPlayer = kHeap + 0x1000, kPlayer2 = kHeap + 0x8000;  // each 0x6000 bytes
constexpr uint64_t kModel = kHeap + 0x10000, kModel2 = kHeap + 0x11000;

struct Bone {
    const char* name;
    int parent;
    V3 at;
};
const std::vector<Bone> kRifle = {
    {"WP_R_1820", -1, {0, 0, 0}}, {"Body", 0, {0.1f, 0, 0}}, {"Mag", 1, {0.4f, -0.3f, 0}}, {"Cover", 1, {0.3f, 0.2f, 0}}, {"Cover_tip", 3, {0.2f, 0, 0}}};
const std::vector<Bone> kCannon = {{"WP_R_4610", -1, {0, 0, 0}}, {"Barrel", 0, {1, 0, 0}}, {"Drum", 0, {0, -0.5f, 0}}};

struct World {
    bridgetest::FakeSpace space;
    br::Memory m;
    br::AddressTable t;
    Vtables vt;
    uint64_t next = kHeap + 0x20000;

    World() : m(&space, bridgetest::Ac6Layout()) {
        space.Add(kHeap, 0x100000, true, true, false);
        t.knownBuild = true;
        t.base = br::kImageBase;
        for (int i = 0; i < br::kAddrCount; ++i) t.at[i] = {br::AddrState::Ok, br::Defs()[i].rva, ""};
        vt = VtablesOf(t);
        for (uint64_t p : {kPlayer, kPlayer2}) space.Put<uint64_t>(p, t.Get(br::Addr::PlayerInsVtable));
        for (uint64_t p : {kModel, kModel2}) space.Put<uint64_t>(p, vt.asmModel);
        space.Put<uint64_t>(kPlayer + 0x47F8, kModel);
        space.Put<uint64_t>(kPlayer2 + 0x47F8, kModel2);
    }
    uint64_t Make(uint64_t size, uint64_t vtable = 0) {
        const uint64_t a = next;
        next += (size + 0x1F) & ~0xFull;
        if (vtable) space.Put<uint64_t>(a, vtable);
        return a;
    }
    uint64_t Wide(const std::string& s) {
        const uint64_t a = Make(s.size() * 2 + 2);
        for (size_t i = 0; i < s.size(); ++i) space.Put<uint16_t>(a + i * 2, static_cast<uint16_t>(s[i]));
        return a;
    }
    uint64_t Narrow(const char* s) {
        const uint64_t a = Make(std::strlen(s) + 16);
        for (size_t i = 0; s[i]; ++i) space.Put<char>(a + i, s[i]);
        return a;
    }
    void Array(uint64_t at, uint64_t data, int n) {
        space.Put<uint64_t>(at, data);
        space.Put<int32_t>(at + 8, n);
        space.Put<uint32_t>(at + 12, 0x80000000u | static_cast<uint32_t>(n));
    }
    struct Twelve {
        float f[12];
    };
    void PutQs(uint64_t at, V3 p, float scale = 1) { space.Put(at, Twelve{{p.x, p.y, p.z, 0, 0, 0, 0, 1, scale, scale, scale, 0}}); }
    struct Gun {
        uint64_t part, holder, deco, ctrl, poser, object, skeleton, local, posed, flags, place, clock;
    };
    uint64_t Skeleton(const std::vector<Bone>& b) {
        const int n = static_cast<int>(b.size());
        const uint64_t s = Make(0x80, vt.skeleton), par = Make(b.size() * 2), names = Make(b.size() * 16), ref = Make(b.size() * 0x30);
        space.Put<uint64_t>(s + 0x10, Narrow(b[0].name));
        Array(s + 0x18, par, n);
        Array(s + 0x28, names, n);
        Array(s + 0x38, ref, n);
        for (size_t i = 0; i < b.size(); ++i) {
            space.Put<int16_t>(par + i * 2, static_cast<int16_t>(b[i].parent));
            space.Put<uint64_t>(names + i * 16, Narrow(b[i].name));
            PutQs(ref + i * 0x30, b[i].at);
        }
        return s;
    }
    Gun MakeGun(const char* model, const std::vector<Bone>& b) {
        Gun g;
        const int n = static_cast<int>(b.size());
        g.part = Make(0x700, vt.part);
        g.holder = Make(0x18);
        g.deco = Make(0x58);
        g.ctrl = Make(0x140);
        g.poser = Make(0xC0, vt.poser);
        g.object = Make(0xC8, vt.object);
        g.skeleton = Skeleton(b);
        g.local = Make(b.size() * 0x30);
        g.posed = Make(b.size() * 0x30);
        g.flags = Make(b.size() * 4);
        g.place = Make(0x100, vt.place);
        space.Put<uint64_t>(g.part + 0x190, g.holder);
        space.Put<uint64_t>(g.part + 0x20, g.place);
        space.Put<uint64_t>(g.holder, g.deco);
        space.Put<uint64_t>(g.deco, g.ctrl);
        space.Put<uint64_t>(g.deco + 0x10, g.poser);
        for (uint64_t i = 0; i < 5; ++i) space.Put<int32_t>(g.deco + 0x18 + i * 0xC, -1);
        space.Put<uint64_t>(g.poser + 0x48, Wide(std::string("CSPartsModelIns(") + model + ").chrDecoAnimData.animpose"));
        space.Put<uint64_t>(g.poser + 0xA0, g.object + 0x18);
        space.Put<uint64_t>(g.object + 0x78, g.skeleton);
        Array(g.object + 0x80, g.local, n);
        Array(g.object + 0x90, g.posed, n);
        Array(g.object + 0xA0, g.flags, n);
        // One layer with one running animation, 3010, in the second place, at 0.25 s.
        const uint64_t layer = Make(0x98), list = Make(0x20), anim = Make(0x80);
        g.clock = Make(0x40);
        space.Put<uint32_t>(g.ctrl + 4, 1);
        space.Put<uint64_t>(g.ctrl + 0x10, layer);
        space.Put<uint64_t>(layer + 0x10, list);
        space.Put<uint32_t>(layer + 0x18, 4);
        space.Put<uint64_t>(list + 2 * 8, anim);
        space.Put<uint64_t>(anim + 8, g.clock);
        space.Put<float>(g.clock + 0x18, 0.25f);
        space.Put<int32_t>(g.deco + 0x24, 3010);
        space.Put<uint32_t>(g.deco + 0x2C, 0x00050002u);
        // Every bone at rest, both arrays in step.
        std::vector<V3> at(b.size());
        for (size_t i = 0; i < b.size(); ++i) {
            at[i] = b[i].at + (b[i].parent >= 0 ? at[static_cast<size_t>(b[i].parent)] : V3{});
            PutQs(g.local + i * 0x30, b[i].at);
            PutQs(g.posed + i * 0x30, at[i]);
        }
        return g;
    }
    // A part is a list of models; `more`: a second one behind it.
    uint64_t Equip(uint64_t model, int part, uint64_t gun, uint64_t more = 0) {
        uint64_t list = 0;
        if (gun) {
            list = Make(0x90);
            space.Put<uint64_t>(list + 8, gun);
            space.Put<uint64_t>(list + 0x10, more);
            space.Put<int32_t>(list + 0x88, more ? 2 : 1);
        }
        space.Put<uint64_t>(model + 0xA8 + static_cast<uint64_t>(part) * 8, list);
        return list;
    }
};

bool Near(V3 a, V3 b, float eps = 1e-4f) { return rv::camwrite::Len(a - b) < eps; }

void TestFind() {
    World w;
    const World::Gun rifle = w.MakeGun("WP_R_1820", kRifle);
    Rigs rigs;
    Finder right(Arm::Right, &rigs), left(Arm::Left, &rigs);
    const Route route;
    Check(!right.Tick(w.m, w.vt, route, 0, 0, 1).ok && right.LastWay().miss == Miss::Player, "no player: nothing, and says so");
    Check(!right.Tick(w.m, w.vt, route, kPlayer, 0, 1).ok && right.LastWay().miss == Miss::NoPart, "an empty hand is no fault");
    w.Equip(kModel, 10, rifle.part);
    Watched r = right.Tick(w.m, w.vt, route, kPlayer, 10020100, 5);
    Check(r.ok && r.generation == 1 && r.weapon == 10020100 && r.bones == 5 && r.tickMs == 5, "the right arm's weapon: found by its place in the AC");
    Check(r.pose == rifle.object + 0x18 && r.object == rifle.object && r.objectVt == w.vt.object && r.poser == rifle.poser && r.local == rifle.local &&
              r.posed == rifle.posed && r.flags == rifle.flags && r.deco == rifle.deco && r.ctrl == rifle.ctrl,
          "every address of it");
    Check(r.rig && r.rig->model == "WP_R_1820" && r.rig->names[2] == "Mag" && r.rig->parents[4] == 3 && Near(r.rig->rest[4].t, {0.6f, 0.2f, 0}),
          "its bones by name, parent and rest place");
    const Rig* first = r.rig;
    r = right.Tick(w.m, w.vt, route, kPlayer, 10020100, 9);
    Check(r.ok && r.generation == 1 && r.tickMs == 9 && r.rig == first, "looked at again: the same generation");
    Check(StillThere(w.m, w.vt, kPlayer, r) && !StillThere(w.m, w.vt, kPlayer2, r) && !StillThere(w.m, w.vt, 0, r), "still there; not another player's");

    // Two arms with one model: the arm comes from the place, not from the name.
    const World::Gun twin = w.MakeGun("WP_R_1820", kRifle);
    w.Equip(kModel, 6, twin.part);
    const Watched l = left.Tick(w.m, w.vt, route, kPlayer, 10020100, 9);
    Check(l.ok && l.pose == twin.object + 0x18 && l.arm == Arm::Left && l.rig == first && right.Now().pose == rifle.object + 0x18,
          "two arms with one model: each its own bones, one description");

    // Another weapon in the same place, and back. The old one's objects still look whole: it only hangs off nobody.
    const World::Gun cannon = w.MakeGun("WP_R_4610", kCannon);
    w.Equip(kModel, 10, cannon.part);
    Check(!StillThere(w.m, w.vt, kPlayer, r), "a weapon that no longer hangs off the player is not there, however whole it looks");
    const Watched c = right.Tick(w.m, w.vt, route, kPlayer, 30010000, 12);
    Check(c.ok && c.generation == 2 && c.bones == 3 && c.rig->model == "WP_R_4610" && first->model == "WP_R_1820",
          "another weapon: a new generation; the old description stays");
    w.Equip(kModel, 10, rifle.part);
    r = right.Tick(w.m, w.vt, route, kPlayer, 10020100, 13);
    Check(r.ok && r.generation == 3 && r.rig == first && rigs.Count() == 2, "back to the first: its own description again, none twice");
    r = right.Tick(w.m, w.vt, route, kPlayer, 10020200, 14);
    Check(r.ok && r.generation == 4 && r.weapon == 10020200, "another id on the same bones: a new generation");

    // The game takes the weapon down: the poser gets its base class's vtable back.
    w.space.Put<uint64_t>(rifle.poser, w.vt.poser + 0x100);
    Check(!StillThere(w.m, w.vt, kPlayer, r), "a poser torn down: not there any more");
    r = right.Tick(w.m, w.vt, route, kPlayer, 10020200, 20);
    Check(!r.ok && right.LastWay().miss == Miss::Poser && r.tickMs == 14, "... lost, and the last good look keeps its time");
    w.space.Put<uint64_t>(rifle.poser, w.vt.poser);
    r = right.Tick(w.m, w.vt, route, kPlayer, 10020200, 21);
    Check(r.ok && r.generation == 5, "found again: a new generation, even at the same place");
    w.space.Put<uint64_t>(rifle.object, 0x1234);
    Check(!StillThere(w.m, w.vt, kPlayer, r) && !right.Tick(w.m, w.vt, route, kPlayer, 10020200, 22).ok && right.LastWay().miss == Miss::Pose,
          "the pose's owner freed: lost");
    w.space.Put<uint64_t>(rifle.object, w.vt.object);

    // The bones move to another array (the game made the pose anew).
    r = right.Tick(w.m, w.vt, route, kPlayer, 10020200, 23);
    const uint64_t other = w.Make(5 * 0x30);
    for (uint64_t i = 0; i < 5; ++i) w.PutQs(other + i * 0x30, kRifle[i].at);
    w.Array(rifle.object + 0x90, other, 5);
    Check(!StillThere(w.m, w.vt, kPlayer, r), "its bones in another array: never the old one again");
    const uint32_t was = r.generation;
    r = right.Tick(w.m, w.vt, route, kPlayer, 10020200, 24);
    Check(r.ok && r.posed == other && r.generation == was + 1, "... and the new one in its place");
    w.Array(rifle.object + 0x90, other, 4);
    Check(!right.Tick(w.m, w.vt, route, kPlayer, 10020200, 25).ok && right.LastWay().miss == Miss::Arrays, "arrays of different lengths: nothing is believed");
    w.Array(rifle.object + 0x90, rifle.posed, 5);

    w.space.Put<uint64_t>(rifle.deco + 0x10, 0);
    Check(!right.Tick(w.m, w.vt, route, kPlayer, 10020200, 26).ok && right.LastWay().miss == Miss::NoPoser, "no poser at all: a weapon without moving bones");
    w.space.Put<uint64_t>(rifle.deco + 0x10, rifle.poser);

    // Another sortie: another player, another AC, new objects.
    const World::Gun anew = w.MakeGun("WP_R_1820", kRifle);
    w.Equip(kModel2, 10, anew.part);
    const Watched s = right.Tick(w.m, w.vt, route, kPlayer2, 10020100, 30);
    Check(s.ok && s.player == kPlayer2 && s.pose == anew.object + 0x18 && s.rig == first, "another sortie: found from its own player");
    Check(!right.Tick(w.m, w.vt, route, 0, 0, 31).ok, "... and gone with it");

    w.Equip(kModel2, 10, 0);
    w.Equip(kModel2, 11, anew.part);
    Check(right.Tick(w.m, w.vt, route, kPlayer2, 10020100, 32).ok, "a weapon in RightHand1 is the right arm's too");

    // Two models in one part: the first has no moving bones, the second is the weapon.
    const World::Gun plain = w.MakeGun("WP_A_9900", kCannon);
    w.space.Put<uint64_t>(plain.part + 0x190, 0);
    const uint64_t list = w.Equip(kModel2, 10, plain.part, anew.part);
    const Watched two = right.Tick(w.m, w.vt, route, kPlayer2, 10020100, 32);
    Check(two.ok && two.part == anew.part && StillThere(w.m, w.vt, kPlayer2, two), "two models in one part: the one with moving bones");
    w.space.Put<int32_t>(list + 0x88, 1);
    Check(!StillThere(w.m, w.vt, kPlayer2, two) && !right.Tick(w.m, w.vt, route, kPlayer2, 10020100, 32).ok && right.LastWay().miss == Miss::NoPoser,
          "... and when the list has it no more, it is gone, though its pointer still stands there");
    w.space.Put<int32_t>(list + 0x88, 77);
    Check(!right.Tick(w.m, w.vt, route, kPlayer2, 10020100, 32).ok && right.LastWay().miss == Miss::Part, "a list that is none: not believed");
    w.Equip(kModel2, 10, anew.part);
    Check(right.Tick(w.m, w.vt, route, kPlayer2, 10020100, 32).ok, "and back");

    w.space.regions[0].readable = false;
    w.space.now += 1000;
    Check(!right.Tick(w.m, w.vt, route, kPlayer2, 10020100, 33).ok, "unreadable memory: lost, no harm");
}

void TestSearch() {
    World w;
    const World::Gun g = w.MakeGun("WP_R_1820", kRifle);
    w.Equip(kModel, 10, g.part);
    // Every offset another one: the model at +0x4A00, the holder at +0x240, the data at its +0x08, the poser at +0x30.
    w.space.Put<uint64_t>(kPlayer + 0x47F8, 0);
    w.space.Put<uint64_t>(kPlayer + 0x4A00, kModel);
    w.space.Put<uint64_t>(g.part + 0x190, 0);
    w.space.Put<uint64_t>(g.part + 0x240, g.holder);
    w.space.Put<uint64_t>(g.holder, 0);
    w.space.Put<uint64_t>(g.holder + 8, g.deco);
    w.space.Put<uint64_t>(g.deco + 0x10, 0);
    w.space.Put<uint64_t>(g.deco + 0x30, g.poser);
    Rigs rigs;
    Finder right(Arm::Right, &rigs);
    Route route;
    Check(!right.Tick(w.m, w.vt, route, kPlayer, 1, 1).ok && right.LastWay().miss == Miss::Model && WorthASearch(right.LastWay().miss), "wrong offsets: not found");
    std::string said;
    Check(Search(w.m, w.vt, kPlayer, 10, &route, &said) && route.model == 0x4A00 && route.steps == 3 && route.poser[0] == 0x240 && route.poser[1] == 8 &&
              route.poser[2] == 0x30 && !route.Known(),
          "looked for near by: the way is found by the classes");
    std::printf("      %s\n", said.c_str());
    const Watched r = right.Tick(w.m, w.vt, route, kPlayer, 1, 2);
    Check(r.ok && r.pose == g.object + 0x18 && !r.deco && StillThere(w.m, w.vt, kPlayer, r), "... and taken from then on, by StillThere too");
    w.space.Put<uint64_t>(g.deco + 0x30, 0);
    said.clear();
    Check(!Search(w.m, w.vt, kPlayer, 10, &route, &said) && said.find("no poser") != std::string::npos, "not there at all: says what is missing");
    w.Equip(kModel, 10, 0);
    w.Equip(kModel, 20, g.part);
    said.clear();
    Check(!Search(w.m, w.vt, kPlayer, 10, &route, &said) && said.find("+0x148") != std::string::npos, "the hand's place empty: says where parts are");
    Check(PartsLine(w.m, w.vt, route, kPlayer).find("20 LeftBack") != std::string::npos, "the AC's parts in one line");
}

void TestBones() {
    World w;
    const World::Gun g = w.MakeGun("WP_R_1820", kRifle);
    w.Equip(kModel, 10, g.part);
    Rigs rigs;
    Finder right(Arm::Right, &rigs);
    const Watched r = right.Tick(w.m, w.vt, {}, kPlayer, 1, 1);
    std::printf("      %s\n", PartsLine(w.m, w.vt, {}, kPlayer).c_str());
    RawPose raw;
    Check(ReadRaw(w.m, r, &raw), "a pose read whole");
    Bones b = Decode(raw, r.rig->parents);
    Check(b.unread == 0 && b.hidden == 0 && b.dirty == 0 && Near(b.model[2].t, {0.5f, -0.3f, 0}), "every bone in the model's own space");
    // The cover moves in its local place only; its model place, and its tip's, are out of date.
    w.PutQs(g.local + 3 * 0x30, {0.3f, 0.5f, 0});
    w.space.Put<uint32_t>(g.flags + 3 * 4, bd::kBoneModelDirty);
    w.space.Put<uint32_t>(g.flags + 4 * 4, bd::kBoneModelDirty | bd::kBoneLocalDirty);
    ReadRaw(w.m, r, &raw);
    b = Decode(raw, r.rig->parents);
    Check(Near(b.model[3].t, {0.4f, 0.5f, 0}) && Near(b.model[4].t, {0.6f, 0.5f, 0}) && b.dirty == 0x18, "out of date: worked out from the parent's place");
    // The magazine hidden by its scale; a bone that is no transform, and its child.
    w.PutQs(g.posed + 2 * 0x30, {0.5f, -0.3f, 0}, 0);
    w.space.Put<float>(g.local + 3 * 0x30, std::nanf(""));
    ReadRaw(w.m, r, &raw);
    b = Decode(raw, r.rig->parents);
    Check(b.hidden == 4 && Near(b.model[2].t, {0.5f, -0.3f, 0}), "a scale of 0: hidden, and its place kept");
    Check(b.unread == 0x18, "a bone that cannot be read says so, and so does what hangs on it");
    w.PutQs(g.posed + 2 * 0x30, {0.5f, -0.3f, 0}, 0.02f);
    ReadRaw(w.m, r, &raw);
    Check(Decode(raw, r.rig->parents).hidden == 4, "a scale of 0.02, as PartHold writes it: hidden too");
    Check(Decode(raw, {-1}).unread == 0x1F, "parents of another weapon: nothing is read");

    AnimNow a = ReadAnim(w.m, r.deco, r.ctrl);
    Check(a.First() == 1 && a.id[1] == 3010 && std::fabs(a.time[1] - 0.25f) < 1e-6f && a.id[0] == -1, "the weapon's own animation and its clock");
    w.space.Put<uint32_t>(g.deco + 0x2C, 0x00050009u);
    a = ReadAnim(w.m, r.deco, r.ctrl);
    Check(a.id[1] == 3010 && a.time[1] == -1, "a handle past the end: no clock");
    Check(ReadAnim(w.m, 0, 0).First() == -1, "no data: no animation");
    Check(AnimData(w.m, kHeap + 0x90000).find("not where") != std::string::npos, "an animation without data says so");

    // Where the model stands in the hand.
    struct Sixteen {
        float f[16];
    };
    w.space.Put(g.place + 0xA0, Sixteen{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 10, 20, 30, 1}});
    bd::Xf at;
    Check(ReadPlace(w.m, w.vt, r.part, &at) && Near(at.t, {10, 20, 30}), "the model's matrix in the world");
    Measure meet, off, loose;
    bd::Xf bone;
    bone.t = {10.003f, 20, 30};
    int n = 0;
    while (n < 100 && !meet.Tick(bone, at)) ++n;
    Check(meet.Done() && meet.Fits() && Near(meet.Result().t, {}, 1e-9f) && n == Measure::kEnough, "a model in its weapon bone's own place: exactly none off");
    bone.t = {9, 20, 30};
    for (n = 0; n < 100 && !off.Tick(bone, at); ++n) {}
    Check(off.Fits() && Near(off.Result().t, {1, 0, 0}, 1e-3f), "one a metre off: that metre");
    for (n = 0; n < 100; ++n) {
        bone.t.x = 9 + 0.05f * static_cast<float>(n);
        loose.Tick(bone, at);
    }
    Check(!loose.Done(), "an arm that moves is not measured");
    Check(loose.Why() == NoMeasure::Moves && loose.WhyText().find("still at only 0 of 100 looks") != std::string::npos, "... and it says that it moved");
    Measure slow;   // a hand that is still for a moment now and then: the moments add up, whatever is said meanwhile
    for (n = 0; n < 200 && !slow.Done(); ++n) {
        bone.t.x = n % 5 < 2 ? 9.0f : 9 + 0.05f * static_cast<float>(n % 5);
        slow.Tick(bone, at);
        if (n == 50) slow.CountAnew();
    }
    Check(slow.Done() && slow.Fits() && n > 90 && Near(slow.Result().t, {1, 0, 0}, 1e-3f), "still for a moment now and then: measured in the end");
    Measure torn, blind, distant;
    for (n = 0; n < 100; ++n) {   // still for ten looks, then a hand's width further
        bone.t.x = 9 + 0.1f * static_cast<float>(n / 10);
        torn.Tick(bone, at);
    }
    Check(!torn.Done() && torn.Why() == NoMeasure::Disagrees && torn.WhyText().find("9 times, 90 of 100") != std::string::npos,
          "still looks that do not agree: it says so, with the last");
    for (n = 0; n < 5; ++n) blind.Failed(n < 2 ? NoMeasure::Pose : NoMeasure::Bone);
    blind.Tick(bone, at);
    Check(blind.Tries() == 6 && blind.Why() == NoMeasure::Bone && blind.WhyText().find("weapon bone") != std::string::npos,
          "looks that could not be read: the commonest reason");
    bone.t.x = 5;
    for (n = 0; n < 100 && !distant.Tick(bone, at); ++n) {}
    Check(distant.Done() && !distant.Fits() && distant.Why() == NoMeasure::Far && distant.WhyText().find("(5.000, 0.000, 0.000)") != std::string::npos,
          "a weapon metres from the hand is not taken, and it says how far");
    right.Measured(off.Result());
    const Watched measured = right.Now();
    Check(measured.generation == r.generation + 1 && measured.rig->measured && !r.rig->measured && Near(measured.rig->toWeapon.t, {1, 0, 0}, 1e-3f),
          "measured: a new generation; the old description is not changed");
    w.Equip(kModel, 10, 0);
    right.Tick(w.m, w.vt, {}, kPlayer, 1, 2);
    w.Equip(kModel, 10, g.part);
    Check(right.Tick(w.m, w.vt, {}, kPlayer, 1, 3).rig == measured.rig, "the same weapon again: measured only once");
}

void TestSettle() {
    Settle s;
    auto pose = [](int v) {
        RawPose r;
        r.bones = 1;
        r.bytes.assign(100, static_cast<uint8_t>(v));
        return r;
    };
    double at = 0;
    RawPose r = pose(1);
    Check(s.Tick(0.000, &r, &at) == Settle::Is::Nothing, "a new pose: seen once is not yet one");
    r = pose(1);
    Check(s.Tick(0.002, &r, &at) == Settle::Is::Moved && at == 0.0, "... seen twice it is, from when it was first seen");
    r = pose(1);
    Check(s.Tick(0.004, &r, &at) == Settle::Is::Nothing, "the same again: no new frame");
    r = pose(1);
    Check(s.Tick(0.020, &r, &at) == Settle::Is::Still, "... but now and then one that says so");
    r = pose(2);
    s.Tick(0.022, &r, &at);
    r = pose(3);
    Check(s.Tick(0.024, &r, &at) == Settle::Is::Nothing, "a frame half written: waited for");
    r = pose(3);
    Check(s.Tick(0.026, &r, &at) == Settle::Is::Moved && at == 0.024 && s.Pose().bytes[0] == 3, "... and the whole one taken");
    int moved = 0;
    for (int i = 0; i < 100; ++i) {
        r = pose(10 + i);
        moved += s.Tick(0.03 + 0.002 * i, &r, &at) == Settle::Is::Moved;
    }
    Check(moved >= 10, "a pose that never holds still is taken all the same");
}

// The rifle's reload as run68's picture has it: the magazine falls, the cover springs up, a new one comes, the cover goes down.
struct Game {
    Rig rig;
    uint32_t generation = 7;
    uint32_t weapon = 10020100;
    double t = 100;
    std::vector<Cut> cuts;
    std::vector<Frame> file;
    int began = 0;
    Cutter cutter{Arm::Right};
    Gate gate;
    Bones last;
    bool have = false, noRig = false;

    Game() {
        rig.model = "WP_R_1820";
        for (const Bone& b : kRifle) {
            rig.names.push_back(b.name);
            rig.parents.push_back(static_cast<int16_t>(b.parent));
            bd::Xf x;
            x.t = b.at + (b.parent >= 0 ? rig.rest[static_cast<size_t>(b.parent)].t : V3{});
            rig.rest.push_back(x);
        }
    }
    // `share`: of the reload's way; 0 and 1: at rest.
    Bones At(float share) const {
        Bones b;
        b.model = rig.rest;
        auto bump = [&](float from, float to, float fade) {
            if (share <= from || share >= to) return 0.0f;
            return std::min({1.0f, (share - from) / fade, (to - share) / fade});
        };
        b.model[2].t.y -= 0.6f * bump(0.05f, 0.6f, 0.1f);
        if (share > 0.25f && share < 0.45f) b.hidden |= 4;
        const float up = 0.15f * bump(0.1f, 0.9f, 0.08f);
        b.model[3].t.y += up;
        b.model[4].t.y += up;
        return b;
    }
    void Step(int rounds, bool active, float elapsed, float total, float share, bool ours = false, int aside = 0) {
        Frame f;
        f.t = t;
        f.rig = noRig ? nullptr : &rig;
        f.generation = generation;
        f.count.ok = true;
        f.count.weapon = weapon;
        f.count.rounds = rounds;
        f.count.aside = aside;
        f.count.active = active;
        f.count.elapsed = active ? elapsed : 0;
        f.count.total = active ? total : 0;
        f.count.ours = ours;
        f.anim.id[1] = active ? 3010 : -1;
        f.anim.time[1] = active ? elapsed : -1;
        f.bones = At(share);
        const bool moved = have && Moved(f.bones, last) > Cutter::kStillMove;
        f.still = !moved;
        last = f.bones;
        have = true;
        Cut c;
        const bool done = cutter.Tick(f, &c);
        if (cutter.Began()) ++began;
        if (gate.Tick(f, moved)) file.push_back(f);
        if (done) cuts.push_back(std::move(c));
        t += 1.0 / 60;
    }
    void Rest(double seconds, int rounds) {
        for (double e = 0; e < seconds; e += 1.0 / 60) Step(rounds, false, 0, 0, 0);
    }
    void Reload(float total, float until = 1, int aside = 0, bool ours = false) {
        for (float e = 0; e < total * until; e += 1.0f / 60) Step(0, true, e, total, e / total, ours, aside);
    }
    // The count stands at `at` of 2 s for `seconds`, and so do the bones.
    void Held(float at, float seconds) {
        for (float e = 0; e < seconds; e += 1.0f / 60) Step(0, true, at, 2, at / 2);
    }
};

void TestTrack() {
    Game g;
    g.Rest(1, 1);
    g.Reload(2);
    g.Rest(1, 30);
    Check(g.cuts.size() == 1 && g.began == 1, "one reload: one track");
    if (g.cuts.empty()) return;
    const Cut& c = g.cuts[0];
    const PartTrack& t = c.track;
    Check(c.whole && c.FromEmpty() && c.Loaded() && c.roundsAfter == 30 && c.number == 1, "it starts at 0 rounds and ends loaded");
    Check(t.model == "WP_R_1820" && t.arm == Arm::Right && t.weapon == 10020100 && t.seconds == 2 && t.names.size() == 5 && t.parents[4] == 3 && t.rest.size() == 5 &&
              !t.ours,
          "whose it is, and what it is made of");
    Check(t.sample.front().at < -0.05f && t.sample.front().at >= -0.14f && t.sample.front().count == -1, "it begins a little before the reload");
    Check(t.sample.back().at > 1.09f && t.sample.back().at < 1.2f, "and ends when the gun has been still for a tenth of it");
    bool rising = true, counted = true;
    int gone = 0;
    for (size_t i = 0; i < t.sample.size(); ++i) {
        const TrackSample& s = t.sample[i];
        rising &= i == 0 || s.at > t.sample[i - 1].at;
        if (s.at > 0.001f && s.at < 0.98f) counted &= std::fabs(s.count - s.at) < 0.01f;
        gone += s.hidden == 4;
    }
    Check(rising && counted && t.sample.size() > 130, "one sample a frame, the time rising, the game's count beside it");
    Check(gone > 15, "the magazine hidden for a while says so");
    const std::vector<Mover> m = Movers(t);
    Check(m.size() == 2 && m[0].bone == 2 && std::fabs(m[0].reach - 0.6f) < 0.02f && m[1].bone == 3 && m[1].back > 1.7f && m[1].back < 1.85f && m[0].hides,
          "what moved by itself: the magazine and the cover, not the cover's tip");
    for (const Mover& x : m) std::printf("      %s\n", MoverLine(t, x).c_str());
    Check(c.clock.anim == 3010 && c.clock.frames > 100 && std::fabs(c.clock.countHigh) < 1e-4f, "the animation's clock against the count");
    std::printf("      %s\n", ClockLine(c.clock).c_str());
    Check(g.file.size() > 130 && g.file.size() < 170 && g.file.front().count.active, "the file: the reload and half a second more");

    // The model stands a metre off its weapon bone: the track is in the bone's frame.
    g.rig.toWeapon.t = {1, 0, 0};
    g.generation = 8;
    g.Rest(0.5, 1);
    g.Reload(2);
    g.Rest(1, 30);
    Check(g.cuts.size() == 2 && Near(g.cuts[1].track.rest[1].t, {1.1f, 0, 0}) && Near(g.cuts[1].track.sample[0].bone[1].t, {1.1f, 0, 0}),
          "a track is in the weapon bone's frame");
    Check(!g.cuts[1].track.measured && Near(g.cuts[1].track.toWeapon.t, {1, 0, 0}) && g.cuts[1].track.left == 0, "... it says how the model stood");
    g.rig.measured = true;
    g.generation = 9;
    g.Rest(0.5, 0);
    g.Reload(2);
    g.Rest(1, 30);
    Check(g.cuts.size() == 3 && g.cuts[2].track.measured && g.cuts[2].track.left == 0, "measured, and from empty: the track says both");
    // A weapon without a description after one with: nothing of the last one's is left in it.
    g.noRig = true;
    g.generation = 10;
    g.Rest(0.5, 0);
    g.Reload(2);
    g.Rest(1, 30);
    Check(g.cuts.size() == 4 && !g.cuts[3].track.measured && Near(g.cuts[3].track.toWeapon.t, {}) && Near(g.cuts[3].track.sample[0].bone[1].t, {0.1f, 0, 0}),
          "no description: the model's own space, not the last weapon's place");
}

void TestTrackEnds() {
    {
        Game g;
        g.Rest(1, 12);
        g.Reload(2, 1, 12);
        g.Rest(1, 30);
        Check(g.cuts.size() == 1 && !g.cuts[0].FromEmpty() && g.cuts[0].roundsBefore == 12 && g.cuts[0].track.left == 12 && g.cuts[0].Loaded(), "a reload with rounds left says so");
    }
    {
        Game g;
        g.Rest(1, 1);
        g.Reload(2, 0.5f);
        g.weapon = 30010000;
        g.generation = 8;
        g.Rest(1, 5);
        Check(g.cuts.size() == 1 && !g.cuts[0].whole && g.cuts[0].track.sample.back().weapon == 30010000 && std::strstr(g.cuts[0].how, "weapon"),
              "the weapon changed in it: broken off, and the track says so");
        g.Reload(2);
        g.Rest(1, 5);
        Check(g.cuts.size() == 2 && g.cuts[1].whole && g.cuts[1].track.weapon == 30010000, "the next one is good again");
    }
    {
        // Held 0.75 s before its end for a second, then let go: the count stands, the time runs on.
        Game g;
        g.Rest(1, 1);
        g.Reload(2, 0.625f);
        g.Held(1.25f, 1);
        g.Rest(1, 30);
        Check(g.cuts.size() == 1 && g.cuts[0].whole && g.cuts[0].track.sample.back().at > 1.1f, "a reload held for a second: one good track");
        bool stood = false;
        for (const TrackSample& s : g.cuts[0].track.sample) stood |= s.at > 0.95f && s.at < 1.1f && std::fabs(s.count - 0.625f) < 1e-3f;
        Check(stood, "... in which the count stands while the time runs");
        std::printf("      %s\n", ClockLine(g.cuts[0].clock).c_str());
        const size_t before = g.file.size();
        g.Reload(2, 0.625f);
        g.Held(1.25f, 20);
        Check(g.cuts.size() == 2 && !g.cuts[1].whole && g.cuts[1].track.sample.back().at < 2.6f, "held for long: cut at 2.5 times its length");
        Check(g.file.size() - before < 75 + 62 + 200, "... and the file grows by ten frames a second, not sixty");
        g.Rest(1, 30);
        Check(g.cuts.size() == 2, "its end is no reload of its own");
    }
    {
        Game g;
        g.Rest(1, 1);
        g.Reload(2, 1, 0, true);
        g.Rest(1, 30);
        Check(g.cuts.size() == 1 && g.cuts[0].track.ours && !g.cuts[0].whole, "bones we moved ourselves: marked, never the game's own");
    }
    {
        Game g;
        g.Rest(1, 1);
        g.Reload(2, 0.5f);
        Cut c;
        Check(!g.cutter.Lost(g.t + 0.05, "gone", &c) && g.cutter.Lost(g.t + 0.5, "gone", &c) && !c.whole && !c.track.sample.empty() && !g.cutter.Running(),
              "the weapon gone in it: broken off after a quarter second, not at a blink");
        Check(!g.cutter.Lost(g.t + 1, "gone", &c), "... once");
    }
    {
        // Found in the middle of a reload; then the next one right after it.
        Game g;
        for (float e = 1; e < 2; e += 1.0f / 60) g.Step(0, true, e, 2, e / 2);
        g.Rest(0.05, 1);
        g.Reload(2);
        g.Rest(1, 1);
        Check(g.cuts.size() == 2 && !g.cuts[0].began && !g.cuts[0].whole && g.cuts[1].began && g.cuts[1].whole,
              "one whose beginning was missed is not whole; the next, right behind it, is");
    }
}

void TestLines() {
    Words w = ParseWords("\xEF\xBB\xBFhold on\r\nParts Trace  # the bones\r\nmesh on\n");
    Check(w.trace && !w.off, "`parts trace`, with a comment, in any case");
    w = ParseWords("parts off\nparts trace\n");
    Check(w.trace && w.off, "`parts off` leaves the trace");
    w = ParseWords("parts trace\nparts write off\nparts test off\n");
    Check(w.trace && !w.off, "`parts write off` and `parts test off` are another piece's words");
    Check(ParseWords("parts off\nparts write on\nparts test on\n").off && !ParseWords("parts off\nparts on\n").off, "... and so are their `on`");
    Check(!ParseWords("parts trace\nparts trace off\n").trace, "`parts trace off`");
    Check(ParseWords("off\n").off && !ParseWords("# parts trace\nparts\n").trace && !ParseWords("").off, "the file's own `off`; a comment is none");

    Game g;
    g.Step(0, true, 0.5f, 2, 0.3f);
    Check(g.file.size() == 1, "the file: from a reload's first frame");
    if (g.file.empty()) return;
    std::string csv;
    CsvFrame(g.file[0], Arm::Right, 3, &csv);
    std::printf("%s%s", kCsvHead, csv.c_str());
    auto count = [](const std::string& s, char c) { return std::count(s.begin(), s.end(), c); };
    const std::string line = csv.substr(0, csv.find('\n'));
    Check(count(line, ',') == count(kCsvHead, ',') && count(csv, '\n') == 5, "the file: as many columns as its head, a line a bone");
    Check(line.find(",R,3,10020100,0,0,1,0.5000,2.0000,0,0,3010,0.5000,0,WP_R_1820,") != std::string::npos, "... with the count, the animation and the bone's name");
    const size_t mag = csv.find(",2,Mag,0.50000,");
    Check(mag != std::string::npos && csv.substr(mag, csv.find('\n', mag) - mag).ends_with(",12"), "... and that the magazine is hidden, in a frame in which nothing moved");
    const std::string rig = CsvRig(g.rig, Arm::Right, 10020100);
    std::printf("%s", rig.c_str());
    Check(rig.find("# R 10020100 WP_R_1820: 5 bones") == 0 && rig.find(" 2 Mag under 1 Body, at rest (0.500, -0.300, 0.000) <- a magazine?") != std::string::npos,
          "a weapon at first sight");
    // A turned bone comes out as the quaternion it went in as.
    Frame f = g.file[0];
    const float half = 0.3f;
    f.bones.model[1] = bd::FromQs({{1, 2, 3}, {0, 0, std::sin(half), std::cos(half)}, {2, 2, 2}});
    csv.clear();
    CsvFrame(f, Arm::Right, 3, &csv);
    Check(csv.find("1,Body,1.00000,2.00000,3.00000,0.00000,0.00000,0.29552,0.95534,2.0000,2.0000,2.0000,") != std::string::npos, "a turned bone's quaternion and scale");
}

}  // namespace

int main() {
    TestFind();
    TestSearch();
    TestBones();
    TestSettle();
    TestTrack();
    TestTrackEnds();
    TestLines();
    if (bridgetest::g_failures) std::printf("\n%d FAILED\n", bridgetest::g_failures);
    else std::printf("\nall ok\n");
    return bridgetest::g_failures ? 1 : 0;
}
