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
#include <bitset>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "body/AcEyes.h"
#include "body/AcLayout.h"
#include "body/CamRig.h"
#include "body/DrawHide.h"
#include "body/LivePlace.h"
#include "body/PaletteMath.h"
#include "body/VrikMath.h"
#include "body/VrikSolution.h"
#include "bridge/Bridge.h"
#include "bridge/Objects.h"
#include "carry/CarryPalette.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "flicker/FrameNotes.h"
#include "nstereo/BoundPlaces.h"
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
constexpr int kTableSlots = 16;           // descriptors looked at from a table's start when its size is not known
constexpr uint32_t kMostSlots = 64;       // ... and when it is
constexpr size_t kReadBytes = 12u << 10;  // of one buffer in one look (a palette of 182 bones is 8.5 to 11.4 KB)
constexpr int kDrawsPerFrame = 48;        // draws handed to the finder in one frame
constexpr double kJobMs = 2.0;            // the finder's time for one frame's draws (every second frame at most)
constexpr int kStrongJobs = 45;          // frames looked at while the AC moves, their pose known, before the parts found are all there are
constexpr size_t kMostTracks = 160;
constexpr int kMostSmall = 60;            // ... of which runs of one to three matrices (every prop has one)
constexpr size_t kMostPalettes = 1024;
constexpr int kHistory = 8;               // snapshots kept; one of the newest six is a drawn frame's
constexpr int kTry = 6;                   // (the pose and the AC's place change at different times: two or so a frame)
constexpr int kSolvesKept = 4;
constexpr double kLookMs = 10.0;          // how long after the camera write the pose is watched
constexpr int64_t kLookEvery = 3000;      // ... every 0.3 ms (in 100 ns)
constexpr double kKeepAnswerMs = 5000.0;  // the player's arms stay as they were for so long when the VRIK body gives none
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
std::atomic<void (*)(bool)> g_drawnHere{nullptr};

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
    uint16_t met = 0;  // g_placeMet: the place it was bound at
};
// A root signature and what it takes. The shader decides where a draw's bones are bound (run62: table 1, buffer 1 in most,
// 2 in the guns' own), and the signature is what a list tells of it: a draw is known by its mesh and its signature.
struct Signature {
    uint64_t id = 0;  // its pointer; 0: not set since we listen
    const nstereo::RootLayout* layout = nullptr;
};
struct ListState {
    uint32_t epoch = 0;
    uint64_t ib = 0, pso = 0;
    Pass pass = Pass::Unknown;
    Signature gfxSig, cmpSig;
    RootArg gfx[kRoots], cmp[kRoots];
    std::vector<Ref> refs;
    void Unbind() {
        ib = 0;
        pass = Pass::Unknown;
        gfxSig = cmpSig = Signature{};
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
    bool arms = false;   // has bones the player's body moves: the chest and all it carries
    bool head = false;
    bool ready = false;  // hardly an entry whose bone is not known
    uint8_t hands = 0;   // has bones of the left hand (1), the right (2)
    uint8_t side = 0;    // held or hanging on the left arm (1), the right one (2), none (0)
    int16_t palm[2] = {-1, -1};  // the first entry on each Hand bone: the fingers beside it are written by that one
    // One matrix or two: where a model as a whole stands, one more of the draw's constants (run67: at the shoulder's and the left
    // hand's weapon, beside the bones their shaders read). Any rigid thing fits it. Written like the others when it is the
    // player's, but no reason to hold the body back.
    bool minor = false;
    // Further on in a buffer, behind another part of it or behind nothing we know. It may be a piece of the AC (one palette can
    // have a gap in it), and it may be what an older frame left in the ring behind a shorter palette: right for as long as the
    // ring comes round alike, and wrong from one frame to the next. Nothing is drawn with that. So the body waits for it before
    // it comes on, and never goes off for it.
    bool tail = false;
    // Learned from looks whose very pose was known. Else from snapshots of about that time: when our threads come late none of them is
    // the frame's, and what moved while they were late follows nothing or another bone. Nothing is written by such a one.
    bool strict = false;
};
std::atomic<const Known*> g_palettes[kMostPalettes];  // replaced ones are kept (few, and a list may still name them)
std::atomic<uint32_t> g_placeMet[8192];              // the Present at which the writer last met the AC's own at a place of a draw (by its hash; 0 is nobody's)

struct Bind {
    uint8_t kind = kNone;  // kCbv, kSrv: a root argument; kTable: a descriptor in a table
    uint8_t root = 0, desc = 0;
    uint32_t off = 0;
    uint16_t palette = 0;
    uint16_t met = 0;  // g_placeMet
};
struct Site {  // a draw, and its palettes that may be written (the legs' and the like are not kept here)
    uint64_t id = 0;
    int n = 0;
    Bind bind[8];
    bool head = false;  // every palette of the draw is the head's
};
struct SiteTable {
    std::vector<Site> slot;  // a power of two, open addressing
    std::vector<uint64_t> meshes;  // the index buffers whose draws have palettes that may be written, sorted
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
// The Present at which a draw of such a mesh was last recorded that nobody has looked at yet (its palette may be the arms').
std::atomic<uint32_t> g_unplacedAt{0};
// Parts of the AC may still be unknown: the finder says when all there is has been watched while the AC moved.
std::atomic<bool> g_open{true};
std::atomic<const char*> g_openWhy{"the AC's parts are not all looked at yet"};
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
    kWritten, kEntries, kAlready, kStale, kNoPose, kNoArms, kWaits, kNotUpload, kLate, kSharedHead, kRestored, kFault, kRough, kOther, kElse,
    kPose0, kPose1, kPose2, kPose3, kByRoot,
    kArmFrames, kLeftFrames, kHeldFrames, kUnsure, kUnsureOlder, kUnsureDoubt, kAhead, kByWeapon, kEarly, kMarkMissed, kAgain, kForeign, kCopies, kMinor, kJoins, kFingers, kReHomed, kCarriedOn, kLastKept, kLastMade, kLastLeft, kPartUnsure, kPartLeft, kSameFrame, kNewest, kAgeUs, kAges, kKeptAnswer,
    kHeadView, kHeadShadow, kHeadBoth,
    kSnaps, kSnapLooks, kSnapHalf, kSnapTorn, kSnapFail, kSolves, kSolveNone, kHandMs,
    kLooks, kBuffers, kBytes, kRuns, kNear, kGpuOnly, kViaCopy,
    kTallies
};
std::atomic<uint64_t> g_tally[kTallies];
void Add(Tally c, uint64_t n = 1) { g_tally[c].fetch_add(n, std::memory_order_relaxed); }
std::atomic<uint64_t> g_submitTicks{0}, g_submitMost{0}, g_ageMost{0};
std::atomic<uint64_t> g_presentTicks{0}, g_presentMost{0};

// What the game's threads pay for us: the second's sum and its worst call.
void Took(std::atomic<uint64_t>* sum, std::atomic<uint64_t>* worst, int64_t since) {
    const uint64_t took = static_cast<uint64_t>(Qpc() - since);
    sum->fetch_add(took, std::memory_order_relaxed);
    uint64_t most = worst->load(std::memory_order_relaxed);
    while (took > most && !worst->compare_exchange_weak(most, took, std::memory_order_relaxed)) {
    }
}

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
    body::PerBone<uint8_t> moved;  // its `n` bones, and so the next
    body::PerBone<Qs> solved;
    uint8_t curled = 0;  // Moves::curled
    carry::Carried carried;  // the stowed weapons' own
};
SRWLOCK g_shotLock = SRWLOCK_INIT;
Shot g_shots[kHistory];
uint64_t g_shotCount = 0;  // how many were taken; the newest is at (n - 1) % kHistory
std::shared_ptr<const Arms> g_solves[kSolvesKept];  // newest first
std::atomic<uint32_t> g_shotStamp{0};               // raised when any of these changes
std::shared_ptr<const Skel> g_skel;
// Bones seen moving in the model by now, more than a bad snapshot or two would say: never taken for still again, however alike the
// few snapshots of a starved thread are. (The skeleton's `Root` leans when the AC sets off: the arms were not known for the player's in
// the first frames of it, because every snapshot at hand was of the AC standing.)
std::atomic<uint64_t> g_movers[(kBones + 63) / 64] = {};
void TellWriting(uint32_t present);
std::atomic<bool> g_newSkel{false};  // another one came: the player's body goes off, before what was learned is forgotten
HANDLE g_kick = nullptr;
std::atomic<uint64_t> g_kickFrame{0};

// The AC's place at the last camera writes, read by the writing thread itself (Kick) at the address our thread found: whoever
// starves our threads, each frame the game draws has its place here.
SRWLOCK g_markLock = SRWLOCK_INIT;  // the two below
liveplace::Source g_placeSource;
Mark g_markRing[kMarks];
uint64_t g_markCount = 0, g_markSeq = 0;

void TakeMark(uint64_t frame) {
    liveplace::Source from;
    {
        Shared lock(&g_markLock);
        from = g_placeSource;
    }
    uint8_t b[liveplace::kBlock];
    Mark m;
    if (!from.physics || !bridge::Mem().ReadBytes(static_cast<uintptr_t>(from.physics), b, sizeof(b)) ||
        !liveplace::FromBlock(b, sizeof(b), from, &m.world)) {
        if (from.physics) Add(kMarkMissed);
        return;
    }
    m.frame = frame;
    Exclusive lock(&g_markLock);
    // The game writes its cameras one after the other, at one place of the AC.
    if (g_markCount) {
        const Mark& last = g_markRing[(g_markCount - 1) % kMarks];
        if (last.frame == frame && Close(last.world, m.world, F2OfDeg(0.02f), 0.002f)) return;
    }
    m.seq = ++g_markSeq;
    g_markRing[g_markCount++ % kMarks] = m;
}
int NewestMarks(Mark* out) {
    Shared lock(&g_markLock);
    int n = 0;
    for (uint64_t k = 0; k < g_markCount && n < kMarks; ++k) out[n++] = g_markRing[(g_markCount - 1 - k) % kMarks];
    return n;
}

// For the self-tests: our threads come late, by up to so many milliseconds at a time (SetTestDelay).
std::atomic<int> g_testDelay{0};
void TestDelay() {
    const int most = g_testDelay.load(std::memory_order_relaxed);
    if (most < 5) return;
    static std::atomic<uint32_t> step{0};
    uint32_t x = step.fetch_add(0x9E3779B9u, std::memory_order_relaxed);
    x = (x ^ x >> 16) * 0x45D9F3Bu;
    Sleep(5 + (x ^ x >> 16) % static_cast<uint32_t>(most - 4));
}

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

// An answer of the VRIK body among the last ones, by the camera write it was solved at. The pose thread brings them, and the
// submitting thread fetches the drawn frame's itself when that one has not come yet.
void KeepAnswer(const vrik::Solution& s) {
    auto a = std::make_shared<Arms>();
    a->kick = s.frame;
    a->qpc = Qpc();
    a->n = s.bones;
    for (int b = 0; b < a->n; ++b) {
        a->moved[b] = s.moved[b] & vrik::kMovedModel;
        a->solved[b] = s.solved[b];
    }
    if (const std::shared_ptr<const Skel> skel = SkelNow(); skel && skel->n == a->n)
        for (int b = 0; b < a->n; ++b) {
            const int side = skel->groups.finger[b] - 1, palm = side < 0 ? -1 : skel->groups.palm[side];
            if (palm < 0 || b == palm || !a->moved[b] || (a->curled >> side & 1) || !body::PlausibleQs(s.game[b]) || !body::PlausibleQs(s.game[palm])) continue;
            const Xf was = Mul(body::FromQs(s.game[b]), Inverse(body::FromQs(s.game[palm]))), is = Mul(body::FromQs(s.solved[b]), Inverse(body::FromQs(s.solved[palm])));
            if (!Close(was, is, F2OfDeg(1.0f), 0.02f)) a->curled |= static_cast<uint8_t>(1 << side);
        }
    carry::CarriedBones(s, &a->carried);
    carry::LeaveInHand(s, a->solved, a->moved);
    Exclusive lock(&g_shotLock);
    if (g_solves[0] && g_solves[0]->kick > a->kick && g_solves[0]->kick - a->kick < 1000) return;  // the other thread was first
    if (!g_solves[0] || g_solves[0]->kick != a->kick)  // solved again for the same frame: in the first one's place
        for (int k = kSolvesKept - 1; k > 0; --k) g_solves[k] = g_solves[k - 1];
    g_solves[0] = a;
    g_shotStamp.fetch_add(1, std::memory_order_release);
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
    uint64_t placeAt = 0, placeVt = 0;  // the physics module, as g_placeSource has it
    // Where the AC stood lately, for its speed: the pose and the place change at different moments of a frame, so two
    // snapshots a tenth of a millisecond apart say nothing about it.
    struct Stood {
        int64_t qpc = 0;
        Xf world;
    };
    Stood stood[32];
    size_t stoodN = 0;
    int64_t lookedAt = 0;
    uint8_t moved[kBones] = {};  // Movers
    vrik::Solution answer;
    uint32_t answers = 0;  // the count of the last one taken
    int64_t answeredAt = 0;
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
        std::memset(moved, 0, sizeof(moved));
        for (auto& x : g_movers) x.store(0, std::memory_order_relaxed);
        g_newSkel.store(true, std::memory_order_release);  // (the arms are off at once: what is known is of the last one)
        TellWriting(g_present.load(std::memory_order_relaxed));  // the VRIK body writes the next frame's pose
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
        if (rig.physics != placeAt || rig.physicsVt != placeVt) {
            placeAt = rig.physics, placeVt = rig.physicsVt;
            Exclusive lock(&g_markLock);
            g_placeSource = liveplace::Source{};
            g_placeSource.physics = placeAt;
            g_placeSource.physicsVt = placeVt;
            g_markCount = 0;
        }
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
        if (sameBytes) p->model.Take(last->model, n);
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
        if (!repeat && g_shotCount >= kHistory) Movers(*p, *g_shots[g_shotCount % kHistory].pose);  // (only this thread writes them)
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

    void Movers(const Pose& now, const Pose& then) {
        constexpr uint8_t kSure = 24;  // snapshots: a bad one counts twice
        for (int i = 0; i < now.n && i < then.n && i < kBones; ++i)
            if (moved[i] < kSure && !Close(now.model[i], then.model[i], F2OfDeg(0.1f), 0.003f) && ++moved[i] == kSure)
                g_movers[i >> 6].fetch_or(1ull << (i & 63), std::memory_order_relaxed);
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
            // A controller out of sight for a moment: the arms stay where they were, a blink of the game's own is a flicker.
            if (haveAnswer && Ms(Qpc() - answeredAt) < kKeepAnswerMs) return Add(kKeptAnswer);
            if (haveAnswer) DropAnswers();
            haveAnswer = false;
            return;
        }
        if (haveAnswer && answer.count == answers) return;
        haveAnswer = true;
        answers = answer.count;
        answeredAt = Qpc();
        KeepAnswer(answer);
        Add(kSolves);
        stereo::HandsSnapshot hands;
        if (xrinput::NewestHands(&hands)) {
            const uint64_t old = GetTickCount64() - hands.tickMs;
            Add(kHandMs, old < 1000 ? old : 1000);
        }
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
        TestDelay();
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
std::shared_ptr<const Pose> g_latchedPose[kTry];  // theirs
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
// ... and when every entry of the arms, both hands with them, lies where that snapshot has its bone: what the finder learns
// the others' bones from, whatever a lock or a late thread made of the snapshots around it.
// When no snapshot caught it, it is made of that palette's own entries (PoseOf), and `g_frameMeasured` are the bones it has.
std::shared_ptr<const Pose> g_frameWhole;
// ... or, while the arms' palette is not proven yet, the snapshot its test entries agree on: for the finder to learn that palette by.
std::shared_ptr<const Pose> g_frameOwn;
int g_frameOwnOf = -1;
std::shared_ptr<const Pose> g_handsPose;   // the snapshot the arms' palette shows, when one does
bool g_frameMade = false;
BoneSet g_frameMeasured;
uint64_t g_frameKick = 0;  // the newest camera write at the frame's first palette
uint64_t g_lag = 0;        // how many camera writes back the drawn one is, from the last frames that showed it
// What this frame says of it (-1: nothing), and the last one when that was another: one frame alone may be a chance (the game
// writes its camera twice in some, and the AC may have stood half way).
int g_lagHere = -1, g_lagNext = -1;
uint32_t g_rootsAt = 0;
int g_rootsHere = 0;       // frames in a row whose place was read from lists recorded since the Present before (else they are made ahead)
bool g_frameSure = false;  // this one shows it: the AC moved enough to tell its snapshots apart
struct FromPose {                          // ... as the change from each pose its palettes were made from
    std::shared_ptr<const Pose> pose;
    std::unique_ptr<Moves> moves;
    int weapon = 0;  // for that arm's stowed weapon alone (carry::WeaponOf); 0: the body and all it holds
};
FromPose g_frameMoves[9];
const Learned* g_asking = nullptr;  // the palette the next ArmsFor is for, once; not said: the arms'
int g_frameMovesN = 0;
Xf g_foundTurn;                             // Space::Found's
uint32_t g_lastBoth = 0, g_headSince = 0;  // Presents: a head palette used by a shadow and a view pass; the first seen
// The arms of a frame as they were drawn and written: what hangs on them, and the bones of the frame before, go by it (HeldOn).
struct ArmsDrawn {  // one frame's
    std::shared_ptr<const Pose> pose;  // as the game drew it (g_frameWhole)
    bool made = false;                 // ... measured from the palette: only `measured` is certain, the others go by their parent
    BoneSet measured;
    Xf root;
    Moves moves;  // the player's in it
    bool wrote = false;
    bool whole = false;  // the pose is g_frameWhole, not only the nearest snapshot
    uint32_t at = 0;     // the Present it was drawn before
};
ArmsDrawn g_thisArms, g_lastArms;
// ... and by the names each palette's entries had when it was written: one renamed since (Prove) was still drawn by the old name, and
// what the game builds again of that frame has to lie where it was drawn. (Known ones are never freed.)
struct WrittenAs {
    uint32_t at = 0;
    const Known* as = nullptr;
};
WrittenAs g_writtenAs[kMostPalettes][2];  // the last frame it was written in, the one before
void NoteWritten(uint16_t palette, uint32_t present, const Known* as) {
    WrittenAs* w = g_writtenAs[palette];
    if (w[0].at != present) w[1] = w[0];
    w[0] = {present, as};
}
// The names of the frame g_lastArms is of.
const Known* NamesBefore(uint16_t palette, const Known* now) {
    for (const WrittenAs& w : g_writtenAs[palette])
        if (w.as && w.at == g_lastArms.at && w.as->l.count == now->l.count && w.as->l.layout == now->l.layout && w.as->l.stride == now->l.stride) return w.as;
    return now;
}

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
    uint32_t present = 0;  // when it was recorded
};
SRWLOCK g_copyLock = SRWLOCK_INIT;
constexpr size_t kCopiesKept = 2048;
Copied g_copies[kCopiesKept];
size_t g_copyNext = 0;

void NoteCopy(uint64_t dst, uint64_t src, uint64_t bytes) {
    Add(kCopies);
    Exclusive lock(&g_copyLock);
    g_copies[g_copyNext++ % kCopiesKept] = {dst, src, bytes, g_present.load(std::memory_order_relaxed)};
}
// The newest copy that covers `va`.
bool CopyOf(uint64_t va, Copied* out) {
    Shared lock(&g_copyLock);
    for (size_t k = 0; k < kCopiesKept && k < g_copyNext; ++k) {
        const Copied& c = g_copies[(g_copyNext - 1 - k) % kCopiesKept];
        if (va < c.dst || va - c.dst >= c.bytes) continue;
        *out = c;
        return true;
    }
    return false;
}
// The source of the newest copy that covers `va`. 0: none seen.
uint64_t CopySource(uint64_t va) {
    Copied c;
    return CopyOf(va, &c) ? c.src + (va - c.dst) : 0;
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

// ... and what the copies that fill one look like: the next may go to another address, so each of that size is asked whose it is.
struct CopyShape {
    std::atomic<uint64_t> bytes{0};
    std::atomic<uint64_t> what{0};  // the palette's place in it << 16 | the palette
};
constexpr int kCopyShapes = 16;
CopyShape g_copyShapes[kCopyShapes];
std::atomic<int> g_copyShapeN{0};
void RememberCopy(uint64_t bytes, uint64_t off, uint32_t palette) {  // g_writeLock held
    const uint64_t what = off << 16 | palette;
    const int n = g_copyShapeN.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i)
        if (g_copyShapes[i].bytes.load(std::memory_order_relaxed) == bytes && g_copyShapes[i].what.load(std::memory_order_relaxed) == what) return;
    if (n >= kCopyShapes) return;
    g_copyShapes[n].what.store(what, std::memory_order_relaxed);
    g_copyShapes[n].bytes.store(bytes, std::memory_order_relaxed);
    g_copyShapeN.store(n + 1, std::memory_order_release);
}

