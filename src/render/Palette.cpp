// M3, the AC's bones as drawn: the running module (render/Palette.h, docs/BONE-PALETTE.md; the maths is
// body/PaletteMath.h's, pure: palette_selftest). Written new; the detours' way of keeping what a list has bound
// follows render/DrawHide.cpp.
//
// Threads:
// - the game's recording threads (OnEvent, the descriptor detours): keep what each list binds; for a draw or
//   dispatch known to use one of the AC's palettes, note the palette's address on the list; hand a few draws a
//   frame to the finder. No waiting, no logging;
// - the game's submitting threads (OnEcl): the write, for the lists about to be submitted;
// - the snapshot thread (ours, woken by Kick): the pose and the AC's place, each time the game has finished one, and
//   the VRIK body's answer for the frame;
// - the finder thread (ours, below normal priority): reads the draws' buffers, learns the palettes, the switch
//   file, the log. Where it takes a lock a game thread takes too, it does so at raised priority, for a few copies.
#include "render/Palette.h"

#include <windows.h>

#include <emmintrin.h>
#include <share.h>
#include <smmintrin.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "body/AcEyes.h"
#include "body/AcLayout.h"
#include "body/CamRig.h"
#include "body/DrawHide.h"
#include "body/PaletteMath.h"
#include "body/VrikMath.h"
#include "body/VrikSolution.h"
#include "bridge/Bridge.h"
#include "bridge/Objects.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "flicker/FrameNotes.h"
#include "render/CamWrite.h"
#include "render/ListMirror.h"
#include "render/NsProbe.h"
#include "render/NsReplay.h"
#include "render/PresentHook.h"
#include "xr/HandPose.h"
#include "xr/XrInput.h"

namespace rv::palette {
namespace {

using drawhide::ClassifyPass;
using drawhide::KeyId;
using drawhide::Pass;

constexpr int kRoots = 32;                // root parameters kept per list
constexpr int kTableSlots = 16;           // descriptors looked at from each table's start, at most
constexpr size_t kReadBytes = 12u << 10;  // of one buffer in one look (a palette of 182 bones is 8.5 to 11.4 KB)
constexpr int kDrawsPerFrame = 48;        // draws handed to the finder in one frame
constexpr double kJobMs = 2.0;            // the finder's time for one frame's draws (every second frame at most)
constexpr size_t kMostTracks = 160;
constexpr int kMostSmall = 60;            // ... of which runs of one to three matrices (every prop has one)
constexpr size_t kMostPalettes = 1024;
constexpr int kHistory = 8;               // snapshots kept; one of the newest six is a drawn frame's
constexpr int kTry = 6;                   // (the pose and the AC's place change at different times: two or so a frame)
constexpr int kSolvesKept = 4;
constexpr double kLookMs = 10.0;          // how long after the camera write the pose is watched
constexpr int64_t kLookEvery = 3000;      // ... every 0.3 ms (in 100 ns)
constexpr uint32_t kRestoreFrames = 120;  // Presents after switching off in which the game's bytes are put back

std::atomic<bool> g_armed{false};
std::wstring g_dir;
double g_qpcPerMs = 1.0;

// ---- What the detours and the submit read ---------------------------------------------------------------------

std::atomic<bool> g_listen{false};   // keep what the lists bind
std::atomic<bool> g_looking{false};  // hand draws to the finder
std::atomic<bool> g_arms{false}, g_hide{false}, g_hideShadows{false}, g_hideDraws{false};
std::atomic<bool> g_writing{false};       // arms, or hide head by its entries, and the gate is on
std::atomic<uint32_t> g_restoreUntil{0};  // a Present count: until then, put the game's bytes back
std::atomic<uint32_t> g_epoch{1};         // raised when what the lists have bound, or the palettes, are not known any more
std::atomic<uint32_t> g_present{1};
std::atomic<int> g_credit{0};
std::atomic<bool> g_testPose{false};
using ArmSource = bool (*)(vrik::Solution*);
std::atomic<ArmSource> g_armSource{nullptr};
std::atomic<void (*)(bool)> g_poseHold{nullptr};

int64_t Qpc() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
double Ms(int64_t ticks) { return static_cast<double>(ticks) / g_qpcPerMs; }

struct Shared {
    explicit Shared(SRWLOCK* l) : l_(l) { AcquireSRWLockShared(l_); }
    ~Shared() { ReleaseSRWLockShared(l_); }
    Shared(const Shared&) = delete;
    Shared& operator=(const Shared&) = delete;
    SRWLOCK* l_;
};
struct Exclusive {
    explicit Exclusive(SRWLOCK* l) : l_(l) { AcquireSRWLockExclusive(l_); }
    ~Exclusive() { ReleaseSRWLockExclusive(l_); }
    Exclusive(const Exclusive&) = delete;
    Exclusive& operator=(const Exclusive&) = delete;
    SRWLOCK* l_;
};
// Around a lock the game's threads take too: our own low-priority thread must not be set aside while it holds it.
struct Hurry {
    Hurry() : was(GetThreadPriority(GetCurrentThread())) { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST); }
    ~Hurry() { SetThreadPriority(GetCurrentThread(), was); }
    Hurry(const Hurry&) = delete;
    Hurry& operator=(const Hurry&) = delete;
    int was;
};

// Where buffers start: the last addresses bound or made into a view. A root argument has no size, and a look past its
// end finds the next draw's constants in the ring; it ends where the next buffer starts.
constexpr uint32_t kStarts = 8192;
std::atomic<uint64_t> g_starts[kStarts];
std::atomic<uint32_t> g_startNext{0};
void NoteStart(uint64_t va) {
    if (g_looking.load(std::memory_order_relaxed))
        g_starts[g_startNext.fetch_add(1, std::memory_order_relaxed) % kStarts].store(va, std::memory_order_relaxed);
}

// ---- Descriptors: which buffer each one names ------------------------------------------------------------------

enum DescKind : uint8_t { kNone = 0, kCbv = 1, kSrv = 2, kUav = 3, kTable = 4 };
const char* DescText(int k) { return k == kCbv ? "CBV" : k == kSrv ? "SRV" : k == kUav ? "UAV" : k == kTable ? "table" : "none"; }

// One word of address, one of size, stride and kind. Copied without a lock: a torn pair is a look at the wrong
// buffer, and every use checks the bytes it finds.
struct Desc {
    std::atomic<uint64_t> va;
    std::atomic<uint64_t> meta;  // size 32 | stride 16 | kind 8
};
struct DescView {
    uint64_t va = 0;
    uint32_t size = 0, stride = 0;
    uint8_t kind = kNone;
};
struct Heap {
    uint64_t cpu = 0, gpu = 0, bytes = 0;
    uint32_t inc = 1;
    Desc* d = nullptr;  // zeroed memory, committed as it is touched; never freed (the game makes few heaps)
};
SRWLOCK g_heapLock = SRWLOCK_INIT;
std::vector<Heap> g_heaps;
std::atomic<uint32_t> g_heapGen{1};

// The heap holding a handle (the CPU's or the GPU's). Each thread remembers the last two it used of each.
const Heap* HeapOf(uint64_t handle, bool gpu) {
    struct Last {
        uint32_t gen = 0;
        Heap heap;
    };
    static thread_local Last last[2][2];
    static thread_local unsigned turn[2];
    const int side = gpu ? 1 : 0;
    const uint32_t gen = g_heapGen.load(std::memory_order_acquire);
    for (Last& l : last[side]) {
        const uint64_t base = gpu ? l.heap.gpu : l.heap.cpu;
        if (l.gen == gen && base && handle - base < l.heap.bytes) return &l.heap;
    }
    Shared lock(&g_heapLock);
    for (const Heap& h : g_heaps) {
        const uint64_t base = gpu ? h.gpu : h.cpu;
        if (!base || handle - base >= h.bytes) continue;
        Last& l = last[side][turn[side]++ & 1];
        l.gen = gen;
        l.heap = h;
        return &l.heap;
    }
    return nullptr;
}

void SetDesc(uint64_t cpu, uint64_t va, uint64_t size, uint32_t stride, uint8_t kind) {
    const Heap* h = HeapOf(cpu, false);
    if (!h) return;
    Desc& d = h->d[(cpu - h->cpu) / h->inc];
    const uint64_t s = size > 0xFFFFFFFFull ? 0xFFFFFFFFull : size;
    d.va.store(va, std::memory_order_relaxed);
    d.meta.store(s << 32 | static_cast<uint64_t>(stride & 0xFFFF) << 16 | kind, std::memory_order_relaxed);
}

DescView TableDesc(uint64_t table, uint32_t index) {
    DescView v;
    const Heap* h = HeapOf(table, true);
    if (!h) return v;
    const uint64_t at = (table - h->gpu) + static_cast<uint64_t>(index) * h->inc;
    if (at >= h->bytes) return v;
    const Desc& d = h->d[at / h->inc];
    v.va = d.va.load(std::memory_order_relaxed);
    const uint64_t m = d.meta.load(std::memory_order_relaxed);
    v.size = static_cast<uint32_t>(m >> 32);
    v.stride = static_cast<uint32_t>(m >> 16 & 0xFFFF);
    v.kind = static_cast<uint8_t>(m & 0xFF);
    return v;
}

// ---- What a list has bound --------------------------------------------------------------------------------------

struct RootArg {
    uint64_t va = 0;  // a buffer's address, or a table's GPU handle
    uint8_t kind = kNone;
};
struct Ref {
    uint64_t va = 0;  // the palette's address as bound
    uint16_t palette = 0;
    uint8_t pass = 0;
};
struct ListState {
    uint32_t epoch = 0;
    uint64_t ib = 0, pso = 0;
    Pass pass = Pass::Unknown;
    RootArg gfx[kRoots], cmp[kRoots];
    std::vector<Ref> refs;
    void Unbind() {
        ib = 0;
        pass = Pass::Unknown;
        std::fill(std::begin(gfx), std::end(gfx), RootArg{});
        std::fill(std::begin(cmp), std::end(cmp), RootArg{});
        refs.clear();
    }
};

SRWLOCK g_listLock = SRWLOCK_INIT;
std::unordered_map<void*, ListState*> g_lists;  // never freed: the game makes few lists

ListState* FindList(void* list) {
    Shared lock(&g_listLock);
    const auto it = g_lists.find(list);
    return it != g_lists.end() ? it->second : nullptr;
}
// A list is recorded by one thread at a time, so its state needs no lock; the hot path is one compare.
ListState* StateOf(void* list) {
    static thread_local void* t_list = nullptr;
    static thread_local ListState* t_state = nullptr;
    if (list == t_list) return t_state;
    ListState* s = FindList(list);
    if (!s) {
        Exclusive lock(&g_listLock);
        ListState*& slot = g_lists[list];
        if (!slot) slot = new ListState;
        s = slot;
    }
    t_list = list;
    t_state = s;
    return s;
}

// ---- The palettes known, for the detours -----------------------------------------------------------------------------

struct Known {
    Learned l;
    Part part;
    int anchor = -1;  // AnchorEntry
    bool arms = false, head = false;
};
std::atomic<const Known*> g_palettes[kMostPalettes];  // replaced ones are kept (few, and a list may still name them)
std::atomic<uint32_t> g_metAt[kMostPalettes];         // the Present at which the writer last met it as the AC's

struct Bind {
    uint8_t kind = kNone;  // kCbv, kSrv: a root argument; kTable: a descriptor in a table
    uint8_t root = 0, desc = 0;
    bool needed = false;   // the palette has arm bones, or is the head's
    uint32_t off = 0;
    uint16_t palette = 0;
};
struct Site {
    uint64_t id = 0;
    int n = 0;
    Bind bind[4];
    bool head = false;  // every palette of the draw is the head's
};
struct SiteTable {
    std::vector<Site> slot;  // a power of two, open addressing
    const Site* Find(uint64_t id) const {
        const size_t mask = slot.size() - 1;
        for (size_t at = static_cast<size_t>(id) & mask, k = 0; k <= mask; ++k, at = (at + 1) & mask) {
            if (slot[at].id == id) return &slot[at];
            if (!slot[at].id) return nullptr;
        }
        return nullptr;
    }
};
std::atomic<const SiteTable*> g_sites{nullptr};
// GPU-only buffers a palette was seen in: a copy into one of them carries the palette (its source is then written).
struct GpuHome {
    std::atomic<uint64_t> va{0};
    std::atomic<uint32_t> palette{0};
};
constexpr int kGpuHomes = 64;
GpuHome g_gpuHomes[kGpuHomes];
std::atomic<int> g_gpuHomeN{0};

// ---- The counts (the log, once a second) -------------------------------------------------------------------------------

enum Tally : int {
    kDrawsSeen, kKeysFull,
    kRefs, kDrawsLeftOut,
    kWritten, kEntries, kAlready, kStale, kNoPose, kNoArms, kDoubt, kNotUpload, kLate, kSharedHead, kRestored, kFault, kRough, kOther,
    kPose0, kPose1, kPose2, kPose3,
    kArmFrames, kLeftFrames, kSameFrame, kNewest, kAgeUs, kAges,
    kHeadView, kHeadShadow, kHeadBoth,
    kSnaps, kSnapLooks, kSnapHalf, kSnapTorn, kSnapFail, kSolves, kSolveNone, kHandMs,
    kLooks, kBuffers, kBytes, kRuns, kNear, kGpuOnly, kViaCopy,
    kTallies
};
std::atomic<uint64_t> g_tally[kTallies];
void Add(Tally c, uint64_t n = 1) { g_tally[c].fetch_add(n, std::memory_order_relaxed); }
std::atomic<uint64_t> g_submitTicks{0}, g_submitMost{0}, g_ageMost{0};

// ---- The pose --------------------------------------------------------------------------------------------------------------

// The skeleton as the finder needs it; a new one starts everything again.
struct Skel {
    uint64_t player = 0, address = 0;
    std::string name;
    int n = 0;
    std::vector<std::string> bones;
    std::vector<int16_t> parents;
    std::vector<Xf> refInv;
    BoneGroups groups;
    std::vector<uint8_t> line;  // the hands and the head down to the root (WholePose)
    int raise = -1;             // R_UpperArm (the test pose)
};
struct Shot {
    std::shared_ptr<const Pose> pose;
    std::shared_ptr<const Moves> test;  // `arms test`: the fixed pose made of it
    uint64_t kick = 0;                  // the camera write it first came after (the frame it is drawn in)
    uint64_t seen = 0;                  // ... and the last one it was still there after (another one: the AC may be still)
};
// The VRIK body's answer for one frame.
struct Arms {
    uint64_t kick = 0;  // the camera write it was solved at
    int64_t qpc = 0;    // when it was here
    int n = 0;
    uint8_t moved[vrik::kMostBones] = {};
    Qs solved[vrik::kMostBones];
};
SRWLOCK g_shotLock = SRWLOCK_INIT;
Shot g_shots[kHistory];
uint64_t g_shotCount = 0;  // how many were taken; the newest is at (n - 1) % kHistory
std::shared_ptr<const Arms> g_solves[kSolvesKept];  // newest first
std::atomic<uint32_t> g_shotStamp{0};               // raised when any of these changes
std::shared_ptr<const Skel> g_skel;
HANDLE g_kick = nullptr;
std::atomic<uint64_t> g_kickFrame{0};

// The newest shots, newest first.
int NewestShots(Shot* out, int most) {
    Shared lock(&g_shotLock);
    int n = 0;
    for (uint64_t k = 0; k < g_shotCount && k < static_cast<uint64_t>(kHistory) && n < most; ++k)
        out[n++] = g_shots[(g_shotCount - 1 - k) % kHistory];
    return n;
}
std::shared_ptr<const Skel> SkelNow() {
    Shared lock(&g_shotLock);
    return g_skel;
}

// The AC's pose object and its model array, as body/Vrik.cpp finds them (an hkaPose: the local array's hkArray, then
// the model's), every step re-read and checked.
bool PoseArray(const body::Layout& L, uint64_t* data) {
    bridge::Memory& m = bridge::Mem();
    if (!L.ok || !L.hasPose || L.rep != body::BoneRep::Qs || L.countIsEnd || L.space == body::PoseSpace::Unknown) return false;
    if (!m.HasVtable(L.player, L.playerVt)) return false;
    uint64_t owner = 0;
    if (!body::FollowPath(m, L.player, L.poseOwner, &owner)) return false;
    const uint32_t off = L.space == body::PoseSpace::Hierarchical ? L.arrayOff : L.arrayOff + 0x10;
    body::HkArray a;
    if (!m.Read(static_cast<uintptr_t>(owner + off), &a) || !bridge::PlausiblePointer(a.data) || a.size != L.skeleton.Count())
        return false;
    *data = a.data;
    return true;
}

struct Snapper {
    body::Layout layout;
    uint32_t gen = 0;
    std::shared_ptr<const Skel> skel;
    std::vector<uint8_t> bytes, again, lastBytes;
    std::vector<Qs> qs, solved;
    uint64_t count = 0;
    std::shared_ptr<const Pose> last;
    uint64_t lastKick = 0;
    // Where the AC stood lately, for its speed: the pose and the place change at different moments of a frame, so two
    // snapshots a tenth of a millisecond apart say nothing about it.
    struct Stood {
        int64_t qpc = 0;
        Xf world;
    };
    Stood stood[32];
    size_t stoodN = 0;
    int64_t lookedAt = 0;
    vrik::Solution answer;
    uint32_t answers = 0;  // the count of the last one taken
    bool haveAnswer = false;

