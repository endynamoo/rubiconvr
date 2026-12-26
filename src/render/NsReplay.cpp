// Native stereo steps 2 and 3 (render/NsReplay.h; docs/NATIVE-STEREO-RESEARCH.md 8g). Written new; the per-eye
// fold of the view (VP' from VP and the eye's offset) and "one CPU half for both eyes" follow Genkō: Fallen
// Tsushima (endynamoo/tsushimavr, MIT, same author), docs/NATIVE-STEREO.md B3 and B9-B13.
//
// Threads:
// - the game's recording threads: each list's mirror takes notes as it is recorded (render/ListMirror.h, nstereo/ListNotes.h);
// - the game's submitting threads: OnEcl collects the frame's lists, HoldSignal holds CPU-only signals;
// - the Present thread: OnPresent plans and queues the replay (never waits on the GPU);
// - our worker thread: rewrites and restores the constants while the queue waits on our fence, releases
//   held signals that waited too long, re-reads the switch, and logs once a second.
#include "render/NsReplay.h"
#include "common/Switches.h"

#include <windows.h>
#include <immintrin.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "blade/BladeDraw.h"
#include "slash/SwordSlash.h"
#include "boom/Boom.h"
#include "sparks/Sparks.h"
#include "wreck/WreckDraw.h"
#include "spectator/Spectator.h"
#include "camwrite/StereoConfig.h"
#include "comfort/VignetteLive.h"
#include "common/Crumb.h"
#include "comfort/AnchorsLive.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "flicker/FrameNotes.h"
#include "nstereo/CamGuard.h"
#include "nstereo/EyeCut.h"
#include "nstereo/EyeDiff.h"
#include "nstereo/EyePatch.h"
#include "nstereo/EyeScan.h"
#include "nstereo/FrameGather.h"
#include "nstereo/ListNotes.h"
#include "nstereo/LoadWatch.h"
#include "nstereo/PatchApply.h"
#include "nstereo/PngWrite.h"
#include "nstereo/ReplayPlan.h"
#include "nstereo/RootBook.h"
#include "nstereo/BoundPlaces.h"
#include "nstereo/SignalHold.h"
#include "nstereo/SlotTable.h"
#include "nstereo/StallWatch.h"
#include "probe/PassSummary.h"
#include "reload/MagazineView.h"
#include "reload/MagMotion.h"
#include "reload/SignLive.h"
#include "render/CamWrite.h"
#include "render/DepthProbe.h"
#include "render/FrameCopy.h"
#include "render/FrameProbe.h"
#include "render/ListMirror.h"
#include "render/ListTimes.h"
#include "render/LongFrameLive.h"
#include "render/NsProbe.h"
#include "render/Palette.h"
#include "render/PresentHook.h"
#include "render/RootSignatures.h"
#include "ui/UiSplit.h"
#include "upscale/StereoUpscale.h"
#include "xr/EyeFrustum.h"
#include "xr/EyeInputsLive.h"
#include "xr/GameEyeSource.h"
#include "xr/XrStereo.h"

namespace rv::nsreplay {
namespace {

using Microsoft::WRL::ComPtr;
using nstereo::Range;
using nstereo::ReplaySkip;
using nstereo::Transition;

constexpr int kRing = 4;                  // our command lists in flight
constexpr size_t kMaxFrameLists = 4096;
constexpr size_t kMaxFrameCbvs = 50000;
constexpr size_t kMaxAllCbvs = 200000;
constexpr size_t kMaxSlots = 2000000;  // `slotmap old`
constexpr int kMaxJobs = 3;
constexpr DWORD kFenceWaitMs = 2000;      // the worker never leaves the queue waiting longer
constexpr double kHoldMostMs = 100.0;     // `stallwatch off`: a held signal older than this is released, whatever happens
constexpr double kHoldLongMs = 250.0;     // with it (StallWatch.h sees the game waiting): the game goes on submitting

std::atomic<bool> g_armed{false};
std::atomic<bool> g_replayOn{false}, g_eyesOn{false}, g_patchPos{true};
// The bisect kit (camwrite/StereoConfig.h): kinds not patched, shadow lists replayed too, one snapshot wanted.
std::atomic<uint32_t> g_noPatch{0};
std::atomic<bool> g_noSkipShadow{false}, g_snapWanted{false}, g_noPrevVp{false};
std::atomic<int> g_vpMode{0};  // 0 all, 1 only ranges bound by scene lists, 2 none
std::atomic<uint32_t> g_vpFrom{0};
std::atomic<bool> g_unbound{false};  // `unbound`: places no list of the right eye binds are patched too (as before 8u)
// Run41's kit: the right eye patched with a distance of 0 (its picture must equal the left's), no slow-frame
// pause, lists left out of the right eye's replay (-1: none), the frame's lists logged once.
std::atomic<bool> g_zeroShift{false}, g_noPause{false}, g_listsWanted{false};
std::atomic<int> g_skipFirst{-1}, g_skipLast{-1};
// Less for the graphics card (docs/GPU-COST.md): `cut` (nstereo/EyeCut.h; -1: off).
std::atomic<int> g_cutBorder{-1};
std::atomic<bool> g_gpuTime{false};  // `gputime` (render/ListTimes.h)
std::atomic<bool> g_hudOnce{false};  // `hudonce`: the HUD's lists not again for the right eye
// Whether the lists that draw only the HUD are looked for: to leave them out, or to time them.
bool HudWatched() { return g_hudOnce.load(std::memory_order_relaxed) || g_gpuTime.load(std::memory_order_relaxed); }
constexpr uint64_t kKeptFreshMs = 500;  // without a new pair in the headset this long, whole images again
// The camera guard (nstereo/CamGuard.h, docs/CAMERA-GUARD.md): `guard off` lets every frame through, `guard log`
// logs each frame found drawn with the game's camera.
std::atomic<bool> g_guardOn{true}, g_guardLog{false}, g_guardLabels{true}, g_guardByCount{false};
uint64_t g_guardFrameNow = 0;  // the Present thread's: the frame of the job this Present queued (0: none)
std::atomic<uint64_t> g_quietUntil{0};  // GetTickCount64: slow frames before this do not count (a snap, a new switch)
std::atomic<uint32_t> g_snapSeq{0};
std::mutex g_wordsMutex;
std::string g_words;  // the switch file's settings as parsed (the snap's note)
std::wstring g_dir;
double g_qpcPerMs = 1.0;

int64_t Qpc() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
double Ms(int64_t ticks) { return static_cast<double>(ticks) / g_qpcPerMs; }

using PFN_Signal = HRESULT(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, ID3D12Fence*, UINT64);
std::atomic<PFN_Signal> g_signal{nullptr};

ID3D12CommandQueue* PresentQueue() { return presenthook::Queue(); }

// ---- The open frame (between two Presents) ---------------------------------------------------------------

std::mutex g_frameMutex;
uint64_t g_frameNo = 1;                        // the frame being submitted now
std::vector<void*> g_frameLists;  // the frame's MIRRORS (render/ListMirror.h), pinned until the replay or a skip
std::vector<Range> g_frameCbvs;   // `slotmap old`; else g_madeCbvs
bool g_frameNoMirror = false;
bool g_frameTooMany = false;
std::atomic<bool> g_frameUnsafe{false};  // a signal the game could see before this frame's replay
nstereo::FrameSafety g_safety;           // the Present thread's (`replay`, and `loadrule old`)
nstereo::LoadWatch g_load;               // the Present thread's: is the game loading (`eyes`)
std::atomic<bool> g_loadOld{false}, g_stallOn{true};  // `loadrule old`, `stallwatch off` (docs/DROPOUTS.md)
std::atomic<bool> g_holdOn{true};        // our camera is in the frames: the game's signals are held for the replay
std::atomic<uint64_t> g_copyLists{0};    // lists on copy queues since the last Present
int64_t g_lastPresentQpc = 0;
std::atomic<bool> g_removed{false};      // the device was removed: off for the run

std::mutex g_cbvMutex;
std::unordered_map<uint64_t, uint32_t> g_allCbvs;  // `slotmap old`: every CBV seen (the discovery scan)

// Descriptor tables: the shader-visible heaps, and which CBV each CPU descriptor slot holds (made there, or
// copied there from another slot).
SRWLOCK g_heapLock = SRWLOCK_INIT;
std::vector<nstereo::Heap> g_heaps;
using nstereo::SlotCbv;           // a CBV in a descriptor slot, and the frame (g_tick) the slot was written in
std::atomic<uint32_t> g_tick{1};  // Presents seen
UINT g_descInc = 0;
// The game's recording threads write these for every descriptor they make or copy, so nobody may wait for anybody
// (nstereo/SlotTable.h, docs/PERF-MISSION.md).
nstereo::SlotTable g_table;                      // CPU descriptor handle -> its CBV
nstereo::FrameCbvs g_madeCbvs{kMaxFrameCbvs};    // the open frame's CBVs
nstereo::HookCost g_descCost;
// `slotmap old`: one map behind one lock, as before 2026-12-22's evening, kept up beside the table only while the word is
// there. `Keep`: the hooks write it; `Read`: it is complete, and what is looked up comes from it.
std::atomic<bool> g_slotsOldKeep{false}, g_slotsOldRead{false};
SRWLOCK g_slotLock = SRWLOCK_INIT;
std::unordered_map<uint64_t, SlotCbv> g_slots;

// The game's root signatures: which descriptors of each table are constant buffers. A layout is never freed (lists'
// notes point at it; the game makes a few hundred).
nstereo::RootBook g_roots;
std::atomic<uint64_t> g_rootsRead{0}, g_rootsUnread{0};
std::atomic<uint64_t> g_tablesKnown{0}, g_tablesUnknown{0}, g_indirect{0};  // table binds; ExecuteIndirect and bundles
std::atomic<uint64_t> g_longCopies{0}, g_longestCopy{0};  // copy sources of which only the first 64 KB are read

// ---- Held signals -----------------------------------------------------------------------------------------

struct Held {
    ID3D12CommandQueue* queue;
    ID3D12Fence* fence;
    UINT64 value;
};
using HoldBusy = nstereo::SignalHold<Held>::Busy;
nstereo::StallWatch g_stall;       // the game waits for one of them (run58: 100 ms at a time)
nstereo::SignalHold<Held> g_held;  // never calls Direct3D with its lock held (SignalHold.h: run60's hang)

// What the game does with each fence (never freed: the game makes few).
struct FenceRec {
    std::atomic<bool> gpuWaited{false}, cpuWatched{false};  // ever (the log)
    std::atomic<uint64_t> lastWaitMs{0}, lastCpuMs{0};      // GetTickCount64 when last seen (the policy)
    std::atomic<int> heldNow{0};                            // its signals held at this moment
    std::atomic<uint64_t> issued{0};                        // the last value let through to it
    nstereo::StallWatch::Spin spin;                         // the game reading it again and again
    std::atomic<uint64_t> sigPresent{0}, sigOther{0}, waits{0}, polls{0}, events{0}, held{0}, passed{0}, unsafe{0};
    std::atomic<void*> waitQueue{nullptr}, signalQueue{nullptr};
    uint64_t logged[8] = {};  // the counters at the last log (the worker's)
};
SRWLOCK g_fenceLock = SRWLOCK_INIT;
std::unordered_map<void*, FenceRec*> g_fences;

FenceRec* FenceOf(void* fence) {
    AcquireSRWLockShared(&g_fenceLock);
    auto it = g_fences.find(fence);
    FenceRec* r = it != g_fences.end() ? it->second : nullptr;
    ReleaseSRWLockShared(&g_fenceLock);
    if (r) return r;
    AcquireSRWLockExclusive(&g_fenceLock);
    FenceRec*& slot = g_fences[fence];
    if (!slot) slot = new FenceRec;
    r = slot;
    ReleaseSRWLockExclusive(&g_fenceLock);
    return r;
}

// The fence's use over the last kFenceRecentMs.
nstereo::FenceUse UseOf(const FenceRec* r) {
    return nstereo::RecentUse(GetTickCount64(), r->lastWaitMs.load(std::memory_order_acquire),
                              r->lastCpuMs.load(std::memory_order_acquire));
}

// Issues every held signal, in order; how many. `early`: before the frame's replay, so one on a fence the CPU
// watches makes the frame unsafe (said before the signal goes, so the Present cannot miss it). The fences and queues
// are the game's: each is referenced while held, so a teardown that frees one first leaves us a live object.
size_t FlushHeld(HoldBusy busy, bool early) {
    PFN_Signal call = g_signal.load(std::memory_order_acquire);
    if (!call) return 0;
    return g_held.Release(busy, [&](const std::vector<Held>& out) {
        if (early) {
            bool watched = false;
            for (const Held& h : out) watched |= UseOf(FenceOf(h.fence)).cpuWatched;
            if (watched) g_frameUnsafe.store(true, std::memory_order_release);
        }
        for (const Held& h : out) {
            FenceRec* r = FenceOf(h.fence);
            r->issued.store(h.value, std::memory_order_release);
            call(h.queue, h.fence, h.value);
            r->heldNow.fetch_sub(1, std::memory_order_acq_rel);
            h.fence->Release();
            h.queue->Release();
        }
    });
}

// ---- Stats (per second) --------------------------------------------------------------------------------------

struct Stats {
    uint64_t frames = 0, ran = 0, eyes = 0, skips[static_cast<int>(ReplaySkip::kCount)] = {};
    uint64_t lists = 0, restores = 0, held = 0, heldFlushedLate = 0, heldFlushedByWait = 0, notHoldable = 0;
    uint64_t patchJobs = 0, patched[nstereo::kPatchKinds] = {}, framesNoPatch = 0, regionBytes = 0;
    double patchMsSum = 0, patchMsMax = 0, gpuWaitMsMax = 0;
    uint64_t noNativeTag = 0;
    uint64_t refused = 0, insane = 0;  // frames refused (a kind over its cap), values refused (not sane)
    uint64_t shadowSkipped = 0;        // shadow-only lists left out of the right eye's replay (one shadow map)
    uint64_t hudSkipped = 0, hudStayed = 0;  // `hudonce`: the HUD's lists left out, and those that had to run again
    int refusedKind = 0;
    uint64_t bySource[5] = {};  // matrices matched to our camera, the game's slot 0..3
    uint64_t byKind[nstereo::kRangeKinds] = {};  // matrices matched, by where their range came from
    // Where the right eye's time goes (the per-second `native: cost:` line), sums over the second's frames.
    struct Cost {
        uint64_t jobs = 0, bytes = 0, candidates = 0, stale = 0;
        double readMs = 0, matchMs = 0, applyMs = 0, restoreMs = 0, waitLeftMs = 0, waitRightMs = 0;
        double pass1Ms = 0, invBitsMs = 0, pass2Ms = 0;  // of matchMs (nstereo::ScanPlan)
        uint64_t inverses = 0;
        double totalMs = 0, totalMsMax = 0;  // from the Present that made the job to the constants being back
        uint64_t overwritten = 0;  // patched places the game wrote while the right eye's lists ran
        uint64_t fellBack = 0;     // frames with no camera in what their lists bind: patched the wider, old way
        uint64_t scanLast = 0;     // frames whose left eye was done before the scan was: the GPU stood waiting for it
        // Every kLookEvery-th frame: the places with a camera's value that no list of the right eye binds (never
        // written), by whose camera; and how many of them the game had written by the frame's end, and with whose.
        struct Unbound {
            uint64_t frames = 0, cut = 0, places = 0, was[4] = {}, looked = 0, changed = 0, now[4] = {}, kept = 0;
            uint64_t keptVa = 0;  // one that still held this frame's camera at the end
            double fromMs = 0, toMs = 0;
        } unbound;
        uint64_t presents = 0;               // Presents that replayed with the right eye's constants
        double prepareMs = 0, xrCopyMs = 0, listsMs = 0, presentMs = 0;  // the Present thread's own part
        uint64_t verified = 0, verifyDiffers = 0;
        double verifyMainMs = 0, verifyOtherMs = 0;
    } cost;
    // The camera guard: the second's frames by verdict, and what was done with those drawn with the game's camera.
    struct Guard {
        uint64_t verdict[nstereo::guard::kVerdicts] = {};
        uint64_t notScanned = 0;                 // the scan did not run (patching paused, `nopatch all`)
        uint64_t kept = 0;                       // kept from the headset
        uint64_t passedOff = 0, passedRun = 0;   // let through: `guard off`; too many (in a row, or over time)
        uint64_t byLens = 0;                     // of the game's: our place, the game's lens
        uint64_t gameLensOnly = 0;               // unknown with only the game's lens
        uint64_t recounted = 0;                  // another camera's values counted (its whole views outnumbered ours)
        uint64_t byViews = 0;                    // ... and the frame was ours all the same (until run58: withheld)
        double distSum = 0, distMax = 0;         // a frame of another camera: how far that is from ours, metres
        uint64_t distCount = 0;
        uint64_t relabelled = 0;                 // of another camera of ours: shown with that one's pose
        uint64_t back[3] = {};                   // frames of an older camera of ours: one frame old, two, more
        // Good frames with some values of another camera in them: the views, by whose they are (guard::When), and how
        // the lists reach them: through a descriptor written in this frame, or only through an older one (a table
        // holds left-over descriptors its shaders do not read; their memory may be another frame's).
        uint64_t mixed = 0, strays[nstereo::guard::kWhens] = {}, strayFresh = 0, strayOld = 0, strayByAddress = 0;
        uint64_t posBySlots[16] = {};            // bare positions matched, by our slots holding that value
        // Good frames by the verdict in force: their values of this frame's camera and of older ones, and how many of them the larger count
        // would have called another camera's (until 2026-12-23 those were shown with the pose of the frame before, or kept back).
        uint64_t goodOurs = 0, goodOlder = 0, byCount = 0;
        uint64_t unseen = 0;                     // of the game's: a camera nobody saw
        // The frames of another camera, a few a second, for the log.
        struct Other {
            uint64_t frame = 0;
            nstereo::guard::Result result;
            nstereo::guard::Evidence evidence;
            int back = 0;
            float dist = -1, angle = -1;
            bool kept = false, relabelled = false;
        };
        static constexpr int kOthers = 4;
        Other other[kOthers];
        int others = 0;
    } guard;
};
std::mutex g_statsMutex;
Stats g_stats;

// ---- Our GPU objects (the Present thread) -------------------------------------------------------------------

ComPtr<ID3D12Fence> g_fence;
std::atomic<uint64_t> g_fenceValue{0};  // the last value queued
ComPtr<ID3D12CommandAllocator> g_alloc[kRing];
ComPtr<ID3D12GraphicsCommandList> g_list[kRing];
uint64_t g_listDone[kRing] = {};
int g_nextList = 0;
ID3D12CommandQueue* g_gpuQueue = nullptr;

bool EnsureGpu(ID3D12CommandQueue* queue) {
    if (g_fence && g_gpuQueue == queue) return true;
    ComPtr<ID3D12Device> device;
    if (FAILED(queue->GetDevice(IID_PPV_ARGS(&device)))) return false;
    if (!g_fence && FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence)))) return false;
    for (int i = 0; i < kRing; ++i) {
        if (g_alloc[i]) continue;
        if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_alloc[i]))) ||
            FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_alloc[i].Get(), nullptr,
                                             IID_PPV_ARGS(&g_list[i])))) {
            Log("native: could not make our command lists: the replay is off");
            g_alloc[i].Reset();
            return false;
        }
        g_list[i]->Close();
    }
    g_gpuQueue = queue;
    return true;
}

// ---- Reading and writing upload memory (guarded) -----------------------------------------------------------

// Upload heaps are write-combined on the CPU side: streaming loads read them many times faster.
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

