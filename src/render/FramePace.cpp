// Frame pacing's Windows side: see render/FramePace.h and pace/PaceMath.h. The wait (a high-resolution
// waitable timer, then a short spin) follows Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
// src/xr/HeadTracking.cpp PaceGamePresent; the rest is written for this mod.
#include "render/FramePace.h"

#include <windows.h>
#include <d3d12.h>

#include <atomic>
#include <cstdio>

#include "common/Exiting.h"
#include "common/Log.h"
#include "pace/FrameTimes.h"
#include "pace/PaceMath.h"
#include "render/LongFrameLive.h"
#include "render/NsReplay.h"
#include "xr/StereoPose.h"

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace rv::pace {
namespace {

using stereo::SeqBox;

std::wstring g_dir;
std::atomic<bool> g_started{false};
int64_t g_qpcFrequency = 0;

// ---- Settings (the pace thread writes, everyone reads) ----
std::atomic<bool> g_on{true}, g_logEverySecond{false}, g_aheadWanted{true}, g_buffer{false};
std::atomic<int64_t> g_leadSetting{-1};
std::atomic<double> g_longMs{0};

// ---- The XR thread's ----
PhaseLock g_lock;
ShowStats g_show;
PoseAhead g_ahead;
uint64_t g_statsAtMs = 0;
uint64_t g_marginValue = 0;  // the finished frame the last margin was taken from
uint64_t g_waited = 0, g_passed = 0;  // `buffer`: NotePairs' counts since the last line
std::atomic<uint64_t> g_withheld{0};  // pairs kept back, since the last line
SeqBox<Grid> g_grid;
std::atomic<int> g_aheadFrames{0};

// ---- The pace thread's ----
struct Done {
    uint64_t value = 0;  // the newest frame finished on the game's present queue
    int64_t ns = 0;      // when (the pace thread saw it)
};
SeqBox<Done> g_done;
HANDLE g_doneEvent = nullptr;
// The fence on the game's present queue. Kept (never released: D3D objects must not go from DllMain); made
// again only if the game makes a new device.
std::atomic<ID3D12Fence*> g_fence{nullptr};

// ---- The presenting thread's ----
struct Started {
    uint64_t value = 0;
    int64_t releaseNs = 0;  // when the frame that ends with this value was released (0: not known)
};
constexpr int kRing = 16;
struct PresentSide {
    ID3D12CommandQueue* queue = nullptr;
    ID3D12Device* device = nullptr;
    uint64_t value = 0;
    Started ring[kRing];
    uint64_t measuredValue = 0;
    FrameTime frame;
    int64_t prevReleaseNs = 0;
    Steady steady;  // `buffer`: the game's schedule
    HANDLE timer = nullptr;
    bool timerTried = false;
    bool queuedThisFrame = false;
    bool firstHoldLogged = false;
};
PresentSide g_p;
std::atomic_flag g_presentBusy = ATOMIC_FLAG_INIT;  // one presenting thread at a time (there is only one)

// What the presenting thread tells the XR thread's line.
struct PresentStats {
    uint64_t frames = 0, heldFrames = 0;
    uint64_t late = 0, lost = 0;  // `buffer`: frames behind their slot, slots missed
    int64_t heldSumNs = 0;
    int64_t frameNs = 0, frameDevNs = 0, leadNs = 0;
    int32_t why = static_cast<int32_t>(Why::NoHeadset);
};
PresentStats g_stats;                 // the presenting thread's running totals
SeqBox<PresentStats> g_statsBox;
PresentStats g_statsBefore;           // the XR thread's last reading
std::atomic<int64_t> g_heldMaxNs{0};  // since the XR thread's last line
FrameRing g_frames;                   // every frame's length, for the pace thread's `frames:` line
int64_t g_presentEndNs = 0, g_heldNs = 0;  // the presenting thread's: the last frame's end, and its hold after it

Settings CurrentSettings() {
    Settings s;
    s.on = g_on.load(std::memory_order_relaxed);
    s.leadNs = g_leadSetting.load(std::memory_order_relaxed);
    s.log = g_logEverySecond.load(std::memory_order_relaxed);
    s.ahead = g_aheadWanted.load(std::memory_order_relaxed);
    s.buffer = g_buffer.load(std::memory_order_relaxed);
    s.longMs = g_longMs.load(std::memory_order_relaxed);
    return s;
}

// rubiconvr_pace.txt, read whole (small). False: not there.
bool ReadFile(const std::wstring& dir, std::string* text) {
    FILE* f = _wfopen((dir + kFile).c_str(), L"rb");
    if (!f) return false;
    char buf[1024];
    size_t n;
    text->clear();
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0 && text->size() < 8192) text->append(buf, n);
    std::fclose(f);
    return true;
}

void ReadSettings(bool first) {
    std::string text;
    const bool there = ReadFile(g_dir, &text);
    const Settings s = Parse(there, text);
    if (!first && s == CurrentSettings()) return;
    g_on.store(s.on, std::memory_order_relaxed);
    g_leadSetting.store(s.leadNs, std::memory_order_relaxed);
    g_logEverySecond.store(s.log, std::memory_order_relaxed);
    g_aheadWanted.store(s.ahead, std::memory_order_relaxed);
    g_buffer.store(s.buffer, std::memory_order_relaxed);
    g_longMs.store(s.longMs, std::memory_order_relaxed);
    char lead[48];
    if (s.leadNs >= 0) std::snprintf(lead, sizeof(lead), "%.2f ms", static_cast<double>(s.leadNs) / static_cast<double>(kMs));
    else std::snprintf(lead, sizeof(lead), "measured (1..3 ms)");
    Log("pace: %ls %s: %s; one game frame for each headset frame, each done %s before the headset takes it; the "
        "camera's pose %s; %s; a line every %s (words: on|off, lead <ms>|auto, log, ahead on|off, buffer on|off, long [<ms>]; read "
        "again every second). A cap AT the headset's rate only: a slower game is never held, the headset's rate is "
        "never touched",
        kFile, there ? "read" : "is not there (the defaults)", s.on ? "ON" : "OFF", lead,
        s.ahead ? "is predicted for the headset frame that shows the image" : "is the headset's current frame's",
        s.on && s.buffer ? "buffer ON: one finished pair may wait for the next headset frame, so none is passed over, and a "
                           "late game is never held"
                         : "buffer off: the newest finished pair each time",
        s.log ? "second" : "5 s");
    longframe::Configure(s.longMs);
}

DWORD WINAPI PaceThread(void*) {
    const exiting::ThreadScope scope("pace");
    SetThreadDescription(GetCurrentThread(), L"RubiconVR pace");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    uint64_t readAt = GetTickCount64();
    uint64_t last = 0;
    FrameTimes frames;
    int64_t framesFrom = NowNs();
    while (!exiting::Leaving()) {
        WaitForSingleObject(g_doneEvent, 100);
        if (ID3D12Fence* fence = g_fence.load(std::memory_order_acquire)) {
            const uint64_t done = fence->GetCompletedValue();
            // UINT64_MAX: the device was removed. Values only grow (a new fence starts where the last ended).
            if (done != UINT64_MAX && done > last) {
                last = done;
                g_done.Write({done, NowNs()});
            }
        }
        const uint64_t now = GetTickCount64();
        if (now - readAt >= 1000) {
            readAt = now;
            ReadSettings(false);
        }
        g_frames.Take([&](const FrameSpan& f) { frames.Add(f); });
        const int64_t span = NowNs() - framesFrom;
        if (span < (g_logEverySecond.load(std::memory_order_relaxed) ? 1000 : 5000) * kMs) continue;
        if (!frames.Empty())
            Log("frames: %s; native stereo %s", frames.Take(static_cast<double>(span) / 1e9).c_str(),
                nsreplay::Armed() ? "hooked" : "NOT hooked (the game's own frames)");
        framesFrom += span;
    }
    return 0;
}

// The fence for `queue` (its device's). False: none (logged once).
bool EnsureFence(PresentSide& p, ID3D12CommandQueue* queue) {
    if (p.queue == queue && g_fence.load(std::memory_order_relaxed)) return true;
    ID3D12Device* device = nullptr;
    if (FAILED(queue->GetDevice(IID_PPV_ARGS(&device))) || !device) return false;
    device->Release();  // compared only; the hook keeps the game's device referenced
    if (device != p.device || !g_fence.load(std::memory_order_relaxed)) {
        ID3D12Fence* fence = nullptr;
        const HRESULT hr = device->CreateFence(p.value, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
        if (FAILED(hr) || !fence) {
            static std::atomic<bool> logged{false};
            if (!logged.exchange(true)) Log("pace: no fence on the game's device (0x%08X): the game is not paced", static_cast<unsigned>(hr));
            return false;
        }
        g_fence.store(fence, std::memory_order_release);  // the old one (another device's) is left alone
        p.device = device;
    }
    p.queue = queue;
    return true;
}

// Waits until `targetNs` (never past `latestNs`): the timer for all but the last half millisecond, then a spin.
void WaitUntil(PresentSide& p, int64_t targetNs, int64_t latestNs) {
    if (!p.timerTried) {
        p.timerTried = true;
        p.timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        const bool highRes = p.timer != nullptr;
        if (!p.timer) p.timer = CreateWaitableTimerW(nullptr, TRUE, nullptr);
        Log("pace: the hold waits on %s, then spins the last 0.5 ms",
            highRes ? "a high-resolution waitable timer" : (p.timer ? "a waitable timer" : "the clock only (no timer)"));
    }
    if (targetNs > latestNs) targetNs = latestNs;
    for (;;) {
        const int64_t remaining = targetNs - NowNs();
        if (remaining <= 0) return;
        const int64_t part = p.timer ? TimerPart100ns(remaining) : 0;
        if (part > 0) {
            LARGE_INTEGER due;
            due.QuadPart = -part;
            if (SetWaitableTimer(p.timer, &due, 0, nullptr, nullptr, FALSE)) {
                WaitForSingleObject(p.timer, static_cast<DWORD>(remaining / kMs) + 2);
                continue;
            }
        }
        for (int i = 0; i < 16; ++i) YieldProcessor();
    }
}

}  // namespace

int64_t NowNs() {
    if (!g_qpcFrequency) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        g_qpcFrequency = f.QuadPart;
    }
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (t.QuadPart / g_qpcFrequency) * 1000000000ll + (t.QuadPart % g_qpcFrequency) * 1000000000ll / g_qpcFrequency;
}

