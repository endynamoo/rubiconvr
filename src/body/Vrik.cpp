// M3, the VRIK body, first build (body/Vrik.h, docs/VRIK-V1-BUILD.md): the switch file, the visits at the
// hook points, the reads and writes of the AC's pose through the game bridge, and the log. The maths is
// body/VrikMath.h's and the plan and book-keeping body/VrikPlan.h's (pure: vrik_math_selftest,
// vrik_plan_selftest).
//
// Threads and locks. One lock (g_lock) guards everything here. A visit is one look at the pose (and the write,
// when the visit is the chosen hook point):
// - `camera`: our thread, woken by Kick (the camera watcher saw the game's write); it also re-reads the file
//   every 250 ms and writes the log once a second, so no game or XR thread ever logs or waits for the file;
// - `present` and `render`: the game's own threads, inside our hooks in dxgi.dll and D3D12Core.dll: they only
//   TRY the lock (a visit that finds it taken is skipped and counted), and do no more than read the two arrays,
//   compare, and, when chosen, solve and write a few dozen bones;
// - `pose`: a second thread of ours, only while the file says `at pose`: it polls the bones we wrote and
//   writes again the moment they are no longer ours (the game wrote its pose), yielding between looks.
// Nothing is written unless camwrite::AcEyesOn() (the head camera at the AC's eyes, in play).
#include "body/Vrik.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "body/AcLayout.h"
#include "body/CamRig.h"
#include "body/VrikMath.h"
#include "body/VrikPlan.h"
#include "bridge/Bridge.h"
#include "bridge/Objects.h"
#include "common/Log.h"
#include "input/PadSnapshot.h"
#include "render/CamWrite.h"
#include "xr/HandPose.h"
#include "xr/StereoPose.h"
#include "xr/XrInput.h"
#include "xr/XrStereo.h"