bool TryEqual(const uint8_t* at, const void* want, size_t n) {
    __try {
        return std::memcmp(at, want, n) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// ---- The patch jobs (worker thread) --------------------------------------------------------------------------

using Saved = nstereo::PatchRec;  // one write: its place, what it replaces and the new bytes

// A constant buffer in a table the right eye's lists bind, and the frames since its descriptor was written.
struct TableCbvRange {
    uint64_t va = 0;
    uint32_t size = 0, age = 0;
};

struct Job {
    uint64_t waitA = 0, signalB = 0, waitC = 0, signalD = 0;
    std::vector<Range> regions;  // what the right eye's lists bind (merged), and nothing else
    std::vector<Range> wide;     // not merged: every CBV made in the frame and the learned places, bound or not
    std::vector<TableCbvRange> tableCbvs;  // the log's: which descriptor names a skipped place
    std::vector<nstereo::EyeCamera> cams;
    std::vector<uint8_t> sources;  // each camera's source (camwrite::CameraCandidate)
    float ours[16] = {};           // the left eye's camera written this frame (the log's comparison)
    int current = -1;              // the index in `cams` of the camera this image was drawn with (ours)
    float shift = 0;
    bool patchPos = true;
    bool snap = false;  // this frame's two images are written out: its patch counts go into the note
    uint32_t snapSeq = 0;
    size_t listsRun = 0, listsShadow = 0, listsSkipped = 0;
    int64_t madeQpc = 0;  // when the Present made it (the cost line's total)
    // The camera guard: the frame this image was drawn from (the tag's: the key both eyes' images carry); the
    // camera values of other frames and the game's own (compared only: what each is, and how many frames before
    // this one's it was written); what each of `cams` is, and its slots; and the two lenses as a projection's
    // vertical scale (0: not known).
    uint64_t frame = 0;
    uint64_t recordOf = 0;  // the frame its camera was written in
    std::vector<nstereo::guard::Cam> gameCams;
    std::vector<nstereo::EyeCamera> gameEyes;  // the same, whole (CountCamera)
    std::vector<nstereo::guard::When> gameWhen;
    std::vector<int> gameBack;
    std::vector<nstereo::guard::When> camWhen;
    std::vector<uint8_t> slotMasks;
    float oursP11 = 0, gameP11 = 0;
};

// What the snapped frame's right eye was made with (written by the worker before the frame's last signal, read
// by the snap's thread after it).
struct SnapInfo {
    uint32_t seq = 0;
    bool patchRan = false, paused = false;
    float shift = 0, left[16] = {};
    uint64_t counts[nstereo::kPatchKinds] = {};
    uint64_t offByWord = 0, orphans = 0;
    int overCap = 0;
    size_t listsRun = 0, listsShadow = 0, listsSkipped = 0;
};
std::mutex g_snapInfoMutex;
SnapInfo g_snapInfo;

std::mutex g_jobMutex;
std::condition_variable g_jobCv;
std::deque<Job> g_jobs;
std::atomic<int> g_jobsQueued{0};

std::atomic<bool> g_searchWanted{false};
std::atomic<uint64_t> g_patchPausedUntil{0};  // GetTickCount64: no patching before (frames collapsing)
std::atomic<uint64_t> g_queueLists[4] = {};    // lists submitted: present queue, other direct, compute, copy
std::atomic<uint64_t> g_gameSlotHitMs{0};  // when a game slot's camera last matched (keeps them in the job)
std::atomic<uint64_t> g_binds[nstereo::kBindCounts] = {};  // bindings seen, added up as each list is closed (NoteClosed)

std::mutex g_learnMutex;
std::vector<Range> g_learned;  // regions where camera matrices were found

void Learn(const Range& r) {
    std::lock_guard lock(g_learnMutex);
    for (const Range& x : g_learned)
        if (x.va == r.va) return;
    if (g_learned.size() >= 64) g_learned.erase(g_learned.begin());
    g_learned.push_back(r);
}

std::vector<Range> Learned() {
    std::lock_guard lock(g_learnMutex);
    return g_learned;
}

// Waits (bounded) for our fence to reach `value`.
bool WaitFence(uint64_t value, HANDLE event, double* waitedMs) {
    const int64_t t0 = Qpc();
    if (g_fence->GetCompletedValue() < value) {
        g_fence->SetEventOnCompletion(value, event);
        WaitForSingleObject(event, kFenceWaitMs);
    }
    if (waitedMs) *waitedMs = Ms(Qpc() - t0);
    return g_fence->GetCompletedValue() >= value;
}

// What one frame's constants said (nstereo/EyeScan.h).
using Diag = nstereo::ScanDiag;
std::atomic<bool> g_dumpWanted{false};

std::mutex g_diagMutex;
Diag g_lastDiag;
float g_ours[16] = {};
std::atomic<uint32_t> g_measuredP00{0}, g_measuredP11{0};  // float bits: the main lens drawn (0: none yet)
std::atomic<uint32_t> g_measuredA{0}, g_measuredB{0};      // ... and its depth: d = a + b / z
std::atomic<uint64_t> g_measuredAt{0};

// ---- The scan (nstereo/EyeScan.h): the frame's constants read into our memory, then a plan of writes ----------

std::atomic<bool> g_slowScan{false};    // `slowscan`: the scan without the prefilter (the reference; 30 ms a frame)
std::atomic<bool> g_verifyFast{false};  // `verifyfast`: every 16th frame both scans run and their plans are compared
std::atomic<bool> g_fastPatch{true};    // `fastpatch off`: the writes one by one, as before (nstereo/PatchApply.h)

// The worker's own memory (RunJob runs on one thread).
struct Scratch {
    std::vector<__m128i> mem, copy;
    std::vector<nstereo::ScanRegion> regions;
    std::vector<size_t> rangeOf;  // each region's index in `ranges`
    const std::vector<Range>* ranges = nullptr;  // what was read: the job's, or `all`
    std::vector<Range> all;       // the job's ranges and the wider ones, merged (the old way)
    bool fellBack = false;        // the plan is from `all`
    int64_t readQpc = 0;          // when the read began
};

// `ranges`, read once into `s->mem` (upload memory is write-combined: one streaming read, then every look
// is at our copy). Ranges that cannot be read are left out. `now` false: each only gets its place there, and the scan fetches
// it a piece at a time (ScanParams::read).
void ReadRegions(const std::vector<Range>& ranges, Scratch* s, bool now = true) {
    s->regions.clear();
    s->rangeOf.clear();
    s->ranges = &ranges;
    s->readQpc = Qpc();
    size_t total = 0;
    for (size_t i = 0; i < ranges.size(); ++i) {
        const Range& r = ranges[i];
        uint8_t* cpu = nullptr;
        size_t avail = 0;
        if (!nsprobe::UploadCpu(r.va, &cpu, &avail) || !cpu) continue;
        const size_t len = static_cast<size_t>(std::min<uint64_t>(r.size, avail)) & ~size_t{15};
        if (len < 64) continue;
        nstereo::ScanRegion region;
        region.len = len;
        region.cpu = reinterpret_cast<uint64_t>(cpu);
        region.va = r.va;
        region.kinds = r.kinds;
        s->regions.push_back(region);
        s->rangeOf.push_back(i);
        total += len;
    }
    if (s->mem.size() < total / 16) s->mem.resize(total / 16);
    size_t at = 0, kept = 0;
    for (size_t i = 0; i < s->regions.size(); ++i) {
        nstereo::ScanRegion region = s->regions[i];
        region.data = reinterpret_cast<uint8_t*>(s->mem.data()) + at;
        if (now && !StreamRead(region.data, reinterpret_cast<const uint8_t*>(region.cpu), region.len)) continue;
        at += region.len;
        s->rangeOf[kept] = s->rangeOf[i];
        s->regions[kept++] = region;
    }
    s->regions.resize(kept);
    s->rangeOf.resize(kept);
}

// The camera guard's part of the scan's parameters: compared only, never patched.
void GuardParams(const Job& job, nstereo::ScanParams* p) {
    p->gameCams = job.gameCams.data();
    p->gameCamCount = job.gameCams.size();
    p->gameWhen = job.gameWhen.data();
    p->camWhen = job.camWhen.size() == job.cams.size() ? job.camWhen.data() : nullptr;
    p->slotMasks = job.slotMasks.size() == job.cams.size() ? job.slotMasks.data() : nullptr;
}

struct VerifyResult {
    bool ran = false, differs = false;
    int at = -1;
    size_t recsMain = 0, recsOther = 0;
    uint64_t firstAt = 0;
    int firstKind = 0;
    double otherMs = 0;
};

// The scan's helpers (nstereo/Crew.h): the worker's while it runs. `scanalone`: the worker without them.
constexpr int kScanHelpers = 3;
nstereo::Crew* g_crew = nullptr;
std::atomic<int> g_scanHelp{kScanHelpers};

// The frame's plan (nothing is written to the game's memory here). With `verifyfast`, now and then the other
// scan runs over a copy of the same bytes and the two plans are compared.
void PlanJob(const Job& job, Scratch* s, nstereo::ScanPlan* plan, double* readMs, double* matchMs, VerifyResult* verify) {
    static nstereo::ScanPlan other;
    static uint32_t verifyCount = 0;
    const int64_t t0 = Qpc();
    const bool check = g_verifyFast.load(std::memory_order_relaxed) && (verifyCount++ % 16) == 0;
    ReadRegions(job.regions, s, check);  // `verifyfast` keeps a copy of the bytes as they were read
    nstereo::ScanParams p;
    p.read = check ? nullptr : &StreamRead;
    p.crew = g_scanHelp.load(std::memory_order_relaxed) > 0 ? g_crew : nullptr;
    p.cams = job.cams.data();
    p.sources = job.sources.data();
    p.camCount = job.cams.size();
    p.current = job.current;
    p.shift = job.shift;
    p.patchPos = job.patchPos;
    p.noPatch = g_noPatch.load(std::memory_order_relaxed);
    p.noPrevVp = g_noPrevVp.load(std::memory_order_relaxed);
    p.vpFrom = g_vpFrom.load(std::memory_order_relaxed);
    p.vpMode = g_vpMode.load(std::memory_order_relaxed);
    p.dumpWanted = g_dumpWanted.load();
    GuardParams(job, &p);
    const bool fast = !g_slowScan.load(std::memory_order_relaxed);
    size_t total = 0;
    for (const nstereo::ScanRegion& r : s->regions) total += r.len;
    if (check) {  // the bytes as read, before the plan's own writes into our copy
        if (s->copy.size() < total / 16) s->copy.resize(total / 16);
        std::memcpy(s->copy.data(), s->mem.data(), total);
    }
    nstereo::PlanFrame(p, s->regions.data(), s->regions.size(), fast, plan);
    *readMs = plan->siftMs;
    *matchMs = Ms(Qpc() - t0) - plan->siftMs;
    p.read = nullptr;
    if (check) {
        std::vector<nstereo::ScanRegion> again = s->regions;
        const uint8_t* mem = reinterpret_cast<const uint8_t*>(s->mem.data());
        for (nstereo::ScanRegion& r : again) r.data = reinterpret_cast<uint8_t*>(s->copy.data()) + (r.data - mem);
        const int64_t t3 = Qpc();
        nstereo::PlanFrame(p, again.data(), again.size(), !fast, &other);
        verify->otherMs = Ms(Qpc() - t3);
        verify->ran = true;
        verify->at = nstereo::PlanDiff(*plan, other);
        verify->differs = verify->at >= 0;
        verify->recsMain = plan->recs.size();
        verify->recsOther = other.recs.size();
        if (verify->differs) {
            const size_t i = static_cast<size_t>(verify->at);
            const Saved* rec = i < plan->recs.size() ? &plan->recs[i] : (i < other.recs.size() ? &other.recs[i] : nullptr);
            if (rec) {
                verify->firstAt = rec->at;
                verify->firstKind = rec->kind;
            }
        }
    }
    // Nothing of any camera (no lens, no view, no matrix of ours) in anything the lists bind, as far as their
    // bindings are known here: the wider look, as before 8u, so a way of binding we do not see costs nothing that
    // worked. (A frame drawn with the game's own camera shows its lens and view: not this.)
    s->fellBack = false;
    const Diag& d = plan->diag;
    if (plan->recs.empty() && !d.overCap && !d.offByWord && !d.insane && !d.lensCount && !d.haveView && !job.wide.empty()) {
        const int64_t t4 = Qpc();
        std::vector<Range> all = job.regions;
        all.insert(all.end(), job.wide.begin(), job.wide.end());
        s->all = nstereo::MergeRanges(std::move(all), 64u << 10);
        ReadRegions(s->all, s);
        nstereo::PlanFrame(p, s->regions.data(), s->regions.size(), fast, plan);
        s->fellBack = !plan->recs.empty();
        *matchMs += Ms(Qpc() - t4);
    }
}

std::mutex g_lastRegionsMutex;
std::vector<Range> g_lastRegions;  // the last job's ranges (the search says whether a hit was in them)

// ---- The skipped places, and the places nothing of the right eye binds (nstereo/BoundPlaces.h, the log's) -------

std::mutex g_skipMutex;
nstereo::SkipBook g_skipBook;  // g_skipMutex: the worker's, read by the Keeper once a second

// This frame's skipped places (`which`: their records), noted once the queue has gone on.
void NoteSkipped(const Job& job, const std::vector<Saved>& recs, const std::vector<uint32_t>& which, int64_t readQpc,
                 int64_t writeQpc) {
    std::vector<nstereo::SkipNote> notes;
    notes.reserve(which.size());
    for (const uint32_t i : which) {
        const Saved& rec = recs[i];
        nstereo::SkipNote n;
        n.va = rec.va;
        n.from = rec.from;
        n.kind = rec.kind;
        n.was = nstereo::WhoseValue(rec.original, rec.size, job.cams.data(), job.cams.size(), job.current);
        uint8_t now[64] = {};
        if (TryWrite(now, reinterpret_cast<const uint8_t*>(rec.at), rec.size))  // a guarded copy, out of the game's memory
            n.now = nstereo::WhoseValue(now, rec.size, job.cams.data(), job.cams.size(), job.current);
        for (const TableCbvRange& c : job.tableCbvs)  // the newest descriptor that names it
            if (rec.va >= c.va && rec.va < c.va + c.size && (n.descriptorAge < 0 || static_cast<int32_t>(c.age) < n.descriptorAge))
                n.descriptorAge = static_cast<int32_t>(c.age);
        notes.push_back(n);
    }
    std::lock_guard skipLock(g_skipMutex);
    g_skipBook.Frame(notes, Ms(readQpc - job.madeQpc), Ms(writeQpc - job.madeQpc));
}

constexpr uint32_t kLookEvery = 32;  // frames

// A look at the rest of the memory the scan used to patch: which places there hold a camera's value although no
// list of the right eye binds them, and what the game does with them before the frame's end. Reads only, while the
// right eye's lists run on the GPU (nothing waits for this thread then); it stops when they are done.
struct UnboundLook {
    struct Place {
        uint64_t at, va;
        uint32_t size;
        nstereo::Whose was;
        uint8_t bytes[64];
    };
    std::vector<Place> places;
    Scratch scratch;
    nstereo::ScanPlan plan;
    std::vector<Range> one;
    bool ran = false, cut = false;
    double fromMs = 0;
};

void LookUnbound(const Job& job, uint64_t until, UnboundLook* look) {
    look->places.clear();
    look->ran = true;
    look->cut = false;
    look->fromMs = Ms(Qpc() - job.madeQpc);
    nstereo::ScanParams p;
    p.cams = job.cams.data();
    p.sources = job.sources.data();
    p.camCount = job.cams.size();
    p.current = job.current;
    p.shift = job.shift;
    constexpr uint64_t kPiece = 128u << 10;
    for (const Range& whole : nstereo::MergeRanges(job.wide, 64u << 10)) {
        for (uint64_t at = 0; at < whole.size; at += kPiece) {
            const Range r{whole.va + at, std::min(whole.size - at, kPiece), whole.kinds};
            if (nstereo::Inside(job.regions, r.va, r.size)) continue;
            if (g_fence->GetCompletedValue() >= until || look->places.size() >= 4096) {
                look->cut = true;
                return;
            }
            look->one.assign(1, r);
            ReadRegions(look->one, &look->scratch);
            nstereo::PlanFrame(p, look->scratch.regions.data(), look->scratch.regions.size(), true, &look->plan);
            for (const Saved& rec : look->plan.recs) {
                if (nstereo::Overlaps(job.regions, rec.va, rec.size)) continue;
                UnboundLook::Place& to = look->places.emplace_back();
                to.at = rec.at;
                to.va = rec.va;
                to.size = rec.size;
                to.was = nstereo::WhoseValue(rec.original, rec.size, job.cams.data(), job.cams.size(), job.current);
                std::memcpy(to.bytes, rec.original, sizeof(to.bytes));
            }
        }
    }
}

// The same places once the frame is done (the queue goes on meanwhile; the next frame's job ends the look).
void LookAgain(const Job& job, const UnboundLook& look, Stats::Cost::Unbound* out) {
    ++out->frames;
    if (look.cut) ++out->cut;
    out->places += look.places.size();
    out->fromMs += look.fromMs;
    for (const UnboundLook::Place& p : look.places) ++out->was[static_cast<int>(p.was)];
    for (const UnboundLook::Place& p : look.places) {
        if (g_jobsQueued.load(std::memory_order_acquire) > 1) break;  // this job and a waiting one
        ++out->looked;
        if (TryEqual(reinterpret_cast<const uint8_t*>(p.at), p.bytes, p.size)) {
            if (p.was == nstereo::Whose::This && !out->kept++) out->keptVa = p.va;
            continue;
        }
        ++out->changed;
        uint8_t now[64] = {};
        nstereo::Whose whose = nstereo::Whose::None;
        if (TryWrite(now, reinterpret_cast<const uint8_t*>(p.at), p.size))
            whose = nstereo::WhoseValue(now, p.size, job.cams.data(), job.cams.size(), job.current);
        ++out->now[static_cast<int>(whose)];
    }
    out->toMs += Ms(Qpc() - job.madeQpc);
}

// ---- The camera guard (worker thread) ----------------------------------------------------------------------

struct GuardNote {
    bool judged = false;
    bool byCount = false;    // the larger count of values alone would have called it another camera's (it is not)
    nstereo::guard::Result result;
    nstereo::guard::Evidence evidence;
    bool keep = false;       // kept from the headset
    bool passedOff = false;  // another camera's, let through: `guard off`
    bool passedRun = false;  // another camera's, let through: more than kMostInARow in a row, or the allowance used up
    bool recounted = false;  // another camera's whole views outnumbered ours: all its values were counted
    bool relabel = false;    // another camera of ours: shown, with `drawnFrom`'s poses
    stereo::aer::Tag drawnFrom;
    int inARow = 0;
    float dist = -1, angle = -1;  // the other camera found, from ours (metres, degrees)
    int back = 0;                 // frames before this one's it was written
};

// The frame's verdict from its plan (nstereo/CamGuard.h), and whether its images are kept from the headset.
GuardNote JudgeFrame(const Job& job, const Scratch& s, const nstereo::ScanPlan& plan) {
    namespace guard = nstereo::guard;
    static guard::Run run;
    static guard::Usual usual;
    static nstereo::ScanPlan count;  // CountCamera's work memory
    GuardNote n;
    n.judged = true;
    nstereo::ScanParams p;
    GuardParams(job, &p);
    p.cams = job.cams.data();
    p.camCount = job.cams.size();
    n.evidence = nstereo::GuardEvidence(plan, job.oursP11, job.gameP11, &p);
    uint32_t countedAll = 0;
    const size_t best = nstereo::CountOther(p, job.gameEyes.data(), plan, s.regions.data(), s.regions.size(), &count,
                                            &n.evidence, &n.recounted, &countedAll);
    const bool old = g_guardByCount.load(std::memory_order_relaxed);
    const guard::Result counted = guard::JudgeByCount(n.evidence);
    n.result = old ? counted : guard::Judge(n.evidence, usual);
    // What the lists do not bind (the wider look, when nothing bound held a camera) may be the next frame's: no verdict.
    if (s.fellBack && guard::Elsewhere(n.result.verdict)) n.result = guard::Result{};
    else if (n.result.verdict == guard::Verdict::Ours) {
        usual.Add(n.evidence);
        n.byCount = guard::Elsewhere(counted.verdict);
    }
    const bool elsewhere = guard::Elsewhere(n.result.verdict);
    if (old ? elsewhere && n.result.why != guard::Why::GameLens : n.result.verdict != guard::Verdict::Ours) {
        // Where that camera is: the one most of its values are at (`guard count`: the one counted, or the newest such). In a frame of a
        // camera nobody saw those are the older ones: only their age is of use.
        const guard::When when = n.result.verdict == guard::Verdict::Newer ? guard::When::Newer
                                 : n.result.why == guard::Why::GameView ? guard::When::Games
                                                                         : guard::When::Older;
        size_t at = best;
        if (!old) {
            at = nstereo::MostValuesAt(p, job.gameBack.data(), plan.diag, when, n.recounted ? best : p.gameCamCount, countedAll);
        } else if (at >= job.gameWhen.size() || job.gameWhen[at] != when) {
            for (at = 0; at < job.gameWhen.size() && job.gameWhen[at] != when;) ++at;
        }
        if (at < job.gameWhen.size()) {
            n.back = job.gameBack[at];
            if (n.result.why == guard::Why::GameView || n.result.why == guard::Why::OtherFrame) {
                n.dist = guard::Distance(job.gameCams[at].pos, job.ours + 12);
                n.angle = guard::AngleDeg(job.gameCams[at].fwd, job.ours + 8);
            }
            if (n.result.why == guard::Why::OtherFrame && g_guardOn.load(std::memory_order_relaxed) && g_guardLabels.load(std::memory_order_relaxed)) {
                n.drawnFrom = camwrite::TagOfFrame(static_cast<uint64_t>(static_cast<int64_t>(job.recordOf) - n.back));
                bool patched = false;
                for (const nstereo::EyeCamera& c : job.cams) patched = patched || std::memcmp(c.p, job.gameCams[at].pos, 12) == 0;
                n.relabel = guard::CanRelabel(n.result.verdict, n.back, n.drawnFrom.Usable() && n.drawnFrom.native, guard::CamOfWorld(n.drawnFrom.world),
                                              job.gameCams[at], patched, old ? 0.0f : n.dist);
            }
        }
    }
    const bool within = run.Withhold(n.relabel ? guard::Verdict::Ours : n.result.verdict);
    n.inARow = run.inARow;
    if (elsewhere && !n.relabel) {
        if (!g_guardOn.load(std::memory_order_relaxed)) n.passedOff = true;
        else if (!within) n.passedRun = true;
        else n.keep = true;
    }
    return n;
}

// How the lists of a good frame reach the views of another camera in it (the log's; once the queue has gone on).
void NoteStrays(const Job& job, const Diag& d, Stats::Guard* out) {
    const size_t others = std::min<size_t>(job.gameWhen.size(), Diag::kMostGameCams);
    for (size_t i = 0; i < others; ++i) out->strays[static_cast<int>(job.gameWhen[i])] += d.viewsAt[i];
    for (uint32_t i = 0; i < d.guardGameViews && i < Diag::kMostStrays; ++i) {
        bool table = false, fresh = false;
        for (const TableCbvRange& c : job.tableCbvs) {
            if (d.strayVa[i] < c.va || d.strayVa[i] >= c.va + c.size) continue;
            table = true;
            if (c.age == 0) {
                fresh = true;
                break;
            }
        }
        ++(fresh ? out->strayFresh : (table ? out->strayOld : out->strayByAddress));
    }
}

void RunJob(const Job& job, HANDLE event) {
    static Scratch scratch;
    static nstereo::ScanPlan plan;
    double waited = 0, waited2 = 0, readMs = 0, matchMs = 0, applyMs = 0, restoreMs = 0;
    static nstereo::Applied applied;
    const std::vector<uint32_t>&saved = applied.written, &skipped = applied.skipped;  // records of the plan
    const bool fastPatch = g_fastPatch.load(std::memory_order_relaxed);
    uint64_t counts[nstereo::kPatchKinds] = {};
    uint64_t bytes = 0, candidates = 0, stale = 0, overwritten = 0;
    static UnboundLook look;
    static uint32_t lookCount = 0;
    applied.written.clear();
    applied.skipped.clear();
    scratch.ranges = nullptr;  // it pointed into the last job
    look.ran = false;
    int64_t writeQpc = 0;
    Diag diag;
    VerifyResult verify;
    const bool paused = GetTickCount64() < g_patchPausedUntil.load();
    // Not while the game closes: a job already queued then only signals its fences, so the GPU's queue moves on.
    const bool wanted = !paused && !exiting::Quiet() && g_noPatch.load(std::memory_order_relaxed) != ~0u;
    // The scan runs NOW, while the GPU still draws the left eye from these constants: it only reads. What it
    // finds is written once the left eye's lists are done (waitA), so the queue waits for a few hundred small
    // writes, not for the scan (run44: 29 ms of scan with the queue held, 21 pairs a second).
    if (wanted) PlanJob(job, &scratch, &plan, &readMs, &matchMs, &verify);
    // The camera guard: the verdict, before either signal of this job. The right eye's image (and the flat
    // screen's copy) is queued behind signalD, so no image of this frame can be finished, and none can be picked
    // for the headset, before the frame is marked here.
    GuardNote guardNote;
    if (wanted) {
        guardNote = JudgeFrame(job, scratch, plan);
        if (guardNote.keep) {
            stereo::gameeyes::Withhold(job.frame);
            framecopy::Withhold(job.frame);
        }
        if (guardNote.relabel) stereo::gameeyes::Relabel(job.frame, guardNote.drawnFrom);
        // The scene not drawn (the pause menu): the last real pair stays up. The flat screen still gets the frame.
        static nstereo::guard::StillScene still;
        static bool stillSaid = false;
        const nstereo::guard::Evidence& ev = guardNote.evidence;
        bool held = false;
        const bool drawn = g_guardByCount.load(std::memory_order_relaxed)
                               ? ev.oursViews || ev.gameViews || ev.oursOther || ev.newer || ev.older
                               : nstereo::guard::SceneDrawn(ev, guardNote.result, guardNote.back);
        if (still.Frame(drawn, job.listsRun, &held) && !guardNote.keep)
            stereo::gameeyes::Withhold(job.frame);
        if (held) stereo::gameeyes::NoteSceneStill();
        if (held != stillSaid) {
            stillSaid = held;
            Log(held ? "native: the game draws no scene now (%zu lists a frame against %.0f: the pause menu?): the last "
                       "stereo pair stays where it was"
                     : "native: the game draws its scene again (%zu lists a frame, %.0f on average)",
                job.listsRun, still.lists);
        }
    }
    bool patchRan = false;
    const bool scanLast = wanted && g_fence->GetCompletedValue() >= job.waitA;
    if (WaitFence(job.waitA, event, &waited) && wanted) {
        patchRan = true;
        const int64_t t0 = Qpc();
        bytes = plan.bytes;
        candidates = plan.candidates;
        diag = plan.diag;
        writeQpc = t0;
        // Only where the game's bytes are still the ones the plan was made from (the scan read them a few
        // milliseconds ago; a place the game has written since is the next frame's: left alone). What the
        // frame's lists bind is not the game's to write before the replay is done, so none should be (8u).
        nstereo::ApplyPlan(plan.recs, fastPatch, &applied);
        for (const uint32_t i : saved) ++counts[plan.recs[i].kind];
        stale = skipped.size();
        for (size_t i = 0; i < scratch.regions.size(); ++i)
            if (scratch.regions[i].any) Learn((*scratch.ranges)[scratch.rangeOf[i]]);
        applyMs = Ms(Qpc() - t0);
    }
    g_fence->Signal(job.signalB);  // always: the queue never stays waiting (and first: the right eye's lists start now)
    {
        // The lens drawn: the most common main projection of the frame (the layer is told it, render/NsReplay.h). Not of a frame
        // drawn with the game's own camera: the pairs after it were shown with its lens (runs 80 and 81: 45 degrees for our 84,
        // the whole picture small for a frame or a few, 73 and 19 changes of the eye's size).
        const bool gameFrame = guardNote.judged && guardNote.result.verdict == nstereo::guard::Verdict::Games;
        int best = -1;
        for (int i = 0; i < diag.lensCount && !gameFrame; ++i)
            if (best < 0 || diag.lens[i].n > diag.lens[best].n) best = i;
        if (best >= 0) {
            uint32_t a, b;
            std::memcpy(&a, &diag.lens[best].p00, 4);
            std::memcpy(&b, &diag.lens[best].p11, 4);
            g_measuredP00.store(a, std::memory_order_relaxed);
            g_measuredP11.store(b, std::memory_order_relaxed);
            std::memcpy(&a, &diag.lens[best].a, 4);
            std::memcpy(&b, &diag.lens[best].b, 4);
            g_measuredA.store(a, std::memory_order_relaxed);
            g_measuredB.store(b, std::memory_order_relaxed);
            g_measuredAt.store(GetTickCount64(), std::memory_order_release);
            // Each eye's temporal inputs (docs/EYE-TEMPORAL.md): the sub-pixel offset and the depth this very frame was drawn with.
            const uint32_t w = eyeinputs::Live().ImageWidth(), h = eyeinputs::Live().ImageHeight();
            eyeinputs::Offset offs[6], want;
            for (int i = 0; i < diag.offsetCount; ++i) offs[i] = {diag.offsets[i].x, diag.offsets[i].y, diag.offsets[i].n};
            upscale::Jitter asked;
            const bool jittered = w && h && eyeinputs::Live().JitterFor(job.frame, &asked);
            if (jittered) want = {2.0f * asked.x / static_cast<float>(w), -2.0f * asked.y / static_cast<float>(h), 0};
            const int off = eyeinputs::PickOffset(offs, diag.offsetCount, jittered ? &want : nullptr);
            if (off >= 0) eyeinputs::Live().NoteDrawn(job.frame, offs[off].x, offs[off].y, diag.lens[best].a, diag.lens[best].b, w, h);
        }
        std::lock_guard lock(g_diagMutex);
        const bool keepDump = !diag.haveDump && g_lastDiag.haveDump;  // a dump waits for the log
        Diag keep;
        if (keepDump) keep = g_lastDiag;
        g_lastDiag = diag;
        if (keepDump) {
            g_lastDiag.haveDump = true;
            g_lastDiag.dumpVa = keep.dumpVa;
            g_lastDiag.dumpLen = keep.dumpLen;
            std::memcpy(g_lastDiag.dump, keep.dump, sizeof(keep.dump));
        }
        if (diag.haveDump) g_dumpWanted.store(false);
        std::memcpy(g_ours, job.ours, sizeof(g_ours));
    }
    {
        std::lock_guard lock(g_lastRegionsMutex);
        g_lastRegions = *(scratch.ranges ? scratch.ranges : &job.regions);
    }
    // The queue runs the right eye's lists now: the notes for the log.
    if (patchRan) NoteSkipped(job, plan.recs, skipped, scratch.readQpc, writeQpc);
    Stats::Guard strays;
    if (guardNote.judged && guardNote.result.mixed) NoteStrays(job, plan.diag, &strays);
    if (patchRan && !scratch.fellBack && !job.wide.empty() && ++lookCount % kLookEvery == 0) LookUnbound(job, job.waitC, &look);
    WaitFence(job.waitC, event, &waited2);  // the right eye's lists are done
    // Three right eyes in 2 s that took the GPU over 100 ms each (run23's GPU hang began so): a 5 s pause.
    static nstereo::PatchPause pause;
    if (!paused && !g_loadOld.load(std::memory_order_relaxed) &&
        GetTickCount64() >= g_quietUntil.load(std::memory_order_relaxed) && pause.Ran(waited2, GetTickCount64()) &&
        !g_noPause.load(std::memory_order_relaxed)) {
        g_patchPausedUntil.store(GetTickCount64() + nstereo::PatchPause::kPauseMs);
        Log("native: PATCHING PAUSED for %.0f s: three right eyes within 2 s took the GPU over %.0f ms each (the right eye "
            "shows the left's view meanwhile)", static_cast<double>(nstereo::PatchPause::kPauseMs) / 1000.0,
            nstereo::PatchPause::kGpuMs);
        LogFlush();
    }
    {
        const int64_t t0 = Qpc();
        overwritten = nstereo::RestorePlan(plan.recs, saved, fastPatch);  // where our value is still there
        restoreMs = Ms(Qpc() - t0);
    }
    if (flicker::Asked()) {  // before signalD, so before the frame's images can be picked for the headset
        uint32_t notes = guardNote.keep ? flicker::kNoteWithheld : 0u;
        if (guardNote.judged && nstereo::guard::Elsewhere(guardNote.result.verdict) && !guardNote.relabel) notes |= flicker::kNoteOtherCamera;
        if (guardNote.judged && guardNote.result.verdict == nstereo::guard::Verdict::Unknown) notes |= flicker::kNoteNoCamera;
        if (guardNote.relabel) notes |= flicker::kNoteRelabelled;
        if (saved.empty()) notes |= flicker::kNoteRightAsLeft;
        if (stale || overwritten) notes |= flicker::kNoteRightPart;
        flicker::g_notes.Add(job.frame, notes);
    }
    if (job.snap) {
        std::lock_guard lock(g_snapInfoMutex);
        g_snapInfo = SnapInfo{};
        g_snapInfo.seq = job.snapSeq;
        g_snapInfo.patchRan = patchRan;
        g_snapInfo.paused = paused;
        g_snapInfo.shift = job.shift;
        std::memcpy(g_snapInfo.left, job.ours, sizeof(g_snapInfo.left));
        for (int k = 0; k < nstereo::kPatchKinds; ++k) g_snapInfo.counts[k] = counts[k];
        g_snapInfo.offByWord = diag.offByWord;
        g_snapInfo.orphans = diag.orphans;
        g_snapInfo.overCap = diag.overCap;
        g_snapInfo.listsRun = job.listsRun;
        g_snapInfo.listsShadow = job.listsShadow;
        g_snapInfo.listsSkipped = job.listsSkipped;
    }
    g_fence->Signal(job.signalD);
    const double totalMs = job.madeQpc ? Ms(Qpc() - job.madeQpc) : 0.0;
    Stats::Cost::Unbound unbound;
    if (look.ran) LookAgain(job, look, &unbound);
    if (verify.ran && verify.differs)
        Log("native: verifyfast: THE TWO SCANS DIFFER: the first difference at record %d (%zu records %s, %zu %s), a %s at "
            "0x%llX",
            verify.at, verify.recsMain, g_slowScan.load() ? "without the prefilter" : "with the prefilter", verify.recsOther,
            g_slowScan.load() ? "with it" : "without it", nstereo::PatchKindName(static_cast<uint8_t>(verify.firstKind)),
            static_cast<unsigned long long>(verify.firstAt));
    if (guardNote.judged && (nstereo::guard::Elsewhere(guardNote.result.verdict) || guardNote.recounted) &&
        g_guardLog.load(std::memory_order_relaxed)) {
        const nstereo::guard::Evidence& e = guardNote.evidence;
        Log("native: guard: frame %llu was drawn with %s%s: values at this frame's camera %u (%u of them whole views), "
            "at an older one of ours %u, at a newer one %u, at the game's own %u; the other camera is %d frames older, "
            "%.3f m and %.2f deg from ours (-1: none); main projections with our lens %u, with the game's %u; %d in a "
            "row: %s",
            static_cast<unsigned long long>(job.frame), nstereo::guard::VerdictName(guardNote.result.verdict),
            guardNote.result.why == nstereo::guard::Why::GameLens ? " (our place, the game's lens)" : "",
            e.oursViews + e.oursOther, e.oursViews, e.older, e.newer, e.gameViews, guardNote.back, guardNote.dist,
            guardNote.angle, e.oursLens, e.gameLens, guardNote.inARow,
            !nstereo::guard::Elsewhere(guardNote.result.verdict) ? "shown (the whole views alone said another camera)"
            : guardNote.relabel ? "shown with that camera's pose"
            : guardNote.keep ? "kept from the headset (the pair before it stays up)"
                           : (guardNote.passedOff ? "let through (guard off)"
                                                  : "let through (too many in a row, or over the allowance)"));
    }
    std::lock_guard lock(g_statsMutex);
    {
        Stats::Guard& g = g_stats.guard;
        if (!guardNote.judged) {
            ++g.notScanned;
        } else {
            ++g.verdict[static_cast<int>(guardNote.result.verdict)];
            if (guardNote.keep) ++g.kept;
            if (guardNote.relabel) ++g.relabelled;
            if (guardNote.passedOff) ++g.passedOff;
            if (guardNote.passedRun) ++g.passedRun;
            if (guardNote.result.why == nstereo::guard::Why::GameLens) ++g.byLens;
            if (guardNote.result.mixed) ++g.mixed;
            if (guardNote.result.gameLensOnly) ++g.gameLensOnly;
            if (guardNote.recounted) ++g.recounted;
            if (guardNote.recounted && guardNote.result.verdict == nstereo::guard::Verdict::Ours) ++g.byViews;
            if (guardNote.byCount) ++g.byCount;
            if (guardNote.result.verdict == nstereo::guard::Verdict::Ours) {
                g.goodOurs += guardNote.evidence.oursViews + guardNote.evidence.oursOther;
                g.goodOlder += guardNote.evidence.older;
            }
            if (guardNote.result.why == nstereo::guard::Why::Unseen) ++g.unseen;
            if (nstereo::guard::Elsewhere(guardNote.result.verdict) && g.others < Stats::Guard::kOthers)
                g.other[g.others++] = {job.frame, guardNote.result, guardNote.evidence, guardNote.back, guardNote.dist, guardNote.angle,
                                       guardNote.keep, guardNote.relabel};
            if (guardNote.result.verdict == nstereo::guard::Verdict::Older)
                ++g.back[guardNote.back <= 1 ? 0 : (guardNote.back == 2 ? 1 : 2)];
            for (int i = 0; i < nstereo::guard::kWhens; ++i) g.strays[i] += strays.strays[i];
            g.strayFresh += strays.strayFresh;
            g.strayOld += strays.strayOld;
            g.strayByAddress += strays.strayByAddress;
            if (guardNote.dist >= 0) {
                g.distSum += guardNote.dist;
                g.distMax = std::max(g.distMax, static_cast<double>(guardNote.dist));
                ++g.distCount;
            }
            for (int i = 0; i < 16; ++i) g.posBySlots[i] += plan.diag.posBySlots[i];
        }
    }
    ++g_stats.patchJobs;
    g_stats.cost.jobs += 1;
    g_stats.cost.readMs += readMs;
    g_stats.cost.matchMs += matchMs;
    g_stats.cost.pass1Ms += plan.pass1Ms;
    g_stats.cost.invBitsMs += plan.invBitsMs;
    g_stats.cost.pass2Ms += plan.pass2Ms;
    g_stats.cost.inverses += plan.inverses;
    g_stats.cost.applyMs += applyMs;
    g_stats.cost.restoreMs += restoreMs;
    g_stats.cost.waitLeftMs += waited;
    g_stats.cost.waitRightMs += waited2;
    g_stats.cost.totalMs += totalMs;
    g_stats.cost.totalMsMax = std::max(g_stats.cost.totalMsMax, totalMs);
    g_stats.cost.bytes += bytes;
    g_stats.cost.candidates += candidates;
    g_stats.cost.stale += stale;
    g_stats.cost.overwritten += overwritten;
    if (patchRan && scratch.fellBack) ++g_stats.cost.fellBack;
    if (scanLast) ++g_stats.cost.scanLast;
    if (look.ran) {
        Stats::Cost::Unbound& u = g_stats.cost.unbound;
        u.frames += unbound.frames;
        u.cut += unbound.cut;
        u.places += unbound.places;
        u.looked += unbound.looked;
        u.changed += unbound.changed;
        u.kept += unbound.kept;
        if (unbound.keptVa) u.keptVa = unbound.keptVa;
        u.fromMs += unbound.fromMs;
        u.toMs += unbound.toMs;
        for (int i = 0; i < 4; ++i) {
            u.was[i] += unbound.was[i];
            u.now[i] += unbound.now[i];
        }
    }
    if (verify.ran) {
        ++g_stats.cost.verified;
        if (verify.differs) ++g_stats.cost.verifyDiffers;
        g_stats.cost.verifyOtherMs += verify.otherMs;
        g_stats.cost.verifyMainMs += matchMs;
    }
    uint64_t total = 0;
    for (int k = 0; k < nstereo::kPatchKinds; ++k) {
        g_stats.patched[k] += counts[k];
        total += counts[k];
    }
    if (!total) ++g_stats.framesNoPatch;
    if (diag.overCap) {
        ++g_stats.refused;
        g_stats.refusedKind = diag.overCap;
    }
    g_stats.insane += diag.insane;
    for (int i = 0; i < 5; ++i) g_stats.bySource[i] += diag.bySource[i];
    if (diag.bySource[1] + diag.bySource[2] + diag.bySource[3] + diag.bySource[4])
        g_gameSlotHitMs.store(GetTickCount64(), std::memory_order_relaxed);
    for (int i = 0; i < nstereo::kRangeKinds; ++i) g_stats.byKind[i] += diag.byKind[i];
    if (!total) g_searchWanted.store(true, std::memory_order_release);  // where IS the camera? (Search)
    g_stats.regionBytes += bytes;
    const double patchMs = readMs + matchMs + applyMs;  // the scan and its writes
    g_stats.patchMsSum += patchMs;
    g_stats.patchMsMax = std::max(g_stats.patchMsMax, patchMs);
    g_stats.gpuWaitMsMax = std::max(g_stats.gpuWaitMsMax, std::max(waited, waited2));
}

// When a frame patched NOTHING (at most every 5 s, the worker idle): every CPU-visible buffer the game made,
// read for the cameras the renderer may have used, smallest first, 1.5 s at most. Says where each hit is and
// whether it was in the ranges the last frame read (and from which binding), and learns 64 KB around it.
void Search() {
    camwrite::CameraCandidate cands[camwrite::kCandidates];
    const size_t nc = camwrite::CameraCandidates(cands, camwrite::kCandidates);
    std::vector<nstereo::EyeCamera> cams;
    std::vector<uint8_t> sources;
    for (size_t i = 0; i < nc && cams.size() < 12; ++i) {
        bool dup = false;
        for (const nstereo::EyeCamera& c : cams)
            dup |= std::memcmp(c.p, cands[i].world + 12, 12) == 0 && std::memcmp(c.f, cands[i].world + 8, 12) == 0;
        if (dup) continue;
        cams.push_back(nstereo::MakeEyeCamera(cands[i].world));
        sources.push_back(cands[i].source);
    }
    if (cams.empty()) return;
    static uint64_t vas[16384], sizes[16384];
    const size_t n = nsprobe::UploadList(vas, sizes, 16384);
    std::vector<size_t> order(n);
    for (size_t i = 0; i < n; ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [](size_t a, size_t b) { return sizes[a] < sizes[b]; });
    std::vector<Range> read;
    {
        std::lock_guard lock(g_lastRegionsMutex);
        read = g_lastRegions;
    }
    std::vector<__m128i> buf((1u << 20) / 16);
    const int64_t t0 = Qpc();
    uint64_t bytes = 0;
    int hits = 0;
    bool outOfTime = false;
    for (size_t oi = 0; oi < n && hits < 8 && !outOfTime; ++oi) {
        const size_t bi = order[oi];
        const uint64_t limit = std::min<uint64_t>(sizes[bi], 64ull << 20);
        for (uint64_t off = 0; off < limit && hits < 8; off += 1u << 20) {
            if (Ms(Qpc() - t0) > 1500 || exiting::Quiet()) {
                outOfTime = true;
                break;
            }
            uint8_t* cpu = nullptr;
            size_t avail = 0;
            if (!nsprobe::UploadCpu(vas[bi] + off, &cpu, &avail) || !cpu) break;
            const size_t len = static_cast<size_t>(std::min<uint64_t>({1u << 20, limit - off, avail})) & ~size_t{15};
            if (len < 64 || !StreamRead(buf.data(), cpu, len)) break;
            bytes += len;
            const auto* base = reinterpret_cast<const uint8_t*>(buf.data());
            for (size_t o = 0; o + 64 <= len && hits < 8; o += 16) {
                float m[16];
                std::memcpy(m, base + o, 64);
                bool tr = false;
                for (size_t ci = 0; ci < cams.size(); ++ci) {
                    const nstereo::PatchKind kind = nstereo::Classify(m, cams[ci], &tr);
                    if (kind == nstereo::kNone) continue;
                    const uint64_t va = vas[bi] + off + o;
                    uint32_t kinds = 0;
                    bool inRead = false;
                    for (const Range& r : read)
                        if (va >= r.va && va < r.va + r.size) {
                            inRead = true;
                            kinds |= r.kinds;
                        }
                    std::string from;
                    for (int k = 0; k < nstereo::kRangeKinds; ++k)
                        if (kinds & (1u << k)) from += std::string(from.empty() ? "" : "+") + nstereo::RangeKindName(k);
                    Log("native: search: a %s of %s at va 0x%llX (buffer 0x%llX, %llu bytes, +0x%llX): %s", 
                        nstereo::PatchKindName(kind), sources[ci] == 0 ? "OUR camera" : "the game's own camera",
                        static_cast<unsigned long long>(va), static_cast<unsigned long long>(vas[bi]),
                        static_cast<unsigned long long>(sizes[bi]), static_cast<unsigned long long>(va - vas[bi]),
                        inRead ? ("in the ranges the frame read (" + from + ")").c_str()
                               : "NOT in any range the frame read: learned for the next frames");
                    const uint64_t page = (va & ~0xFFFFull);
                    Learn({page, std::min<uint64_t>(0x10000, vas[bi] + sizes[bi] - page), nstereo::kFromLearned});
                    ++hits;
                    o += 48;
                    break;
                }
            }
        }
    }
    Log("native: search: %d camera matrices found in %.0f MB of %zu CPU-visible buffers in %.0f ms%s", hits,
        static_cast<double>(bytes) / 1048576.0, n, Ms(Qpc() - t0), outOfTime ? " (the 1.5 s budget ran out)" : "");
}

std::atomic<uint32_t> g_screenW{0}, g_screenH{0};  // the back buffer's size (the main view's)

// The scene's target sizes this second (the largest colour drawn with a depth target, and that depth).
std::atomic<uint32_t> g_sceneColW{0}, g_sceneColH{0}, g_sceneDepW{0}, g_sceneDepH{0};

// The parts of the image the eyes never see, from what the headset was last given (nstereo/EyeCut.h). `on`: the game draws
// our camera and the right eye is replayed. The Present thread, once a frame.
void UpdateCut(bool on) {
    nstereo::EyeCut cut;
    const int border = g_cutBorder.load(std::memory_order_relaxed);
    nstereo::KeptPart kept[2];
    if (on && border >= 0 && upscale::eyes::Kept(kKeptFreshMs, kept) && kept[0].imgW == g_screenW.load(std::memory_order_relaxed) &&
        kept[0].imgH == g_screenH.load(std::memory_order_relaxed))
        cut = nstereo::MakeCut(kept, border);
    // With the narrower view (comfort) both eyes would leave out the far sides: they are drawn in turns.
    static uint64_t turn = 0;
    listmirror::SetCut(nstereo::InTurns(cut, ++turn), &nsprobe::TargetSize);
    static nstereo::EyeCut said;
    static uint64_t saidMs = 0;
    if (cut.Same(said) || (saidMs && GetTickCount64() - saidMs < 1000)) return;
    said = cut;
    saidMs = GetTickCount64();
    if (cut.On())
        Log("native: cut: of %dx%d the left eye draws columns %d to %d, rows %d to %d (%.1f %% spared), the right eye columns %d to %d, "
            "rows %d to %d (%.1f %% spared)",
            cut.width, cut.height, cut.eye[0].left, cut.eye[0].right, cut.eye[0].top, cut.eye[0].bottom, 100.0 * cut.Spared(0), cut.eye[1].left,
            cut.eye[1].right, cut.eye[1].top, cut.eye[1].bottom, 100.0 * cut.Spared(1));
    else
        Log("native: cut: off: whole images are drawn (%s)",
            border < 0 ? "the word is off" : !on ? "the game does not draw our camera, or no right eye"
                                                 : "no new pair in the headset, not upscaled, or nothing to spare");
}

// What a list is, for the log's times.
listtimes::What Describe(const nstereo::ListNotes& n, int number) {
    listtimes::What w;
    w.number = number;
    const uint32_t sw = g_screenW.load(std::memory_order_relaxed), sh = g_screenH.load(std::memory_order_relaxed);
    for (const nstereo::ListNotes::Drawn& d : n.drawn) {
        char b[96];
        std::snprintf(b, sizeof(b), "%s%u x %s %ux%u%s", w.text.empty() ? "" : "; ", d.times, nsprobe::FormatName(d.format).c_str(), d.w, d.h,
                      d.depth ? (d.color ? " + depth" : " depth alone") : "");
        if (w.text.size() < 160) w.text += b;
        const int kind = d.w != sw || d.h != sh ? listtimes::kSmaller : d.depth ? listtimes::kScene : listtimes::kFullScreen;
        if (w.kind == listtimes::kOther || kind < w.kind) w.kind = kind;
    }
    if (n.HudOnly()) w.kind = listtimes::kHud;
    return w;
}

// Whether a target can only be one of the HUD's small pictures (text, icons): known, smaller than the screen, not of its shape.
bool SmallPicture(uint64_t target) {
    uint32_t w = 0, h = 0;
    const uint32_t sw = g_screenW.load(std::memory_order_relaxed), sh = g_screenH.load(std::memory_order_relaxed);
    return nsprobe::TargetSize(target, &w, &h) && w < sw && h < sh && !reload::PictureShaped(w, h, sw, sh);
}

// ---- What the mirrors' notes need from here (render/ListMirror.h NoteHooks), on the recording threads -------------------

const nstereo::RootLayout* NoteLayout(uint64_t signature) { return g_roots.Get(signature); }

void NoteBegin(void* mirror) { depthprobe::OnReset(mirror); }

// A pass's targets: `count` render targets, the first one's descriptor and the depth target's. `ui`: the VR UI's own texture.
void NoteTargets(void* mirror, nstereo::ListNotes* notes, unsigned count, uint64_t target0, uint64_t depth, bool ui) {
    // While nobody asks which lists are the HUD's, every other pass counts as other work: none is judged by half of what it does.
    if (ui) ++notes->uiPasses;
    else if ((target0 || depth) && !(target0 && HudWatched() && SmallPicture(target0))) ++notes->otherWork;
    if (g_gpuTime.load(std::memory_order_relaxed)) {
        uint32_t w = 0, h = 0;
        int format = 0;
        if (nsprobe::TargetKind(target0 ? target0 : depth, &w, &h, &format)) notes->Draws(w, h, format, target0 != 0, depth != 0);
    }
    const uint32_t sw = g_screenW.load(std::memory_order_relaxed), sh = g_screenH.load(std::memory_order_relaxed);
    nsprobe::TargetLook d;
    // Depth-only at another size: a shadow pass.
    bool shadow = false, scene = false;
    if (depth && nsprobe::LookAtTarget(depth, &d)) {
        shadow = count == 0 && nstereo::ShadowTarget(d.width, d.height, sw, sh);
        scene = d.width == sw && d.height == sh;
        if ((reload::view::Wants() || blade::draw::Wants() || slash::Wants() || sparks::Wants() || comfort::anchors::Wants() || wreck::draw::Wants() || boom::Wants() || reload::sign::Wants() || eyeinputs::Live().WantsDepth()) && reload::PictureShaped(d.width, d.height, sw, sh))
            notes->depths.Bound(d.id, static_cast<int>(count));
        nsprobe::TargetLook c;
        if (target0 && nsprobe::LookAtTarget(target0, &c) &&
            static_cast<uint64_t>(c.width) * c.height > static_cast<uint64_t>(g_sceneColW.load(std::memory_order_relaxed)) * g_sceneColH.load(std::memory_order_relaxed)) {
            g_sceneColW.store(c.width);
            g_sceneColH.store(c.height);
            g_sceneDepW.store(d.width);
            g_sceneDepH.store(d.height);
        }
    }
    ++(shadow ? notes->shadowPasses : notes->otherPasses);
    if (scene) {
        ++notes->scenePasses;
        depthprobe::OnTargets(mirror, depth, count);
    }
}

// A list is closed: its counts, for the log.
void NoteClosed(const nstereo::ListNotes& notes) {
    const nstereo::ListNotes::Counts& c = notes.counts;
    for (int i = 0; i < nstereo::kBindCounts; ++i)
        if (c.bound[i]) g_binds[i].fetch_add(c.bound[i], std::memory_order_relaxed);
    if (c.tablesKnown) g_tablesKnown.fetch_add(c.tablesKnown, std::memory_order_relaxed);
    if (c.tablesUnknown) g_tablesUnknown.fetch_add(c.tablesUnknown, std::memory_order_relaxed);
    if (c.indirect) g_indirect.fetch_add(c.indirect, std::memory_order_relaxed);
    if (c.longCopies) {
        g_longCopies.fetch_add(c.longCopies, std::memory_order_relaxed);
        if (c.longestCopy > g_longestCopy.load(std::memory_order_relaxed)) g_longestCopy.store(c.longestCopy, std::memory_order_relaxed);
    }
}

constexpr listmirror::NoteHooks kNoteHooks{&NoteLayout, &NoteBegin, &NoteTargets, &NoteClosed, &frameprobe::OnTargets};

// Every 2 s while `eyes` is on, on a thread of its own: the CBVs descriptors name, read for the newest camera, so a
// fixed place that no frame's own CBVs cover is learned (the garage's, run10). Bounded to 200 ms a look.
void Discover() {
    const stereo::aer::Tag tag = camwrite::TagCurrentPresent();
    if (!tag.Usable() || !tag.native) return;
    const nstereo::EyeCamera cam = nstereo::MakeEyeCamera(tag.world);
    std::vector<Range> ranges;
    {
        std::lock_guard lock(g_cbvMutex);
        ranges.reserve(g_allCbvs.size());
        for (const auto& [loc, size] : g_allCbvs) ranges.push_back({loc, size});
    }
    if (ranges.empty()) {  // those a descriptor names now: only they can be bound
        std::unordered_map<uint64_t, uint32_t> named;
        g_table.Each([&](uint64_t, const SlotCbv& c) {
            if (named.size() < kMaxAllCbvs) named[c.va] = c.size;
        });
        ranges.reserve(named.size());
        for (const auto& [loc, size] : named) ranges.push_back({loc, size});
    }
    ranges = nstereo::MergeRanges(std::move(ranges), 64u << 10);
    std::vector<__m128i> buf;
    size_t found = 0, looked = 0;
    const int64_t t0 = Qpc();
    for (const Range& r : ranges) {
        if (Ms(Qpc() - t0) > 200 || exiting::Quiet()) break;
        ++looked;
        uint8_t* cpu = nullptr;
        size_t avail = 0;
        if (!nsprobe::UploadCpu(r.va, &cpu, &avail) || !cpu) continue;
        const size_t len = static_cast<size_t>(std::min<uint64_t>(r.size, avail)) & ~size_t{15};
        if (len < 64) continue;
        buf.resize(len / 16);
        if (!StreamRead(buf.data(), cpu, len)) continue;
        const auto* base = reinterpret_cast<const uint8_t*>(buf.data());
        for (size_t off = 0; off + 64 <= len; off += 16) {
            float m[16];
            std::memcpy(m, base + off, 64);
            bool tr = false;
            if (nstereo::Classify(m, cam, &tr) != nstereo::kNone) {
                Learn(r);
                ++found;
                break;
            }
        }
    }
    static size_t lastFound = SIZE_MAX;
    if (found != lastFound) {
        lastFound = found;
        Log("native: discovery: %zu of %zu CBV ranges looked at (of %zu) hold the newest camera's matrices; %zu places "
            "learned",
            found, looked, ranges.size(), Learned().size());
    }
}

void LogSecond() {
    Stats s;
    {
        std::lock_guard lock(g_statsMutex);
        s = g_stats;
        g_stats = Stats{};
    }
    if (!s.frames) return;
    std::string skips;
    for (int i = 1; i < static_cast<int>(ReplaySkip::kCount); ++i) {
        if (!s.skips[i]) continue;
        skips += (skips.empty() ? "" : ", ") + std::to_string(s.skips[i]) + " " +
                 nstereo::ReplaySkipName(static_cast<ReplaySkip>(i));
    }
    if (g_hudOnce.load(std::memory_order_relaxed) && s.eyes)
        Log("native: per second: hudonce: %.1f of the HUD's lists a frame not run again for the right eye, %.1f had to be (others need "
            "the states they leave)",
            static_cast<double>(s.hudSkipped) / static_cast<double>(s.eyes), static_cast<double>(s.hudStayed) / static_cast<double>(s.eyes));
    static uint64_t stallsWas = 0, wrongWas = 0;
    Log("native: per second: %llu frames, replayed %llu (%llu with the right eye's constants); skipped: %s; %.1f lists "
        "and %.1f restoring transitions a replay; game signals held %llu (released late %llu, by another queue's wait or signal %llu, "
        "as the game waited for one %llu times, %llu of them for nothing: good frames read for %.1f ms, limit %.1f, are quiet "
        "for %.1f ms, limit %.1f; %llu on queue-waited AND CPU-watched fences: unsafe)",
        static_cast<unsigned long long>(s.frames), static_cast<unsigned long long>(s.ran),
        static_cast<unsigned long long>(s.eyes), skips.empty() ? "none" : skips.c_str(),
        s.ran ? static_cast<double>(s.lists) / static_cast<double>(s.ran) : 0.0,
        s.ran ? static_cast<double>(s.restores) / static_cast<double>(s.ran) : 0.0,
        static_cast<unsigned long long>(s.held), static_cast<unsigned long long>(s.heldFlushedLate),
        static_cast<unsigned long long>(s.heldFlushedByWait), static_cast<unsigned long long>(g_stall.Stalls() - stallsWas),
        static_cast<unsigned long long>(g_stall.Wrong() - wrongWas), g_stall.LearnedMs(), g_stall.LimitMs(),
        g_stall.LearnedQuietMs(), g_stall.QuietLimitMs(),
        static_cast<unsigned long long>(s.notHoldable));
    stallsWas = g_stall.Stalls();
    wrongWas = g_stall.Wrong();
    {
        static listmirror::Stats last;
        const listmirror::Stats m = listmirror::GetStats();
        Log("native: per second: mirror recording: %llu methods hooked, %llu recordings mirrored this second, %llu "
            "mirror lists in all, %llu recordings NOT mirrored (no free mirror, the cap)",
            static_cast<unsigned long long>(m.hooked), static_cast<unsigned long long>(m.recordings - last.recordings),
            static_cast<unsigned long long>(m.mirrors), static_cast<unsigned long long>(m.noFree - last.noFree));
        last = m;
    }
    {
        static nstereo::HookCost::Sums last;
        const nstereo::HookCost::Sums d = g_descCost.Total();
        const double frames = static_cast<double>(s.frames);
        const auto each = [&](uint64_t now, uint64_t was) { return static_cast<double>(now - was) / frames; };
        Log("native: per second: descriptors (slotmap %s): %.0f constant buffers made and %.0f descriptors copied a frame, in "
            "%.0f calls; noting them took %.2f ms a frame, all recording threads together; %zu heaps, %zu slots in no heap we "
            "saw made",
            g_slotsOldRead.load(std::memory_order_relaxed) ? "OLD" : "new", each(d.made, last.made), each(d.copied, last.copied),
            each(d.made + d.copies, last.made + last.copies), each(d.ticks, last.ticks) / g_qpcPerMs, g_table.Heaps(),
            g_table.Strays());
        last = d;
    }
    if (s.patchJobs) {
        Diag d;
        float ours[16];
        {
            std::lock_guard lock(g_diagMutex);
            d = g_lastDiag;
            std::memcpy(ours, g_ours, sizeof(ours));
        }
        Log("native: per second: the constants' matrices matched OUR camera %llu times, the game's own slot 0/1/2/3 "
            "%llu/%llu/%llu/%llu times (the renderer draws from the one that matches); found in CBVs %llu, root CBVs "
            "%llu, root SRVs %llu, root UAVs %llu, copy sources %llu, learned places %llu, table CBVs %llu",
            static_cast<unsigned long long>(s.bySource[0]), static_cast<unsigned long long>(s.bySource[1]),
            static_cast<unsigned long long>(s.bySource[2]), static_cast<unsigned long long>(s.bySource[3]),
            static_cast<unsigned long long>(s.bySource[4]), static_cast<unsigned long long>(s.byKind[0]),
            static_cast<unsigned long long>(s.byKind[1]), static_cast<unsigned long long>(s.byKind[2]),
            static_cast<unsigned long long>(s.byKind[3]), static_cast<unsigned long long>(s.byKind[4]),
            static_cast<unsigned long long>(s.byKind[5]), static_cast<unsigned long long>(s.byKind[6]));
        static uint64_t lastBinds[nstereo::kBindCounts] = {};
        uint64_t b[nstereo::kBindCounts];
        for (int i = 0; i < nstereo::kBindCounts; ++i) {
            const uint64_t now = g_binds[i].load(std::memory_order_relaxed);
            b[i] = now - lastBinds[i];
            lastBinds[i] = now;
        }
        static uint64_t lastQueue[4] = {};
        uint64_t q[4];
        for (int i = 0; i < 4; ++i) {
            const uint64_t now = g_queueLists[i].load(std::memory_order_relaxed);
            q[i] = now - lastQueue[i];
            lastQueue[i] = now;
        }
        Log("native: per second: the game's lists by queue: %llu on the present queue (replayed), %llu on other direct "
            "queues, %llu on compute queues, %llu on copy queues (those are NOT replayed: their output is shared by both "
            "eyes); right eye: %llu frames refused (too many %s), %llu values refused (not finite or sane), %llu "
            "shadow-only lists not replayed (one shadow map for both eyes)",
            static_cast<unsigned long long>(q[0]), static_cast<unsigned long long>(q[1]),
            static_cast<unsigned long long>(q[2]), static_cast<unsigned long long>(q[3]),
            static_cast<unsigned long long>(s.refused), nstereo::PatchKindName(static_cast<uint8_t>(s.refusedKind)),
            static_cast<unsigned long long>(s.insane), static_cast<unsigned long long>(s.shadowSkipped));
        Log("native: per second: the game's lists bound by address: %llu root CBVs, %llu root SRVs, %llu root UAVs, "
            "%llu buffer copies, %llu descriptor tables, %llu root-constant sets, %llu immediate buffer writes",
            static_cast<unsigned long long>(b[0]), static_cast<unsigned long long>(b[1]),
            static_cast<unsigned long long>(b[2]), static_cast<unsigned long long>(b[3]),
            static_cast<unsigned long long>(b[4]), static_cast<unsigned long long>(b[5]),
            static_cast<unsigned long long>(b[6]));
        std::string lens;
        for (int i = 0; i < d.lensCount; ++i) {
            char t[160];
            const float h = std::atan(1.0f / d.lens[i].p00) * 57.29578f, v = std::atan(1.0f / d.lens[i].p11) * 57.29578f;
            std::snprintf(t, sizeof(t), "%s%.4f x %.4f = +-%.1f x +-%.1f deg (aspect %.3f) x%u", lens.empty() ? "" : "; ",
                          d.lens[i].p00, d.lens[i].p11, h, v, d.lens[i].p11 / d.lens[i].p00, d.lens[i].n);
            lens += t;
        }
        for (int i = 0; i < d.posRangeCount && i < 3; ++i) {
            const Diag::PosRange& pr = d.posRange[i];
            std::string from;
            for (int k = 0; k < nstereo::kRangeKinds; ++k)
                if (pr.kinds & (1u << k)) from += std::string(from.empty() ? "" : "+") + nstereo::RangeKindName(k);
            Log("native: last frame: %u position patches in range 0x%llX (%s), the first at +0x%X; around it: [%.3f %.3f "
                "%.3f %.3f] [%.3f %.3f %.3f %.3f] [%.3f %.3f %.3f %.3f]",
                pr.n, static_cast<unsigned long long>(pr.va), from.c_str(), pr.off, pr.around[0], pr.around[1],
                pr.around[2], pr.around[3], pr.around[4], pr.around[5], pr.around[6], pr.around[7], pr.around[8],
                pr.around[9], pr.around[10], pr.around[11]);
        }
        if (d.offByWord) Log("native: last frame: %llu matrices matched but left unpatched (nopatch/noprevvp/vpfrom)",
                             static_cast<unsigned long long>(d.offByWord));
        if (d.orphans)
            Log("native: last frame: %llu rows of this frame's camera left UNPATCHED outside every matrix matched (an "
                "unknown layout: the right eye reads the left eye's value there); the first, a %s row at 0x%llX, with the "
                "three rows before it: [%.5f %.5f %.5f %.5f] [%.5f %.5f %.5f %.5f] [%.5f %.5f %.5f %.5f] [%.5f %.5f %.5f "
                "%.5f]",
                static_cast<unsigned long long>(d.orphans), d.orphanRow == 'F' ? "forward (F | tz)" : "right (R | tx)",
                static_cast<unsigned long long>(d.orphanVa), d.orphan[0], d.orphan[1], d.orphan[2], d.orphan[3],
                d.orphan[4], d.orphan[5], d.orphan[6], d.orphan[7], d.orphan[8], d.orphan[9], d.orphan[10], d.orphan[11],
                d.orphan[12], d.orphan[13], d.orphan[14], d.orphan[15]);
        {
            std::string ranges;
            for (int i = 0; i < d.vpRangeCount; ++i) {
                std::string from;
                for (int k = 0; k < nstereo::kRangeKinds; ++k)
                    if (d.vpRange[i].kinds & (1u << k)) from += std::string(from.empty() ? "" : "+") + nstereo::RangeKindName(k);
                char t[128];
                std::snprintf(t, sizeof(t), "%s0x%llX (%s) x%u", ranges.empty() ? "" : "; ",
                              static_cast<unsigned long long>(d.vpRange[i].va), from.c_str(), d.vpRange[i].n);
                ranges += t;
            }
            Log("native: last frame: view-projections matched: %llu of this frame's camera, %llu of earlier ones "
                "(motion vectors, reprojection); in ranges: %s",
                static_cast<unsigned long long>(d.vpCurrent), static_cast<unsigned long long>(d.vpPrev),
                ranges.empty() ? "none" : ranges.c_str());
        }
        static uint64_t lastDump = 0;
        const uint64_t nowMs = GetTickCount64();
        if (d.haveDump && nowMs - lastDump >= 10000) {
            lastDump = nowMs;
            const nstereo::EyeCamera cam = nstereo::MakeEyeCamera(ours);
            Log("native: dump: 512 bytes around a view-projection of OUR camera (CPU %p), each 4x4 from that row "
                "classified against our left camera:",
                reinterpret_cast<void*>(d.dumpVa));
            for (uint32_t o = 0; o + 16 <= d.dumpLen; o += 16) {
                float f[4];
                std::memcpy(f, d.dump + o, 16);
                const char* what = "";
                if (o + 64 <= d.dumpLen) {
                    float m[16], p00, p11, pos[3], fwd[3];
                    std::memcpy(m, d.dump + o, 64);
                    bool tr = false;
                    const nstereo::PatchKind k = nstereo::Classify(m, cam, &tr);
                    if (k != nstereo::kNone) what = nstereo::PatchKindName(k);
                    else if (nstereo::MainProjection(m, &p00, &p11)) what = "projection";
                    else if (nstereo::ViewLike(m, pos, fwd)) what = "a view of ANOTHER camera";
                }
                Log("native: dump +0x%03X: %12.5f %12.5f %12.5f %12.5f  %s%s", o, f[0], f[1], f[2], f[3], what[0] ? "<- " : "",
                    what);
            }
            std::lock_guard lock(g_diagMutex);
            g_lastDiag.haveDump = false;
        }
        if (nowMs - lastDump >= 9000) g_dumpWanted.store(true);
        {
            // Sizes and pixels per degree (the owner: "pixelated even at 4K"), and each eye's frustum.
            const uint32_t sw = g_screenW.load(), sh = g_screenH.load();
            const uint32_t cw = g_sceneColW.exchange(0), ch = g_sceneColH.exchange(0), dw = g_sceneDepW.exchange(0),
                           dh = g_sceneDepH.exchange(0);
            float p00 = 0, p11 = 0;
            const uint32_t a = g_measuredP00.load(), b = g_measuredP11.load();
            std::memcpy(&p00, &a, 4);
            std::memcpy(&p11, &b, 4);
            stereo::HeadSnapshot snap;
            const bool haveSnap = xrstereo::ReadPose(&snap) && snap.valid;
            constexpr double kRadD = 0.017453292519943295;
            // Centre density: image pixels per tangent unit times one degree (d tan / d angle = 1 at the centre).
            const double ppdH = p00 > 0 ? sw * p00 / 2.0 * kRadD : 0, ppdV = p11 > 0 ? sh * p11 / 2.0 * kRadD : 0;
            double hpdH = 0, hpdV = 0;
            if (haveSnap) {
                const stereo::Fov& f = snap.eye[0].fov;
                hpdH = snap.eyeWidth / (std::tan(f.angleRight) - std::tan(f.angleLeft)) * kRadD;
                hpdV = snap.eyeHeight / (std::tan(f.angleUp) - std::tan(f.angleDown)) * kRadD;
            }
            Log("native: sizes: the swap chain (each eye's image) %ux%u; the scene drawn at %ux%u colour, %ux%u depth (the "
                "largest colour target drawn with depth this second); each eye %.1f px/deg across, %.1f up-down at the "
                "centre, the headset %.1f / %.1f (%ux%u per eye)",
                sw, sh, cw, ch, dw, dh, ppdH, ppdV, hpdH, hpdV, haveSnap ? snap.eyeWidth : 0u, haveSnap ? snap.eyeHeight : 0u);
            if (haveSnap && p00 > 0 && p11 > 0) {
                const stereo::Fov& L = snap.eye[0].fov;
                const stereo::Fov& R = snap.eye[1].fov;
                Log("native: frustum (tangents left/right/up/down): each eye rendered -%.3f/%.3f/%.3f/-%.3f (symmetric, "
                    "submitted as rendered); the headset's left eye %.3f/%.3f/%.3f/%.3f, right eye %.3f/%.3f/%.3f/%.3f",
                    1.0f / p00, 1.0f / p00, 1.0f / p11, 1.0f / p11, std::tan(L.angleLeft), std::tan(L.angleRight),
                    std::tan(L.angleUp), std::tan(L.angleDown), std::tan(R.angleLeft), std::tan(R.angleRight),
                    std::tan(R.angleUp), std::tan(R.angleDown));
            }
        }
        Log("native: last frame: the lens drawn: %s; our camera pos (%.3f %.3f %.3f) fwd (%.3f %.3f %.3f); %s view pos "
            "(%.3f %.3f %.3f) fwd (%.3f %.3f %.3f); right eye: the first view patched x-translation %.4f -> %.4f (%s)",
            lens.empty() ? "none found" : lens.c_str(), ours[12], ours[13], ours[14], ours[8], ours[9], ours[10],
            d.haveMatchedView ? "the matched" : (d.haveView ? "an UNMATCHED" : "no"),
            d.haveMatchedView ? d.matchedPos[0] : d.viewPos[0], d.haveMatchedView ? d.matchedPos[1] : d.viewPos[1],
            d.haveMatchedView ? d.matchedPos[2] : d.viewPos[2], d.haveMatchedView ? d.matchedFwd[0] : d.viewFwd[0],
            d.haveMatchedView ? d.matchedFwd[1] : d.viewFwd[1], d.haveMatchedView ? d.matchedFwd[2] : d.viewFwd[2],
            d.txBefore, d.txAfter, d.havePatch ? "the right eye's view differs from the left's" : "no view patched");
    }
    {
        const uint64_t nowMs = GetTickCount64(), until = g_patchPausedUntil.load();
        if (nowMs < until)
            Log("native: per second: PATCHING IS PAUSED for another %.0f s (slow frames): the right eye is the left's "
                "picture at the right eye's pose, with no depth; a snap or a comparison made now says nothing about the "
                "patch (`nopause` keeps it on)",
                static_cast<double>(until - nowMs) / 1000.0);
    }
    if (s.patchJobs || s.noNativeTag) {
        const double jobs = s.patchJobs ? static_cast<double>(s.patchJobs) : 1.0;
        Log("native: per second: right eye: %llu frames patched: %llu view, %llu view-proj, %llu camera world, %llu "
            "inverse view-proj, %llu position, %llu view (3 rows), %llu camera world (3 rows); %llu frames with "
            "NOTHING patched; %.0f KB of constants read a frame; "
            "patch %.2f ms avg, %.2f max; the worker waited for the GPU at most %.1f ms; %llu frames without the left "
            "eye's record",
            static_cast<unsigned long long>(s.patchJobs), static_cast<unsigned long long>(s.patched[nstereo::kView]),
            static_cast<unsigned long long>(s.patched[nstereo::kViewProj]),
            static_cast<unsigned long long>(s.patched[nstereo::kWorld]),
            static_cast<unsigned long long>(s.patched[nstereo::kInvViewProj]),
            static_cast<unsigned long long>(s.patched[nstereo::kPosition]),
            static_cast<unsigned long long>(s.patched[nstereo::kView3]),
            static_cast<unsigned long long>(s.patched[nstereo::kWorld3]),
            static_cast<unsigned long long>(s.framesNoPatch), static_cast<double>(s.regionBytes) / 1024.0 / jobs,
            s.patchMsSum / jobs, s.patchMsMax, s.gpuWaitMsMax, static_cast<unsigned long long>(s.noNativeTag));
    }
    // Where the right eye's time goes, a frame (docs/NATIVE-STEREO-RESEARCH.md 8t). The scan runs while the GPU
    // draws the left eye; the queue is held only for `patch` and `restore`. `wait`: the worker waiting for the GPU
    // (the left eye's lists after the scan, then the right eye's). `total`: from the Present to the constants
    // being back for the game's next lists.
    if (s.cost.jobs) {
        static listmirror::Stats lastMirror;
        const listmirror::Stats m = listmirror::GetStats();
        const double mirrorMs = Ms(static_cast<int64_t>(m.extraTicks - lastMirror.extraTicks));
        const uint64_t mirrorCalls = m.calls - lastMirror.calls;
        lastMirror = m;
        const Stats::Cost& c = s.cost;
        const double jobs = static_cast<double>(c.jobs), presents = c.presents ? static_cast<double>(c.presents) : 1.0;
        const double frames = static_cast<double>(s.frames);
        Log("native: cost: scan %.2f ms (%llu bytes, %llu candidates; fetch and sift %.2f + match %.2f (in order %.2f; %.0f inverses: where %.2f, in order %.2f), %s, %d helper(s)), patch %.3f, restore "
            "%.3f, replay submit %.2f (prepare %.2f, the two eye copies %.2f, the lists %.2f), wait %.2f (the left "
            "eye's GPU %.2f, the right eye's %.2f); total %.2f ms/frame (max %.1f); recording the mirrors %.2f ms/frame "
            "(%llu calls); %llu writes skipped (the game had changed the place), %llu overwritten by the game while the "
            "right eye was drawn; %llu frames patched the old, wider way; the GPU waited for the scan in %llu of %llu "
            "frames",
            (c.readMs + c.matchMs) / jobs, static_cast<unsigned long long>(c.bytes / c.jobs),
            static_cast<unsigned long long>(c.candidates / c.jobs), c.readMs / jobs, c.matchMs / jobs,
            c.pass1Ms / jobs, static_cast<double>(c.inverses) / jobs, c.invBitsMs / jobs, c.pass2Ms / jobs,
            g_slowScan.load() ? "WITHOUT the prefilter (slowscan)" : "with the prefilter",
            g_scanHelp.load(std::memory_order_relaxed) > 0 && g_crew ? kScanHelpers : 0, c.applyMs / jobs,
            c.restoreMs / jobs, c.presentMs / presents, c.prepareMs / presents, c.xrCopyMs / presents,
            c.listsMs / presents, (c.waitLeftMs + c.waitRightMs) / jobs, c.waitLeftMs / jobs, c.waitRightMs / jobs,
            c.totalMs / jobs, c.totalMsMax, frames > 0 ? mirrorMs / frames : 0.0,
            static_cast<unsigned long long>(frames > 0 ? mirrorCalls / s.frames : 0),
            static_cast<unsigned long long>(c.stale), static_cast<unsigned long long>(c.overwritten),
            static_cast<unsigned long long>(c.fellBack), static_cast<unsigned long long>(c.scanLast),
            static_cast<unsigned long long>(c.jobs));
        // Which places were skipped (docs/NATIVE-STEREO-RESEARCH.md 8u): none should be.
        const std::string skippedText = [] {
            std::lock_guard lock(g_skipMutex);
            return g_skipBook.Cut();
        }().Take();
        if (!skippedText.empty()) Log("native: skipped: %s", skippedText.c_str());
        static uint64_t lastTables[4] = {};
        const uint64_t tables[4] = {g_tablesKnown.load(std::memory_order_relaxed), g_tablesUnknown.load(std::memory_order_relaxed),
                                    g_indirect.load(std::memory_order_relaxed), g_longCopies.load(std::memory_order_relaxed)};
        if (c.unbound.frames) {
            const Stats::Cost::Unbound& u = c.unbound;
            const double looks = static_cast<double>(u.frames);
            Log("native: unbound: %.0f places a frame hold a camera's value but no list of the right eye binds them (%llu "
                "frames looked at, %llu in part; not patched): this frame's camera %.0f, a newer one %.0f, an older one "
                "%.0f; between %.1f and %.1f ms after the Present the game wrote %.0f of the %.0f looked at again, now "
                "this frame's camera %.0f, a newer one %.0f, an older one %.0f, none %.0f; %.0f still held this frame's "
                "camera (one at 0x%llX; a still head makes every camera look like this frame's)",
                static_cast<double>(u.places) / looks, static_cast<unsigned long long>(u.frames),
                static_cast<unsigned long long>(u.cut), static_cast<double>(u.was[0]) / looks,
                static_cast<double>(u.was[1]) / looks, static_cast<double>(u.was[2]) / looks, u.fromMs / looks, u.toMs / looks,
                static_cast<double>(u.changed) / looks, static_cast<double>(u.looked) / looks,
                static_cast<double>(u.now[0]) / looks, static_cast<double>(u.now[1]) / looks,
                static_cast<double>(u.now[2]) / looks, static_cast<double>(u.now[3]) / looks,
                static_cast<double>(u.kept) / looks, static_cast<unsigned long long>(u.keptVa));
            Log("native: bound: %llu table binds with a known root signature, %llu without one (their first %u descriptors are "
                "read), %llu ExecuteIndirect or bundles, %llu buffer copies longer than 64 KB (the longest ever %llu KB; their "
                "first 64 KB are read); %llu root signatures read, %llu not",
                static_cast<unsigned long long>(tables[0] - lastTables[0]),
                static_cast<unsigned long long>(tables[1] - lastTables[1]), nstereo::kUnknownTableSlots,
                static_cast<unsigned long long>(tables[2] - lastTables[2]),
                static_cast<unsigned long long>(tables[3] - lastTables[3]),
                static_cast<unsigned long long>(g_longestCopy.load(std::memory_order_relaxed) >> 10),
                static_cast<unsigned long long>(g_rootsRead.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_rootsUnread.load(std::memory_order_relaxed)));
        }
        std::memcpy(lastTables, tables, sizeof(lastTables));
        if (c.verified)
            Log("native: verifyfast: %llu frames scanned both ways this second: %s; %s %.2f ms, %s %.2f ms a frame",
                static_cast<unsigned long long>(c.verified),
                c.verifyDiffers ? "THE PLANS DIFFER (see the line above)" : "the plans are the same, bit for bit",
                g_slowScan.load() ? "without the prefilter" : "with the prefilter",
                c.verifyMainMs / static_cast<double>(c.verified),
                g_slowScan.load() ? "with the prefilter" : "without the prefilter",
                c.verifyOtherMs / static_cast<double>(c.verified));
    }
    // The camera guard (docs/CAMERA-GUARD.md).
    if (s.patchJobs) {
        namespace guard = nstereo::guard;
        const Stats::Guard& g = s.guard;
        auto slots = [](const uint64_t by[16]) {
            std::string t;
            for (int m = 0; m < 16; ++m) {
                if (!by[m]) continue;
                std::string names;
                for (int b = 0; b < 4; ++b)
                    if (m & (1 << b)) names += (names.empty() ? "" : "+") + std::to_string(b);
                t += (t.empty() ? "" : ", ") + (names.empty() ? std::string("none known") : names) + " x" + std::to_string(by[m]);
            }
            return t.empty() ? std::string("none") : t;
        };
        auto v = [&](guard::Verdict x) { return static_cast<unsigned long long>(g.verdict[static_cast<int>(x)]); };
        auto u = [](uint64_t x) { return static_cast<unsigned long long>(x); };
        Log("native: guard: %llu frames a second were kept from the headset; frames by the camera they were drawn from: "
            "this frame's %llu, an older one of ours %llu (one frame old %llu, two %llu, more %llu), a newer one of ours "
            "%llu, the game's own %llu (%llu by its lens at our place), unknown %llu, not scanned %llu; let through "
            "though of another camera: %llu (guard off), %llu (more than %d in a row, or over the allowance); that camera "
            "from this frame's %.2f m avg, %.2f max; guard %s; shown with the pose of the camera of ours they were drawn from: %llu; of the "
            "game's by a camera nobody saw: %llu",
            u(g.kept), v(guard::Verdict::Ours), v(guard::Verdict::Older), u(g.back[0]), u(g.back[1]), u(g.back[2]),
            v(guard::Verdict::Newer), v(guard::Verdict::Games), u(g.byLens), v(guard::Verdict::Unknown), u(g.notScanned),
            u(g.passedOff), u(g.passedRun), guard::kMostInARow,
            g.distCount ? g.distSum / static_cast<double>(g.distCount) : 0.0, g.distMax,
            g_guardOn.load(std::memory_order_relaxed) ? "on" : "OFF (rubiconvr_native.txt: guard off)", u(g.relabelled), u(g.unseen));
        if (const uint64_t good = g.verdict[static_cast<int>(guard::Verdict::Ours)])
            Log("native: guard: a good frame held %.0f values of its own camera and %.0f of older ones; %llu of %llu good frames had more of the "
                "older ones (until 2026-12-23 each was shown with the pose of the frame before, or kept back)%s",
                static_cast<double>(g.goodOurs) / static_cast<double>(good), static_cast<double>(g.goodOlder) / static_cast<double>(good),
                u(g.byCount), u(good), g_guardByCount.load(std::memory_order_relaxed) ? "; `guard count`: judged as then" : "");
        for (int i = 0; i < g.others; ++i) {
            const Stats::Guard::Other& o = g.other[i];
            Log("native: guard: frame %llu was drawn with %s (%s): %u values of this frame's camera, %u of older ones of ours, %u of newer ones, %u of "
                "the game's; %d frame(s) before, %.2f m and %.2f deg away (-1: not known); main projections with our lens %u, the game's %u: %s",
                u(o.frame), guard::VerdictName(o.result.verdict), guard::WhyName(o.result.why), o.evidence.oursViews + o.evidence.oursOther,
                o.evidence.older, o.evidence.newer, o.evidence.gameViews, o.back, o.dist, o.angle, o.evidence.oursLens, o.evidence.gameLens,
                o.kept ? "kept back" : o.relabelled ? "shown with that camera's pose" : "let through");
        }
        Log("native: guard: good frames with some values of another camera in them %llu (whole views at an older one of "
            "ours %llu, a newer one %llu, the game's own %llu; bound through a descriptor of this frame %llu, only through "
            "an older one %llu, by address %llu); frames the whole views alone would have called another camera's, though "
            "ours by everything counted: %llu of %llu counted; unknown with only the game's lens %llu",
            u(g.mixed), u(g.strays[static_cast<int>(guard::When::Older)]), u(g.strays[static_cast<int>(guard::When::Newer)]),
            u(g.strays[static_cast<int>(guard::When::Games)]), u(g.strayFresh), u(g.strayOld), u(g.strayByAddress),
            u(g.byViews), u(g.recounted), u(g.gameLensOnly));
        Log("native: guard: which camera slot the renderer reads: bare camera positions matched our value of slot(s) %s "
            "(slots written with the same value count together)",
            slots(g.posBySlots).c_str());
    }
}

// ---- The switch --------------------------------------------------------------------------------------------

std::string g_lastText;

bool ReadFileText(const std::wstring& path, std::string* out) { return switches::Read(path, out); }

// `slotmap old|new`, while the game runs: the old map is filled from the table, which is always complete. A slot written
// just as the word changes may be missed until it is written again.
void SetSlotMap(bool old) {
    if (old == g_slotsOldRead.load(std::memory_order_relaxed)) return;
    if (old) {
        g_slotsOldKeep.store(true, std::memory_order_seq_cst);
        AcquireSRWLockExclusive(&g_slotLock);
        g_table.Each([](uint64_t slot, const SlotCbv& c) {
            if (g_slots.size() < kMaxSlots) g_slots[slot] = c;
        });
        ReleaseSRWLockExclusive(&g_slotLock);
        g_slotsOldRead.store(true, std::memory_order_release);
        return;
    }
    g_slotsOldRead.store(false, std::memory_order_release);
    g_slotsOldKeep.store(false, std::memory_order_seq_cst);
    AcquireSRWLockExclusive(&g_slotLock);
    g_slots.clear();
    ReleaseSRWLockExclusive(&g_slotLock);
    std::lock_guard lock(g_cbvMutex);
    g_allCbvs.clear();
}

void ReadSwitch(bool first) {
    std::string text;
    const bool there = ReadFileText(g_dir + camwrite::kNativeFile, &text);
    if (!there) text = "\x01(no file)";
    if (!first && text == g_lastText) return;
    g_lastText = text;
    const camwrite::StereoParse p = camwrite::ParseStereoConfig(there ? text : "");
    const bool replay = there && p.config.replay, eyes = there && p.config.eyes;
    g_replayOn.store(replay, std::memory_order_release);
    g_eyesOn.store(eyes, std::memory_order_release);
    g_patchPos.store(p.config.patchPos, std::memory_order_release);
    g_noPatch.store(there ? p.config.noPatch : 0u, std::memory_order_release);
    g_noSkipShadow.store(there && p.config.noSkipShadow, std::memory_order_release);
    g_noPrevVp.store(there && p.config.noPrevVp, std::memory_order_release);
    g_unbound.store(there && p.config.unbound, std::memory_order_release);
    if (there && p.config.unbound)
        Log("native: unbound ON: camera values in memory no list of the right eye binds are patched too, as before (to "
            "compare: the game writes some of those places for its next frame meanwhile)");
    g_vpMode.store(there ? p.config.vpMode : 0, std::memory_order_release);
    if (there) Log("native: vp %s (view-projections patched: %s); fit %s", p.config.vpMode == 0 ? "all" : (p.config.vpMode == 1 ? "scene" : "none"),
                   p.config.vpMode == 0 ? "everywhere they match" : (p.config.vpMode == 1 ? "only in what the scene's lists bind" : "nowhere"),
                   p.config.fitWidth ? "width" : "cover");
    g_vpFrom.store(there ? p.config.vpFrom : 0u, std::memory_order_release);
    g_zeroShift.store(there && p.config.zeroShift, std::memory_order_release);
    g_noPause.store(there && p.config.noPause, std::memory_order_release);
    g_slowScan.store(there && p.config.slowScan, std::memory_order_release);
    g_scanHelp.store(there && p.config.scanAlone ? 0 : kScanHelpers, std::memory_order_release);
    g_verifyFast.store(there && p.config.verifyFast, std::memory_order_release);
    g_guardOn.store(!there || p.config.guard, std::memory_order_release);
    g_guardLabels.store(!there || p.config.guardLabels, std::memory_order_release);
    g_guardLog.store(there && p.config.guardLog, std::memory_order_release);
    g_guardByCount.store(there && p.config.guardByCount, std::memory_order_release);
    if (eyes)
        Log("native: guard %s: a frame drawn from another camera than the one it is shown with (the game's own, or ours of "
            "another frame) is %s%s",
            p.config.guard ? "on" : "OFF", p.config.guard ? "kept from the headset" : "counted only",
            p.config.guardLog ? "; each one is logged (guard log)" : "");
    g_loadOld.store(there && p.config.loadRuleOld, std::memory_order_release);
    g_stallOn.store(!there || p.config.stallWatch, std::memory_order_release);
    stereo::gameeyes::SetPlayHoldMs(static_cast<uint32_t>(p.config.pairHoldMs));
    if (eyes)
        Log("native: slow stretches: loadrule %s, stallwatch %s, pairhold %d ms (0: off) (docs/DROPOUTS.md)",
            p.config.loadRuleOld ? "OLD" : "new", p.config.stallWatch ? "on" : "OFF", p.config.pairHoldMs);
    SetSlotMap(there && p.config.slotMapOld);
    if (there && p.config.slotMapOld)
        Log("native: slotmap OLD: every descriptor the game makes or copies is noted in one map behind one lock, as before (to "
            "compare: its recording threads wait for each other there)");
    if (there && (p.config.slowScan || p.config.verifyFast))
        Log("native: scan: slowscan %s (the scan without the prefilter, as before: about 30 ms a frame); verifyfast %s "
            "(every 16th frame both scans run and their plans are compared: a hitch on those frames)",
            p.config.slowScan ? "ON" : "off", p.config.verifyFast ? "ON" : "off");
    g_cutBorder.store(there ? p.config.cutBorder : -1, std::memory_order_release);
    g_gpuTime.store(there && p.config.gpuTime, std::memory_order_release);
    g_hudOnce.store(there && p.config.hudOnce, std::memory_order_release);
    g_fastPatch.store(!there || p.config.fastPatch, std::memory_order_release);
    if (eyes)
        Log("native: speed: fastpatch %s (the writes for the right eye and their undoing, eight places at a time)",
            p.config.fastPatch ? "on" : "OFF");
    g_skipFirst.store(there ? p.config.skipFirst : -1, std::memory_order_release);
    g_skipLast.store(there ? p.config.skipLast : -1, std::memory_order_release);
    if (there && p.config.noPause) g_patchPausedUntil.store(0, std::memory_order_release);
    {
        std::string words;
        for (const std::string& n : p.notes) words += (words.empty() ? "" : "; ") + n;
        std::lock_guard lock(g_wordsMutex);
        g_words = there ? words : "(no file)";
    }
    // A new switch is a new comparison: a second without the slow-frame count (a snap's first frame is slow).
    g_quietUntil.store(GetTickCount64() + 1500, std::memory_order_release);
    // Every change of the file that has `snap` in it takes a new pair (run41: only the word's first appearance
    // did, so three "snaps" taken by changing another word were the same old files).
    if (there && p.config.snap) g_snapWanted.store(true, std::memory_order_release);
    if (there && p.config.listTable) g_listsWanted.store(true, std::memory_order_release);
    if (there && (p.config.zeroShift || p.config.noPause || p.config.skipFirst >= 0 || p.config.listTable))
        Log("native: bisect: zeroshift %s (the right eye patched with an eye distance of 0: its picture must equal the "
            "left's); nopause %s; skiplists %d..%d (-1: none); lists %s",
            p.config.zeroShift ? "ON" : "off", p.config.noPause ? "ON" : "off", p.config.skipFirst, p.config.skipLast,
            p.config.listTable ? "logged for the next frame" : "off");
    if (there && (p.config.noPatch || p.config.noSkipShadow || p.config.snap || p.config.noPrevVp || p.config.vpFrom)) {
        Log("native: bisect: noprevvp %s, vpfrom mask 0x%X", p.config.noPrevVp ? "on" : "off", p.config.vpFrom);
        Log("native: bisect: nopatch mask 0x%X%s%s%s", p.config.noPatch,
            p.config.noPatch == ~0u ? " (ALL: the right eye replays the left eye's constants at its own pose)" : "",
            p.config.noSkipShadow ? "; the shadow-only lists replayed too" : "",
            p.config.snap ? "; snap: the next frame's two eye images -> rubiconvr_eye_L.png / _R.png" : "");
    }
    listmirror::SetOn(replay);
    stereo::gameeyes::SetSameFramePairs(eyes);
    Log("native: %ls %s: %s", camwrite::kNativeFile, there ? "read" : "gone",
        eyes ? "EYES: the game draws the left eye, the replay of the same frame's lists the right (patchpos as set)"
             : (replay ? "REPLAY: every frame's lists run twice, unchanged (the picture must not change)"
                       : "off (no replay)"));
    if (!p.errors.empty()) Log("native: %ls: ignored: %s", camwrite::kNativeFile, p.errors.front().c_str());
}

// Every 10 s: each fence the game used since the last log, who signals it, who waits on it, whether the CPU
// watches it, and what the replay does with its signals.
void LogFences(double seconds) {
    struct Row {
        void* fence;
        FenceRec* r;
    };
    std::vector<Row> rows;
    AcquireSRWLockShared(&g_fenceLock);
    for (const auto& [f, r] : g_fences) rows.push_back({f, r});
    ReleaseSRWLockShared(&g_fenceLock);
    ID3D12CommandQueue* present = PresentQueue();
    int shown = 0;
    for (const Row& row : rows) {
        FenceRec* r = row.r;
        const uint64_t now[8] = {r->sigPresent.load(), r->sigOther.load(), r->waits.load(), r->polls.load(),
                                 r->events.load(), r->held.load(), r->passed.load(), r->unsafe.load()};
        uint64_t d[8];
        bool any = false;
        for (int i = 0; i < 8; ++i) {
            d[i] = now[i] - r->logged[i];
            r->logged[i] = now[i];
            any |= d[i] != 0;
        }
        if (!any || shown >= 24) continue;
        ++shown;
        void* wq = r->waitQueue.load();
        void* sq = r->signalQueue.load();
        Log("native: fence %p: signals %.1f/s on the present queue, %.1f/s on %s; GPU waits %.1f/s (%s); CPU reads "
            "%.1f/s, events %.1f/s -> %s (held %.1f/s, passed %.1f/s, unsafe %.1f/s)",
            row.fence, static_cast<double>(d[0]) / seconds, static_cast<double>(d[1]) / seconds,
            sq && sq != present ? "another queue" : "other queues", static_cast<double>(d[2]) / seconds,
            !wq ? "none" : (wq == present ? "by the present queue" : "by another queue"),
            static_cast<double>(d[3]) / seconds, static_cast<double>(d[4]) / seconds,
            nstereo::FencePolicyName(nstereo::PolicyFor(UseOf(r))), static_cast<double>(d[5]) / seconds,
            static_cast<double>(d[6]) / seconds, static_cast<double>(d[7]) / seconds);
    }
}

// Once a second: a removed device (a GPU hang or fault) turns the replay off for the run, said once.
void CheckDevice() {
    if (g_removed.load(std::memory_order_acquire) || !g_fence) return;
    ComPtr<ID3D12Device> device;
    if (FAILED(g_fence->GetDevice(IID_PPV_ARGS(&device))) || !device) return;
    const HRESULT why = device->GetDeviceRemovedReason();
    if (why == S_OK) return;
    g_removed.store(true, std::memory_order_release);
    Log("native: the GPU DEVICE WAS REMOVED (0x%08X%s): the replay is OFF for the rest of the run", static_cast<unsigned>(why),
        why == static_cast<HRESULT>(0x887A0006) ? ", DXGI_ERROR_DEVICE_HUNG"
        : why == static_cast<HRESULT>(0x887A0005) ? ", DXGI_ERROR_DEVICE_REMOVED (a page fault?)"
        : why == static_cast<HRESULT>(0x887A0007) ? ", DXGI_ERROR_DEVICE_RESET"
                                                  : "");
    LogFlush();
}

// A wait of the game's for a held signal, past its limit (StallWatch.h Read): the thread that saw it lets the signals
// go, or asks the worker to.
struct Ask {
    std::atomic<FenceRec*> rec{nullptr};
    std::atomic<void*> fence{nullptr};
    std::atomic<uint32_t> thread{0};
};
Ask g_ask;
std::atomic<uint32_t> g_workThread{0};  // who submitted to the present queue last (the log)

// No lock of ours is held here; FlushHeld issues with none either (SignalHold.h).
void EndStall(FenceRec* r, void* fence, uint32_t thread) {
    const int64_t now = Qpc();
    const double waited = g_stall.ReadMs(r->spin), span = g_stall.SpanMs(r->spin, now), limit = g_stall.LimitMs(), quiet = g_stall.QuietMs(now),
                 before = g_stall.AfterMs();
    const uint32_t reads = r->spin.reads.load(std::memory_order_acquire), sleeps = r->spin.sleeps.load(std::memory_order_acquire);
    const bool idle = r->spin.idle.load(std::memory_order_acquire);
    if (!g_stall.Released(now)) return;
    const size_t n = FlushHeld(HoldBusy::Leave, true);
    if (!n) return g_stall.NotReleased();
    const double sent = Ms(Qpc() - now);
    // The first few, then one a second.
    static std::atomic<uint64_t> last{0}, count{0};
    const uint64_t ms = GetTickCount64(), nth = count.fetch_add(1, std::memory_order_relaxed) + 1;
    if (nth > 12 && ms - last.load(std::memory_order_relaxed) < 1000) return;
    last.store(ms, std::memory_order_relaxed);
    Log("native: the game waits for a held signal (%llu so far): thread %u%s reads fence %p for %.1f ms, which has reached "
        "all it was sent (limit %.1f, good frames %.1f): %zu released early%s; %u reads with %u gaps over 1 ms (%s in them), the first %.1f ms before the release, the game's last "
        "submit %.1f ms before it; sending them took %.2f ms, up to this line; after the release before this one the game submitted "
        "again in %.1f ms (-1: none yet)",
        static_cast<unsigned long long>(nth), thread,
        thread == g_workThread.load(std::memory_order_relaxed) ? " (the one that submits)" : "", fence, waited, limit,
        g_stall.LearnedMs(), n, GetCurrentThreadId() == thread ? "" : " by the worker", reads, sleeps,
        idle ? "it slept" : "it ran", span, quiet, sent, before);
}

// Nothing submitted for longer than the quiet limit, with signals held: they go, whoever sees it first (the worker, or the thread that
// reads one of the fences: on a coarse timer the worker looks every 15.6 ms only).
void EndQuiet(int64_t now) {
    const double quiet = g_stall.QuietMs(now), limit = g_stall.QuietLimitMs(), before = g_stall.AfterQuietMs();
    if (!g_stall.Released(now, true)) return;
    const size_t n = FlushHeld(HoldBusy::Leave, true);
    if (!n) return g_stall.NotReleased();
    {
        std::lock_guard s(g_statsMutex);
        g_stats.heldFlushedLate += n;
    }
    static std::atomic<uint64_t> last{0};
    const uint64_t ms = GetTickCount64();
    if (ms - last.load(std::memory_order_relaxed) < 1000) return;
    last.store(ms, std::memory_order_relaxed);
    Log("native: nothing submitted for %.1f ms with signals held (limit %.1f, good frames %.1f): %zu released (%llu times before); after the one "
        "before this the game submitted again in %.1f ms (-1: none yet)",
        quiet, limit, g_stall.LearnedQuietMs(), n, static_cast<unsigned long long>(g_stall.Quiets()), before);
}

// The switch file every 250 ms, the second's lines, the fences every 10 s and the device once a second: files and text, on a thread of
// their own. On the worker they came between two jobs, with the graphics queue waiting for the next one (docs/FRAME-PACING.md). A switch
// may change during a job now: a job takes `fastpatch` once, the other words were already read by the game's threads at any moment.
DWORD WINAPI Keeper(void*) {
    const exiting::ThreadScope scope("native stereo's log");
    uint64_t lastSecond = GetTickCount64(), lastFences = lastSecond;
    while (!exiting::Leaving()) {
        Sleep(50);
        const uint64_t now = GetTickCount64();
        static uint64_t lastFile = 0;
        if (now - lastFile >= 250) {
            lastFile = now;
            ReadSwitch(false);
        }
        if (now - lastSecond >= 1000) {
            lastSecond = now;
            LogSecond();
            CheckDevice();
        }
        if (now - lastFences >= 10000) {
            LogFences(static_cast<double>(now - lastFences) / 1000.0);
            lastFences = now;
        }
    }
    return 0;
}

DWORD WINAPI Worker(void*) {
    const exiting::ThreadScope scope("native stereo");
    g_stall.SetRate(g_qpcPerMs);
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    // Twice a frame the GPU's queue waits for this thread to wake (the writes, then putting them back).
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    nstereo::Crew crew(kScanHelpers);  // gone before this thread is
    crew.EachThread([](void* t) { SetThreadPriority(t, THREAD_PRIORITY_ABOVE_NORMAL); });
    g_crew = &crew;
    if (HANDLE t = CreateThread(nullptr, 0, Keeper, nullptr, 0, nullptr)) CloseHandle(t);
    uint64_t lastDiscover = 0;
    while (!exiting::Leaving() || g_jobsQueued.load(std::memory_order_acquire) > 0) {
        Job job;
        bool have = false;
        {
            std::unique_lock lock(g_jobMutex);
            g_jobCv.wait_for(lock, std::chrono::milliseconds(g_held.Since() ? 1 : 5), [] { return !g_jobs.empty(); });
            if (!g_jobs.empty()) {
                job = std::move(g_jobs.front());
                g_jobs.pop_front();
                have = true;
            }
        }
        if (have) {
            crumb::Eye(true, GetTickCount64());
            RunJob(job, event);
            crumb::Eye(false, GetTickCount64());
            g_jobsQueued.fetch_sub(1, std::memory_order_acq_rel);
        }
        if (FenceRec* r = g_ask.rec.exchange(nullptr, std::memory_order_acq_rel); r && g_stall.Waiting(r->spin, Qpc()))
            EndStall(r, g_ask.fence.load(), g_ask.thread.load());
        if (const int64_t since = g_held.Since()) {
            const bool watch = g_stallOn.load(std::memory_order_relaxed);
            const int64_t at = Qpc();
            if (watch && g_stall.TooQuiet(at)) EndQuiet(at);
            if (Ms(at - since) > (watch ? kHoldLongMs : kHoldMostMs) || exiting::Quiet()) {
                const size_t n = FlushHeld(HoldBusy::Leave, true);
                std::lock_guard s(g_statsMutex);
                g_stats.heldFlushedLate += n;
            }
        }
        const uint64_t now = GetTickCount64();
        // Discovery reads for up to 200 ms: on a thread of its own, like the search. (On this thread it held the
        // next frame's job, and with it the GPU's queue, for as long: a hitch every 2 s whenever a frame took over
        // 5 ms.)
        static std::atomic<bool> discovering{false};
        if (g_eyesOn.load(std::memory_order_relaxed) && !exiting::Quiet() && now - lastDiscover >= 2000 &&
            !discovering.exchange(true)) {
            lastDiscover = now;
            HANDLE t = CreateThread(
                nullptr, 0,
                [](void*) -> DWORD {
                    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                    Discover();
                    discovering.store(false);
                    return 0;
                },
                nullptr, 0, nullptr);
            if (t) CloseHandle(t);
            else discovering.store(false);
        }
        // The search runs on a thread of its own: the patch worker must never keep the queue waiting.
        static uint64_t lastSearch = 0;
        static std::atomic<bool> searching{false};
        if (g_eyesOn.load(std::memory_order_relaxed) && !exiting::Quiet() && now - lastSearch >= 5000 && !searching.load() &&
            g_searchWanted.exchange(false)) {
            lastSearch = now;
            searching.store(true);
            HANDLE t = CreateThread(
                nullptr, 0,
                [](void*) -> DWORD {
                    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                    Search();
                    searching.store(false);
                    return 0;
                },
                nullptr, 0, nullptr);
            if (t) CloseHandle(t);
            else searching.store(false);
        }
    }
    return 0;
}

// ---- `snap`: one frame's left and right images to PNG files (the bisect kit) -----------------------------------

struct SnapGpu {
    ComPtr<ID3D12Resource> rb[2];
    ComPtr<ID3D12CommandAllocator> alloc[2];
    ComPtr<ID3D12GraphicsCommandList> list[2];
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    uint32_t w = 0, h = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
};
SnapGpu g_snap;
std::atomic<bool> g_snapBusy{false};

// The back buffer (in PRESENT) copied into eye `e`'s read-back buffer, on `queue`.
bool SnapCopy(int e, ID3D12Resource* backbuffer, ID3D12CommandQueue* queue) {
    ComPtr<ID3D12Device> device;
    if (FAILED(backbuffer->GetDevice(IID_PPV_ARGS(&device)))) return false;
    const D3D12_RESOURCE_DESC d = backbuffer->GetDesc();
    if (!g_snap.rb[e] || g_snap.w != d.Width || g_snap.h != d.Height) {
        UINT rows = 0;
        UINT64 rowBytes = 0, total = 0;
        device->GetCopyableFootprints(&d, 0, 1, 0, &g_snap.fp, &rows, &rowBytes, &total);
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};
        D3D12_RESOURCE_DESC b{};
        b.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        b.Width = total;
        b.Height = 1;
        b.DepthOrArraySize = 1;
        b.MipLevels = 1;
        b.SampleDesc.Count = 1;
        b.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        for (int i = 0; i < 2; ++i) {
            g_snap.rb[i].Reset();
            if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &b, D3D12_RESOURCE_STATE_COPY_DEST,
                                                       nullptr, IID_PPV_ARGS(&g_snap.rb[i]))))
                return false;
            if (!g_snap.alloc[i] &&
                (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_snap.alloc[i]))) ||
                 FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_snap.alloc[i].Get(), nullptr,
                                                  IID_PPV_ARGS(&g_snap.list[i])))))
                return false;
            if (g_snap.list[i]) g_snap.list[i]->Close();
        }
        g_snap.w = static_cast<uint32_t>(d.Width);
        g_snap.h = d.Height;
        g_snap.format = d.Format;
    }
    ID3D12GraphicsCommandList* list = g_snap.list[e].Get();
    g_snap.alloc[e]->Reset();
    list->Reset(g_snap.alloc[e].Get(), nullptr);
    D3D12_RESOURCE_BARRIER bar{};
    bar.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    bar.Transition.pResource = backbuffer;
    bar.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    bar.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    bar.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    list->ResourceBarrier(1, &bar);
    D3D12_TEXTURE_COPY_LOCATION to{}, from{};
    to.pResource = g_snap.rb[e].Get();
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint = g_snap.fp;
    from.pResource = backbuffer;
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    std::swap(bar.Transition.StateBefore, bar.Transition.StateAfter);
    list->ResourceBarrier(1, &bar);
    if (FAILED(list->Close())) return false;
    ID3D12CommandList* lists[] = {list};
    queue->ExecuteCommandLists(1, lists);
    return true;
}