    void RefreshLayout() {
        if (gen && acEyes::LayoutGeneration() == gen) return;
        gen = acEyes::CopyLayout(&layout);
        if (!layout.ok || !layout.hasPose) return;
        const body::Skeleton& k = layout.skeleton;
        if (skel && skel->player == layout.player && skel->address == k.address && skel->n == k.Count()) return;
        if (k.Count() < 1 || k.Count() > kBones || k.reference.size() != k.parents.size()) {
            Log("palette: the skeleton '%s' has %d bones (at most %d can be kept) or no rest pose: nothing can be matched", k.name.c_str(),
                k.Count(), kBones);
            return;
        }
        auto s = std::make_shared<Skel>();
        s->player = layout.player;
        s->address = k.address;
        s->name = k.name;
        s->n = k.Count();
        s->bones = k.bones;
        s->parents = k.parents;
        for (const Xf& x : body::RestModel(k)) s->refInv.push_back(Inverse(x));
        s->groups = GroupBones(k.bones, k.parents);
        s->line = LineToRoot(k.bones, k.parents);
        s->raise = k.Find("R_UpperArm");
        skel = s;
        last = nullptr;
        stoodN = 0;
        haveAnswer = false;
        Exclusive lock(&g_shotLock);
        g_skel = s;
        for (Shot& x : g_shots) x = Shot{};
        for (auto& x : g_solves) x = nullptr;
        g_shotCount = 0;
        g_shotStamp.fetch_add(1, std::memory_order_release);
    }

    void Speed(Pose* p) {
        if (!lookedAt || Ms(p->qpc - lookedAt) > 200) stoodN = 0;  // the first, or the first after a pause: not known
        lookedAt = p->qpc;
        p->speed = p->turn = 1e6f;
        for (size_t k = 0; k < stoodN && k < std::size(stood); ++k) {
            const Stood& o = stood[(stoodN - 1 - k) % std::size(stood)];
            const double ms = Ms(p->qpc - o.qpc);
            if (ms < 10.0) continue;
            p->speed = static_cast<float>(Apart(p->world, o.world) * 1000.0 / ms);
            p->turn = static_cast<float>(DegOfF2(AxesF2(p->world, o.world)) * 1000.0 / ms);
            break;
        }
        if (!stoodN || Ms(p->qpc - stood[(stoodN - 1) % std::size(stood)].qpc) >= 2.0) stood[stoodN++ % std::size(stood)] = {p->qpc, p->world};
    }

    enum class Got : uint8_t { No, Half, Same, New };
    // One look at the pose. Kept when it is a whole one (the game blends in place), read twice alike, and not the last
    // one again. The camera's watcher can call several times a frame, and the pose is looked at many times after each:
    // what has not changed is no new snapshot, so the ones kept always reach back whole frames.
    Got Look(uint64_t kick) {
        Add(kSnapLooks);
        RefreshLayout();
        const int n = layout.skeleton.Count();
        uint64_t data = 0;
        if (!skel || n != skel->n || !PoseArray(layout, &data)) return Got::No;
        bridge::Memory& m = bridge::Mem();
        bytes.resize(static_cast<size_t>(n) * body::kQsSize);
        again.resize(bytes.size());
        if (!m.ReadBytes(static_cast<uintptr_t>(data), bytes.data(), bytes.size())) return Got::No;
        const bool sameBytes = last && bytes == lastBytes;
        if (!sameBytes) {
            qs.resize(static_cast<size_t>(n));
            for (int i = 0; i < n; ++i) qs[i] = body::LoadQs(bytes.data() + static_cast<size_t>(i) * body::kQsSize);
            if (!WholePose(qs.data(), n, skel->line)) return Got::Half;
            if (!m.ReadBytes(static_cast<uintptr_t>(data), again.data(), again.size())) return Got::No;
            if (again != bytes) {
                Add(kSnapTorn);
                return Got::Half;
            }
        }
        const auto& t = bridge::Table();
        acplace::RigRead rig;
        if (acplace::ReadRig(m, t.Get(bridge::Addr::WorldChrMan), t.Get(bridge::Addr::WorldChrManVtable),
                             t.Get(bridge::Addr::PlayerInsVtable), 0, &rig) != acplace::RigFail::None ||
            !rig.chrIsPlayer || !rig.place.hasRot)
            return Got::No;
        Qs w;
        w.q = {rig.place.rot[0], rig.place.rot[1], rig.place.rot[2], rig.place.rot[3]};
        w.t = rig.place.raw;  // +0x60: the model's origin, the feet
        const Xf world = body::FromQs(w);
        const int64_t now = Qpc();
        const bool repeat = sameBytes && Close(world, last->world, 1e-10f, 1e-6f);
        if (repeat && kick != lastKick) {
            lastKick = kick;
            Exclusive lock(&g_shotLock);
            if (g_shotCount) g_shots[(g_shotCount - 1) % kHistory].seen = kick;
            g_shotStamp.fetch_add(1, std::memory_order_release);
        }
        if (repeat && Ms(now - last->qpc) < 4.0) return Got::Same;
        auto p = std::make_shared<Pose>();
        p->n = n;
        p->qpc = now;
        p->world = world;
        if (sameBytes) std::copy(last->model, last->model + n, p->model);
        else
            for (int i = 0; i < n; ++i) {
                if (!body::PlausibleQs(qs[i])) return Got::Half;
                p->model[i] = body::FromQs(qs[i]);
            }
        camwrite::CameraCandidate cam;
        if (camwrite::CameraCandidates(&cam, 1) == 1) {
            p->hasCam = true;
            p->cam = {cam.world[12], cam.world[13], cam.world[14]};
        }
        Speed(p.get());
        p->frame = ++count;
        last = p;
        lastBytes = bytes;
        std::shared_ptr<const Moves> test;
        if (g_arms.load(std::memory_order_relaxed) && g_testPose.load(std::memory_order_relaxed)) test = TestPose();
        Exclusive lock(&g_shotLock);
        if (repeat && g_shotCount) {
            // Standing still, or paused: the newest one again.
            Shot& x = g_shots[(g_shotCount - 1) % kHistory];
            x.pose = last;
            x.test = test;
        } else {
            g_shots[g_shotCount % kHistory] = Shot{last, test, kick, kick};
            ++g_shotCount;
            lastKick = kick;
        }
        g_shotStamp.fetch_add(1, std::memory_order_release);
        return Got::New;
    }

    // `arms test`: the right arm raised, from the pose just read.
    std::shared_ptr<const Moves> TestPose() {
        if (skel->raise < 0) return nullptr;
        qs.resize(static_cast<size_t>(skel->n));
        for (int i = 0; i < skel->n; ++i) qs[i] = body::LoadQs(lastBytes.data() + static_cast<size_t>(i) * body::kQsSize);
        solved = qs;
        vrik::TurnSubtree(&solved, skel->parents, skel->raise, vrik::AxisAngle(V3{0, 0, 1}, 60.0f * vrik::kRad), true);
        auto moves = std::make_shared<Moves>();
        MakeMoves(qs.data(), solved.data(), skel->n, moves.get());
        Add(kSolves);
        return moves->ok ? moves : nullptr;
    }

    // The VRIK body's newest answer, when it is one we have not taken.
    void TakeAnswer() {
        const ArmSource source = g_armSource.load(std::memory_order_acquire);
        if (!source || !skel) return;
        if (!source(&answer) || answer.bones != skel->n || answer.bones > vrik::kMostBones) {
            if (haveAnswer) DropAnswers();
            haveAnswer = false;
            return;
        }
        if (haveAnswer && answer.count == answers) return;
        haveAnswer = true;
        answers = answer.count;
        auto a = std::make_shared<Arms>();
        a->kick = answer.frame;
        a->qpc = Qpc();
        a->n = answer.bones;
        for (int b = 0; b < a->n; ++b) {
            a->moved[b] = answer.moved[b] & vrik::kMovedModel;
            a->solved[b] = answer.solved[b];
        }
        Add(kSolves);
        stereo::HandsSnapshot hands;
        if (xrinput::NewestHands(&hands)) {
            const uint64_t old = GetTickCount64() - hands.tickMs;
            Add(kHandMs, old < 1000 ? old : 1000);
        }
        Exclusive lock(&g_shotLock);
        if (!g_solves[0] || g_solves[0]->kick != a->kick)  // solved again for the same frame: in the first one's place
            for (int k = kSolvesKept - 1; k > 0; --k) g_solves[k] = g_solves[k - 1];
        g_solves[0] = a;
        g_shotStamp.fetch_add(1, std::memory_order_release);
    }
    static void DropAnswers() {
        Exclusive lock(&g_shotLock);
        for (auto& x : g_solves) x = nullptr;
        g_shotStamp.fetch_add(1, std::memory_order_release);
    }
};

// Woken by each camera write; then, for about a frame, a look every 0.3 ms: the game finishes the pose after the camera.
DWORD WINAPI SnapThread(LPVOID) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    static Snapper s;
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    int64_t kicked = 0;
    uint64_t kick = 0;
    bool watching = false;
    const exiting::ThreadScope scope("palette poses");
    while (!exiting::Leaving()) {
        DWORD got;
        if (!watching) {
            got = WaitForSingleObject(g_kick, 100);
        } else if (timer) {
            LARGE_INTEGER due;
            due.QuadPart = -kLookEvery;
            SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
            const HANDLE both[2] = {g_kick, timer};
            got = WaitForMultipleObjects(2, both, FALSE, 50);
        } else {
            got = WaitForSingleObject(g_kick, 1);
        }
        const bool arms = g_arms.load(std::memory_order_relaxed) && !g_testPose.load(std::memory_order_relaxed);
        if (s.haveAnswer && !arms) {
            s.haveAnswer = false;
            Snapper::DropAnswers();
        }
        if (!g_listen.load(std::memory_order_acquire) || !camwrite::AcEyesOn()) {
            watching = false;
            continue;
        }
        if (got == WAIT_OBJECT_0) {
            kicked = Qpc();
            kick = g_kickFrame.load(std::memory_order_acquire);
            watching = true;
        }
        if (!watching) continue;
        switch (s.Look(kick)) {
            case Snapper::Got::No: Add(kSnapFail); break;
            case Snapper::Got::Half: Add(kSnapHalf); break;
            case Snapper::Got::New: Add(kSnaps); break;
            case Snapper::Got::Same: break;
        }
        if (arms) s.TakeAnswer();
        if (Ms(Qpc() - kicked) > kLookMs) {
            watching = false;
            if (arms && !s.haveAnswer) Add(kSolveNone);
        }
    }
    return 0;
}