void Start(const std::wstring& exeDir) {
    if (g_started.load(std::memory_order_acquire)) return;
    g_dir = exeDir;
    NowNs();
    ReadSettings(true);
    g_doneEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_doneEvent) {
        Log("pace: no event (error %lu): the game is not paced", GetLastError());
        return;
    }
    if (HANDLE t = CreateThread(nullptr, 0, PaceThread, nullptr, 0, nullptr)) {
        CloseHandle(t);
        g_started.store(true, std::memory_order_release);
    } else {
        Log("pace: no thread (error %lu): the game is not paced", GetLastError());
    }
}

// ---- The XR thread --------------------------------------------------------------------------------

PickStamp Pick() {
    PickStamp s;
    s.ns = NowNs();
    Done d;
    if (g_done.Read(&d)) {
        s.doneValue = d.value;
        s.doneNs = d.ns;
    }
    return s;
}

int PoseAheadFrames() { return g_aheadFrames.load(std::memory_order_relaxed); }

bool Buffering() { return g_on.load(std::memory_order_relaxed) && g_buffer.load(std::memory_order_relaxed); }

void NotePairs(int waiting, int passed) {
    if (waiting > 0) ++g_waited;
    if (passed > 0) g_passed += static_cast<uint64_t>(passed);
}

void NoteWithheld() { g_withheld.fetch_add(1, std::memory_order_relaxed); }