// The snap's note: what the pair was made with and how the two images differ, as text for the log and for
// rubiconvr_eye_snap.txt next to the images (so a picture is never read without knowing what made it).
std::string SnapNote(const SnapInfo& info, bool haveInfo, const nstereo::EyeDiff* diff, const std::string& words) {
    char t[1024];
    std::string out;
    SYSTEMTIME now;
    GetLocalTime(&now);
    std::snprintf(t, sizeof(t), "snap %u at %02u:%02u:%02u.%03u\r\nsettings: %s\r\n", info.seq, now.wHour, now.wMinute,
                  now.wSecond, now.wMilliseconds, words.c_str());
    out += t;
    if (!haveInfo) {
        out += "right eye: NO RECORD of this frame's patch (the worker did not report it)\r\n";
    } else {
        uint64_t total = 0;
        for (int k = 1; k < nstereo::kPatchKinds; ++k) total += info.counts[k];
        const char* state = info.paused ? "PATCHING WAS PAUSED (slow frames): the right eye is the LEFT eye's constants, no parallax"
                            : !info.patchRan ? "NOT PATCHED (nopatch all, or the GPU wait timed out): the left eye's constants"
                            : info.overCap ? "REFUSED (a kind over its cap): the left eye's constants"
                            : info.shift == 0 ? "patched with an eye distance of 0 (zeroshift): must equal the left"
                            : total == 0 ? "NOTHING MATCHED: the left eye's constants"
                                         : "patched";
        std::snprintf(t, sizeof(t),
                      "right eye: %s\r\npatched this frame: %llu view, %llu view-proj, %llu camera world, %llu inverse "
                      "view-proj, %llu position, %llu view (3 rows), %llu camera world (3 rows); %llu matched but left "
                      "alone by a word; %llu camera rows outside every matched matrix\r\n",
                      state, static_cast<unsigned long long>(info.counts[nstereo::kView]),
                      static_cast<unsigned long long>(info.counts[nstereo::kViewProj]),
                      static_cast<unsigned long long>(info.counts[nstereo::kWorld]),
                      static_cast<unsigned long long>(info.counts[nstereo::kInvViewProj]),
                      static_cast<unsigned long long>(info.counts[nstereo::kPosition]),
                      static_cast<unsigned long long>(info.counts[nstereo::kView3]),
                      static_cast<unsigned long long>(info.counts[nstereo::kWorld3]),
                      static_cast<unsigned long long>(info.offByWord), static_cast<unsigned long long>(info.orphans));
        out += t;
        std::snprintf(t, sizeof(t), "lists: %zu replayed for the right eye, %zu shadow-only left out, %zu left out by skiplists\r\n",
                      info.listsRun, info.listsShadow, info.listsSkipped);
        out += t;
        const float* w = info.left;
        std::snprintf(t, sizeof(t),
                      "left camera:  pos (%.4f %.4f %.4f) right (%.4f %.4f %.4f) up (%.4f %.4f %.4f) forward (%.4f %.4f "
                      "%.4f)\r\nright camera: pos (%.4f %.4f %.4f), the same axes: the left moved %.4f m along its right "
                      "axis and nothing else\r\n",
                      w[12], w[13], w[14], w[0], w[1], w[2], w[4], w[5], w[6], w[8], w[9], w[10], w[12] + info.shift * w[0],
                      w[13] + info.shift * w[1], w[14] + info.shift * w[2], info.shift);
        out += t;
    }
    if (diff) {
        std::snprintf(t, sizeof(t),
                      "images: %s; %.1f%% of the pixels differ (%.1f%% by a lot); brightness left %.1f, right %.1f (the "
                      "right is %.0f%% of the left); column roughness left %.3f right %.3f, row roughness left %.3f right "
                      "%.3f: streak ratio %.2f (%s)\r\n",
                      diff->Identical() ? "IDENTICAL" : "different",
                      100.0 * static_cast<double>(diff->different) / static_cast<double>(diff->pixels ? diff->pixels : 1),
                      100.0 * static_cast<double>(diff->wayOff) / static_cast<double>(diff->pixels ? diff->pixels : 1),
                      diff->meanLeft, diff->meanRight, 100.0 * diff->Brightness(), diff->columnRoughLeft,
                      diff->columnRoughRight, diff->rowRoughLeft, diff->rowRoughRight, diff->StreakRatio(),
                      diff->Streaked() ? "VERTICAL STREAKS in the right eye" : "no streaks");
        out += t;
    } else {
        out += "images: could not be read back\r\n";
    }
    return out;
}