// ---- Upload memory (guarded) -------------------------------------------------------------------------------------------

// Write-combined on the CPU's side: streaming loads read it many times faster (NsReplay.cpp's way).
bool StreamRead(void* dst, const uint8_t* src, size_t n) {
    __try {
        if ((reinterpret_cast<uintptr_t>(src) & 15) || (reinterpret_cast<uintptr_t>(dst) & 15) || (n & 15)) {
            std::memcpy(dst, src, n);
        } else {
            auto* d = static_cast<__m128i*>(dst);
            auto* s = reinterpret_cast<__m128i*>(const_cast<uint8_t*>(src));
            for (size_t i = 0; i < n / 16; ++i) d[i] = _mm_stream_load_si128(s + i);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}
bool TryWrite(uint8_t* dst, const void* src, size_t n) {
    __try {
        std::memcpy(dst, src, n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

// ---- The write (the submitting threads) --------------------------------------------------------------------------------

SRWLOCK g_writeLock = SRWLOCK_INIT;  // the ledger, the frame's snapshots, the found turn, the head's sharing
Ledger g_ledger;
Shot g_latched[kTry];
int g_latchedN = 0;
uint32_t g_latchedStamp = 0;
// The frame's arms: chosen at its first palette, the same for every later one (the passes, both eyes).
uint32_t g_frameAt = 0;                    // the Present count they are for
bool g_frameChosen = false;
std::shared_ptr<const Arms> g_frameArms;   // null: none are solved, the game's own arms are drawn
bool g_frameWrote = false, g_frameLeft = false;
// The snapshot the frame is drawn from, as a palette of three or more bones shows it. One of one or two (a weapon in
// the hand) fits any snapshot: it takes the frame's; before that is known, the one as far behind the newest as last time.
std::shared_ptr<const Pose> g_framePose;
uint64_t g_frameKick = 0;  // the newest camera write at the frame's first palette
uint64_t g_lag = 0;        // how many camera writes back the drawn one is, from the last frame that showed it
bool g_frameSure = false;  // this one shows it: the AC moved enough to tell its snapshots apart
struct FromPose {                          // ... as the change from each pose its palettes were made from
    std::shared_ptr<const Pose> pose;
    std::unique_ptr<Moves> moves;
};
FromPose g_frameMoves[3];
int g_frameMovesN = 0;
uint32_t g_doubtAt[kMostPalettes] = {};    // the Present at which a palette's bones were last found not told apart
Xf g_foundTurn;                             // Space::Found's
uint32_t g_lastBoth = 0, g_headSince = 0;  // Presents: a head palette used by a shadow and a view pass; the first seen

// The head palettes of the frame being recorded, and the passes that use each.
SRWLOCK g_headLock = SRWLOCK_INIT;
struct HeadVa {
    uint64_t va = 0;
    uint8_t passes = 0;  // 1 view, 2 shadow
};
std::vector<HeadVa> g_headVas;

void NoteHead(uint64_t va, Pass pass) {
    const uint8_t bit = pass == Pass::View ? 1 : pass == Pass::Shadow ? 2 : 0;
    if (!bit) return;
    Exclusive lock(&g_headLock);
    for (HeadVa& h : g_headVas) {
        if (h.va != va) continue;
        h.passes |= bit;
        return;
    }
    if (g_headVas.size() < 256) g_headVas.push_back({va, bit});
}

// The last copies: what a buffer in the GPU's own memory was filled from.
struct Copied {
    uint64_t dst = 0, src = 0, bytes = 0;
};
SRWLOCK g_copyLock = SRWLOCK_INIT;
constexpr size_t kCopies = 1024;
Copied g_copies[kCopies];
size_t g_copyNext = 0;

void NoteCopy(uint64_t dst, uint64_t src, uint64_t bytes) {
    Exclusive lock(&g_copyLock);
    g_copies[g_copyNext++ % kCopies] = {dst, src, bytes};
}
// The source of the newest copy that covers `va`. 0: none seen.
uint64_t CopySource(uint64_t va) {
    Shared lock(&g_copyLock);
    for (size_t k = 0; k < kCopies && k < g_copyNext; ++k) {
        const Copied& c = g_copies[(g_copyNext - 1 - k) % kCopies];
        if (va >= c.dst && va - c.dst < c.bytes) return c.src + (va - c.dst);
    }
    return 0;
}

// g_writeLock held: one writer.
void RememberGpuHome(uint64_t va, uint32_t palette) {
    const int n = g_gpuHomeN.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i)
        if (g_gpuHomes[i].va.load(std::memory_order_relaxed) == va) {
            g_gpuHomes[i].palette.store(palette, std::memory_order_relaxed);
            return;
        }
    if (n >= kGpuHomes) return;
    g_gpuHomes[n].palette.store(palette, std::memory_order_relaxed);
    g_gpuHomes[n].va.store(va, std::memory_order_relaxed);
    g_gpuHomeN.store(n + 1, std::memory_order_release);
}

// The game's bytes back where ours still are. g_writeLock held; `w` is dropped.
void PutBack(uint8_t* base, uint32_t stride, const Written& w) {
    const size_t bytes = w.floats * 4;
    for (size_t k = 0; k < w.entry.size(); ++k)
        if (TryWrite(base + static_cast<size_t>(w.entry[k]) * stride, w.game.data() + k * w.floats, bytes)) Add(kRestored);
    g_ledger.Drop(w.va);
}

// A new frame, or new snapshots within it. g_writeLock held.
void Latch(uint32_t present) {
    if (g_frameAt != present) {
        if (g_frameWrote) Add(kArmFrames);
        if (g_frameLeft) Add(kLeftFrames);
        g_frameAt = present;
        g_frameChosen = g_frameWrote = g_frameLeft = false;
        g_frameArms = nullptr;
        g_framePose = nullptr;
        g_frameSure = false;
        g_frameKick = g_kickFrame.load(std::memory_order_acquire);
        for (int k = 0; k < g_frameMovesN; ++k) g_frameMoves[k].pose = nullptr;
        g_frameMovesN = 0;
    }
    const uint32_t stamp = g_shotStamp.load(std::memory_order_acquire);
    if (g_latchedN && g_latchedStamp == stamp) return;
    g_latchedStamp = stamp;
    g_latchedN = NewestShots(g_latched, kTry);
    while (g_latchedN > 0 && !g_latched[g_latchedN - 1].pose) --g_latchedN;
}

// The snapshot a palette was made from: the index of `fits`, or -1. g_writeLock held.
int ChoosePose(const Learned& l, const Fit* fits) {
    const int best = PickPose(fits, g_latchedN);
    if (best < 0) return best;
    if (l.nTests >= 3) {
        if (!g_framePose && fits[best].Exact()) {
            g_framePose = g_latched[best].pose;
            const Shot& x = g_latched[best];
            g_frameSure = x.seen == x.kick && x.kick <= g_frameKick && g_frameKick - x.kick < 4;
            for (int k = 0; k < g_latchedN; ++k)  // the drawn one fits to the floats' last digits
                g_frameSure &= k == best || !fits[k].ok || fits[k].Score() > std::max(0.004f, 4 * fits[best].Score());
            if (g_frameSure) g_lag = g_frameKick - x.kick;
        }
        return best;
    }
    for (int k = 0; g_framePose && k < g_latchedN; ++k)
        if (g_latched[k].pose == g_framePose && (fits[k].ok || fits[k].rough)) return k;
    for (int k = 0; k < g_latchedN; ++k)
        if (g_latched[k].kick + g_lag == g_frameKick && fits[k].ok) return k;
    return best;
}

// The arms for a palette made from the snapshot `k`. g_writeLock held.
const Moves* ArmsFor(int k) {
    const Shot& shot = g_latched[k];
    if (g_testPose.load(std::memory_order_relaxed)) return shot.test.get();
    if (!g_frameChosen) {
        // The answer solved at the camera write this frame is drawn with; when there is none, the newest. A slow or still
        // AC does not tell which write that is: as many back as when it last did.
        g_frameChosen = true;
        const uint64_t drawn = g_frameSure && shot.pose == g_framePose ? shot.kick : g_frameKick - g_lag;
        {
            Shared lock(&g_shotLock);
            for (const auto& a : g_solves)
                if (a && a->kick == drawn && !g_frameArms) g_frameArms = a;
            const bool same = g_frameArms != nullptr;
            if (!same) g_frameArms = g_solves[0];
            if (g_frameArms) Add(same ? kSameFrame : kNewest);
        }
        if (g_frameArms) {
            const auto us = static_cast<uint64_t>(std::max(0.0, Ms(Qpc() - g_frameArms->qpc)) * 1000.0);
            Add(kAgeUs, us);
            Add(kAges);
            if (us > g_ageMost.load(std::memory_order_relaxed)) g_ageMost.store(us, std::memory_order_relaxed);
        }
    }
    if (!g_frameArms) return nullptr;
    for (int i = 0; i < g_frameMovesN; ++i)
        if (g_frameMoves[i].pose == shot.pose) return g_frameMoves[i].moves->ok ? g_frameMoves[i].moves.get() : nullptr;
    FromPose& f = g_frameMoves[g_frameMovesN < static_cast<int>(std::size(g_frameMoves)) ? g_frameMovesN++ : g_frameMovesN - 1];
    if (!f.moves) f.moves = std::make_unique<Moves>();
    f.pose = shot.pose;
    MovesTo(*shot.pose, g_frameArms->solved, g_frameArms->moved, g_frameArms->n, f.moves.get());
    return f.moves->ok ? f.moves.get() : nullptr;
}

// One palette of a list about to be submitted. g_writeLock held.
void WriteOne(const Ref& ref, uint32_t present, bool writing) {
    const Known* known = g_palettes[ref.palette].load(std::memory_order_acquire);
    if (!known) return;
    const Learned& l = known->l;
    const uint64_t va = ref.va;
    const bool wantArms = known->arms && g_arms.load(std::memory_order_relaxed);
    const bool wantHead = known->head && g_hide.load(std::memory_order_relaxed) && !g_hideDraws.load(std::memory_order_relaxed);
    if (!wantArms && !wantHead) {
        if (!g_ledger.Find(va)) return;
        writing = false;  // written before the words changed: the game's bytes back
    }
    uint8_t* cpu = nullptr;
    size_t avail = 0;
    if (!nsprobe::UploadCpu(va, &cpu, &avail) || !cpu) {
        // In the GPU's own memory: the copy that fills it is the place to write. From the next frame on the copy
        // itself names the palette (OnEvent, kPalCopyBuffer), on the list that copies, before that is submitted.
        RememberGpuHome(va, ref.palette);
        const uint64_t src = CopySource(va);
        const Written* done = src ? g_ledger.Find(src) : nullptr;
        Add(done && done->present == present ? kAlready : src ? kLate : kNotUpload);
        return;
    }
    const size_t floats = FloatsOf(l.layout), bytes = floats * 4;
    if (l.count < 1 || static_cast<size_t>(l.count - 1) * l.stride + bytes > avail) {
        Add(kFault);
        return;
    }
    Written* before = g_ledger.Find(va);
    if (writing && before && before->present == present) {
        Add(kAlready);  // written for an earlier list of this frame: every list of it sees the same bones
        return;
    }
    // Whether what is there is still what we wrote in an earlier frame (the game did not build it again).
    alignas(16) float m[16];
    auto at = [&](int entry) { return cpu + static_cast<size_t>(entry) * l.stride; };
    bool ours = before && !before->entry.empty() && before->floats == floats;
    for (size_t k = 0; ours && k < before->entry.size(); ++k)
        ours = before->entry[k] < l.count && StreamRead(m, at(before->entry[k]), bytes) &&
               std::memcmp(m, before->ours.data() + k * floats, bytes) == 0;
    if (!writing) {
        if (ours) PutBack(cpu, l.stride, *before);
        else if (before) g_ledger.Drop(va);
        return;
    }
    // The entries' floats as the game made them: read once each, or from the ledger where ours are.
    static std::vector<float> game;
    static std::vector<uint8_t> have;
    game.assign(static_cast<size_t>(l.count) * floats, 0.0f);
    have.assign(static_cast<size_t>(l.count), 0);
    if (ours) {
        Add(kStale);
        for (size_t k = 0; k < before->entry.size(); ++k) {
            std::memcpy(game.data() + static_cast<size_t>(before->entry[k]) * floats, before->game.data() + k * floats, bytes);
            have[before->entry[k]] = 1;
        }
    }
    bool fault = false;
    auto entry = [&](int i) -> const float* {
        float* f = game.data() + static_cast<size_t>(i) * floats;
        if (!have[i]) {
            fault |= !StreamRead(m, at(i), bytes);
            std::memcpy(f, m, bytes);
            have[i] = 1;
        }
        return f;
    };

    // Which snapshot it was made from, and where the AC stands in it.
    Xf test[4];
    for (int k = 0; k < l.nTests; ++k) test[k] = Unpack(entry(l.tests[k]), l.layout);
    if (fault) {
        Add(kFault);
        return;
    }
    Fit fits[kTry];
    for (int k = 0; k < g_latchedN; ++k) fits[k] = FitSpace(l, test, *g_latched[k].pose, g_foundTurn);
    const int k = ChoosePose(l, fits);
    if (k < 0) {
        // Another AC with the same part (the same mesh, so the same draw) stands elsewhere: it keeps its arms.
        bool here = !g_latchedN;
        for (int i = 0; i < g_latchedN; ++i) here |= fits[i].offV <= kFitPlace;
        Add(here ? kNoPose : kOther);
        if (wantArms && here) g_frameLeft = true;
        if (ours) PutBack(cpu, l.stride, *before);
        return;
    }
    Add(static_cast<Tally>(kPose0 + std::min(k, 3)));
    g_metAt[ref.palette].store(present, std::memory_order_relaxed);
    Xf v = fits[k].v;
    if (!fits[k].ok) {
        // No snapshot is the drawn frame's: where the AC is comes from the entry nearest its root.
        Add(kRough);
        if (known->anchor >= 0) {
            const Xf at = Mul(l.ib[known->anchor], g_latched[k].pose->model[l.bone[known->anchor]]);
            const Xf root = Mul(Inverse(at), Unpack(entry(known->anchor), l.layout));
            if (!fault && RigidAxes(root)) v = root;
        }
    }

    bool head = wantHead && ref.pass == static_cast<uint8_t>(Pass::View);
    if (head && !g_hideShadows.load(std::memory_order_relaxed)) {
        // Only while the shadow passes have a palette of their own (watched for 30 frames first).
        if (!g_headSince || present - g_headSince < 30) {
            head = false;
        } else if (g_lastBoth && present - g_lastBoth < 120) {
            Add(kSharedHead);
            head = false;
        }
    }
    const Moves* moves = nullptr;
    if (wantArms) {
        moves = ArmsFor(k);
        if (!moves || moves->moved == 0) Add(kNoArms);
    }
    const bool move = moves && moves->moved > 0;
    if (!move && !head) {
        if (ours) PutBack(cpu, l.stride, *before);  // nothing to pose this time: the game's own bones again
        return;
    }

    // All the new entries first, then the writes: an entry that cannot be written leaves the palette whole.
    static std::vector<std::pair<int, Xf>> out, change;
    out.clear();
    change.clear();
    if (head) {
        const Pose& p = *g_latched[k].pose;
        const std::shared_ptr<const Skel> skel = SkelNow();
        if (!skel || skel->groups.neck < 0 || skel->groups.neck >= p.n) return;
        const Xf flat = CollapseEntry(v, p.model[skel->groups.neck].t);
        for (int i = 0; i < l.count; ++i) {
            entry(i);
            out.push_back({i, flat});
        }
    } else {
        // An entry that could be either of two bones the pose moves differently (the movement has not told them
        // apart yet), or that nothing is known of, would tear the mesh: the whole palette stays the game's until then.
        // The limits are wide and the doubt lasts half a second at least: a finger some degrees off is not seen, a
        // palette that changes its mind from frame to frame is a flicker.
        uint32_t& doubted = g_doubtAt[ref.palette];
        bool doubt = doubted != 0 && present - doubted < 60;
        for (int i = 0; i < l.count && !doubt; ++i) {
            doubt = l.bone[i] < 0 || l.bone[i] >= moves->n || (l.set[i].Count() > 1 && !SameMove(l.set[i], l.bone[i], *moves, 15.0f, 0.3f));
            if (doubt) doubted = present;
        }
        if (doubt) {
            Add(kDoubt);
            if (ours) PutBack(cpu, l.stride, *before);
            return;
        }
        const bool exact = fits[k].Exact();
        for (int i = 0; i < l.count; ++i) {
            const int b = l.bone[i];
            if (!moves->on[b]) continue;
            const float* from = entry(i);  // read in any case: the ledger keeps the game's bytes
            if (l.how[i] != How::Loose && !exact) {
                out.push_back({i, PlaceEntry(l.ib[i], moves->to[b], v)});
                continue;
            }
            // From the drawn frame's own pose the change alone gives the same place, and forgives an entry taken for the
            // bone next to its own; one with a movement of its own keeps that.
            const auto known2 = std::find_if(change.begin(), change.end(), [b](const auto& c) { return c.first == b; });
            Xf d;
            if (known2 != change.end()) {
                d = known2->second;
            } else {
                d = Mul(Mul(Inverse(v), moves->d[b]), v);
                change.push_back({b, d});
            }
            out.push_back({i, Mul(Unpack(from, l.layout), d)});
        }
    }
    for (const auto& o : out) fault |= !Writable(o.second);
    if (fault || out.empty()) {
        if (fault) Add(kFault);
        return;
    }
    Written* w = g_ledger.Take(va, present, ref.palette, floats);  // `before` is this record, emptied: not used again
    for (const auto& o : out) {
        const float* from = game.data() + static_cast<size_t>(o.first) * floats;
        std::memcpy(m, from, bytes);
        Pack(o.second, l.layout, m);
        if (!TryWrite(at(o.first), m, bytes)) {
            Add(kFault);
            break;
        }
        Ledger::Add(w, o.first, from, m);
    }
    if (move) g_frameWrote = true;
    Add(kWritten);
    Add(kEntries, out.size());
}

// ---- The detours' side --------------------------------------------------------------------------------------------------------

struct DrawRec {
    uint64_t id = 0, ib = 0;
    uint32_t a = 0, b = 0, c = 0;
    uint8_t kind = 0;  // 0 indexed, 1 not indexed, 2 dispatch
    Pass pass = Pass::Unknown;
    RootArg args[kRoots];
};
SRWLOCK g_recLock = SRWLOCK_INIT;
std::vector<DrawRec> g_recs, g_job;
std::atomic<bool> g_jobBusy{false};
HANDLE g_jobEvent = nullptr;

// When each draw wants its next look (a Present count), lock-free.
struct LookTable {
    static constexpr size_t kSize = 16384;
    std::atomic<uint64_t> id[kSize];
    std::atomic<uint32_t> due[kSize];
    std::atomic<uint32_t> used{0};
    int Find(uint64_t key) {
        size_t at = static_cast<size_t>(key) & (kSize - 1);
        for (int k = 0; k < 24; ++k, at = (at + 1) & (kSize - 1)) {
            uint64_t have = id[at].load(std::memory_order_acquire);
            if (have == key) return static_cast<int>(at);
            if (have) continue;
            if (id[at].compare_exchange_strong(have, key, std::memory_order_acq_rel)) {
                used.fetch_add(1, std::memory_order_relaxed);
                return static_cast<int>(at);
            }
            if (have == key) return static_cast<int>(at);
        }
        return -1;
    }
    void Clear() {
        for (auto& x : id) x.store(0, std::memory_order_relaxed);
        for (auto& x : due) x.store(0, std::memory_order_relaxed);
        used.store(0, std::memory_order_relaxed);
    }
};
LookTable g_due;
void SetDue(uint64_t id, uint32_t inPresents) {
    const int at = g_due.Find(id);
    if (at >= 0) g_due.due[at].store(g_present.load(std::memory_order_relaxed) + inPresents, std::memory_order_relaxed);
}

void Offer(const ListState* s, uint64_t id, int kind, uint32_t a, uint32_t b, uint32_t c) {
    Add(kDrawsSeen);
    if (g_credit.load(std::memory_order_relaxed) <= 0) return;
    const int at = g_due.Find(id);
    if (at < 0) {
        Add(kKeysFull);
        return;
    }
    const uint32_t now = g_present.load(std::memory_order_relaxed), due = g_due.due[at].load(std::memory_order_relaxed);
    if (due && static_cast<int32_t>(now - due) < 0) return;
    if (g_credit.fetch_sub(1, std::memory_order_relaxed) <= 0) return;
    g_due.due[at].store(now + 20, std::memory_order_relaxed);  // the finder sets the real one
    DrawRec r;
    r.id = id;
    r.ib = kind == 0 ? s->ib : s->pso;
    r.a = a, r.b = b, r.c = c;
    r.kind = static_cast<uint8_t>(kind);
    r.pass = s->pass;
    std::copy(std::begin(kind == 2 ? s->cmp : s->gfx), std::end(kind == 2 ? s->cmp : s->gfx), std::begin(r.args));
    Exclusive lock(&g_recLock);
    if (g_recs.size() < kDrawsPerFrame) g_recs.push_back(r);
}

// A draw or dispatch. True: left out (`hide head draws`).
bool OnWork(ListState* s, int kind, uint32_t a, uint32_t b, uint32_t c) {
    const uint64_t id = KeyId(kind == 0 ? s->ib : s->pso ^ (static_cast<uint64_t>(kind) << 60), a, kind == 2 ? b * 65537u + c : b);
    const SiteTable* t = g_sites.load(std::memory_order_acquire);
    if (const Site* site = t ? t->Find(id) : nullptr) {
        if (site->head && s->pass == Pass::View && g_hideDraws.load(std::memory_order_relaxed) && g_hide.load(std::memory_order_relaxed)) {
            Add(kDrawsLeftOut);
            return true;
        }
        const RootArg* args = kind == 2 ? s->cmp : s->gfx;
        for (int i = 0; i < site->n; ++i) {
            const Bind& bind = site->bind[i];
            const RootArg& arg = args[bind.root];
            if (!bind.needed || !arg.va || arg.kind != bind.kind) continue;
            const uint64_t base = bind.kind == kTable ? TableDesc(arg.va, bind.desc).va : arg.va;
            if (!base) continue;
            const Ref ref{base + bind.off, bind.palette, static_cast<uint8_t>(s->pass)};
            if (site->head) NoteHead(ref.va, s->pass);
            if (!s->refs.empty() && s->refs.back().va == ref.va && s->refs.back().pass == ref.pass) continue;
            if (s->refs.size() < 4096) s->refs.push_back(ref);
            Add(kRefs);
        }
    }
    if (g_looking.load(std::memory_order_relaxed)) Offer(s, id, kind, a, b, c);
    return false;
}

bool OnEvent(void* list, int kind, uint64_t a, uint64_t b, uint64_t c) {
    if (!g_listen.load(std::memory_order_relaxed)) return false;
    ListState* s = StateOf(list);
    const uint32_t epoch = g_epoch.load(std::memory_order_relaxed);
    if (s->epoch != epoch) {
        // Bound before we listened: unknown until the list binds it again.
        s->epoch = epoch;
        s->pso = 0;
        s->Unbind();
    }
    auto root = [&](RootArg* args, uint8_t k) {
        if (a < kRoots) args[a] = {b, k};
        if (k != kTable) NoteStart(b);
        return false;
    };
    const auto work = [&](int k) { return OnWork(s, k, static_cast<uint32_t>(a), static_cast<uint32_t>(b), static_cast<uint32_t>(c)); };
    switch (kind) {
        case listmirror::kPalReset: s->Unbind(); return false;
        case listmirror::kPalTargets: {
            uint32_t w = 0, h = 0, sw = 0, sh = 0;
            const bool known = c && nsprobe::TargetSize(c, &w, &h);
            nsreplay::ScreenSize(&sw, &sh);
            s->pass = ClassifyPass(static_cast<unsigned>(a), c != 0, known, w, h, sw, sh);
            return false;
        }
        case listmirror::kPalPipeline: s->pso = a; return false;
        case listmirror::kPalGfxRootSig: std::fill(std::begin(s->gfx), std::end(s->gfx), RootArg{}); return false;
        case listmirror::kPalCmpRootSig: std::fill(std::begin(s->cmp), std::end(s->cmp), RootArg{}); return false;
        case listmirror::kPalIndexBuffer: s->ib = a; return false;
        case listmirror::kPalGfxCbv: return root(s->gfx, kCbv);
        case listmirror::kPalGfxSrv: return root(s->gfx, kSrv);
        case listmirror::kPalGfxTable: return root(s->gfx, kTable);
        case listmirror::kPalCmpCbv: return root(s->cmp, kCbv);
        case listmirror::kPalCmpSrv: return root(s->cmp, kSrv);
        case listmirror::kPalCmpUav: return root(s->cmp, kUav);
        case listmirror::kPalCmpTable: return root(s->cmp, kTable);
        case listmirror::kPalDrawIndexed: return s->ib && work(0);
        case listmirror::kPalDraw: return work(1);
        case listmirror::kPalDispatch: work(2); return false;
        case listmirror::kPalCopyResource:
            c = reinterpret_cast<ID3D12Resource*>(c)->GetDesc().Width;
            [[fallthrough]];
        case listmirror::kPalCopyBuffer: {
            if (!a || !b || !c) return false;
            NoteCopy(a, b, c);
            NoteStart(b);
            const int n = g_gpuHomeN.load(std::memory_order_acquire);
            for (int i = 0; i < n; ++i) {
                const uint64_t home = g_gpuHomes[i].va.load(std::memory_order_relaxed);
                if (home < a || home - a >= c || s->refs.size() >= 4096) continue;
                s->refs.push_back({b + (home - a), static_cast<uint16_t>(g_gpuHomes[i].palette.load(std::memory_order_relaxed)),
                                   static_cast<uint8_t>(Pass::Unknown)});
                Add(kViaCopy);
            }
            return false;
        }
        default: return false;
    }
}

// ---- The finder ------------------------------------------------------------------------------------------------------------------

// Where in a draw's arguments a run of matrices sits.
struct Place {
    uint64_t id = 0;
    uint8_t kind = kNone, root = 0, desc = 0;
    bool compute = false;
    uint32_t off = 0;
    bool operator==(const Place& o) const {
        return id == o.id && kind == o.kind && root == o.root && desc == o.desc && compute == o.compute && off == o.off;
    }
};
struct PlaceHash {
    size_t operator()(const Place& p) const {
        const uint64_t x = static_cast<uint64_t>(p.off) << 24 | static_cast<uint64_t>(p.root) << 16 | static_cast<uint64_t>(p.desc) << 8 |
                           static_cast<uint64_t>(p.kind) << 1 | (p.compute ? 1u : 0u);
        return static_cast<size_t>(p.id ^ x * 0x9E3779B97F4A7C15ull);
    }
};

struct Found {  // one run being watched, or known
    Run run;
    Track track;
    Space decided = Space::Count;  // its space: it starts again with it at the next still moment
    int palette = -1;
    std::vector<Place> places;
    DrawRec example;
    Place examplePlace;
    uint8_t bufferKind = kNone;
    uint32_t bufferSize = 0, bufferStride = 0;
    uint32_t seenJob = 0, publishedAt = 0;
    int sure = 0, doubt = 1 << 30;
    // How its buffer behaves.
    uint64_t lastVa = 0, lastHash = 0, gpuVa = 0;
    int looks = 0, vaMoved = 0, sameBytes = 0;
    bool viaCopy = false;
};

struct GpuOnly {  // a buffer in the GPU's own memory whose filling was not seen
    uint32_t size = 0, stride = 0, draws = 0;
    Place place;
    bool dispatch = false;  // some dispatch has it as a UAV
};

struct Finder {
    std::shared_ptr<const Skel> skel;
    std::vector<std::unique_ptr<Found>> found;
    struct At {
        int index = -1;
        int bad = 0;  // looks in a row where something else was there
    };
    std::unordered_map<Place, At, PlaceHash> byPlace;
    std::unordered_map<uint64_t, GpuOnly> gpuOnly;
    std::unordered_map<uint64_t, uint64_t> uavWriter;  // a UAV's address -> the dispatch that has it
    std::unordered_map<uint64_t, uint32_t> cursor;     // a big buffer -> where its next look starts
    struct Seen {
        uint64_t va = 0, size = 0;
        Place place;
    };
    std::vector<Seen> seen;  // the last buffers looked at (a ring), for the sweep: who binds what it finds
    size_t seenNext = 0;
    Space space = Space::Count;  // the palettes' space, once one is proven
    Xf turn;
    bool haveTurn = false, dirty = false;
    int nextPalette = 0, refused = 0;
    uint32_t job = 0;
    double lastRecover = -1e9;
    int pending = -1;  // a palette to publish once its first place is known
    Learned pendingLearned;
    std::vector<__m128i> buf;

    std::shared_ptr<const Pose> poses[kTry];
    int nPoses = 0;

    // This job's: the buffers read, the addresses and tables its draws bind (where one ends, another begins).
    std::unordered_map<uint64_t, std::vector<std::pair<uint32_t, int>>> blocks;  // address -> (offset, index in `found`)
    std::vector<uint64_t> starts, tables;

    struct Sweep {
        bool on = false;
        std::vector<uint64_t> vas, sizes;
        size_t at = 0;
        uint64_t off = 0, bytes = 0;
        int runs = 0, close = 0, hits = 0, said = 0;
    } sweep;

    const char* Bone(int b) const { return skel && b >= 0 && b < skel->n ? skel->bones[b].c_str() : "-"; }

    void Forget(const char* why) {
        if (nextPalette || !found.empty()) Log("palette: everything learned is forgotten (%s)", why);
        g_epoch.fetch_add(1, std::memory_order_relaxed);  // what the lists noted names palettes that are gone
        g_sites.store(nullptr, std::memory_order_release);
        found.clear();
        byPlace.clear();
        gpuOnly.clear();
        uavWriter.clear();
        cursor.clear();
        seen.clear();
        seenNext = 0;
        space = Space::Count;
        haveTurn = dirty = false;
        nextPalette = refused = 0;
        pending = -1;
        sweep.on = false;
        g_due.Clear();
        g_gpuHomeN.store(0, std::memory_order_release);
        Hurry hurry;
        Exclusive lock(&g_writeLock);
        g_ledger.Clear();
        g_headSince = g_lastBoth = 0;
    }

    // What is in a palette we have rewritten this frame is not the game's: its own floats back, in our copy.
    void Undo(uint64_t va, const Run& run, std::vector<Xf>* e) {
        Hurry hurry;
        Exclusive lock(&g_writeLock);
        const Written* w = g_ledger.Find(va);
        if (!w || w->floats != FloatsOf(run.layout)) return;
        for (size_t k = 0; k < w->entry.size(); ++k) {
            if (w->entry[k] >= e->size()) continue;
            Xf& x = (*e)[w->entry[k]];
            if (Close(Unpack(w->ours.data() + k * w->floats, run.layout), x, 1e-8f, 1e-5f)) x = Unpack(w->game.data() + k * w->floats, run.layout);
        }
    }

    // ---- What is said of a palette ---------------------------------------------------------------------------------------

    static std::string PlaceText(const Place& p) {
        char t[96];
        if (p.kind == kTable)
            std::snprintf(t, sizeof(t), "%sroot table %u, descriptor %u, +0x%X", p.compute ? "compute " : "", static_cast<unsigned>(p.root),
                          static_cast<unsigned>(p.desc), p.off);
        else
            std::snprintf(t, sizeof(t), "%sroot %s %u, +0x%X", p.compute ? "compute " : "", DescText(p.kind), static_cast<unsigned>(p.root), p.off);
        return t;
    }
    static std::string DrawText(const DrawRec& r) {
        char t[160];
        const auto ib = static_cast<unsigned long long>(r.ib);
        if (r.kind == 2) std::snprintf(t, sizeof(t), "a dispatch %u x %u x %u (pipeline 0x%llX)", r.a, r.b, r.c, ib);
        else if (r.kind == 1)
            std::snprintf(t, sizeof(t), "a draw of %u vertices from %u (pipeline 0x%llX), %s pass", r.a, r.b, ib, drawhide::PassText(r.pass));
        else std::snprintf(t, sizeof(t), "the draw IB 0x%llX count %u first %u, %s pass", ib, r.a, r.b, drawhide::PassText(r.pass));
        return t;
    }

    void SayEntries(const Learned& l) const {
        std::string line;
        for (int i = 0; i < l.count; ++i) {
            char t[96];
            if (l.bone[i] < 0) std::snprintf(t, sizeof(t), "%d -", i);
            else if (l.set[i].Count() > 1) std::snprintf(t, sizeof(t), "%d %s (or %d more)", i, Bone(l.bone[i]), l.set[i].Count() - 1);
            else std::snprintf(t, sizeof(t), "%d %s%s", i, Bone(l.bone[i]), l.how[i] == How::Loose ? " (carried)" : "");
            line += (line.empty() ? "" : ", ") + std::string(t);
            if (line.size() > 700 || i + 1 == l.count) {
                Log("palette:   entries: %s", line.c_str());
                line.clear();
            }
        }
    }

    void Say(const Found& f, const Known& k) const {
        const Learned& l = k.l;
        char where[256];
        if (f.viaCopy)
            std::snprintf(where, sizeof(where), "in the GPU's own memory at 0x%llX, copied from upload memory 0x%llX (the source is what is written)",
                          static_cast<unsigned long long>(f.gpuVa), static_cast<unsigned long long>(f.lastVa));
        else std::snprintf(where, sizeof(where), "in upload memory at 0x%llX", static_cast<unsigned long long>(f.lastVa));
        const char* rebuilt = f.looks < 3               ? "not watched long enough to say whether it is rebuilt"
                              : f.vaMoved * 2 > f.looks ? "at a new address each time (a ring: rebuilt every frame)"
                              : f.sameBytes == 0        ? "at the same address, rebuilt every time it was looked at"
                                                        : "at the same address, not rebuilt every time";
        Log("palette: FOUND #%d, %s: %s | %s (%s, %u bytes, element %u), %s, %s | %s, every 0x%X, %d entries | %s | used by %zu draws",
            f.palette, k.part.name, DrawText(f.example).c_str(), PlaceText(f.examplePlace).c_str(), DescText(f.bufferKind), f.bufferSize,
            f.bufferStride, where, rebuilt, LayoutText(l.layout), l.stride, l.count, SpaceText(l.space), f.places.size());
        Log("palette:   #%d %s; %d entries follow a bone (%d of them could be more than one that moved alike), %d carried with the nearest, %d "
            "follow nothing; bones: %d arm (%d of them hand), %d head, %d leg, %d body | the part's own bind is %.2f m and %.1f deg from the "
            "skeleton's rest pose%s",
            f.palette, l.moving ? "is PROVEN: it followed the AC's bones while they moved" : "MATCHES standing still, four or more different bones exactly",
            l.Counted(How::Sure) + l.Counted(How::Rest), l.Tied(), l.Counted(How::Loose), l.Counted(How::None), k.part.arm, k.part.hand, k.part.head,
            k.part.leg, k.part.body, l.bindMetres, l.bindDeg, l.bindMetres < 0.05f && l.bindDeg < 1 ? " (the same)" : "");
        SayEntries(l);
    }

    // ---- For the detours ------------------------------------------------------------------------------------------------------

    void Publish(Found* f, Learned&& l) {
        if (f->palette < 0) {
            if (nextPalette >= static_cast<int>(kMostPalettes)) return;
            f->palette = nextPalette++;
        }
        auto* k = new Known;
        k->l = std::move(l);
        k->part = NamePart(k->l, skel->groups);
        k->anchor = AnchorEntry(k->l, skel->parents);
        k->head = k->part.Head();
        k->arms = k->part.arm > 0;
        g_palettes[f->palette].store(k, std::memory_order_release);  // the one before stays (a list may still name it)
        f->publishedAt = g_present.load(std::memory_order_relaxed);
        dirty = true;
        Say(*f, *k);
    }

    const Known* KnownOf(const Found& f) const {
        return f.palette >= 0 ? g_palettes[f.palette].load(std::memory_order_relaxed) : nullptr;
    }

    void RebuildSites() {
        if (!dirty) return;
        dirty = false;
        std::unordered_map<uint64_t, Site> sites;
        for (const auto& f : found) {
            const Known* k = f ? KnownOf(*f) : nullptr;
            if (!k) continue;
            for (const Place& p : f->places) {
                Site& s = sites[p.id];
                s.id = p.id;
                if (s.n >= 4) continue;
                s.head = (s.n == 0 || s.head) && k->head;
                s.bind[s.n++] = {p.kind, p.root, p.desc, k->arms || k->head, p.off, static_cast<uint16_t>(f->palette)};
            }
        }
        size_t size = 64;
        while (size < sites.size() * 2 + 2) size *= 2;
        auto* t = new SiteTable;
        t->slot.resize(size);
        for (const auto& [id, s] : sites) {
            size_t at = static_cast<size_t>(id) & (size - 1);
            while (t->slot[at].id) at = (at + 1) & (size - 1);
            t->slot[at] = s;
        }
        // The old table is kept: a recording thread may be reading it. A few KB at each new palette or draw.
        g_sites.store(t, std::memory_order_release);
    }

    void AddPlace(int index, const Place& p) {
        const auto [it, fresh] = byPlace.emplace(p, At{index, 0});
        if (!fresh) return;
        Found& f = *found[index];
        f.places.push_back(p);
        if (f.places.size() == 1) f.examplePlace = p;
        if (f.palette >= 0) dirty = true;
    }
    void DropPlace(const Place& p) {
        const auto it = byPlace.find(p);
        if (it == byPlace.end()) return;
        const int index = it->second.index;
        byPlace.erase(it);
        if (!found[index]) return;
        Found& f = *found[index];
        std::erase(f.places, p);
        if (f.palette >= 0) dirty = true;
        if (f.places.empty()) Remove(index);
        else if (f.examplePlace == p) f.examplePlace = f.places.front();
    }
    void Remove(int index) {
        for (const Place& p : found[index]->places) {
            byPlace.erase(p);
            SetDue(p.id, 1500);
        }
        if (found[index]->palette >= 0) dirty = true;
        found[index].reset();
    }
    int NewFound(const Run& run) {
        size_t i = 0;
        while (i < found.size() && found[i]) ++i;
        if (i == found.size()) {
            if (found.size() >= kMostTracks) return -1;
            found.emplace_back();
        }
        found[i] = std::make_unique<Found>();
        found[i]->run = run;
        return static_cast<int>(i);
    }

    bool Room() const {  // for one more run of one to three matrices
        int few = 0;
        for (const auto& f : found) few += f && f->palette < 0 && f->track.Entries() < 4 ? 1 : 0;
        return few < kMostSmall;
    }

    // ---- One run ------------------------------------------------------------------------------------------------------------------

    void Settle(Space s) {
        if (space != Space::Count) return;
        space = s;
        Log("palette: the AC's palettes are in %s", SpaceText(s));
        for (auto& f : found)  // what is still watched in every space starts again in this one
            if (f && f->palette < 0 && f->track.Fixed() == Space::Count) f->decided = s;
    }

    static bool AtCamera(V3 t) {
        camwrite::CameraCandidate cams[8];
        const size_t n = camwrite::CameraCandidates(cams, 8);
        for (size_t i = 0; i < n; ++i)
            if (camwrite::Len(t - V3{cams[i].world[12], cams[i].world[13], cams[i].world[14]}) < 0.05f) return true;
        return false;
    }

    // A run nobody knows yet. Returns its index, or -1 (nothing to watch; `due` sooner when it only has to wait).
    int Meet(const Run& run, const std::vector<Xf>& e, uint32_t* due) {
        const Pose& p = *poses[0];
        const int n = static_cast<int>(e.size());
        const bool quiet = Quiet(p);
        StaticMatch m;
        if (n >= 4 && quiet) m = MatchStaticAny(e, p, skel->refInv.data(), turn, haveTurn);
        if (!m.Exact(n) && !m.Turns(n)) {
            // Not one the rest pose explains: watched while the AC moves, when it could be on the AC at all. Alone or
            // in twos and threes only in the world, and not the camera's own matrices.
            if (!NearAc(e, p, n >= 4) || (n >= 4 && CountKinds(e) < 3) || (n < 4 && (AtCamera(e[0].t) || IsIdentity(e[0])))) return -1;
            Add(kNear);
            if (!quiet) {
                *due = std::min(*due, 6u);  // a first look needs a still moment
                return -1;
            }
            // Some other turn of the model against its module? Asked for rarely: it tries every bone.
            const double now = Ms(Qpc());
            if (space == Space::Count && !haveTurn && n >= 6 && now - lastRecover > 2000) {
                lastRecover = now;
                Xf t;
                const int votes = RecoverSpace(e, p, skel->refInv.data(), &t);
                if (votes >= 6 && votes * 10 >= CountKinds(e) * 8) {
                    turn = t;
                    haveTurn = true;
                    {
                        Hurry hurry;
                        Exclusive lock(&g_writeLock);
                        g_foundTurn = t;
                    }
                    m = MatchStatic(e, p, skel->refInv.data(), Space::Found, turn);
                    Log("palette: %d different entries agree on ONE turn of the model against the physics module: X -> (%.3f %.3f %.3f), "
                        "Y -> (%.3f %.3f %.3f), Z -> (%.3f %.3f %.3f)",
                        votes, t.r0.x, t.r0.y, t.r0.z, t.r1.x, t.r1.y, t.r1.z, t.r2.x, t.r2.y, t.r2.z);
                }
            }
        }
        if (n < 4 && !Room()) return -1;
        const int index = NewFound(run);
        if (index < 0) return -1;
        Found& f = *found[index];
        f.track.Start(e, poses[0], m.Exact(n) ? m.space : space);
        if (m.Exact(n)) {
            Settle(m.space);
            pending = index;
            pendingLearned = LearnStatic(e, run, m, p, skel->refInv.data(), turn);
        } else if (m.Turns(n)) {
            Log("palette: a run of %d matrices has the TURNS of %d different bones (%s) but not their places: a part modelled away from the "
                "skeleton's rest pose; which bone each is gets proven once the AC moves",
                n, m.distinct, SpaceText(m.space));
        }
        return index;
    }

    // A later look at a run being watched. False: it is not the AC's (removed).
    bool Again(int index, const std::vector<Xf>& e) {
        Found& f = *found[index];
        const Pose& p = *poses[0];
        if (f.decided != Space::Count) {
            if (!Quiet(p)) return true;
            f.track.Start(e, poses[0], f.decided);
            f.decided = Space::Count;
            return true;
        }
        if (!Slow(p) || !f.track.Look(e, poses, nPoses, turn, haveTurn)) return true;
        Space s = Space::Count;
        const Track::Verdict v = f.track.Judge(&s);
        if (v == Track::Verdict::Watching) return true;
        if (v == Track::Verdict::Space) {
            f.decided = s;
            if (f.track.Entries() >= 3) Settle(s);  // one matrix alone does not speak for the others
            return true;
        }
        if (v == Track::Verdict::No) {
            ++refused;
            if (f.palette >= 0) Log("palette: #%d does not follow the AC's bones any more: forgotten", f.palette);
            Remove(index);
            return false;
        }
        if (f.track.Entries() >= 3) Settle(f.track.Fixed());
        // Published at once, then again when the movement has told more bones apart (every couple of seconds).
        const Known* had = KnownOf(f);
        if (had && had->l.moving && g_present.load(std::memory_order_relaxed) - f.publishedAt < 120) return true;
        Learned l = LearnMoving(f.track, f.run, skel->refInv.data(), turn);
        const int sure = l.Counted(How::Sure), doubt = l.Doubt();
        if (had && had->l.moving && sure <= f.sure && doubt >= f.doubt && had->l.bone == l.bone) return true;
        f.sure = sure;
        f.doubt = doubt;
        Publish(&f, std::move(l));
        return true;
    }

    // Whether a known palette's entries agree with one of the poses.
    enum class Agree : uint8_t { No, Roughly, Yes };
    Agree Agrees(const Known& k, const std::vector<Xf>& e) const {
        Xf test[4];
        for (int i = 0; i < k.l.nTests; ++i) {
            if (k.l.tests[i] >= static_cast<int>(e.size())) return Agree::No;
            test[i] = e[k.l.tests[i]];
        }
        Agree best = Agree::No;
        for (int i = 0; i < nPoses && best != Agree::Yes; ++i) {
            const Fit f = FitSpace(k.l, test, *poses[i], turn);
            best = f.ok ? Agree::Yes : f.rough ? Agree::Roughly : best;
        }
        return best;
    }

    // Presents until its next look: soon while it is not proven, or its bones are not told apart.
    static uint32_t Wait(const Found& f) { return f.palette < 0 ? 3 : f.doubt > 0 && f.looks < 2000 ? 6 : 60; }

    void LookAtRun(const DrawRec& r, const Place& place, uint8_t kind, uint32_t size, uint32_t stride, uint64_t va, uint64_t gpuVa, Run run,
                   const float* f, size_t floats, uint32_t* due, std::vector<std::pair<uint32_t, int>>* block) {
        static std::vector<Xf> e;
        LoadRun(f, floats, run, &e);
        if (e.empty()) return;
        // Its first entries' bytes: the same palette met at another draw of this frame has the same ones.
        uint64_t hash = 1469598103934665603ull ^ static_cast<uint64_t>(run.count);
        for (size_t i = 0; i < std::min<size_t>(e.size(), 8); ++i)
            for (size_t k = 0; k < FloatsOf(run.layout); ++k) {
                uint32_t v;
                std::memcpy(&v, f + run.off / 4 + i * (run.stride / 4) + k, 4);
                hash = (hash ^ v) * 1099511628211ull;
            }
        run.off = place.off;
        Undo(va, run, &e);

        const auto at = byPlace.find(place);
        int index = at != byPlace.end() ? at->second.index : -1;
        if (index >= 0) {
            const Found& w = *found[index];
            Agree agrees = Agree::Yes;
            bool same = run.count >= w.track.Entries() && run.layout == w.run.layout && run.stride == w.run.stride;
            if (same && w.seenJob == job) same = hash == w.lastHash;
            else if (same && w.palette >= 0) same = !Slow(*poses[0]) || (agrees = Agrees(*KnownOf(w), e)) != Agree::No;
            else if (same && !(place == w.examplePlace)) return;  // evidence only from the place it was met at
            if (!same) {
                // Something else is there: a neighbour in the ring read past this buffer's end, a new mesh, or another
                // AC with the same part (then the writer goes on meeting ours).
                if (++at->second.bad < 3) return;
                at->second.bad = 0;
                if (w.palette < 0 || g_present.load(std::memory_order_relaxed) - g_metAt[w.palette].load(std::memory_order_relaxed) > 300)
                    DropPlace(place);
                return;
            }
            at->second.bad = 0;
            if (w.seenJob != job && agrees == Agree::Yes && !Again(index, e)) return;  // (roughly: no snapshot is that frame's, no evidence)
        } else {
            for (size_t i = 0; i < found.size() && index < 0; ++i)  // each draw may have its own copy
                if (found[i] && found[i]->seenJob == job && found[i]->lastHash == hash && found[i]->track.Entries() == run.count)
                    index = static_cast<int>(i);
            for (size_t i = 0; i < found.size() && index < 0 && Slow(*poses[0]); ++i) {  // another draw of a part already known
                const Known* k = found[i] ? KnownOf(*found[i]) : nullptr;
                if (!k || k->l.layout != run.layout || k->l.stride != run.stride) continue;
                for (int q = 0; q < nPoses && index < 0; ++q)
                    if (SamePalette(k->l, e, *poses[q], turn)) index = static_cast<int>(i);
            }
            if (index < 0) {
                index = Meet(run, e, due);
                if (index < 0) return;
                Found& w = *found[index];
                w.example = r;
                w.bufferKind = kind;
                w.bufferSize = size;
                w.bufferStride = stride;
            }
        }
        Found& w = *found[index];
        if (w.seenJob != job) {
            w.seenJob = job;
            if (++w.looks > 1) {
                if (w.lastVa != va) ++w.vaMoved;
                else if (w.lastHash == hash) ++w.sameBytes;
            }
            w.lastVa = va;
            w.lastHash = hash;
            w.viaCopy = gpuVa != 0;
            w.gpuVa = gpuVa;
        }
        AddPlace(index, place);
        block->push_back({run.off, index});
        *due = std::min(*due, Wait(w));
        if (pending == index) {
            pending = -1;
            w.sure = pendingLearned.Counted(How::Rest);
            Publish(&w, std::move(pendingLearned));
        }
    }

    // ---- One buffer, one draw, one frame's draws -------------------------------------------------------------------------------------

    void LookAtBuffer(const DrawRec& r, Place place, uint8_t kind, uint64_t va, uint32_t size, uint32_t stride, uint32_t* due) {
        uint8_t* cpu = nullptr;
        size_t avail = 0;
        uint64_t from = va;
        if (!nsprobe::UploadCpu(va, &cpu, &avail) || !cpu) {
            {
                Hurry hurry;
                from = CopySource(va);
            }
            if (!from || !nsprobe::UploadCpu(from, &cpu, &avail) || !cpu) {
                Add(kGpuOnly);
                if (gpuOnly.size() < 4096) {
                    GpuOnly& g = gpuOnly[va];
                    g.size = size;
                    g.stride = stride;
                    ++g.draws;
                    g.place = place;
                    g.dispatch = uavWriter.count(va) != 0;
                }
                return;
            }
        }
        size_t bytes = size ? std::min<size_t>(size, avail) : avail;
        if (!size) {  // a root argument has no size: it ends where the next buffer bound begins, at the latest
            const auto next = std::upper_bound(starts.begin(), starts.end(), va);
            if (next != starts.end()) bytes = static_cast<size_t>(std::min<uint64_t>(bytes, *next - va));
        }
        uint32_t start = 0;
        if (size && bytes > kReadBytes) {
            // A big buffer (all the scene's bones in one?): a window that moves on at each look.
            uint32_t& c = cursor[va];
            start = c < bytes - 48 ? c : 0;
            c = start + kReadBytes / 2 >= bytes ? 0 : start + static_cast<uint32_t>(kReadBytes / 2);
        }
        bytes = std::min(bytes - start, kReadBytes) & ~size_t{15};
        if (bytes < 48) return;
        const auto [known, fresh] = blocks.try_emplace(from + start);
        if (!fresh) {
            const std::vector<std::pair<uint32_t, int>> runs = known->second;
            for (const auto& [off, index] : runs) {
                if (!found[index]) continue;
                place.off = off;
                AddPlace(index, place);
                *due = std::min(*due, Wait(*found[index]));
            }
            return;
        }
        if (seen.size() < 4096) seen.push_back({from, bytes + start, place});
        else seen[seenNext++ % seen.size()] = {from, bytes + start, place};
        if (buf.size() < kReadBytes / 16) buf.resize(kReadBytes / 16);
        if (!StreamRead(buf.data(), cpu + start, bytes)) return;
        Add(kBuffers);
        Add(kBytes, bytes);
        const float* f = reinterpret_cast<const float*>(buf.data());
        static std::vector<Run> runs;
        runs.clear();
        FindRuns(f, bytes / 4, 1, 24, &runs);
        std::vector<std::pair<uint32_t, int>> met;
        for (const Run& run : runs) {
            Add(kRuns);
            place.off = start + run.off;
            LookAtRun(r, place, kind, size, stride, from + place.off, from != va ? va + place.off : 0, run, f, bytes / 4, due, &met);
        }
        blocks[from + start] = std::move(met);
    }

    void LookAtDraw(const DrawRec& r) {
        Add(kLooks);
        uint32_t due = 900;
        for (int root = 0; root < kRoots; ++root) {
            const RootArg& a = r.args[root];
            if (!a.va || a.kind == kNone) continue;
            Place p;
            p.id = r.id;
            p.kind = a.kind;
            p.root = static_cast<uint8_t>(root);
            p.compute = r.kind == 2;
            if (a.kind == kUav) {
                uavWriter[a.va] = r.id;
            } else if (a.kind != kTable) {
                LookAtBuffer(r, p, a.kind, a.va, 0, 0, &due);
            } else {
                // A table ends where the next one bound begins, at the latest.
                int slots = kTableSlots;
                const auto next = std::upper_bound(tables.begin(), tables.end(), a.va);
                const Heap* h = HeapOf(a.va, true);
                if (h && next != tables.end()) slots = static_cast<int>(std::min<uint64_t>(slots, (*next - a.va) / h->inc));
                for (int k = 0; k < slots; ++k) {
                    const DescView d = TableDesc(a.va, static_cast<uint32_t>(k));
                    if (!d.va) continue;
                    p.desc = static_cast<uint8_t>(k);
                    if (d.kind == kUav && r.kind == 2 && uavWriter.size() < 8192) uavWriter[d.va] = r.id;
                    if (d.kind == kCbv || d.kind == kSrv) LookAtBuffer(r, p, d.kind, d.va, d.size, d.stride, &due);
                }
            }
        }
        SetDue(r.id, due);
    }

    bool TakePoses() {
        Shot shots[kTry];
        std::shared_ptr<const Skel> now;
        int n = 0;
        {
            Hurry hurry;
            n = NewestShots(shots, kTry);
            now = SkelNow();
        }
        nPoses = 0;
        for (int i = 0; i < n; ++i)
            if (shots[i].pose) poses[nPoses++] = shots[i].pose;
        if (now != skel) {
            skel = now;
            Forget("a new AC or sortie");
            if (skel)
                Log("palette: the AC's skeleton '%s': %d bones; the neck is '%s', the test arm '%s'", skel->name.c_str(), skel->n,
                    Bone(skel->groups.neck), Bone(skel->raise));
        }
        return skel && nPoses > 0 && poses[0]->n == skel->n && Ms(Qpc() - poses[0]->qpc) < 200;
    }

    void RunJob(const std::vector<DrawRec>& recs) {
        if (!TakePoses()) {
            for (const DrawRec& r : recs) SetDue(r.id, 10);
            return;
        }
        ++job;
        blocks.clear();
        starts.clear();
        tables.clear();
        for (const DrawRec& r : recs)
            for (const RootArg& a : r.args)
                if (a.va && a.kind == kTable) tables.push_back(a.va);
        std::sort(tables.begin(), tables.end());
        for (const auto& s : g_starts)
            if (const uint64_t va = s.load(std::memory_order_relaxed)) starts.push_back(va);
        std::sort(starts.begin(), starts.end());
        const int64_t t0 = Qpc();
        for (const DrawRec& r : recs) {
            if (Ms(Qpc() - t0) > kJobMs) SetDue(r.id, 2);  // no time left this frame
            else LookAtDraw(r);
        }
        RebuildSites();
    }

    // ---- Every byte of the game's upload memory, a megabyte at a time ---------------------------------------------------------------

    void StartSweep(bool automatic) {
        sweep = Sweep{};
        sweep.on = true;
        sweep.vas.resize(16384);
        sweep.sizes.resize(16384);
        const size_t n = nsprobe::UploadList(sweep.vas.data(), sweep.sizes.data(), sweep.vas.size());
        sweep.vas.resize(n);
        sweep.sizes.resize(n);
        uint64_t total = 0;
        for (uint64_t s : sweep.sizes) total += s;
        Log("palette: SWEEP: reading all %zu CPU-visible buffers (%.0f MB) for the AC's palettes, 1 MB at a time%s; stand still until it is done", n,
            static_cast<double>(total) / 1048576.0, automatic ? " (30 s and no draw's buffers held one)" : "");
    }

    void StepSweep() {
        if (!sweep.on || !TakePoses() || !Quiet(*poses[0])) return;
        constexpr size_t kChunk = 1u << 20;
        if (buf.size() < kChunk / 16) buf.resize(kChunk / 16);
        size_t left = kChunk;
        while (left >= 48 && sweep.at < sweep.vas.size()) {
            const uint64_t va = sweep.vas[sweep.at] + sweep.off, rest = sweep.sizes[sweep.at] - sweep.off;
            uint8_t* cpu = nullptr;
            size_t avail = 0;
            const size_t n = static_cast<size_t>(std::min<uint64_t>(left, rest)) & ~size_t{15};
            if (n < 48 || !nsprobe::UploadCpu(va, &cpu, &avail) || !cpu || avail < n || !StreamRead(buf.data(), cpu, n)) {
                ++sweep.at;
                sweep.off = 0;
                continue;
            }
            sweep.bytes += n;
            left -= n;
            SweepChunk(va, n);
            sweep.off += n;
        }
        if (sweep.at < sweep.vas.size()) return;
        sweep.on = false;
        Log("palette: SWEEP done: %.0f MB read; %d runs of 4 or more rigid matrices, %d of them at the AC, %d of them the AC's by their bones: %s",
            static_cast<double>(sweep.bytes) / 1048576.0, sweep.runs, sweep.close, sweep.hits,
            sweep.hits    ? "the lines above say where"
            : sweep.close ? "arrays at the AC that its rest pose does not explain (the lines above say where; move the AC with `learn` on)"
                          : "the AC's palettes are NOT in upload memory as rigid matrices every 0x30 or 0x40 bytes");
    }

    void SweepChunk(uint64_t va, size_t bytes) {
        const float* f = reinterpret_cast<const float*>(buf.data());
        std::vector<Run> runs;
        FindRuns(f, bytes / 4, 4, 4096, &runs);
        std::vector<Xf> e;
        for (const Run& run : runs) {
            ++sweep.runs;
            LoadRun(f, bytes / 4, run, &e);
            if (!NearAc(e, *poses[0]) || CountKinds(e) < 3) continue;
            ++sweep.close;
            const int n = static_cast<int>(e.size());
            const StaticMatch m = MatchStaticAny(e, *poses[0], skel->refInv.data(), turn, haveTurn);
            const bool hit = m.Exact(n) || m.Turns(n);
            if (hit) ++sweep.hits;
            if (sweep.said >= 24 || (!hit && sweep.said >= 12)) continue;
            ++sweep.said;
            const uint64_t at = va + run.off;
            std::string who = "no draw looked at binds it";
            for (const Seen& s : seen)
                if (at >= s.va && at - s.va < s.size) who = "bound as " + PlaceText(s.place);
            Log("palette: SWEEP: %s at 0x%llX (buffer 0x%llX, %llu bytes, +0x%llX): %d entries, %s, every 0x%X; %d turn as a bone does (%d "
                "different), %d lie exactly there; %s; %s; the first at (%.2f %.2f %.2f)",
                hit ? "THE AC'S BONES" : "an array at the AC", static_cast<unsigned long long>(at),
                static_cast<unsigned long long>(sweep.vas[sweep.at]), static_cast<unsigned long long>(sweep.sizes[sweep.at]),
                static_cast<unsigned long long>(at - sweep.vas[sweep.at]), n, LayoutText(run.layout), run.stride, m.matched, m.distinct, m.exact,
                SpaceText(m.space), who.c_str(), e[0].t.x, e[0].t.y, e[0].t.z);
        }
    }

    int CountKnown() const {
        int n = 0;
        for (const auto& f : found) n += f && f->palette >= 0 ? 1 : 0;
        return n;
    }
};

// ---- The log, once a second ----------------------------------------------------------------------------------------------------

struct Seconds {
    uint64_t last[kTallies] = {};
    uint64_t now[kTallies] = {};
    void Take() {
        for (int i = 0; i < kTallies; ++i) {
            const uint64_t v = g_tally[i].load(std::memory_order_relaxed);
            now[i] = v - last[i];
            last[i] = v;
        }
    }
    unsigned long long operator[](Tally c) const { return static_cast<unsigned long long>(now[c]); }
};

void LogSecond(Finder& f, const Config& cfg, bool gate, const char* why, Seconds& s, double learnSeconds) {
    s.Take();
    char pose[160] = "no pose yet";
    Shot shot;
    int shots = 0;
    {
        Hurry hurry;
        shots = NewestShots(&shot, 1);
    }
    if (shots == 1 && shot.pose) {
        const Pose& p = *shot.pose;
        std::snprintf(pose, sizeof(pose), "the AC at (%.2f %.2f %.2f), %.1f m/s, %.0f deg/s%s", p.world.t.x, p.world.t.y, p.world.t.z,
                      std::min(p.speed, 9999.0f), std::min(p.turn, 9999.0f), Quiet(p) ? " (still)" : Slow(p) ? "" : " (too fast to look)");
    }
    Log("palette: 1s: gate %s%s%s%s; %s; looks at the pose +%llu: whole ones kept +%llu, half-blended +%llu (the game was writing), changed while read "
        "+%llu, failed +%llu",
        gate ? "ON" : "OFF", gate ? "" : " (", gate ? "" : why, gate ? "" : ")", pose, s[kSnapLooks], s[kSnaps], s[kSnapHalf], s[kSnapTorn],
        s[kSnapFail]);
    if (!gate) return;
    int open = 0, fixed = 0, ac = 0, arms = 0, head = 0, tied = 0;
    for (const auto& w : f.found) {
        if (!w) continue;
        if (const Known* k = f.KnownOf(*w)) {
            ++ac;
            arms += k->arms;
            head += k->head;
            tied += k->l.Tied();
        } else if (w->track.Fixed() == Space::Count) {
            ++open;
        } else {
            ++fixed;
        }
    }
    Log("palette: learn: draws +%llu, looked at +%llu (%llu buffers, %llu KB, %llu in the GPU's own memory), runs of rigid matrices +%llu, new ones at "
        "the AC +%llu; watching %d (%d with the space open), refused so far %d; THE AC'S PALETTES: %d (%d with arm bones, %d the head's; %d entries "
        "not told apart); %s%s",
        s[kDrawsSeen], s[kLooks], s[kBuffers], s[kBytes] / 1024, s[kGpuOnly], s[kRuns], s[kNear], open + fixed, open, f.refused, ac, arms, head, tied,
        f.space == Space::Count ? "their space is not known yet" : SpaceText(f.space), s[kKeysFull] ? "; the draw table is FULL" : "");
    if (!ac) {
        if (open + fixed && learnSeconds > 10)
            Log("palette: learn: %d runs at the AC are being watched: walk, turn and fire or aim with BOTH arms (slowly, no boost), and stop now and "
                "then",
                open + fixed);
        // What the shaders read and we cannot.
        std::vector<std::pair<uint64_t, GpuOnly>> v(f.gpuOnly.begin(), f.gpuOnly.end());
        std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second.draws > b.second.draws; });
        std::string t;
        int shown = 0;
        for (const auto& [va, g] : v) {
            char one[200];
            std::snprintf(one, sizeof(one), "%s0x%llX (%u bytes, element %u, %s, %s)", shown ? "; " : "", static_cast<unsigned long long>(va), g.size,
                          g.stride, Finder::PlaceText(g.place).c_str(),
                          g.dispatch ? "written by a DISPATCH: what that reads is looked at too" : "no copy or dispatch seen filling it");
            t += one;
            if (++shown == 5) break;
        }
        if (shown) Log("palette: learn: %zu buffers in the GPU's own memory are read by draws, the most used: %s", v.size(), t.c_str());
        f.gpuOnly.clear();
    }
    if (!cfg.arms && !cfg.hide) return;
    const double ticks = static_cast<double>(g_submitTicks.exchange(0, std::memory_order_relaxed));
    const double most = static_cast<double>(g_submitMost.exchange(0, std::memory_order_relaxed));
    Log("palette: write: %s%s%s: palettes written +%llu (%llu entries), met again in the same frame +%llu; NOT written: another AC's +%llu, no snapshot fits +%llu, no "
        "arms solved +%llu, bones not told apart yet +%llu, not in upload memory +%llu, its copy already submitted +%llu, unreadable or not sane +%llu; put back +%llu entries; the "
        "game had NOT rebuilt +%llu; %.2f ms this second on the submitting threads (one submit at most %.3f ms)",
        cfg.arms ? (cfg.test ? "arms (the test pose)" : "arms (the VRIK body's)") : "", cfg.arms && cfg.hide ? " + " : "",
        cfg.hide ? (cfg.hideDraws ? "head (its draws left out)" : "head (its entries)") : "", s[kWritten], s[kEntries], s[kAlready], s[kOther], s[kNoPose], s[kNoArms],
        s[kDoubt], s[kNotUpload], s[kLate], s[kFault], s[kRestored], s[kStale], ticks / g_qpcPerMs, most / g_qpcPerMs);
    Log("palette: write: made from the newest snapshot +%llu, the one before +%llu, two before +%llu, older +%llu, of them only roughly +%llu; through copies "
        "+%llu",
        s[kPose0], s[kPose1], s[kPose2], s[kPose3], s[kRough], s[kViaCopy]);
    if (cfg.arms && !cfg.test) {
        const double ages = static_cast<double>(s[kAges] ? s[kAges] : 1), solves = static_cast<double>(s[kSolves] ? s[kSolves] : 1);
        Log("palette: ARMS: frames drawn with the player's arms +%llu; frames where one of their palettes kept the game's arm +%llu (a FLICKER when not 0); "
            "answers of the VRIK body +%llu (none for +%llu camera writes): the drawn frame's own +%llu, another's +%llu; when the first list reading them is "
            "submitted the answer is %.1f ms old (at most %.1f), and the hands in it were %.1f ms old then; the VRIK body's own write into the pose is %s",
            s[kArmFrames], s[kLeftFrames], s[kSolves], s[kSolveNone], s[kSameFrame], s[kNewest], static_cast<double>(s[kAgeUs]) / 1000.0 / ages,
            static_cast<double>(g_ageMost.exchange(0, std::memory_order_relaxed)) / 1000.0, static_cast<double>(s[kHandMs]) / solves,
            cfg.pose ? "left ON (`pose`): two writers" : "held back");
    }
    if (s[kDoubt])
        Log("palette: write: palettes with bones not told apart yet stay the game's: move the arms (aim, fire, melee, turn), slowly; `list` shows which");
    if (cfg.arms && !cfg.test && !g_armSource.load(std::memory_order_relaxed))
        Log("palette: write: `arms` has no source: the VRIK body's solve is not connected (SetArmSource); `arms test` moves the right arm without it");
    else if (cfg.arms && !cfg.test && !s[kSolves])
        Log("palette: write: the VRIK body gives no arms: rubiconvr_vrik.txt needs `arms on`, and a controller must be tracked (its own \"vrik:\" lines say why)");
    if (cfg.hide)
        Log("palette: head: its palettes in view passes +%llu, in shadow passes +%llu, one address used by both +%llu%s; its draws left out +%llu",
            s[kHeadView], s[kHeadShadow], s[kHeadBoth],
            !head ? ": the head's palette is not known (or not told from the chest) yet"
            : s[kHeadBoth] && !cfg.hideShadows && !cfg.hideDraws
                ? ": SHARED with the shadows, so its entries are left alone (`hide head draws` hides it in the view only, `hide head shadows` everywhere)"
            : !s[kHeadShadow] ? ": no shadow pass is seen using it"
                              : ": the shadows have a copy of their own",
            s[kDrawsLeftOut]);
}

// ---- The finder's thread -------------------------------------------------------------------------------------------------------------

std::string FileText(bool* there) {
    std::string s;
    FILE* f = _wfsopen((g_dir + kFile).c_str(), L"rb", _SH_DENYNO);
    *there = f != nullptr;
    if (!f) return s;
    char b[4096];
    const size_t n = std::fread(b, 1, sizeof(b), f);
    std::fclose(f);
    s.assign(b, n);
    return s;
}

DWORD WINAPI FindThread(LPVOID) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    static Finder f;
    static Seconds seconds;
    std::string text = "\x01";
    Config cfg;
    bool listening = false, writing = false, holding = false, saidMirror = false, swept = false;
    uint64_t lastFile = 0, lastSecond = 0, gateSince = 0;
    const exiting::ThreadScope scope("palette finder");
    while (!exiting::Leaving()) {
        const DWORD got = WaitForSingleObject(g_jobEvent, f.sweep.on ? 4 : 50);
        if (got == WAIT_OBJECT_0) {
            if (listening) f.RunJob(g_job);
            g_job.clear();
            g_jobBusy.store(false, std::memory_order_release);
        }
        if (f.sweep.on && listening) f.StepSweep();
        const uint64_t now = GetTickCount64();
        if (now - lastFile >= 250) {
            lastFile = now;
            bool there = false;
            const std::string t = FileText(&there);
            if (t != text) {
                text = t;
                const ConfigParse p = ParseConfig(t);
                cfg = p.config;
                Log("palette: %ls%s: learn %s; arms %s%s; hide head %s%s%s", kFile, there ? "" : " is gone", cfg.learn ? "on" : "off",
                    !cfg.arms  ? "off"
                    : cfg.test ? "ON, the test pose (R_UpperArm turned 60 deg about the model's z, with everything below it)"
                               : "ON, from the VRIK body",
                    cfg.HoldsPose() ? "; the VRIK body's own write into the pose is held back" : "",
                    !cfg.hide         ? "off"
                    : cfg.hideDraws   ? "ON, its draws left out of the view"
                    : cfg.hideShadows ? "ON, in the shadows too"
                                      : "ON, in the view",
                    p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str());
                g_testPose.store(cfg.test, std::memory_order_relaxed);
                g_hideShadows.store(cfg.hideShadows, std::memory_order_relaxed);
                g_hideDraws.store(cfg.hideDraws, std::memory_order_relaxed);
                swept = false;
                if (cfg.list)
                    for (const auto& w : f.found)
                        if (const Known* k = w ? f.KnownOf(*w) : nullptr) f.Say(*w, *k);
            }
        }
        // One writer of the arms: the VRIK body's own write into the pose rests while the palettes are learned or written.
        const bool hold = cfg.HoldsPose() && listmirror::Installed();
        if (hold != holding) {
            holding = hold;
            if (const auto tell = g_poseHold.load(std::memory_order_acquire)) tell(hold);
        }
        const char* why = "";
        bool gate = false;
        if (!cfg.Any()) {
            why = "no word in the file";
        } else if (!listmirror::Installed()) {
            why = "the list mirror is not installed (native stereo's hooks: rubiconvr_native.txt)";
            if (!saidMirror) Log("palette: waiting: %s", why);
            saidMirror = true;
        } else if (exiting::Quiet()) {
            why = "the game is closing";
        } else if (!camwrite::AcEyesOn()) {
            why = "the AC eyes' gate is off (the garage, a menu, a scene, or no `anchor ac`)";
        } else {
            gate = true;
        }
        // Off, or the gate shut: what is still ours in a palette the game goes on using is put back as its lists come by.
        const bool want = gate && cfg.Writes();
        g_arms.store(gate && cfg.arms, std::memory_order_relaxed);
        g_hide.store(gate && cfg.hide, std::memory_order_relaxed);
        if (writing && !want) g_restoreUntil.store(g_present.load(std::memory_order_relaxed) + kRestoreFrames, std::memory_order_release);
        writing = want;
        g_writing.store(want, std::memory_order_release);
        const bool restoring = static_cast<int32_t>(g_restoreUntil.load(std::memory_order_relaxed) - g_present.load(std::memory_order_relaxed)) > 0;
        const bool listen = gate || (restoring && listening);
        if (listen != listening) {
            listening = listen;
            if (listen) {
                g_epoch.fetch_add(1, std::memory_order_relaxed);  // what the lists bound meanwhile is not known
                gateSince = now;
                Log("palette: the gate is ON");
            } else {
                Log("palette: the gate is OFF (%s): nothing is looked at or written", why);
            }
        }
        g_listen.store(listen, std::memory_order_release);
        g_looking.store(gate, std::memory_order_relaxed);
        if (!gate) f.sweep.on = false;
        if (g_due.used.load(std::memory_order_relaxed) > LookTable::kSize * 3 / 4) g_due.Clear();
        if (cfg.Any() && now - lastSecond >= 1000) {
            lastSecond = now;
            const double learnSeconds = gate ? static_cast<double>(now - gateSince) / 1000.0 : 0.0;
            LogSecond(f, cfg, gate, why, seconds, learnSeconds);
            if (gate && !f.sweep.on && !swept && f.skel && (cfg.sweep || (cfg.learn && learnSeconds > 30 && !f.CountKnown()))) {
                swept = true;  // once for each change of the file
                f.StartSweep(!cfg.sweep);
            }
        }
    }
    return 0;
}

}  // namespace

