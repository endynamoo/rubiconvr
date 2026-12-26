// M3, the VRIK body (body/Vrik.h, docs/VRIK-V1-BUILD.md): the switch file, the visits at the hook points,
// the reads and writes of the AC's pose through the game bridge, and the log. The maths is body/VrikMath.h's,
// the frame's one solve body/VrikFrame.h's and the plan and book-keeping body/VrikPlan.h's (pure:
// vrik_math_selftest, vrik_frame_selftest, vrik_plan_selftest).
//
// The flow of a frame (section 12 of the document):
// - at the camera write the game's pose is read once, whole (TakePose), and the chest and both arms are solved
//   from it once (BodySolver); the answer is published (LatestSolution) and kept. Nothing else ever solves.
// - the chosen hook point writes the kept answer into the arrays (ApplySolution); `at pose` writes the same
//   bytes again each time the game overwrites them.
//
// Threads and locks. One lock (g_lock) guards everything here but the published answer (lock-free). A visit is
// one look at the pose (and the write, when the visit is the chosen hook point):
// - `camera`: our thread, woken by Kick (the camera watcher saw the game's write); it solves, re-reads the file
//   every 250 ms and writes the log once a second, so no game or XR thread ever logs or waits for the file;
// - `present` and `render`: the game's own threads, inside our hooks in dxgi.dll and D3D12Core.dll: they only
//   TRY the lock (a visit that finds it taken is skipped and counted), and do no more than read the two arrays,
//   compare, and, when chosen, write a few dozen bones;
// - `pose`: a second thread of ours, only while the file says `at pose`: it polls the bones we wrote and
//   writes them again the moment they are no longer ours (the game wrote its pose), yielding between looks.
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
#include <utility>
#include <vector>

#include "aim/HandRayStore.h"
#include "blade/Blade.h"
#include "body/AcLayout.h"
#include "body/ArmGrip.h"
#include "body/BodyParts.h"
#include "body/CamRig.h"
#include "body/FacingNow.h"
#include "body/LegEyes.h"
#include "body/Legs.h"
#include "body/LivePlace.h"
#include "body/VrikFrame.h"
#include "body/ArmTrace.h"
#include "body/VrikMath.h"
#include "body/VrikPlan.h"
#include "body/WaistNow.h"
#include "body/WeaponWeight.h"
#include "bridge/Bridge.h"
#include "bridge/MoveObjects.h"
#include "bridge/Objects.h"
#include "blade/BladeDraw.h"
#include "common/Switches.h"
#include "slash/SwordSlash.h"
#include "sparks/Sparks.h"
#include "carry/Carry.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "effect/SwordEffect.h"
#include "input/PadSnapshot.h"
#include "reload/MagazineView.h"
#include "reload/PartFind.h"
#include "reload/Reload.h"
#include "reload/SignLive.h"
#include "render/CamWrite.h"
#include "render/FramePace.h"
#include "xr/HandPose.h"
#include "xr/StereoPose.h"
#include "xr/XrInput.h"
#include "xr/XrStereo.h"

// The holsters' picture (docs/HOLSTERS.md).
#include "carry/CarryPose.h"
#if __has_include("carry/Carry.h")  // the hands' part of the holsters says where the weapons are; without it only `show` does
#include "carry/Carry.h"
#define RV_CARRY_HANDS 1
#else
#define RV_CARRY_HANDS 0
#endif

