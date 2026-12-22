// M3, the AC's eyes: finding the player AC's bones over the bridge's fake memory (src/body/Havok.h,
// src/body/BodyFind.h): the player through WorldChrMan (and by scan), RTTI names, debug names, the walk
// (not into another character), the Havok skeleton's parse (offset tried, owned-string bit, tree check),
// the pose buffers (model space with its placement, local, the reference pose left out) and the frame
// read through the paths, refused when an object changes. Run:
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
    const V3 cam = place.t + V3{-10, 8, 0};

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
    const WalkResult w = Walk(m, pf.player, limits, {playerVt, wcmVt}, {skelVt});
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
    Check(Walk(m, pf.player, tiny, {playerVt, wcmVt}, {skelVt}).full, "walk: stops at its object limit");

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

    // ---- 4. The poses ----
    std::vector<PoseCandidate> poses = FindPoses(m, w, limits, s, AnchorBone(s, ""), cam);
    int modelCands = 0, localCands = 0, refCands = 0;
    for (const auto& c : poses) {
        if (c.data == poseModel) ++modelCands;
        if (c.data == poseLocal) ++localCands;
        if (c.data == ref) ++refCands;
    }
    Check(modelCands == 1 && localCands == 1 && refCands == 0, "poses: the model-space and the local buffer, not the reference pose");
    for (auto& c : poses) {
        if (c.frame == Frame::Model) FindPlacement(m, w, limits, &c, cam);
    }
    bool allPlaced = true;
    for (const auto& c : poses) {
        const bool isModel = c.data == poseModel;
        if (isModel)
            Check(c.fit.space == PoseSpace::Hierarchical && c.frame == Frame::Model && c.node == modelNode && c.off == 0x60,
                  "pose: model space, hierarchical, in the model at +0x60");
        else
            Check(c.fit.space == PoseSpace::Local && c.frame == Frame::Model, "pose: the local buffer, composed: model space");
        allPlaced &= c.placed && c.placeNode == modelNode && c.placeOff == 0x100;
    }
    Check(allPlaced, "placement: the model's matrix at +0x100 for both");
    std::stable_sort(poses.begin(), poses.end(), [&](const PoseCandidate& a, const PoseCandidate& b) { return BetterPose(a, b, w); });
    Check(!poses.empty() && poses[0].data == poseModel, "ranking: hierarchical over local (one bone a frame)");
    poses[1].moved = true;
    std::stable_sort(poses.begin(), poses.end(), [&](const PoseCandidate& a, const PoseCandidate& b) { return BetterPose(a, b, w); });
    Check(poses[0].data == poseLocal, "ranking: a moving buffer over a still one");
    poses[0].placed = false;  // the moving one without its placement: not usable, ranked below
    std::stable_sort(poses.begin(), poses.end(), [&](const PoseCandidate& a, const PoseCandidate& b) { return BetterPose(a, b, w); });
    Check(poses[0].data == poseModel && poses[0].Usable(), "ranking: usable first, moving or not");
    for (auto& c : poses) c.placed = true;
    std::stable_sort(poses.begin(), poses.end(), [&](const PoseCandidate& a, const PoseCandidate& b) {
        return a.data == poseModel && b.data != poseModel;
    });

    // ---- The frame's read ----
    Layout L = MakeLayout(w, player, playerVt, s, poses[0]);
    Check(L.ok && L.frame == Frame::Model && L.placed && PathText(L.poseOwner) == "+0x190 +0x10" && L.arrayOff == 0x60,
          "layout: model-space pose with its placement");
    const V3 headWorld = Apply(place, modelPose[4].t);
    Xf x, wx;
    bool placed = false;
    Check(ReadBoneWorld(m, L, 4, &x, &wx, &placed) == ReadFail::None && Near(x.t, headWorld) && placed && Near(wx.r2, place.r2),
          "read: the head in the world (placement x model pose), and the body's forward");
    // The AC moves: the next read follows.
    h.Qs(poseModel + 4 * kQsSize, modelPose[4].t + V3{0, 0.5f, 0}, {});
    Check(ReadBoneWorld(m, L, 4, &x) == ReadFail::None && Near(x.t, Apply(place, modelPose[4].t + V3{0, 0.5f, 0})),
          "read: the bone moved, the read follows (nothing cached)");
    // The local layout composes the chain.
    PoseCandidate lc = poses[1];
    Layout LL = MakeLayout(w, player, playerVt, s, lc);
    Check(LL.ok && LL.space == PoseSpace::Local && ReadBoneWorld(m, LL, 3, &x) == ReadFail::None &&
              Near(x.t, Apply(place, modelPose[3].t)),
          "read: a local layout, composed up the parents and placed");
    // Failures, each named.
    space.Put<int32_t>(model + 0x68, kN + 1);
    Check(ReadBoneWorld(m, L, 4, &x) == ReadFail::PoseArray, "read: the buffer's count changed: refused");
    space.Put<int32_t>(model + 0x68, kN);
    space.Put<uint64_t>(model, otherVt);
    Check(ReadBoneWorld(m, L, 4, &x) == ReadFail::PoseOwner, "read: the model's vtable changed: refused");
    space.Put<uint64_t>(model, modelVt);
    h.Mat(model + 0x100, Xf{});
    Check(ReadBoneWorld(m, L, 4, &x) == ReadFail::Placement, "read: the placement is no longer one: refused");
    h.Mat(model + 0x100, place);
    space.Put<uint64_t>(player, otherVt);
    Check(ReadBoneWorld(m, L, 4, &x) == ReadFail::Player, "read: the player changed class: refused");
    space.Put<uint64_t>(player, playerVt);
    Check(ReadBoneWorld(m, L, 99, &x) == ReadFail::NoLayout && ReadBoneWorld(m, Layout{}, 4, &x) == ReadFail::NoLayout,
          "read: a bone past the end, or no layout: refused");
    Check(ReadBoneWorld(m, L, 4, &x) == ReadFail::None, "read: everything back: reads again");
    // A world-space pose: no placement needed.
    PoseCandidate wc = poses[0];
    wc.frame = Frame::World;
    wc.placed = false;
    Layout LW = MakeLayout(w, player, playerVt, s, wc);
    Check(LW.ok && ReadBoneWorld(m, LW, 4, &x, nullptr, &placed) == ReadFail::None && !placed,
          "read: a world-space layout reads the bone as it is, no body forward");
    PoseCandidate uc = poses[0];
    uc.placed = false;
    Check(!MakeLayout(w, player, playerVt, s, uc).ok, "layout: model space without a placement: not usable");

    // Text helpers.
    std::string text;
    const uint64_t longStr = h.Alloc(256);
    for (int i = 0; i < 200; ++i) space.Put<char>(longStr + i, 'a');
    Check(!ReadCString(m, longStr, &text, 96), "a C string longer than its limit: refused");
    space.Put<char>(longStr + 5, '\x01');
    Check(!ReadCString(m, longStr, &text), "a C string with a control character: refused");
    Check(!ReadCString(m, 0, &text) && !ReadCString(m, 0x500, &text), "a C string at null or low memory: refused");

    std::printf("%s (%d failure%s)\n", bridgetest::g_failures ? "FAILED" : "PASSED", bridgetest::g_failures,
                bridgetest::g_failures == 1 ? "" : "s");
    return bridgetest::g_failures ? 1 : 0;
}