namespace rv::vrik {
namespace {

using bridge::Memory;

std::atomic<bool> g_started{false};
std::atomic<bool> g_any{false};    // the file asks for something
std::atomic<int> g_at{-1};         // the write's hook point while the file asks for a write, else -1
std::atomic<bool> g_lookAll{false};  // every hook point looks (probe, test raise); else only the write's own
std::atomic<bool> g_kicked{false};
std::atomic<uint32_t> g_busy[kHooks];  // visits skipped because the lock was taken
HANDLE g_kick = nullptr;
std::atomic<bool> g_poseThread{false};
std::wstring g_dir;
double g_qpcPerSec = 1.0;

SRWLOCK g_lock = SRWLOCK_INIT;

// ---- Under g_lock -----------------------------------------------------------------------------------------

Config g_cfg;
std::string g_fileText;
bool g_hadFile = false;

body::Layout g_layout;
uint32_t g_layoutGen = 0;
bool g_layoutNew = false;        // the probe's once-per-layout lines are owed
std::vector<Qs> g_restModel;     // the skeleton's rest pose in model space
ArmBones g_arm[2];
int g_head = -1, g_testBone = -1;
std::vector<int> g_testTree;     // the test bone and every bone below it
std::vector<int> g_watch;        // the bones whose bytes tell when the game writes the pose: both arms
bool g_haveCone[2] = {};
V3 g_coneLocal[2];               // the rest upper arm's direction in the shoulder joint's own frame
bool g_localTrusted = false;     // the array next to the model one composed into it at least once

Ledger g_ledger;
PoseClock g_clock;
GoalSmoother g_smooth[2];
float g_fade[2] = {};
int64_t g_lastWriteQpc = 0;

// The pose's two arrays, as found at a visit.
struct Buffers {
    uint64_t owner = 0;
    uint64_t local = 0, model = 0;  // the arrays' data (local 0: not there)
    uint32_t localOff = 0, modelOff = 0;
    int n = 0;
    bool Same(const Buffers& o) const { return owner == o.owner && local == o.local && model == o.model && n == o.n; }
};
Buffers g_fast;            // the last visit's, for the pose thread's quick look
uint64_t g_fastTick = 0;

std::vector<uint8_t> g_bytes[kArrays], g_again;
std::vector<Qs> g_base[kArrays], g_new;

struct ArmLine {
    bool tried = false;
    ArmSolved solved;
    HandGoal goal;
    float scale = 0, fade = 0;
    bool hand = false;
};

struct Stats {
    uint32_t visits[kHooks] = {}, writes[kHooks] = {};
    uint32_t syncOk[kHooks] = {}, syncAll[kHooks] = {};
    uint32_t gateOff = 0, noPose = 0, planFail = 0, refused = 0, moved = 0;
    uint32_t polls = 0, reasserts = 0;
    uint32_t restored = 0, restoredGone = 0;
    int modelBones = 0, localBones = 0;
    const char* why = "";  // the last reason nothing was written (a constant)
    ArmLine arm[2];
    bool haveYaw = false;
    float viewYawDeg = 0, modelYawDeg = 0, usedYawDeg = 0;
    const char* armsWhy = "";
};
Stats g_stats;

// ---- Small things -------------------------------------------------------------------------------------------

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    dir.resize(slash == std::wstring::npos ? 0 : slash + 1);
    return dir;
}

int64_t Qpc() {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}

bool ReadText(std::string* out) {
    HANDLE f = CreateFileW((g_dir + kFile).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char buf[4096];
    DWORD got = 0;
    const BOOL ok = ReadFile(f, buf, sizeof(buf) - 1, &got, nullptr);
    CloseHandle(f);
    if (!ok) return false;
    out->assign(buf, got);
    return true;
}

float WrapRad(float a) {
    a = std::fmod(a + kPi, 2 * kPi);
    if (a < 0) a += 2 * kPi;
    return a - kPi;
}

const std::string& BoneName(int i) {
    static const std::string none = "-";
    return i >= 0 && i < g_layout.skeleton.Count() ? g_layout.skeleton.bones[i] : none;
}

// ---- The layout: the AC eyes' finding, copied when it changes ---------------------------------------------------

bool LayoutStale() { return acEyes::LayoutGeneration() != g_layoutGen || g_layoutGen == 0; }

void RefreshLayout() {
    if (!LayoutStale()) return;
    // What we wrote went into the old layout's arrays: never put back through a new one's addresses.
    g_ledger.Clear();
    g_clock.Reset();
    g_layoutGen = acEyes::CopyLayout(&g_layout);
    g_layoutNew = true;
    g_localTrusted = false;
    g_fast = Buffers{};
    g_smooth[0].Reset();
    g_smooth[1].Reset();
    g_fade[0] = g_fade[1] = 0;
    const body::Skeleton& k = g_layout.skeleton;
    g_restModel.assign(k.reference.size(), Qs{});
    for (int i = 0; i < static_cast<int>(k.reference.size()); ++i) ModelFromLocal(k.reference, k.parents, i, &g_restModel[i]);
    g_head = k.Find("Head");
    g_watch.clear();
    for (int side = 0; side < 2; ++side) {
        g_arm[side] = FindArm(k.bones, k.parents, side);
        const ArmBones& a = g_arm[side];
        g_haveCone[side] = false;
        if (!a.Usable()) continue;
        for (int b : Subtree(k.parents, a.upper)) g_watch.push_back(b);
        const int frame = a.joint >= 0 ? a.joint : a.clavicle;
        const int n = static_cast<int>(g_restModel.size());
        if (frame >= 0 && frame < n && a.upper < n && a.fore < n) {
            V3 dir = g_restModel[a.fore].t - g_restModel[a.upper].t;
            if (Unit(&dir)) {
                g_coneLocal[side] = Rot(QConj(g_restModel[frame].q), dir);
                g_haveCone[side] = true;
            }
        }
    }
    g_testBone = -1;
    g_testTree.clear();
}

// The pose's arrays from the player, every step re-read and checked. The AC eyes found one array of
// hkQsTransform (model space at +0x78 of its object in 1.9.0.0, run32); an hkaPose keeps its local array one
// hkArray (0x10) before its model array, so the other one is looked for there and used only when it is a
// second array of the same count.
bool Resolve(Buffers* out, const char** why) {
    Memory& m = bridge::Mem();
    const body::Layout& L = g_layout;
    const int n = L.skeleton.Count();
    if (!L.ok || !L.hasPose) {
        *why = "the AC's moving pose is not found (yet)";
        return false;
    }
    if (L.rep != body::BoneRep::Qs || L.countIsEnd || L.space == body::PoseSpace::Unknown || L.arrayOff < 0x10) {
        *why = "the pose found is not an hkArray of hkQsTransform";
        return false;
    }
    if (!m.HasVtable(L.player, L.playerVt)) {
        *why = "the player object is gone";
        return false;
    }
    Buffers b;
    if (!body::FollowPath(m, L.player, L.poseOwner, &b.owner)) {
        *why = "the path to the pose's object no longer leads there";
        return false;
    }
    b.n = n;
    const bool foundModel = L.space == body::PoseSpace::Hierarchical;
    b.modelOff = foundModel ? L.arrayOff : L.arrayOff + 0x10;
    b.localOff = foundModel ? L.arrayOff - 0x10 : L.arrayOff;
    body::HkArray local, model;
    const bool haveLocal = m.Read(static_cast<uintptr_t>(b.owner + b.localOff), &local) && bridge::PlausiblePointer(local.data) &&
                           local.size == n;
    const bool haveModel = m.Read(static_cast<uintptr_t>(b.owner + b.modelOff), &model) && bridge::PlausiblePointer(model.data) &&
                           model.size == n;
    if (!(foundModel ? haveModel : haveLocal)) {
        *why = "the pose's array is not where it was (its pointer or count changed)";
        return false;
    }
    if (!haveModel) {
        *why = "no model array next to the local one";
        return false;
    }
    b.model = model.data;
    b.local = haveLocal && local.data != model.data ? local.data : 0;
    *out = b;
    return true;
}

bool ReadArray(uint64_t data, int n, std::vector<uint8_t>* out) {
    out->resize(static_cast<size_t>(n) * kQs);
    return bridge::Mem().ReadBytes(static_cast<uintptr_t>(data), out->data(), out->size());
}

void Decode(const std::vector<uint8_t>& bytes, std::vector<Qs>* out) {
    const size_t n = bytes.size() / kQs;
    out->resize(n);
    for (size_t i = 0; i < n; ++i) (*out)[i] = body::LoadQs(bytes.data() + i * kQs);
}

uint64_t WatchHash(const std::vector<uint8_t>& bytes) {
    uint64_t h = 1469598103934665603ull;
    for (int b : g_watch)
        if (static_cast<size_t>(b + 1) * kQs <= bytes.size()) h = HashBytes(bytes.data() + b * kQs, kQs, h);
    return h;
}

// ---- Putting back -----------------------------------------------------------------------------------------------

// Every bone that still holds what we wrote gets the game's own bytes back: each is read now, and only one
// that is still ours is written. The game rewrites its pose every frame anyway; this matters when it does not
// (a pause), and when a bone we posed is left to the game again.
void PutBack(const Buffers& b, const Kept& k) {
    Memory& m = bridge::Mem();
    const uint64_t data = k.array == Array::Local ? b.local : b.model;
    uint8_t now[kQs];
    if (data && k.bone >= 0 && k.bone < b.n && m.ReadBytes(static_cast<uintptr_t>(data + k.bone * kQs), now, kQs) &&
        std::memcmp(now, k.ours, kQs) == 0 && m.WriteBytes(static_cast<uintptr_t>(data + k.bone * kQs), k.game, kQs))
        ++g_stats.restored;
    else ++g_stats.restoredGone;
}

void Restore() {
    Buffers b;
    const char* why = "";
    const bool found = Resolve(&b, &why);
    for (const Kept& k : g_ledger.All()) {
        if (!k.live) continue;
        if (found) PutBack(b, k);
        else ++g_stats.restoredGone;
    }
    g_ledger.Clear();
    g_smooth[0].Reset();
    g_smooth[1].Reset();
    g_fade[0] = g_fade[1] = 0;
}

// ---- The new pose --------------------------------------------------------------------------------------------------

bool SaneBones(const std::vector<Qs>& pose, const std::vector<int>& bones) {
    for (int b : bones)
        if (b < 0 || static_cast<size_t>(b) >= pose.size() || !body::PlausibleQs(pose[b])) return false;
    return true;
}

// `test raise`: one bone turned about a model axis.
bool TestPose(const std::vector<int16_t>& parents, std::vector<Qs>* pose) {
    if (g_testBone < 0) {
        g_testBone = g_layout.skeleton.Find(g_cfg.bone);
        g_testTree = Subtree(parents, g_testBone);
    }
    if (g_testBone < 0) {
        g_stats.why = "the skeleton has no bone of the test's name";
        return false;
    }
    if (!SaneBones(*pose, g_testTree)) {
        g_stats.why = "the test bone's values are not sane";
        return false;
    }
    const V3 axis{g_cfg.axis == 0 ? 1.0f : 0.0f, g_cfg.axis == 1 ? 1.0f : 0.0f, g_cfg.axis == 2 ? 1.0f : 0.0f};
    TurnSubtree(pose, parents, g_testBone, AxisAngle(axis, g_cfg.deg * kRad), g_cfg.subtree);
    return true;
}

// `arms on`: both arms toward the controllers.
bool ArmsPose(const std::vector<int16_t>& parents, const std::vector<Qs>& base, std::vector<Qs>* pose, float dt) {
    stereo::Pose ref;
    uint32_t refGen = 0;
    float refYaw = 0;
    stereo::HeadSnapshot head;
    if (!camwrite::HeadReference(&ref, &refGen, &refYaw) || !xrstereo::ReadPose(&head) || !head.valid) {
        g_stats.armsWhy = "no head pose or no head reference";
        return false;
    }
    const uint64_t now = GetTickCount64();
    stereo::HandsSnapshot hands;
    const bool haveHands = xrinput::NewestHands(&hands) && now - hands.tickMs < 250;
    if (g_head < 0 || static_cast<size_t>(g_head) >= base.size() || !g_arm[0].Usable() || !g_arm[1].Usable()) {
        g_stats.armsWhy = "the skeleton has no Head bone or not both arm chains";
        return false;
    }
    if (!SaneBones(base, g_watch) || !body::PlausibleQs(base[g_head])) {
        g_stats.armsWhy = "the pose's arm bones are not sane";
        return false;
    }
    ModelAxes axes;
    AxesFromShoulders(base[g_arm[0].upper].t, base[g_arm[1].upper].t, &axes);

    MapSettings map;
    map.flipX = g_cfg.flipX;
    map.fromShoulder = g_cfg.fromShoulder;
    // The view's base yaw against the model's own: the head camera's last facing, and the physics module's
    // rotation (body/CamRig.h's chain: its +Z is the AC's front, run35).
    float viewYaw = 0;
    const auto& t = bridge::Table();
    acplace::RigRead rig;
    const bool rigOk = acplace::ReadRig(bridge::Mem(), t.Get(bridge::Addr::WorldChrMan), t.Get(bridge::Addr::WorldChrManVtable),
                                        t.Get(bridge::Addr::PlayerInsVtable), 0, &rig) == acplace::RigFail::None &&
                       rig.chrIsPlayer && rig.place.hasRot;
    const bool haveView = camwrite::LastFacingYaw(&viewYaw);
    g_stats.haveYaw = rigOk && haveView;
    g_stats.viewYawDeg = viewYaw / kRad;
    g_stats.modelYawDeg = rig.place.yawDeg;
    map.yawRad = g_cfg.yawOffsetDeg * kRad;
    if (g_cfg.yawFromView && rigOk && haveView) map.yawRad += WrapRad(viewYaw - rig.place.yawDeg * kRad);
    g_stats.usedYawDeg = WrapRad(map.yawRad) / kRad;

    padsnapshot::Published pad;
    const bool havePad = g_cfg.fingers && xrinput::NewestPad(pad) && padsnapshot::Live(pad, now, 250);
    bool any = false;
    for (int side = 0; side < 2; ++side) {
        ArmLine& line = g_stats.arm[side];
        line = ArmLine{};
        if (!(side == 0 ? g_cfg.left : g_cfg.right)) continue;
        const ArmBones& a = g_arm[side];
        const bool hand = haveHands && hands.valid[side];
        // A quarter of a second in and out, so a hand that appears or is lost does not snap the arm.
        g_fade[side] = std::clamp(g_fade[side] + (hand ? 4.0f : -4.0f) * std::clamp(dt, 0.0f, 0.1f), 0.0f, 1.0f);
        line.tried = true;
        line.hand = hand;
        line.fade = g_fade[side];
        if (!(g_fade[side] > 0)) {
            g_smooth[side].Reset();
            continue;
        }
        const float armLen = Len(base[a.fore].t - base[a.upper].t) + Len(base[a.wrist].t - base[a.fore].t) +
                             Len(base[a.hand].t - base[a.wrist].t);
        map.scale = g_cfg.autoScale ? armLen / g_cfg.humanArm : g_cfg.scale;
        line.scale = map.scale;
        HandGoal goal = g_smooth[side].g;
        if (hand || !g_smooth[side].have) {
            const V3 anchor = g_cfg.fromShoulder ? base[a.upper].t : base[g_head].t;
            goal = g_smooth[side].Step(MapHand(ref, head.head, hands.grip[side], anchor, side, map), dt, g_cfg.smooth);
        }
        line.goal = goal;
        ArmGoal g;
        g.grip = goal.grip;
        g.haveHand = g_cfg.wrist;
        g.fingers = goal.fingers;
        g.thumb = goal.thumb;
        g.pole = ElbowPole(axes, side, g_cfg.elbowOut, g_cfg.elbowDown, g_cfg.elbowBack);
        g.up = axes.up;
        const int frame = a.joint >= 0 ? a.joint : a.clavicle;
        if (g_haveCone[side] && frame >= 0 && static_cast<size_t>(frame) < base.size() && body::PlausibleQs(base[frame])) {
            g.coneAxis = Rot(base[frame].q, g_coneLocal[side]);
            g.haveCone = Unit(&g.coneAxis);
        }
        g.haveHinge = HingeAxis(g_cfg.hinge, &g.hingeLocal);
        g.weight = g_cfg.weight * g_fade[side];
        line.solved = SolveArm(pose, parents, a, g, g_cfg.limits);
        if (!line.solved.ok) continue;
        any = true;
        if (havePad) {
            const float curl = (side == 0 ? pad.pad.leftTrigger : pad.pad.rightTrigger) / 255.0f;
            CurlFingers(pose, parents, a, curl * g_fade[side], g_cfg.fingerDeg, g_cfg.fingerFlip);
        }
    }
    if (!any) g_stats.armsWhy = haveHands ? "no arm could be solved (the lines below say why)" : "no hand poses (controllers off, or not tracked)";
    else g_stats.armsWhy = "";
    return any;
}

// ---- A visit ---------------------------------------------------------------------------------------------------------

// The pose thread's quick look: true when every array we wrote still starts with our bytes (nothing to do).
bool StillOurs() {
    if (!g_fast.model || GetTickCount64() - g_fastTick > 100 || !g_ledger.AnyLive()) return false;
    bool seen[kArrays] = {};
    for (const Kept& k : g_ledger.All()) {
        const int a = static_cast<int>(k.array);
        if (!k.live || seen[a]) continue;
        seen[a] = true;
        const uint64_t data = k.array == Array::Local ? g_fast.local : g_fast.model;
        uint8_t now[kQs];
        if (!data || !bridge::Mem().ReadBytes(static_cast<uintptr_t>(data + k.bone * kQs), now, kQs) ||
            std::memcmp(now, k.ours, kQs) != 0)
            return false;
    }
    return true;
}

void VisitLocked(Hook hook) {
    const int h = static_cast<int>(hook);
    if (hook == Hook::Pose && StillOurs()) {
        ++g_stats.polls;
        return;
    }
    ++g_stats.visits[h];
    // A new layout is copied on our own threads only (it allocates): the game's threads skip until then.
    if (hook == Hook::Camera || hook == Hook::Pose) RefreshLayout();
    else if (LayoutStale()) return;
    // Nothing, not even a look, unless the head camera sits at the AC's eyes in play.
    if (!camwrite::AcEyesOn()) {
        ++g_stats.gateOff;
        g_stats.why = "the head camera is not at the AC's eyes (garage, menu, scene, loading, or no `anchor ac`)";
        if (!g_ledger.All().empty()) Restore();
        return;
    }
    Buffers b;
    const char* why = "";
    if (!Resolve(&b, &why)) {
        ++g_stats.noPose;
        g_stats.why = why;
        g_ledger.Clear();  // the arrays are gone: nothing of ours is left to put back
        return;
    }
    g_fast = b;
    g_fastTick = GetTickCount64();
    Memory& m = bridge::Mem();
    const int kLocal = static_cast<int>(Array::Local), kModel = static_cast<int>(Array::Model);
    if (!ReadArray(b.model, b.n, &g_bytes[kModel]) || (b.local && !ReadArray(b.local, b.n, &g_bytes[kLocal]))) {
        ++g_stats.noPose;
        g_stats.why = "the pose's arrays could not be read";
        return;
    }
    if (!b.local) g_bytes[kLocal].clear();
    if (hook == Hook::Pose) {
        // The game may be in the middle of writing: wait for two equal looks (a few at most).
        for (int tries = 0; tries < 4; ++tries) {
            if (!ReadArray(b.model, b.n, &g_again)) break;
            const bool same = g_again == g_bytes[kModel];
            g_bytes[kModel].swap(g_again);
            if (same) break;
        }
        if (b.local) ReadArray(b.local, b.n, &g_bytes[kLocal]);
        ++g_stats.reasserts;
    }

    // When the game writes the pose, and whether what we wrote is still there.
    const std::vector<int16_t>& parents = g_layout.skeleton.parents;
    for (int a = 0; a < kArrays; ++a) {
        if (g_bytes[a].empty()) continue;
        g_clock.Visit(static_cast<Array>(a), hook, WatchHash(g_bytes[a]));
        g_ledger.Look(static_cast<Array>(a), hook, g_bytes[a].data(), static_cast<size_t>(b.n));
    }
    // Whether the two arrays are one pose right now (and so whether the second one is the local array at all).
    Decode(g_bytes[kModel], &g_base[kModel]);
    if (b.local) {
        Decode(g_bytes[kLocal], &g_base[kLocal]);
        const PoseSync sync = CheckSync(g_base[kLocal], g_base[kModel], parents);
        ++g_stats.syncAll[h];
        if (sync.checked && sync.agree * 10 >= sync.checked * 9) {
            ++g_stats.syncOk[h];
            g_localTrusted = true;
        }
    }

    const bool wants = g_cfg.Writes() && bridge::Has(bridge::Feature::BodyWrite);
    if (!wants) {
        if (g_cfg.Writes()) g_stats.why = "the bridge's body write is off (not the known build)";
        if (!g_ledger.All().empty()) Restore();
        return;
    }
    if (hook != g_cfg.at) return;

    // The game's own pose: the arrays as read, with the game's bytes back in every bone that still holds ours
    // (so a write that held is not turned again on top of itself).
    for (const Kept& k : g_ledger.All()) {
        const int a = static_cast<int>(k.array);
        if (!k.live || k.bone < 0 || k.bone >= b.n || g_bytes[a].empty()) continue;
        g_base[a][k.bone] = body::LoadQs(k.game);
    }
    const bool useLocal = b.local && g_localTrusted;
    Space space = g_cfg.space;
    if (!useLocal) {
        if (space == Space::Local) {
            g_stats.why = "space local, but no array next to the model one composes into it";
            ++g_stats.planFail;
            if (g_ledger.AnyLive()) Restore();
            return;
        }
        space = Space::Model;
    }
    const int64_t nowQpc = Qpc();
    const float dt = g_lastWriteQpc ? static_cast<float>(static_cast<double>(nowQpc - g_lastWriteQpc) / g_qpcPerSec) : 0.0f;
    g_lastWriteQpc = nowQpc;
    g_new = g_base[kModel];
    const bool posed = g_cfg.test ? TestPose(parents, &g_new) : ArmsPose(parents, g_base[kModel], &g_new, dt);
    if (!posed) {
        ++g_stats.planFail;
        if (!g_cfg.test) g_stats.why = g_stats.armsWhy;
        if (g_ledger.AnyLive()) Restore();  // nothing to pose (no hands): the game's own pose again
        return;
    }
    const Plan plan = PlanWrites(g_base[kModel], useLocal ? &g_base[kLocal] : nullptr, g_new, parents, space);
    if (!plan.ok) {
        ++g_stats.planFail;
        g_stats.why = plan.why;
        if (g_ledger.AnyLive()) Restore();
        return;
    }
    // Just before the write: the player, the path and the arrays once more.
    Buffers again;
    if (!Resolve(&again, &why) || !again.Same(b)) {
        ++g_stats.planFail;
        g_stats.why = "the pose moved between the look and the write";
        return;
    }
    bool wrote[kArrays] = {};
    for (const BoneWrite& w : plan.writes) {
        const int a = static_cast<int>(w.array);
        const uint64_t data = w.array == Array::Local ? b.local : b.model;
        uint8_t* cur = g_bytes[a].data() + static_cast<size_t>(w.bone) * kQs;
        uint8_t ours[kQs];
        std::memcpy(ours, cur, kQs);
        StoreQs(ours, w.value);
        if (!m.WriteBytes(static_cast<uintptr_t>(data + static_cast<uint64_t>(w.bone) * kQs), ours, kQs)) {
            ++g_stats.refused;
            continue;
        }
        g_ledger.Wrote(w.array, w.bone, ours, cur);
        std::memcpy(cur, ours, kQs);
        wrote[a] = true;
    }
    std::vector<Kept> stale;
    for (int a = 0; a < kArrays; ++a) {
        if (!wrote[a]) continue;
        g_ledger.Batch(static_cast<Array>(a), &stale);
        // A bone posed before and left to the game now (another test bone, an arm switched off).
        for (const Kept& k : stale) {
            PutBack(b, k);
            if (static_cast<size_t>(k.bone + 1) * kQs <= g_bytes[a].size()) std::memcpy(g_bytes[a].data() + k.bone * kQs, k.game, kQs);
        }
        stale.clear();
        g_clock.Left(static_cast<Array>(a), WatchHash(g_bytes[a]));
    }
    ++g_stats.writes[h];
    g_stats.modelBones = plan.modelBones;
    g_stats.localBones = plan.localBones;
    g_stats.moved += static_cast<uint32_t>(plan.writes.size());
    g_stats.why = "";
}

void Visit(Hook hook) {
    const bool ours = hook == Hook::Camera || hook == Hook::Pose;
    if (ours) {
        AcquireSRWLockExclusive(&g_lock);
    } else if (!TryAcquireSRWLockExclusive(&g_lock)) {
        g_busy[static_cast<int>(hook)].fetch_add(1, std::memory_order_relaxed);
        return;
    }
    VisitLocked(hook);
    ReleaseSRWLockExclusive(&g_lock);
}

// ---- The log (our thread) -----------------------------------------------------------------------------------------------

std::string Fmt(_Printf_format_string_ const char* fmt, ...) {
    char s[1280];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(s, sizeof(s), fmt, a);
    va_end(a);
    return s;
}

std::string HeldText(const Ledger& l, Array a) {
    std::string s;
    for (int h = 0; h < kHooks; ++h) {
        const HookCount& c = l.Count(a, static_cast<Hook>(h));
        if (!c.held && !c.reverted && !c.partly) continue;
        s += Fmt("%s%s %u held / %u partly / %u reverted", s.empty() ? "" : ", ", HookText(static_cast<Hook>(h)), c.held, c.partly,
                 c.reverted);
    }
    return s.empty() ? "no look yet" : s;
}

std::string ClockText(const PoseClock& c, Array a) {
    std::string s;
    for (int from = 0; from < kHooks; ++from) {
        for (int to = 0; to < kHooks; ++to) {
            const uint32_t n = c.Changed(a, static_cast<Hook>(from), static_cast<Hook>(to));
            if (n) s += Fmt("%s%s>%s %u", s.empty() ? "" : ", ", HookText(static_cast<Hook>(from)), HookText(static_cast<Hook>(to)), n);
        }
    }
    return s.empty() ? "no change seen" : s;
}

// The probe's lines for one arm from the arrays as read now (under the lock; logged after it).
void ProbeArm(int side, const Buffers& b, std::vector<std::string>* lines) {
    const ArmBones& a = g_arm[side];
    const char* name = side == 0 ? "L" : "R";
    if (!a.Usable()) {
        lines->push_back(Fmt("vrik: probe: %s arm: the skeleton has no UpperArm > ForeArm > Wrist/Hand chain by these names", name));
        return;
    }
    const std::vector<Qs>& model = g_base[static_cast<int>(Array::Model)];
    const std::vector<Qs>& local = g_base[static_cast<int>(Array::Local)];
    const std::vector<int16_t>& parents = g_layout.skeleton.parents;
    std::string chain;
    for (int bone : {a.clavicle, a.joint, a.upper, a.fore, a.wrist, a.hand, a.weapon}) {
        if (bone < 0 || static_cast<size_t>(bone) >= model.size()) continue;
        const Qs& x = model[bone];
        chain += Fmt("%s%s#%d<%d m(%.3f,%.3f,%.3f)", chain.empty() ? "" : " | ", BoneName(bone).c_str(), bone, parents[bone], x.t.x,
                     x.t.y, x.t.z);
        if (b.local && static_cast<size_t>(bone) < local.size()) {
            const Qs& l = local[bone];
            chain += Fmt(" l.t(%.3f,%.3f,%.3f) l.q(%.3f,%.3f,%.3f,%.3f)%s", l.t.x, l.t.y, l.t.z, l.q.x, l.q.y, l.q.z, l.q.w,
                         UnitScale(l) ? "" : " SCALED");
        }
    }
    lines->push_back(Fmt("vrik: probe: %s arm: ", name) + chain);
    const V3 s = model[a.upper].t, e = model[a.fore].t, w = model[a.wrist].t, g = model[a.hand].t;
    const float l1 = Len(e - s), l2 = Len(w - e), l3 = Len(g - w);
    // The bones' own axes, for the constants the solver should use one day: the direction each bone runs in
    // its own frame, and the elbow's hinge (upper x fore) in the upper arm's frame (only when it is bent).
    const V3 upperOwn = Rot(QConj(model[a.upper].q), UnitOr(e - s, V3{}));
    const V3 foreOwn = Rot(QConj(model[a.fore].q), UnitOr(w - e, V3{}));
    V3 hinge = Cross(e - s, w - e);
    const bool bent = Len(hinge) > 0.05f * l1 * l2 && Unit(&hinge);
    const V3 hingeOwn = bent ? Rot(QConj(model[a.upper].q), hinge) : V3{};
    V3 fingers, across;
    const bool hand = HandAxes(model, a, &fingers, &across);
    lines->push_back(Fmt("vrik: probe: %s arm: upper %.3f m, fore %.3f m, wrist to hand %.3f m (reach %.3f m); elbow %.1f deg; the "
                         "upper arm runs along its own (%.2f,%.2f,%.2f), the forearm along its own (%.2f,%.2f,%.2f); the hinge in the "
                         "upper arm's frame %s(%.2f,%.2f,%.2f); the hand's fingers point (%.2f,%.2f,%.2f), little to index "
                         "(%.2f,%.2f,%.2f) in model space%s",
                         name, l1, l2, l3, l1 + l2 + l3, InnerAngleDeg(s, e, w), upperOwn.x, upperOwn.y, upperOwn.z, foreOwn.x,
                         foreOwn.y, foreOwn.z, bent ? "" : "(too straight to tell) ", hingeOwn.x, hingeOwn.y, hingeOwn.z, fingers.x,
                         fingers.y, fingers.z, across.x, across.y, across.z, hand ? "" : " (no finger bones: not known)"));
}

// Once per layout: the chains by name with their rest lengths, the finger bones, the model's front.
void ProbeLayout(std::vector<std::string>* lines) {
    const body::Skeleton& k = g_layout.skeleton;
    lines->push_back(Fmt("vrik: probe: skeleton '%s', %d bones, the pose at %s +0x%X (%s); Head #%d", k.name.c_str(), k.Count(),
                         body::PathText(g_layout.poseOwner).c_str(), g_layout.arrayOff, body::SpaceText(g_layout.space), g_head));
    for (int side = 0; side < 2; ++side) {
        const ArmBones& a = g_arm[side];
        const char* name = side == 0 ? "L" : "R";
        if (!a.Usable()) continue;
        std::string chain;
        for (int bone = a.hand; bone >= 0 && bone < k.Count(); bone = k.parents[bone]) {
            const float rest = static_cast<size_t>(bone) < k.refT.size() ? Len(k.refT[bone]) : 0.0f;
            chain = Fmt("%s#%d(%.3f m)", BoneName(bone).c_str(), bone, rest) + (chain.empty() ? "" : " > ") + chain;
            if (bone == a.clavicle) break;
        }
        lines->push_back(Fmt("vrik: probe: %s chain, each with its rest distance from its parent: ", name) + chain);
        std::string fingers;
        for (int f = 0; f < kFingers; ++f) {
            for (int j = 0; j < kFingerJoints; ++j) {
                const int bone = a.finger[f][j];
                if (bone < 0) continue;
                const float rest = static_cast<size_t>(bone) < k.refT.size() ? Len(k.refT[bone]) : 0.0f;
                fingers += Fmt("%s%s#%d<%d %.3f m", fingers.empty() ? "" : ", ", BoneName(bone).c_str(), bone, k.parents[bone], rest);
            }
        }
        lines->push_back(Fmt("vrik: probe: %s hand: %d finger bone(s)%s%s; weapon bone %s#%d; %d bones move with the upper arm", name,
                             a.fingerBones, a.fingerBones ? ": " : "", fingers.c_str(), BoneName(a.weapon).c_str(), a.weapon,
                             static_cast<int>(Subtree(k.parents, a.upper).size())));
    }
    if (g_arm[0].Usable() && g_arm[1].Usable() && static_cast<size_t>(g_arm[1].upper) < g_restModel.size() &&
        static_cast<size_t>(g_arm[0].upper) < g_restModel.size()) {
        ModelAxes ax;
        const V3 l = g_restModel[g_arm[0].upper].t, r = g_restModel[g_arm[1].upper].t;
        if (AxesFromShoulders(l, r, &ax))
            lines->push_back(Fmt("vrik: probe: the rest pose's shoulders: left (%.2f,%.2f,%.2f), right (%.2f,%.2f,%.2f): the model's "
                                 "right is (%.2f,%.2f,%.2f), so its front is (%.2f,%.2f,%.2f), %.0f deg from +Z (yaw_offset takes "
                                 "that when it is not 0)",
                                 l.x, l.y, l.z, r.x, r.y, r.z, ax.right.x, ax.right.y, ax.right.z, ax.fwd.x, ax.fwd.y, ax.fwd.z,
                                 body::YawDeg(ax.fwd)));
    }
}

// The probe's look at the pose object itself: is it an hkaPose (skeleton pointer, local array, model array,
// bone flags, two sync bytes)?
void ProbePose(const Buffers& b, std::vector<std::string>* lines) {
    Memory& m = bridge::Mem();
    uint64_t skel = 0;
    const bool haveSkel = b.localOff >= 8 && m.Read(static_cast<uintptr_t>(b.owner + b.localOff - 8), &skel);
    body::HkArray flags;
    std::string flagText = "unreadable";
    if (m.Read(static_cast<uintptr_t>(b.owner + b.modelOff + 0x10), &flags)) {
        flagText = Fmt("pointer 0x%llX, count %d", static_cast<unsigned long long>(flags.data), flags.size);
        std::vector<uint32_t> f(static_cast<size_t>(b.n));
        if (flags.size == b.n && bridge::PlausiblePointer(flags.data & ~7ull) &&
            m.ReadBytes(static_cast<uintptr_t>(flags.data), f.data(), f.size() * 4)) {
            // The values in use, most common first (up to four).
            std::vector<std::pair<uint32_t, int>> seen;
            for (uint32_t v : f) {
                auto it = std::find_if(seen.begin(), seen.end(), [v](const auto& p) { return p.first == v; });
                if (it == seen.end()) seen.push_back({v, 1});
                else ++it->second;
            }
            std::sort(seen.begin(), seen.end(), [](const auto& x, const auto& y) { return x.second > y.second; });
            flagText += ", values";
            for (size_t i = 0; i < seen.size() && i < 4; ++i) flagText += Fmt(" 0x%X x%d", seen[i].first, seen[i].second);
            if (seen.size() > 4) flagText += Fmt(" and %d more", static_cast<int>(seen.size() - 4));
        }
    }
    uint8_t sync[2] = {0xFF, 0xFF};
    m.ReadBytes(static_cast<uintptr_t>(b.owner + b.modelOff + 0x20), sync, 2);
    lines->push_back(Fmt("vrik: probe: the pose's object 0x%llX: local array +0x%X -> 0x%llX%s, model array +0x%X -> 0x%llX, %d bones "
                         "each; the pointer before them (+0x%X) %s the skeleton; after them (+0x%X) an array: %s; then two bytes "
                         "%u, %u (an hkaPose keeps: skeleton, local, model, bone flags, modelInSync, localInSync)",
                         static_cast<unsigned long long>(b.owner), b.localOff, static_cast<unsigned long long>(b.local),
                         b.local ? "" : " (NOT a second array of that count)", b.modelOff, static_cast<unsigned long long>(b.model), b.n,
                         b.localOff - 8, haveSkel && skel == g_layout.skeleton.address ? "IS" : "is NOT", b.modelOff + 0x10,
                         flagText.c_str(), static_cast<unsigned>(sync[0]), static_cast<unsigned>(sync[1])));
    if (b.local) {
        const PoseSync s = CheckSync(g_base[static_cast<int>(Array::Local)], g_base[static_cast<int>(Array::Model)],
                                     g_layout.skeleton.parents);
        lines->push_back(Fmt("vrik: probe: local composed up the parents equals model for %d of %d bones now (worst %.4f m at '%s', "
                             "%.2f deg): %s",
                             s.agree, s.checked, s.worstM, BoneName(s.worstBone).c_str(), s.worstDeg,
                             s.checked && s.agree * 10 >= s.checked * 9 ? "the two arrays are one pose"
                                                                        : "NOT one pose at this moment"));
    }
}

void Second() {
    std::vector<std::string> lines;
    AcquireSRWLockExclusive(&g_lock);
    const Config cfg = g_cfg;
    const Stats st = g_stats;
    const bool gate = camwrite::AcEyesOn();
    RefreshLayout();
    uint32_t busy[kHooks];
    for (int h = 0; h < kHooks; ++h) busy[h] = g_busy[h].exchange(0, std::memory_order_relaxed);
    if (cfg.Any()) {
        lines.push_back(Fmt("vrik: %s | the AC eyes' gate %s | visits: camera %u, present %u (%u skipped), render %u (%u skipped), "
                            "pose %u (%u quick looks)%s%s",
                            cfg.Writes() ? (cfg.test ? "test raise" : "arms on") : "probe", gate ? "on" : "OFF", st.visits[0],
                            st.visits[1], busy[1], st.visits[2], busy[2], st.visits[3], st.polls,
                            st.noPose || st.gateOff ? "; waiting: " : "", st.noPose || st.gateOff ? st.why : ""));
        if (cfg.Writes()) {
            const uint32_t w = st.writes[static_cast<int>(cfg.at)];
            lines.push_back(Fmt("vrik: written at %s: %u time(s) this second (%d model + %d local bone(s) each; %u refused by the "
                                "bridge)%s%s",
                                HookText(cfg.at), w, st.modelBones, st.localBones, st.refused, w ? "" : "; NOT written: ",
                                w ? "" : st.why));
            lines.push_back("vrik: still ours at the first look from each hook point after a write: model array: " +
                            HeldText(g_ledger, Array::Model) + " | local array: " + HeldText(g_ledger, Array::Local));
            if (cfg.at == Hook::Pose)
                lines.push_back(Fmt("vrik: at pose: the game took the bones back %u time(s) this second (each written again at once)",
                                    st.reasserts));
        }
        lines.push_back("vrik: the game changed the arms' bones between hook points: model array: " + ClockText(g_clock, Array::Model) +
                        " | local array: " + ClockText(g_clock, Array::Local));
        lines.push_back(Fmt("vrik: local composes into model (looks that agreed / all): camera %u/%u, present %u/%u, render %u/%u, pose "
                            "%u/%u%s",
                            st.syncOk[0], st.syncAll[0], st.syncOk[1], st.syncAll[1], st.syncOk[2], st.syncAll[2], st.syncOk[3],
                            st.syncAll[3], g_localTrusted ? "" : " (the local array is not trusted yet: not written)"));
        if (st.restored || st.restoredGone)
            lines.push_back(Fmt("vrik: put back: %u bone(s) got the game's values again; %u had already been rewritten by the game or "
                                "were out of reach",
                                st.restored, st.restoredGone));
        if (cfg.arms) {
            std::string s = "vrik: arms:";
            for (int side = 0; side < 2; ++side) {
                const ArmLine& a = st.arm[side];
                const char* name = side == 0 ? "L" : "R";
                if (!a.tried) {
                    s += Fmt(" %s off |", name);
                } else if (!a.solved.ok) {
                    s += Fmt(" %s %s, fade %.2f%s%s |", name, a.hand ? "hand tracked" : "NO hand pose", a.fade,
                             a.fade > 0 ? ", not solved: " : "", a.fade > 0 ? a.solved.why : "");
                } else {
                    s += Fmt(" %s goal (%.2f,%.2f,%.2f) hand (%.2f,%.2f,%.2f) miss %.2f m, elbow %.0f deg%s%s, scale %.2f, fade %.2f |",
                             name, a.goal.grip.x, a.goal.grip.y, a.goal.grip.z, a.solved.grip.x, a.solved.grip.y, a.solved.grip.z,
                             a.solved.miss, a.solved.elbowDeg, a.solved.clamped ? ", out of range" : "",
                             a.solved.coned ? ", shoulder cone" : "", a.scale, a.fade);
                }
            }
            s += Fmt(" yaw: view %.1f, model %.1f deg%s, used %+.1f deg%s%s", st.viewYawDeg, st.modelYawDeg,
                     st.haveYaw ? "" : " (NOT both read)", st.usedYawDeg, st.armsWhy[0] ? " | " : "", st.armsWhy);
            lines.push_back(s);
        }
        if (cfg.probe && !gate) {
            lines.push_back(Fmt("vrik: probe: waiting for the AC eyes' gate (%s)", st.why));
        } else if (cfg.probe) {
            Buffers b;
            const char* why = "";
            RefreshLayout();
            if (!Resolve(&b, &why)) {
                lines.push_back(Fmt("vrik: probe: no pose to look at: %s", why));
            } else if (!ReadArray(b.model, b.n, &g_bytes[1]) || (b.local && !ReadArray(b.local, b.n, &g_bytes[0]))) {
                lines.push_back("vrik: probe: the pose's arrays could not be read");
            } else {
                Decode(g_bytes[1], &g_base[1]);
                if (b.local) Decode(g_bytes[0], &g_base[0]);
                else g_base[0].clear();
                if (g_layoutNew) {
                    g_layoutNew = false;
                    ProbeLayout(&lines);
                }
                ProbePose(b, &lines);
                ProbeArm(0, b, &lines);
                ProbeArm(1, b, &lines);
            }
        }
    }
    // A new second.
    const char* keepWhy = g_stats.why;
    g_stats = Stats{};
    g_stats.why = keepWhy;
    g_ledger.EndSecond();
    g_clock.EndSecond();
    ReleaseSRWLockExclusive(&g_lock);
    for (const std::string& l : lines) Log("%s", l.c_str());
}

// ---- The switch file, the threads ------------------------------------------------------------------------------------

DWORD WINAPI PoseThread(void*) {
    for (;;) {
        if (g_at.load(std::memory_order_relaxed) != static_cast<int>(Hook::Pose)) {
            Sleep(50);
            continue;
        }
        if (!camwrite::AcEyesOn()) {
            Visit(Hook::Pose);  // puts back what is ours, then waits
            Sleep(20);
            continue;
        }
        Visit(Hook::Pose);
        SwitchToThread();
    }
}

void PollFile() {
    std::string text;
    const bool has = ReadText(&text);
    if (has == g_hadFile && text == g_fileText) return;
    g_hadFile = has;
    g_fileText = text;
    ConfigParse p;
    if (has) p = ParseConfig(text);
    AcquireSRWLockExclusive(&g_lock);
    const bool was = g_cfg.Any();
    g_cfg = p.config;
    g_testBone = -1;
    g_testTree.clear();
    g_layoutNew = true;
    ReleaseSRWLockExclusive(&g_lock);
    if (!has) {
        if (was) Log("vrik: %ls is gone: off (what was written is put back)", kFile);
    } else {
        Log("vrik: %ls: %s%s%s", kFile, p.notes.c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str());
        if (p.config.Writes() && !bridge::Has(bridge::Feature::BodyWrite))
            Log("vrik: the bridge's body write is OFF (rubiconvr_bridge_status.txt says why): the probe runs, nothing is written");
        if (p.config.Any() && !camwrite::Enabled())
            Log("vrik: the camera write is not on (no rubiconvr_cam_head.txt): no hook point is visited and the gate stays shut");
    }
    // One visit with the new words while the hook points still call in: what was written under the old ones
    // is put back now, not at the next frame (there may be none: a menu, a file deleted in the garage).
    if (was || p.config.Any()) Visit(Hook::Camera);
    xrinput::WantHands(p.config.arms);
    g_at.store(p.config.Writes() ? static_cast<int>(p.config.at) : -1, std::memory_order_relaxed);
    g_lookAll.store(p.config.probe || p.config.test, std::memory_order_relaxed);
    g_any.store(p.config.Any(), std::memory_order_release);
    if (p.config.Writes() && p.config.at == Hook::Pose && !g_poseThread.exchange(true)) {
        if (HANDLE t = CreateThread(nullptr, 0, PoseThread, nullptr, 0, nullptr)) CloseHandle(t);
    }
}

DWORD WINAPI Thread(void*) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    uint64_t lastPoll = 0, lastSecond = 0;
    for (;;) {
        WaitForSingleObject(g_kick, g_any.load(std::memory_order_relaxed) ? 50 : 250);
        const uint64_t now = GetTickCount64();
        if (g_kicked.exchange(false, std::memory_order_acq_rel) && g_any.load(std::memory_order_acquire)) Visit(Hook::Camera);
        if (now - lastPoll >= 250) {
            lastPoll = now;
            PollFile();
        }
        if (g_any.load(std::memory_order_acquire) && now - lastSecond >= 1000) {
            lastSecond = now;
            Second();
        }
    }
}

}  // namespace