bool LongFramesWanted(const std::wstring& dir) {
    std::string text;
    return ReadFile(dir, &text) && Parse(true, text).longMs > 0;
}

void HeadsetStopped() {
    if (!g_started.load(std::memory_order_acquire)) return;
    g_lock.Reset();
    g_grid.Write(Grid{});
    g_aheadFrames.store(0, std::memory_order_relaxed);
}

void HeadsetFrame(const HeadsetFrameInfo& f) {
    if (!g_started.load(std::memory_order_acquire)) return;
    g_lock.Update(f.pick.ns, f.periodNs);
    g_grid.Write(g_lock.Get(f.showing));
    if (f.showing) {
        g_show.Frame(f.newImage);
        // The frame done this long before the pick: only from a frame that finished since the last margin.
        if (f.newImage && f.pick.doneValue > g_marginValue && f.pick.doneNs && f.pick.doneNs <= f.pick.ns) {
            g_marginValue = f.pick.doneValue;
            g_show.Margin(f.pick.ns - f.pick.doneNs);
        }
        if (f.newImage) g_ahead.Note(f.poseAgeFrames);
    }
    const uint64_t nowMs = GetTickCount64();
    if (!g_statsAtMs) g_statsAtMs = nowMs;
    const uint64_t every = g_logEverySecond.load(std::memory_order_relaxed) ? 1000 : 5000;
    if (nowMs - g_statsAtMs < every) return;
    PresentStats st;
    if (!g_statsBox.Read(&st)) st = g_statsBefore;
    Summary s;
    s.seconds = static_cast<double>(nowMs - g_statsAtMs) / 1000.0;
    s.periodNs = f.periodNs;
    s.gameFrames = st.frames - g_statsBefore.frames;
    s.heldFrames = st.heldFrames - g_statsBefore.heldFrames;
    s.heldSumNs = st.heldSumNs - g_statsBefore.heldSumNs;
    s.heldMaxNs = g_heldMaxNs.exchange(0, std::memory_order_relaxed);
    s.show = g_show;
    s.frameNs = st.frameNs;
    s.frameDevNs = st.frameDevNs;
    s.leadNs = st.leadNs;
    s.why = static_cast<Why>(st.why);
    s.buffer = Buffering();
    s.waited = g_waited;
    s.passed = g_passed;
    s.withheld = g_withheld.exchange(0, std::memory_order_relaxed);
    s.late = st.late - g_statsBefore.late;
    s.lost = st.lost - g_statsBefore.lost;
    g_waited = g_passed = 0;
    // The pose's display time, from what this period's pairs showed; in force from the next headset frame.
    const bool locked = s.buffer ? g_show.Following() : g_show.Locked(s.gameFrames) && s.heldFrames * 2 >= s.gameFrames;
    const int ahead = g_ahead.Decide(g_aheadWanted.load(std::memory_order_relaxed), locked, s.buffer);
    if (ahead != g_aheadFrames.exchange(ahead, std::memory_order_relaxed)) {
        Log("pace: the game's camera now gets the head pose predicted %d headset frame(s) ahead of the current one "
            "(%s)", ahead, ahead ? "the frame that shows its image" : "the pacing is not locked, or `ahead off`");
    }
    s.ahead = ahead;
    // Quiet while nothing is paced and nothing is shown (a menu before the session runs).
    if (s.gameFrames || g_show.headset) Log("pace: %s", SummaryText(s).c_str());
    g_statsBefore = st;
    g_statsAtMs = nowMs;
    g_show.Next();
}