// ---- The entry points --------------------------------------------------------------------------------------------------------------------

bool Armed() { return g_armed.load(std::memory_order_acquire); }

void SetArmSource(bool (*latest)(vrik::Solution*)) { g_armSource.store(latest, std::memory_order_release); }
void SetPoseHold(void (*hold)(bool)) { g_poseHold.store(hold, std::memory_order_release); }

void Start() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_dir = path;
    const size_t slash = g_dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) g_dir.resize(slash + 1);
    if (GetFileAttributesW((g_dir + kFile).c_str()) == INVALID_FILE_ATTRIBUTES) return;  // off: nothing is hooked or started
    if (!nsreplay::Armed()) {
        Log("palette: %ls is there, but native stereo is not (rubiconvr_native.txt): its hooks are needed; off for this run", kFile);
        return;
    }
    if (!bridge::Has(bridge::Feature::BodyRead)) {
        Log("palette: the bridge's body read is OFF (rubiconvr_bridge_status.txt says why): off for this run");
        return;
    }
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpcPerMs = static_cast<double>(f.QuadPart) / 1000.0;
    g_kick = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_jobEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_kick || !g_jobEvent) return;
    g_recs.reserve(kDrawsPerFrame);
    g_job.reserve(kDrawsPerFrame);
    g_armed.store(true, std::memory_order_release);
    listmirror::SetPaletteEvent(&OnEvent);
    if (HANDLE t = CreateThread(nullptr, 0, SnapThread, nullptr, 0, nullptr)) CloseHandle(t);
    if (HANDLE t = CreateThread(nullptr, 0, FindThread, nullptr, 0, nullptr)) CloseHandle(t);
    Log("palette: %ls is next to the game: the AC's bone palettes are ARMED (detours in D3D12Core.dll; writes only into the game's own upload "
        "buffers, just before its lists are submitted; nothing in the exe). Words: learn | arms [test] | pose | hide head [draws|shadows] | sweep | list",
        kFile);
}