void Start() {
    if (g_started.exchange(true)) return;
    if (!bridge::Has(bridge::Feature::BodyRead)) {
        Log("vrik: the bridge's body read is OFF (rubiconvr_bridge_status.txt says why): no VRIK body this run");
        return;
    }
    g_dir = ExeDir();
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpcPerSec = static_cast<double>(f.QuadPart);
    g_kick = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_kick) return;
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
    Log("vrik: watching for %ls (probe | test raise | arms on; off without it)", kFile);
}

void Kick(uint64_t) {
    if (!g_any.load(std::memory_order_relaxed)) return;
    g_kicked.store(true, std::memory_order_release);
    if (g_kick) SetEvent(g_kick);
}

// With `arms on` alone the game's threads are visited only when they are the write's hook point: the looks
// from the other points are for the probe and the test.
void OnPresent() {
    if (!g_any.load(std::memory_order_relaxed)) return;
    if (!g_lookAll.load(std::memory_order_relaxed) && g_at.load(std::memory_order_relaxed) != static_cast<int>(Hook::Present)) return;
    Visit(Hook::Present);
}

void OnRenderFirstList() {
    if (!g_any.load(std::memory_order_relaxed)) return;
    if (!g_lookAll.load(std::memory_order_relaxed) && g_at.load(std::memory_order_relaxed) != static_cast<int>(Hook::Render)) return;
    Visit(Hook::Render);
}

}  // namespace rv::vrik