struct SnapJob {
    uint64_t value;
    uint32_t seq;
};

// Once the GPU passed `value`: both images to PNG next to the game, with their note (a thread of its own).
void SnapWrite(uint64_t value, uint32_t seq) {
    auto* sj = new SnapJob{value, seq};
    HANDLE t = CreateThread(
        nullptr, 0,
        [](void* p) -> DWORD {
            const SnapJob job = *static_cast<SnapJob*>(p);
            delete static_cast<SnapJob*>(p);
            HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (g_fence->GetCompletedValue() < job.value) {
                g_fence->SetEventOnCompletion(job.value, ev);
                WaitForSingleObject(ev, 5000);
            }
            if (ev) CloseHandle(ev);
            const bool bgra = g_snap.format == DXGI_FORMAT_B8G8R8A8_UNORM || g_snap.format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
            uint8_t* data[2] = {};
            for (int e = 0; e < 2; ++e)
                if (FAILED(g_snap.rb[e]->Map(0, nullptr, reinterpret_cast<void**>(&data[e])))) data[e] = nullptr;
            const uint32_t pitch = g_snap.fp.Footprint.RowPitch;
            for (int e = 0; e < 2; ++e) {
                if (!data[e]) continue;
                const uint8_t* d = data[e];
                const std::string png = nstereo::EncodePng(
                    g_snap.w, g_snap.h, [&](uint32_t y) { return d + static_cast<size_t>(y) * pitch; }, bgra);
                const std::wstring path = g_dir + (e == 0 ? L"rubiconvr_eye_L.png" : L"rubiconvr_eye_R.png");
                HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                DWORD wrote = 0;
                if (f != INVALID_HANDLE_VALUE) {
                    WriteFile(f, png.data(), static_cast<DWORD>(png.size()), &wrote, nullptr);
                    CloseHandle(f);
                }
                Log("native: snap %u: %ls written (%ux%u, %lu bytes)", job.seq, path.c_str(), g_snap.w, g_snap.h,
                    static_cast<unsigned long>(wrote));
            }
            nstereo::EyeDiff diff;
            const bool both = data[0] && data[1];
            if (both)
                diff = nstereo::CompareEyes(
                    g_snap.w, g_snap.h, [&](uint32_t y) { return data[0] + static_cast<size_t>(y) * pitch; },
                    [&](uint32_t y) { return data[1] + static_cast<size_t>(y) * pitch; });
            const D3D12_RANGE none{0, 0};
            for (int e = 0; e < 2; ++e)
                if (data[e]) g_snap.rb[e]->Unmap(0, &none);
            SnapInfo info;
            {
                std::lock_guard lock(g_snapInfoMutex);
                info = g_snapInfo;
            }
            const bool haveInfo = info.seq == job.seq;
            if (!haveInfo) info.seq = job.seq;
            std::string words;
            {
                std::lock_guard lock(g_wordsMutex);
                words = g_words;
            }
            const std::string note = SnapNote(info, haveInfo, both ? &diff : nullptr, words);
            {
                const std::wstring path = g_dir + L"rubiconvr_eye_snap.txt";
                HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                                       FILE_ATTRIBUTE_NORMAL, nullptr);
                DWORD wrote = 0;
                if (f != INVALID_HANDLE_VALUE) {
                    WriteFile(f, note.data(), static_cast<DWORD>(note.size()), &wrote, nullptr);
                    CloseHandle(f);
                }
            }
            // The same lines in the log, one each.
            size_t from = 0;
            while (from < note.size()) {
                size_t end = note.find("\r\n", from);
                if (end == std::string::npos) end = note.size();
                if (end > from) Log("native: snap %u: %s", job.seq, note.substr(from, end - from).c_str());
                from = end + 2;
            }
            g_snapBusy.store(false);
            return 0;
        },
        sj, 0, nullptr);
    if (t) {
        CloseHandle(t);
    } else {
        delete sj;
        g_snapBusy.store(false);
    }
}