// ---- The presenting thread ------------------------------------------------------------------------

void FrameQueued(ID3D12CommandQueue* queue) {
    if (!g_started.load(std::memory_order_acquire) || !queue || exiting::Quiet()) return;
    if (g_presentBusy.test_and_set(std::memory_order_acquire)) return;
    PresentSide& p = g_p;
    p.queuedThisFrame = false;
    Grid grid;
    // The fence is signalled only while a headset frame could take this image (the frame time is measured
    // before the first hold, and all the time after).
    const bool live = g_on.load(std::memory_order_relaxed) && g_grid.Read(&grid) && PeriodValid(grid.periodNs) &&
                      grid.showing && NowNs() - grid.lastNs <= grid.periodNs * 5 / 2;
    if (live && EnsureFence(p, queue)) {
        ID3D12Fence* fence = g_fence.load(std::memory_order_relaxed);
        const uint64_t v = ++p.value;
        // After everything this frame put on the present queue (the game's lists, the eyes' copies, the right
        // eye's replay): reached when the frame's images are finished.
        if (SUCCEEDED(queue->Signal(fence, v))) {
            fence->SetEventOnCompletion(v, g_doneEvent);
            p.ring[v % kRing] = {v, p.prevReleaseNs};
            p.queuedThisFrame = true;
        }
    }
    g_presentBusy.clear(std::memory_order_release);
}

