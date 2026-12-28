// M3, the AC's eyes: finding the player AC's bones over the bridge's fake memory (src/body/Havok.h,
// src/body/BodyFind.h): the player through WorldChrMan (and by scan), RTTI names, debug names, the walk
// (not into another character), the Havok skeleton's parse (offset tried, owned-string bit, tree check),
// the placement's objects, the pose buffers (model, local and world space; rest copies left out) and
// the anchor read through the paths (placement x pose, or the rest pose), refused when an object
// changes. Run:
//   build\bin\body_find_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "body/BodyFind.h"
#include "bridge_fake.h"

using namespace rv::body;
using namespace rv::bridge;
using bridgetest::Check;

namespace {

bool Near(V3 a, V3 b, float eps = 1e-3f) { return rv::camwrite::Len(a - b) < eps; }

Quat AxisAngle(V3 axis, float deg) {
    const float h = deg * 0.008726646f, s = std::sin(h);
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(h)};
}

struct Heap {
    bridgetest::FakeSpace& space;
    uint64_t next;
    uint64_t Alloc(size_t n) {
        const uint64_t a = next;
        next += (n + 0x3F) & ~0x3Full;
        return a;
    }
    uint64_t Str(const char* s) {
        const uint64_t a = Alloc(std::strlen(s) + 1);
        for (size_t i = 0; s[i]; ++i) space.Put<char>(a + i, s[i]);
        space.Put<char>(a + std::strlen(s), 0);
        return a;
    }
    uint64_t WStr(const char* s) {
        const uint64_t a = Alloc((std::strlen(s) + 1) * 2);
        for (size_t i = 0; s[i]; ++i) space.Put<uint16_t>(a + i * 2, static_cast<uint16_t>(s[i]));
        space.Put<uint16_t>(a + std::strlen(s) * 2, 0);
        return a;
    }
    void Qs(uint64_t at, V3 t, Quat q) {
        const float f[12] = {t.x, t.y, t.z, 0, q.x, q.y, q.z, q.w, 1, 1, 1, 0};
        for (int i = 0; i < 12; ++i) space.Put<float>(at + i * 4, f[i]);
    }
    void Mat(uint64_t at, const Xf& x) {
        const float f[16] = {x.r0.x, x.r0.y, x.r0.z, 0, x.r1.x, x.r1.y, x.r1.z, 0,
                             x.r2.x, x.r2.y, x.r2.z, 0, x.t.x,  x.t.y,  x.t.z,  1};
        for (int i = 0; i < 16; ++i) space.Put<float>(at + i * 4, f[i]);
    }
};

// The AC's (small) skeleton: names, parents, rest offsets.
const char* kNames[] = {"Root", "Pelvis", "Spine1", "Neck", "Head", "L_ArmJoint", "L_Hand", "L_Finger1"};
const int16_t kParents[] = {-1, 0, 1, 2, 3, 2, 5, 6};
const V3 kRest[] = {{0, 0, 0}, {0, 3, 0}, {0, 1.5f, 0}, {0, 1.2f, 0.1f}, {0, 0.6f, 0.2f}, {1.4f, 1, 0}, {0, -2, 0}, {0, -0.3f, 0.1f}};
constexpr int kN = 8;

}  // namespace