D3D12_RESOURCE_BARRIER ToBarrier(const Transition& t) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = reinterpret_cast<ID3D12Resource*>(static_cast<uintptr_t>(t.resource));
    b.Transition.Subresource = t.subresource;
    b.Transition.StateBefore = static_cast<D3D12_RESOURCE_STATES>(t.before);
    b.Transition.StateAfter = static_cast<D3D12_RESOURCE_STATES>(t.after);
    return b;
}

void CountSkip(ReplaySkip why) {
    std::lock_guard lock(g_statsMutex);
    ++g_stats.skips[static_cast<int>(why)];
}

}  // namespace

void Start() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_dir = path;
    const size_t slash = g_dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) g_dir.resize(slash + 1);
    if (!switches::There(g_dir + camwrite::kNativeFile)) return;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpcPerMs = static_cast<double>(f.QuadPart) / 1000.0;
    g_armed.store(true, std::memory_order_release);
    Log("native: %ls is next to the game: native stereo is ARMED (carried by the probe's D3D12 hooks; nothing in the "
        "exe is touched; data writes only into the game's GPU upload buffers)",
        camwrite::kNativeFile);
    ReadSwitch(true);
    if (HANDLE t = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr)) CloseHandle(t);
}

bool Armed() { return g_armed.load(std::memory_order_acquire); }