void HoldAfterPresent() {
    if (!g_started.load(std::memory_order_acquire) || exiting::Quiet()) return;  // closing: never held
    if (g_presentBusy.test_and_set(std::memory_order_acquire)) return;
    PresentSide& p = g_p;
    // The newest finished frame: from its release to its end on the GPU.
    Done done;
    if (g_done.Read(&done) && done.value > p.measuredValue) {
        p.measuredValue = done.value;
        const Started& s = p.ring[done.value % kRing];
        if (s.value == done.value && s.releaseNs && done.ns > s.releaseNs) p.frame.Add(done.ns - s.releaseNs);
    }
    const Settings settings = CurrentSettings();
    HoldIn in;
    in.on = settings.on;
    if (!g_grid.Read(&in.grid)) in.grid = {};
    in.nowNs = NowNs();
    if (g_presentEndNs) g_frames.Put({in.nowNs - g_presentEndNs, g_heldNs});
    g_presentEndNs = in.nowNs;
    in.prevReleaseNs = p.prevReleaseNs;
    in.frameNs = p.frame.Ready() ? p.frame.MeanNs() : 0;
    in.leadNs = LeadNs(settings, p.frame.DevNs());
    Hold h;
    if (settings.buffer) {
        h = PlanSteady(in, &p.steady);
    } else {
        p.steady.Reset();
        h = PlanHold(in);
    }
    // Without this frame's fence signal there is nothing to aim at: not held.
    if (h.holdNs > 0 && !p.queuedThisFrame) h.holdNs = 0, h.why = Why::Measuring;
    if (h.holdNs > 0) {
        if (!p.firstHoldLogged) {
            p.firstHoldLogged = true;
            Log("pace: the first hold: %.2f ms in the game's Present (headset period %.2f ms, the game's frame "
                "%.2f ms from its release to its images done, lead %.2f ms)",
                static_cast<double>(h.holdNs) / static_cast<double>(kMs),
                static_cast<double>(in.grid.periodNs) / static_cast<double>(kMs),
                static_cast<double>(in.frameNs) / static_cast<double>(kMs),
                static_cast<double>(in.leadNs) / static_cast<double>(kMs));
        }
        // The watchdog: whatever the plan says, never longer than one period + 2 ms.
        WaitUntil(p, h.releaseNs, in.nowNs + in.grid.periodNs + kWatchdogNs);
    }
    const int64_t released = NowNs();
    const int64_t held = h.holdNs > 0 ? released - in.nowNs : 0;
    g_heldNs = held;
    // A frame that is not on the headset's clock is not measured from (the session stopped, pacing off).
    const bool onClock = h.why == Why::Held || h.why == Why::Late || h.why == Why::Measuring || h.why == Why::Slow;
    p.prevReleaseNs = onClock ? released : 0;
    if (!onClock && (h.why == Why::Off || h.why == Why::NoHeadset)) p.frame.Reset();

    ++g_stats.frames;
    if (held > 0) {
        ++g_stats.heldFrames;
        g_stats.heldSumNs += held;
        if (held > g_heldMaxNs.load(std::memory_order_relaxed)) g_heldMaxNs.store(held, std::memory_order_relaxed);
    }
    if (h.why == Why::Late) ++g_stats.late;
    g_stats.lost = p.steady.lost;
    g_stats.frameNs = p.frame.MeanNs();
    g_stats.frameDevNs = p.frame.DevNs();
    g_stats.leadNs = in.leadNs;
    g_stats.why = static_cast<int32_t>(h.why);
    g_statsBox.Write(g_stats);
    g_presentBusy.clear(std::memory_order_release);
}

}  // namespace rv::pace
