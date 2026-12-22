// M3, the AC's eyes: the head's true transform (src/body/HeadXf.h, BodyPose.h's hkaPose and character
// matrix parts, BodyFind.h's ReadPoseBone and ReadHead; docs/HEAD-TRANSFORM.md): the head file's sources and
// their fall-backs, Havok's lazily filled model pose (a stale bone composed from its locals), the read over
// fake memory laid out as the game's (local +0x68, model +0x78, flags +0x88), the numbers of runs 32, 33
// and 41 (why every bone had the AC's x and z, and why the eyes sat 6 m high), rigid matrices in a draw's
// constants (both conventions, a skinning matrix, the root, the camera's own left out), and the tracker
// (which drawn matrix is the head, how steadily under either pairing, the drawn head for the camera). Run:
//   build\bin\head_xf_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "body/BodyFind.h"
#include "body/HeadXf.h"
#include "bridge_fake.h"

using namespace rv::body;
using namespace rv::bridge;
using namespace rv::headxf;
using bridgetest::Check;

namespace {

bool Near(V3 a, V3 b, float eps = 1e-3f) { return rv::camwrite::Len(a - b) < eps; }
bool NearXf(const Xf& a, const Xf& b, float eps = 1e-3f) {
    return Near(a.r0, b.r0, eps) && Near(a.r1, b.r1, eps) && Near(a.r2, b.r2, eps) && Near(a.t, b.t, eps);
}
Quat AxisAngle(V3 axis, float deg) {
    const float h = deg * 0.008726646f, s = std::sin(h);
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(h)};
}
Xf Yaw(float deg, V3 t) { return FromQs({t, AxisAngle({0, 1, 0}, deg), {1, 1, 1}}); }

void PutRows(float* f, const Xf& x) {
    const float m[16] = {x.r0.x, x.r0.y, x.r0.z, 0, x.r1.x, x.r1.y, x.r1.z, 0, x.r2.x, x.r2.y, x.r2.z, 0, x.t.x, x.t.y, x.t.z, 1};
    std::memcpy(f, m, sizeof(m));
}
// Column vectors: the axes' images are the columns, the translation the fourth column.
void PutCols(float* f, const Xf& x, bool fourthRow) {
    const float m[16] = {x.r0.x, x.r1.x, x.r2.x, x.t.x, x.r0.y, x.r1.y, x.r2.y, x.t.y, x.r0.z, x.r1.z, x.r2.z, x.t.z, 0, 0, 0, 1};
    std::memcpy(f, m, fourthRow ? sizeof(m) : 48);
}

struct Mem5 {
    bridgetest::FakeSpace& space;
    void Qs(uint64_t at, V3 t, Quat q) {
        const float f[12] = {t.x, t.y, t.z, 0, q.x, q.y, q.z, q.w, 1, 1, 1, 0};
        for (int i = 0; i < 12; ++i) space.Put<float>(static_cast<uintptr_t>(at + i * 4), f[i]);
    }
};

}  // namespace