// The palettes that say where the AC is drawn, as they are recorded: the lists they are in may be submitted after a weapon's.
struct RootRef {
    std::atomic<uint64_t> va{0};
    std::atomic<uint64_t> what{0};  // the Present << 16 | the palette
};
constexpr uint32_t kRootRefs = 512;
RootRef g_rootRefs[kRootRefs];
std::atomic<uint32_t> g_rootRefNext{0};
void NoteRooted(uint64_t va, uint16_t palette) {
    RootRef& r = g_rootRefs[g_rootRefNext.fetch_add(1, std::memory_order_relaxed) % kRootRefs];
    r.va.store(va, std::memory_order_relaxed);
    r.what.store(static_cast<uint64_t>(g_present.load(std::memory_order_relaxed)) << 16 | palette, std::memory_order_release);
}

// The game's bytes back where ours still are. g_writeLock held; `w` is dropped.
void PutBack(uint8_t* base, uint32_t stride, const Written& w) {
    const size_t bytes = w.floats * 4;
    for (size_t k = 0; k < w.entry.size(); ++k)
        if (TryWrite(base + static_cast<size_t>(w.entry[k]) * stride, w.game.data() + k * w.floats, bytes)) Add(kRestored);
    g_ledger.Drop(w.va);
}

// ---- All of the player's body, or none of it ------------------------------------------------------------------------------

// The arms, the chest and what the hands hold are written together or not at all. While they are not, every palette of theirs
// is tried in every frame without writing: only after a run of frames in which each of them could have been is the player's
// body shown, and then it stays (the owner's rule, run72: the player's body is in control the whole time; the game's arms are
// never the way out of a doubt). Only another AC, the word taken out of the file, or a palette with the legs' bones ends it. Until
// it is on the VRIK body's own write into the pose is what shows them, and that never stops (TellWriting).
constexpr int kGoodFrames = 45;          // in a row, before the change to the player's body
constexpr int kHeadlessFrames = 240;     // ... and as many as this when no palette of the head is known (run67: none ever was; it joins later)
constexpr double kSettledMs = 700;       // ... and since the last new palette was found
// Two writers, and both all the time: the VRIK body puts the player's arms into the pose, by which the game decides what is in the
// picture at all (run72: with its write held back the gun was left out for up to 0.67 s at a time and the sword of the left wrist for
// good, because the game's own arms had them out of view), and what is written here decides how it is drawn. What the VRIK body is told
// is only which of the two the picture has: the palettes' arms are the drawn frame's own, the pose's are a frame late.
constexpr uint32_t kWritingFrames = 4;   // Presents since the arms' palette was last written: some show nothing new of the AC
// For each arm: what it holds, in the view (bits: drawn at all 1, written as the player's 2), the last Present at which it was, and the
// frames of the player's arms without it.
uint8_t g_heldNow[2] = {};
int g_heldWho[2] = {-1, -1};
uint32_t g_heldLast[2] = {};
struct HeldCount {
    uint64_t left[2] = {};    // drawn at the arm, and not taken for the player's
    uint64_t absent[2] = {};  // the game did not draw it
    int who[2] = {-1, -1};    // the palette of the last one left
};
HeldCount g_heldCount;
constexpr uint32_t kHeldForget = 1200;  // so long after it was last there (it can be thrown away)
std::atomic<uint32_t> g_armsAt{0};       // that Present count (0: none)
std::atomic<bool> g_mayHold{false};      // the word `hold`: one writer after all, to compare
std::atomic<bool> g_writingNow{false}, g_holding{false};
void TellWriting(uint32_t present) {
    const uint32_t at = g_armsAt.load(std::memory_order_relaxed);
    const bool now = at && !g_newSkel.load(std::memory_order_acquire) && present - at <= kWritingFrames && g_arms.load(std::memory_order_relaxed);
    if (g_writingNow.exchange(now, std::memory_order_relaxed) != now)
        if (const auto tell = g_drawnHere.load(std::memory_order_acquire)) tell(now);
    const bool hold = now && g_mayHold.load(std::memory_order_relaxed);
    if (g_holding.exchange(hold, std::memory_order_relaxed) != hold)
        if (const auto tell = g_poseHold.load(std::memory_order_acquire)) tell(hold);
}
struct Whole {
    bool on = false;
    int good = 0;
    int64_t changed = 0;                 // when it last did (0: never)
    int64_t newest = 0;                  // when a palette of the player's body was last found for the first time
    uint32_t changes = 0;
    bool headless = false;               // no palette of the head's in the last frame
    const char* why = "no palette of the arms is known yet";
};
Whole g_whole;                           // g_writeLock
// A palette with the legs' bones was about to be written: never, and all of the player's body off until a new AC or `arms`
// is taken out of the file and put in again. The palette's number and 1.
std::atomic<int> g_legStop{0};
constexpr const char* kLegStopText = "STOPPED: a palette with the legs' bones was about to be written";
struct FrameTally {
    int can = 0, cannot = 0;             // the player's own palettes, that could be written and that could not
    uint8_t hands = 0;                   // Known::hands of the first: without both hands it is not the arms yet
    bool arms = false;                   // one with both hands is among them (WrongBone looks at all of its entries)
    bool head = false;                   // the head's is among them (its neck goes with the chest)
    const char* why = "";                // the last that could not
};
FrameTally g_frame;
std::vector<uint64_t> g_frameTried;      // while nothing is written: the palettes tried in this frame that could have been

// The frame's root: the AC's place as the frame draws it, from an entry on a bone that never moves in the model (the arms' and
// the core's first two are the skeleton's root itself). Of all there are in the frame's first lists it is the one nearest the
// AC's way: another mech with the same arms may stand near that way too, but never nearer than the player's own. Every
// palette of the frame goes by it, also those without such an entry (a weapon).
bool g_frameRooted = false, g_lastRooted = false;
// By the camera writes' places (Mark) it is known for certain: another mech never stands within centimetres of where the AC
// stood at one of them, and what an earlier frame left in the ring is of a write that was drawn already. `g_rootSeq`: the
// write this frame is drawn from (0: not known by them), and the last frame's.
uint64_t g_rootSeq = 0, g_lastRootSeq = 0;
uint64_t g_rootFrame = 0, g_lastRootFrame = 0;  // ... and its number, as the VRIK body's answer has it
int g_unmarked = 0;                       // submits in a row whose palettes were at none of them though the snapshots say they are the AC's
Mark g_marks[kMarks];                     // newest first, as of the last submit
int g_marksN = 0;
Xf g_others[8];                           // other mechs with the same parts in this frame, by their arms' and chests' palettes
int g_othersN = 0;
bool g_frameLeave = false;                // the frame is not certain: all of it stays the game's
bool g_listLeave = false;                 // ... only the parts in the lists now submitted
bool g_rootGuess = false;                 // the root is not from a palette with a root of its own: one that has may still correct it
bool g_frameOlder = false;                // a part in it stood where the AC was a frame ago or more
std::vector<Ref> g_unchecked;             // its palettes that came before the arms' own, so before its pose was known (Prove)
std::atomic<int> g_wrongBones[kMostPalettes];  // frames in a row in which an entry of it did not lie where its bone was; kUnlearn: learn it again
constexpr int kWrongFrames = 3, kUnlearn = 1 << 20;
constexpr int kHopelessFrames = 240;           // ... for one that did lie right once: its entries are given other bones meanwhile (ReHome)
constexpr int kProofs = 3;                     // (Prove)
std::atomic<int> g_proofs[kMostPalettes];      // frames in which all of it lay where the drawn pose has its bones
std::atomic<bool> g_armsKnown{false};          // a palette with both hands is known: it says which pose that is
int g_unproved = 0;                            // frames in a row in which that one was drawn and lay on no snapshot's
Xf g_frameRoot, g_lastRoot;               // (the last frame's: a draw may read those bones as well, for its motion vectors)

// What each palette came to in the last second, for the log.
struct PaletteDiag {
    uint32_t could = 0, wrote = 0, other = 0, elsewhere = 0, cannot = 0, foreign = 0;
    uint32_t exact = 0, near_ = 0, none = 0;  // by the snapshots: one is the drawn frame's, one is a frame or two off, not even that
    // The worst of them.
    float score = -1, speed = 0, turn = 0, offV = 0, offWay = 0, offDeg = 0;
    float m[4] = {}, deg[4] = {};
    int snapshot = 0, of = 0;
    bool byRoot = false;
    const char* why = "";  // the last that kept it from being written
};
std::unordered_map<uint16_t, PaletteDiag> g_diags;  // g_writeLock

void Judge(const FrameTally& f, uint32_t present) {
    if (!g_arms.load(std::memory_order_relaxed)) g_legStop.store(0, std::memory_order_relaxed);
    if (!g_arms.load(std::memory_order_relaxed) || g_legStop.load(std::memory_order_relaxed)) {
        g_whole.on = false;
        g_whole.good = 0;
        if (g_legStop.load(std::memory_order_relaxed)) g_whole.why = kLegStopText;
        return;
    }
    if (!f.can && !f.cannot) return;  // nothing of the AC was drawn, or nobody asked
    const int64_t now = Qpc();
    const uint32_t open = g_unplacedAt.load(std::memory_order_relaxed);
    const bool unplaced = open && std::abs(static_cast<int32_t>(present - open)) < 30;
    const bool clean = !f.cannot, both = f.hands == 3;
    g_whole.headless = !f.head;
    g_whole.good = clean && both && !unplaced && !g_open.load(std::memory_order_relaxed) ? g_whole.good + 1 : 0;
    if (g_whole.on) return;
    g_whole.why = !clean     ? f.why
                      : !both    ? "an arm's palette is not known yet"
                      : unplaced ? "draws of the arms' meshes nobody has looked at yet"
                      : g_open.load(std::memory_order_relaxed) ? g_openWhy.load(std::memory_order_relaxed)
                      : !f.head  ? "the head's palette is not known yet (waiting for it a few seconds)"
                                 : "waiting for a run of whole frames";
    if (g_whole.good < (f.head ? kGoodFrames : kHeadlessFrames) || Ms(now - g_whole.newest) < kSettledMs) return;
    g_whole.on = true;
    g_whole.changed = now;
    g_whole.good = 0;
    ++g_whole.changes;
}

// The three ways the player's body goes off. The VRIK body's own write into the pose goes on from the next Present.
void BodyOff(const char* why) {
    g_whole.on = false;
    g_whole.good = 0;
    g_whole.changed = Qpc();
    g_whole.why = why;
    ++g_whole.changes;
    g_armsAt.store(0, std::memory_order_relaxed);
    g_heldLast[0] = g_heldLast[1] = 0;
    g_lastArms.pose = nullptr;
    g_lastArms.wrote = g_thisArms.wrote = false;
    TellWriting(g_present.load(std::memory_order_relaxed));
}

// How many palettes of a frame lie at a camera write's place.
struct MarkHits {
    uint64_t seq = 0;
    int n = 0;
};
void Hit(std::vector<MarkHits>* hits, int mark, int n = 1) {
    if (mark < 0) return;
    const uint64_t seq = g_marks[mark].seq;
    for (MarkHits& h : *hits)
        if (h.seq == seq) {
            h.n += n;
            return;
        }
    hits->push_back({seq, n});
}

std::vector<MarkHits> g_frameHits;  // this frame's
int g_usualHits = 0;                // as many as the last rooted frame had at its own place

// A palette has several copies in a frame, one for each draw and pass, and at some places one that an older frame left: one
// that lies on the pose is enough (Prove).
struct Asked {
    uint32_t at = 0;
    int tries = 0, first = 0;
    bool good = false, bad = false;
};
Asked g_asked[kMostPalettes];
// The last frame's verdicts, before anything of a new one is written: a part that did not lie on its bones for some frames in a
// row is learned again, and the player's body is off until then. g_writeLock held.
void Settle() {
    for (size_t k = 0; k < kMostPalettes; ++k) {
        Asked& a = g_asked[k];
        std::atomic<int>& wrong = g_wrongBones[k];
        if (a.at != g_frameAt || wrong.load(std::memory_order_relaxed) >= kUnlearn) continue;
        if (a.good) {
            wrong.store(0, std::memory_order_relaxed);
        } else if (const Known* of = g_palettes[k].load(std::memory_order_acquire); a.bad && of && of->l.held && g_proofs[k].load(std::memory_order_relaxed) >= kProofs) {
            wrong.store(std::min(wrong.load(std::memory_order_relaxed) + 1, kWrongFrames), std::memory_order_relaxed);
        } else if (a.bad && wrong.fetch_add(1, std::memory_order_relaxed) + 1 >= (g_proofs[k].load(std::memory_order_relaxed) >= kProofs ? kHopelessFrames : kWrongFrames)) {
            wrong.store(kUnlearn + std::max(a.first, 0), std::memory_order_relaxed);
        }
    }
}

// Frames in a row in which a part of the player's was there and not known well enough to be written, or could not be held against
// the arms' pose though that was there: it is learned again, not waited for for ever.
int g_stuck[kMostPalettes];
uint32_t g_stuckAt[kMostPalettes];
constexpr int kStuckMost = 180, kStuckMark = 1 << 14;  // (g_wrongBones is kUnlearn and that)

bool PartLeftOut();

// What the frame showed, for the log's line (Report): by the palettes known to be the AC's. A part that was the player's in the
// last whole frame, is drawn in this one and was not written counts as the game's, whatever the reason was.
FrameCount g_count;
std::bitset<kMostPalettes> g_partsSeen, g_partsWrote, g_partsFailed, g_partsLast;
struct Flash {
    int64_t at = 0;
    uint32_t frames = 0;
    const char* why = "";
};
Flash g_flashes[6];  // since the last line; the first ones, when there are more
int g_flashesN = 0;

void CountFrame() {
    using Kind = FrameCount::Kind;
    const std::bitset<kMostPalettes> missing = g_partsLast & (g_partsFailed | (g_partsSeen & ~g_partsWrote));
    const char* why = (missing & g_partsFailed).any() || (!missing.any() && g_frame.cannot) ? g_frame.why
                      : PartLeftOut()                                                       ? "a part's place is not clear"
                      : missing.any()                                                       ? "a part was drawn and not known as the player's"
                                                                                            : "the arms are off";
    Kind k = Kind::None;
    if (g_partsWrote.any()) k = missing.any() ? Kind::Mixed : Kind::Player;
    else if (g_frame.can || g_frame.cannot || missing.any()) k = Kind::Game;
    const bool arms = k != Kind::None && g_armsAt.load(std::memory_order_relaxed) == g_frameAt;
    for (int side = 0; side < 2; ++side) {
        if (g_heldNow[side] & 2) g_heldLast[side] = g_frameAt;
        else if (arms && g_heldLast[side] && g_frameAt - g_heldLast[side] < kHeldForget)
            ++(g_heldNow[side] & 1 ? g_heldCount.left : g_heldCount.absent)[side], g_heldCount.who[side] = g_heldNow[side] & 1 ? g_heldWho[side] : g_heldCount.who[side];
        g_heldNow[side] = 0;
    }
    if (k == Kind::Player) g_partsLast = g_partsWrote;
    else if (!g_whole.on) g_partsLast.reset();
    if (g_count.Take(k, g_frameAt, why) && g_flashesN < static_cast<int>(std::size(g_flashes))) g_flashes[g_flashesN++] = {Qpc(), g_count.length, g_count.why};
    g_partsSeen.reset();
    g_partsWrote.reset();
    g_partsFailed.reset();
}

// A new frame, or new snapshots within it. g_writeLock held.
void Latch(uint32_t present) {
    if (g_frameAt != present) {
        CountFrame();
        Judge(g_frame, g_frameAt);
        Settle();
        if (g_newSkel.exchange(false, std::memory_order_acq_rel) && g_whole.on) BodyOff("a new AC");
        if (g_lagHere >= 0 && g_lagHere == g_lagNext) g_lag = static_cast<uint64_t>(g_lagHere);
        if (g_lagHere >= 0) g_lagNext = g_lagHere;
        g_lagHere = -1;
        if (g_frameWrote) Add(kArmFrames);
        if (g_frameLeft) Add(kLeftFrames);
        if (g_frameWrote && PartLeftOut()) Add(kPartLeft);
        if (!g_whole.on && g_frame.can + g_frame.cannot > 0) Add(kHeldFrames);
        g_frame = FrameTally{};
        g_frameTried.clear();
        g_frameAt = present;
        g_frameChosen = g_frameWrote = g_frameLeft = false;
        if (g_thisArms.wrote) std::swap(g_lastArms, g_thisArms);
        g_thisArms.wrote = false;
        g_lastRooted = g_frameRooted;
        g_lastRoot = g_frameRoot;
        if (g_rootSeq) g_lastRootSeq = g_rootSeq, g_lastRootFrame = g_rootFrame;
        g_frameRooted = false;
        g_rootSeq = g_rootFrame = 0;
        g_othersN = 0;
        g_frameLeave = false;
        g_frameOlder = g_listLeave = g_rootGuess = false;
        for (const MarkHits& h : g_frameHits)
            if (h.seq == g_lastRootSeq && h.n) g_usualHits = h.n;
        g_frameHits.clear();
        g_unchecked.clear();
        g_frameArms = nullptr;
        g_framePose = nullptr;
        g_frameWhole = nullptr;
        g_frameOwn = nullptr;
        g_handsPose = nullptr;
        g_frameMade = false;
        g_frameSure = false;
        g_frameKick = g_kickFrame.load(std::memory_order_acquire);
        for (int k = 0; k < g_frameMovesN; ++k) g_frameMoves[k].pose = nullptr;
        g_frameMovesN = 0;
    }
    // Another AC in the middle of a frame: the frame ends with the poses it began with. With none, its later passes would show the
    // game's arms beside the player's in the first ones. The next frame turns the arms off (above).
    if (g_latchedN && g_newSkel.load(std::memory_order_acquire)) return;
    g_marksN = NewestMarks(g_marks);
    const uint32_t stamp = g_shotStamp.load(std::memory_order_acquire);
    if (g_latchedN && g_latchedStamp == stamp) return;
    g_latchedStamp = stamp;
    g_latchedN = NewestShots(g_latched, kTry);
    while (g_latchedN > 0 && !g_latched[g_latchedN - 1].pose) --g_latchedN;
    for (int k = 0; k < kTry; ++k) g_latchedPose[k] = k < g_latchedN ? g_latched[k].pose : nullptr;
}

// The last AC's arms are still on, and the frame that turns them off has not begun.
bool WaitsForNewAc() {
    Exclusive lock(&g_writeLock);
    return g_whole.on && g_newSkel.load(std::memory_order_acquire);
}

// The snapshot a palette was made from: the index of `fits`, or -1. g_writeLock held.
int ChoosePose(const Learned& l, const Fit* fits) {
    const int best = PickPose(fits, g_latchedN);
    if (best < 0) return best;
    if (l.nBones >= 3) {
        if (!g_framePose && fits[best].Exact()) {
            g_framePose = g_latched[best].pose;
            const Shot& x = g_latched[best];
            g_frameSure = x.seen == x.kick && x.kick <= g_frameKick && g_frameKick - x.kick < 4;
            for (int k = 0; k < g_latchedN; ++k)  // the drawn one fits to the floats' last digits
                g_frameSure &= k == best || !fits[k].ok || fits[k].Score() > std::max(0.004f, 4 * fits[best].Score());
            // (The camera writes say it better: of an AC that stands an old snapshot fits as well as the drawn one, which may not be there.)
            if (g_frameSure && !g_rootSeq && g_marksN < 4) g_lag = g_frameKick - x.kick;
        }
        return best;
    }
    for (int k = 0; g_framePose && k < g_latchedN; ++k)
        if (g_latched[k].pose == g_framePose && (fits[k].ok || fits[k].rough)) return k;
    for (int k = 0; k < g_latchedN; ++k)
        if (g_latched[k].kick + g_lag == g_frameKick && fits[k].ok) return k;
    return best;
}

// The drawn frame's answer, when our own thread has not brought it. g_writeLock held.
void FetchAnswer(uint64_t drawn) {
    {
        Shared lock(&g_shotLock);
        if (!g_solves[0]) return;  // none for a while (no controller): the pose thread says when there is one again
        // The newest is fetched as well, though this frame does not want it: when the next one is drawn a frame behind the camera
        // it does, and by then the source has another.
        for (const auto& a : g_solves)
            if (a && a->kick == drawn && g_solves[0]->kick >= g_frameKick) return;
    }
    static vrik::Solution s;
    const ArmSource source = g_armSource.load(std::memory_order_acquire);
    if (source && source(&s) && s.bones > 0 && s.bones <= vrik::kMostBones && g_latchedN && s.bones == g_latched[0].pose->n) KeepAnswer(s);
}