void Kick(uint64_t frame) {
    if (!g_listen.load(std::memory_order_relaxed)) return;
    g_kickFrame.store(frame, std::memory_order_release);
    SetEvent(g_kick);
}

void OnPresent() {
    if (!Armed()) return;
    const uint32_t present = g_present.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (!g_listen.load(std::memory_order_relaxed)) return;
    if ((present & 63) == 0) {
        Exclusive lock(&g_writeLock);
        g_ledger.Age(present, 600);
    }
    {
        // Whether the shadow passes and the view share the head's palette.
        uint64_t view = 0, shadow = 0, both = 0;
        {
            Exclusive lock(&g_headLock);
            for (const HeadVa& h : g_headVas) {
                view += h.passes & 1;
                shadow += h.passes >> 1 & 1;
                both += h.passes == 3;
            }
            g_headVas.clear();
        }
        if (view || shadow) {
            Add(kHeadView, view);
            Add(kHeadShadow, shadow);
            Add(kHeadBoth, both);
            Exclusive lock(&g_writeLock);
            if (!g_headSince) g_headSince = present;
            if (both) g_lastBoth = present;
        }
    }
    // The frame's draws to the finder, when it is done with the last ones; none are kept for it meanwhile.
    if (!g_looking.load(std::memory_order_relaxed) || g_jobBusy.load(std::memory_order_acquire)) {
        g_credit.store(0, std::memory_order_relaxed);
        return;
    }
    bool any = false;
    {
        Exclusive lock(&g_recLock);
        any = !g_recs.empty();
        if (any) g_job.swap(g_recs);
        g_recs.clear();
    }
    g_credit.store(any ? 0 : kDrawsPerFrame, std::memory_order_relaxed);
    if (any) {
        g_jobBusy.store(true, std::memory_order_release);
        SetEvent(g_jobEvent);
    }
}