namespace rv::vrik {
namespace {

using bridge::Memory;

std::atomic<bool> g_started{false};
std::atomic<bool> g_any{false};    // the file asks for something
std::atomic<int> g_at{-1};         // the write's hook point while the file asks for a write, else -1
std::atomic<bool> g_lookAll{false};  // every hook point looks (probe, test raise); else only the write's own
std::atomic<bool> g_held{false};   // HoldWrites: another writer has the answer
std::atomic<bool> g_drawnElsewhere{false};  // DrawnByPalettes
std::atomic<bool> g_kicked{false};
std::atomic<uint64_t> g_kickFrame{0};  // the present count of the newest kick
std::atomic<uint32_t> g_busy[kHooks];  // visits skipped because the lock was taken
HANDLE g_kick = nullptr;
std::atomic<int64_t> g_kickQpc{0};      // when: the game's newest camera write
std::atomic<int64_t> g_frameQpc{0};     // ... the first of its frame (it writes three)
std::atomic<int64_t> g_frameLong{0};    // ... and how long after the frame before
HANDLE g_poseWake = nullptr;            // there is an answer again: the pose thread's
std::atomic<bool> g_poseIdle{false};    // no answer and nothing of ours in the pose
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
bool g_legsOwed = false;         // the AC's one line (body/Legs.h) is owed
uint32_t g_legsSeconds = 0;      // ... and it was in play for this many seconds
legs::EyeFit g_fit;              // where this AC's eyes are (body/LegEyes.h) ...
legs::StandWatch g_stand;        // ... and how low it stands
std::string g_standSaid;         // a line for the log, written outside the lock
float g_airTime = -1;            // the game's: seconds since the AC stood on the ground (-1: not read)
BodyRig g_rig;                   // the skeleton's fixed facts: trees, hinges, front, rest pose
int g_testBone = -1;
std::vector<int> g_watch;        // the bones whose bytes tell when the game writes the pose: both arms
std::vector<int> g_sentinels;    // the few posed bones the pose thread's quick look compares
bool g_localTrusted = false;     // the array next to the model one composed into it at least once

Ledger g_ledger;
PoseClock g_clock;

// Whatever AC it is (body/BodyParts.h, docs/BODY-PARTS.md).
PartLengths g_partLengths;
ArmJudge g_judge[2];
HeldJudge g_heldBy[2];
blade::WeaponReader g_weapons;
carry::SizeWatch g_sizeBy[2];     // how long they are, for the holsters (carry/WeaponSize.h)
heft::Config g_feel;              // rubiconvr_weight.txt: steady hands, the weapons' weight (docs/WEAPON-WEIGHT.md)
heft::Weapon g_inArm[2];          // what each arm holds, as the file thread read it last
bool g_feelNew = false;           // its line in the log is owed
float g_trailMost[2] = {};        // degrees, since the last line
enum class Witness : uint8_t { New, Yes, No };  // does the pose's own pointer name the layout's skeleton
Witness g_skelWitness = Witness::New;
uint64_t g_askedAgain = 0;       // when the finder was last asked to read the skeleton again
bool g_partsNew = false;         // the parts' line in the log is owed
std::vector<std::string> g_partsSaid;  // lines for the log, written outside the lock

// The frame's one answer.
BodySolver g_solver;
ArmOffsets g_offsets;           // the arms as long as the game has them, whatever we made of them
ArmGrip g_grip;                 // how each hand holds its weapon, and the places of the arms' other bones (docs/VRIK-V1-BUILD.md 14)
double g_busyAt = -1e9;         // when something was last fired, slashed or reloaded
GamePose g_pose, g_look;         // the newest whole pose of the game's; the look being judged
std::vector<Qs> g_posed;
carry::PoseConfig g_carryCfg;      // the picture's words in rubiconvr_holsters.txt
carry::BackRig g_back;
carry::CarryPoser g_carry;         // the weapons on the back and on their way (docs/HOLSTERS.md)
double g_carryPlay = -1e9;         // when the head camera was last at the AC's eyes
Solution g_answer;               // what is kept and written; bones 0: nothing
SolutionBox g_published;
uint64_t g_solvedFrame = ~0ull;  // the frame of the last solve from a whole look

// The same answer for the facing the game has turned the body to since (body/FacingNow.h).
FacingWatch g_facing;
SolveInput g_in;                 // what the frame's solve was made of ...
BodySolver g_before;             // ... and the solver and the holsters as they were before it
carry::CarryPoser g_carryBefore;
Solution g_turnedAnswer;
bool g_turned = false;           // it stands in the pose instead of g_answer, until the next solve
uint64_t g_physics = 0, g_physicsVt = 0;  // the AC's physics module, checked at the solve
float g_rotSeen[4] = {};         // its rotation at the last quick look
uint8_t g_hipsSeen[kMostHips][kQs] = {};  // the bones the chest hangs from, in the local array, as the last write found them
uint64_t g_lastFrame = ~0ull;

// What the hands' rays need beside the solve (aim/HandRay.h): the AC's own matrix as the solve read it, and the head
// pose it used.
struct AimFrame {
    bool place = false;
    V3 pos;
    Quat rot;
    Quat lean;               // undoes the body's rotation less its yaw (kept when a read fails)
    uint64_t headFrame = 0;
    stereo::Pose ref;
    // The energy blade's (blade/Blade.h).
    uint64_t player = 0;
    uint32_t refGen = 0;
    bool haveHands = false;
    stereo::HandsSnapshot hands;
};
AimFrame g_aimFrame;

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
std::vector<Qs> g_base[kArrays];  // the arrays decoded, for the agreement count and the probe

struct Stats {
    uint32_t visits[kHooks] = {}, writes[kHooks] = {};
    uint32_t syncOk[kHooks] = {}, syncAll[kHooks] = {};
    uint32_t gateOff = 0, noPose = 0, planFail = 0, refused = 0;
    uint32_t polls = 0, reasserts = 0;
    static constexpr int kTakeMs = 24;
    uint32_t takes[kTakeMs + 1] = {};  // ... by the whole ms since the game's camera write (the last: later)
    uint32_t restored = 0, restoredGone = 0;
    int modelBones = 0, localBones = 0;
    const char* why = "";  // the last reason nothing was written (a constant)
    // The solve.
    uint32_t frames = 0, solves = 0;       // game frames seen at the camera write; solves
    uint32_t footing = 0;                  // whole looks with the legs or the hips elsewhere in the model array alone
    int legsApart = 0;                     // ... how many leg bones at most, and how far the hips
    float hipsApart = 0;
    uint32_t torn = 0, kept = 0;           // looks that were not a whole pose; answers kept because a new one was no good
    const char* tornWhy = "";
    int tornBone = -1;
    const char* keptWhy = "";
    int keptBone = -1;
    V3 keptScale{1, 1, 1};
    uint32_t ownLength = 0;                // looks with our longer arm left in them, given the game's lengths back
    SolveReport body;                      // the last solve's
    float spinDeg = 0, spinRate = 0;       // the second's largest turn of one bone between two solves
    int spinBone = -1;
    uint32_t slowed = 0;
    bool haveYaw = false;
    float viewYawDeg = 0, bodyYawDeg = 0, usedYawDeg = 0;
    GripSeen grip[2];                      // the hands and what they hold, as they stood in the pose at the camera write
    int made = 0;                          // the hands as the game would make them from the local array, after each of our writes ...
    float madeOffM = 0, madeOffDeg = 0, madeTurnDeg = 0;  // ... from where they were solved, at most; and how far the hips had turned since the solve
    uint32_t again = 0;                    // solved again for another facing ...
    float againDeg = 0, againFromMs = 1e9f, againToMs = 0;  // ... how far off it was at most, and when (after the last camera write)
};
Stats g_stats;

// How fresh the hands are at the solve (xr/HandLead.h), over a few seconds.
struct HandAges {
    uint32_t solves = 0, sameFrame = 0;
    double oldMs = 0, oldMostMs = 0, toMs = 0, apartCm = 0, apartMostCm = 0;
    uint64_t at = 0;
};
HandAges g_handAges;

// ---- Small things -------------------------------------------------------------------------------------------

std::string Fmt(_Printf_format_string_ const char* fmt, ...);  // (with the log, below)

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

bool ReadText(std::string* out, const wchar_t* file = kFile) { return switches::Read(g_dir + file, out); }

const std::string& BoneName(int i) {
    static const std::string none = "-";
    return i >= 0 && i < g_layout.skeleton.Count() ? g_layout.skeleton.bones[i] : none;
}

// ---- The layout: the AC eyes' finding, copied when it changes ---------------------------------------------------

bool LayoutStale() { return acEyes::LayoutGeneration() != g_layoutGen || g_layoutGen == 0; }

// The same object, the same path and the same skeleton: the finder only went on searching. (The same down to the rest pose: other
// arms or another core have the same names, and may come to lie at the same address.)
bool SamePlace(const body::Layout& a, const body::Layout& b) {
    if (a.player != b.player || a.playerVt != b.playerVt || a.hasPose != b.hasPose || a.arrayOff != b.arrayOff || a.space != b.space ||
        a.rep != b.rep || a.countIsEnd != b.countIsEnd || a.poseOwner.steps != b.poseOwner.steps ||
        a.poseOwner.vtable != b.poseOwner.vtable || a.skeleton.address != b.skeleton.address || a.skeleton.bones != b.skeleton.bones ||
        !SameRest(a.skeleton, b.skeleton))
        return false;
    for (int i = 0; i < a.poseOwner.steps; ++i)
        if (a.poseOwner.off[i] != b.poseOwner.off[i]) return false;
    return true;
}

// What stands in the pose, or should.
const Solution& Standing() { return g_turned ? g_turnedAnswer : g_answer; }

void Unpublish() {
    aim::Unpublish();
    g_turned = false;
    if (!g_answer.bones) return;
    g_answer.bones = 0;
    g_published.Write(g_answer);
}

void ForgetSolve() {
    g_solver.Reset();
    g_offsets.Reset();
    g_partLengths.Reset();
    for (ArmJudge& j : g_judge) j.Reset();
    g_stats.body = SolveReport{};
    g_carry.Reset();
    g_facing.Reset();
    g_pose.ok = false;
    g_solvedFrame = ~0ull;
    Unpublish();
}

void RefreshLayout() {
    if (!LayoutStale()) return;
    body::Layout next;
    const uint32_t gen = acEyes::CopyLayout(&next);
    const bool same = g_layoutGen != 0 && g_layout.ok && next.ok && SamePlace(g_layout, next);
    g_layout = next;
    g_layoutGen = gen;
    g_fit = acEyes::FitOf(g_layout);
    if (g_fit.ok) g_stand.Of(g_fit.key);
    if (same) return;  // what we wrote and the fades stand
    // What we wrote went into the old layout's arrays: never put back through a new one's addresses.
    g_ledger.Clear();
    g_clock.Reset();
    g_layoutNew = true;
    g_legsOwed = true;
    g_legsSeconds = 0;
    g_localTrusted = false;
    g_fast = Buffers{};
    ForgetSolve();
    g_grip.Reset();
    const body::Skeleton& k = g_layout.skeleton;
    g_rig = MakeBodyRig(k.bones, k.parents, k.reference);
    g_skelWitness = Witness::New;
    g_partsNew = true;
    g_back = carry::MakeBackRig(k.bones, k.parents, g_rig);
    carry::FindCarriers(k.bones, &g_carryCfg);
    g_watch.clear();
    g_sentinels.clear();
    if (g_rig.spine >= 0) g_sentinels.push_back(g_rig.spine);
    if (g_rig.Usable()) {
        for (const ArmBones& a : g_rig.arm) {
            g_watch.insert(g_watch.end(), g_rig.armTree[a.side].begin(), g_rig.armTree[a.side].end());
            g_sentinels.push_back(a.upper);
            g_sentinels.push_back(a.hand);
            if (a.weapon >= 0) g_sentinels.push_back(a.weapon);
            if (a.finger[2][0] >= 0) g_sentinels.push_back(a.finger[2][0]);  // (the game may write a hand again and not its fingers, or they alone)
        }
    }
    g_testBone = -1;
}

// The finder reads the skeleton and its rest pose again (at most once a second); the view stays where it is meanwhile.
void AskAgain(const char* why) {
    const uint64_t now = GetTickCount64();
    if (now - g_askedAgain < 1000) return;
    g_askedAgain = now;
    acEyes::ReadSkeletonAgain();
    g_partsSaid.push_back(std::string("vrik: parts: ") + why + ": read again");
}

// Once a second: does the skeleton at that address still have the rest pose it was found with.
void CheckRest() {
    const body::Skeleton& k = g_layout.skeleton;
    if (!g_layout.ok || !g_layout.hasPose || !k.refData || k.reference.size() != static_cast<size_t>(k.Count())) return;
    std::vector<uint8_t> bytes(k.reference.size() * kQs);
    if (!bridge::Mem().ReadBytes(static_cast<uintptr_t>(k.refData), bytes.data(), bytes.size())) return;
    for (size_t i = 0; i < k.reference.size(); ++i) {
        const Qs now = body::LoadQs(bytes.data() + i * kQs);
        if (std::memcmp(&now, &k.reference[i], sizeof(now)) == 0) continue;
        AskAgain("the skeleton's rest pose is another one than was found (other parts)");
        return;
    }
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
    // An hkaPose names its skeleton just before its arrays. Another one there than the layout's: the AC was put together anew
    // under the same player, and every bone's number may mean another bone.
    uint64_t skeleton = 0;
    if (g_skelWitness != Witness::No && m.Read(static_cast<uintptr_t>(b.owner + b.localOff - 8), &skeleton)) {
        const bool same = skeleton == L.skeleton.address;
        if (g_skelWitness == Witness::New) g_skelWitness = same ? Witness::Yes : Witness::No;
        else if (!same) {
            *why = "the AC was put together anew: its skeleton is another one than was found";
            AskAgain(*why);
            return false;
        }
    }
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
// (a pause), and when a bone we posed is left to the game again. A value the game was still blending when we
// wrote over it is never put back: the last whole pose's is.
void PutBack(const Buffers& b, const Kept& k) {
    Memory& m = bridge::Mem();
    const uint64_t data = k.array == Array::Local ? b.local : b.model;
    uint8_t now[kQs], back[kQs];
    std::memcpy(back, k.game, kQs);
    if (!k.sane) {
        const std::vector<Qs>& whole = k.array == Array::Local ? g_pose.local : g_pose.model;
        if (!g_pose.ok || k.bone < 0 || static_cast<size_t>(k.bone) >= whole.size()) {
            ++g_stats.restoredGone;
            return;
        }
        StoreQs(back, whole[k.bone]);
    }
    // A bone of the arm goes back to its own place: the game leaves it there as it finds it.
    if (Qs hold; g_cfg.gripFixed && k.array == Array::Local && g_grip.Place(g_rig, k.bone, &hold)) {
        Qs own = body::LoadQs(back);
        if (!(Len(own.t - hold.t) <= ArmGrip::kPlaceM)) {
            own.t = hold.t;
            own.s = {1, 1, 1};
            StoreQs(back, own);
        }
    }
    if (data && k.bone >= 0 && k.bone < b.n && m.ReadBytes(static_cast<uintptr_t>(data + k.bone * kQs), now, kQs) &&
        std::memcmp(now, k.ours, kQs) == 0 && m.WriteBytes(static_cast<uintptr_t>(data + k.bone * kQs), back, kQs))
        ++g_stats.restored;
    else ++g_stats.restoredGone;
}

void PutBackAll() {
    if (g_ledger.All().empty()) return;
    Buffers b;
    const char* why = "";
    const bool found = Resolve(&b, &why);
    for (const Kept& k : g_ledger.All()) {
        if (!k.live) continue;
        if (found) PutBack(b, k);
        else ++g_stats.restoredGone;
    }
    g_ledger.Clear();
}

// Nothing of ours any more: the gate shut, the file's word gone, another writer chosen.
void Stop() {
    if (g_ledger.All().empty() && !g_answer.bones && !g_pose.ok) return;
    PutBackAll();
    ForgetSolve();
}

// ---- The frame's one solve -------------------------------------------------------------------------------------------

double Seconds() { return static_cast<double>(Qpc()) / g_qpcPerSec; }

// `test raise`: one bone turned about a model axis.
bool TestPose(std::vector<Qs>* pose) {
    if (g_testBone < 0) g_testBone = g_layout.skeleton.Find(g_cfg.bone);
    if (g_testBone < 0) {
        g_stats.why = "the skeleton has no bone of the test's name";
        return false;
    }
    *pose = g_pose.model;
    const V3 axis{g_cfg.axis == 0 ? 1.0f : 0.0f, g_cfg.axis == 1 ? 1.0f : 0.0f, g_cfg.axis == 2 ? 1.0f : 0.0f};
    TurnSubtree(pose, g_layout.skeleton.parents, g_testBone, AxisAngle(axis, g_cfg.deg * kRad), g_cfg.subtree);
    return true;
}

bool Bare(int side) { return g_cfg.bareHands && g_heldBy[side].Now() == Held::Bare; }

inline constexpr double kEyeFresh = 0.1;  // seconds: an older camera write is not this frame's

// The hands of the headset frame whose head pose (`headTime`) the camera has, not a newer one's, and beside that head: they are
// for the moment the picture lights up, the camera's head for a whole headset frame near it (xr/HandLead.h).
void HandsBesideCamera(int64_t headTime, const stereo::Pose& head, stereo::HandsSnapshot* hands) {
    HandAges& a = g_handAges;
    ++a.solves;
    a.sameFrame += xrinput::HandsOfHead(headTime, hands) ? 1 : 0;
    const double apart = static_cast<double>(stereo::BesideHead(hands, head.p)) * 100;
    const int64_t nowNs = pace::NowNs();
    const double old = static_cast<double>(nowNs - hands->locatedNs) * 1e-6;
    a.oldMs += old;
    a.oldMostMs = std::max(a.oldMostMs, old);
    a.toMs += static_cast<double>(hands->displayTime - nowNs) * 1e-6;
    a.apartCm += apart;
    a.apartMostCm = std::max(a.apartMostCm, apart);
}

// The weapons' weight (body/WeaponWeight.h). None while the hands do something with a weapon that asks for the real hand: a reload, from the
// magazine in the hand to the last part shut, for both arms (the magazine must meet the gun where it is seen); and on its way to or from a
// holster. An empty hand has none to begin with.
void Feel(const carry::Carry* carried, SolveInput* in) {
    in->feel = &g_feel;
    in->handClock = static_cast<double>(g_aimFrame.hands.locatedNs) * 1e-9;  // not its display time: the runtime moves that by 20 ms at once now and then
    reload::Flow flow;
    const bool reloads = reload::LatestFlow(&flow) && flow.stage != reload::Stage::Idle;
    for (int side = 0; side < 2; ++side) {
        const bool held = !in->empty[side] && !reloads && (!carried || carry::Ready(*carried, side));
        in->load[side].share = held ? heft::ShareOf(g_inArm[side], g_feel) : 0.0f;
    }
}

// `arms on`: the player's side of the solve, as it is now.
SolveInput Inputs(uint64_t frame, double nowSec) {
    SolveInput in;
    in.frame = frame;
    in.now = nowSec;
    in.pose = &g_pose;
    in.eyeForward = camwrite::AcEyeForward();
    carry::Carry carried;
#if RV_CARRY_HANDS
    const bool said = carry::Latest(&carried);  // last frame's: this one's is made from the arms solved below
    if (said) carried.tickMs = GetTickCount64();  // how old it may be is Latest's to say (a paused game's stands)
#else
    const bool said = false;
#endif
    g_carry.Update(g_carryCfg, said ? &carried : nullptr, GetTickCount64(), nowSec);
    for (int side = 0; side < 2; ++side) {
        in.empty[side] = g_carry.Empty(side) || Bare(side);
        in.leave[side] = g_judge[side].Left();
    }
    uint32_t refGen = 0;
    float refYaw = 0;
    stereo::HeadSnapshot head;
    // The camera this frame is drawn from: its eye, the head pose it used and the AC's matrix it stands on, all of one
    // camera write. The hands are measured from exactly that.
    camwrite::DrawnEye eye;
    const bool seen = g_cfg.eyeCamera && camwrite::LastDrawnEye(&eye) &&
                      static_cast<double>(Qpc() - eye.qpc) < kEyeFresh * g_qpcPerSec;
    if (seen) {
        in.ref = eye.ref;
        in.head = eye.head;
        in.haveHead = in.haveEye = true;
        in.eye = EyeInModel(eye.at, eye.centre);
        g_aimFrame.headFrame = eye.headFrame;
        g_aimFrame.ref = eye.ref;
        g_aimFrame.refGen = eye.refGen;
    } else if (camwrite::HeadReference(&in.ref, &refGen, &refYaw) && xrstereo::ReadPose(&head) && head.valid) {
        in.head = head.head;
        in.haveHead = true;
        g_aimFrame.headFrame = head.frameId;
        g_aimFrame.ref = in.ref;
        g_aimFrame.refGen = refGen;
    }
    g_aimFrame.place = false;
    const uint64_t now = GetTickCount64();
    stereo::HandsSnapshot hands;
    // An answer written `at pose` is drawn a frame late, by the code; no picture has shown it yet (docs/HAND-LEAD.md). The palettes'
    // writer puts each on its own frame.
    xrinput::ArmsDrawnLate(g_cfg.at == Hook::Pose && !g_held.load(std::memory_order_relaxed) && !g_drawnElsewhere.load(std::memory_order_relaxed) ? 1 : 0);
    g_aimFrame.haveHands = xrinput::NewestHands(&hands) && now - hands.tickMs < 250;
    if (g_aimFrame.haveHands && hands.led && in.haveHead) HandsBesideCamera(seen ? eye.displayTime : head.displayTime, in.head, &hands);
    if (g_aimFrame.haveHands) {
        g_aimFrame.hands = hands;
        for (int side = 0; side < 2; ++side) {
            in.hand[side] = hands.valid[side] != 0;
            in.grip[side] = hands.grip[side];
            in.aiming[side] = in.hand[side] && hands.aimValid[side] != 0;
            in.aim[side] = hands.aim[side];
        }
    }
    // The view's base in the model's space: the head camera's last facing against the physics module's rotation
    // (body/CamRig.h's chain), which carries the model into the world as it is. The model looks along its -Z, so
    // that rotation's +Z is the AC's back: 180 degrees between the two is an AC that faces where the player does.
    float viewYaw = 0;
    const auto& t = bridge::Table();
    acplace::RigRead rig;
    bool rigOk = acplace::ReadRig(bridge::Mem(), t.Get(bridge::Addr::WorldChrMan), t.Get(bridge::Addr::WorldChrManVtable),
                                        t.Get(bridge::Addr::PlayerInsVtable), 0, &rig) == acplace::RigFail::None &&
                       rig.chrIsPlayer && rig.place.hasRot;
    if (!rig.physics || !bridge::Mem().Read(static_cast<uintptr_t>(rig.physics + bridge::layout::kPhysicsAirTime), &g_airTime)) g_airTime = -1;
    bool haveView = camwrite::LastFacingYaw(&viewYaw);
    if (seen && rig.chrIsPlayer) {  // the place and the yaw of that same write, not the ones a moment later
        const Quat turn = TurnOf(eye.at);
        rig.place.pos = eye.at.t;
        rig.place.rot[0] = turn.x;
        rig.place.rot[1] = turn.y;
        rig.place.rot[2] = turn.z;
        rig.place.rot[3] = turn.w;
        rig.place.yawDeg = std::atan2(eye.at.r2.x, eye.at.r2.z) / kRad;
        viewYaw = eye.yaw;
        haveView = rigOk = true;
    }
    g_stats.haveYaw = rigOk && haveView;
    g_aimFrame.player = rigOk ? rig.player : 0;
    g_stats.viewYawDeg = viewYaw / kRad;
    g_stats.bodyYawDeg = rig.place.yawDeg;
    const float* turned = rig.place.rot;
    const Quat body = QNorm({turned[0], turned[1], turned[2], turned[3]});
    g_physics = rigOk ? rig.physics : 0;
    g_physicsVt = rig.physicsVt;
    if (g_stats.haveYaw) g_facing.Solved({body, viewYaw});
    else g_facing.Reset();
    in.haveView = !g_cfg.yawFromView || g_stats.haveYaw;
    in.yawRad = WrapPi(g_cfg.yawOffsetDeg * kRad + (g_cfg.yawFromView ? viewYaw - rig.place.yawDeg * kRad : g_rig.frontYaw));
    g_stats.usedYawDeg = in.yawRad / kRad;
    // The matrix that carries the model into the world (docs/HEAD-TRANSFORM.md 2). The view's base is upright whatever
    // the AC does, so what its rotation holds beside the yaw is taken off again for the hands and the aim.
    if (rigOk) {
        const float* q = rig.place.rot;
        g_aimFrame.place = true;
        g_aimFrame.pos = rig.place.pos;
        g_aimFrame.rot = QNorm({q[0], q[1], q[2], q[3]});
        g_aimFrame.lean = QNorm(QMul(QConj(g_aimFrame.rot), AxisAngle({0, 1, 0}, rig.place.yawDeg * kRad)));
    }
    if (g_cfg.yawFromView) in.lean = g_aimFrame.lean;
    padsnapshot::Published pad;
    if (g_cfg.fingers && xrinput::NewestPad(pad) && padsnapshot::Live(pad, now, 250)) {
        in.curl[0] = pad.pad.leftTrigger / 255.0f;
        in.curl[1] = pad.pad.rightTrigger / 255.0f;
    }
    in.pullGoal = reload::hands::PullGoal;
    if (g_feel.Any()) Feel(said ? &carried : nullptr, &in);
    return in;
}

// Where each gun points, from the answer just made (aim/HandRay.h): the muzzle and the barrel as posed, through the
// AC's own matrix into the world, and in the player's space for the aim dots. Only while the arm is all the player's.
void PublishRays(uint64_t frame, uint64_t tickMs) {
    carry::Carry held;
    const bool carried = carry::Latest(&held);
    blade::Blade blade;
    const bool haveBlade = blade::Latest(&blade);
    aim::SetBarrelAxis(g_cfg.barrel);
    const uint32_t late = g_cfg.at == Hook::Pose && !g_held.load(std::memory_order_relaxed) ? 1 : 0;  // as ArmsDrawnLate above
    for (int side = 0; side < 2; ++side) {
        const ArmReport& a = g_stats.body.arm[side];
        const bool points = a.posed && a.fade >= 0.99f && Finite(a.muzzle) && Finite(a.barrel) &&
                            (!carried || carry::Ready(held, side)) && !Bare(side);  // in its holster it points nowhere: no shot, no dot
        if (points && !g_aimFrame.place) continue;  // the AC's place was not read this once: the last ray stands (0.25 s)
        aim::HandRay world{};
        aim::ViewRay view;
        world.tickMs = view.tickMs = tickMs;
        view.frame = frame;
        view.headFrame = g_aimFrame.headFrame;
        view.ref = g_aimFrame.ref;
        view.late = late;
        if (points) {
            const V3 d = UnitOr(Rot(g_aimFrame.rot, a.barrel), V3{0, 0, 1});
            const V3 o = aim::ShotStart(g_aimFrame.pos + Rot(g_aimFrame.rot, a.muzzle), d, g_cfg.muzzle[0], g_cfg.shotStart);
            const float from[3] = {o.x, o.y, o.z}, along[3] = {d.x, d.y, d.z};
            for (int i = 0; i < 3; ++i) {
                world.origin[i] = from[i];
                world.dir[i] = along[i];
            }
            world.valid = true;
            view.valid = 1;
            view.origin = a.viewMuzzle;
            view.dir = a.viewBarrel;
            view.blade = haveBlade && blade.there && blade.arm == side;
        }
        aim::Publish(side, world, view);
    }
}

// The energy blade in the AC's hand (blade/Blade.h): the arms as just solved. `posed`: g_answer is this frame's.
inline constexpr uint64_t kAnswerMs = 500;  // an answer older than this is nobody's: no camera write came since

bool HaveAnswer() { return g_answer.bones > 0 && GetTickCount64() - g_answer.tickMs <= kAnswerMs; }

void TellBlade(uint64_t frame, double now, bool posed) {
    if (!blade::Wanted() && !effect::Wanted()) return;
    blade::ArmsNow a;
    a.now = now;
    a.frame = frame;
    a.report = &g_stats.body;
    a.pose = posed ? &g_answer : nullptr;
    for (int side = 0; side < 2; ++side) {
        const Quat barrel = aim::BarrelInBone(g_cfg.barrel, g_cfg.barrelUp, side);
        a.weaponBone[side] = g_rig.arm[side].weapon;
        a.handBone[side] = g_rig.arm[side].hand;
        a.foreBone[side] = g_rig.arm[side].fore;
        a.barrel[side] = Rot(barrel, {1, 0, 0});
        a.up[side] = Rot(barrel, {0, 1, 0});
    }
    a.player = g_aimFrame.player;
    a.placed = g_aimFrame.place && (g_stats.haveYaw || !g_cfg.yawFromView);
    a.pos = g_aimFrame.pos;
    a.turn = g_aimFrame.rot;
    if (g_cfg.yawFromView) a.lean = g_aimFrame.lean;
    a.yawRad = g_stats.usedYawDeg * kRad;
    a.flipX = g_cfg.flipX;
    a.refGen = g_aimFrame.refGen;
    a.hands = g_aimFrame.haveHands ? &g_aimFrame.hands : nullptr;
    if (blade::Wanted()) blade::AfterArms(a);
    effect::AfterArms(a);  // the game's own sword (effect/SwordEffect.h; off: one load)
}

// How low the AC stands (body/LegEyes.h), of a pose just taken: only on its feet, on ground where the game leaves the hips to
// the animation. The camera's own thread takes the answer with its next look (AcEyes.cpp).
void WatchStance(double now) {
    if (!g_fit.ok || g_rig.spine < 0 || g_rig.head < 0 || !g_aimFrame.place) return;
    legs::Stance s;
    s.place = g_aimFrame.pos;
    s.below = g_fit.hips - g_pose.model[static_cast<size_t>(g_rig.spine)].t.y;
    s.head = g_pose.model[static_cast<size_t>(g_rig.head)].t;
    s.feet = g_airTime >= 0 && g_airTime < 0.05f && g_pose.hipsApart < 0.05f;
    if (g_stand.Tick(s, now)) g_standSaid = legs::StandText(g_fit, g_stand);
    legs::SayDown(g_stand.Key(), g_stand.Down());
}

// What is drawn into the finished picture at the arms: the magazines, the sword, its cut. Every frame that has the arms in it, also
// one that kept the last answer: without a word of a frame, and of the next, its light went out (run81: 24 frames at 20:22:00).
void TellPictures(const Solution& s) {
    reload::view::AfterSolve(s, g_rig.arm[0].weapon, g_rig.arm[1].weapon);
    reload::sign::AfterSolve(s, g_rig.arm[0].weapon, g_rig.arm[1].weapon);  // the sign at each gun
}
void TellSword(const Solution& s) {
    // The blade's picture: this frame's Blade, just made, on this frame's AC.
    const int blocks[blade::kArms][3] = {{g_rig.arm[0].upper, g_rig.arm[0].fore, g_rig.arm[0].wrist},
                                         {g_rig.arm[1].upper, g_rig.arm[1].fore, g_rig.arm[1].wrist}};
    blade::draw::AfterSolve(s, blocks);
    slash::AfterSolve(s);  // where its cut is (docs/SWORD-SLASH.md)
    sparks::AfterSolve(s, blocks);  // what flies from it (docs/SPARKS.md)
}

inline constexpr double kCalmSeconds = 1.0;  // after a shot, a slash or a reload

// Each hand's one hold of its weapon, and the places of the arms' other bones, in the pose just taken.
void HoldGrips(double now, GamePose* pose) {
    padsnapshot::Published pad;
    if (xrinput::NewestPad(pad) && padsnapshot::Live(pad, GetTickCount64(), 250)) {
        if (pad.pad.leftTrigger > 25 || pad.pad.rightTrigger > 25 || (pad.pad.buttons & (padmap::kLeftShoulder | padmap::kRightShoulder))) g_busyAt = now;
    }
    reload::Flow flow;
    if (reload::LatestFlow(&flow) && flow.stage != reload::Stage::Idle) g_busyAt = now;
    carry::Carry carried;
    const bool said = carry::Latest(&carried);
    for (int side = 0; side < 2; ++side) {
        if (!(side == 0 ? g_cfg.left : g_cfg.right) || g_judge[side].Left()) continue;
        const bool calm = now - g_busyAt > kCalmSeconds && (!said || carry::Ready(carried, side));
        g_grip.Hold(g_rig, side, {g_heldBy[side].Id(), calm}, g_ledger, now, pose);
    }
}

// The body has turned since the solve (body/FacingNow.h): the same solve for its new facing, into the pose at once. Nothing else of the
// frame hears of it: the next camera write is about a millisecond away.
void SolveAgain(const Facing& to, float offDeg) {
    static BodySolver again;
    static carry::CarryPoser carried;
    static std::vector<Qs> posed;
    again = g_before;
    SolveInput in = g_in;
    // Where the eyes hang on the body: over the axis the chest turns on where the camera has them there, else at the resting head.
    V3 head = g_fit.ok && g_fit.own ? g_fit.at : g_rig.restModel[static_cast<size_t>(g_rig.head)].t;
    head.y = 0;
    Face(g_cfg, g_rig.frontYaw, head, g_facing.SolvedFor(), to, &in);
    SolveReport r;
    if (!g_pose.ok || !again.Step(g_rig, g_cfg, in, &posed, &r)) return;
    carried = g_carryBefore;
    if (carried.Busy()) {
        const carry::WeaponSize size[2] = {g_sizeBy[0].Now(), g_sizeBy[1].Now()};
        carried.Apply(g_back, g_rig, g_carryCfg, g_cfg, g_pose.model, &posed, size);
    }
    const char* why = "";
    if (!MakeSolution(g_rig, g_pose, posed, g_answer.frame, g_answer.tickMs, &g_turnedAnswer, &why)) return;
    carried.Put(g_back, g_rig, &g_turnedAnswer);
    g_turned = true;
    ++g_stats.again;
    g_stats.againDeg = std::max(g_stats.againDeg, offDeg);
    const float ms = static_cast<float>(static_cast<double>(Qpc() - g_kickQpc.load(std::memory_order_relaxed)) * 1000.0 / g_qpcPerSec);
    g_stats.againFromMs = std::min(g_stats.againFromMs, ms);
    g_stats.againToMs = std::max(g_stats.againToMs, ms);
}

// The pose thread, with every quick look: one read of the body's rotation; the rest only when it has changed, or when the game has begun
// to write its next frame's pose (`taken`) while the view is turning.
void FollowFacing(bool taken) {
    if (!g_cfg.facingDrawn || !g_cfg.arms || !g_cfg.yawFromView || !g_physics || !g_answer.bones) return;
    Memory& m = bridge::Mem();
    float q[4];
    if (!m.ReadBytes(static_cast<uintptr_t>(g_physics + liveplace::kRotAt), q, sizeof(q)) || (!taken && std::memcmp(q, g_rotSeen, sizeof(q)) == 0)) return;
    std::memcpy(g_rotSeen, q, sizeof(q));
    uint64_t vt = 0;
    const float norm = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
    if (!m.Read(static_cast<uintptr_t>(g_physics), &vt) || vt != g_physicsVt || !(std::fabs(norm - 1.0f) < 0.02f)) return;
    const Quat body = QNorm({q[0], q[1], q[2], q[3]});
    Facing to;
    float off = 0;
    // The game writes its pose late in its frame: what it takes back in the first half of one is still of the frame just solved.
    const bool next = taken && Qpc() - g_frameQpc.load(std::memory_order_relaxed) > g_frameLong.load(std::memory_order_relaxed) / 2;
    if (g_facing.Turned(body, next, &to, &off)) SolveAgain(to, off);
}

// Once per game frame, at the camera write (again for the same frame only after a torn look): the arrays as just
// read (g_bytes) make the game's pose, the pose and the player make the answer. A torn look skips only itself:
// the last whole pose serves, up to a quarter of a second old.
void SolveFrame(uint64_t frame) {
    if (frame != g_lastFrame) ++g_stats.frames;
    g_lastFrame = frame;
    if (frame == g_solvedFrame) return;
    const double now = Seconds();
    if (!g_rig.Usable()) {
        g_stats.why = g_rig.why;  // (which of the reasons; the one line of the AC and of its parts has the names and numbers)
        return;
    }
    const std::vector<uint8_t> none;
    g_look.frame = frame;
    g_look.at = now;
    if (TakePose(g_rig, g_bytes[static_cast<int>(Array::Model)], g_localTrusted ? g_bytes[static_cast<int>(Array::Local)] : none, g_ledger,
                 &g_pose, &g_look, g_cfg.footing, !g_cfg.gripFixed)) {
        if (g_look.apart || g_look.hipsApart > 0) {
            ++g_stats.footing;
            g_stats.legsApart = std::max(g_stats.legsApart, g_look.apart);
            g_stats.hipsApart = std::max(g_stats.hipsApart, g_look.hipsApart);
        }
        if (g_offsets.Hold(g_rig, g_cfg, now, &g_look)) ++g_stats.ownLength;
        for (int side = 0; side < 2; ++side) {
            const bool was = g_judge[side].Left();
            if (g_cfg.anyParts) g_judge[side].Look(SizeOf(g_rig, side, g_look.model));
            else g_judge[side].Reset();
            g_partsNew |= was != g_judge[side].Left();
        }
        if (g_cfg.gripFixed && g_cfg.arms) HoldGrips(now, &g_look);
        std::swap(g_pose, g_look);
        g_solvedFrame = frame;
    } else {
        if (g_cfg.anyParts && g_localTrusted && g_partLengths.Look(&g_rig, g_bytes[static_cast<int>(Array::Local)])) {
            g_partsSaid.push_back(Fmt("vrik: parts: %d bone(s) of the arms' chain are not as long as the skeleton says, in %d looks on end: taken as this "
                                      "part's own (the last: %s)",
                                      g_partLengths.Count(), PartLengths::kLooks, BoneName(g_look.bone).c_str()));
            g_partsNew = true;
        }
        ++g_stats.torn;
        g_stats.tornWhy = g_look.why;
        g_stats.tornBone = g_look.bone;
        if (!g_pose.ok) {
            g_stats.why = g_look.why;
            return;
        }
    }
    bool posed;
    if (g_cfg.test) {
        posed = now - g_pose.at <= kHoldSeconds && TestPose(&g_posed);
        g_carry.Reset();
    } else {
        SolveReport& r = g_stats.body;
        g_in = Inputs(frame, now);
        g_turned = false;
        g_before = g_solver;
        g_carryBefore = g_carry;
        posed = g_solver.Step(g_rig, g_cfg, g_in, &g_posed, &r);
        if (g_solvedFrame == frame) WatchStance(now);
        carry::AfterArms(now);
        reload::hands::AfterArms(now, r);
        if (r.spinDeg > g_stats.spinDeg) {
            g_stats.spinDeg = r.spinDeg;
            g_stats.spinRate = r.spinRate;
            g_stats.spinBone = r.spinBone;
        }
        g_stats.slowed += static_cast<uint32_t>(r.slowed);
        for (int side = 0; side < 2; ++side) g_trailMost[side] = std::max(g_trailMost[side], r.arm[side].trailDeg);
        if (!posed) g_stats.why = r.why;
        // The weapons that are not in their hands, also while the arms are the game's (a controller lost), but only in play:
        // in the garage, a scene or a menu they are the game's too, and back in their holsters at once afterwards.
        if (camwrite::AcEyesOn()) g_carryPlay = now;
        if (now - g_carryPlay > kHoldSeconds) g_carry.Reset();
        else if (g_carry.Busy() && now - g_pose.at <= kHoldSeconds) {
            if (!posed) g_posed = g_pose.model;
            const carry::WeaponSize size[2] = {g_sizeBy[0].Now(), g_sizeBy[1].Now()};
            posed |= g_carry.Apply(g_back, g_rig, g_carryCfg, g_cfg, g_pose.model, &g_posed, size);
        }
    }
    ++g_stats.solves;
    if (!posed) {
        Unpublish();
        if (!g_cfg.test) TellBlade(frame, now, false);
        return;
    }
    const char* why = "";
    int bone = -1;
    const bool had = HaveAnswer();
    if (!MakeSolution(g_rig, g_pose, g_posed, frame, GetTickCount64(), &g_answer, &why, &bone)) {
        ++g_stats.kept;
        g_stats.why = g_stats.keptWhy = why;
        g_stats.keptBone = bone;
        if (bone >= 0 && bone < static_cast<int>(g_pose.model.size())) g_stats.keptScale = g_pose.model[bone].s;
        // The arm stands as it was. The sword must hear of every frame all the same: its hold on the trigger runs out
        // without it, and the game's own attack starts beside ours (run 66).
        if (g_cfg.test) return;
        const bool have = HaveAnswer();
        TellBlade(frame, now, have);
        if (!have) return;
        static Solution kept;  // this thread's own: the arm of then, on the AC of now
        CopySolution(g_answer, &kept);
        kept.frame = frame;
        kept.placed = g_aimFrame.place;
        kept.acPos = g_aimFrame.pos;
        kept.acTurn = g_aimFrame.rot;
        TellPictures(kept);
        TellSword(kept);
        return;
    }
    if (!had && g_poseWake) SetEvent(g_poseWake);
    g_answer.layout = g_layoutGen;
    g_offsets.Told(g_rig, g_posed);
    g_carry.Put(g_back, g_rig, &g_answer);
    g_answer.fade[0] = g_cfg.test ? 1.0f : g_stats.body.arm[0].fade;
    g_answer.fade[1] = g_cfg.test ? 1.0f : g_stats.body.arm[1].fade;
    g_answer.placed = !g_cfg.test && g_aimFrame.place;
    g_answer.acPos = g_aimFrame.pos;
    g_answer.acTurn = g_aimFrame.rot;
    g_published.Write(g_answer);
    TellPictures(g_answer);
    if (g_cfg.test) return;
    PublishRays(frame, g_answer.tickMs);
    TellBlade(frame, now, true);
    TellSword(g_answer);
}

// The arm's trace (body/ArmTrace.h, docs/ARM-TRUTH.md): this frame as solved, beside the camera as it was really written.
void TraceArms(uint64_t frame) {
    static uint64_t last = ~0ull;
    if (!armtrace::On() || frame == last) return;
    camwrite::DrawnEye eye;
    if (!camwrite::LastDrawnEye(&eye) || static_cast<double>(Qpc() - eye.qpc) > kEyeFresh * g_qpcPerSec) return;
    last = frame;
    armtrace::Row r;
    r.frame = frame;
    r.tickMs = GetTickCount64();
    r.qpc = Qpc();
    r.headNs = eye.displayTime;
    r.ref = eye.ref;
    r.head = eye.head;
    r.eyeWorld = eye.centre;
    r.acPos = eye.at.t;
    r.acTurn = TurnOf(eye.at);
    r.viewYaw = eye.yaw;
    const SolveReport& b = g_stats.body;
    r.eyeCamera = b.eyeCamera ? 1u : 0u;
    r.origin = b.eye;
    r.bone = b.eyeBone;
    camwrite::CameraCandidate c[camwrite::kCandidates];
    const size_t n = camwrite::CameraCandidates(c, camwrite::kCandidates);
    for (size_t i = 0; i < n; ++i) {
        if (c[i].source != 0) continue;
        r.haveWritten = 1;  // the newest of ours
        r.writtenFwd = {c[i].world[8], c[i].world[9], c[i].world[10]};
        r.written = {c[i].world[12], c[i].world[13], c[i].world[14]};
        break;
    }
    const stereo::HandsSnapshot& hands = g_aimFrame.hands;
    r.handsNs = hands.displayTime;
    r.handsTickMs = hands.tickMs;
    padsnapshot::Published pad;
    const bool pulled = xrinput::NewestPad(pad);
    for (int side = 0; side < 2; ++side) {
        const ArmReport& a = b.arm[side];
        armtrace::Arm& t = r.arm[side];
        if (g_aimFrame.haveHands && hands.valid[side]) t.flags |= armtrace::kHand;
        if (hands.tracked[side]) t.flags |= armtrace::kTracked;
        if (a.posed) t.flags |= armtrace::kPosed;
        if (a.aimed) t.flags |= armtrace::kAimed;
        if (a.limited) t.flags |= armtrace::kLimited;
        if (g_carry.Empty(side)) t.flags |= armtrace::kEmpty;
        t.raw = hands.raw[side];
        t.used = hands.grip[side].p;
        t.aim = hands.aim[side].q;
        t.goal = a.palm;  // (the point on the player's hand, here and below: with `hand palm` not the bone)
        const ArmBones& bones = g_rig.arm[side];
        if (a.posed && g_posed.size() == static_cast<size_t>(g_rig.n)) {
            t.shoulder = g_posed[bones.upper].t;
            t.hand = g_posed[bones.hand].t + Rot(g_posed[bones.hand].q, a.palmInHand);
        }
        t.muzzle = a.muzzle;
        t.barrel = a.barrel;
        t.longer = a.longer;
        t.offDeg = a.offDeg;
        t.fade = a.fade;
        if (pulled) t.trigger = (side == 0 ? pad.pad.leftTrigger : pad.pad.rightTrigger) / 255.0f;
    }
    if (g_pose.ok && g_rig.spine >= 0 && g_rig.parents[g_rig.spine] >= 0) {
        const Qs& hips = g_pose.model[static_cast<size_t>(g_rig.parents[g_rig.spine])];
        r.hips = hips.t;
        r.hipsTurn = hips.q;
        r.chestTurn = g_pose.model[static_cast<size_t>(g_rig.chest)].q;
    }
    armtrace::Solved(r);
}

// ... and what the arms' hand bones hold now (g_bytes, as just read), at Present and as the render thread starts.
void TraceLook(Hook hook) {
    if (!armtrace::On() || (hook != Hook::Present && hook != Hook::Render) || !g_rig.Usable()) return;
    const std::vector<uint8_t>& now = g_bytes[static_cast<int>(Array::Model)];
    bool ours[2] = {};
    V3 hand[2];
    for (int side = 0; side < 2; ++side) {
        const int bone = g_rig.arm[side].hand;
        if (static_cast<size_t>(bone + 1) * kQs > now.size()) return;
        const Qs found = body::LoadQs(now.data() + bone * kQs);
        hand[side] = found.t + Rot(found.q, g_stats.body.arm[side].palmInHand);
        const Solution& s = Standing();
        ours[side] = s.bones > bone && (s.moved[bone] & kMovedModel) && Len(found.t - s.solved[bone].t) < 0.001f;
    }
    armtrace::Looked(hook == Hook::Render, Qpc(), ours, hand);
}

// The hands as the game would make them from the local array as it stands now (g_bytes, after our write), for the log and the trace: what is seen
// if the picture is made from it (docs/VRIK-V1-BUILD.md 16).
void LookAtMade(const Qs& hips) {
    const Solution& s = Standing();
    const std::vector<uint8_t>& local = g_bytes[static_cast<int>(Array::Local)];
    V3 hand[2];
    for (int side = 0; side < 2; ++side) {
        const int b = g_rig.arm[side].hand;
        Qs made;
        if (!g_stats.body.arm[side].posed || g_answer.fade[side] < 1 || b >= s.bones || !MadeOf(g_rig, local.data(), local.size(), b, &made)) return;
        const V3 palm = g_stats.body.arm[side].palmInHand;
        hand[side] = made.t + Rot(made.q, palm);
        g_stats.madeOffM = std::max(g_stats.madeOffM, Len(hand[side] - s.solved[b].t - Rot(s.solved[b].q, palm)));
        g_stats.madeOffDeg = std::max(g_stats.madeOffDeg, QAngle(made.q, s.solved[b].q) / kRad);
    }
    ++g_stats.made;
    if (g_pose.ok) g_stats.madeTurnDeg = std::max(g_stats.madeTurnDeg, QAngle(hips.q, g_pose.model[static_cast<size_t>(g_rig.parents[g_rig.spine])].q) / kRad);
    if (armtrace::On()) armtrace::Made(hand, hips.q);
}

Space SpaceNow(const Buffers& b) { return b.local && g_localTrusted ? g_cfg.space : Space::Model; }

// The kept answer into the arrays (g_bytes holds them as just read).
void WriteAnswer(Hook hook, const Buffers& b) {
    if (!HaveAnswer()) {
        PutBackAll();  // nothing is posed (no hands, faded out): the game's own pose again
        return;
    }
    if (g_cfg.space == Space::Local && SpaceNow(b) != Space::Local) {
        g_stats.why = "space local, but no array next to the model one composes into it";
        ++g_stats.planFail;
        PutBackAll();
        return;
    }
    // Just before the write: the player, the path and the arrays once more.
    Buffers again;
    const char* why = "";
    if (!Resolve(&again, &why) || !again.Same(b)) {
        ++g_stats.planFail;
        g_stats.why = "the pose moved between the look and the write";
        return;
    }
    Memory& m = bridge::Mem();
    // The chest on the hips the game has just written (body/WaistNow.h).
    const std::vector<uint8_t>& local = g_bytes[static_cast<int>(Array::Local)];
    Qs hips;
    const bool onHips = SpaceNow(b) != Space::Model && HipsNow(g_rig, local.data(), local.size(), &hips);
    if (onHips && g_cfg.waistDrawn && !g_cfg.test) StandOn(g_rig, hips, g_turned ? &g_turnedAnswer : &g_answer);
    if (g_rig.spine >= 0 && local.size() >= static_cast<size_t>(g_rig.n) * kQs) {  // (seen, also when they were no whole transforms: the next change is looked at again)
        int n = 0;
        for (int p = g_rig.parents[g_rig.spine]; p >= 0 && n < kMostHips; p = g_rig.parents[p]) std::memcpy(g_hipsSeen[n++], local.data() + static_cast<size_t>(p) * kQs, kQs);
    }
    std::vector<Kept> stale;
    const Applied done = ApplySolution(Standing(), SpaceNow(b), g_bytes, &g_ledger, &stale, [&](Array a, int first, const uint8_t* bytes, int count) {
        const uint64_t data = a == Array::Local ? b.local : b.model;
        return m.WriteBytes(static_cast<uintptr_t>(data + static_cast<uint64_t>(first) * kQs), bytes, static_cast<size_t>(count) * kQs);
    });
    // A bone posed before and left to the game now (another test bone, an arm switched off).
    for (const Kept& k : stale) {
        PutBack(b, k);
        std::vector<uint8_t>& now = g_bytes[static_cast<int>(k.array)];
        if (k.sane && static_cast<size_t>(k.bone + 1) * kQs <= now.size()) std::memcpy(now.data() + k.bone * kQs, k.game, kQs);
    }
    g_stats.refused += static_cast<uint32_t>(done.refused);
    if (onHips && hook == Hook::Pose && !g_cfg.test) LookAtMade(hips);
    if (!done.model && !done.local) return;
    for (int a = 0; a < kArrays; ++a)
        if (!g_bytes[a].empty()) g_clock.Left(static_cast<Array>(a), WatchHash(g_bytes[a]));
    ++g_stats.writes[static_cast<int>(hook)];
    g_stats.modelBones = done.model;
    g_stats.localBones = done.local;
    g_stats.why = "";
}

// ---- A visit ---------------------------------------------------------------------------------------------------------

// The pose thread's quick look: true when the chest, both upper arms and both hands still hold the answer in
// every array it goes into (nothing to do).
bool StillOurs() {
    if (!HaveAnswer()) {
        const bool nothing = g_ledger.All().empty();
        if (nothing) g_poseIdle.store(true, std::memory_order_relaxed);
        return nothing;
    }
    if (!g_fast.model || GetTickCount64() - g_fastTick > 100) return false;
    const Space space = SpaceNow(g_fast);
    const Solution& answer = Standing();
    auto holds = [&](Array a, int bone) {
        const uint64_t data = a == Array::Local ? g_fast.local : g_fast.model;
        const uint8_t flag = a == Array::Local ? kMovedLocal : kMovedModel;
        if (bone < 0 || space == (a == Array::Local ? Space::Model : Space::Local) || !(answer.moved[bone] & flag)) return true;
        uint8_t now[kQs], want[kQs];
        if (!data || !bridge::Mem().ReadBytes(static_cast<uintptr_t>(data + bone * kQs), now, kQs)) return false;
        std::memcpy(want, now, kQs);
        StoreQs(want, a == Array::Local ? answer.local[bone] : answer.solved[bone]);
        return std::memcmp(now, want, kQs) == 0;
    };
    if (g_cfg.test) return holds(Array::Local, g_testBone) && holds(Array::Model, g_testBone);
    for (int bone : g_sentinels)
        if (!holds(Array::Local, bone) || !holds(Array::Model, bone)) return false;
    // The hips are the game's own; the chest's turn in the local array stands on them.
    if (g_cfg.waistDrawn && g_fast.local && space != Space::Model && g_rig.spine >= 0 && g_rig.spine < answer.bones && (answer.moved[g_rig.spine] & kMovedLocal)) {
        int n = 0;
        for (int p = g_rig.parents[g_rig.spine]; p >= 0 && n < kMostHips; p = g_rig.parents[p], ++n) {
            uint8_t now[kQs];
            if (!bridge::Mem().ReadBytes(static_cast<uintptr_t>(g_fast.local + static_cast<uint64_t>(p) * kQs), now, kQs) || std::memcmp(now, g_hipsSeen[n], kQs) != 0) return false;
        }
    }
    return true;
}

void VisitLocked(Hook hook, uint64_t frame) {
    const int h = static_cast<int>(hook);
    if (hook == Hook::Pose) FollowFacing(false);
    if (hook == Hook::Pose && StillOurs()) {
        ++g_stats.polls;
        return;
    }
    if (hook == Hook::Pose) FollowFacing(true);
    ++g_stats.visits[h];
    // A new layout is copied on our own threads only (it allocates): the game's threads skip until then.
    if (hook == Hook::Camera || hook == Hook::Pose) RefreshLayout();
    else if (LayoutStale()) return;
    // Nothing, not even a look, unless the head camera sits at the AC's eyes in play.
    if (!camwrite::AcEyesOn()) {
        ++g_stats.gateOff;
        g_stats.why = "the head camera is not at the AC's eyes (garage, menu, scene, loading, or no `anchor ac`)";
        Stop();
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
        if (const int64_t kicked = g_kickQpc.load(std::memory_order_relaxed)) {
            const double ms = static_cast<double>(Qpc() - kicked) * 1000.0 / g_qpcPerSec;
            ++g_stats.takes[ms < Stats::kTakeMs ? std::max(0, static_cast<int>(ms)) : Stats::kTakeMs];
        }
    }

    // When the game writes the pose, and whether what we wrote is still there.
    for (int a = 0; a < kArrays; ++a) {
        if (g_bytes[a].empty()) continue;
        g_clock.Visit(static_cast<Array>(a), hook, WatchHash(g_bytes[a]));
        g_ledger.Look(static_cast<Array>(a), hook, g_bytes[a].data(), static_cast<size_t>(b.n));
    }
    const bool mayWrite =
        g_cfg.Writes() && g_cfg.write && !g_held.load(std::memory_order_relaxed) && bridge::Has(bridge::Feature::BodyWrite);
    if (hook == Hook::Pose) {  // racing whatever reads the pose next: the kept bytes, and nothing else
        if (mayWrite) WriteAnswer(hook, b);
        else PutBackAll();
        return;
    }
    // Whether the two arrays are one pose right now (and so whether the second one is the local array at all).
    Decode(g_bytes[kModel], &g_base[kModel]);
    if (b.local) {
        Decode(g_bytes[kLocal], &g_base[kLocal]);
        const PoseSync sync = CheckSync(g_base[kLocal], g_base[kModel], g_layout.skeleton.parents);
        ++g_stats.syncAll[h];
        if (sync.checked && sync.agree * 10 >= sync.checked * 9) {
            ++g_stats.syncOk[h];
            g_localTrusted = true;
        }
    }
    if (!g_cfg.Writes()) {
        Stop();
        return;
    }
    TraceLook(hook);
    if (hook == Hook::Camera) {
        // Before the new answer: the hands and their weapons as they stand there, whatever the solve believes.
        if (frame != g_lastFrame && HaveAnswer() && !g_cfg.test && !g_carry.Busy())
            for (int side = 0; side < 2; ++side)
                if (g_answer.fade[side] >= 1) LookAtGrip(g_rig, side, g_grip, g_base[kModel], &g_stats.grip[side]);
        SolveFrame(frame);
        TraceArms(frame);
    }
    if (!mayWrite) {
        if (g_held.load(std::memory_order_relaxed)) g_stats.why = "";
        else if (g_cfg.write) g_stats.why = "the bridge's body write is off (not the known build)";
        PutBackAll();
        return;
    }
    // A new answer goes in at once when the pose thread keeps it there.
    if (hook == g_cfg.at || (hook == Hook::Camera && g_cfg.at == Hook::Pose)) WriteAnswer(hook, b);
}

void Visit(Hook hook, uint64_t frame = 0) {
    const bool ours = hook == Hook::Camera || hook == Hook::Pose;
    if (ours) {
        AcquireSRWLockExclusive(&g_lock);
    } else if (!TryAcquireSRWLockExclusive(&g_lock)) {
        g_busy[static_cast<int>(hook)].fetch_add(1, std::memory_order_relaxed);
        return;
    }
    VisitLocked(hook, frame);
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

// Where the guns point, for the log; `lean`: g_aimFrame's. Yaw and pitch are the player's: from the view base, right and up.
std::string AimText(const SolveReport& r, const Quat& lean) {
    std::string s = "vrik: aim:";
    for (int side = 0; side < 2; ++side) {
        const ArmReport& a = r.arm[side];
        const char* name = side == 0 ? "L" : "R";
        aim::HandRay ray{};
        if (!a.posed) {
            s += Fmt(" %s not posed |", name);
            continue;
        }
        const V3 d = a.viewBarrel;
        s += Fmt(" %s barrel at yaw %+.1f pitch %+.1f deg, %s", name, std::atan2(d.x, d.z) / kRad,
                 std::asin(std::clamp(d.y, -1.0f, 1.0f)) / kRad, a.aimed ? "" : "as the grip is held (no aim pose, or aim off)");
        if (a.aimed)
            s += Fmt("%.2f deg off the controller's ray (wrist bent %.0f deg%s)", a.offDeg, a.bendDeg, a.limited ? ", LIMITED" : "");
        if (a.trailDeg > 0.05f) s += Fmt(", %.1f deg behind the hand by its weight", a.trailDeg);
        if (aim::LatestRay(side, &ray))
            s += Fmt(", ray from (%.2f,%.2f,%.2f) along (%.3f,%.3f,%.3f) |", ray.origin[0], ray.origin[1], ray.origin[2], ray.dir[0],
                     ray.dir[1], ray.dir[2]);
        else s += ", NO ray |";
    }
    return s + Fmt(" the AC leans %.1f deg", QAngle(lean, Quat{}) / kRad);
}

// The hold of each hand, and how far the weapon and the fingers stood from it (docs/VRIK-V1-BUILD.md 14).
struct GripNow {
    bool learned = false;
    int weapon = 0;
    float gameOff = 0;
    QsDiff rest;
    std::string bone;
};
std::string GripText(const Config& c, const Stats& st, const GripNow now[2]) {
    std::string s = "vrik: grip:";
    for (int side = 0; side < 2; ++side) {
        const GripSeen& g = st.grip[side];
        const GripNow& n = now[side];
        s += Fmt("%s %s ", side ? " |" : "", side ? "R" : "L");
        if (g.looks)
            s += Fmt("the drawn weapon at most %.3f m and %.1f deg off its place in the drawn hand, any other bone %.3f m%s%s, in %d looks", g.gunM, g.gunDeg, g.bonesM,
                     g.bonesM > 0.01f ? " at " : "", g.bonesM > 0.01f ? n.bone.c_str() : "", g.looks);
        else s += "not looked at";
        if (!c.gripFixed) continue;
        s += n.learned ? Fmt("; the hold of weapon %d learned", n.weapon) : Fmt("; the hold of weapon %d not learned yet, the skeleton's", n.weapon);
        if (n.rest.metres > 0.005f || n.rest.radians > 1 * kRad) s += Fmt(" (%.3f m, %.1f deg from the skeleton's)", n.rest.metres, n.rest.radians / kRad);
        s += Fmt("; the game's own weapon up to %.3f m off it, left out", n.gameOff);
    }
    if (!c.gripFixed) s += " | `grip game`: the hold as the game's arrays have it";
    if (st.made)
        s += Fmt(" | the game's hips turned by up to %.1f deg between a solve and its frame; made from the local array the hands would stand %.3f m and %.1f deg off at most, in %d looks%s",
                 st.madeTurnDeg, st.madeOffM, st.madeOffDeg, st.made, c.waistDrawn ? "" : " (`waist solved`)");
    if (!c.facingDrawn) return s + " | `facing solved`";
    if (!st.again) return s + " | the body never turned away between a solve and its picture";
    return s + Fmt(" | the body turned away between a solve and its picture: solved again %u time(s), up to %.1f deg off, %.1f to %.1f ms after the camera write", st.again,
                   st.againDeg, st.againFromMs, st.againToMs);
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

// "; in the ms after the game's camera write: 0:52 3:7 24+:1": where in its frame the game writes the pose. Were a part of the
// frame always empty, the pose thread could rest in it.
std::string TakesText(const Stats& st) {
    std::string s;
    for (int i = 0; i <= Stats::kTakeMs; ++i)
        if (st.takes[i]) s += Fmt(i < Stats::kTakeMs ? " %d:%u" : " %d+:%u", i, st.takes[i]);
    return s.empty() ? s : "; by the ms after the game's camera write:" + s;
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
    const ArmBones& a = g_rig.arm[side];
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
                         body::PathText(g_layout.poseOwner).c_str(), g_layout.arrayOff, body::SpaceText(g_layout.space), g_rig.head));
    for (int side = 0; side < 2; ++side) {
        const ArmBones& a = g_rig.arm[side];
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
    if (!g_rig.Usable()) {
        lines->push_back("vrik: probe: the body cannot be posed: " + g_rig.whyAll);
        return;
    }
    const V3 l = g_rig.restModel[g_rig.arm[0].upper].t, r = g_rig.restModel[g_rig.arm[1].upper].t;
    lines->push_back(Fmt("vrik: probe: the rest pose's shoulders: left (%.2f,%.2f,%.2f), right (%.2f,%.2f,%.2f): the model looks along "
                         "(%.2f,%.2f,%.2f), %.0f deg from its +Z; the physics body's rotation carries the model as it is, so its +Z is "
                         "the AC's %s and yaw_offset stays 0",
                         l.x, l.y, l.z, r.x, r.y, r.z, g_rig.front.x, g_rig.front.y, g_rig.front.z, g_rig.frontYaw / kRad,
                         g_rig.front.z < 0 ? "back" : "front"));
    for (int side = 0; side < 2; ++side) {
        const V3 p = g_rig.palm[side];
        lines->push_back(Fmt("vrik: probe: %s: the gun's grip in the hand bone's frame (`hand palm`), from the rest pose: (%.3f,%.3f,%.3f); it should be "
                             "%s_Weapon_00's l.t in the lines below", side == 0 ? "L" : "R", p.x, p.y, p.z, side == 0 ? "L" : "R"));
    }
    lines->push_back(Fmt("vrik: probe: the chest turns at %s#%d with %d bones (the legs are not among them); the shoulders ride %s#%d",
                         BoneName(g_rig.spine).c_str(), g_rig.spine, static_cast<int>(g_rig.torsoTree.size()),
                         BoneName(g_rig.chest).c_str(), g_rig.chest));
    for (int side = 0; side < 2; ++side) {
        const ArmBones& a = g_rig.arm[side];
        V3 fingers, across;
        if (!HandAxes(g_rig.restModel, a, &fingers, &across)) continue;
        const Quat own = QConj(g_rig.restModel[a.hand].q);
        fingers = Rot(own, fingers);
        across = Rot(own, across);
        lines->push_back(Fmt("vrik: probe: %s hand in its bone's own frame: the fingers run along (%.2f,%.2f,%.2f), little to index along "
                             "(%.2f,%.2f,%.2f): the grip's -Y and -Z go there; the elbow's hinge in the upper arm's (%.0f,%.0f,%.0f)",
                             side == 0 ? "L" : "R", fingers.x, fingers.y, fingers.z, across.x, across.y, across.z, g_rig.hinge[side].x,
                             g_rig.hinge[side].y, g_rig.hinge[side].z));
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

// The log's one line for this AC: what it stands on, where the eyes are, whose the arms are (docs/LEGS.md). False: not (yet, or again).
bool LegsLine(const Config& cfg, bool gate, const Stats& st, legs::Line* out) {
    if (!g_legsOwed || !cfg.arms || !gate || !g_layout.ok) return false;
    const bool solved = g_layout.hasPose && g_rig.Usable() && g_pose.ok && st.body.eyeCamera;
    if (++g_legsSeconds < (solved ? 3u : 10u)) return false;  // it stands on its feet by then; or it never comes to a solve
    g_legsOwed = false;
    const body::Skeleton& k = g_layout.skeleton;
    legs::Line& l = *out;
    if (g_layout.hasPose) l.found = legs::Find(k.bones, k.name);
    else l.found.by = "its own skeleton is not found";  // (this one may be another AC's)
    l.skeleton = k.name;
    l.bones = k.Count();
    const auto height = [&](const std::vector<Qs>& pose, int bone) {
        return bone >= 0 && bone < static_cast<int>(pose.size()) ? pose[static_cast<size_t>(bone)].t.y : 0.0f;
    };
    l.head = height(g_rig.restModel, g_rig.head);
    l.restHips = g_fit.ok ? g_fit.hips : height(g_rig.restModel, g_rig.spine);  // (the fit knows them on a body without arms, too)
    if (g_pose.ok) l.hips = height(g_pose.model, g_rig.spine);
    l.haveEye = st.body.eyeCamera;
    l.eye = st.body.eye.y;
    if (!g_rig.Usable()) l.noArms = g_rig.whyAll;
    else if (!solved) l.noArms = st.why[0] ? st.why : "no solve yet";
    for (const ArmReport& a : st.body.arm)
        if (a.scale > 0) l.scale = a.scale;
    return true;
}

// What each hand holds, four times a second in play (our file thread): the game's own slots and its table of parts.
void LookAtWeapons() {
    if (!bridge::Has(bridge::Feature::AmmoRead)) return;
    static const reload::watch::Vtables vt = bridge::Has(bridge::Feature::PartsRead) ? reload::watch::VtablesOf(bridge::Table()) : reload::watch::Vtables{};
    Memory& m = bridge::Mem();
    const bridge::Player player = bridge::Player::Find(m, bridge::Table());
    if (!player.Valid()) return;
    blade::ArmWeapon w[blade::kArms];
    g_weapons.Read(m, bridge::Table(), player.Address(), w);
    HeldLook look[2];
    uint64_t model[2] = {};
    for (int side = 0; side < 2; ++side) {
        HeldLook& l = look[side];
        l.slotRead = w[side].read;
        l.slotEmpty = w[side].read && w[side].empty;
        l.id = w[side].id;
        l.type = w[side].type;
        if (!vt.ok()) continue;
        using reload::watch::Miss;
        const reload::watch::Way way = reload::watch::FollowArm(m, vt, reload::watch::Route{}, player.Address(), side == 0 ? reload::Arm::Left : reload::Arm::Right);
        const Miss miss = way.miss;
        l.partRead = miss != Miss::Player && miss != Miss::Model && miss != Miss::Part;
        l.partThere = l.partRead && miss != Miss::NoPart;
        model[side] = l.partThere ? way.part : 0;
    }
    // How long a new one is: a few reads until it is known, and then none. (The size watch is written by this thread alone.)
    carry::SizeWatch size[2] = {g_sizeBy[0], g_sizeBy[1]};
    bool sized = false;
    for (int side = 0; side < 2; ++side) {
        if (!size[side].Wants(look[side].id, model[side], HeldOf(look[side]) == Held::Gun)) continue;
        bridge::ModelPiece piece;
        const bool read = bridge::Table().knownBuild && bridge::ReadPiece(m, bridge::Table(), model[side], &piece);
        sized |= size[side].Look(read ? &piece : nullptr) || size[side].GaveUp();
    }
    AcquireSRWLockExclusive(&g_lock);
    for (int side = 0; side < 2; ++side) {
        g_partsNew |= g_heldBy[side].Look(look[side]);
        g_sizeBy[side] = size[side];
        const blade::ArmWeapon& a = w[side];
        if (!a.read) continue;  // (one that is not read for a moment weighs as it did)
        heft::Weapon& now = g_inArm[side];
        g_feelNew |= !now.read || now.id != a.id || now.empty != a.empty;
        now = {true, a.empty, a.melee, a.id, a.type, a.size, a.weight};
    }
    g_partsNew |= sized;
    ReleaseSRWLockExclusive(&g_lock);
}

// The one line about what the player brought (under the lock): on every new AC, weapon or judgement.
void SayParts(std::vector<std::string>* lines) {
    for (std::string& l : g_partsSaid) lines->push_back(std::move(l));
    g_partsSaid.clear();
    if (!g_partsNew || !g_cfg.arms || !g_layout.ok || !g_layout.hasPose) return;
    if (!g_rig.Usable()) {
        g_partsNew = false;
        lines->push_back(Fmt("vrik: parts: skeleton '%s', %d bones: %s: BOTH ARMS ARE LEFT TO THE GAME, the guns fire where the game aims them",
                             g_layout.skeleton.name.c_str(), g_layout.skeleton.Count(), g_rig.whyAll.c_str()));
        return;
    }
    if (!g_pose.ok) return;  // not posed yet: in a moment
    g_partsNew = false;
    std::string s = Fmt("vrik: parts: skeleton '%s', %d bones; ", g_layout.skeleton.name.c_str(), g_layout.skeleton.Count());
    for (int side = 0; side < 2; ++side) {
        const bool gun = g_heldBy[side].Now() != Held::Bare || !g_cfg.bareHands;
        s += ArmText(side, SizeOf(g_rig, side, g_pose.model), g_heldBy[side], g_judge[side], g_cfg.armLength);
        if (gun && !g_judge[side].Left()) s += Fmt("; it points along its bone's %s, the muzzle %.2f m ahead and %.2f up", AxisText(g_cfg.barrel).c_str(), g_cfg.muzzle[0], g_cfg.muzzle[1]);
        if (g_heldBy[side].Now() != Held::Bare) s += "; " + SizeText(g_sizeBy[side].Now());
        if (side == 0) s += " | ";
    }
    lines->push_back(s);
}

// The second's lines. The pose thread cannot put the arms back while g_lock is held here: so only copies are made under it (and the
// probe's looks), and the text is written after it.
void Second() {
    std::vector<std::string> lines, probed;
    AcquireSRWLockExclusive(&g_lock);
    const int64_t held = Qpc();
    if (g_cfg.arms && camwrite::AcEyesOn()) CheckRest();
    SayParts(&probed);  // only when something is new
    const Config cfg = g_cfg;
    const Stats st = g_stats;
    const bool gate = camwrite::AcEyesOn();
    RefreshLayout();
    if (cfg.probe && !gate) {
        probed.push_back(Fmt("vrik: probe: waiting for the AC eyes' gate (%s)", st.why));
    } else if (cfg.probe) {
        Buffers b;
        const char* why = "";
        RefreshLayout();
        if (!Resolve(&b, &why)) {
            probed.push_back(Fmt("vrik: probe: no pose to look at: %s", why));
        } else if (!ReadArray(b.model, b.n, &g_bytes[1]) || (b.local && !ReadArray(b.local, b.n, &g_bytes[0]))) {
            probed.push_back("vrik: probe: the pose's arrays could not be read");
        } else {
            Decode(g_bytes[1], &g_base[1]);
            if (b.local) Decode(g_bytes[0], &g_base[0]);
            else g_base[0].clear();
            if (g_layoutNew) {
                g_layoutNew = false;
                ProbeLayout(&probed);
            }
            ProbePose(b, &probed);
            ProbeArm(0, b, &probed);
            ProbeArm(1, b, &probed);
        }
    }
    const std::string tornAt = st.torn && st.tornBone >= 0 ? " at " + BoneName(st.tornBone) : "", spinAt = BoneName(st.spinBone),
                      keptAt = st.kept && st.keptBone >= 0 ? BoneName(st.keptBone) : "no bone",
                      carried = cfg.arms && g_carryCfg.there ? g_carry.Text(g_back) : "";
    GripNow grip[2];
    for (int side = 0; side < 2; ++side)
        grip[side] = {g_grip.Learned(side), g_grip.Weapon(side), g_grip.TakeGameOff(side), g_rig.Usable() ? g_grip.FromRest(g_rig, side) : QsDiff{}, BoneName(st.grip[side].bone)};
    const Ledger ledger = g_ledger;
    const PoseClock clock = g_clock;
    const bool trusted = g_localTrusted;
    const Quat lean = g_aimFrame.lean;
    legs::Line legsLine;
    const bool sayLegs = LegsLine(cfg, gate, st, &legsLine);
    std::string standSaid;
    standSaid.swap(g_standSaid);
    HandAges ages;
    if (HandAges& h = g_handAges; cfg.arms && h.solves && GetTickCount64() - h.at >= 5000) {
        ages = h;
        h = HandAges{};
        h.at = GetTickCount64();
    }
    // A new second.
    const char* keepWhy = g_stats.why;
    const SolveReport keepBody = g_stats.body;
    g_stats = Stats{};
    g_stats.why = keepWhy;
    g_stats.body = keepBody;
    g_ledger.EndSecond();
    g_clock.EndSecond();
    const double heldUs = static_cast<double>(Qpc() - held) * 1e6 / g_qpcPerSec;
    ReleaseSRWLockExclusive(&g_lock);

    uint32_t busy[kHooks];
    for (int h = 0; h < kHooks; ++h) busy[h] = g_busy[h].exchange(0, std::memory_order_relaxed);
    if (cfg.Any()) {
        lines.push_back(Fmt("vrik: %s | the AC eyes' gate %s | visits: camera %u, present %u (%u skipped), render %u (%u skipped), "
                            "pose %u (%u quick looks)%s%s",
                            cfg.Writes() ? (cfg.test ? "test raise" : "arms on") : "probe", gate ? "on" : "OFF", st.visits[0],
                            st.visits[1], busy[1], st.visits[2], busy[2], st.visits[3], st.polls,
                            st.noPose || st.gateOff ? "; waiting: " : "", st.noPose || st.gateOff ? st.why : ""));
        if (cfg.Writes()) {
            const SolveReport& r = st.body;
            lines.push_back(Fmt("vrik: body: %u solve(s) for %u game frame(s); torn looks skipped %u%s%s%s%s; answers kept %u | fade L %.2f R "
                                "%.2f chest %.2f | torso %+.1f deg (asked %+.1f; the AC's front is %+.1f deg from the view) | SPIN: the "
                                "most one bone turned between two frames %.1f deg (%s, %.0f deg/s); held back by joint_speed %u; our longer arm found in the game's pose %u",
                                st.solves, st.frames, st.torn, st.torn ? " (the last: " : "", st.torn ? st.tornWhy : "",
                                tornAt.c_str(), st.torn ? ")" : "", st.kept,
                                r.arm[0].fade, r.arm[1].fade, r.torsoFade, r.twistDeg, r.wantDeg, r.frontDeg, st.spinDeg,
                                spinAt.c_str(), st.spinRate, st.slowed, st.ownLength));
            if (st.footing)
                lines.push_back(Fmt("vrik: footing: in %u look(s) the game had the legs elsewhere in the model array alone (uneven ground): at most %d "
                                    "leg bone(s), the hips by %.2f m; no torn look, the arms stay yours",
                                    st.footing, st.legsApart, st.hipsApart));
            if (st.kept)
                lines.push_back(Fmt("vrik: %u frame(s) kept the last answer, the arms stood still in them: %s, at %s (its scale %.4f %.4f %.4f)",
                                    st.kept, st.keptWhy, keptAt.c_str(), st.keptScale.x,
                                    st.keptScale.y, st.keptScale.z));
            // At `pose` the camera's visit puts each new answer in, and the pose thread keeps it there.
            uint32_t w = st.writes[static_cast<int>(cfg.at)];
            if (cfg.at == Hook::Pose) w += st.writes[static_cast<int>(Hook::Camera)];
            if (g_held.load(std::memory_order_relaxed))
                lines.push_back("vrik: solved and published only: the palettes' writer puts it into the draw data (rubiconvr_palette.txt), nothing "
                                "is written into the pose");
            else if (!cfg.write)
                lines.push_back("vrik: at none: solved and published only, nothing is written into the pose");
            else
                lines.push_back(Fmt("vrik: written at %s: %u time(s) this second (%d model + %d local bone(s) the last time; %u refused by "
                                    "the bridge)%s%s",
                                    HookText(cfg.at), w, st.modelBones, st.localBones, st.refused, w ? "" : "; NOT written: ",
                                    w ? "" : st.why));
            lines.push_back("vrik: still ours at the first look from each hook point after a write: model array: " +
                            HeldText(ledger, Array::Model) + " | local array: " + HeldText(ledger, Array::Local));
            if (cfg.at == Hook::Pose)
                lines.push_back(Fmt("vrik: at pose: the game took the bones back %u time(s) this second (the same bytes put back at once, "
                                    "no new solve)%s",
                                    st.reasserts, TakesText(st).c_str()));
        }
        lines.push_back("vrik: the game changed the arms' bones between hook points: model array: " + ClockText(clock, Array::Model) +
                        " | local array: " + ClockText(clock, Array::Local));
        lines.push_back(Fmt("vrik: local composes into model (looks that agreed / all): camera %u/%u, present %u/%u, render %u/%u%s",
                            st.syncOk[0], st.syncAll[0], st.syncOk[1], st.syncAll[1], st.syncOk[2], st.syncAll[2], trusted ? "" : " (the local array is not trusted yet: not written)"));
        if (st.restored || st.restoredGone)
            lines.push_back(Fmt("vrik: put back: %u bone(s) got the game's values again; %u had already been rewritten by the game or "
                                "were out of reach",
                                st.restored, st.restoredGone));
        if (sayLegs) lines.push_back(legs::LineText(legsLine));
        if (!standSaid.empty()) lines.push_back(standSaid);
        if (cfg.arms && !carried.empty()) lines.push_back(carried);
        if (cfg.arms) {
            std::string s = "vrik: arms:";
            for (int side = 0; side < 2; ++side) {
                const ArmReport& a = st.body.arm[side];
                const char* name = side == 0 ? "L" : "R";
                if (!a.on && !a.posed) {
                    s += Fmt(" %s off |", name);
                } else if (!a.posed) {
                    s += Fmt(" %s %s, fade %.2f%s%s |", name, a.hand ? "hand tracked" : "NO hand pose", a.fade,
                             a.solved.why[0] ? ", not solved: " : "", a.solved.why);
                } else {
                    s += Fmt(" %s goal (%.2f,%.2f,%.2f) miss %.2f m, shoulder gives %+.2f m, arm x%.2f, elbow %.0f deg%s%s%s, scale %.2f, fade %.2f%s |", name, a.goal.grip.x,
                             a.goal.grip.y, a.goal.grip.z, a.miss, a.give, a.longer, a.solved.elbowDeg, a.solved.clamped ? ", out of range" : "",
                             a.solved.coned ? ", shoulder cone" : "", a.hand ? "" : ", NO hand pose now", a.scale, a.fade,
                             a.solved.ok ? "" : ", kept from the last solve");
                }
            }
            s += Fmt(" the chest leans %.1f deg after them, the game would lean it %.1f (%s) |", st.body.leanDeg, st.body.gameLeanDeg, cfg.upperStill ? "left out" : "kept");
            s += Fmt(" yaw: view %.1f, the body's +Z (its back) %.1f deg%s, the view in the model %+.1f deg%s%s", st.viewYawDeg,
                     st.bodyYawDeg, st.haveYaw ? "" : " (NOT both read)", st.usedYawDeg, st.body.why[0] ? " | " : "", st.body.why);
            lines.push_back(s);
            {
                const V3 d = st.body.eye - st.body.eyeBone;
                lines.push_back(Fmt("vrik: eye: the hands are measured from %s: (%.2f,%.2f,%.2f) in the model; the other way's place is %.2f m from it "
                                    "(%.2f higher): %.1f deg at a hand 4 m out",
                                    st.body.eyeCamera ? "the camera's own eye" : "the Head bone's guess at the eye", st.body.eye.x, st.body.eye.y,
                                    st.body.eye.z, Len(d), d.y, std::atan2(Len(d), 4.0f) / kRad));
            }
            if (st.body.arm[0].posed || st.body.arm[1].posed) lines.push_back(AimText(st.body, lean));
            if (st.body.arm[0].posed || st.body.arm[1].posed) lines.push_back(GripText(cfg, st, grip));
            if (const HandAges& h = ages; h.solves) {
                const double n = h.solves;
                if (h.at)
                    lines.push_back(Fmt("vrik: hands: located %.1f ms before the solve (%.1f at most), for the moment %.1f ms after it (if the headset's clock "
                                        "is the performance counter); of the camera's own headset frame in %u of %u solves; the head of the hands' moment "
                                        "%.2f cm (%.2f at most) from the camera's, taken along",
                                        h.oldMs / n, h.oldMostMs, h.toMs / n, h.sameFrame, h.solves, h.apartCm / n, h.apartMostCm));
            }
        }
        lines.insert(lines.end(), probed.begin(), probed.end());
        static double most = 0;  // a line when it is more than it was, and not each second
        if (heldUs > most * 1.25 && heldUs > 100) {
            most = heldUs;
            lines.push_back(Fmt("vrik: this second's look for the log kept the pose thread waiting for %.0f us, the most so far%s", heldUs,
                                cfg.probe ? " (`probe` in rubiconvr_vrik.txt is the most of it)" : ""));
        }
    }
    for (const std::string& l : lines) Log("%s", l.c_str());
}

// ---- The switch file, the threads ------------------------------------------------------------------------------------

DWORD WINAPI PoseThread(void*) {
    const exiting::ThreadScope scope("vrik pose");
    uint32_t looks = 0;
    while (!exiting::Leaving()) {
        if (g_at.load(std::memory_order_relaxed) != static_cast<int>(Hook::Pose) || g_held.load(std::memory_order_relaxed)) {
            Sleep(50);  // (held: what was written is put back at the next camera write)
            continue;
        }
        if (!camwrite::AcEyesOn()) {
            Visit(Hook::Pose);  // puts back what is ours, then waits
            Sleep(20);
            continue;
        }
        g_poseIdle.store(false, std::memory_order_relaxed);
        Visit(Hook::Pose);
        if (g_poseIdle.load(std::memory_order_relaxed)) {  // nothing to keep: until the next answer (SolveFrame wakes us)
            WaitForSingleObject(g_poseWake, 5);
            continue;
        }
        // Between two looks, in play: no rest, the game takes the bones back at any moment of its frame. But looks with nothing but a
        // SwitchToThread between them took a quarter to a third of its speed from whatever thread shared the core; with these pauses
        // it is a fifth [measured 2026-12-22 on a Ryzen 7 7800X3D with a made-up worker, three runs: 64 to 65 % left before, 78 to
        // 79 % now]. The price there: 2.8 million looks a second instead of 3.1. The core is still offered to a thread that waits for one, every
        // eighth look.
        for (int i = 0; i < 16; ++i) YieldProcessor();
        if ((++looks & 7) == 0) SwitchToThread();
    }
    return 0;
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
    // Another writer, place or test pose: what was written goes back first and the solve starts afresh. A
    // number changed live (a limit, a weight, an angle) leaves the arms where they are.
    const Config& o = g_cfg;
    const Config& c = p.config;
    if (o.Writes() && (o.test != c.test || o.arms != c.arms || o.at != c.at || o.write != c.write || o.space != c.space ||
                       (c.test && (o.bone != c.bone || o.axis != c.axis || o.deg != c.deg || o.subtree != c.subtree))))
        Stop();
    g_cfg = p.config;
    g_testBone = -1;
    g_solvedFrame = ~0ull;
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
    if (was || p.config.Any()) Visit(Hook::Camera, g_kickFrame.load(std::memory_order_relaxed));
    xrinput::WantHands(p.config.arms);
    g_at.store(p.config.Writes() && p.config.write ? static_cast<int>(p.config.at) : -1, std::memory_order_relaxed);
    g_lookAll.store(p.config.probe || p.config.test, std::memory_order_relaxed);
    g_any.store(p.config.Any(), std::memory_order_release);
    if (p.config.Writes() && p.config.write && p.config.at == Hook::Pose && !g_poseThread.exchange(true)) {
        if (HANDLE t = CreateThread(nullptr, 0, PoseThread, nullptr, 0, nullptr)) CloseHandle(t);
    }
}

// Steady hands and the weapons' weight: the words, a line for each new weapon, and every 5 s how far they trailed.
void PollWeight() {
    static std::string last;
    static bool had = false;
    static uint64_t saidAt = 0;
    std::string text;
    const bool has = ReadText(&text, heft::kFile);
    const bool changed = has != had || text != last;
    heft::ConfigParse p;
    if (changed && has) p = heft::ParseConfig(text);
    had = has;
    last = text;
    const uint64_t now = GetTickCount64();
    AcquireSRWLockExclusive(&g_lock);
    if (changed) g_feel = p.config, g_feelNew = true;
    const heft::Config c = g_feel;
    const heft::Weapon weapon[2] = {g_inArm[0], g_inArm[1]};
    const bool fresh = std::exchange(g_feelNew, false) && c.level != heft::Level::Off;
    const bool due = c.level != heft::Level::Off && now - saidAt >= 5000;
    float most[2] = {g_trailMost[0], g_trailMost[1]};
    if (due) g_trailMost[0] = g_trailMost[1] = 0;
    ReleaseSRWLockExclusive(&g_lock);
    if (changed) Log("weight: %ls%s: %s%s%s", heft::kFile, has ? "" : " is not there", has ? p.notes.c_str() : "off", p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str());
    if (fresh)
        for (int side = 0; side < 2; ++side) Log("weight: the %s arm: %s", side == 0 ? "left" : "right", heft::WeaponText(weapon[side], c).c_str());
    if (!due) return;
    saidAt = now;
    if (most[0] > 0.5f || most[1] > 0.5f) Log("weight: in the last 5 s the guns pointed at most %.1f (left) and %.1f deg (right) behind the hands", most[0], most[1]);
}

// The picture's words of the holsters (carry/CarryPoseConfig.h). The file without `arms on` does nothing here.
void PollHolsters() {
    static std::string last;
    static bool had = false;
    std::string text;
    const bool has = ReadText(&text, carry::kPoseFile);
    if (has == had && text == last) return;
    had = has;
    last = text;
    carry::PoseConfigParse p;
    if (has) p = carry::ParsePoseConfig(text);
    AcquireSRWLockExclusive(&g_lock);
    g_carryCfg = p.config;
    carry::FindCarriers(g_layout.skeleton.bones, &g_carryCfg);
    const bool arms = g_cfg.arms;
    ReleaseSRWLockExclusive(&g_lock);
    if (!has) Log("carry: %ls is gone: both weapons in their hands", carry::kPoseFile);
    else
        Log("carry: %ls, the picture's part: %s%s%s%s%s%s", carry::kPoseFile, p.notes.c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str(),
            p.others.empty() ? "" : "; not the picture's words: ", p.others.c_str(), arms ? "" : "; NOTE: needs `arms on` in rubiconvr_vrik.txt");
}

// The switch files and the second's lines: not on the thread that solves each frame, which a slow file would hold up.
DWORD WINAPI Keeper(void*) {
    const exiting::ThreadScope scope("vrik's files");
    uint64_t lastSecond = 0;
    while (!exiting::Leaving()) {
        PollFile();
        PollHolsters();
        PollWeight();
        if (g_any.load(std::memory_order_acquire) && camwrite::AcEyesOn()) LookAtWeapons();
        const uint64_t now = GetTickCount64();
        if (g_any.load(std::memory_order_acquire) && now - lastSecond >= 1000) {
            lastSecond = now;
            Second();
        }
        Sleep(250);
    }
    return 0;
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("vrik");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    while (!exiting::Leaving()) {
        WaitForSingleObject(g_kick, g_any.load(std::memory_order_relaxed) ? 50 : 250);
        if (g_kicked.exchange(false, std::memory_order_acq_rel)) {
            if (g_any.load(std::memory_order_acquire)) Visit(Hook::Camera, g_kickFrame.load(std::memory_order_relaxed));
        } else if (g_any.load(std::memory_order_relaxed) && !camwrite::AcEyesOn()) {
            // The gate shut and the game writes no camera (a load): no visit would put the pose back.
            AcquireSRWLockExclusive(&g_lock);
            Stop();
            ReleaseSRWLockExclusive(&g_lock);
        }
    }
    return 0;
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
    g_poseWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_kick || !g_poseWake) return;
    armtrace::Start();
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
    if (HANDLE t = CreateThread(nullptr, 0, Keeper, nullptr, 0, nullptr)) CloseHandle(t);
    Log("vrik: watching for %ls (probe | test raise | arms on; off without it)", kFile);
}

void Kick(uint64_t frame) {
    if (!g_any.load(std::memory_order_relaxed)) return;
    const int64_t now = Qpc();
    if (g_kickFrame.exchange(frame, std::memory_order_relaxed) != frame)
        g_frameLong.store(now - g_frameQpc.exchange(now, std::memory_order_relaxed), std::memory_order_relaxed);
    g_kickQpc.store(now, std::memory_order_relaxed);
    g_kicked.store(true, std::memory_order_release);
    if (g_kick) SetEvent(g_kick);
}

bool LatestSolution(Solution* out) {
    return g_published.Read(out) && out->bones > 0 && GetTickCount64() - out->tickMs <= kAnswerMs;
}

// What stands in the pose is put back by the next camera visit (VisitLocked, not mayWrite).
void HoldWrites(bool held) { g_held.store(held, std::memory_order_relaxed); }
void DrawnByPalettes(bool drawn) { g_drawnElsewhere.store(drawn, std::memory_order_relaxed); }

// With `arms on` alone the game's threads are visited only when they are the write's hook point: the looks
// from the other points are for the probe and the test.
void OnPresent() {
    if (!g_any.load(std::memory_order_relaxed)) return;
    if (!g_lookAll.load(std::memory_order_relaxed) && !armtrace::On() && g_at.load(std::memory_order_relaxed) != static_cast<int>(Hook::Present)) return;
    Visit(Hook::Present);
}

void OnRenderFirstList() {
    if (!g_any.load(std::memory_order_relaxed)) return;
    if (!g_lookAll.load(std::memory_order_relaxed) && !armtrace::On() && g_at.load(std::memory_order_relaxed) != static_cast<int>(Hook::Render)) return;
    Visit(Hook::Render);
}

}  // namespace rv::vrik