void OnMirrorInstalled() {
    listmirror::SetNoteHooks(&kNoteHooks);
    listmirror::SetOn(g_replayOn.load(std::memory_order_acquire));
}

void SetSignalFn(void* original) { g_signal.store(reinterpret_cast<PFN_Signal>(original), std::memory_order_release); }

void OnEcl(ID3D12CommandQueue* queue, UINT n, ID3D12CommandList* const* lists) {
    if (!Armed()) return;
    // Which queues the game's work goes to (run23: 7 compute queues): async compute is never replayed.
    if (!presenthook::InPresent() && queue) {
        static thread_local ID3D12CommandQueue* lastQ = nullptr;
        static thread_local int lastType = 0;
        if (queue != lastQ) {
            lastQ = queue;
            lastType = static_cast<int>(queue->GetDesc().Type);
        }
        const int slot = queue == PresentQueue() ? 0
                         : lastType == D3D12_COMMAND_LIST_TYPE_DIRECT ? 1
                         : lastType == D3D12_COMMAND_LIST_TYPE_COMPUTE ? 2
                                                                        : 3;
        g_queueLists[slot].fetch_add(n, std::memory_order_relaxed);
        if (slot == 3) g_copyLists.fetch_add(n, std::memory_order_relaxed);
    }
    if (!g_replayOn.load(std::memory_order_relaxed) || !lists || queue != PresentQueue() || presenthook::InPresent() ||
        exiting::Quiet())
        return;
    g_stall.Work(Qpc(), g_held.Since() != 0);
    g_workThread.store(GetCurrentThreadId(), std::memory_order_relaxed);
    std::lock_guard lock(g_frameMutex);
    for (UINT i = 0; i < n; ++i) {
        if (!lists[i]) continue;
        if (g_frameLists.size() >= kMaxFrameLists) {
            g_frameTooMany = true;
            break;
        }
        // The game's list may be reset and re-recorded before the Present (run11): its mirror is what runs again.
        void* mirror = listmirror::Take(lists[i]);
        if (!mirror) {
            g_frameNoMirror = true;
            continue;
        }
        g_frameLists.push_back(mirror);
    }
}