void OnEcl(unsigned n, ID3D12CommandList* const* lists) {
    if (!g_listen.load(std::memory_order_relaxed) || !lists || presenthook::InPresent() || exiting::Quiet()) return;
    const bool writing = g_writing.load(std::memory_order_acquire);
    const uint32_t present = g_present.load(std::memory_order_relaxed);
    if (!writing && static_cast<int32_t>(g_restoreUntil.load(std::memory_order_relaxed) - present) <= 0) return;
    const uint32_t epoch = g_epoch.load(std::memory_order_relaxed);
    const int64_t t0 = Qpc();
    bool any = false;
    for (unsigned i = 0; i < n; ++i) {
        const ListState* s = lists[i] ? FindList(lists[i]) : nullptr;
        if (!s || s->epoch != epoch || s->refs.empty()) continue;
        Exclusive lock(&g_writeLock);
        if (writing) Latch(present);
        for (const Ref& r : s->refs) WriteOne(r, present, writing);
        any = true;
    }
    if (!any) return;
    _mm_sfence();  // upload memory is write-combined: out before the GPU is told
    const uint64_t took = static_cast<uint64_t>(Qpc() - t0);
    g_submitTicks.fetch_add(took, std::memory_order_relaxed);
    uint64_t most = g_submitMost.load(std::memory_order_relaxed);
    while (took > most && !g_submitMost.compare_exchange_weak(most, took, std::memory_order_relaxed)) {
    }
}