// The arms for a palette made from the snapshot `k`. g_writeLock held.
const Moves* ArmsFor(int k) {
    const Learned* asking = std::exchange(g_asking, nullptr);
    const Shot& shot = g_latched[k];
    if (g_testPose.load(std::memory_order_relaxed)) {  // made from a snapshot: the one the arms' palette shows
        for (int q = 0; g_handsPose && q < g_latchedN; ++q)
            if (g_latched[q].pose == g_handsPose) return g_latched[q].test.get();
        return shot.test.get();
    }
    if (!g_frameChosen) {
        // The answer solved at the camera write this frame is drawn with; when there is none, the newest. A slow or still
        // AC does not tell which write that is: as many back as when it last did.
        g_frameChosen = true;
        const uint64_t drawn = g_rootSeq ? g_rootFrame : g_frameSure && shot.pose == g_framePose ? shot.kick : g_frameKick - g_lag;
        FetchAnswer(drawn);
        {
            Shared lock(&g_shotLock);
            for (const auto& a : g_solves)
                if (a && a->kick == drawn && !g_frameArms) g_frameArms = a;
            const bool same = g_frameArms != nullptr;
            for (const auto& a : g_solves)  // else the last one before it
                if (a && a->kick < drawn && !g_frameArms) g_frameArms = a;
            if (!g_frameArms) g_frameArms = g_solves[0];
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
    const int weapon = asking ? carry::WeaponOf(*asking, g_frameArms->carried) : 0;
    for (int i = 0; i < g_frameMovesN; ++i)
        if (g_frameMoves[i].pose == shot.pose && g_frameMoves[i].weapon == weapon) return g_frameMoves[i].moves->ok ? g_frameMoves[i].moves.get() : nullptr;
    FromPose& f = g_frameMoves[g_frameMovesN < static_cast<int>(std::size(g_frameMoves)) ? g_frameMovesN++ : g_frameMovesN - 1];
    if (!f.moves) f.moves = std::make_unique<Moves>();
    f.pose = shot.pose;
    f.weapon = weapon;
    if (weapon) carry::CarriedMoves(*shot.pose, g_frameArms->carried, weapon, g_frameArms->n, f.moves.get());
    else MovesTo(*shot.pose, g_frameArms->solved, g_frameArms->moved, g_frameArms->n, f.moves.get());
    f.moves->curled = weapon ? 0 : g_frameArms->curled;
    return f.moves->ok ? f.moves.get() : nullptr;
}

// ---- Where a palette's AC stands --------------------------------------------------------------------------------------------

constexpr float kWayMetres = 3.0f;  // from the AC's way: ours (an AC is 10 m tall and 5 wide: another one is further off)
constexpr float kTurnDeg = 25.0f;   // ... turned as it is, more by how fast it turns

// The player's; the player's of the last frame (a draw reads those too, for its motion vectors); another AC's; not this
// palette at all.
enum class Whose : uint8_t { Ours, Before, Other, Else };
struct Stand {
    Whose whose = Whose::Else;
    int k = -1;           // the snapshot that comes nearest
    Xf v;                 // the AC's place as drawn
    bool byRoot = false;  // ... from an entry that needs no snapshot, or from the frame's
    Fit fit;              // snapshot k's
    float offWay = 0;
    bool sure = false;    // another's for certain: the arms' own palette has that bone elsewhere
    bool held = false;    // by the arm that carries it (HeldOn)
    float cost = 0;       // of one that is the player's: how far it is from where a pose has it (from 1000 on: only in the arm's reach)
};
bool TurnedAlike(const Xf& v, const Learned& l) {
    for (int k = 0; k < g_latchedN; ++k) {
        const Pose& p = *g_latched[k].pose;
        if (DegOfF2(AxesF2(v, SpaceXf(l.space, p, g_foundTurn))) <= kTurnDeg + SlackOf(p).deg - Slack{}.deg) return true;
    }
    return false;
}
bool StandsStill(int bone) {
    if (bone < 0 || bone >= kBones || (g_movers[bone >> 6].load(std::memory_order_relaxed) >> (bone & 63)) & 1) return false;
    return Steady(g_latchedPose, g_latchedN, bone);
}
// Whether a weapon in the AC's reach is not as well in another mech's, and nearer to that one's joint. g_writeLock held.
bool Nearest(const Learned& l, const Xf* test, int k) {
    float ours = 0;
    if (!InReach(l, *g_latched[k].pose, g_frameRoot, test, &ours)) return false;
    for (int i = 0; i < g_othersN; ++i) {
        float theirs = 0;
        if (InReach(l, *g_latched[k].pose, g_others[i], test, &theirs) && theirs < ours) return false;
    }
    return true;
}
// Whether a palette without a root lies where the drawn pose has its bones: the arms' own palette said which that is.
bool LiesThere(const Learned& l, const Xf* test) {
    if (!g_frameWhole) return false;
    for (int i = 0; i < l.nTests; ++i) {
        const int b = l.bone[l.tests[i]];
        const Xf want = Predict(l.ib[l.tests[i]], g_frameWhole->model[b], g_frameRoot);
        const bool sure = !g_frameMade || g_frameMeasured.Has(b);  // (else the pose only guesses at it, from its parent)
        if (!Close(want, test[i], F2OfDeg(sure ? 3.0f : 30.0f), sure ? 0.10f : 1.0f)) return false;
    }
    return l.nTests > 0;
}
// ---- What a hand holds, and what hangs on an arm ----
// Told by what it is: the draw is its own (the mesh, the pass, the place it is bound at), and it stands where the bone that carries it is
// drawn, which the arms' palette says to the millimetre. Whatever it does by itself there (run72: a gun's slide, 5 cm at each shot) is
// its own business: it is carried along as it is. The draws for the motion vectors read where it was in the frame before: that one goes
// where that frame's arms went.
constexpr float kHeldMetres = 0.6f, kHeldDeg = 60.0f;  // of its own at the most
constexpr float kHeldNear = 3.0f;                      // one so near that is not taken for the player's is a fault to count
struct HeldAt {
    bool ok = false, last = false;  // `last`: of the frame before
    float cost = 1e30f;
    float metres = 1e30f;  // from where its bone is drawn, near enough or not
    const Pose* pose = nullptr;
    int carrier = -1;  // the bone it goes with
};
// The nearest bone to `b` upwards that the pose is certain of.
int CarrierOf(int b, const BoneSet* measured, const std::vector<int16_t>& parents) {
    for (int guard = 0; measured && b >= 0 && !measured->Has(b) && guard < 32; ++guard) b = b < static_cast<int>(parents.size()) ? parents[b] : -1;
    return b;
}
HeldAt HeldOn(const Learned& l, int i, const Xf& e) {
    HeldAt h;
    const int b = l.bone[i];
    const std::shared_ptr<const Skel> skel = SkelNow();
    if (b < 0 || !skel || !RigidAxes(e)) return h;
    const Xf bone = Mul(Inverse(l.ib[i]), e);
    auto ask = [&](const Pose& p, const BoneSet* measured, const Xf& root, bool last) {
        if (b >= p.n) return;
        const Xf want = Mul(p.model[b], root);
        const float m = Apart(bone, want), deg = DegOfF2(AxesF2(bone, want));
        const float cost = m + deg * 0.01f;
        h.metres = std::min(h.metres, m);
        if (m > kHeldMetres || deg > kHeldDeg || cost + (last ? 0.02f : 0.0f) >= h.cost) return;
        const int with = CarrierOf(b, measured, skel->parents);
        if (with < 0) return;
        h.ok = true, h.last = last, h.cost = cost, h.pose = &p, h.carrier = with;
    };
    if (g_frameWhole) ask(*g_frameWhole, g_frameMade ? &g_frameMeasured : nullptr, g_frameRoot, false);
    else
        for (int k = 0; k < g_latchedN; ++k) ask(*g_latched[k].pose, nullptr, g_frameRoot, false);
    if (g_lastArms.pose) ask(*g_lastArms.pose, g_lastArms.made ? &g_lastArms.measured : nullptr, g_lastArms.root, true);
    return h;
}

// g_writeLock held; at least one snapshot is latched. `fresh`: as if the frame had no root yet.
Stand WhereIs(const Learned& l, const Xf* test, bool fresh = false) {
    Stand s;
    Fit fits[kTry];
    int nearest = -1;
    bool any = false, whole = false;
    for (int k = 0; k < g_latchedN; ++k) {
        const Pose& p = *g_latched[k].pose;
        fits[k] = FitSpace(l, test, p, g_foundTurn, SlackOf(p));
        any |= fits[k].read;
        whole |= fits[k].read && !fits[k].alien;
        if (fits[k].read && (nearest < 0 || fits[k].Score() < fits[nearest].Score())) nearest = k;
    }
    if (any && l.held && !fresh && g_frameRooted) {
        bool now = false, last = false;
        float near_ = 1e30f;
        for (int i = 0; i < l.nTests; ++i) {
            const HeldAt h = HeldOn(l, l.tests[i], test[i]);
            near_ = std::min(near_, h.metres);
            if (!h.ok) continue;
            now |= !h.last, last |= h.last;
            if (h.cost < s.cost || s.cost == 0) s.cost = h.cost;
        }
        if (now || last) {
            s.whose = now ? Whose::Ours : Whose::Before;
            s.held = true;
            s.k = nearest;
            s.fit = fits[s.k];
            s.v = now ? g_frameRoot : g_lastArms.root;
            s.byRoot = true;
            return s;
        }
        if (g_frameWhole) {  // the arms are drawn elsewhere: another mech's gun of the same kind, or no gun
            s.whose = whole ? Whose::Other : Whose::Else;
            s.sure = true;
            s.cost = near_;
            s.k = nearest;
            s.fit = fits[s.k];
            s.v = s.fit.v;
            return s;
        }
    }
    if (!any || !whole || l.nTests < 1) return s;  // no rigid matrices, or not as this palette's lie to each other
    s.whose = Whose::Other;
    const int best = ChoosePose(l, fits);
    const bool rooted = l.rooted && StandsStill(l.bone[l.tests[0]]);
    s.k = best >= 0 ? best : nearest;
    s.fit = fits[s.k];
    s.v = s.fit.v;
    s.byRoot = rooted;
    if (!fresh && !rooted && g_frameRooted && LiesThere(l, test)) {
        s.v = g_frameRoot;
        s.byRoot = true;
        s.whose = Whose::Ours;
        return s;
    }
    if (!fresh && !rooted && g_frameRooted && g_frameWhole) {
        // The arms' own palette has these bones: what lies further off than a part moves by itself (a gun's recoil) is another mech's,
        // however near that one stands and whatever is in reach.
        bool sure = true, away = false;
        float m = 0, deg = 0;
        for (int i = 0; i < l.nTests; ++i) {
            const int b = l.bone[l.tests[i]];
            if (g_frameMade && !g_frameMeasured.Has(b)) {
                // A bone that palette does not have (a gun's): not further from the hand that holds it than it ever is.
                sure = false;
                const std::shared_ptr<const Skel> skel = SkelNow();
                int a = skel && b < static_cast<int>(skel->parents.size()) ? skel->parents[b] : -1;
                while (a >= 0 && !g_frameMeasured.Has(a)) a = skel->parents[a];
                if (a < 0) continue;
                const Xf bone = Mul(Inverse(l.ib[l.tests[i]]), test[i]);
                away |= camwrite::Len(bone.t - Mul(g_frameWhole->model[a], g_frameRoot).t) >
                        camwrite::Len(g_frameWhole->model[b].t - g_frameWhole->model[a].t) + kRoughMetres;
                continue;
            }
            const Xf want = Predict(l.ib[l.tests[i]], g_frameWhole->model[b], g_frameRoot);
            m = std::max(m, Apart(want, test[i])), deg = std::max(deg, DegOfF2(AxesF2(want, test[i])));
        }
        if (away || (sure && (m > kRoughMetres || deg > kRoughDeg))) {
            s.sure = true;
            return s;
        }
    }
    if (!fresh && !rooted && g_frameRooted) {
        // A weapon, the head: each entry where its bone would be on the AC as this frame draws it, by the snapshot that comes
        // nearest. (All of them: what lies behind a stale first one is somebody else's.) Or none comes near, a lock turning
        // the game's arms as it does: then where the arm can be at all.
        int at = -1;
        float least = 1e30f;
        // (The place is the root's whatever the snapshot; this only tells it from another mech's, so an old pose gets more room.)
        const float old = static_cast<float>(std::clamp(Ms(Qpc() - g_latched[0].pose->qpc) / 50.0, 0.0, 1.0));
        for (int k = 0; k < g_latchedN; ++k) {
            float m = 0, deg = 0;
            for (int i = 0; i < l.nTests; ++i) {
                const Xf want = Predict(l.ib[l.tests[i]], g_latched[k].pose->model[l.bone[l.tests[i]]], g_frameRoot);
                m = std::max(m, Apart(want, test[i])), deg = std::max(deg, DegOfF2(AxesF2(want, test[i])));
            }
            if (m > kRoughMetres * (2 + old) || deg > kRoughDeg * (2 + old) || m + deg * 0.1f >= least) continue;
            least = m + deg * 0.1f, at = k;
        }
        s.cost = least;
        if (at < 0) {
            float off_ = 0;
            if (s.fit.alien || !InReach(l, *g_latched[s.k].pose, g_frameRoot, test, &off_) || !Nearest(l, test, s.k)) return s;
            at = s.k;
            s.cost = 1000 + off_;
        }
        s.k = best >= 0 && l.nBones >= 3 ? best : at;
        s.fit = fits[s.k];
        s.v = g_frameRoot;
        s.byRoot = true;
        s.whose = Whose::Ours;
        return s;
    }
    s.offWay = OffWay(g_latchedPose, g_latchedN, l.space, g_foundTurn, s.v.t);
    if (!fresh && rooted && g_frameRooted) {
        // One frame is drawn at one place. (Not by the camera writes: then the pose thread's snapshots leave some room.)
        const float deg = g_rootSeq ? 0.5f : 4.0f, metres = g_rootSeq ? 0.05f : 0.6f;
        if (Close(s.v, g_frameRoot, F2OfDeg(deg), metres)) s.whose = Whose::Ours;
        else if (g_lastRooted && Close(s.v, g_lastRoot, F2OfDeg(deg), metres)) s.whose = Whose::Before;
        return s;
    }
    if (s.offWay > kWayMetres || !TurnedAlike(s.v, l)) return s;
    // On ahead of the snapshots, or behind them, another AC may stand in the way: then the pose must be near one too.
    if (best < 0 && OffWay(g_latchedPose, g_latchedN, l.space, g_foundTurn, s.v.t, 0.0f) > kWayMetres) return s;
    // Without a root of its own its place hangs on the snapshot's pose: one of many bones must be near it.
    if (!rooted && l.nBones >= 3 && best < 0) return s;
    s.whose = Whose::Ours;
    return s;
}

// ---- The frame's root, before anything of the frame is written -------------------------------------------------------------

struct RootPick {
    bool any = false;
    int mark = -1;        // the camera write it is of, in g_marks (-1: the writes' places do not say)
    bool alone = false;   // ... no other is as near: it says how far behind its camera the game draws
    float score = 1e30f;  // without one: how little it is the AC's
    bool doubt = false;   // ... and another place is hardly less so
    Xf v;
    bool loose = false;   // a palette that may be the player's and has no root of its own (a weapon, the head) is among them
    Space space = Space::Count;
    bool unmarked = false;
    bool exact = false;   // MarkFit::exact
    bool stray = false;   // one with a root of its own stands at no camera write's place: `strayV`, the nearest to where the AC should be
    Xf strayV;
    Ref ref;              // the palette that says so
};
constexpr int kUnmarkedFrames = 90;
Space g_placeSpace = Space::Count;  // of the last palette with a root of its own

// Where the AC should be drawn in this frame: at the camera write as many back as the last frames' was, or the one before it; without
// any, at the newest snapshot's place. g_writeLock held.
bool ExpectedPlace(Mark* m) {
    const uint64_t want = g_frameKick - g_lag;
    for (int k = 0; k < g_marksN; ++k)
        if (g_marks[k].frame <= want || k + 1 == g_marksN) return *m = g_marks[k], true;
    if (!g_latchedN) return false;
    *m = Mark{g_latched[0].kick, 0, g_latched[0].pose->world};
    return true;
}
constexpr float kStrayMetres = 2.0f;  // a frame's way at 240 m/s: no other mech is that near

// The entries of a palette the fits read, as the game made them. False: another part's, or none. g_writeLock held.
bool ReadTests(const Ref& ref, const Learned& l, Xf* test) {
    uint8_t* cpu = nullptr;
    size_t avail = 0;
    const size_t floats = FloatsOf(l.layout), bytes = floats * 4;
    if (!nsprobe::UploadCpu(ref.va, &cpu, &avail) || !cpu || static_cast<size_t>(l.count - 1) * l.stride + bytes > avail) return false;
    const Written* w = g_ledger.Find(ref.va);
    bool fault = false;
    auto entry = [&](int at) {
        alignas(16) float m[16] = {};
        fault |= !StreamRead(m, cpu + static_cast<size_t>(at) * l.stride, bytes);
        for (size_t i = 0; w && w->floats == floats && i < w->entry.size(); ++i)
            if (w->entry[i] == at && std::memcmp(m, w->ours.data() + i * floats, bytes) == 0) std::memcpy(m, w->game.data() + i * floats, bytes);
        return Unpack(m, l.layout);
    };
    for (int k = 0; k < l.nTests; ++k) test[k] = entry(l.tests[k]);
    if (fault || l.nTests < 1) return false;
    const Pose& p = *g_latched[0].pose;
    const int b = l.bone[l.tests[0]];
    if (b < 0 || b >= p.n) return false;
    const Xf v = Mul(Inverse(Mul(l.ib[l.tests[0]], p.model[b])), test[0]);
    return RigidAxes(v) && StillFit(l, p, v, entry, StandsStill) && !fault;
}

// What one palette says of it. Of several the one of the newest camera write is the drawn frame's: the others are of
// frames that were drawn before. When the writes' places are not to be had, the one that is most like the AC's: near its way,
// near the piece of it the snapshots are of, its pose near theirs (another mech ahead of the player's is on its way too).
// Returns the camera write this one lies at (-1: none).
int FindRoot(const Ref& ref, RootPick* pick) {
    const Known* known = g_palettes[ref.palette].load(std::memory_order_acquire);
    if (!known || !g_latchedN || known->l.nTests < 1) return -1;
    const Learned& l = known->l;
    if (!l.rooted || !StandsStill(l.bone[l.tests[0]])) {
        pick->loose |= known->arms;
        if (known->arms) pick->space = l.space;
        // No bone of it stands still in the model. All its bones as a snapshot has them, at the place of a camera write, say it as well.
        Xf at[4];
        if (!known->arms || l.nBones < 3 || !ReadTests(ref, l, at)) return -1;
        int k0 = -1;
        Fit fit;
        for (int k = 0; k < g_latchedN; ++k)
            if (const Fit f = FitSpace(l, at, *g_latched[k].pose, g_foundTurn, SlackOf(*g_latched[k].pose)); f.Exact() && (k0 < 0 || f.Score() < fit.Score())) k0 = k, fit = f;
        if (k0 < 0) return -1;
        // (By a snapshot: not as exact, by as much as its entries disagree. A pose of the frame beside fits nearly as well where a swing turns.)
        const MarkFit m = MarkOf(g_marks, g_marksN, l.space, g_foundTurn, fit.v, std::clamp(0.012f + 2 * fit.Score(), 0.012f, 0.05f));
        if (m.at < 0 || m.between) return -1;
        int mark = m.at;
        for (int k = m.at; k <= m.last; ++k)
            if (g_marks[k].frame + g_lag == g_frameKick) mark = k;
        if (pick->mark < 0 || mark < pick->mark) pick->mark = mark, pick->v = fit.v, pick->any = true, pick->alone = m.at == m.last, pick->exact = m.exact, pick->ref = ref;
        return mark;
    }
    Xf test[4];
    if (!known->arms || !ReadTests(ref, l, test)) return -1;
    const Stand s = WhereIs(l, test, true);
    if (s.whose == Whose::Else || !s.byRoot) return -1;
    if (const MarkFit f = MarkOf(g_marks, g_marksN, l.space, g_foundTurn, s.v); f.at >= 0) {
        // An AC that stands was there at several writes: the one as far back as the last time it was seen moving.
        int mark = f.at;
        for (int k = f.at; k <= f.last; ++k)
            if (g_marks[k].frame + g_lag == g_frameKick) mark = k;
        if (pick->mark < 0 || mark < pick->mark)
            pick->mark = mark, pick->v = s.v, pick->any = true, pick->alone = f.at == f.last && !f.between, pick->exact = f.exact, pick->ref = ref;
        return mark;
    }
    if (g_marksN >= 4 && g_othersN < static_cast<int>(std::size(g_others))) {
        bool known2 = false;
        for (int i = 0; i < g_othersN; ++i) known2 |= Apart(g_others[i], s.v) < 0.05f;
        if (!known2) g_others[g_othersN++] = s.v;
    }
    g_placeSpace = l.space;
    if (Mark m; ExpectedPlace(&m)) {
        const Xf want = Mul(TurnOf(l.space, g_foundTurn), m.world);
        if (Apart(s.v, want) < kStrayMetres && (!pick->stray || Apart(s.v, want) < Apart(pick->strayV, want))) pick->stray = true, pick->strayV = s.v;
    }
    if (pick->mark >= 0 || s.whose != Whose::Ours || !s.fit.ok) return -1;
    pick->unmarked = true;
    if (g_marksN >= 4 && g_unmarked < kUnmarkedFrames) return -1;  // of none of the last frames: not the AC's
    const float score = s.offWay + 0.25f * OffWay(g_latchedPose, g_latchedN, l.space, g_foundTurn, s.v.t, 0.0f) + s.fit.Score();
    if (pick->any && Apart(pick->v, s.v) > 0.6f) pick->doubt = std::min(score, pick->score) * 2 + 0.5f > std::max(score, pick->score);
    if (score >= pick->score) return -1;
    pick->score = score;
    pick->v = s.v;
    pick->any = true;
    return -1;
}

// The parts without a root (a weapon, the head) against the last camera writes' places, each with the snapshot that brings its bones
// nearest: metres and a tenth of the degrees for each write, over all of them that are the AC's at one of the writes at all.
constexpr int kNearMarks = 6;
int FitLoose(const ListState* const* lists, unsigned n, float (&cost)[kNearMarks]) {
    const int most = std::min(g_marksN, kNearMarks);
    int parts = 0;
    std::fill(std::begin(cost), std::end(cost), 0.0f);
    for (unsigned i = 0; i < n; ++i)
        for (const Ref& ref : lists[i]->refs) {
            const Known* known = g_palettes[ref.palette].load(std::memory_order_acquire);
            if (parts >= 16 || !known || !known->arms || known->minor || known->tail || known->l.nTests < 1) continue;
            const Learned& l = known->l;
            if (l.space == Space::Model || l.space == Space::CamTurned || l.space == Space::CamWorld || l.space == Space::Count) continue;
            Xf test[4];
            if (!ReadTests(ref, l, test)) continue;
            const Xf turnOf = TurnOf(l.space, g_foundTurn);
            float one[kNearMarks], least = 1e30f;
            for (int m = 0; m < most; ++m) {
                const Xf v = Mul(turnOf, g_marks[m].world);
                one[m] = 1e30f;
                for (int k = 0; k < g_latchedN; ++k) {
                    float off = 0;
                    for (int e = 0; e < l.nTests; ++e) {
                        const Xf want = Predict(l.ib[l.tests[e]], g_latched[k].pose->model[l.bone[l.tests[e]]], v);
                        off = std::max(off, Apart(want, test[e]) + 0.1f * DegOfF2(AxesF2(want, test[e])));
                    }
                    one[m] = std::min(one[m], off);
                }
                least = std::min(least, one[m]);
            }
            if (least > 1.0f) continue;  // another mech's, or in a pose none of them has
            for (int m = 0; m < most; ++m) cost[m] += std::min(one[m], 10.0f);
            ++parts;
        }
    for (int m = 0; m < most && parts; ++m) cost[m] /= static_cast<float>(parts);
    return parts;
}

void FindPose(const Ref& ref, bool arms = true);


// The parts without a root of their own (a weapon, the head) in this frame: found on the AC, or only where it could be as well
// another mech's. One that is only the second is left out: the frame is the game's then, or counted when some of it is out.
struct PartSeen {
    uint32_t at = 0;
    bool placed = false, unclear = false;
    float m = 0, deg = 0;  // from where the arms' own pose has it (-1: that pose is not known)
};
PartSeen g_parts[kMostPalettes];  // g_writeLock
struct LeftOut {
    int palette = -1;
    float m = 0, deg = 0;
};
LeftOut g_leftOut;  // g_writeLock; the last one, for the log

// Whether one was, in the frame g_frameAt.
// A part without a root of its own is drawn once by the player in a frame, however many passes and copies: of two that lie apart the
// one nearer to where a pose has it. (In the first frame another mech with the same gun stood 9 m away its gun was in the arm's reach
// too, and nothing had said yet where that mech was.)
struct OwnPart {
    uint32_t at = 0;
    float cost = 0;
    Xf e;
};
OwnPart g_ownParts[kMostPalettes];
bool Same(const Xf& a, const Xf& b) { return Close(a, b, F2OfDeg(3.0f), 0.15f); }

void NoteOwn(const ListState* const* lists, unsigned n) {
    if (!g_latchedN || !g_frameRooted) return;
    for (unsigned i = 0; i < n; ++i)
        for (const Ref& r : lists[i]->refs) {
            const Known* known = g_palettes[r.palette].load(std::memory_order_acquire);
            if (!known || !known->arms || !known->ready || known->l.nTests < 1 || known->hands == 3) continue;
            if (known->l.rooted && StandsStill(known->l.bone[known->l.tests[0]])) continue;
            Xf test[4];
            if (!ReadTests(r, known->l, test)) continue;
            const Stand s = WhereIs(known->l, test);
            OwnPart& own = g_ownParts[r.palette];
            if (s.whose == Whose::Ours && (own.at != g_frameAt || s.cost < own.cost)) own = {g_frameAt, s.cost, test[0]};
        }
}

bool PartLeftOut() {
    return std::any_of(std::begin(g_parts), std::end(g_parts), [](const PartSeen& x) { return x.at == g_frameAt && x.unclear && !x.placed; });
}

void SeeParts(const ListState* const* lists, unsigned n) {
    for (unsigned i = 0; i < n; ++i)
        for (const Ref& r : lists[i]->refs) {
            const Known* known = g_palettes[r.palette].load(std::memory_order_acquire);
            if (!known || !known->arms || known->minor || !known->ready || known->l.nTests < 1 || g_proofs[r.palette].load(std::memory_order_relaxed) < kProofs) continue;
            const Learned& l = known->l;
            if (l.rooted && StandsStill(l.bone[l.tests[0]])) continue;
            PartSeen& part = g_parts[r.palette];
            if (part.at != g_frameAt) part = PartSeen{g_frameAt};
            Xf test[4];
            if (part.placed || !ReadTests(r, l, test)) continue;
            const Stand s = WhereIs(l, test);
            if (s.whose == Whose::Ours) {
                part.placed = true;
            } else if (s.whose == Whose::Other && !s.sure && s.k >= 0 && InReach(l, *g_latched[s.k].pose, g_frameRoot, test)) {
                part.unclear = true;
                part.m = part.deg = g_frameWhole ? 0.0f : -1.0f;
                for (int k = 0; g_frameWhole && k < l.nTests; ++k) {
                    const Xf want = Predict(l.ib[l.tests[k]], g_frameWhole->model[l.bone[l.tests[k]]], g_frameRoot);
                    part.m = std::max(part.m, Apart(want, test[k]));
                    part.deg = std::max(part.deg, DegOfF2(AxesF2(want, test[k])));
                }
            }
        }
    bool out = false;
    for (int k = 0; k < static_cast<int>(kMostPalettes); ++k)
        if (g_parts[k].at == g_frameAt && g_parts[k].unclear && !g_parts[k].placed) {
            out = true;
            g_leftOut = {k, g_parts[k].m, g_parts[k].deg};
        }
    // (That part alone keeps the game's bones: all of them for a frame would be the flash. Latch counts it.)
    if (out && !g_frameWrote) Add(kPartUnsure);
}

// What the lists about to be submitted say of the frame, before anything of them is written. g_writeLock held.
// A frame of the game's own arms between the player's is a flash [live, run69]. So where the place is not said by a palette with a
// root of its own, everything else that says it is asked, and what is still not certain leaves the parts of these lists alone, not
// the frame.
void PlanFrame(const ListState* const* lists, unsigned n) {
    g_listLeave = false;
    // A frame that was left to the game stays so, but its later lists still say where it was drawn: the next one goes by that
    // (a frame that begins with a weapon alone has nothing else to go by).
    const bool left = g_frameLeave;
    RootPick pick;
    static std::vector<Ref> readAhead;
    readAhead.clear();
    for (unsigned i = 0; i < n; ++i)
        for (const Ref& r : lists[i]->refs) Hit(&g_frameHits, FindRoot(r, &pick));
    const uint64_t newest = g_marksN ? g_marks[0].seq : 0;
    bool guess = false, again = false;
    if (pick.mark >= 0 && g_rootsAt != g_frameAt) {
        g_rootsAt = g_frameAt;
        // When the game recorded it: since the Present before, or already before that one.
        const uint32_t next = g_rootRefNext.load(std::memory_order_relaxed);
        for (uint32_t k = 0; k < kRootRefs && k < next; ++k) {
            const RootRef& r = g_rootRefs[(next - 1 - k) % kRootRefs];
            if (r.va.load(std::memory_order_relaxed) != pick.ref.va) continue;
            const bool here = r.what.load(std::memory_order_acquire) >> 16 == g_frameAt;
            g_rootsHere = here ? std::min(g_rootsHere + 1, 1000) : 0;
            if (!here) Add(kEarly);
            break;
        }
    }
    const bool drawnBefore = pick.mark >= 0 && g_marks[pick.mark].seq <= g_lastRootSeq && newest > g_marks[pick.mark].seq;
    const bool ask = !g_rootSeq || (g_rootGuess && pick.mark >= 0 && g_marks[pick.mark].seq != g_rootSeq);
    if (ask && !left && !pick.doubt && (pick.mark < 0 ? pick.loose : drawnBefore)) {
        // A weapon's lists go first, or the frame is drawn from the camera write the last one was drawn from. The arms' are recorded by
        // now, and what they are drawn from is written: they are read ahead. The place is the one as many camera writes back as the last
        // ones, or, where the game records nothing before the Present, the only one that was not drawn yet. Else a later frame's may be
        // taken for this one's.
        struct Ahead {
            Ref ref;
            int mark = -1, n = 0;
        };
        static std::vector<Ahead> said;
        static std::vector<MarkHits> hits;
        said.clear(), hits.clear();
        int only = -1, older = 0;
        bool two = false;
        RootPick lagged, single, same;
        const uint32_t next = g_rootRefNext.load(std::memory_order_relaxed);
        for (uint32_t k = 0, stale = 0; k < kRootRefs && k < next && stale < 32; ++k) {
            const RootRef& r = g_rootRefs[(next - 1 - k) % kRootRefs];
            const uint64_t what = r.what.load(std::memory_order_acquire);
            if (what >> 16 != g_frameAt) {
                ++stale;
                continue;
            }
            const Ref ref{r.va.load(std::memory_order_relaxed), static_cast<uint16_t>(what & 0xFFFF)};
            if (const auto had = std::find_if(said.begin(), said.end(), [&](const Ahead& x) { return x.ref.va == ref.va; }); had != said.end()) {
                ++had->n;
                continue;
            }
            if (said.size() >= 96) continue;
            RootPick one;
            FindRoot(ref, &one);
            said.push_back({ref, one.mark, 1});
            if (one.mark < 0) continue;
            const uint64_t seq = g_marks[one.mark].seq;
            if (seq <= g_lastRootSeq) {
                if (seq == g_lastRootSeq && same.mark < 0) same = one;
                continue;
            }
            if (g_marks[one.mark].frame + g_lag == g_frameKick && lagged.mark < 0) lagged = one;
            two |= only >= 0 && only != one.mark;
            if (only < 0) only = one.mark, single = one;
        }
        for (const Ahead& x : said) Hit(&hits, x.mark, x.n);
        for (const MarkHits& h : hits)
            if (h.seq == g_lastRootSeq) older = h.n;
        const RootPick* ahead = nullptr;
        if (lagged.mark >= 0) ahead = &lagged;
        else if (single.mark >= 0 && !two && g_rootsHere >= 60 && g_lastRooted && g_lastRootSeq) ahead = &single;
        // All of it where the last frame was, as many as that one had there: drawn from the same camera write once more. (A few of
        // them would be what that frame left in the ring.)
        else if (single.mark < 0 && same.mark >= 0 && (newest == g_lastRootSeq || (older * 2 > g_usualHits && g_rootsHere >= 60))) ahead = &same, again = true;
        if (ahead) {
            const Space space = pick.space;
            const bool loose = pick.loose;
            pick = *ahead;
            pick.loose = loose;
            if (loose) pick.space = space;
            Add(kAhead);
            for (const Ahead& x : said)
                if (x.mark == pick.mark) readAhead.push_back(x.ref);
        } else {
            g_frameOlder |= !hits.empty();  // the game may have begun to draw as many writes back as that: the newest is no guess then
            // The weapon itself says it: its bones lie where a snapshot has them, at one write and at no other.
            float cost[kNearMarks];
            if (pick.loose && FitLoose(lists, n, cost) > 0) {
                const int most = std::min(g_marksN, kNearMarks);
                int best = 0;
                for (int m = 1; m < most; ++m)
                    if (cost[m] < cost[best]) best = m;
                float second = 1e30f;
                for (int m = 0; m < most; ++m) {
                    if (Close(g_marks[m].world, g_marks[best].world, F2OfDeg(0.2f), 0.03f)) {  // (an AC that stands was there at several)
                        if (g_marks[m].frame + g_lag == g_frameKick && cost[m] <= cost[best] + 0.03f) best = m;
                        continue;
                    }
                    second = std::min(second, cost[m]);
                }
                if ((cost[best] < 0.03f && second > cost[best] + 0.03f) || (cost[best] < 0.25f && second > 3 * cost[best] + 0.2f)) {
                    pick.mark = best;
                    pick.v = Mul(TurnOf(pick.space, g_foundTurn), g_marks[best].world);
                    pick.any = pick.exact = true;
                    pick.alone = false;
                    guess = again = true;
                    Add(kByWeapon);
                }
            }
        }
    }
    auto root = [&](const Xf& v, const Mark& m) {
        if (g_rootSeq) g_frameChosen = false, g_frameArms = nullptr, g_frameMovesN = 0;  // the first lists had only an older one
        g_frameRooted = true;
        g_frameRoot = v;
        g_rootSeq = m.seq;
        g_rootFrame = m.frame;
        g_rootGuess = guess;
        // (Only from an AC that moves: where one stands it was at several writes, and any of them would do.)
        if (pick.alone && pick.exact && g_frameKick >= m.frame && g_frameKick - m.frame < 4) g_lagHere = static_cast<int>(g_frameKick - m.frame);
    };
    // The write it is drawn from has no place among them (that could not be read): the palette lies near one beside it or between
    // two. The place is the palette's own; the number is as many back as the last ones were.
    if (pick.mark >= 0 && !pick.exact && !g_rootSeq && g_frameKick - g_lag > g_lastRootFrame) {
        const uint64_t want = g_frameKick - g_lag;
        int before = -1;
        bool gone = g_marksN > 0 && g_marks[0].frame > want;
        for (int k = 0; k < g_marksN && gone; ++k) {
            gone = g_marks[k].frame != want;
            if (before < 0 && g_marks[k].frame < want) before = k;
        }
        if (gone && before >= 0 && before - pick.mark <= 1 && pick.mark - before <= 1) {
            root(pick.v, Mark{want, g_marks[before].seq, g_marks[before].world});
            pick.mark = before;
        }
    }
    if (pick.mark >= 0) {
        g_unmarked = 0;
        // Of a write that was drawn before: what an earlier frame left in the ring. (The same again only when there is no newer, or
        // when all of the frame is there.)
        const uint64_t seq = g_marks[pick.mark].seq;
        if (g_rootSeq == seq) {
            g_rootGuess &= guess;
        } else if (seq > g_lastRootSeq || again || (seq == g_lastRootSeq && newest == seq)) {
            if (seq > g_rootSeq || (g_rootGuess && !guess)) root(pick.v, g_marks[pick.mark]);
        } else if (!g_rootSeq) {
            g_frameOlder = true;
        }
    } else {
        if (pick.unmarked && !g_frameRooted) g_unmarked = std::min(g_unmarked + 1, kUnmarkedFrames);
        if (pick.any && !g_frameRooted && !pick.doubt) {
            g_frameRooted = true;
            g_frameRoot = pick.v;
        }
    }
    if (g_frameRooted) {
        for (unsigned i = 0; i < n && !g_frameWhole; ++i)
            for (const Ref& r : lists[i]->refs)
                if (!g_frameWhole) FindPose(r);
        for (const Ref& r : readAhead) {
            if (g_frameWhole) break;
            FindPose(r);
            // (It may be half written yet: that it does not lie right says nothing.)
            if (Asked& a = g_asked[r.palette]; a.at == g_frameAt && !a.good) a = Asked{g_frameAt};
        }
        if (g_frameWhole && !g_unchecked.empty()) {
            for (const Ref& r : g_unchecked) FindPose(r, false);
            g_unchecked.clear();
        }
        if (g_whole.on && !left) SeeParts(lists, n);
        return;
    }
    if (left || (!pick.loose && !pick.doubt && !(g_whole.on && pick.stray))) return;
    // A weapon or the head alone. When one camera write came since the last frame, it is that one's. (Not when a part of this frame
    // stood at an older one: then the game may have begun to draw a frame behind its camera, and the newest would be wrong.)
    if (!pick.doubt && !g_frameOlder && g_lastRootSeq && pick.space != Space::Count && g_marksN >= 2 && newest > g_lastRootSeq && g_marks[1].seq <= g_lastRootSeq) {
        guess = true, pick.alone = false;
        root(Mul(TurnOf(pick.space, g_foundTurn), g_marks[0].world), g_marks[0]);
        if (g_whole.on) SeeParts(lists, n);
        return;
    }
    // An AC that hardly moves: whichever of the last writes it is, the place is right to the hand's breadth.
    if (!pick.doubt && g_lastRootSeq && pick.space != Space::Count && g_marksN >= 3) {
        int at = 0;
        bool near_ = true;
        for (int k = 1; k < 3; ++k) near_ &= Close(g_marks[k].world, g_marks[0].world, F2OfDeg(1.0f), 0.15f);
        for (int k = 0; k < 3; ++k)
            if (g_marks[k].frame + g_lag == g_frameKick) at = k;
        if (near_) {
            guess = true, pick.alone = false;
            root(Mul(TurnOf(pick.space, g_foundTurn), g_marks[at].world), g_marks[at]);
            if (g_whole.on) SeeParts(lists, n);
            return;
        }
    }
    // While the player's arms are on, the game's are no way out: the place is a palette's own, when one stands near where the AC should
    // be (a frame drawn between two camera writes), or else that place itself. It is a frame's way off at the most, and the first
    // palette that knows better corrects it for the rest of the frame.
    if (Mark m; g_whole.on && ExpectedPlace(&m)) {
        const Space space = pick.space != Space::Count ? pick.space : g_placeSpace;
        if (space != Space::Count) {
            guess = true, pick.alone = false;
            root(pick.stray ? pick.strayV : Mul(TurnOf(space, g_foundTurn), m.world), m);
            Add(kCarriedOn);
            SeeParts(lists, n);
            return;
        }
    }
    // Where the AC is drawn is not known. Without the camera writes' places nothing of the frame is written; with them the lists that
    // come later say it, and only the parts in these ones stay the game's.
    if (pick.doubt || g_marksN < 4) g_frameLeave = true;
    else g_listLeave = true;
    Add(kUnsure);
    if (pick.doubt) Add(kUnsureDoubt);
    else if (g_frameOlder) Add(kUnsureOlder);
}

bool Tried(uint64_t va) { return std::find(g_frameTried.begin(), g_frameTried.end(), va) != g_frameTried.end(); }

void Note(uint16_t palette, const Stand& s, bool ours) {
    PaletteDiag& d = g_diags[palette];
    if (s.whose == Whose::Else || s.whose == Whose::Before) {
        ++d.elsewhere;
        return;
    }
    if (!ours) {
        ++d.other;
        return;
    }
    ++(s.fit.Exact() ? d.exact : s.fit.ok || s.fit.rough ? d.near_ : d.none);
    if (s.fit.Score() <= d.score) return;
    d.score = s.fit.Score();
    const Pose& p = *g_latched[s.k].pose;
    d.speed = std::min(p.speed, 9999.0f);
    d.turn = std::min(p.turn, 9999.0f);
    d.offV = s.fit.offV;
    d.offDeg = s.fit.offDeg;
    d.offWay = s.offWay;
    d.snapshot = s.k;
    d.of = g_latchedN;
    d.byRoot = s.byRoot;
    std::copy(std::begin(s.fit.eachM), std::end(s.fit.eachM), d.m);
    std::copy(std::begin(s.fit.eachDeg), std::end(s.fit.eachDeg), d.deg);
}

// Whether a palette was learned right: asked in every frame whose pose is known, of each palette once, before anything is
// shown and as long as it is. The arms' palette with both hands says which pose that is (every entry of it lies on its
// bone); then each other one must lie on it as well, some times over, or it is learned again. Wrong: an entry on another
// bone than its own, or a bind taken from another moment's pose. One frame may be our own mistake (a pose read half); some
// in a row are not. g_writeLock held.
constexpr int kUnprovedMost = 1800;  // frames without one proof of the arms (one in which a snapshot nearly was it counts for four)
enum class Proof : uint8_t { Right, Open, Wrong };
// What the arms' list, the switches and the log go by, from its entries' bones.
void Describe(Known* k, const Skel& skel, const Pose& p) {
    k->part = NamePart(k->l, skel.groups);
    SetReach(&k->l, skel.parents, skel.groups.arm, skel.groups.head, p);
    k->head = k->part.Head();
    k->arms = false;
    k->hands = 0;
    for (int b : k->l.bone) k->arms |= b >= 0 && b < static_cast<int>(skel.groups.upper.size()) && skel.groups.upper[b];
    if (k->part.leg > 2 && k->part.leg > 3 * (k->part.arm + k->part.head)) k->arms = false;  // the legs, whatever an entry of theirs did like the chest
    if (k->l.nBones >= 4)  // the arms themselves: what a hand holds has its bone or two as well
        for (int b : k->l.bone) k->hands |= b >= 0 && b < static_cast<int>(skel.groups.hand.size()) ? skel.groups.hand[b] : 0;
    k->ready = k->l.Counted(How::None) * 8 <= k->l.count;
    k->minor = k->l.count <= 2;
    std::vector<int16_t> its;
    bool upper = k->arms, left = false, right = false;
    for (int b : k->l.bone) {
        if (b < 0 || b >= static_cast<int>(skel.groups.upper.size()) || std::find(its.begin(), its.end(), b) != its.end()) continue;
        its.push_back(static_cast<int16_t>(b));
        upper &= skel.groups.upper[b] && !(b < static_cast<int>(skel.groups.head.size()) && skel.groups.head[b]);
        const uint8_t arm = b < static_cast<int>(skel.groups.arm.size()) ? skel.groups.arm[b] : 0;
        left |= arm == 1, right |= arm == 2;
    }
    k->l.held = upper && !its.empty() && its.size() <= 3;
    k->side = !k->l.held || left == right ? 0 : left ? 1 : 2;
    for (int side = 0; side < 2; ++side) {
        k->palm[side] = -1;
        for (int i = k->l.count - 1; i >= 0; --i)
            if (k->l.bone[i] >= 0 && k->l.bone[i] == skel.groups.palm[side] && (k->l.how[i] == How::Sure || k->l.how[i] == How::Rest)) k->palm[side] = static_cast<int16_t>(i);
    }
}
// The Hand's entry that a finger's is written by: both as this frame has them, so neither the finger's name nor its bend has to
// be known. -1: no finger, no such entry, or the answer bends that hand's fingers itself.
int ByHand(const Known& k, const Skel& skel, const Moves& m, int bone) {
    if (bone < 0 || bone >= static_cast<int>(skel.groups.finger.size()) || !skel.groups.finger[bone]) return -1;
    const int side = skel.groups.finger[bone] - 1;
    return bone == skel.groups.palm[side] || (m.curled >> side & 1) ? -1 : k.palm[side];
}

// `known` may become another: entries renamed.
template <class EntryOf>
Proof Prove(uint16_t palette, const Known** known, int k, const Fit& fit, const Xf& v, const Moves* moves, EntryOf entry) {
    std::atomic<int>&wrong = g_wrongBones[palette], &proofs = g_proofs[palette];
    if (wrong.load(std::memory_order_relaxed) >= kUnlearn) return Proof::Wrong;
    const Learned& l = (*known)->l;
    const bool hands = (*known)->hands == 3, strict = (*known)->strict;
    Asked& a = g_asked[palette];
    if (a.at != g_frameAt) a = Asked{g_frameAt};  // (the last frame's verdict: Settle)
    const bool proven = proofs.load(std::memory_order_relaxed) >= kProofs;
    auto now = [&] { return proofs.load(std::memory_order_relaxed) >= kProofs || !g_armsKnown.load(std::memory_order_relaxed) ? Proof::Right : Proof::Open; };
    auto at = [&](int i) { return Unpack(entry(i), l.layout); };
    if (!hands && std::none_of(l.bone.begin(), l.bone.end(), [&](int b) { return b >= 0 && b < moves->n && moves->on[b]; })) {
        // Nothing of it is written with this answer (the chest left to the game, one arm alone): it holds nobody up. Whether it
        // lies right is noted all the same, for the answer that moves more.
        static const std::vector<uint8_t> all(kBones, 1);
        if (!a.good && a.tries < 6 && g_frameWhole) {
            ++a.tries;
            const Lies x = LiesOn(l, *g_frameWhole, g_frameMade ? &g_frameMeasured : nullptr, v, all.data(), kBones, at);
            if (x.seen && !x.soft && !x.off) a.good = true, proofs.fetch_add(strict, std::memory_order_relaxed);
        }
        return Proof::Right;
    }
    if (a.good || a.tries >= 6 || (!hands && !g_frameWhole)) return now();
    ++a.tries;
    static std::vector<std::pair<int, int>> to;
    to.clear();
    static uint8_t ask[kBones];  // moves->on without the fingers that are written by their hand's entry
    std::copy_n(&moves->on[0], moves->n, ask);
    const std::shared_ptr<const Skel> bones = SkelNow();
    for (int b = 0; bones && b < moves->n; ++b)
        if (ask[b] && ByHand(**known, *bones, *moves, b) >= 0) ask[b] = 0;
    auto rename = [&](const Pose& p) {
        const std::shared_ptr<const Skel> skel = SkelNow();
        if (!skel) return;
        auto* made = new Known(**known);
        Rename(&made->l, to, skel->refInv.data(), skel->parents);
        Describe(made, *skel, p);
        g_palettes[palette].store(made, std::memory_order_release);  // the one before stays (a list may still name it)
        *known = made;
        a.good = true;
    };
    // One that lay right in the drawn frames before keeps its names but for those that are wrong for certain (ReHome). The palette stays,
    // and the player's arms with it.
    auto rehome = [&](const Pose& p, const BoneSet* measured, bool sure) {
        if (!proven) return false;  // (one that never lay right was learned from a wrong pose: it is learned again)
        const std::shared_ptr<const Skel> skel = SkelNow();
        if (!skel) return false;
        Learned with = l;
        const int changed = ReHome(&with, p, measured, v, ask, moves->n, sure, at, skel->refInv.data(), skel->parents);
        if (!changed) return false;
        auto* made = new Known(**known);
        made->l = std::move(with);
        Describe(made, *skel, p);
        g_palettes[palette].store(made, std::memory_order_release);
        *known = made;
        a.good = true;
        Add(kReHomed, static_cast<uint64_t>(changed));
        return true;
    };
    if (!hands) {
        static const std::vector<uint8_t> every(kBones, 1);
        Lies x = LiesOn(l, *g_frameWhole, g_frameMade ? &g_frameMeasured : nullptr, v, ask, moves->n, at, &to);
        // What moves of it is carried with an entry beside it: then those say it.
        if (!x.seen) to.clear(), x = LiesOn(l, *g_frameWhole, g_frameMade ? &g_frameMeasured : nullptr, v, every.data(), kBones, at, &to);
        if (x.off && x.tied == x.off && (!proven || (l.held && wrong.load(std::memory_order_relaxed) + 1 >= kWrongFrames))) {
            rename(*g_frameWhole);
            return now();
        }
        // (An entry alone off its bone, once it was proven: a part with a movement of its own, a gun's recoil.)
        if (l.held && proven) {  // (what it does by itself is no doubt of whose it is; all of it on another bone, frame after frame, is one of the name)
            (x.off && x.tied == x.off ? a.bad : a.good) = true;
        } else if (x.bones || (!proven && x.off)) {
            if (rehome(*g_frameWhole, g_frameMade ? &g_frameMeasured : nullptr, true)) return now();
            a.bad = true, a.first = x.first;
        }
        else if (x.seen && !x.soft) a.good = true;
        if (a.good && !x.off) proofs.fetch_add(strict, std::memory_order_relaxed);
        return now();
    }
    // The arms': a snapshot in which all of it lies. (One that another palette fits exactly is the drawn frame's too, when this
    // one's binds are a hair off: a bind learned from a guess at the pose.)
    const Pose& p = *g_latched[k].pose;
    int first = 0, off = 0, found = 0;
    const bool exact = l.nBones >= 3 && (fit.Exact() || (fit.ok && g_framePose && g_framePose == g_latched[k].pose));
    if (exact) g_handsPose = g_latched[k].pose;
    if (exact) found = WrongBones(l, p, v, ask, moves->n, at, &first, &off);
    if (exact && !off && bones && !proven) {
        NotOfTheHand(l, p, v, bones->groups.finger, bones->groups.palm, at, &to);
        if (!to.empty()) {
            rename(p);
            return now();
        }
    }
    if (off && proven) {
        if (fit.Exact() && rehome(p, nullptr, false)) return now();  // (its pose from the next frame on)
    } else if (off) {
        const Lies x = LiesOn(l, p, nullptr, v, ask, moves->n, at, &to);
        if (x.tied == x.off) {
            rename(p);
            return now();  // (its pose from the next frame on)
        }
        if (const std::shared_ptr<const Skel> skel = SkelNow()) {
            Learned with = l;
            if (CarryFingers(&with, p, v, ask, moves->n, at, to, skel->groups.finger, skel->groups.palm)) {
                auto* made = new Known(**known);
                made->l = std::move(with);
                Rename(&made->l, to, skel->refInv.data(), skel->parents);
                Describe(made, *skel, p);
                g_palettes[palette].store(made, std::memory_order_release);
                *known = made;
                a.good = true;
                Add(kFingers);
                return now();
            }
        }
    }
    const bool whole = exact && !found && (proven ? off * 10 <= l.count : !off);
    const bool own = !whole && !proven && l.nBones >= 3 && fit.Exact();
    if (whole || proven || own) {
        auto made = std::make_shared<Pose>(p);
        const bool placed = l.space != Space::Model && l.space != Space::CamTurned && l.space != Space::CamWorld;
        if (placed) made->world = Mul(Inverse(TurnOf(l.space, g_foundTurn)), v);  // where the AC is drawn, whenever the snapshot was taken
        const std::shared_ptr<const Skel> skel = SkelNow();
        if (own) {
            g_frameOwn = std::move(made);
            g_frameOwnOf = palette;
        } else if (whole || (placed && skel)) {
            if (!whole) PoseOf(l, v, skel->parents, at, made.get(), &g_frameMeasured);
            g_frameMade = !whole;
            g_frameWhole = std::move(made);
        }
    }
    if (exact || g_frameWhole) a.tries = 6;  // (its other copies say the same: all of them stand at the frame's place)
    if (whole) {
        g_unproved = 0;
        a.good = true;
        proofs.fetch_add(strict, std::memory_order_relaxed);
    } else if (found && (!proven || fit.Exact())) {
        a.bad = true, a.first = first;
    }
    if (!whole && !proven && (g_unproved += exact ? 4 : 1) > kUnprovedMost) {  // learned from a wrong pose
        g_unproved = 0;
        wrong.store(kUnlearn, std::memory_order_relaxed);
        return Proof::Wrong;
    }
    return now();
}

// The drawn pose, from the arms' palette with both hands: before the weapons and the head are asked where they are. Or one of
// those held against it (`arms` false), whose list came before the arms' and so had nothing to be held against.
void FindPose(const Ref& ref, bool arms) {
    const Known* known = g_palettes[ref.palette].load(std::memory_order_acquire);
    if (!known || (known->hands == 3) != arms || !known->ready || !known->arms || !g_latchedN || !g_arms.load(std::memory_order_relaxed)) return;
    if (g_asked[ref.palette].at == g_frameAt && g_asked[ref.palette].tries) return;
    Xf test[4];
    if (!ReadTests(ref, known->l, test)) return;
    const Stand s = WhereIs(known->l, test);
    if (s.whose != Whose::Ours) return;
    const Moves* moves = ArmsFor(s.k);
    if (!moves || !moves->moved) return;
    const size_t floats = FloatsOf(known->l.layout), stride = known->l.stride;
    uint8_t* cpu = nullptr;
    size_t avail = 0;
    if (!nsprobe::UploadCpu(ref.va, &cpu, &avail) || !cpu) return;
    const Written* w = g_ledger.Find(ref.va);
    alignas(16) static float m[16];
    Prove(ref.palette, &known, s.k, s.fit, s.v, moves, [&](int i) -> const float* {
        if (!StreamRead(m, cpu + static_cast<size_t>(i) * stride, floats * 4)) std::memset(m, 0, sizeof(m));
        for (size_t k = 0; w && w->floats == floats && k < w->entry.size(); ++k)
            if (w->entry[k] == i && std::memcmp(m, w->ours.data() + k * floats, floats * 4) == 0) std::memcpy(m, w->game.data() + k * floats, floats * 4);
        return m;
    });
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
    // One of the player's body that keeps the game's bones in this frame.
    auto cannot = [&](Tally why, const char* text) {
        Add(why);
        if (!wantArms || !writing) return;
        if (known->minor || (known->tail && g_whole.on)) {
            if (g_whole.on) Add(kMinor);
            ++g_diags[ref.palette].cannot;
            return;
        }
        // One that was found while the player's arms are on and was not written yet: the game's until it can be, as it was drawn all
        // the time. To take the arms off for it would be a flash.
        if (g_whole.on && g_partsLast.any() && !g_partsLast.test(static_cast<size_t>(ref.palette))) {
            Add(kJoins);
            ++g_diags[ref.palette].cannot;
            return;
        }
        g_partsFailed.set(static_cast<size_t>(ref.palette));
        ++g_frame.cannot;
        g_frame.why = g_diags[ref.palette].why = text;
        ++g_diags[ref.palette].cannot;
        if (g_whole.on) g_frameLeft = true;
    };
    uint8_t* cpu = nullptr;
    size_t avail = 0;
    if (!nsprobe::UploadCpu(va, &cpu, &avail) || !cpu) {
        // In the GPU's own memory: the copy that fills it is the place to write. From the next frame on the copy
        // itself names the palette (OnEvent, kPalCopyBuffer), on the list that copies, before that is submitted.
        // But first whose it is: other passes draw the same meshes with something else bound there (run67: two draws in a frame, of
        // any of the parts, and the body waited for them for ever). A palette is built for every frame, so what no copy has filled
        // for this one is none.
        if (!writing) return;
        Copied c;
        if (!CopyOf(va, &c) || present - c.present > 2) {
            Add(kForeign);
            ++g_diags[ref.palette].foreign;
            return;
        }
        const uint64_t src = c.src + (va - c.dst);
        const Written* done = g_ledger.Find(src);
        if ((done && done->present == present) || Tried(src)) {
            Add(kAlready);
        } else if (!nsprobe::UploadCpu(src, &cpu, &avail) || !cpu) {
            return cannot(kNotUpload, "a palette is filled from memory that cannot be read");
        } else {
            Xf test[4];
            if (!g_latchedN || !ReadTests({src, ref.palette}, l, test) || WhereIs(l, test).whose != Whose::Ours) {
                Add(kForeign);
                ++g_diags[ref.palette].foreign;
                return;
            }
            cannot(kLate, "the copy that fills a palette was submitted already");
        }
        g_placeMet[ref.met].store(present, std::memory_order_relaxed);
        RememberGpuHome(va, ref.palette);
        if (!known->minor) RememberCopy(c.bytes, va - c.dst, ref.palette);
        return;
    }
    const size_t floats = FloatsOf(l.layout), bytes = floats * 4;
    if (l.count < 1 || static_cast<size_t>(l.count - 1) * l.stride + bytes > avail) {
        Add(kFault);
        return;
    }
    Written* before = g_ledger.Find(va);
    if (writing && ((before && before->present == present) || Tried(va))) {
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
    if (g_frameLeave || g_listLeave) {  // not certain where the AC is drawn: all of the frame stays the game's, or these lists
        if (ours) PutBack(cpu, l.stride, *before);
        if (known->arms) ++g_frame.cannot, g_frame.why = "where the AC is drawn is not certain";
        if (known->arms && !known->minor) g_partsFailed.set(static_cast<size_t>(ref.palette));
        if (known->arms && g_listLeave) g_frameTried.push_back(va);  // a list that is submitted may be read: not later either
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

    // Whose it is, and where the AC stands in it.
    if (!g_latchedN) return cannot(kNoPose, "no snapshot of the pose");
    Xf test[4];
    for (int k = 0; k < l.nTests; ++k) test[k] = Unpack(entry(l.tests[k]), l.layout);
    if (fault) return cannot(kFault, "a palette cannot be read");
    Stand stand = WhereIs(l, test);
    if (stand.whose == Whose::Ours && l.rooted && !StillFit(l, *g_latched[stand.k].pose, stand.v, [&](int i) { return Unpack(entry(i), l.layout); }, StandsStill))
        stand.whose = Whose::Else;  // another part's: that begins with the root as well
    if (const OwnPart& own = g_ownParts[ref.palette]; stand.whose == Whose::Ours && own.at == g_frameAt && own.cost < stand.cost && !Same(own.e, test[0])) {
        Add(kOther);  // (nor put back: the last frame's, as that frame drew them)
        return;
    }
    Note(ref.palette, stand, stand.whose == Whose::Ours);
    if (known->l.held && known->side && !known->minor && ref.pass == static_cast<uint8_t>(Pass::View) && !known->tail && (stand.held || (stand.sure && stand.cost < kHeldNear)))
        g_heldNow[known->side - 1] |= 1, g_heldWho[known->side - 1] = ref.palette;
    // The last frame's bones, for the motion vectors: as that frame drew them, when they still lie there; built again by the game, they
    // get that frame's arms.
    const bool before_ = stand.whose == Whose::Before && g_whole.on;
    if (before_ && (ours || !g_lastArms.pose || !wantArms || !known->ready || g_proofs[ref.palette].load(std::memory_order_relaxed) < kProofs)) {
        Add(ours ? kLastKept : kLastLeft);
        return;
    }
    if (stand.whose != Whose::Ours && !before_) {
        // Another AC with the same part (the same mesh, so the same draw) keeps its arms; or something else lies there.
        Add(stand.whose == Whose::Other ? kOther : kElse);
        if (ours) PutBack(cpu, l.stride, *before);
        return;
    }
    // Seen: the player's own bones lie there. (Something else at the place of a part that is not drawn now is nothing of theirs: run72
    // counted every frame as some of both, while a gun was out of the picture.)
    if (wantArms && !known->minor && !known->tail && !before_) g_partsSeen.set(static_cast<size_t>(ref.palette));
    const int k = stand.k;
    const Fit& fit = stand.fit;
    const Xf v = stand.v;
    Add(static_cast<Tally>(kPose0 + std::min(k, 3)));
    if (stand.byRoot) Add(kByRoot);
    if (!fit.ok) Add(fit.rough ? kRough : kNoPose);
    g_placeMet[ref.met].store(present, std::memory_order_relaxed);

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
    if (before_) {
        moves = &g_lastArms.moves;
        head = false;
    } else if (wantArms) {
        g_asking = &l;
        moves = ArmsFor(k);
        if (!moves || moves->moved == 0) {
            cannot(kNoArms, "the VRIK body gives no arms");
            moves = nullptr;
        } else if (const Proof proof = known->ready ? Prove(ref.palette, &known, k, fit, v, moves, entry) : Proof::Open; proof != Proof::Right) {
            g_frame.arms |= known->hands == 3;
            if (proof == Proof::Open && known->ready && !g_frameWhole && g_unchecked.size() < 64) g_unchecked.push_back(ref);
            if (proof == Proof::Open && (!known->ready || (g_frameWhole && !g_frameMade && known->hands != 3)) && g_stuckAt[ref.palette] != present) {
                g_stuckAt[ref.palette] = present;
                if (++g_stuck[ref.palette] >= kStuckMost) {
                    g_stuck[ref.palette] = 0;
                    g_wrongBones[ref.palette].store(kUnlearn + kStuckMark, std::memory_order_relaxed);
                    Add(kAgain);
                }
            }
            cannot(kWaits, proof == Proof::Wrong ? "an entry of a palette does not lie where its bone is: it is learned again"
                           : known->ready        ? "a palette is not checked against the arms' pose yet"
                                                 : "a palette's bones are not all known yet");
        } else {
            ++g_frame.can;
            g_stuck[ref.palette] = 0;
            g_frame.hands |= known->hands;
            g_frame.head |= known->head;
            g_frame.arms |= known->hands == 3;
            ++g_diags[ref.palette].could;
            if (!g_whole.on) g_frameTried.push_back(va);
        }
        if (moves && g_whole.on && known->part.leg > 2) {  // (in run62 and run63 no part of the player's body had even one)
            g_legStop.store(ref.palette + 1, std::memory_order_relaxed);
            BodyOff(kLegStopText);
        }
        if (!g_whole.on) moves = nullptr;  // tried, not written
    }
    if (!moves && !head) {
        if (ours) PutBack(cpu, l.stride, *before);  // nothing to pose this time: the game's own bones again
        return;
    }

    // All the new entries first, then the writes: an entry that cannot be written leaves the palette whole.
    if (before_) known = NamesBefore(ref.palette, known);
    const Learned& now = known->l;  // (Prove may have renamed entries)
    static std::vector<std::pair<int, Xf>> out;
    out.clear();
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
        // Every entry goes to its bone, also where more than one fits it so far (NameBones says which is the likeliest). Its bind,
        // the player's bone and the AC's place are all there is to it: nothing of any snapshot, which may be of another moment,
        // with the game's arms (and their lengths) elsewhere.
        const std::shared_ptr<const Skel> skel = known->palm[0] >= 0 || known->palm[1] >= 0 ? SkelNow() : nullptr;
        for (int i = 0; i < l.count && stand.held; ++i) {
            const Xf was = Unpack(entry(i), l.layout);
            const HeldAt h = HeldOn(now, i, was);
            const Moves& to = h.last ? g_lastArms.moves : *moves;
            if (!h.ok || (h.last && !g_lastArms.wrote)) continue;  // (an entry nothing uses)
            // By the bone the arms' palette has, when the answer leaves its own bone on that one as it is drawn (a gun in the hand); else, a
            // wrist that palette does not say, by its own, placed as the last snapshot has it.
            const int own = now.bone[i];
            int with = h.carrier < to.n && to.on[h.carrier] ? h.carrier : own;
            if (with != own && own < to.n && to.on[own] &&
                !Close(Mul(to.to[own], Inverse(to.to[with])), Mul(h.pose->model[own], Inverse(h.pose->model[with])), F2OfDeg(1.5f), 0.03f))
                with = own;
            if (with >= to.n || !to.on[with]) continue;
            const Xf& root = h.last ? g_lastArms.root : g_frameRoot;
            out.push_back({i, Mul(Mul(was, Inverse(Mul(h.pose->model[with], root))), Mul(to.to[with], root))});
        }
        for (int i = 0; i < l.count && !stand.held; ++i) {
            const int b = now.bone[i];
            if (b < 0 || b >= moves->n || !moves->on[b]) continue;
            const Xf was = Unpack(entry(i), l.layout);  // read in any case: the ledger keeps the game's bytes
            const int with = now.how[i] == How::Loose ? now.anchor[i] : skel ? ByHand(*known, *skel, *moves, b) : -1;
            if ((now.how[i] == How::Loose || with >= 0) && !RigidAxes(was)) continue;  // (an entry nothing uses)
            if (with < 0) {
                out.push_back({i, PlaceEntry(now.ib[i], moves->to[b], v)});
                continue;
            }
            // One with a movement of its own on that bone keeps it: the bone as drawn is in the palette itself.
            const Xf drawn = Mul(Inverse(now.ib[with]), Unpack(entry(with), l.layout));
            out.push_back({i, Mul(Mul(was, Inverse(drawn)), Mul(moves->to[now.bone[with]], v))});
        }
    }
    for (const auto& o : out) fault |= !Writable(o.second);
    if (fault) return cannot(kFault, "a palette cannot be read, or an entry of it is not sane");
    if (out.empty()) {
        if (ours) PutBack(cpu, l.stride, *before);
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
    if (moves && before_) {
        Add(kLastMade);
    } else if (moves) {
        g_frameWrote = true;
        NoteWritten(ref.palette, present, known);
        if (!known->minor) g_partsWrote.set(static_cast<size_t>(ref.palette));
        if (known->hands == 3 && !before_) {
            g_armsAt.store(present, std::memory_order_relaxed);
            // Every frame they are written in, also one that has no pose from them (Prove leaves without one where it gives an entry
            // another name): else the frame after it takes the arms of an older one for this one's. Then the nearest snapshot is the pose.
            if (!g_thisArms.wrote) {
                g_thisArms.root = g_frameRooted ? g_frameRoot : v;
                g_thisArms.moves = *moves;
                g_thisArms.at = present;
            }
            if (!g_thisArms.wrote || (!g_thisArms.whole && g_frameWhole)) {
                g_thisArms.whole = g_frameWhole != nullptr;
                g_thisArms.pose = g_frameWhole ? g_frameWhole : g_latched[k].pose;
                g_thisArms.made = g_frameWhole && g_frameMade;
                g_thisArms.measured = g_frameMeasured;
            }
            g_thisArms.wrote = true;
        }
        if (known->l.held && known->side && !known->minor && ref.pass == static_cast<uint8_t>(Pass::View)) g_heldNow[known->side - 1] |= before_ ? 0 : 2;
        ++g_diags[ref.palette].wrote;
    }
    Add(kWritten);
    Add(kEntries, out.size());
}

// ---- The detours' side --------------------------------------------------------------------------------------------------------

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

struct DrawRec {
    const ListState* list = nullptr;
    uint32_t present = 0, firstGrab = 0, grabs = 0;  // when it was recorded; its buffers in Evidence::grabs
    uint64_t id = 0, ib = 0;
    uint32_t a = 0, b = 0, c = 0;
    uint8_t kind = 0;  // 0 indexed, 1 not indexed, 2 dispatch
    Pass pass = Pass::Unknown;
    const nstereo::RootLayout* layout = nullptr;  // its root signature's
    RootArg args[kRoots];
};
SRWLOCK g_recLock = SRWLOCK_INIT;
std::vector<DrawRec> g_recs;  // recorded, their lists not submitted yet

// What a frame's draws read, as it was when their lists were submitted: complete by then, and not built over yet, however
// late the finder's thread comes to look at it.
struct Grab {
    Place place;
    uint8_t kind = kNone;
    uint64_t va = 0, from = 0;  // where the draw has it; where the bytes are (a copy's source; 0: in the GPU's own memory)
    uint32_t size = 0, stride = 0, start = 0, bytes = 0;
    size_t at = 0;              // in Evidence::data
};
constexpr size_t kGrabMost = 768u << 10;  // bytes in a frame
struct Evidence {
    std::vector<DrawRec> recs;
    std::vector<Grab> grabs;
    std::vector<__m128i> data;
    size_t used = 0;
    std::shared_ptr<const Pose> pose;  // g_frameWhole
    bool asked = false, exact = false; // there was a palette with both hands; its pose is a snapshot
    int own = -1;                      // the pose is that palette's alone (g_frameOwn)
    Shot shots[kTry];                  // the newest snapshots then
    int nShots = 0;
    void Clear() {
        recs.clear();
        grabs.clear();
        used = 0;
        pose = nullptr;
        asked = exact = false;
        own = -1;
        for (Shot& s : shots) s = Shot{};
        nShots = 0;
    }
};
SRWLOCK g_grabLock = SRWLOCK_INIT;
Evidence g_taken, g_job;  // g_grabLock; the finder's while g_jobBusy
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
    r.list = s;
    r.present = now;
    r.id = id;
    r.ib = kind == 0 ? s->ib : s->pso;
    r.a = a, r.b = b, r.c = c;
    r.kind = static_cast<uint8_t>(kind);
    r.pass = s->pass;
    r.layout = (kind == 2 ? s->cmpSig : s->gfxSig).layout;
    std::copy(std::begin(kind == 2 ? s->cmp : s->gfx), std::end(kind == 2 ? s->cmp : s->gfx), std::begin(r.args));
    Exclusive lock(&g_recLock);
    if (g_recs.size() < kDrawsPerFrame) g_recs.push_back(r);
}

// One buffer of a draw. False: no room left in this frame. g_grabLock held.
bool GrabBuffer(const Place& place, uint8_t kind, uint64_t va, uint32_t size, uint32_t stride) {
    static std::unordered_map<uint64_t, uint32_t> cursor;  // a big buffer -> where its next look starts
    Evidence& t = g_taken;
    Grab g;
    g.place = place;
    g.kind = kind;
    g.va = g.from = va;
    g.size = size;
    g.stride = stride;
    uint8_t* cpu = nullptr;
    size_t avail = 0;
    if (kind == kUav) g.from = 0;
    else if (!nsprobe::UploadCpu(va, &cpu, &avail) || !cpu) {
        g.from = CopySource(va);
        if (g.from && (!nsprobe::UploadCpu(g.from, &cpu, &avail) || !cpu)) g.from = 0;
    }
    if (!g.from) {
        t.grabs.push_back(g);
        return true;
    }
    size_t bytes = size ? std::min<size_t>(size, avail) : avail;
    if (size && bytes > kReadBytes) {
        // A big buffer (all the scene's bones in one?): a window that moves on at each look.
        if (cursor.size() > 8192) cursor.clear();
        uint32_t& c = cursor[va];
        g.start = c < bytes - 48 ? c : 0;
        c = g.start + kReadBytes / 2 >= bytes ? 0 : g.start + static_cast<uint32_t>(kReadBytes / 2);
    }
    bytes = std::min(bytes - g.start, kReadBytes) & ~size_t{15};
    if (bytes < 48) return true;
    g.bytes = static_cast<uint32_t>(bytes);
    for (const Grab& o : t.grabs)  // bound by another draw as well
        if (o.from == g.from && o.start == g.start && o.bytes >= g.bytes) {
            g.at = o.at;
            t.grabs.push_back(g);
            return true;
        }
    if ((t.used + bytes) > kGrabMost) return false;
    if (t.data.size() < kGrabMost / 16) t.data.resize(kGrabMost / 16);
    g.at = t.used;
    if (!StreamRead(reinterpret_cast<uint8_t*>(t.data.data()) + g.at, cpu + g.start, bytes)) return true;
    t.used += bytes;
    t.grabs.push_back(g);
    return true;
}

// The buffers of the draws in the lists about to be submitted, before anything of ours is written into them.
void TakeDraws(unsigned n, ID3D12CommandList* const* lists) {
    static std::vector<DrawRec> mine;
    static std::vector<uint64_t> tables;
    const uint32_t present = g_present.load(std::memory_order_relaxed);
    Exclusive lock(&g_grabLock);
    mine.clear();
    {
        Exclusive recs(&g_recLock);
        if (g_recs.empty()) return;
        std::erase_if(g_recs, [&](const DrawRec& r) {
            bool in = false;
            for (unsigned i = 0; i < n && !in; ++i) in = lists[i] && FindList(lists[i]) == r.list;
            if (in) mine.push_back(r);
            return in || present - r.present > 4;
        });
    }
    tables.clear();
    for (const DrawRec& r : mine)
        for (const RootArg& a : r.args)
            if (a.va && a.kind == kTable) tables.push_back(a.va);
    std::sort(tables.begin(), tables.end());
    for (DrawRec& r : mine) {
        r.firstGrab = static_cast<uint32_t>(g_taken.grabs.size());
        bool room = true;
        for (int root = 0; root < kRoots && room; ++root) {
            const RootArg& a = r.args[root];
            if (!a.va || a.kind == kNone) continue;
            Place p;
            p.id = r.id;
            p.kind = a.kind;
            p.root = static_cast<uint8_t>(root);
            p.compute = r.kind == 2;
            if (a.kind != kTable) {
                room = GrabBuffer(p, a.kind, a.va, 0, 0);
                continue;
            }
            // Its root signature says how long it is and which of it are constant buffers. (Reading past a table's end
            // finds the next draw's: run62 took a full-screen triangle for a draw with the AC's legs.)
            uint32_t slots = kTableSlots;
            const nstereo::TableLayout* t = nullptr;
            if (r.layout) {
                if (static_cast<size_t>(root) >= r.layout->params.size()) continue;
                t = &r.layout->params[root];
                slots = std::min(t->size, t->size == nstereo::kToTheEnd ? uint32_t{kTableSlots} : kMostSlots);
            } else {  // not known: it ends where the next one bound begins, at the latest
                const auto next = std::upper_bound(tables.begin(), tables.end(), a.va);
                const Heap* h = HeapOf(a.va, true);
                if (h && next != tables.end()) slots = static_cast<uint32_t>(std::min<uint64_t>(slots, (*next - a.va) / h->inc));
            }
            for (uint32_t k = 0; k < slots && room; ++k) {
                bool cbv = false;
                if (t)
                    for (const auto& s : t->cbvs) cbv |= k >= s.first && k - s.first < s.count;
                const DescView d = TableDesc(a.va, k);
                if (!d.va) continue;
                p.desc = static_cast<uint8_t>(k);
                const bool uav = !cbv && d.kind == kUav && r.kind == 2;
                if (uav || (t ? d.kind == (cbv ? kCbv : kSrv) : d.kind == kCbv || d.kind == kSrv)) room = GrabBuffer(p, d.kind, d.va, d.size, d.stride);
            }
        }
        if (!room) {
            g_taken.grabs.resize(r.firstGrab);
            SetDue(r.id, 2);
            continue;
        }
        r.grabs = static_cast<uint32_t>(g_taken.grabs.size()) - r.firstGrab;
        g_taken.recs.push_back(r);
    }
}

// A draw or dispatch. True: left out (`hide head draws`).
bool OnWork(ListState* s, int kind, uint32_t a, uint32_t b, uint32_t c) {
    const uint64_t sig = (kind == 2 ? s->cmpSig : s->gfxSig).id;
    uint64_t id = KeyId(kind == 0 ? s->ib : s->pso ^ (static_cast<uint64_t>(kind) << 60), a, kind == 2 ? b * 65537u + c : b);
    if (sig) id = (id ^ sig) * 0x9E3779B97F4A7C15ull | 1;
    const SiteTable* t = g_sites.load(std::memory_order_acquire);
    const Site* site = t ? t->Find(id) : nullptr;
    if (!site && t && kind == 0 && std::binary_search(t->meshes.begin(), t->meshes.end(), s->ib)) {
        // A draw of a mesh with a palette of ours, not looked at yet: the player's body waits until it is.
        const int at = g_due.Find(id);
        if (at >= 0 && !g_due.due[at].load(std::memory_order_relaxed))
            g_unplacedAt.store(g_present.load(std::memory_order_relaxed), std::memory_order_relaxed);
    }
    if (site) {
        if (site->head && s->pass == Pass::View && g_hideDraws.load(std::memory_order_relaxed) && g_hide.load(std::memory_order_relaxed)) {
            Add(kDrawsLeftOut);
            return true;
        }
        const RootArg* args = kind == 2 ? s->cmp : s->gfx;
        for (int i = 0; i < site->n; ++i) {
            const Bind& bind = site->bind[i];
            const RootArg& arg = args[bind.root];
            if (!arg.va || arg.kind != bind.kind) continue;
            const uint64_t base = bind.kind == kTable ? TableDesc(arg.va, bind.desc).va : arg.va;
            if (!base) continue;
            const Ref ref{base + bind.off, bind.palette, static_cast<uint8_t>(s->pass), bind.met};
            if (site->head) NoteHead(ref.va, s->pass);
            if (!s->refs.empty() && s->refs.back().va == ref.va && s->refs.back().pass == ref.pass) continue;
            if (s->refs.size() < 4096) s->refs.push_back(ref);
            Add(kRefs);
            if (const Known* k = g_palettes[bind.palette].load(std::memory_order_acquire); k && k->arms && !k->minor && (k->l.rooted || k->l.nBones >= 3))
                NoteRooted(ref.va, bind.palette);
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
        case listmirror::kPalGfxRootSig:
        case listmirror::kPalCmpRootSig: {
            const bool gfx = kind == listmirror::kPalGfxRootSig;
            Signature& sig = gfx ? s->gfxSig : s->cmpSig;
            if (a && sig.id == a) return false;  // the same one again: D3D12 keeps what is bound
            sig = {a, a ? nsreplay::RootLayoutOf(a) : nullptr};
            RootArg* args = gfx ? s->gfx : s->cmp;
            std::fill(args, args + kRoots, RootArg{});
            return false;
        }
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
            const int shapes = g_copyShapeN.load(std::memory_order_acquire);
            for (int i = 0; i < shapes; ++i) {
                if (g_copyShapes[i].bytes.load(std::memory_order_relaxed) != c || s->refs.size() >= 4096) continue;
                const uint64_t what = g_copyShapes[i].what.load(std::memory_order_relaxed);
                s->refs.push_back({b + (what >> 16), static_cast<uint16_t>(what & 0xFFFF), static_cast<uint8_t>(Pass::Unknown)});
                Add(kViaCopy);
            }
            return false;
        }
        default: return false;
    }
}

// ---- The finder ------------------------------------------------------------------------------------------------------------------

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
    bool doubted = false;  // proven, and its last looks said no
    int64_t blindSince = 0;  // a long run of the AC's, no hand known, and much of it follows nothing (0: not so)
    bool live = false;     // it followed the AC's bones in its last look at a moving AC (what an older frame left behind does not)
    int missed = 0;        // looks at its draw since, the AC moving and its very pose known, in which it was not there
    bool strict = false;   // published from looks whose very pose was known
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
    int saidNo = 0;
    int64_t saidOpen = 0;
    // Draws of a mesh of which a part is known, with no palette of their own found yet: how often they were looked at, and when last. Each
    // has the player's bones as well, for all we know. One look at a bad moment is no reason to leave one alone for seconds.
    struct Bare {
        int looks = 0;
        uint32_t at = 0;
    };
    std::unordered_map<uint64_t, Bare> bare;
    std::vector<uint64_t> partMeshes;                  // sorted: those meshes (the arms', the chest's, the weapons', the head's)
    bool OfAPart(uint64_t ib) const { return std::binary_search(partMeshes.begin(), partMeshes.end(), ib); }
    std::unordered_map<uint64_t, int> refusals;        // a draw -> how often a run of its was said not to be the AC's
    std::unordered_map<uint64_t, uint64_t> meshOf;     // an indexed draw looked at -> its index buffer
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
    int waitedForAc = 0;
    double lastRecover = -1e9;
    int pending = -1;  // a palette to publish once its first place is known
    Learned pendingLearned;
    std::vector<__m128i> buf;

    const Evidence* ev = nullptr;           // this job's
    std::shared_ptr<const Pose> poses[kTry];
    std::shared_ptr<const Pose> framePose;  // Evidence::pose, asked, exact
    std::shared_ptr<const Pose> ownPose;    // ... Evidence::own's
    bool frameAsked = false, frameExact = false;
    int strong = 0;                         // jobs with a snapshot for the pose, the AC moving, since the arms are known
    int nPoses = 0;

    // This job's: the buffers read, the addresses and tables its draws bind (where one ends, another begins).
    std::unordered_map<uint64_t, std::vector<std::pair<uint32_t, int>>> blocks;  // address -> (offset, index in `found`)
    std::vector<uint64_t> starts;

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
        for (int i = 0; i < nextPalette; ++i) {  // (kept in memory: a list being submitted may be reading one)
            g_palettes[i].store(nullptr, std::memory_order_release);
            g_wrongBones[i].store(0, std::memory_order_relaxed);
            g_proofs[i].store(0, std::memory_order_relaxed);
        }
        found.clear();
        byPlace.clear();
        gpuOnly.clear();
        uavWriter.clear();
        meshOf.clear();
        refusals.clear();
        bare.clear();
        relearned.clear();
        tails.clear();
        seen.clear();
        seenNext = 0;
        space = Space::Count;
        haveTurn = dirty = false;
        nextPalette = refused = 0;
        pending = -1;
        strong = 0;
        g_armsKnown.store(false, std::memory_order_relaxed);
        g_open.store(true, std::memory_order_relaxed);
        g_legStop.store(0, std::memory_order_relaxed);
        sweep.on = false;
        g_due.Clear();
        g_gpuHomeN.store(0, std::memory_order_release);
        g_copyShapeN.store(0, std::memory_order_release);
        Hurry hurry;
        Exclusive lock(&g_writeLock);
        g_ledger.Clear();
        g_headSince = g_lastBoth = 0;
        g_whole = Whole{};
        g_diags.clear();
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
        // Where its draws have it: two places in one draw's table are this frame's bones and the last one's, perhaps.
        std::vector<std::pair<std::string, int>> where2;
        for (const Place& p : f.places) {
            const std::string t = PlaceText(p);
            auto it = std::find_if(where2.begin(), where2.end(), [&](const auto& x) { return x.first == t; });
            if (it == where2.end()) where2.push_back({t, 1});
            else ++it->second;
        }
        std::string list;
        for (size_t i = 0; i < where2.size() && i < 8; ++i) list += (i ? "; " : "") + where2[i].first + " in " + std::to_string(where2[i].second) + " draws";
        Log("palette:   #%d is bound at: %s", f.palette, list.c_str());
        SayEntries(l);
    }

    // ---- For the detours ------------------------------------------------------------------------------------------------------

    std::unordered_map<uint64_t, int> relearned;  // by index buffer: how often a part of it was learned again
    std::unordered_map<uint64_t, int> tails;      // ... and what lies further on in its buffer, by both: the third time it is let be
    static constexpr int kBareLooks = 12;
    static uint64_t TailKey(uint64_t ib, uint32_t off) { return ib * 0x9E3779B97F4A7C15ull ^ off; }

    void Publish(Found* f, Learned&& l) {
        if (const auto again = relearned.find(f->example.ib); again != relearned.end() && again->second >= 2 && CarryRest(&l, skel->parents))
            Log("palette: entries of a part of %s follow nothing, looked at three times: carried with the ones beside them", DrawText(f->example).c_str());
        if (f->palette < 0) {
            if (nextPalette >= static_cast<int>(kMostPalettes)) return;
            f->palette = nextPalette++;
        }
        const Known* had = g_palettes[f->palette].load(std::memory_order_relaxed);
        if (g_wrongBones[f->palette].load(std::memory_order_relaxed) < kUnlearn) g_wrongBones[f->palette].store(0, std::memory_order_relaxed);
        if (!had || g_proofs[f->palette].load(std::memory_order_relaxed) < kProofs) g_proofs[f->palette].store(0, std::memory_order_relaxed);
        if (had && had->ready && g_proofs[f->palette].load(std::memory_order_relaxed) >= kProofs && had->l.count == l.count && had->l.space == l.space) {
            // It lies right in the frames that are drawn: its names stay, all of them. What a later look says was never held against a
            // drawn frame. An entry without a name goes with the one beside it.
            Learned both = had->l;
            f->publishedAt = g_present.load(std::memory_order_relaxed);
            dirty = true;
            if (!both.Counted(How::None) || !CarryRest(&both, skel->parents)) return;
            l = std::move(both);
        }
        auto* k = new Known;
        k->l = std::move(l);
        k->strict = f->strict;
        Describe(k, *skel, *poses[0]);
        const Place& at = f->examplePlace;
        k->tail = at.off >= 0x100;
        for (const auto& o : found)
            for (size_t i = 0; o && o.get() != f && i < o->places.size() && !k->tail; ++i) {
                const Place& q = o->places[i];
                k->tail = q.id == at.id && q.kind == at.kind && q.root == at.root && q.desc == at.desc && q.compute == at.compute && q.off < at.off;
            }
        g_palettes[f->palette].store(k, std::memory_order_release);  // the one before stays (a list may still name it)
        if ((k->arms && !(had && had->arms)) || (k->head && !(had && had->head))) {
            if (k->arms && !k->minor) {
                Hurry hurry;
                Exclusive lock(&g_writeLock);
                g_whole.newest = Qpc();
            }
            // The other draws of its mesh are looked at again: one may have been looked at before anything was known of it.
            for (const auto& [id, ib] : meshOf)
                if (ib == f->example.ib && f->example.kind == 0 && !Placed(id)) SetDue(id, 1);
        }
        f->publishedAt = g_present.load(std::memory_order_relaxed);
        dirty = true;
        Say(*f, *k);
    }

    static uint16_t MetSlot(const Place& p) {
        return static_cast<uint16_t>(1 + (PlaceHash{}(p) * 0x9E3779B97F4A7C15ull >> 40) % (std::size(g_placeMet) - 1));
    }
    // Whether the writer met the player's own there in the last seconds.
    static bool Met(const Place& p) {
        const uint32_t at = g_placeMet[MetSlot(p)].load(std::memory_order_relaxed);
        return at && g_present.load(std::memory_order_relaxed) - at <= 300;
    }
    bool Placed(uint64_t id) const {
        for (const auto& f : found)
            if (f)
                for (const Place& p : f->places)
                    if (p.id == id) return true;
        return false;
    }

    // Whether a draw's bones are known: a part's own palette, not only what an older frame left behind it, or one matrix of the whole.
    bool HasBones(uint64_t id) const {
        for (const auto& f : found)
            if (const Known* k = f ? KnownOf(*f) : nullptr; k && !k->tail && !k->minor)
                for (const Place& p : f->places)
                    if (p.id == id) return true;
        return false;
    }

    const Known* KnownOf(const Found& f) const {
        return f.palette >= 0 ? g_palettes[f.palette].load(std::memory_order_relaxed) : nullptr;
    }

    void RebuildSites() {
        if (!dirty) return;
        dirty = false;
        std::unordered_map<uint64_t, Site> sites;
        std::vector<uint64_t> meshes, part;
        bool both = false;
        for (const auto& f : found) both |= f && KnownOf(*f) && KnownOf(*f)->hands == 3;
        if (both && !g_armsKnown.load(std::memory_order_relaxed)) {
            // From now on the frame's pose is known: what was refused before by a guess at it is looked at again.
            strong = 0;
            for (const auto& [id, n] : refusals) SetDue(id, 1);
            refusals.clear();
        }
        g_armsKnown.store(both, std::memory_order_relaxed);
        for (const auto& f : found) {
            const Known* k = f ? KnownOf(*f) : nullptr;
            if (!k || (!k->arms && !k->head)) continue;
            for (const Place& p : f->places) {
                Site& s = sites[p.id];
                s.head = (!s.id || s.head) && k->head;
                s.id = p.id;
                const auto mesh = meshOf.find(p.id);
                if (k->arms && mesh != meshOf.end()) meshes.push_back(mesh->second);
                if (!k->tail && !k->minor && mesh != meshOf.end()) part.push_back(mesh->second);
            }
        }
        std::sort(part.begin(), part.end());
        part.erase(std::unique(part.begin(), part.end()), part.end());
        partMeshes = std::move(part);
        for (const bool met : {true, false})  // a draw takes a few: those the writer met the player's own at come first
            for (const auto& f : found) {
                const Known* k = f ? KnownOf(*f) : nullptr;
                if (!k || (!k->arms && !k->head)) continue;
                for (const Place& p : f->places) {
                    Site& s = sites[p.id];
                    if (Met(p) != met || s.n >= static_cast<int>(std::size(s.bind))) continue;
                    s.bind[s.n++] = {p.kind, p.root, p.desc, p.off, static_cast<uint16_t>(f->palette), MetSlot(p)};
                }
            }
        for (const auto& f : found) {  // a draw with another part's bones as well is not the head's alone
            const Known* k = f ? KnownOf(*f) : nullptr;
            if (!k || k->arms || k->head) continue;
            for (const Place& p : f->places)
                if (const auto s = sites.find(p.id); s != sites.end()) s->second.head = false;
        }
        std::sort(meshes.begin(), meshes.end());
        meshes.erase(std::unique(meshes.begin(), meshes.end()), meshes.end());
        size_t size = 64;
        while (size < sites.size() * 2 + 2) size *= 2;
        auto* t = new SiteTable;
        t->slot.resize(size);
        t->meshes = std::move(meshes);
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
    void DropPlace(const Place& p) {  // it is looked at again before long: what was watched may only have had a longer neighbour
        const auto it = byPlace.find(p);
        if (it == byPlace.end()) return;
        const int index = it->second.index;
        byPlace.erase(it);
        if (!found[index]) return;
        Found& f = *found[index];
        std::erase(f.places, p);
        if (f.palette >= 0) dirty = true;
        if (f.places.empty()) {
            byPlace.emplace(p, At{index, 0});
            f.places.push_back(p);
            Remove(index, true);
        }
        else if (f.examplePlace == p) f.examplePlace = f.places.front();
    }
    void Remove(int index, bool refusedNow = false) {
        for (const Place& p : found[index]->places) {
            byPlace.erase(p);
            // Refused: looks that came late (the ring built over) speak against the AC's own as well. It gets some more tries.
            const auto mesh = meshOf.find(p.id);
            SetDue(p.id, (refusedNow && ++refusals[p.id] <= 6) || (mesh != meshOf.end() && OfAPart(mesh->second)) ? 60 : 1500);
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
        const Pose& p = frameAsked ? *framePose : *poses[0];
        const int n = static_cast<int>(e.size());
        const bool quiet = frameAsked || Quiet(p);  // (its very pose: the AC need not stand still)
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
        f.track.Start(e, frameExact ? framePose : poses[0], m.Exact(n) ? m.space : space, frameExact);
        if (m.Exact(n)) {
            Settle(m.space);
            pending = index;
            pendingLearned = LearnStatic(e, run, m, p, skel->refInv.data(), turn, skel->parents, skel->line);
        } else if (m.Turns(n)) {
            Log("palette: a run of %d matrices has the TURNS of %d different bones (%s) but not their places: a part modelled away from the "
                "skeleton's rest pose; which bone each is gets proven once the AC moves",
                n, m.distinct, SpaceText(m.space));
        }
        return index;
    }

    // One to three matrices that go with the AC as a whole: a draw's own object matrix, no bones of an arm.
    bool WithRoot(const Found& f, const std::vector<Xf>& e) const {
        const Space s = f.track.Fixed();
        if (e.size() > 3 || s == Space::Count) return false;
        const Xf go = Mul(Inverse(SpaceXf(s, f.track.First(), turn)), SpaceXf(s, *framePose, turn));
        for (int i = 0; i < f.track.Entries() && i < static_cast<int>(e.size()); ++i)
            if (!Close(e[i], Mul(f.track.At(i), go), F2OfDeg(kExactDeg), kExactFollow)) return false;
        return true;
    }

    // A later look at a run being watched. False: it is not the AC's (removed).
    bool Again(int index, const std::vector<Xf>& e) {
        Found& f = *found[index];
        const Pose& p = *poses[0];
        if (f.palette < 0 && (!frameAsked || framePose)) {
            // A copy of one that is known by now (each draw of a part has its own): its places are that one's.
            if (const int same = KnownAs(f.run, e); same >= 0) {
                const std::vector<Place> places = f.places;
                Remove(index);
                for (const Place& q : places) {
                    AddPlace(same, q);
                    SetDue(q.id, 60);
                }
                return false;
            }
        }
        if (f.decided != Space::Count) {
            if (frameAsked ? !frameExact : !Quiet(p)) return true;
            f.track.Start(e, frameExact ? framePose : poses[0], f.decided, frameExact);
            f.decided = Space::Count;
            return true;
        }
        if (frameExact && !f.track.Strict() && f.track.Fixed() != Space::Count) {  // what it was watched by so far was a guess at the pose
            f.track.Start(e, framePose, f.track.Fixed(), true);
            return true;
        }
        // Once the arms are known they say which snapshot the frame is drawn from, or that there is none.
        if (frameAsked ? !framePose : !Slow(p)) return true;
        if (!(frameAsked ? f.track.Look(e, &framePose, 1, turn, haveTurn, frameExact ? rv::palette::Seen::Exact : rv::palette::Seen::Made) : f.track.Look(e, poses, nPoses, turn, haveTurn)))
            return true;
        if (frameAsked && f.palette < 0 && Moves(*framePose)) {
            const bool follows = f.track.Explained() >= std::min(f.track.Entries(), 3) && !WithRoot(f, e);
            // (Refused again and again: it goes with the AC and is no part of it.)
            const auto no = refusals.find(f.examplePlace.id);
            if (follows || frameExact) f.live = follows && (no == refusals.end() || no->second < 3);
        }
        Space s = Space::Count;
        const Track::Verdict v = f.track.Judge(&s);
        if (v == Track::Verdict::Watching) return true;
        if (v == Track::Verdict::Space) {
            f.decided = s;
            if (f.track.Entries() >= 3) Settle(s);  // one matrix alone does not speak for the others
            return true;
        }
        if (v == Track::Verdict::No && f.palette >= 0 && KnownOf(f)->l.moving && !f.doubted) {
            // Proven before: watched afresh from the next still moment, and forgotten when that says no as well.
            f.doubted = true;
            f.decided = f.track.Fixed();
            return true;
        }
        if (v == Track::Verdict::No) {
            ++refused;
            if (f.palette >= 0) Log("palette: #%d does not follow the AC's bones any more: forgotten", f.palette);
            else if (f.track.Entries() >= 4 && saidNo < 40)
                ++saidNo, Log("palette: a run of %d matrices at %s of the draw %s stood at the AC and did not follow its bones: refused", f.track.Entries(),
                              PlaceText(f.examplePlace).c_str(), DrawText(f.example).c_str());
            Remove(index, true);
            return false;
        }
        f.doubted = false;
        if (f.track.Entries() >= 3) Settle(f.track.Fixed());
        // Published at once, then again when the movement has told more bones apart (every couple of seconds).
        const Known* had = KnownOf(f);
        if (had && had->l.moving && (had->strict || !f.track.Strict()) && g_present.load(std::memory_order_relaxed) - f.publishedAt < 120) return true;
        Learned l = LearnMoving(f.track, f.run, skel->refInv.data(), turn, skel->parents, skel->line);
        const int sure = l.Counted(How::Sure), doubt = l.Doubt();
        // Much of a long one follows nothing, and no hand is known yet: these may be the arms, watched from a pose that was not theirs (the
        // game writes several a frame in a lock on or a sword attack, and a busy machine shows our thread another). What followed nothing
        // once never will in this watch, so it is watched afresh from the next good pose, and is nobody's until then.
        if (!g_armsKnown.load(std::memory_order_relaxed) && l.count >= 32 && (l.Counted(How::None) + l.Counted(How::Loose)) * 4 > l.count &&
            std::none_of(l.bone.begin(), l.bone.end(), [&](int b) { return b >= 0 && b < static_cast<int>(skel->groups.hand.size()) && skel->groups.hand[b]; })) {
            if (!f.blindSince) f.blindSince = Qpc();
            if (Ms(Qpc() - f.blindSince) > 1500) {
                f.blindSince = 0;
                f.decided = f.track.Fixed();
                Log("palette: a run of %d matrices at %s of the draw %s: %d entries follow nothing and no hand is among the others: watched afresh", l.count,
                    PlaceText(f.examplePlace).c_str(), DrawText(f.example).c_str(), l.Counted(How::None) + l.Counted(How::Loose));
            }
            return true;
        }
        f.blindSince = 0;
        if (had && had->l.moving && sure <= f.sure && doubt >= f.doubt && had->l.bone == l.bone && f.strict == f.track.Strict()) return true;
        f.sure = sure;
        f.doubt = doubt;
        f.strict = f.track.Strict();
        // More looks tell apart what fitted alike; they never move an entry elsewhere. (But for the first ones by the frames' very poses:
        // what was learned before those is a guess.)
        if (had && had->l.moving && had->l.count == l.count && (had->strict || !f.strict)) {
            for (int i = 0; i < l.count; ++i)
                if (had->l.how[i] == How::Sure && l.bone[i] != had->l.bone[i] && (had->l.named[i] || l.bone[i] < 0 || !had->l.set[i].Has(l.bone[i]))) return true;
        }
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
        if (framePose) {  // of this frame: it stands where the AC is drawn; else an older one's, left there
            const Fit f = FitSpace(k.l, test, *framePose, turn, SlackOf(*framePose));
            if (Fresh(f, k.l)) return Agree::Yes;
            best = Agree::Roughly;
        }
        for (int i = 0; i < nPoses && best != Agree::Yes; ++i) {
            Fit f = FitSpace(k.l, test, *poses[i], turn, SlackOf(*poses[i]));
            // One or two bones lie to each other alike for some frames: only their place tells which snapshot it is.
            if (f.ok && k.l.nBones < 3) f.ok = f.offV <= kFollowMetres && f.offDeg <= kFollowDeg, f.rough = true;
            best = f.ok ? Agree::Yes : f.rough ? Agree::Roughly : best;
        }
        return framePose ? Agree::Roughly : best;
    }
    // Whether it is the drawn frame's own, by the pose of that. (One on bones that pose only guesses at: near it.)
    bool Fresh(const Fit& f, const Learned& l) const {
        if (!f.read || f.alien) return false;
        if (f.ok && f.offV < 0.06f && f.offDeg < 0.6f) return true;
        return !frameExact && !l.rooted && (f.ok || f.rough) && f.offV < 1.0f && f.offDeg < 15.0f;
    }

    // The known palette a run has the form of: an index in `found`, or -1.
    int KnownAs(const Run& run, const std::vector<Xf>& e) const {
        for (size_t i = 0; i < found.size(); ++i) {
            const Known* k = found[i] ? KnownOf(*found[i]) : nullptr;
            if (!k || k->l.layout != run.layout || k->l.stride != run.stride || k->l.count > run.count) continue;
            for (int q = 0; q < (frameAsked ? 1 : nPoses); ++q)
                if (SamePalette(k->l, e, frameAsked ? *framePose : *poses[q], turn)) return static_cast<int>(i);
        }
        return -1;
    }

    // Presents until its next look: soon while it is not proven, or its bones are not told apart.
    uint32_t Wait(const Found& f) const {
        if (f.palette < 0) return 3;
        // One of the player's that is still to be learned from the frames' very poses; the others (the legs, whatever stands about) have
        // time: there is one budget of looks for all, and a draw that gets none is the game's.
        const Known* k = KnownOf(f);
        if (!f.strict && (k->arms || k->head) && f.looks < 2000) return 4;
        return f.doubt > 0 && f.looks < 2000 ? 6 : 60;
    }

    void LookAtRun(const DrawRec& r, const Place& place, uint8_t kind, uint32_t size, uint32_t stride, uint64_t va, uint64_t gpuVa, Run run,
                   const float* f, size_t floats, uint32_t* due, std::vector<std::pair<uint32_t, int>>* block) {
        static std::vector<Xf> e;
        LoadRun(f, floats, run, &e);
        if (e.empty()) return;
        // The bytes of some entries: the same palette met at another draw of this frame has the same ones. Its first ones, and
        // three further on: the arms' and the core's both begin with the root and the spine.
        uint64_t hash = 1469598103934665603ull ^ static_cast<uint64_t>(run.count);
        const size_t count = e.size();
        for (size_t i : {size_t{0}, size_t{1}, size_t{2}, size_t{3}, count / 4, count / 3, count / 2}) {
            if (i >= count) continue;
            for (size_t k = 0; k < FloatsOf(run.layout); ++k) {
                uint32_t v;
                std::memcpy(&v, f + run.off / 4 + i * (run.stride / 4) + k, 4);
                hash = (hash ^ v) * 1099511628211ull;
            }
        }
        run.off = place.off;
        Undo(va, run, &e);

        const auto at = byPlace.find(place);
        int index = at != byPlace.end() ? at->second.index : -1;
        struct Own {  // the arms' palette, not proven yet, by the pose its own entries say
            Finder* f;
            bool on;
            ~Own() {
                if (on) f->framePose = nullptr, f->frameExact = false;
            }
        } own{this, index >= 0 && ownPose && frameAsked && found[index]->palette == ev->own};
        if (own.on) framePose = ownPose, frameExact = true;
        if (index >= 0) {
            Found& w = *found[index];
            if (const int wrong = w.palette >= 0 ? g_wrongBones[w.palette].load(std::memory_order_relaxed) : 0; wrong >= kUnlearn) {
                if (wrong - kUnlearn >= kStuckMark)
                    Log("palette: #%d: its bones are not all known, or could not be held against the arms': waited for %d frames, forgotten and learned again", w.palette, kStuckMost);
                else Log("palette: #%d: its entry %d does not lie where '%s' is while the AC moves: forgotten, and learned again", w.palette, wrong - kUnlearn,
                    Bone(KnownOf(w)->l.bone[std::min(wrong - kUnlearn, KnownOf(w)->l.count - 1)]));
                if (KnownOf(w)->tail) {
                    if (tails.size() < 1024 && ++tails[TailKey(w.example.ib, place.off)] == 3)
                        Log("palette: #%d: a run at +0x%X, behind the palette its draw reads: wrong three times over, so an older frame's: let be", w.palette, place.off);
                } else if (relearned.size() < 256) {
                    ++relearned[w.example.ib];
                }
                return Remove(index, true);
            }
            Agree agrees = Agree::Yes;
            const bool form = run.layout == w.run.layout && run.stride == w.run.stride;
            const bool shape = form && run.count >= (w.palette >= 0 ? KnownOf(w)->l.count : std::min(w.track.Entries(), 4));
            bool same = shape;
            if (same && w.palette >= 0) agrees = Agrees(*KnownOf(w), e), same = agrees != Agree::No || !Slow(*poses[0]);
            else if (same && w.seenJob == job) same = hash == w.lastHash;
            else if (same && !(place == w.examplePlace)) return;  // evidence only from the place it was met at
            if (!same) {
                // Something else is there: a new mesh, or what the ring held (then it goes), or another AC with the same part
                // (the same number of matrices), or this look came after the game had built on over it: it stays for as long as
                // the writer goes on meeting the player's own there.
                if (++at->second.bad < 3) return;
                at->second.bad = 0;
                if (w.palette < 0 || !Met(place)) DropPlace(place);
                return;
            }
            at->second.bad = 0;
            if (w.seenJob != job && agrees == Agree::Yes && !Again(index, e)) return;  // (roughly: no snapshot is that frame's, no evidence)
        } else {
            if (const auto gone = place.off ? tails.find(TailKey(r.ib, place.off)) : tails.end(); gone != tails.end() && gone->second >= 3) return;
            for (size_t i = 0; i < found.size() && index < 0; ++i)  // each draw may have its own copy
                if (found[i] && found[i]->seenJob == job && found[i]->lastHash == hash && found[i]->track.Entries() == run.count)
                    index = static_cast<int>(i);
            if (index < 0 && frameAsked && !framePose) {  // which pose it is made from is not known: in a later frame
                *due = std::min(*due, 2u);
                return;
            }
            if (index < 0) index = KnownAs(run, e);  // another draw of a part already known
            if (index >= 0 && framePose && found[index]->palette >= 0 && Agrees(*KnownOf(*found[index]), e) != Agree::Yes) {
                *due = std::min(*due, 6u);  // an older frame's, behind what this draw reads
                return;
            }
            if (index < 0 && frameAsked && !frameExact) {  // a first look needs all the bones' places
                *due = std::min(*due, 2u);
                return;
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

    void LookAtBuffer(const DrawRec& r, const Grab& g, uint32_t* due) {
        Place place = g.place;
        if (g.kind == kUav) {
            if (uavWriter.size() < 8192) uavWriter[g.va] = r.id;
            return;
        }
        if (!g.from) {
            Add(kGpuOnly);
            if (gpuOnly.size() < 4096) {
                GpuOnly& o = gpuOnly[g.va];
                o.size = g.size;
                o.stride = g.stride;
                ++o.draws;
                o.place = place;
                o.dispatch = uavWriter.count(g.va) != 0;
            }
            return;
        }
        size_t bytes = g.bytes;
        if (!g.size) {  // a root argument has no size: it ends where the next buffer bound begins, at the latest
            const auto next = std::upper_bound(starts.begin(), starts.end(), g.va);
            if (next != starts.end()) bytes = static_cast<size_t>(std::min<uint64_t>(bytes, *next - g.va)) & ~size_t{15};
        }
        if (bytes < 48) return;
        const auto [known, fresh] = blocks.try_emplace(g.from + g.start);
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
        if (seen.size() < 4096) seen.push_back({g.from, bytes + g.start, place});
        else seen[seenNext++ % seen.size()] = {g.from, bytes + g.start, place};
        Add(kBuffers);
        Add(kBytes, bytes);
        const float* f = reinterpret_cast<const float*>(reinterpret_cast<const uint8_t*>(ev->data.data()) + g.at);
        static std::vector<Run> runs;
        runs.clear();
        FindRuns(f, bytes / 4, 1, 24, &runs);
        std::vector<std::pair<uint32_t, int>> met;
        for (const Run& run : runs) {
            Add(kRuns);
            place.off = g.start + run.off;
            LookAtRun(r, place, g.kind, g.size, g.stride, g.from + place.off, g.from != g.va ? g.va + place.off : 0, run, f, bytes / 4, due, &met);
        }
        blocks[g.from + g.start] = std::move(met);
    }

    void LookAtDraw(const DrawRec& r) {
        Add(kLooks);
        if (r.kind == 0 && meshOf.size() < 32768) meshOf[r.id] = r.ib;
        uint32_t due = 900;
        for (uint32_t i = 0; i < r.grabs; ++i) LookAtBuffer(r, ev->grabs[r.firstGrab + i], &due);
        // One not known yet that was there once and is gone: what an older frame had left behind the draw's own. Nobody waits for it.
        // (Without the frame's very pose one that is there is not seen either: that says nothing.)
        const bool tells = frameExact && framePose && Moves(*framePose);
        for (const auto& f : found) {
            if (!f || f->palette >= 0 || !f->live || !(f->examplePlace.id == r.id)) continue;
            if (f->seenJob == job) f->missed = 0;
            else if (tells && ++f->missed >= 3) f->live = false;
            else due = std::min(due, 3u);
        }
        if (r.kind == 0 && OfAPart(r.ib) && !HasBones(r.id)) {
            Bare& b = bare[r.id];
            b.at = g_present.load(std::memory_order_relaxed);
            due = std::min(due, ++b.looks <= kBareLooks * 10 ? 12u : 120u);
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
        if (ev && ev->nShots) {
            // Those there were when the lists were submitted, and one that came after (the pose thread may be the late one).
            int later = n;
            while (later > 0 && shots[later - 1].pose && ev->shots[0].pose && shots[later - 1].pose->frame <= ev->shots[0].pose->frame) --later;
            for (int i = std::max(0, later - 2); i < later; ++i)
                if (shots[i].pose) poses[nPoses++] = shots[i].pose;
            for (int i = 0; i < ev->nShots && nPoses < kTry; ++i)
                if (ev->shots[i].pose) poses[nPoses++] = ev->shots[i].pose;
        } else {
            for (int i = 0; i < n; ++i)
                if (shots[i].pose) poses[nPoses++] = shots[i].pose;
        }
        if (now != skel) {
            // What is known is needed until the arms are off, and they go off between two frames (Latch).
            if (skel && WaitsForNewAc() && ++waitedForAc < 12) return false;
            waitedForAc = 0;
            skel = now;
            Forget("a new AC or sortie");
            if (skel)
                Log("palette: the AC's skeleton '%s': %d bones; the neck is '%s', the test arm '%s'", skel->name.c_str(), skel->n,
                    Bone(skel->groups.neck), Bone(skel->raise));
        }
        return skel && nPoses > 0 && poses[0]->n == skel->n && Ms(Qpc() - poses[0]->qpc) < 200;
    }

    static bool Moves(const Pose& p) { return p.speed > 3.0f || p.turn > 20.0f; }

    // The AC has moved for so many of the game's frames, and the arms are still not written: something was learned from a wrong pose and
    // stands in the way of the rest. All of it goes, and the learning begins again. Nothing is seen of that: the VRIK body's own write
    // into the pose has the arms until they are written here.
    static constexpr uint64_t kInVainFrames = 900;  // (about eight seconds; each time in a row half as many again)
    uint64_t inVain = 0, inVainAt = 0, inVainMost = kInVainFrames;
    bool InVain() {
        const uint64_t kick = g_kickFrame.load(std::memory_order_acquire), by = std::min<uint64_t>(kick - inVainAt, 12);
        inVainAt = kick;
        if (!g_arms.load(std::memory_order_relaxed) || g_writingNow.load(std::memory_order_relaxed)) return inVain = 0, inVainMost = kInVainFrames, false;
        if (Moves(*poses[0])) inVain += by;
        if (inVain < inVainMost) return false;
        inVain = 0, inVainMost = std::min<uint64_t>(inVainMost * 3 / 2, 3600);
        return true;
    }

    void RunJob(const Evidence& job_) {
        ev = &job_;
        const std::vector<DrawRec>& recs = job_.recs;
        const bool ready = TakePoses();
        if (ready && InVain()) Forget("the AC has moved for some seconds and its arms are still not known for certain: learned from the beginning");
        else if (ready) {
            framePose = job_.own < 0 ? job_.pose : nullptr;
            ownPose = job_.own < 0 ? nullptr : job_.pose;
            frameAsked = job_.asked;
            frameExact = job_.exact && framePose;
            TestDelay();
            ++job;
            blocks.clear();
            starts.clear();
            for (const auto& s : g_starts)
                if (const uint64_t va = s.load(std::memory_order_relaxed)) starts.push_back(va);
            std::sort(starts.begin(), starts.end());
            const int64_t t0 = Qpc();
            for (const DrawRec& r : recs) {
                if (Ms(Qpc() - t0) > kJobMs) SetDue(r.id, 2);  // no time left this frame
                else LookAtDraw(r);
            }
            RebuildSites();
            Open();
        } else {
            for (const DrawRec& r : recs) SetDue(r.id, 10);
        }
        ev = nullptr;
    }

    // Whether a part of the AC may still be unknown: then the player's body is not shown yet.
    void Open() {
        const bool arms = g_armsKnown.load(std::memory_order_relaxed);
        if (arms && frameExact && Moves(*framePose)) ++strong;
        const char* why = !arms                 ? "an arm's palette is not known yet"
                          : strong < kStrongJobs ? "the AC's parts are being watched: move and turn"
                                                 : nullptr;
        for (const auto& f : found)
            if (arms && !why && f && f->palette < 0 && f->live && f->track.Entries() > 2) why = "a part of the AC is being watched, its bones not known yet";
        const uint32_t present = g_present.load(std::memory_order_relaxed);
        for (const auto& [id, b] : bare)
            if (arms && !why && b.looks < kBareLooks && present - b.at < 60 && !HasBones(id)) why = "a draw of a known part's mesh has no bones known yet";
        if (why && arms && Ms(Qpc() - saidOpen) > 1000) {
            saidOpen = Qpc();
            int said = 0;
            for (const auto& f : found)
                if (f && f->palette < 0 && f->live && ++said <= 4)
                    Log("palette: waiting for a part of the AC: a run of %d matrices at %s of %s; its last look explained %d, looks %d (%d explained nothing)",
                        f->track.Entries(), PlaceText(f->examplePlace).c_str(), DrawText(f->example).c_str(), f->track.Explained(), f->track.Looks(),
                        f->track.Unexplained());
        }
        if (why) g_openWhy.store(why, std::memory_order_relaxed);
        g_open.store(why != nullptr, std::memory_order_relaxed);
        if (why && arms)  // so that the next frame has something to look at
            for (const auto& f : found)
                if (const Known* k = f ? KnownOf(*f) : nullptr; k && k->hands == 3 && !f->places.empty()) SetDue(f->examplePlace.id, 1);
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

// Each palette of the player's body in the last second: how often it was there, whose, and the worst fit, entry by entry.
void LogPalettes(const Finder& f) {
    std::unordered_map<uint16_t, PaletteDiag> diags;
    {
        Hurry hurry;
        Exclusive lock(&g_writeLock);
        diags.swap(g_diags);
    }
    int said = 0;
    for (const auto& w : f.found) {
        const Known* k = w ? f.KnownOf(*w) : nullptr;
        if (!k || !k->arms) continue;
        const auto it = diags.find(static_cast<uint16_t>(w->palette));
        if (it == diags.end()) continue;
        const PaletteDiag& d = it->second;
        std::string worst;
        for (int t = 0; t < k->l.nTests && d.score >= 0; ++t) {
            const int e = k->l.tests[t], more = k->l.set[e].Count() - 1;
            char one[128], or_[32] = "";
            if (more > 0) std::snprintf(or_, sizeof(or_), " (or %d more)", more);
            std::snprintf(one, sizeof(one), "%s%d %s%s %.3f m %.2f deg", t ? ", " : "", e, f.Bone(k->l.bone[e]), or_, d.m[t], d.deg[t]);
            worst += one;
        }
        Log("palette: #%d (%s, %d draws): the player's +%u (written +%u, could not be +%u), another AC's +%u, something else there +%u (%u of them in the GPU's own memory); a snapshot is the drawn "
            "frame's +%u, near it +%u, none +%u; the worst: %.0f m/s %.0f deg/s, the AC %.2f m and %.1f deg from snapshot %d of %d%s, %.2f m from its way; entries: %s%s%s",
            w->palette, k->part.name, static_cast<int>(w->places.size()), d.could, d.wrote, d.cannot, d.other, d.elsewhere + d.foreign, d.foreign, d.exact, d.near_, d.none, d.speed,
            d.turn, d.offV, d.offDeg, d.snapshot + 1, d.of, d.byRoot ? " (by a root entry)" : "", d.offWay, worst.empty() ? "-" : worst.c_str(),
            *d.why ? "; not written because: " : "", d.why);
        if (++said == 32) break;
    }
}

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
    const double presents = static_cast<double>(g_presentTicks.exchange(0, std::memory_order_relaxed));
    const double presentMost = static_cast<double>(g_presentMost.exchange(0, std::memory_order_relaxed));
    Log("palette: write: %s%s%s: palettes written +%llu (%llu entries), met again in the same frame +%llu; not the player's: another AC's +%llu, something else in "
        "that place +%llu; the player's and NOT to be written: no arms solved +%llu, bones not all known +%llu, not in upload memory +%llu, its copy already "
        "submitted +%llu, unreadable or not sane +%llu; put back +%llu entries; the game had NOT rebuilt +%llu; %.2f ms this second on the submitting threads (one "
        "submit at most %.3f ms), %.2f ms on Present's (at most %.3f ms)",
        cfg.arms ? (cfg.test ? "arms (the test pose)" : "arms (the VRIK body's)") : "", cfg.arms && cfg.hide ? " + " : "",
        cfg.hide ? (cfg.hideDraws ? "head (its draws left out)" : "head (its entries)") : "", s[kWritten], s[kEntries], s[kAlready], s[kOther], s[kElse], s[kNoArms],
        s[kWaits], s[kNotUpload], s[kLate], s[kFault], s[kRestored], s[kStale], ticks / g_qpcPerMs, most / g_qpcPerMs, presents / g_qpcPerMs, presentMost / g_qpcPerMs);
    Log("palette: write: the player's palettes by the pose: the newest snapshot +%llu, the one before +%llu, two before +%llu, older +%llu; of them only roughly "
        "+%llu, none fits (placed all the same) +%llu; the AC's place from the palettes themselves +%llu; through copies +%llu",
        s[kPose0], s[kPose1], s[kPose2], s[kPose3], s[kRough], s[kNoPose], s[kByRoot], s[kViaCopy]);
    if (s[kReHomed] || s[kCarriedOn])
        Log("palette: KEPT ON: %llu entries lay elsewhere than their bone and were given the one they lie on; the AC's place "
            "carried on in +%llu submits that did not say it (a game's arm before run72's fix, each of them)", s[kReHomed], s[kCarriedOn]);
    if (cfg.arms && !cfg.test) {
        const double ages = static_cast<double>(s[kAges] ? s[kAges] : 1), solves = static_cast<double>(s[kSolves] ? s[kSolves] : 1);
        Whole whole;
        FrameCount count;
        HeldCount held;
        Flash flashes[std::size(g_flashes)];
        int flashesN = 0;
        {
            Hurry hurry;
            Exclusive lock(&g_writeLock);
            whole = g_whole;
            count = g_count;
            held = g_heldCount;
            flashesN = std::exchange(g_flashesN, 0);
            std::copy(std::begin(g_flashes), std::end(g_flashes), flashes);
        }
        static FrameCount told;
        std::string list;
        for (int i = 0; i < flashesN; ++i) {
            char one[200];
            std::snprintf(one, sizeof(one), "%s %.0f ms before this line, %u frame%s (%s)", i ? ";" : ":", Ms(Qpc() - flashes[i].at), flashes[i].frames,
                          flashes[i].frames == 1 ? "" : "s", flashes[i].why);
            list += one;
        }
        Log("palette: FRAMES: the player's arms +%llu, not written here (the game's pose: with the VRIK body's own write in it, when that is on) +%llu, some of both +%llu, no AC drawn +%llu; FLASHES (the player's, the game's or some of both for "
            "%u frames at most, the player's) +%llu%s; since the start: %llu, %llu, %llu, %llu; flashes %llu (not in it: a weapon's own place, one or two "
            "matrices, left to the game's +%llu; a part found while they are on and not written yet +%llu)",
            count.player - told.player, count.game - told.game, count.mixed - told.mixed, count.none - told.none, FrameCount::kFlashMost, count.flashes - told.flashes,
            list.c_str(), count.player, count.game, count.mixed, count.none, count.flashes, s[kMinor], s[kJoins]);
        told = count;
        static HeldCount heldTold;
        auto arm = [&](int side) {
            char one[200];
            std::snprintf(one, sizeof(one), "+%llu not drawn by the game, +%llu drawn there and not taken for the player's (since the start %llu, %llu; the last of these #%d)",
                          held.absent[side] - heldTold.absent[side], held.left[side] - heldTold.left[side], held.absent[side], held.left[side], held.who[side]);
            return std::string(one);
        };
        Log("palette: HELD: frames with the player's arms and without what they hold, in the view: the left arm %s; the right arm %s; the frame before's bones, for "
            "the motion: kept as drawn +%llu, given that frame's arms +%llu, left +%llu", arm(0).c_str(), arm(1).c_str(), s[kLastKept], s[kLastMade], s[kLastLeft]);
        heldTold = held;
        Log("palette: ARMS: %s%s (changed over %u times); frames drawn with the player's arms +%llu, all the game's +%llu; frames where one palette of theirs kept "
            "the game's bones among the player's +%llu (a FLICKER when not 0); answers of the VRIK body +%llu (none for +%llu camera writes): the drawn frame's "
            "own +%llu, another's +%llu; frames left to the game because the AC's place in them was not certain +%llu; when the first list reading them is submitted the answer is %.1f ms old (at most %.1f), and the hands in it were %.1f ms old then; the VRIK body's own write into the pose is %s",
            whole.on ? (whole.headless ? "the player's body is ON (but the head: its palette is not known, it stays the game's)" : "the player's body is ON") : "the palettes do not draw the arms, the VRIK body's own write into the pose has them: ", whole.on ? "" : whole.why, whole.changes, s[kArmFrames],
            s[kHeldFrames], s[kLeftFrames], s[kSolves], s[kSolveNone], s[kSameFrame], s[kNewest], s[kUnsure], static_cast<double>(s[kAgeUs]) / 1000.0 / ages,
            static_cast<double>(g_ageMost.exchange(0, std::memory_order_relaxed)) / 1000.0, static_cast<double>(s[kHandMs]) / solves,
            cfg.hold ? "held back (`hold`)" : "on as well: the game decides by the pose what is in the picture");
    }
    if (cfg.arms)
        Log("palette: write: buffers in the GPU's own memory at the places of the player's palettes that are none of them +%llu (copies seen +%llu); fingers that go "
            "along with their hand, named again +%llu times; one or two matrices that say where a weapon stands, left to the game's +%llu; the AC's place read ahead "
            "in later lists +%llu, said by a weapon's own bones +%llu (its lists made before the last Present +%llu; camera writes whose place could not be read +%llu; parts waited for too long and "
            "learned again +%llu); not certain because a part stood at an older camera write +%llu, two places were as likely +%llu, no part said +%llu",
            s[kForeign], s[kCopies], s[kFingers], s[kMinor], s[kAhead], s[kByWeapon], s[kEarly], s[kMarkMissed], s[kAgain], s[kUnsureOlder], s[kUnsureDoubt], s[kUnsure] - s[kUnsureOlder] - s[kUnsureDoubt]);
    if (cfg.arms && (s[kPartUnsure] || s[kPartLeft])) {
        LeftOut last;
        {
            Hurry hurry;
            Exclusive lock(&g_writeLock);
            last = g_leftOut;
        }
        Log("palette: A PART LEFT OUT: frames in which one kept the game's bones among the player's +%llu; frames left to the game for it, all of them "
            "+%llu; the last was #%d, %.2f m and %.1f deg from where the arms' own pose has it (-1: not known)",
            s[kPartLeft], s[kPartUnsure], last.palette, last.m, last.deg);
    }
    if (const int stop = g_legStop.load(std::memory_order_relaxed))
        Log("palette: %s: #%d; the arms stay the game's until a new AC, or until `arms` is taken out of the file and put in again", kLegStopText, stop - 1);
    LogPalettes(f);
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
    bool listening = false, writing = false, saidMirror = false, swept = false;
    uint64_t lastFile = 0, lastSecond = 0, gateSince = 0;
    const exiting::ThreadScope scope("palette finder");
    while (!exiting::Leaving()) {
        const DWORD got = WaitForSingleObject(g_jobEvent, f.sweep.on ? 4 : 50);
        if (got == WAIT_OBJECT_0) {
            if (listening) f.RunJob(g_job);
            g_job.Clear();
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
                    cfg.HoldsPose() ? "; the VRIK body's own write into the pose is HELD BACK while they are written here (the word hold)" : "; the VRIK body writes the pose as well",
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
        g_mayHold.store(cfg.HoldsPose() && listmirror::Installed(), std::memory_order_relaxed);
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
        } else if (!camwrite::HeadAtEyes()) {
            why = "the AC eyes' gate is off (the garage, a menu, a scene, or no `anchor ac`)";
        } else {
            gate = true;
        }
        // Off, or the gate shut: what is still ours in a palette the game goes on using is put back as its lists come by.
        const bool want = gate && cfg.Writes();
        g_arms.store(gate && cfg.arms && camwrite::AcEyesOn(), std::memory_order_relaxed);  // the head stays hidden on the wreck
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
void SetDrawnHere(void (*drawn)(bool)) { g_drawnHere.store(drawn, std::memory_order_release); }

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
    g_armed.store(true, std::memory_order_release);
    listmirror::SetPaletteEvent(&OnEvent);
    if (HANDLE t = CreateThread(nullptr, 0, SnapThread, nullptr, 0, nullptr)) CloseHandle(t);
    if (HANDLE t = CreateThread(nullptr, 0, FindThread, nullptr, 0, nullptr)) CloseHandle(t);
    Log("palette: %ls is next to the game: the AC's bone palettes are ARMED (detours in D3D12Core.dll; writes only into the game's own upload "
        "buffers, just before its lists are submitted; nothing in the exe). Words: learn | arms [test] | pose | hide head [draws|shadows] | sweep | list",
        kFile);
}

void SetTestDelay(int most) { g_testDelay.store(most, std::memory_order_relaxed); }

void Kick(uint64_t frame) {
    if (!g_listen.load(std::memory_order_relaxed)) return;
    TakeMark(frame);
    g_kickFrame.store(frame, std::memory_order_release);
    SetEvent(g_kick);
}

void OnPresent() {
    if (!Armed()) return;
    const uint32_t present = g_present.fetch_add(1, std::memory_order_acq_rel) + 1;
    TellWriting(present);
    if (!g_listen.load(std::memory_order_relaxed)) return;
    const struct Timer {
        int64_t t0 = Qpc();
        ~Timer() { Took(&g_presentTicks, &g_presentMost, t0); }
    } timer;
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
    const bool free_ = g_looking.load(std::memory_order_relaxed) && !g_jobBusy.load(std::memory_order_acquire);
    Exclusive lock(&g_grabLock);
    if (!free_ || g_taken.recs.empty()) {
        for (const DrawRec& r : g_taken.recs) SetDue(r.id, 2);
        g_taken.Clear();
        g_credit.store(free_ ? kDrawsPerFrame : 0, std::memory_order_relaxed);
        return;
    }
    std::swap(g_job, g_taken);
    g_credit.store(0, std::memory_order_relaxed);
    {
        Exclusive write(&g_writeLock);
        if (g_frameAt + 1 == present) {
            g_job.asked = g_frame.arms;
            g_job.pose = g_frameWhole;
            g_job.exact = g_frameWhole && !g_frameMade;
            if (!g_frameWhole && g_frameOwn) g_job.pose = g_frameOwn, g_job.own = g_frameOwnOf;
        }
    }
    g_job.nShots = NewestShots(g_job.shots, kTry);
    g_jobBusy.store(true, std::memory_order_release);
    SetEvent(g_jobEvent);
}

void OnEcl(unsigned n, ID3D12CommandList* const* lists) {
    if (!g_listen.load(std::memory_order_relaxed) || !lists || presenthook::InPresent() || exiting::Quiet()) return;
    if (g_looking.load(std::memory_order_relaxed)) TakeDraws(n, lists);
    const bool writing = g_writing.load(std::memory_order_acquire);
    const uint32_t present = g_present.load(std::memory_order_relaxed);
    if (!writing && static_cast<int32_t>(g_restoreUntil.load(std::memory_order_relaxed) - present) <= 0) return;
    const uint32_t epoch = g_epoch.load(std::memory_order_relaxed);
    const int64_t t0 = Qpc();
    const ListState* first[64];
    unsigned k = 0;
    auto submit = [&] {
        if (!k) return;
        Exclusive lock(&g_writeLock);
        if (writing) {
            Latch(present);
            PlanFrame(first, k);
            NoteOwn(first, k);
        }
        for (unsigned i = 0; i < k; ++i)
            for (const Ref& r : first[i]->refs) WriteOne(r, present, writing);
        k = 0;
    };
    bool any = false;
    for (unsigned i = 0; i < n; ++i) {
        const ListState* s = lists[i] ? FindList(lists[i]) : nullptr;
        if (!s || s->epoch != epoch || s->refs.empty()) continue;
        any = true;
        if (k == std::size(first)) submit();
        first[k++] = s;
    }
    submit();
    if (!any) return;
    _mm_sfence();  // upload memory is write-combined: out before the GPU is told
    Took(&g_submitTicks, &g_submitMost, t0);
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
        {kWaits, flicker::kNoteArmsDoubt},     {kNotUpload, flicker::kNoteArmsReach}, {kLate, flicker::kNoteArmsReach},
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