bool HoldSignal(ID3D12CommandQueue* queue, ID3D12Fence* fence, UINT64 value) {
    if (!Armed() || !fence || presenthook::InPresent() || fence == g_fence.Get()) return false;
    FenceRec* r = FenceOf(fence);
    r->signalQueue.store(queue, std::memory_order_relaxed);
    const auto pass = [&] {  // the hook sends it now
        r->issued.store(value, std::memory_order_release);
        return false;
    };
    if (queue != PresentQueue()) {
        r->sigOther.fetch_add(1, std::memory_order_relaxed);
        // The game uses a fence on more than one queue (its uploads'). An older value of it that we keep goes first: sent
        // after this one it would set the fence back, and the game would wait for work long done.
        if (r->heldNow.load(std::memory_order_acquire) > 0) {
            const size_t n = FlushHeld(HoldBusy::WaitBriefly, true);
            std::lock_guard s(g_statsMutex);
            g_stats.heldFlushedByWait += n;
        }
        return pass();
    }
    r->sigPresent.fetch_add(1, std::memory_order_relaxed);
    if (!g_replayOn.load(std::memory_order_relaxed) || !g_signal.load(std::memory_order_acquire)) return pass();
    switch (nstereo::PolicyFor(UseOf(r))) {
        case nstereo::FencePolicy::Pass:  // queues wait on it, the CPU never reads it: GPU sync frees nothing
            r->passed.fetch_add(1, std::memory_order_relaxed);
            return pass();
        case nstereo::FencePolicy::Unsafe: {  // cannot be held, and the CPU may recycle early
            r->unsafe.fetch_add(1, std::memory_order_relaxed);
            g_frameUnsafe.store(true, std::memory_order_release);
            std::lock_guard s(g_statsMutex);
            ++g_stats.notHoldable;
            return pass();
        }
        case nstereo::FencePolicy::Hold:
            break;
    }
    // The game is closing, or our camera is not in its frames (a menu, a load: no replay comes): nothing is held, and
    // what was goes first (the values only grow). The first frame with our camera again is unsafe, once.
    const bool hold = g_holdOn.load(std::memory_order_acquire);
    if (exiting::Quiet() || !hold) {
        FlushHeld(HoldBusy::Wait, true);
        if (!hold) g_frameUnsafe.store(true, std::memory_order_release);
        return pass();
    }
    queue->AddRef();
    fence->AddRef();
    const int64_t now = Qpc();
    r->heldNow.fetch_add(1, std::memory_order_acq_rel);
    g_held.Keep({queue, fence, value}, now);
    g_stall.Work(now, true);
    r->held.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard s(g_statsMutex);
    ++g_stats.held;
    return true;
}

void OnWait(ID3D12CommandQueue* queue, ID3D12Fence* fence, bool inSubmit) {
    if (!Armed() || !fence || fence == g_fence.Get()) return;
    FenceRec* r = FenceOf(fence);
    r->waits.fetch_add(1, std::memory_order_relaxed);
    r->waitQueue.store(queue, std::memory_order_relaxed);
    if (!r->gpuWaited.load(std::memory_order_relaxed)) r->gpuWaited.store(true, std::memory_order_release);
    r->lastWaitMs.store(GetTickCount64(), std::memory_order_release);
    // A queue is about to wait on this fence: what is held on it goes now (never a wait on a held signal, and one the
    // worker is issuing goes first). From inside a submit, Direct3D holds its queue's lock: a few ms at most.
    if (g_held.Has([&](const Held& h) { return h.fence == fence; })) {
        const size_t n = FlushHeld(inSubmit ? HoldBusy::WaitBriefly : HoldBusy::Wait, true);
        std::lock_guard s(g_statsMutex);
        g_stats.heldFlushedByWait += n;
    }
}

namespace {
// The record of the fence this thread reads (the hot ones are read 100,000 times a second).
FenceRec* ReadRec(ID3D12Fence* fence) {
    static thread_local void* lastFence = nullptr;
    static thread_local FenceRec* lastRec = nullptr;
    if (fence != lastFence) {
        lastRec = FenceOf(fence);
        lastFence = fence;
    }
    return lastRec;
}
}  // namespace

void OnFencePoll(ID3D12Fence* fence, bool event) {
    if (!Armed() || !fence) return;
    FenceRec* r = ReadRec(fence);
    if (!r->cpuWatched.load(std::memory_order_relaxed)) r->cpuWatched.store(true, std::memory_order_release);
    // GetTickCount64 is a memory read; stored only when it moved (the hot fences are read ~1200 times a second).
    const uint64_t now = GetTickCount64();
    if (r->lastCpuMs.load(std::memory_order_relaxed) != now) r->lastCpuMs.store(now, std::memory_order_release);
    (event ? r->events : r->polls).fetch_add(1, std::memory_order_relaxed);
}

// How long this thread has run, against the clock (a waiter that sleeps between its reads, StallWatch.h).
static nstereo::StallWatch::Clock ReaderClock() {
    ULONG64 ran = 0;
    if (!QueryThreadCycleTime(GetCurrentThread(), &ran)) return {};
    return {ran, __rdtsc(), GetCurrentThreadId()};
}

void OnFenceRead(ID3D12Fence* fence, UINT64 value, bool inSubmit) {
    if (!Armed() || !fence) return;
    FenceRec* r = ReadRec(fence);
    const bool held = r->heldNow.load(std::memory_order_acquire) > 0;
    if (longframe::On()) longframe::FenceRead(value >= r->issued.load(std::memory_order_acquire), held);
    if (!held || !g_stallOn.load(std::memory_order_relaxed)) return;
    // It has reached every value let through to it: only one we keep can be waited for.
    const int64_t now = Qpc();
    if (!g_stall.Read(r->spin, now, value >= r->issued.load(std::memory_order_acquire), &ReaderClock)) {
        if (g_stall.TooQuiet(now) && !inSubmit && !presenthook::InPresent()) EndQuiet(now);
        return;
    }
    if (!inSubmit && !presenthook::InPresent()) {
        EndStall(r, fence, GetCurrentThreadId());
        return;
    }
    g_ask.fence.store(fence);
    g_ask.thread.store(GetCurrentThreadId());
    g_ask.rec.store(r, std::memory_order_release);
}

void OnHeap(ID3D12DescriptorHeap* heap) {
    if (!Armed() || !heap) return;
    const D3D12_DESCRIPTOR_HEAP_DESC d = heap->GetDesc();
    ComPtr<ID3D12Device> device;
    if (FAILED(heap->GetDevice(IID_PPV_ARGS(&device)))) return;
    nstereo::Heap h;
    h.cpu = heap->GetCPUDescriptorHandleForHeapStart().ptr;
    h.count = d.NumDescriptors;
    h.inc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    g_table.AddHeap(h.cpu, h.count, h.inc);  // the others too: the tables' descriptors are made there and copied
    g_descInc = h.inc;
    if (!(d.Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE)) return;
    h.gpu = heap->GetGPUDescriptorHandleForHeapStart().ptr;
    AcquireSRWLockExclusive(&g_heapLock);
    g_heaps.push_back(h);
    ReleaseSRWLockExclusive(&g_heapLock);
    Log("native: a shader-visible descriptor heap: %u descriptors (CPU 0x%llX, GPU 0x%llX)", h.count,
        static_cast<unsigned long long>(h.cpu), static_cast<unsigned long long>(h.gpu));
}

void OnRootSignature(ID3D12RootSignature* signature, const void* blob, size_t bytes) {
    if (!Armed() || !signature) return;
    auto* layout = new nstereo::RootLayout;
    const bool ok = rootsig::Read(blob, bytes, layout);
    if (!ok) {
        delete layout;
        layout = nullptr;
    }
    (ok ? g_rootsRead : g_rootsUnread).fetch_add(1, std::memory_order_relaxed);
    g_roots.Put(reinterpret_cast<uint64_t>(signature), layout);
}

const nstereo::RootLayout* RootLayoutOf(uint64_t signature) { return g_roots.Get(signature); }

void ScreenSize(uint32_t* width, uint32_t* height) {
    *width = g_screenW.load(std::memory_order_relaxed);
    *height = g_screenH.load(std::memory_order_relaxed);
}

bool TableCbv(uint64_t table, unsigned index, uint64_t* va, uint32_t* size) {
    if (!g_descInc) return false;
    AcquireSRWLockShared(&g_heapLock);
    const uint64_t cpu = nstereo::CpuOfGpu(g_heaps, table);
    ReleaseSRWLockShared(&g_heapLock);
    if (!cpu) return false;
    SlotCbv c;
    if (!g_table.Get(cpu + static_cast<uint64_t>(index) * g_descInc, &c)) return false;
    *va = c.va;
    *size = c.size;
    return true;
}

void OnCopyDescriptor(UINT n, D3D12_CPU_DESCRIPTOR_HANDLE dst, D3D12_CPU_DESCRIPTOR_HANDLE src) {
    if (!Armed() || !g_descInc || n == 0) return;
    const nstereo::HookCost::Scope cost(&g_descCost, n, &Qpc);
    const uint32_t tick = g_tick.load(std::memory_order_relaxed);
    g_table.Copy(n, dst.ptr, src.ptr, g_descInc, tick);
    if (!g_slotsOldKeep.load(std::memory_order_relaxed)) return;
    AcquireSRWLockExclusive(&g_slotLock);
    for (UINT i = 0; i < n; ++i) {
        const uint64_t from = src.ptr + static_cast<uint64_t>(i) * g_descInc, to = dst.ptr + static_cast<uint64_t>(i) * g_descInc;
        auto it = g_slots.find(from);
        if (it != g_slots.end()) {
            SlotCbv c = it->second;  // a copy: the insertion may move the map
            c.tick = tick;
            g_slots[to] = c;
        } else {
            g_slots.erase(to);
        }
    }
    ReleaseSRWLockExclusive(&g_slotLock);
}

void OnCbv(const D3D12_CONSTANT_BUFFER_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE slot) {
    if (!Armed()) return;
    const nstereo::HookCost::Scope cost(&g_descCost, 0, &Qpc);
    SlotCbv c;  // a null descriptor: the slot names no buffer any more
    if (desc && desc->BufferLocation) c = {desc->BufferLocation, desc->SizeInBytes, g_tick.load(std::memory_order_relaxed)};
    g_table.Put(slot.ptr, c);
    const bool old = g_slotsOldKeep.load(std::memory_order_relaxed);
    if (old) {
        AcquireSRWLockExclusive(&g_slotLock);
        if (!c.va) g_slots.erase(slot.ptr);
        else if (g_slots.size() < kMaxSlots) g_slots[slot.ptr] = c;
        ReleaseSRWLockExclusive(&g_slotLock);
    }
    if (!c.va || !g_eyesOn.load(std::memory_order_relaxed)) return;
    if (!old) return g_madeCbvs.Add({c.va, c.size});
    {
        std::lock_guard lock(g_frameMutex);
        if (g_frameCbvs.size() < kMaxFrameCbvs) g_frameCbvs.push_back({c.va, c.size});
    }
    std::lock_guard lock(g_cbvMutex);
    if (g_allCbvs.size() < kMaxAllCbvs) g_allCbvs[c.va] = c.size;
}

uint64_t GuardFrame() { return g_guardFrameNow; }

using Notes = std::vector<const nstereo::ListNotes*>;  // a frame's lists', in the order submitted

// The reload's magazines (reload/MagazineView.h): the scene's depth target this frame, by the lists that drew with it.
uint64_t SceneDepth(const Notes& lists) {
    reload::DepthVote votes;
    for (const nstereo::ListNotes* n : lists) n->depths.Each([&](uint64_t resource, int times) { votes.Add(resource, times); });
    return votes.Best();
}

// The state `resource` is in after these lists ran in this order. False: none of them says (`state` is left alone).
bool StateAfter(const Notes& lists, uint64_t resource, uint32_t* state) {
    bool found = false;
    for (const nstereo::ListNotes* n : lists) found = reload::LastState(n->transitions, resource, state) || found;
    return found;
}