void OnHeap(ID3D12DescriptorHeap* heap, const D3D12_DESCRIPTOR_HEAP_DESC& desc, unsigned increment) {
    if (!Armed() || !heap || !desc.NumDescriptors || !increment) return;
    Heap h;
    h.cpu = heap->GetCPUDescriptorHandleForHeapStart().ptr;
    if (desc.Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE) h.gpu = heap->GetGPUDescriptorHandleForHeapStart().ptr;
    h.inc = increment;
    h.bytes = static_cast<uint64_t>(desc.NumDescriptors) * increment;
    h.d = static_cast<Desc*>(std::calloc(desc.NumDescriptors, sizeof(Desc)));
    if (!h.d) return;
    Exclusive lock(&g_heapLock);
    // A heap at the same addresses is a newer one (the old one's memory stays: a thread may be reading it).
    std::erase_if(g_heaps, [&](const Heap& o) { return o.cpu < h.cpu + h.bytes && h.cpu < o.cpu + o.bytes; });
    g_heaps.push_back(h);
    g_heapGen.fetch_add(1, std::memory_order_acq_rel);
}

void OnCbv(const D3D12_CONSTANT_BUFFER_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE slot) {
    if (!Armed()) return;
    SetDesc(slot.ptr, desc ? desc->BufferLocation : 0, desc ? desc->SizeInBytes : 0, 0, desc ? kCbv : kNone);
    if (desc && desc->BufferLocation) NoteStart(desc->BufferLocation);
}