int main() {
    const ImageLayout img = bridgetest::Ac6Layout();
    const uintptr_t B = img.base;
    bridgetest::FakeSpace space;
    space.Add(B + 0x3800000, 0x600000, true, false, false);  // .rdata: the vtables, RTTI locators
    space.Add(B + 0x4E00000, 0x20000, true, true, false);    // .data: WorldChrMan's slot, type descriptors
    const uint64_t heapBase = 0x2A000000000ull;
    space.Add(heapBase, 0x80000, true, true, false);
    Memory m(&space, img);
    Heap h{space, heapBase + 0x100};

    AddressTable t;
    t.knownBuild = true;
    t.base = B;
    for (auto [a, rva] : {std::pair{Addr::WorldChrMan, rva1900::kWorldChrMan}, std::pair{Addr::WorldChrManVtable, rva1900::kWorldChrManVtable},
                          std::pair{Addr::PlayerInsVtable, rva1900::kPlayerInsVtable},
                          std::pair{Addr::HkaSkeletonVtable, rva1900::kHkaSkeletonVtable}}) {
        t.at[static_cast<int>(a)].state = AddrState::Ok;
        t.at[static_cast<int>(a)].rva = rva;
    }
    const uint64_t wcmVt = B + rva1900::kWorldChrManVtable, playerVt = B + rva1900::kPlayerInsVtable,
                   skelVt = B + rva1900::kHkaSkeletonVtable;
    const uint64_t modelVt = B + 0x3900000, otherVt = B + 0x3900100;

    // RTTI for the model's vtable: [vt - 8] -> locator {1, 0, 0, type descriptor RVA, ...}; the
    // descriptor's name at +0x10.
    const uint64_t col = B + 0x3A00000, td = B + 0x4E10000;
    space.Put<uint64_t>(modelVt - 8, col);
    space.Put<uint32_t>(col, 1);
    space.Put<uint32_t>(col + 12, static_cast<uint32_t>(td - B));
    const char* mangled = ".?AVCSModelIns@CS@@";
    for (size_t i = 0; i <= std::strlen(mangled); ++i) space.Put<char>(td + 0x10 + i, mangled[i]);

    // ---- The objects ----
    const uint64_t wcm = h.Alloc(kWorldChrManSize);
    space.Put<uint64_t>(B + rva1900::kWorldChrMan, wcm);
    space.Put<uint64_t>(wcm, wcmVt);
    const uint64_t player = h.Alloc(0x2000);
    space.Put<uint64_t>(player, playerVt);
    space.Put<uint64_t>(wcm + layout::kWorldChrManPlayer, player);
    space.Put<uint64_t>(player + 0x08, wcm);  // a pointer back to the manager: not walked through

    // Another character next to the player, with its own skeleton: not walked into.
    const uint64_t other = h.Alloc(0x100), otherSkel = h.Alloc(0x100);
    space.Put<uint64_t>(other, playerVt);
    space.Put<uint64_t>(other + 0x10, otherSkel);
    space.Put<uint64_t>(otherSkel, skelVt);
    space.Put<uint64_t>(player + 0x30, other);

    // player +0x190 -> a bag without a vtable -> +0x10 the model (vtable, RTTI) -> its skeleton, poses.
    const uint64_t bag = h.Alloc(0x100), model = h.Alloc(0x400);
    space.Put<uint64_t>(player + 0x190, bag);
    space.Put<uint64_t>(bag, heapBase + 0x40);  // a first word that is a heap pointer: no vtable
    space.Put<uint64_t>(bag + 0x10, model);
    space.Put<uint64_t>(model, modelVt);
    space.Put<uint64_t>(model + 0x48, h.WStr("CSModelIns(c0000).m_locatePose"));

    // The skeleton: vtable, refcount, m_name at +0x10, the arrays from +0x18.
    const uint64_t skel = h.Alloc(0x100);
    space.Put<uint64_t>(model + 0x20, skel);
    space.Put<uint64_t>(skel, skelVt);
    space.Put<uint64_t>(skel + 0x10, h.Str("c0000") | 1);  // an owned hkStringPtr: low bit set
    const uint64_t par = h.Alloc(kN * 2), bones = h.Alloc(kN * 16), ref = h.Alloc(kN * kQsSize);
    for (int i = 0; i < kN; ++i) {
        space.Put<int16_t>(par + i * 2, kParents[i]);
        space.Put<uint64_t>(bones + i * 16, h.Str(kNames[i]) | (i == 2 ? 1 : 0));
        h.Qs(ref + i * kQsSize, kRest[i], {});
    }
    auto putArray = [&](uint64_t at, uint64_t data, int32_t n) {
        space.Put<uint64_t>(at, data);
        space.Put<int32_t>(at + 8, n);
        space.Put<uint32_t>(at + 12, 0x80000000u | static_cast<uint32_t>(n));
    };
    putArray(skel + 0x18, par, kN);
    putArray(skel + 0x28, bones, kN);
    putArray(skel + 0x38, ref, kN);

    // The pose: local transforms (the root turned 30 deg), composed to model space; the model placed
    // in the world at (200, 5, -40), turned 90 deg.
    std::vector<Xf> local(kN), modelPose(kN);
    for (int i = 0; i < kN; ++i) local[i] = FromQs({kRest[i], i == 0 ? AxisAngle({0, 1, 0}, 30) : Quat{}, {1, 1, 1}});
    for (int i = 0; i < kN; ++i) ModelFromLocal(local, std::vector<int16_t>(kParents, kParents + kN), i, &modelPose[i]);
    const uint64_t poseModel = h.Alloc(kN * kQsSize), poseLocal = h.Alloc(kN * kQsSize);
    for (int i = 0; i < kN; ++i) {
        h.Qs(poseModel + i * kQsSize, modelPose[i].t, i == 0 ? AxisAngle({0, 1, 0}, 30) : AxisAngle({0, 1, 0}, 30));
        h.Qs(poseLocal + i * kQsSize, kRest[i], i == 0 ? AxisAngle({0, 1, 0}, 30) : Quat{});
    }
    putArray(model + 0x60, poseModel, kN);
    // The same pose as a local buffer, one level deeper: found, ranked below the model-space one.
    const uint64_t anim = h.Alloc(0x100);
    space.Put<uint64_t>(model + 0x70, anim);
    space.Put<uint64_t>(anim, heapBase + 0x80);
    putArray(anim + 0x20, poseLocal, kN);
    // The skeleton's own reference pose, pointed at from the model too: never a candidate.
    putArray(model + 0x80, ref, kN);
    // The placement, 16-aligned in the model.
    Xf place;
    place.r0 = {0, 0, -1};
    place.r2 = {1, 0, 0};
    place.t = {200, 5, -40};
    h.Mat(model + 0x100, place);
    // The AC's "physics module": its own vtable, two steps in (player +0x320 -> a bag -> +0x8), its position
    // at +0x70 and a yaw quaternion (90 deg) at +0x50: where the placement search would find it.
    const uint64_t moduleVt = B + 0x3900200;
    const uint64_t modBag = h.Alloc(0x100), module = h.Alloc(0x200);
    space.Put<uint64_t>(player + 0x320, modBag);
    space.Put<uint64_t>(modBag, heapBase + 0xC0);
    space.Put<uint64_t>(modBag + 0x8, module);
    space.Put<uint64_t>(module, moduleVt);
    const Quat yaw90 = AxisAngle({0, 1, 0}, 90);
    for (int i = 0; i < 4; ++i) space.Put<float>(module + 0x50 + i * 4, (&yaw90.x)[i]);
    for (int i = 0; i < 3; ++i) space.Put<float>(module + 0x70 + i * 4, (&place.t.x)[i]);
    // A copy of the reference pose (not the skeleton's own array): left out as a rest copy. And the
    // pose in the world (placement x model) in another array.
    const uint64_t restCopy = h.Alloc(kN * kQsSize), poseWorld = h.Alloc(kN * kQsSize);
    for (int i = 0; i < kN; ++i) {
        h.Qs(restCopy + i * kQsSize, kRest[i], {});
        h.Qs(poseWorld + i * kQsSize, Apply(place, modelPose[i].t), {});
    }
    putArray(model + 0x90, restCopy, kN);
    putArray(model + 0xA0, poseWorld, kN);

    // ---- 1. The player ----
    PlayerFind pf = FindPlayer(m, t);
    Check(pf.ok() && pf.player == player && pf.offset == layout::kWorldChrManPlayer && !pf.byScan,
          "player: [WorldChrMan] + 0xA5A0, PlayerIns' vtable");
    space.Put<uint64_t>(wcm + layout::kWorldChrManPlayer, 0);
    space.Put<uint64_t>(wcm + 0x6390, player);
    pf = FindPlayer(m, t);
    Check(pf.ok() && pf.player == player && pf.offset == 0x6390 && pf.byScan, "player: found by the scan at +0x6390");
    space.Put<uint64_t>(wcm + 0x6390, 0);
    pf = FindPlayer(m, t);
    Check(!pf.ok() && std::string(pf.why).find("no PlayerIns") == 0, "player: none in WorldChrMan, with why");
    space.Put<uint64_t>(wcm + layout::kWorldChrManPlayer, player);
    space.Put<uint64_t>(wcm, otherVt);
    Check(!FindPlayer(m, t).ok(), "player: WorldChrMan with another vtable: refused");
    space.Put<uint64_t>(wcm, wcmVt);
    pf = FindPlayer(m, t);

    // ---- Names ----
    Check(RttiName(m, modelVt) == "CS::CSModelIns", "RTTI: the model's class, demangled");
    Check(RttiName(m, otherVt).empty(), "RTTI: a vtable with no locator: no name");
    Check(Demangle(".?AVhkaSkeleton@@") == "hkaSkeleton" && Demangle(".?AUFoo@Bar@@") == "Bar::Foo" &&
              Demangle(".?AV?$Tmpl@H@@") == ".?AV?$Tmpl@H@@",
          "demangle: class, struct in a namespace; templates left as they are");
    Check(DebugName(m, model) == "CSModelIns(c0000).m_locatePose", "the debug name at +0x48 (a pointer to UTF-16)");
    Check(DebugName(m, skel).empty(), "no debug name: empty");

    // ---- 2. The walk ----
    const WalkLimits limits;
    const auto leaf = [&](uint64_t vt) { return vt == skelVt; };
    const WalkResult w = Walk(m, pf.player, limits, {playerVt, wcmVt}, leaf);
    int modelNode = -1, skelNodes = 0, otherSkelSeen = 0;
    for (size_t i = 0; i < w.nodes.size(); ++i) {
        if (w.nodes[i].addr == model) modelNode = static_cast<int>(i);
        if (w.nodes[i].vtable == skelVt) ++skelNodes;
        if (w.nodes[i].addr == otherSkel) ++otherSkelSeen;
    }
    Check(modelNode > 0 && w.nodes[modelNode].vtable == modelVt && w.nodes[modelNode].depth == 2, "walk: the model, two steps in");
    const NodePath mp = PathTo(w, modelNode);
    Check(mp.steps == 2 && mp.off[0] == 0x190 && mp.off[1] == 0x10 && PathText(mp) == "+0x190 +0x10" && mp.vtable == modelVt,
          "walk: its path from the player");
    uint64_t followed = 0;
    Check(FollowPath(m, player, mp, &followed) && followed == model, "walk: the path followed again");
    Check(skelNodes == 1 && otherSkelSeen == 0, "walk: not into the other character (its skeleton unseen)");
    const std::vector<int> anc = Ancestry(w, modelNode);
    Check(anc.size() == 3 && anc[0] == modelNode && anc[2] == 0, "walk: the model's ancestry up to the player");
    WalkLimits tiny;
    tiny.maxNodes = 3;
    Check(Walk(m, pf.player, tiny, {playerVt, wcmVt}, leaf).full, "walk: stops at its object limit");

    // The walk's order and early end (run24: the AC's rig was past a 20000-object budget): the root's
    // known offsets go first, and `enough` ends the walk once an AC skeleton is in.
    const std::vector<uint32_t> firstOffs = {0x190};
    const WalkResult wf = Walk(m, pf.player, limits, {playerVt, wcmVt}, leaf, firstOffs);
    Check(wf.nodes.size() > 1 && wf.nodes[1].off == 0x190 && wf.nodes[1].parent == 0, "walk: the root's known offset first");
    const auto acSkel = [&](uint64_t addr, uint64_t vt) {
        Skeleton k;
        std::string why2;
        return vt == skelVt && ParseSkeleton(m, addr, &k, &why2) && k.IsAcBody();
    };
    const WalkResult we = Walk(m, pf.player, limits, {playerVt, wcmVt}, leaf, firstOffs, acSkel);
    bool haveSkel = false;
    for (const auto& n : we.nodes) haveSkel |= n.addr == skel;
    Check(we.satisfied && haveSkel && we.nodes.size() < w.nodes.size(), "walk: ends once the AC skeleton is in, smaller than the full walk");
    NodePath ab;
    NodePath pa2 = PathTo(w, modelNode), pb2;
    pb2.off[0] = 0x40;
    pb2.off[1] = 0x8;
    pb2.steps = 2;
    pb2.vtable = 0x1234;
    Check(ConcatPath(pa2, pb2, &ab) && PathText(ab) == "+0x190 +0x10 +0x40 +0x8" && ab.vtable == 0x1234, "paths joined");
    NodePath longP;
    longP.steps = 7;
    Check(!ConcatPath(longP, pb2, &ab), "paths too long to join: refused");

    // ---- 3. The skeleton ----
    int failed = 0;
    std::string why;
    const std::vector<FoundSkeleton> skels = FindSkeletons(m, w, skelVt, &failed, &why);
    Check(skels.size() == 1 && failed == 0, "skeleton: one, parsed");
    const int body = ChooseBodySkeleton(skels);
    Check(body == 0, "skeleton: the AC's body (Neck and Pelvis)");
    const Skeleton& s = skels[0].skeleton;
    Check(s.Count() == kN && s.arraysAt == 0x18 && s.name == "c0000", "skeleton: 8 bones, arrays at +0x18, its name (owned bit masked)");
    Check(s.bones[2] == "Spine1" && s.parents[4] == 3 && s.Find("L_Finger1") == 7, "skeleton: names (owned bit masked) and parents");
    Check(s.refData == ref && Near(s.refT[3], kRest[3]), "skeleton: the reference pose and where it is");
    Check(AnchorBone(s, "") == 4 && AnchorBone(s, "Neck") == 3 && AnchorBone(s, "Nope") == -1, "anchor bone: Head by default, by name");
    Check(Children(s, 5).size() == 1 && Children(s, 5)[0] == 6 && Children(s, 2).size() == 2, "children of a bone");
    // The arrays at +0x10 instead (another Havok layout): found by the tries.
    const uint64_t skel2 = h.Alloc(0x100);
    space.Put<uint64_t>(skel2, skelVt);
    putArray(skel2 + 0x10, par, kN);
    putArray(skel2 + 0x20, bones, kN);
    Skeleton s2;
    why.clear();
    Check(ParseSkeleton(m, skel2, &s2, &why) && s2.arraysAt == 0x10 && s2.Count() == kN && s2.reference.empty(),
          "skeleton: arrays at +0x10 found (no reference pose there: optional)");
    // A parent loop: refused.
    const uint64_t badPar = h.Alloc(16);
    for (int i = 0; i < kN; ++i) space.Put<int16_t>(badPar + i * 2, static_cast<int16_t>((i + 1) % kN));
    const uint64_t skel3 = h.Alloc(0x100);
    space.Put<uint64_t>(skel3, skelVt);
    putArray(skel3 + 0x18, badPar, kN);
    putArray(skel3 + 0x28, bones, kN);
    Skeleton s3;
    why.clear();
    Check(!ParseSkeleton(m, skel3, &s3, &why), "skeleton: parents in a loop (no root): refused");
    Check(!ParentsAreATree({0}) && ParentsAreATree({-1, 0, 0, 2}) && !ParentsAreATree({-1, 5}), "parents: self, tree, out of range");

    // ---- 4. The placement's objects ----
    const std::vector<int> watched = PlaceObjects(w);
    bool hasModule = false, hasOther = false, deepOnly = true;
    for (int i : watched) {
        hasModule |= w.nodes[i].addr == module;
        hasOther |= w.nodes[i].addr == other;
        deepOnly &= w.nodes[i].depth <= 2;
    }
    Check(hasModule && !hasOther && deepOnly, "placement: the module two steps in is watched; the other character is not");

    // ---- 5. The poses ----
    const std::vector<const Skeleton*> acSkels = {&s};
    std::vector<PoseCandidate> poses = FindPoses(m, w, limits, acSkels, skelVt, place.t);
    const PoseCandidate* cm = nullptr;
    const PoseCandidate* cl = nullptr;
    const PoseCandidate* cw = nullptr;
    int restCands = 0;
    for (const auto& c : poses) {
        if (c.data == poseModel) cm = &c;
        if (c.data == poseLocal) cl = &c;
        if (c.data == poseWorld) cw = &c;
        if (c.data == ref || c.data == restCopy) ++restCands;
    }
    Check(cm && cl && cw && restCands == 0, "poses: model, local and world buffers; neither the reference pose nor a copy of it");
    Check(cm && cm->fit.space == PoseSpace::Hierarchical && cm->frame == Frame::Model && cm->node == modelNode && cm->off == 0x60 &&
              cm->skel == 0,
          "pose: model space, hierarchical, in the model at +0x60 (smallest offset kept)");
    Check(cl && cl->fit.space == PoseSpace::Local && cl->frame == Frame::Model, "pose: the local buffer, composed: model space");
    Check(cw && cw->fit.space == PoseSpace::Hierarchical && cw->frame == Frame::World, "pose: the world buffer: at the AC's placement");
    Check(FrameByPlacement({0, 3, 0}, {0.5f, 0, 1}) == Frame::Model && FrameByPlacement({300, 3, 0}, place.t) == Frame::Unknown,
          "frame: near the origin with the AC there too: model; far from both: unknown");
    Check(!poses.empty() && !poses[0].Usable(), "poses: none usable before the moving check (a still buffer may be a copy)");
    for (auto& c : poses) c.moved = c.data == poseLocal;
    std::stable_sort(poses.begin(), poses.end(), [&](const PoseCandidate& a, const PoseCandidate& b) { return BetterPose(a, b); });
    Check(poses[0].data == poseLocal && poses[0].Usable(), "ranking: the moving buffer first");
    for (auto& c : poses) c.moved = true;
    std::stable_sort(poses.begin(), poses.end(), [&](const PoseCandidate& a, const PoseCandidate& b) { return BetterPose(a, b); });
    Check(poses[0].data == poseWorld, "ranking: all moving: the world buffer first (no placement needed)");
    Check(PoseMoved({Xf{}}, {Xf{}}) == false && PoseMoved({Xf{}}, {FromQs({{0, 0.01f, 0}, {}, {1, 1, 1}})}), "moved: 1 cm yes, none no");

    // ---- The frame's read ----
    int moduleNode = -1;
    for (size_t i = 0; i < w.nodes.size(); ++i)
        if (w.nodes[i].addr == module) moduleNode = static_cast<int>(i);
    Layout L;
    L.ok = true;
    L.player = player;
    L.playerVt = playerVt;
    L.skeleton = s;
    L.restModel = RestModel(s);
    L.placeOwner = PathTo(w, moduleNode);
    L.posOff = 0x70;
    L.rot = RotKind::Quat;
    L.rotOff = 0x50;
    Check(PathText(L.placeOwner) == "+0x320 +0x8", "layout: the module's path");
    Placement pl;
    Check(ReadPlace(m, L, &pl) == ReadFail::None && Near(pl.pos, place.t) && pl.hasRot && Near(ApplyDir(pl.rot, {0, 0, 1}), {1, 0, 0}),
          "placement read: the position, and the yaw quaternion (90 deg: forward +X)");
    AnchorRead a;
    const V3 restHead = L.restModel[4].t;
    Check(ReadAnchor(m, L, 4, &a) == ReadFail::None && !a.fromPose && Near(a.bone, place.t + ApplyDir(pl.rot, restHead)) &&
              Near(a.acPos, place.t) && a.hasRot && Near(a.bodyFwd, {1, 0, 0}),
          "anchor, no pose: the rest head turned and placed; the AC's position and forward");
    L.rot = RotKind::None;
    Check(ReadAnchor(m, L, 4, &a) == ReadFail::None && Near(a.bone, place.t + V3{0, restHead.y, 0}) && !a.hasRot,
          "anchor, no turn known: the rest head's height above the AC");
    L.rot = RotKind::Quat;
    // With the moving model-space pose: the head from the pose, through the placement.
    const PoseCandidate* pm = nullptr;
    for (const auto& c : poses)
        if (c.data == poseModel) pm = &c;
    SetPose(&L, w, s, *pm);
    Check(L.hasPose && PathText(L.poseOwner) == "+0x190 +0x10" && L.arrayOff == 0x60 && L.frame == Frame::Model, "layout: the pose's path");
    Check(ReadAnchor(m, L, 4, &a) == ReadFail::None && a.fromPose && Near(a.bone, place.t + ApplyDir(pl.rot, modelPose[4].t)),
          "anchor, pose: the head from the model-space pose, placed");
    h.Qs(poseModel + 4 * kQsSize, modelPose[4].t + V3{0, 0.5f, 0}, {});
    Check(ReadAnchor(m, L, 4, &a) == ReadFail::None && Near(a.bone, place.t + ApplyDir(pl.rot, modelPose[4].t + V3{0, 0.5f, 0})),
          "anchor: the bone moved, the read follows (nothing cached)");
    // The AC moves: the anchor moves with it.
    space.Put<float>(module + 0x70, place.t.x + 3);
    Check(ReadAnchor(m, L, 4, &a) == ReadFail::None && Near(a.acPos, place.t + V3{3, 0, 0}), "anchor: the AC moved 3 m, so did the eyes");
    space.Put<float>(module + 0x70, place.t.x);
    // Failures, each named.
    space.Put<int32_t>(model + 0x68, kN + 1);
    Check(ReadAnchor(m, L, 4, &a) == ReadFail::PoseArray, "read: the buffer's count changed: refused");
    space.Put<int32_t>(model + 0x68, kN);
    space.Put<uint64_t>(model, otherVt);
    Check(ReadAnchor(m, L, 4, &a) == ReadFail::PoseOwner, "read: the model's vtable changed: refused");
    space.Put<uint64_t>(model, modelVt);
    space.Put<uint64_t>(module, otherVt);
    Check(ReadAnchor(m, L, 4, &a) == ReadFail::Placement, "read: the placement's object changed: refused");
    space.Put<uint64_t>(module, moduleVt);
    space.Put<float>(module + 0x74, NAN);
    Check(ReadAnchor(m, L, 4, &a) == ReadFail::Placement, "read: a NaN position: refused");
    space.Put<float>(module + 0x74, place.t.y);
    space.Put<uint64_t>(player, otherVt);
    Check(ReadAnchor(m, L, 4, &a) == ReadFail::Player, "read: the player changed class: refused");
    space.Put<uint64_t>(player, playerVt);
    Check(ReadAnchor(m, L, 99, &a) == ReadFail::NoLayout && ReadAnchor(m, Layout{}, 4, &a) == ReadFail::NoLayout,
          "read: a bone past the end, or no layout: refused");
    Check(ReadAnchor(m, L, 4, &a) == ReadFail::None, "read: everything back: reads again");
    // The pose at its known place (PlayerIns +0x58 +0x120 +0xA0), without the search.
    {
        Layout K = L;
        K.hasPose = false;
        const char* no = "";
        Check(!SetKnownPose(m, skelVt, &K, &no) && !K.hasPose && std::string(no) == "no object there", "known pose: nothing there: refused, said why");
        const uint64_t k1 = h.Alloc(0x200), k2 = h.Alloc(0x200), kp = h.Alloc(0x100);
        space.Put<uint64_t>(player + 0x58, k1);
        space.Put<uint64_t>(k1 + 0x120, k2);
        space.Put<uint64_t>(k2 + 0xA0, kp);
        Check(!SetKnownPose(m, skelVt, &K, &no) && std::string(no) == "no skeleton in it", "known pose: an object without a skeleton: refused");
        space.Put<uint64_t>(kp + 0x60, skel);
        space.Put<uint64_t>(kp + 0x78, poseModel);
        space.Put<int32_t>(kp + 0x80, kN + 1);
        Check(!SetKnownPose(m, skelVt, &K, &no) && std::string(no) == "no bones in it", "known pose: another bone count: refused");
        space.Put<int32_t>(kp + 0x80, kN);
        Check(SetKnownPose(m, skelVt, &K, &no) && K.hasPose && PathText(K.poseOwner) == "+0x58 +0x120 +0xA0" && K.arrayOff == 0x78 &&
                  K.skeleton.Count() == kN && K.frame == Frame::Model && K.space == PoseSpace::Hierarchical,
              "known pose: found, with its own skeleton, in model space");
        AnchorRead ka, la;
        Check(ReadAnchor(m, K, 4, &ka) == ReadFail::None && ReadAnchor(m, L, 4, &la) == ReadFail::None && ka.fromPose && Near(ka.bone, la.bone),
              "known pose: the same head as the searched one");
        space.Put<uint64_t>(player + 0x58, 0);
        Check(ReadAnchor(m, K, 4, &ka) == ReadFail::PoseOwner, "known pose: the path gone: the read fails");
    }
    // A local pose composes the chain.
    const PoseCandidate* plc = nullptr;
    for (const auto& c : poses)
        if (c.data == poseLocal) plc = &c;
    Layout LL = L;
    SetPose(&LL, w, s, *plc);
    Check(LL.space == PoseSpace::Local && ReadAnchor(m, LL, 3, &a) == ReadFail::None &&
              Near(a.bone, place.t + ApplyDir(pl.rot, modelPose[3].t)),
          "anchor: a local pose, composed up the parents and placed");
    // A world pose: as stored.
    const PoseCandidate* pwc = nullptr;
    for (const auto& c : poses)
        if (c.data == poseWorld) pwc = &c;
    Layout LW = L;
    SetPose(&LW, w, s, *pwc);
    Check(ReadAnchor(m, LW, 3, &a) == ReadFail::None && Near(a.bone, Apply(place, modelPose[3].t)), "anchor: a world pose, as stored");

    // Havok's characters: a signal slot naming one (RTTI ".?AU?$MemberSlot@VhknpCharacterProxy@@...")
    // one step from the player, the proxy one step past it, beyond the walk's depth.
    auto rtti = [&](uint64_t vt, uint32_t colRva, uint32_t tdRva, const char* name) {
        const uint64_t colA = B + colRva, tdA = B + tdRva;
        space.Put<uint64_t>(vt - 8, colA);
        space.Put<uint32_t>(colA, 1);
        space.Put<uint32_t>(colA + 12, tdRva);
        for (size_t i = 0; i <= std::strlen(name); ++i) space.Put<char>(tdA + 0x10 + i, name[i]);
    };
    const uint64_t slotVt = B + 0x3900300, proxyVt = B + 0x3900400;
    rtti(slotVt, 0x3A00100, 0x4E10100, ".?AU?$MemberSlot@VhknpCharacterProxy@@P81@EAAXPEAVhknpWorld@@@Z@?$hkSignal1@PEAVhknpWorld@@@@");
    rtti(proxyVt, 0x3A00200, 0x4E10200, ".?AVhknpCharacterProxy@@");
    const uint64_t slot = h.Alloc(0x40), proxy = h.Alloc(0x100);
    space.Put<uint64_t>(slot, slotVt);
    space.Put<uint64_t>(slot + 0x10, proxy);
    space.Put<uint64_t>(proxy, proxyVt);
    space.Put<uint64_t>(player + 0x600, slot);
    WalkLimits shallow;
    shallow.maxDepth = 1;
    WalkResult ws = Walk(m, player, shallow, {playerVt, wcmVt}, leaf);
    auto cls = [&](uint64_t vt) { return RttiName(m, vt); };
    Check(RttiName(m, proxyVt) == "hknpCharacterProxy" && HavokCharacterClass("hknpCharacterRigidBody") &&
              !HavokCharacterClass("hknpWorld"),
          "Havok characters by RTTI: the proxy and the character rigid body");
    const std::vector<int> chars = AddHavokCharacters(m, &ws, cls);
    Check(chars.size() == 1 && ws.nodes[chars[0]].addr == proxy && ws.nodes[chars[0]].depth == 2 &&
              PathText(PathTo(ws, chars[0])) == "+0x600 +0x10",
          "the proxy added one step past its slot, with its path");
    Check(AddHavokCharacters(m, &ws, cls).size() == 1, "found again: already walked, not added twice");

    // Text helpers.
    std::string text;
    const uint64_t longStr = h.Alloc(256);
    for (int i = 0; i < 200; ++i) space.Put<char>(longStr + i, 'a');
    Check(!ReadCString(m, longStr, &text, 96), "a C string longer than its limit: refused");
    space.Put<char>(longStr + 5, '\x01');
    Check(!ReadCString(m, longStr, &text), "a C string with a control character: refused");
    Check(!ReadCString(m, 0, &text) && !ReadCString(m, 0x500, &text), "a C string at null or low memory: refused");

    // The AC's model is loaded after its object (run107: a round begun again in the arena, two minutes on the flat screen).
    {
        Check(!LookAgainForAc(true, 0, 500000, 0) && !LookAgainForAc(false, 0, 500000, 0), "look again: not when the last look was good, or before the first");
        Check(LookAgainForAc(true, 1, 1000, 1000) && LookAgainForAc(true, 9, 1250, 1000), "look again: at once when the skeleton has come");
        Check(!LookAgainForAc(false, 1, 2999, 1000) && LookAgainForAc(false, 1, 3000, 1000), "look again: the first whole walk after 2 s");
        uint64_t now = 0, last = 0;
        int looks = 1, walks = 0;
        for (; now <= 120000; now += 250)
            if (LookAgainForAc(false, looks, now, last)) ++looks, ++walks, last = now;
        Check(walks == 10, "look again: ten walks in the two minutes that had none, not one each quarter of a second");
    }

    std::printf("%s (%d failure%s)\n", bridgetest::g_failures ? "FAILED" : "PASSED", bridgetest::g_failures,
                bridgetest::g_failures == 1 ? "" : "s");
    return bridgetest::g_failures ? 1 : 0;
}