int main() {
    // ---- The head file's word, and what a source falls back to ----
    int src = -1;
    Check(ParseSource("rest", &src) && src == 0 && ParseSource("pose", &src) && src == 1 && ParseSource("draw", &src) && src == 2 &&
              ParseSource("body", &src) && src == 3 && !ParseSource("head", &src) && SourceOf(7) == Source::Rest &&
              SourceOf(2) == Source::Draw && SourceOf(3) == Source::Body,
          "source: rest, body, pose, draw; anything else is not one");
    // The model's front is -Z (run51): the head half a metre ahead of the origin has z -0.5.
    const Xf chr = Yaw(90, {100, 0, 50});
    const Xf restModel = FromQs({{0, 9.57f, -0.11f}, {}, {1, 1, 1}}), poseModel = FromQs({{0.1f, 8.6f, -0.5f}, AxisAngle({1, 0, 0}, 10), {1, 1, 1}});
    const Xf restChr = Compose(restModel, chr), poseChr = Compose(poseModel, chr);
    const V3 restToday{100, 6 + 9.57f, 50};
    const Xf drawLocal = FromQs({{0.1f, 8.7f, -0.6f}, {}, {1, 1, 1}});
    Choice c = Choose(Source::Rest, restToday, true, chr, restChr, true, poseChr, true, drawLocal);
    Check(c.used == Used::RestToday && Near(c.pos, restToday) && !c.hasRot, "source rest: as before (on +0x5F0, no orientation), whatever else is there");
    c = Choose(Source::Body, restToday, true, chr, restChr, true, poseChr, true, drawLocal);
    Check(c.used == Used::RestChr && Near(c.pos, restChr.t) && c.hasRot && Near(c.rot.r2, chr.r2),
          "source body: the rest pose's head on the character's matrix (steady), whatever else is there");
    c = Choose(Source::Body, restToday, false, chr, restChr, true, poseChr, true, drawLocal);
    Check(c.used == Used::RestToday && Near(c.pos, restToday), "source body, no matrix: as before");
    c = Choose(Source::Pose, restToday, true, chr, restChr, true, poseChr, true, drawLocal);
    Check(c.used == Used::PoseChr && Near(c.pos, poseChr.t) && c.hasRot && Near(c.rot.r2, poseChr.r2), "source pose: the moving pose on the character's matrix, with its orientation");
    c = Choose(Source::Pose, restToday, true, chr, restChr, false, poseChr, true, drawLocal);
    Check(c.used == Used::RestChr && Near(c.pos, restChr.t) && c.hasRot, "source pose, no moving pose: the rest pose on the character's matrix");
    c = Choose(Source::Pose, restToday, false, chr, restChr, false, poseChr, false, drawLocal);
    Check(c.used == Used::RestToday && Near(c.pos, restToday), "source pose, no matrix either: as before");
    c = Choose(Source::Draw, restToday, true, chr, restChr, true, poseChr, true, drawLocal);
    Check(c.used == Used::Draw && Near(c.pos, Apply(chr, drawLocal.t)) && c.hasRot, "source draw: the drawn head placed on this frame's matrix");
    c = Choose(Source::Draw, restToday, true, chr, restChr, true, poseChr, false, drawLocal);
    Check(c.used == Used::PoseChr, "source draw, nothing drawn tracked: the pose");
    Check(Near(FrontOf(chr), {-1, 0, 0}) && Near(restChr.t, {100 - 0.11f, 9.57f, 50}) && Near(poseChr.t, {99.5f, 8.6f, 49.9f}) &&
              rv::camwrite::Dot(poseChr.t - chr.t, FrontOf(chr)) > 0.49f,
          "the character's matrix turns the model: at 90 deg of yaw the AC's front (model -Z) is world -X, the head half a metre ahead");

    // ---- The character's matrix ----
    const float q90[4] = {0, 0.70710678f, 0, 0.70710678f}, qLong[4] = {0, 0.72f, 0, 0.72f};
    Check(NearXf(PlaceXf({1, 2, 3}, q90), Yaw(90, {1, 2, 3})) && NearXf(PlaceXf({1, 2, 3}, qLong), Yaw(90, {1, 2, 3})),
          "PlaceXf: a position and a quaternion; one 2 % too long gives no scale");
    const Xf tilted = FromQs({{5, 6, 7}, AxisAngle({0.6f, 0.8f, 0}, 70), {1, 1, 1}});
    Check(NearXf(Compose(tilted, InvRigid(tilted)), Xf{}) && NearXf(Compose(RelTo(poseChr, tilted), tilted), poseChr),
          "InvRigid undoes a rigid transform; RelTo then Compose gives the child back");
    Check(Near(ToLocalDir(chr, {1, 0, 0}), {0, 0, 1}) && IsRigid(tilted) && !IsRigid(FromQs({{}, {}, {2, 2, 2}})),
          "ToLocalDir: world +X is the turned AC's forward; a scaled matrix is not rigid");

    // ---- hkaPose: a stale model entry is composed from the locals ----
    // Root, Pelvis, Spine, Neck, Head, each on the one before.
    const std::vector<int16_t> parents = {-1, 0, 1, 2, 3};
    std::vector<Xf> local = {FromQs({{0, 0, 0}, {}, {1, 1, 1}}), FromQs({{0, 5.7f, 0}, {}, {1, 1, 1}}),
                             FromQs({{0, 1.4f, 0}, AxisAngle({1, 0, 0}, 20), {1, 1, 1}}), FromQs({{0, 1.3f, 0}, {}, {1, 1, 1}}),
                             FromQs({{0, 0.23f, 0}, {}, {1, 1, 1}})};
    std::vector<Xf> model(5);
    for (int i = 0; i < 5; ++i) ModelFromLocal(local, parents, i, &model[static_cast<size_t>(i)]);
    const Xf headNow = model[4];
    std::vector<uint32_t> flags(5, 0);
    Xf got;
    int composed = -1;
    Check(PoseBoneModel(local, model, flags, parents, 4, &got, &composed) && NearXf(got, headNow) && composed == 0,
          "pose in sync: the model array's own entry");
    // The spine leans further this frame; the model entries below it are last frame's and say so.
    std::vector<Xf> staleModel = model;
    local[2] = FromQs({{0, 1.4f, 0}, AxisAngle({1, 0, 0}, 45), {1, 1, 1}});
    for (int i = 0; i < 5; ++i) ModelFromLocal(local, parents, i, &model[static_cast<size_t>(i)]);
    flags = {0, 0, kBoneModelDirty, kBoneModelDirty, kBoneModelDirty};
    Check(PoseBoneModel(local, staleModel, flags, parents, 4, &got, &composed) && NearXf(got, model[4]) && composed == 3 &&
              !Near(staleModel[4].t, model[4].t, 0.3f),
          "pose stale below the spine: composed from the pelvis' entry down (the stale entry is 0.3 m off)");
    flags = {kBoneModelDirty, kBoneModelDirty, kBoneModelDirty, kBoneModelDirty, kBoneModelDirty};
    Check(PoseBoneModel(local, staleModel, flags, parents, 4, &got, &composed) && NearXf(got, model[4]) && composed == 5,
          "every bone stale: the locals alone, up to the root");
    Check(!PoseBoneModel(local, staleModel, flags, parents, 5, &got) && !PoseBoneModel(local, staleModel, flags, {-1, 0, 3, 2, 3}, 4, &got),
          "a bone past the end, or parents in a loop: refused");
    Check(PlausibleBoneFlags({0, 1, 2, 3, 0x1F}) && !PlausibleBoneFlags({0, 0x3F800000}) && !PlausibleBoneFlags({}),
          "bone flags are small bit sets (floats or pointers are not)");

    // ---- The read, over memory laid out as the game's ----
    const ImageLayout img = bridgetest::Ac6Layout();
    const uintptr_t B = img.base;
    bridgetest::FakeSpace space;
    space.Add(B + 0x3800000, 0x200000, true, false, false);
    const uint64_t heap = 0x2A000000000ull;
    space.Add(static_cast<uintptr_t>(heap), 0x20000, true, true, false);
    Memory m(&space, img);
    Mem5 put{space};
    const uint64_t playerVt = B + 0x3900000, poseVt = B + 0x3900100;
    const uint64_t player = heap + 0x1000, owner = heap + 0x3000, localAt = heap + 0x5000, modelAt = heap + 0x6000, flagsAt = heap + 0x7000;
    space.Put<uint64_t>(static_cast<uintptr_t>(player), playerVt);
    space.Put<uint64_t>(static_cast<uintptr_t>(player + 0x58), owner);
    space.Put<uint64_t>(static_cast<uintptr_t>(owner), poseVt);
    // run32's moment: PlayerIns +0x5F0 = (-2.31, 6.00, -108.13).
    const V3 at5F0{-2.31f, 6.0f, -108.13f};
    space.Put<float>(static_cast<uintptr_t>(player + 0x5F0), at5F0.x);
    space.Put<float>(static_cast<uintptr_t>(player + 0x5F4), at5F0.y);
    space.Put<float>(static_cast<uintptr_t>(player + 0x5F8), at5F0.z);
    auto putArray = [&](uint32_t off, uint64_t data, int32_t count) {
        space.Put<uint64_t>(static_cast<uintptr_t>(owner + off), data);
        space.Put<int32_t>(static_cast<uintptr_t>(owner + off + 8), count);
        space.Put<int32_t>(static_cast<uintptr_t>(owner + off + 12), static_cast<int32_t>(0x80000000u | 8));
    };
    putArray(0x68, localAt, 5);
    putArray(0x78, modelAt, 5);
    putArray(0x88, flagsAt, 5);
    // The model pose with run32's heights (Pelvis 5.68, Spine1 7.10, Neck 8.37, Head 8.60 above the origin) and a
    // head half a metre ahead of the origin (the model's front is -Z).
    const V3 modelT[5] = {{0, 0, 0}, {0, 5.68f, -0.1f}, {0, 7.10f, -0.25f}, {0, 8.37f, -0.45f}, {0, 8.60f, -0.5f}};
    const Quat headQ = AxisAngle({1, 0, 0}, 15);
    for (int i = 0; i < 5; ++i) {
        put.Qs(modelAt + static_cast<uint64_t>(i) * kQsSize, modelT[i], i == 4 ? headQ : Quat{});
        put.Qs(localAt + static_cast<uint64_t>(i) * kQsSize, i ? modelT[i] - modelT[i - 1] : modelT[0], i == 4 ? headQ : Quat{});
        space.Put<uint32_t>(static_cast<uintptr_t>(flagsAt + static_cast<uint64_t>(i) * 4), 0);
    }
    Layout L;
    L.ok = true;
    L.known = true;
    L.player = player;
    L.playerVt = playerVt;
    L.skeleton.name = "c0001_CSSkeleton";
    L.skeleton.parents = parents;
    L.skeleton.bones = {"Master", "Pelvis", "Spine1", "Neck", "Head"};
    // The rest pose: run32's c0001_CSSkeleton rest heights (Pelvis 6.65, Spine1 8.07, Neck 9.34, Head 9.57).
    const V3 restT[5] = {{0, 0, 0}, {0, 6.65f, 0}, {0, 8.07f, 0}, {0, 9.34f, -0.05f}, {0, 9.57f, -0.11f}};
    for (int i = 0; i < 5; ++i) {
        L.skeleton.reference.push_back({i ? restT[i] - restT[i - 1] : restT[0], Quat{}, V3{1, 1, 1}});
        L.skeleton.refT.push_back(L.skeleton.reference.back().t);
    }
    L.restModel = RestModel(L.skeleton);
    L.posOff = 0x5F0;  // the player itself (no steps)
    L.hasPose = true;
    L.poseOwner.steps = 1;
    L.poseOwner.off[0] = 0x58;
    L.poseOwner.vtable = poseVt;
    L.arrayOff = 0x78;
    L.rep = BoneRep::Qs;
    L.space = PoseSpace::Hierarchical;
    L.frame = Frame::Model;

    PoseBone pb;
    Check(ReadPoseBone(m, L, 4, &pb) == ReadFail::None && pb.how == PoseHow::ModelEntry && pb.hasFlags && pb.dirty == 0 &&
              Near(pb.model.t, modelT[4]) && Near(pb.model.r2, rv::camwrite::RotateV(headQ, V3{0, 0, 1})),
          "pose bone: local +0x68, model +0x78, flags +0x88 (the game's layout): the head's entry, in sync, with its rotation");
    // What the logs showed (run32): every bone on the AC's x and z, only the height differing.
    AnchorRead ar;
    Check(ReadAnchor(m, L, 4, &ar, true) == ReadFail::None && Near(ar.bone, {-2.31f, 14.60f, -108.13f}, 0.006f),
          "run32's log line, reproduced: Head=(-2.31,14.60,-108.13) with the AC at (-2.31,6.00,-108.13)");
    Check(ReadAnchor(m, L, 1, &ar, true) == ReadFail::None && Near(ar.bone, {-2.31f, 11.68f, -108.13f}, 0.006f),
          "... and Pelvis=(-2.31,11.68,-108.13): the array was read right; the placement without a turn drops x and z");
    // The character's matrix: run33, the physics position is 6.000 m under +0x5F0; the AC faces 90 deg.
    const V3 phys = at5F0 - V3{0, 6, 0};
    const Xf chrNow = Yaw(90, phys);
    HeadRead hr;
    Check(ReadHead(m, L, 4, &chrNow, true, &hr) == ReadFail::None && hr.hasPose && hr.poseChrOk && hr.hasChr &&
              Near(hr.poseChr.t, {phys.x - 0.5f, 8.60f, phys.z}) && Near(hr.poseToday, {-2.31f, 14.60f, -108.13f}, 0.006f) &&
              Near(hr.restToday, {-2.31f, 15.57f, -108.13f}, 0.006f) && Near(hr.restChr.t, {phys.x - 0.11f, 9.57f, phys.z}),
          "head read: today's rest 15.57 and pose 14.60 (the log's), on the character's matrix 9.57 and 8.60, half a metre ahead");
    Check(std::fabs((hr.restToday.y - hr.poseChr.t.y) - 6.97f) < 0.01f &&
              std::fabs(rv::camwrite::Dot(hr.poseChr.t - hr.restToday, FrontOf(chrNow)) - 0.5f) < 0.01f &&
              std::fabs((hr.restToday.y - hr.restChr.t.y) - 6.0f) < 0.01f,
          "the eyes on today's rest pose sit 6 m too high (the +0x5F0 offset; the owner's eye_up -6.0), 0.97 m more than the "
          "stance's head, and half a metre behind it (the owner's eye_forward 0.5)");
    Check(Near(hr.poseChr.r2, ApplyDir(chrNow, rv::camwrite::RotateV(headQ, V3{0, 0, 1}))), "head read: the bone's orientation, the character's times the bone's");
    // run41: the head part's box around a standing AC at +0x5F0 (182.19, 6.00, -200.40): the head on the
    // character's matrix is inside it, today's is over 5 m above it.
    const V3 boxMin{181.34f, 8.62f, -201.49f}, boxMax{183.19f, 10.27f, -199.48f}, ac41{182.19f, 6.0f, -200.40f};
    const V3 headChr41 = ac41 - V3{0, 6, 0} + V3{0, 9.57f, -0.11f}, headToday41 = ac41 + V3{0, 9.73f, 0};
    Check(headChr41.x > boxMin.x && headChr41.x < boxMax.x && headChr41.y > boxMin.y && headChr41.y < boxMax.y &&
              headChr41.z > boxMin.z && headChr41.z < boxMax.z && headToday41.y - boxMax.y > 5.0f,
          "run41's head part box holds the rest head on the origin 6 m under +0x5F0; today's head is 5.5 m above the box");
    Check(ReadHead(m, L, 4, nullptr, true, &hr) == ReadFail::None && hr.hasPose && !hr.poseChrOk && !hr.hasChr,
          "head read without the character's matrix: today's values only");
    Check(ReadHead(m, L, 4, &chrNow, false, &hr) == ReadFail::None && !hr.hasPose && Near(hr.restChr.t, {phys.x - 0.11f, 9.57f, phys.z}),
          "head read, pose not asked for (source rest): no pose read");
    // A stale head entry: the model array still holds last frame's head, its flag says so.
    put.Qs(modelAt + 4 * kQsSize, modelT[4] + V3{0, -0.4f, 0.3f}, headQ);  // (last frame's)
    for (int i = 3; i < 5; ++i) space.Put<uint32_t>(static_cast<uintptr_t>(flagsAt + static_cast<uint64_t>(i) * 4), kBoneModelDirty);
    put.Qs(modelAt + 3 * kQsSize, modelT[3] + V3{0, -0.4f, 0.3f}, {});
    Check(ReadPoseBone(m, L, 4, &pb) == ReadFail::None && pb.how == PoseHow::ComposedFromSync && pb.composed == 2 && pb.dirty == 2 &&
              (pb.flag & kBoneModelDirty) && Near(pb.model.t, modelT[4]),
          "pose bone, its entry stale: composed from the spine's entry and two locals (this frame's head, not the old one)");
    // No flags array (another count there): the entry as stored, said so.
    putArray(0x88, flagsAt, 4);
    Check(ReadPoseBone(m, L, 4, &pb) == ReadFail::None && pb.how == PoseHow::ModelEntryNoFlags && !pb.hasFlags &&
              Near(pb.model.t, modelT[4] + V3{0, -0.4f, 0.3f}),
          "pose bone, no flags array beside it: the model entry as stored");
    putArray(0x88, flagsAt, 5);
    space.Put<uint32_t>(static_cast<uintptr_t>(flagsAt), 0x3F800000u);
    Check(ReadPoseBone(m, L, 4, &pb) == ReadFail::None && pb.how == PoseHow::ModelEntryNoFlags, "pose bone, the words there are not flags: ignored");
    space.Put<uint32_t>(static_cast<uintptr_t>(flagsAt), 0);
    putArray(0x68, localAt, 7);
    Check(ReadPoseBone(m, L, 4, &pb) == ReadFail::None && pb.how == PoseHow::ModelEntry && pb.hasFlags && (pb.flag & kBoneModelDirty),
          "pose bone, stale but no local array beside it: the model entry (its flag is in the log)");
    putArray(0x68, localAt, 5);
    putArray(0x78, modelAt, 6);
    Check(ReadPoseBone(m, L, 4, &pb) == ReadFail::PoseArray, "pose bone: the model array's count changed: refused");
    putArray(0x78, modelAt, 5);
    space.Put<uint64_t>(static_cast<uintptr_t>(owner), playerVt);
    Check(ReadPoseBone(m, L, 4, &pb) == ReadFail::PoseOwner && ReadHead(m, L, 4, &chrNow, true, &hr) == ReadFail::None && !hr.hasPose &&
              hr.poseFail == ReadFail::PoseOwner,
          "pose bone: its owner changed class: refused; the head read still has the rest pose");
    space.Put<uint64_t>(static_cast<uintptr_t>(owner), poseVt);
    Layout LL = L;
    LL.space = PoseSpace::Local;
    LL.arrayOff = 0x68;
    Check(ReadPoseBone(m, LL, 4, &pb) == ReadFail::None && pb.how == PoseHow::ComposedLocal && Near(pb.model.t, modelT[4]),
          "pose bone from a local buffer: composed up the parents");
    Check(ReadHead(m, L, 9, &chrNow, true, &hr) == ReadFail::NoLayout && ReadHead(m, Layout{}, 4, &chrNow, true, &hr) == ReadFail::NoLayout,
          "head read: a bone past the end, or no layout: refused");

    // ---- A draw's constants ----
    const Xf headWorld = Compose(poseModel, chr);
    float buf[kReadBytes / 4] = {};
    Xf back;
    PutRows(buf, headWorld);
    back = XfOf(buf, rv::drawhide::kRows);
    Check(NearXf(back, headWorld), "a row-vector matrix: the axes are its rows");
    PutCols(buf, headWorld, true);
    back = XfOf(buf, rv::drawhide::kCols);
    Check(NearXf(back, headWorld), "a column-vector matrix: the axes are its columns, the translation the fourth column");
    std::memset(buf, 0, sizeof(buf));
    Refs refs;
    refs.n = 2;
    refs.centre[0] = poseChr.t;
    refs.centre[1] = restChr.t;
    refs.hasOrigin = true;
    refs.origin = chr.t;
    refs.hasRest = true;
    refs.restHead = restModel;
    const Xf coreWorld = Compose(FromQs({{0, 7.1f, 0.2f}, {}, {1, 1, 1}}), chr);
    const Xf farWorld = Compose(FromQs({{0, 2.0f, 0.2f}, {}, {1, 1, 1}}), chr);  // a foot: 6.6 m under the head
    Xf scaled = headWorld;
    scaled.r0 = scaled.r0 * 2.0f;
    scaled.r1 = scaled.r1 * 2.0f;
    scaled.r2 = scaled.r2 * 2.0f;
    PutCols(buf + 0x140 / 4, headWorld, true);          // the head's own world matrix
    PutRows(buf + 0x200 / 4, coreWorld);                // the core's
    PutCols(buf + 0x300 / 4, chr, false);               // the character's root, three rows
    PutRows(buf + 0x400 / 4, farWorld);                 // too far
    PutRows(buf + 0x500 / 4, scaled);                   // not rigid
    Xf camera = headWorld;
    camera.t = poseChr.t + V3{0, -1, 0};
    PutRows(buf + 0x600 / 4, camera);                   // the camera's own matrix
    const rv::drawhide::P3 cams[1] = {{camera.t.x, camera.t.y, camera.t.z}};
    std::vector<Hit> hits;
    ScanBlock(buf, kReadBytes / 4, rv::drawhide::SourceOfTable(1, 0), refs, cams, 1, [&](const Hit& h) { hits.push_back(h); });
    auto find = [&](uint32_t off, int form, int interp) -> const Hit* {
        for (const Hit& h : hits)
            if (h.place == PlaceId(rv::drawhide::SourceOfTable(1, 0), off, form) && h.interp == interp) return &h;
        return nullptr;
    };
    const Hit* hHead = find(0x140, rv::drawhide::kCols, kWorld);
    const Hit* hCore = find(0x200, rv::drawhide::kRows, kWorld);
    const Hit* hRoot = find(0x300, rv::drawhide::kCols3, kRoot);
    const Hit* hSkin = find(0x300, rv::drawhide::kCols3, kSkin);
    Check(hHead && NearXf(hHead->xf, headWorld) && hCore && Near(hCore->xf.t, coreWorld.t),
          "scan: the head's matrix (columns) and the core's (rows), each within 3 m of a head candidate");
    Check(hRoot && Near(hRoot->xf.t, chr.t) && hSkin && NearXf(hSkin->xf, restChr),
          "scan: the character's root (three rows) is the root, and applied to the rest head it is the rest head in the world");
    bool wrong = false;
    for (const Hit& h : hits) {
        const uint32_t off = ((h.place >> 2) & 0x3FF) * 16;
        wrong |= off == 0x400 || off == 0x500 || off == 0x600;
    }
    Check(!wrong, "scan: a matrix 6 m away, a scaled one and the camera's own are left out");
    Check(PlaceText(PlaceId(rv::drawhide::SourceOfTable(1, 0), 0x140, rv::drawhide::kCols)) == "table 1 CBV 0 +0x140 cols" &&
              PlaceText(PlaceId(3, 0xFF0, rv::drawhide::kRows)) == "root CBV 3 +0xFF0 rows",
          "a place's text, as the head hide writes it");
    // A skinning matrix: the bone's world times the inverse of its rest; applied to the rest head it gives the head.
    std::memset(buf, 0, sizeof(buf));
    const Xf skin = Compose(InvRigid(restModel), headWorld);
    PutCols(buf + 0x80 / 4, skin, false);
    hits.clear();
    ScanBlock(buf, 0x100 / 4, 2, refs, nullptr, 0, [&](const Hit& h) { hits.push_back(h); });
    bool skinFound = false;
    for (const Hit& h : hits) skinFound |= h.interp == kSkin && NearXf(h.xf, headWorld, 2e-3f);
    Check(skinFound, "scan: a skinning matrix of the head bone, applied to the rest head, is the animated head in the world");

    // ---- How steadily ----
    StepStat st;
    for (uint32_t f = 1; f <= 50; ++f) st.Add({0.1f, -0.2f, 0.3f}, f, true);
    Check(st.n == 50 && st.steps == 49 && Near(st.Mean(), {0.1f, -0.2f, 0.3f}) && st.Jitter() >= 0 && st.Jitter() < 1e-4f,
          "a constant offset: step spread 0");
    StepStat pp;
    for (uint32_t f = 1; f <= 50; ++f) pp.Add({(f & 1) ? 0.05f : -0.05f, 0, 0}, f, true);
    Check(pp.Jitter() > 0.09f && pp.Jitter() < 0.11f && rv::camwrite::Len(pp.Mean()) < 1e-3f, "ping-pong of 5 cm either way: step spread 10 cm, mean 0");
    StepStat drift;
    for (uint32_t f = 1; f <= 50; ++f) drift.Add({0.01f * static_cast<float>(f), 0, 0}, f, true);
    Check(drift.Jitter() < 1e-4f, "a steady drift is no jitter (the same step every frame)");
    StepStat still;
    for (uint32_t f = 1; f <= 50; ++f) still.Add({(f & 1) ? 0.05f : -0.05f, 0, 0}, f, false);
    still.Add({0, 0, 0}, 80, true);
    Check(still.steps == 0 && still.Jitter() < 0, "steps are counted only while the AC moves, and never across a gap in the frames");

    // ---- The tracker: which drawn matrix is the head, under which pairing ----
    for (int truthLag = 0; truthLag < 2; ++truthLag) {
        Tracker tr, onlyRoot;
        const double qps = 1e7;
        std::vector<Xf> chrs, heads;
        const uint64_t ibHead = 0x2555E0000ull, ibCore = 0x255820000ull;
        for (int k = 0; k < 240; ++k) {
            // The AC speeds up, slows down and turns; the head bobs on it.
            const float t = static_cast<float>(k) / 120.0f;
            const Xf ck = Yaw(40 * t, {30 * t + 6 * std::sin(3 * t), 0.5f * std::sin(2 * t), 10 * std::sin(t)});
            const Xf hk = FromQs({{0.1f, 8.6f + 0.15f * std::sin(5 * t), 0.5f}, AxisAngle({1, 0, 0}, 10), {1, 1, 1}});
            chrs.push_back(ck);
            heads.push_back(hk);
            ReadRec r;
            r.qpc = static_cast<int64_t>(k) * 83333;
            r.hasChr = true;
            r.chr = ck;
            r.has[0] = true;
            r.ref[0] = Compose(hk, ck).t;
            r.has[1] = true;
            r.ref[1] = Compose(restModel, ck).t;
            r.has[2] = true;
            r.ref[2] = ck.t + V3{0, 6 + 9.57f, 0};
            tr.AddRead(r, qps);
            if (k - truthLag < 0) continue;
            // The frame's draws, recorded 3 ms after the read: drawn from this read's frame, or the one before.
            const Xf cd = chrs[static_cast<size_t>(k - truthLag)], hd = heads[static_cast<size_t>(k - truthLag)];
            Sample s;
            s.frame = static_cast<uint32_t>(k + 1);
            s.qpc = r.qpc + 30000;
            s.ib = ibHead;
            s.count = 1116;
            s.first = 270512;
            s.hit.place = PlaceId(rv::drawhide::SourceOfTable(1, 0), 0x140, rv::drawhide::kCols);
            s.hit.interp = kWorld;
            s.hit.xf = Compose(hd, cd);
            const bool first = tr.AddSample(s);
            const bool again = tr.AddSample(s);  // the same draw in a second pass of the frame
            if (k == 100) Check(first && !again, "tracker: a place counts once a frame, however many passes draw it");
            Sample same = s;  // the head's second mesh: another key, the same matrix
            same.count = 30;
            tr.AddSample(same);
            Sample core = s;
            core.ib = ibCore;
            core.hit.xf = Compose(FromQs({{0, 7.0f, 0.2f}, {}, {1, 1, 1}}), cd);
            tr.AddSample(core);
            Sample root = s;
            root.ib = ibCore;
            root.hit.place = PlaceId(rv::drawhide::SourceOfTable(0, 1), 0x40, rv::drawhide::kRows);
            root.hit.interp = kRoot;
            root.hit.xf = cd;
            tr.AddSample(root);
            Sample rootRest = root;  // the same matrix applied to the rest head
            rootRest.hit.interp = kSkin;
            rootRest.hit.xf = Compose(restModel, cd);
            tr.AddSample(rootRest);
            onlyRoot.AddRead(r, qps);
            onlyRoot.AddSample(root);
            onlyRoot.AddSample(rootRest);
            if (k % 120 == 119) tr.EndSecond();
        }
        Check(tr.Reads().back().speed > 5.0f, "tracker: the AC's speed from its reads");
        std::vector<int> shared;
        const std::vector<int> top = tr.Top(8, &shared);
        Check(top.size() == 4 && shared.size() == 4 && shared[0] == 2 && tr.Slots()[static_cast<size_t>(top[0])].ib == ibHead &&
                  tr.Slots()[static_cast<size_t>(top[1])].interp == kSkin && tr.Slots()[static_cast<size_t>(top[2])].ib == ibCore &&
                  tr.Slots()[static_cast<size_t>(top[2])].interp == kWorld && tr.Slots()[static_cast<size_t>(top[3])].interp == kRoot,
              "tracker: the head's place first (its two draws as one), the rest head on the root, the core's, the root last");
        const Slot& hs = tr.Slots()[static_cast<size_t>(top[0])];
        const StepStat &right = hs.st[truthLag][0], &other = hs.st[1 - truthLag][0];
        // The AC does 25 to 48 m/s here: a frame of travel is 0.2 to 0.4 m.
        Check(right.Jitter() >= 0 && right.Jitter() < 0.001f && right.Spread() < 0.001f && rv::camwrite::Len(right.Mean()) < 0.001f &&
                  other.Jitter() > 3 * right.Jitter() + 0.001f && rv::camwrite::Len(other.Mean()) > 0.2f && other.Spread() > 0.02f,
              truthLag == 0 ? "drawn from the read just before: on the pose under that pairing; a frame of travel off under the other"
                            : "drawn a frame behind: on the pose against the read before; a frame of travel off against the newest");
        const StepStat& rest = hs.st[truthLag][1];
        Check(rest.Spread() > 0.05f && rest.Jitter() < 0.01f && std::fabs(rest.Mean().y + 0.97f) < 0.05f,
              "against the rest pose the same matrix bobs (the animation: it wanders 10 cm, in steps of millimetres), 0.97 m under it");
        Check(std::fabs(hs.st[truthLag][2].Mean().y + 6.97f) < 0.05f, "... and sits 6.97 m under today's anchor");
        const Slot& rs = tr.Slots()[static_cast<size_t>(top[3])];
        Check(rs.st[truthLag][0].Jitter() < 0.002f && rv::camwrite::Len(rs.st[truthLag][0].Mean()) < 0.002f,
              "the root's matrix is held against the character's origin: on it, steady under the true pairing");
        const int best = tr.Best();
        const DrawHead dh = tr.Head(best);
        Check(best == top[0] && dh.ok && dh.interp == kWorld && tr.Best() == best, "the drawn head for the camera: the head's place, and it stays");
        Check(Tracker::IsRestHead(tr.Slots()[static_cast<size_t>(top[1])]) && !Tracker::IsRestHead(hs) && onlyRoot.Best() < 0 &&
                  onlyRoot.Top(8).size() == 2,
              "only the root's matrix drawn (the parts skinned from it): the rest head on it is no drawn head while a pose tells");
        // Placed on the next frame's matrix it predicts where that frame's head is drawn (the animation moved on by
        // one frame only: under 2 cm here).
        const Xf next = Yaw(40 * 2.0f, {30 * 2.0f + 6 * std::sin(6.0f), 0.5f * std::sin(4.0f), 10 * std::sin(2.0f)});
        const Xf placed = Compose(dh.local, truthLag == 0 ? next : chrs.back());
        const Xf truth = Compose(heads.back(), truthLag == 0 ? next : chrs.back());
        Check(truthLag == 1 || rv::camwrite::Len(placed.t - truth.t) < 0.02f, "the drawn head on this frame's matrix is where the head is drawn");
        const std::vector<uint64_t> keys = tr.Keys(kMostTracked);
        Check(keys.size() == 3 && keys[0] == rv::drawhide::KeyId(ibHead, 1116, 270512), "the keys looked at every frame: the head's first");
        // Unseen for a while: no longer live, no drawn head.
        Sample late;
        late.frame = 241 + Tracker::kStale + 5;
        late.qpc = 240 * 83333;
        late.ib = 0x999;
        late.count = 6;
        late.hit.interp = kWorld;
        late.hit.xf = Compose(FromQs({{0, 7.5f, 0}, {}, {1, 1, 1}}), chrs.back());
        tr.AddSample(late);
        Check(tr.Best() < 0 && tr.Top(8).size() == 1, "a place not seen for 60 frames is not live: no drawn head from it");
        Sample early;
        early.qpc = -5;
        Tracker fresh;
        Check(!fresh.AddSample(early) && fresh.Slots().empty(), "a draw before any read is dropped");
    }
    {
        // More places than slots: the one unseen the longest is given up.
        Tracker tr;
        ReadRec r;
        r.hasChr = true;
        r.has[1] = true;
        tr.AddRead(r, 1e7);
        for (uint32_t i = 0; i < Tracker::kMostSlots + 10; ++i) {
            Sample s;
            s.qpc = 1;
            s.frame = i + 1;
            s.ib = 0x1000 + i;
            s.count = 3;
            tr.AddSample(s);
        }
        bool hasFirst = false, hasLast = false;
        for (const Slot& s : tr.Slots()) {
            hasFirst |= s.ib == 0x1000;
            hasLast |= s.ib == 0x1000 + Tracker::kMostSlots + 9;
        }
        Check(tr.Slots().size() == Tracker::kMostSlots && !hasFirst && hasLast, "the slots are bounded: the oldest place makes room");
    }

    // ---- Which draws are looked at ----
    int looked = 0;
    bool every = true;
    for (uint32_t draw = 1; draw <= 1000; ++draw) {
        bool seen = false;
        for (uint32_t frame = 0; frame < kEvery; ++frame) {
            const bool l = WantsLook(false, draw, frame);
            seen |= l;
            looked += l ? 1 : 0;
        }
        every &= seen;
    }
    Check(every && looked == 1000 && WantsLook(true, 7, 3), "every draw is looked at once in 128 frames; a tracked key in every frame");

    std::printf("%s (%d failure%s)\n", bridgetest::g_failures ? "FAILED" : "PASSED", bridgetest::g_failures,
                bridgetest::g_failures == 1 ? "" : "s");
    return bridgetest::g_failures ? 1 : 0;
}