void OnSrv(ID3D12Resource* resource, const D3D12_SHADER_RESOURCE_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE slot) {
    if (!Armed()) return;
    if (!resource || !desc || desc->ViewDimension != D3D12_SRV_DIMENSION_BUFFER) {
        SetDesc(slot.ptr, 0, 0, 0, kNone);  // a texture
        return;
    }
    const auto& b = desc->Buffer;
    const uint32_t stride = b.StructureByteStride                            ? b.StructureByteStride
                            : (b.Flags & D3D12_BUFFER_SRV_FLAG_RAW)          ? 4u
                            : desc->Format == DXGI_FORMAT_R32G32B32A32_FLOAT ? 16u
                            : desc->Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8u
                                                                             : 4u;
    SetDesc(slot.ptr, resource->GetGPUVirtualAddress() + b.FirstElement * stride, static_cast<uint64_t>(b.NumElements) * stride, stride, kSrv);
}

void OnUav(ID3D12Resource* resource, const D3D12_UNORDERED_ACCESS_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE slot) {
    if (!Armed()) return;
    if (!resource || !desc || desc->ViewDimension != D3D12_UAV_DIMENSION_BUFFER) {
        SetDesc(slot.ptr, 0, 0, 0, kNone);
        return;
    }
    const auto& b = desc->Buffer;
    const uint32_t stride = b.StructureByteStride ? b.StructureByteStride : 4u;
    SetDesc(slot.ptr, resource->GetGPUVirtualAddress() + b.FirstElement * stride, static_cast<uint64_t>(b.NumElements) * stride, stride, kUav);
}

void OnCopyDescriptor(unsigned n, D3D12_CPU_DESCRIPTOR_HANDLE dst, D3D12_CPU_DESCRIPTOR_HANDLE src) {
    if (!Armed() || !n) return;
    const Heap* found = HeapOf(dst.ptr, false);
    if (!found) return;
    const Heap to = *found;  // a copy: the look for the source's heap may take this one's place in the thread's memory
    const Heap* from = HeapOf(src.ptr, false);
    const uint64_t d0 = (dst.ptr - to.cpu) / to.inc, dn = to.bytes / to.inc;
    const uint64_t s0 = from ? (src.ptr - from->cpu) / from->inc : 0, sn = from ? from->bytes / from->inc : 0;
    for (unsigned i = 0; i < n && d0 + i < dn; ++i) {
        Desc& d = to.d[d0 + i];
        const Desc* s = from && s0 + i < sn ? &from->d[s0 + i] : nullptr;
        d.va.store(s ? s->va.load(std::memory_order_relaxed) : 0, std::memory_order_relaxed);
        d.meta.store(s ? s->meta.load(std::memory_order_relaxed) : 0, std::memory_order_relaxed);
    }
}

uint32_t TakeFrameNotes() {
    static constexpr struct {
        Tally tally;
        uint32_t note;
    } kNotes[] = {
        {kWritten, flicker::kNoteArms},        {kNoPose, flicker::kNoteArmsNoPose},   {kNoArms, flicker::kNoteArmsNone},
        {kDoubt, flicker::kNoteArmsDoubt},     {kNotUpload, flicker::kNoteArmsReach}, {kLate, flicker::kNoteArmsReach},
        {kFault, flicker::kNoteArmsReach},     {kRough, flicker::kNoteArmsRough},
    };
    static uint64_t last[std::size(kNotes)] = {};
    uint32_t notes = 0;
    for (size_t i = 0; i < std::size(kNotes); ++i) {
        const uint64_t n = g_tally[kNotes[i].tally].load(std::memory_order_relaxed);
        if (n != last[i]) notes |= kNotes[i].note;
        last[i] = n;
    }
    return notes;
}

}  // namespace rv::palette