bool OnPresent(ID3D12Resource* backbuffer, ID3D12CommandQueue* queue) {
    g_guardFrameNow = 0;
    if (!Armed()) return false;
    const bool replay = g_replayOn.load(std::memory_order_acquire) && !exiting::Quiet();
    const bool eyes = g_eyesOn.load(std::memory_order_acquire);
    // Close the frame.
    std::vector<void*> lists;  // the frame's mirrors, in submission order
    std::vector<Range> cbvs;
    bool noMirror = false, tooMany = false;
    {
        std::lock_guard lock(g_frameMutex);
        lists.swap(g_frameLists);
        cbvs.swap(g_frameCbvs);
        noMirror = g_frameNoMirror;
        tooMany = g_frameTooMany;
        g_frameNoMirror = g_frameTooMany = false;
        ++g_frameNo;
    }
    g_madeCbvs.Take(&cbvs);
    const uint32_t tick = g_tick.fetch_add(1, std::memory_order_relaxed);  // the frame this Present ends
    if (backbuffer) {
        const D3D12_RESOURCE_DESC bd = backbuffer->GetDesc();
        g_screenW.store(static_cast<uint32_t>(bd.Width), std::memory_order_relaxed);
        g_screenH.store(bd.Height, std::memory_order_relaxed);
        eyeinputs::Live().NoteImage(static_cast<uint32_t>(bd.Width), bd.Height);
    }
    const bool unsafe = g_frameUnsafe.exchange(false, std::memory_order_acq_rel);
    const int64_t nowQpc = Qpc();
    g_stall.Work(nowQpc, g_held.Since() != 0);
    g_stall.Frame();
    const double frameMs = g_lastPresentQpc ? Ms(nowQpc - g_lastPresentQpc) : 0.0;
    g_lastPresentQpc = nowQpc;
    // The left eye's record: the camera written for the frame this image was drawn from.
    const stereo::aer::Tag left = camwrite::TagCurrentPresent();
    const bool camera = left.Usable() && left.native;
    if (eyes) stereo::gameeyes::NoteCamera(camera);
    UpdateCut(replay && eyes && camera && !g_removed.load(std::memory_order_acquire));
    if (g_fence) listtimes::Poll(g_fence->GetCompletedValue(), g_gpuQueue);
    const bool newRule = eyes && !g_loadOld.load(std::memory_order_relaxed);
    const uint64_t copies = g_copyLists.exchange(0, std::memory_order_relaxed);
    ReplaySkip safety;
    if (newRule) {
        safety = g_load.Judge({frameMs, unsafe, camera, camwrite::HeadAtEyes(), lists.size(), copies, GetTickCount64()});
        static uint64_t saidMs = 0;
        if (g_load.Began() && camera && GetTickCount64() - saidMs >= 1000) {
            saidMs = GetTickCount64();
            Log("native: a load (%s: a %.0f ms frame, %zu lists, %llu on copy queues): no right eye until %d normal frames in "
                "a row", nstereo::LoadWatch::Name(g_load.Reason()), frameMs, lists.size(), static_cast<unsigned long long>(copies),
                g_load.Reason() == nstereo::LoadWatch::Why::Slow ? nstereo::kLoadingCooldown : nstereo::LoadWatch::kSettle);
        }
    } else {
        safety = g_safety.Judge(frameMs, unsafe, eyes ? 150.0 : nstereo::kLoadingFrameMs);
    }
    // `loadrule old` (new: the worker's PatchPause, by the GPU's time). Frames collapsing while the right eye is patched
    // (run23: 13 presents a second, then a GPU hang): patching pauses for 30 s at the third slow frame within 2 s; the
    // replay itself goes on (or skips, as loads do).
    if (eyes && !newRule && frameMs > 50.0 && !g_noPause.load(std::memory_order_relaxed) &&
        GetTickCount64() >= g_quietUntil.load(std::memory_order_relaxed)) {
        static uint64_t slow[3] = {};
        static int slowAt = 0;
        const uint64_t now = GetTickCount64();
        slow[slowAt] = now;
        slowAt = (slowAt + 1) % 3;
        const uint64_t oldest = slow[slowAt];
        if (oldest && now - oldest < 2000 && now >= g_patchPausedUntil.load()) {
            g_patchPausedUntil.store(now + 30000);
            Log("native: PATCHING PAUSED for 30 s: three frames over 50 ms within 2 s while the right eye was patched "
                "(the right eye shows the left's view meanwhile)");
            LogFlush();
        }
    }
    {
        std::lock_guard lock(g_statsMutex);
        ++g_stats.frames;
    }
    bool queued = false;
    auto finish = [&] {
        if (!queued) listmirror::Drop(lists.data(), lists.size());
        FlushHeld(HoldBusy::Wait, false);  // the game's held signals go after the replay
        g_holdOn.store(!newRule || g_load.Hold(), std::memory_order_release);
    };
    ReplaySkip skip = ReplaySkip::None;
    if (!replay) skip = ReplaySkip::Off;
    else if (g_removed.load(std::memory_order_acquire)) skip = ReplaySkip::DeviceRemoved;
    else if (safety != ReplaySkip::None) skip = safety;
    else if (lists.empty()) skip = ReplaySkip::NoLists;
    else if (noMirror) skip = ReplaySkip::NoMirror;
    else if (tooMany) skip = ReplaySkip::TooMany;
    else if (!queue || !backbuffer || !EnsureGpu(queue)) skip = ReplaySkip::Off;
    const int li = g_nextList;
    if (skip == ReplaySkip::None && g_fence->GetCompletedValue() < g_listDone[li]) skip = ReplaySkip::Busy;
    const bool eyesNow = eyes && skip == ReplaySkip::None && camera;
    if (eyes && !camera && (skip == ReplaySkip::None || skip == ReplaySkip::NoCamera)) {
        std::lock_guard lock(g_statsMutex);
        ++g_stats.noNativeTag;
    }
    if (eyesNow && g_jobsQueued.load(std::memory_order_acquire) >= kMaxJobs) skip = ReplaySkip::Busy;
    if (flicker::Asked()) {
        uint32_t notes = palette::TakeFrameNotes();
        if (unsafe) notes |= flicker::kNoteEarly;
        if (left.recordOf != left.frame) notes |= flicker::kNoteCarried;
        if (!eyesNow || skip != ReplaySkip::None) notes |= flicker::kNoteNoRight;
        if (uisplit::Enabled() && !uisplit::Splitting()) notes |= flicker::kNoteHudIn;
        flicker::g_notes.Open(left.frame, notes, left.native ? left.world : nullptr, left.shift);
    }
    if (skip != ReplaySkip::None) {
        if (skip != ReplaySkip::Off) CountSkip(skip);
        finish();
        return eyes;
    }

    // What the lists did and bind, from their mirrors' notes (pinned until this Present is done with them). The gathering's memory
    // stays from frame to frame.
    static nstereo::FrameGather gather;
    static Notes notes, replayNotes;
    gather.Begin();
    notes.assign(lists.size(), nullptr);
    listmirror::NotesOf(lists.data(), lists.size(), notes.data());
    static const nstereo::ListNotes kNoNotes;  // (every list here is a mirror of ours and has notes; were one not, it did nothing)
    for (const nstereo::ListNotes*& n : notes)
        if (!n) n = &kNoNotes;
    replayNotes.clear();
    std::vector<TableCbvRange> tableCbvs;
    // What the lists replayed for the right eye bind, and only that: `cbvs` (every constant buffer made in the
    // frame, for these lists or not) and the learned places go into the job's `wide` below (8u).
    static std::vector<Range> regions;  // what the tables hold (the rest is in `gather` already)
    regions.clear();
    // With `eyes`, the shadow-only lists are left out of the right eye's replay: it reads the maps the left eye's
    // lists drew (one map for both eyes, Genko NATIVE-STEREO.md B10), and their constants are not patched.
    std::vector<void*> replayLists;
    std::vector<int> replayNumbers;  // their places in the frame
    replayLists.reserve(lists.size());
    replayNumbers.reserve(lists.size());
    size_t shadowSkipped = 0, wordSkipped = 0, hudSkipped = 0, hudStayed = 0;
    // `hudonce`: the lists that draw only the HUD ran for the left eye. Their texture was copied for the headset at the
    // Present and their small pictures are still there, so the right eye needs them only for the states they leave.
    std::vector<char> hudOnly;
    if (eyesNow && g_hudOnce.load(std::memory_order_relaxed)) {
        hudOnly.assign(lists.size(), 0);
        std::vector<const std::vector<Transition>*> of(lists.size(), nullptr);
        for (size_t i = 0; i < lists.size(); ++i) {
            hudOnly[i] = notes[i]->HudOnly();
            of[i] = &notes[i]->transitions;
        }
        hudStayed = nstereo::KeepStates(of, &hudOnly);
    }
    // `skiplists A B` (the bisect kit): the frame's lists A..B, numbered in the order the game submitted them (as
    // `lists` logs them), are left out of the right eye's replay; what they draw stays the left eye's.
    const int skipFirst = eyesNow ? g_skipFirst.load(std::memory_order_relaxed) : -1;
    const int skipLast = g_skipLast.load(std::memory_order_relaxed);
    const bool table = eyesNow && g_listsWanted.exchange(false, std::memory_order_acq_rel);
    if (table)
        Log("native: lists: this frame's %zu lists on the present queue, in the order submitted (skiplists uses these "
            "numbers):",
            lists.size());
    for (size_t index = 0; index < lists.size(); ++index) {
        const nstereo::ListNotes& n = *notes[index];
        const bool shadowOnly = eyesNow && n.ShadowOnly() && !g_noSkipShadow.load(std::memory_order_relaxed);
        if (table && index < 160)
            Log("native: list %zu: passes: %u shadow (depth only, not the screen's shape), %u with the screen-sized "
                "depth, %u other; binds %zu buffers by address (root CBVs set %u times), %zu descriptor tables with constant "
                "buffers (tables set %u times); %zu transitions%s",
                index, n.shadowPasses, n.scenePasses, n.otherPasses - std::min(n.otherPasses, n.scenePasses), n.binds.size(),
                n.counts.bound[nstereo::kCountRootCbv], n.tables.size(), n.counts.bound[nstereo::kCountTable], n.transitions.size(),
                shadowOnly ? " -> shadow only: not replayed for the right eye" : "");
        if (shadowOnly) {
            ++shadowSkipped;
            continue;
        }
        if (skipFirst >= 0 && static_cast<int>(index) >= skipFirst && static_cast<int>(index) <= skipLast) {
            ++wordSkipped;
            continue;
        }
        if (!hudOnly.empty() && hudOnly[index]) {
            ++hudSkipped;
            continue;
        }
        replayLists.push_back(lists[index]);
        replayNumbers.push_back(static_cast<int>(index));
        replayNotes.push_back(&n);
        gather.Add(n, eyesNow);
    }
    // Every resource back to the state the frame's lists begin with.
    const std::vector<Transition>& back = gather.Restore();
    if (eyesNow) depthprobe::OnFrame(replayLists, gather.Transitions(), lists.size() - replayLists.size());
    if (eyesNow && frameprobe::On())
        frameprobe::OnFrame(notes, replayNotes, g_screenW.load(std::memory_order_relaxed), g_screenH.load(std::memory_order_relaxed), left.frame, uisplit::Splitting());
    const std::vector<nstereo::TableUse>& tableUses = gather.Tables();  // each handle and layout once
    // The tables' CBVs, through the heaps: the descriptors their root signature says are constant buffers.
    if (eyesNow && !tableUses.empty() && g_descInc) {
        std::vector<nstereo::Heap> heaps;
        AcquireSRWLockShared(&g_heapLock);
        heaps = g_heaps;
        ReleaseSRWLockShared(&g_heapLock);
        const bool old = g_slotsOldRead.load(std::memory_order_acquire);
        if (old) AcquireSRWLockShared(&g_slotLock);
        for (const nstereo::TableUse& t : tableUses) {
            const uint64_t cpu = nstereo::CpuOfGpu(heaps, t.gpu);
            if (!cpu) continue;
            nstereo::ForEachTableCbv(t.layout, [&](uint32_t k) {
                const uint64_t slot = cpu + static_cast<uint64_t>(k) * g_descInc;
                SlotCbv c;
                if (old) {
                    const auto it = g_slots.find(slot);
                    if (it == g_slots.end()) return;
                    c = it->second;
                } else if (!g_table.Get(slot, &c)) {
                    return;
                }
                const uint32_t age = tick - c.tick;
                regions.push_back({c.va, c.size,
                                   nstereo::kFromTable | t.scene | (age == 0 ? static_cast<uint32_t>(nstereo::kFromCbv) : 0u)});
                tableCbvs.push_back({c.va, c.size, age});
            });
        }
        if (old) ReleaseSRWLockShared(&g_slotLock);
    }
    if (eyesNow)
        for (const Range& r : regions) gather.AddRange(r.va, r.size, r.kinds);
    int64_t preparedTicks = Qpc() - nowQpc;  // the frame's lists, ranges and tables gathered (and merged, below)
    double xrCopyMs = 0;
    ID3D12GraphicsCommandList* ours = g_list[li].Get();
    g_nextList = (g_nextList + 1) % kRing;
    g_alloc[li]->Reset();
    ours->Reset(g_alloc[li].Get(), nullptr);
    if (!back.empty()) {
        std::vector<D3D12_RESOURCE_BARRIER> barriers;
        barriers.reserve(back.size());
        for (const Transition& t : back) barriers.push_back(ToBarrier(t));
        ours->ResourceBarrier(static_cast<UINT>(barriers.size()), barriers.data());
    }
    ours->Close();

    uint64_t v = g_fenceValue.load(std::memory_order_relaxed);
    stereo::aer::Tag leftTag = left;  // with the lens actually drawn, below
    bool snapping = false;
    uint32_t snapSeq = 0;
    const float shift = g_zeroShift.load(std::memory_order_relaxed) ? 0.0f : left.shift;
    reload::view::EyeShot magazine;  // image null: none
    stereo::gameeyes::DepthSource eyeDepth;  // each eye's temporal inputs; resource null: none
    if (eyesNow) {
        // The layer is told the lens actually drawn (the main projection in the constants), never what we
        // asked for: if the game keeps its 16:9 aspect, each eye shows that frustum and nothing is stretched.
        if (GetTickCount64() - g_measuredAt.load(std::memory_order_acquire) < 1000) {
            float p00, p11;
            const uint32_t a = g_measuredP00.load(std::memory_order_relaxed), b = g_measuredP11.load(std::memory_order_relaxed);
            std::memcpy(&p00, &a, 4);
            std::memcpy(&p11, &b, 4);
            if (p00 > 0 && p11 > 0) {
                leftTag.view.fov = stereo::SymmetricFov(1.0f / p00, 1.0f / p11);
                leftTag.other.fov = leftTag.view.fov;
            }
        }
        // The reload's magazines and the energy blade, into each finished eye before it is copied out. The depth target is
        // touched only when this frame's own lists drew with it and say what state they left it in: then it is alive.
        if (reload::view::Wants() || blade::draw::Wants() || slash::Wants() || sparks::Wants() || wreck::draw::Wants() || boom::Wants() || comfort::view::Wants() || comfort::anchors::Wants() || reload::sign::Wants()) {
            magazine.image = backbuffer;
            magazine.queue = queue;
            magazine.tag = &leftTag;
            if (GetTickCount64() - g_measuredAt.load(std::memory_order_acquire) < 1000) {
                const uint32_t a = g_measuredA.load(std::memory_order_relaxed), b = g_measuredB.load(std::memory_order_relaxed);
                std::memcpy(&magazine.depthA, &a, 4);
                std::memcpy(&magazine.depthB, &b, 4);
            }
            const uint64_t depth = SceneDepth(notes);
            if (depth && StateAfter(notes, depth, &magazine.depthState)) magazine.depth = reinterpret_cast<ID3D12Resource*>(depth);
            wreck::draw::DrawEye(magazine);  // an enemy in pieces: in the world, so under all that is the player's
            boom::DrawEye(magazine);         // and the explosion around them
            reload::view::DrawEye(magazine);
            blade::draw::DrawEye(magazine);
            slash::DrawEye(magazine);
            sparks::DrawEye(magazine);
            comfort::view::DrawEye(magazine);  // the edges close over all of the above; what must stay in sight comes after it
            comfort::anchors::DrawEye(magazine);  // nearest to the eye, and seen where a vignette closes
            reload::sign::DrawEye(magazine);  // ... but for the signs at the guns, an arm away
        }
        // Each eye's temporal inputs: the scene's depth goes with the image, under the magazines' own rule (above).
        eyeinputs::Live().Tick(GetTickCount64());
        if (eyeinputs::Live().WantsDepth()) {
            const uint64_t depth = SceneDepth(notes);
            if (depth && StateAfter(notes, depth, &eyeDepth.state)) eyeDepth.resource = reinterpret_cast<ID3D12Resource*>(depth);
        }
        {
            const int64_t t0 = Qpc();
            stereo::gameeyes::Submit(backbuffer, queue, leftTag, eyeDepth);  // the left eye's image, before the replay
            xrCopyMs += Ms(Qpc() - t0);
        }
        spectator::TakeEye(backbuffer, queue, leftTag);  // for the window (off: one load)
        if (!g_snapBusy.load() && g_snapWanted.exchange(false)) {
            snapping = SnapCopy(0, backbuffer, queue);
            if (snapping) g_snapBusy.store(true);
        }
        Job job;
        job.madeQpc = nowQpc;
        std::memcpy(job.ours, left.world, sizeof(job.ours));
        // Every camera the renderer may have drawn from: ours and the game's own slot values, the newest
        // first, distinct (render/CamWrite.h CameraCandidates; run18: the AC test's constants matched none of ours).
        camwrite::CameraCandidate cands[camwrite::kCandidates];
        const size_t nc = camwrite::CameraCandidates(cands, camwrite::kCandidates);
        std::vector<size_t> camFrom;  // each of job.cams' candidate
        for (size_t i = 0; i < nc && job.cams.size() < 6; ++i) {
            // The game's own slots only while they matched in the last 2 s (run20/21: never): fewer cameras,
            // a faster patch (run21: 12 cameras, 8-12 ms a frame).
            if (cands[i].source != 0 &&
                GetTickCount64() - g_gameSlotHitMs.load(std::memory_order_relaxed) > 2000)
                continue;
            bool dup = false;
            for (size_t k = 0; k < job.cams.size(); ++k) {
                const nstereo::EyeCamera& c = job.cams[k];
                if (std::memcmp(c.p, cands[i].world + 12, 12) != 0 || std::memcmp(c.f, cands[i].world + 8, 12) != 0) continue;
                dup = true;
                if (job.sources[k] == 0 && cands[i].source == 0) job.slotMasks[k] |= cands[i].slots;
            }
            if (dup) continue;
            job.cams.push_back(nstereo::MakeEyeCamera(cands[i].world));
            job.sources.push_back(cands[i].source);
            job.slotMasks.push_back(cands[i].source == 0 ? cands[i].slots : uint8_t{0});
            camFrom.push_back(i);
        }
        // The camera guard: every camera value lately written that is not this frame's: ours of other frames, and the
        // game's own (never its copies of ours: render/CamWrite.cpp AddCandidate). Compared only, never patched.
        const nstereo::guard::Cam leftCam = nstereo::guard::CamOfWorld(left.world);
        auto whenOf = [&](const camwrite::CameraCandidate& c) {
            return nstereo::guard::WhenOf(nstereo::guard::CamOfWorld(c.world), c.source == 0, c.frame, leftCam, left.recordOf);
        };
        for (size_t i = 0; i < nc && job.gameCams.size() < nstereo::ScanDiag::kMostGameCams; ++i) {
            const nstereo::guard::When when = whenOf(cands[i]);
            if (when == nstereo::guard::When::This) continue;
            job.gameCams.push_back(nstereo::guard::CamOfWorld(cands[i].world));
            job.gameEyes.push_back(nstereo::MakeEyeCamera(cands[i].world));
            job.gameWhen.push_back(when);
            job.gameBack.push_back(static_cast<int>(static_cast<int64_t>(left.recordOf) - static_cast<int64_t>(cands[i].frame)));
        }
        job.frame = left.frame;
        job.recordOf = left.recordOf;
        g_guardFrameNow = left.frame;
        job.oursP11 = left.view.fov.angleUp > 0.01f && left.view.fov.angleUp < 1.55f ? 1.0f / std::tan(left.view.fov.angleUp) : 0.0f;
        job.gameP11 = nstereo::guard::P11OfFovY(left.gameFovY);
        for (size_t ci = 0; ci < job.cams.size(); ++ci)
            if (std::memcmp(job.cams[ci].p, left.world + 12, 12) == 0 && std::memcmp(job.cams[ci].f, left.world + 8, 12) == 0)
                job.current = static_cast<int>(ci);
        if (job.current < 0) {  // the tag's camera fell out of the candidates: add it, it is the current one
            job.current = static_cast<int>(job.cams.size());
            job.cams.push_back(nstereo::MakeEyeCamera(left.world));
            job.sources.push_back(0);
            job.slotMasks.push_back(0);
        }
        for (const size_t i : camFrom) job.camWhen.push_back(whenOf(cands[i]));
        job.camWhen.resize(job.cams.size(), nstereo::guard::When::This);  // the one added is the frame's own
        job.wide = std::move(cbvs);
        for (Range& r : job.wide) r.kinds |= nstereo::kFromCbv;
        for (Range r : Learned()) {
            r.kinds |= nstereo::kFromLearned;
            job.wide.push_back(r);
        }
        if (g_unbound.load(std::memory_order_relaxed)) {  // `unbound`: everything at once, as before
            for (const Range& r : job.wide) gather.AddRange(r.va, r.size, r.kinds);
            job.wide.clear();
        }
        {
            const int64_t t0 = Qpc();
            gather.Merge(&job.regions);
            preparedTicks += Qpc() - t0;
        }
        job.tableCbvs = std::move(tableCbvs);
        job.shift = shift;
        job.patchPos = g_patchPos.load(std::memory_order_relaxed);
        job.snap = snapping;
        job.snapSeq = snapSeq = snapping ? g_snapSeq.fetch_add(1, std::memory_order_acq_rel) + 1 : 0;
        job.listsRun = replayLists.size();
        job.listsShadow = shadowSkipped;
        job.listsSkipped = wordSkipped;
        job.waitA = ++v;
        queue->Signal(g_fence.Get(), job.waitA);
        job.signalB = ++v;
        queue->Wait(g_fence.Get(), job.signalB);
        job.waitC = v + 1;
        job.signalD = v + 2;
        {
            std::lock_guard lock(g_jobMutex);
            g_jobs.push_back(std::move(job));
        }
        g_jobsQueued.fetch_add(1, std::memory_order_acq_rel);
        g_jobCv.notify_one();
    }
    // The replay: our transitions, then the frame's lists again.
    std::vector<ID3D12CommandList*> submit;
    submit.reserve(lists.size() + 1);
    submit.push_back(ours);
    for (void* l : replayLists) submit.push_back(static_cast<ID3D12CommandList*>(l));
    if (eyesNow && g_gpuTime.load(std::memory_order_relaxed)) {
        ComPtr<ID3D12Device> device;
        if (SUCCEEDED(queue->GetDevice(IID_PPV_ARGS(&device))) && listtimes::Due(device.Get(), 1000)) {
            std::vector<listtimes::What> what;
            what.reserve(replayLists.size());
            for (size_t i = 0; i < replayLists.size(); ++i) what.push_back(Describe(*replayNotes[i], replayNumbers[i]));
            listtimes::Weave(&submit, std::move(what));
        }
    }
    const int64_t listsQpc = Qpc();
    queue->ExecuteCommandLists(static_cast<UINT>(submit.size()), submit.data());
    const double listsMs = Ms(Qpc() - listsQpc);
    if (eyesNow) {
        queue->Signal(g_fence.Get(), ++v);  // waitC: the right eye's lists are done
        queue->Wait(g_fence.Get(), ++v);    // signalD: the constants are back before anything of the game's runs
        stereo::aer::Tag right = leftTag;
        right.eye = stereo::aer::kRight;
        right.view = leftTag.other;
        if (magazine.image) {
            // The replay drew the right eye into the same depth target and left it as its own lists do.
            magazine.right = true;
            magazine.shift = shift;
            if (magazine.depth) StateAfter(replayNotes, reinterpret_cast<uint64_t>(magazine.depth), &magazine.depthState);
            wreck::draw::DrawEye(magazine);
            boom::DrawEye(magazine);
            reload::view::DrawEye(magazine);
            blade::draw::DrawEye(magazine);
            slash::DrawEye(magazine);
            sparks::DrawEye(magazine);
            comfort::view::DrawEye(magazine);
            comfort::anchors::DrawEye(magazine);  // nearest to the eye, and seen where a vignette closes
            reload::sign::DrawEye(magazine);  // ... but for the signs at the guns, an arm away
        }
        {
            const int64_t t0 = Qpc();
            if (eyeDepth.resource) StateAfter(replayNotes, reinterpret_cast<uint64_t>(eyeDepth.resource), &eyeDepth.state);
            stereo::gameeyes::Submit(backbuffer, queue, right, eyeDepth);  // the right eye's image
            xrCopyMs += Ms(Qpc() - t0);
        }
        spectator::TakeEye(backbuffer, queue, right);
        if (snapping && !SnapCopy(1, backbuffer, queue)) {
            snapping = false;
            g_snapBusy.store(false);  // never left busy: the next `snap` must work
            Log("native: snap: the right eye's image could not be copied: no files written");
        }
    }
    queue->Signal(g_fence.Get(), ++v);
    listtimes::Queued(v);
    if (snapping) SnapWrite(v, snapSeq);
    g_listDone[li] = v;
    g_fenceValue.store(v, std::memory_order_release);
    listmirror::Release(lists.data(), lists.size(), g_fence.Get(), v);  // reusable once the replay is done
    queued = true;
    {
        std::lock_guard lock(g_statsMutex);
        ++g_stats.ran;
        if (eyesNow) ++g_stats.eyes;
        g_stats.lists += replayLists.size();
        g_stats.shadowSkipped += shadowSkipped;
        g_stats.hudSkipped += hudSkipped;
        g_stats.hudStayed += hudStayed;
        g_stats.restores += back.size();
        if (eyesNow) {
            ++g_stats.cost.presents;
            g_stats.cost.prepareMs += Ms(preparedTicks);
            g_stats.cost.xrCopyMs += xrCopyMs;
            g_stats.cost.listsMs += listsMs;
            g_stats.cost.presentMs += Ms(Qpc() - nowQpc);
        }
    }
    static bool firstLogged = false;
    if (!firstLogged) {
        firstLogged = true;
        Log("native: the first replay: %zu lists again on the present queue after %zu restoring transitions%s",
            lists.size(), back.size(), eyesNow ? ", with the right eye's constants" : " (unchanged)");
    }
    finish();
    return eyes;
}

bool Drain(unsigned ms) {
    if (!g_fence) return true;
    const uint64_t v = g_fenceValue.load(std::memory_order_acquire);
    if (g_fence->GetCompletedValue() >= v) return true;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event) return false;
    g_fence->SetEventOnCompletion(v, event);
    WaitForSingleObject(event, ms);
    CloseHandle(event);
    return g_fence->GetCompletedValue() >= v;
}

}  // namespace rv::nsreplay
