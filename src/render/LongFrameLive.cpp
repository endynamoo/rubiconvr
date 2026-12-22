// Long frames' Windows side: see render/LongFrameLive.h and pace/LongFrame.h. Written for this mod.
#include "render/LongFrameLive.h"

#include <windows.h>
#include <intrin.h>
#include <psapi.h>

#include "common/Exiting.h"
#include "common/Log.h"

namespace rv::longframe {
namespace {

std::atomic<double> g_limitMs{0};
std::atomic<uint32_t> g_generation{0};  // counts the times it was switched on: the presenting thread starts afresh

double PerMs() {
    static const double perMs = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<double>(f.QuadPart) / 1000.0;
    }();
    return perMs;
}
double Ms(int64_t ticks) { return static_cast<double>(ticks) / PerMs(); }

// ---- What any thread notes, taken at the next frame's start ----

std::atomic<int64_t> g_mark[kMarks]{};
struct Reads {
    std::atomic<int64_t> last{0}, sum{0};
};
Reads g_held, g_gpu;
constexpr double kPollGapMs = 1.0;  // reads further apart are not one wait
std::atomic<uint32_t> g_shaders{0};
std::atomic<int64_t> g_shaderTicks{0};
std::atomic<bool> g_shadersCounted{false};

// A thread's processor time from one of its stamps to the next, against the clock's: its cycles over the counter's.
struct Clocked {
    std::atomic<uint32_t> thread{0};
    std::atomic<uint64_t> cycles{0}, tsc{0};
    std::atomic<int64_t> at{0};
    std::atomic<float> ranMs{-1}, ofMs{0};
};
Clocked g_clock[kWho];

void Clock(Who who, int64_t now) {
    Clocked& c = g_clock[who];
    ULONG64 cycles = 0;
    if (!QueryThreadCycleTime(GetCurrentThread(), &cycles)) return;
    const uint64_t tsc = __rdtsc();
    const uint32_t me = GetCurrentThreadId();
    const bool same = c.thread.exchange(me, std::memory_order_relaxed) == me;
    const uint64_t cyclesWas = c.cycles.exchange(cycles, std::memory_order_relaxed);
    const uint64_t tscWas = c.tsc.exchange(tsc, std::memory_order_relaxed);
    const int64_t was = c.at.exchange(now, std::memory_order_relaxed);
    float ran = -1, of = 0;
    if (same && was && now > was && tsc > tscWas && cycles >= cyclesWas) {
        const double span = Ms(now - was);
        of = static_cast<float>(span);
        ran = static_cast<float>((std::min)(span, span * static_cast<double>(cycles - cyclesWas) / static_cast<double>(tsc - tscWas)));
    }
    c.ranMs.store(ran, std::memory_order_relaxed);
    c.ofMs.store(of, std::memory_order_relaxed);
}
Ran RanOf(Who who) {
    return {g_clock[who].ranMs.load(std::memory_order_relaxed), g_clock[who].ofMs.load(std::memory_order_relaxed)};
}

// ---- The presenting thread's, and the ring to the writer ----

struct Presenter {
    uint32_t generation = 0;
    int64_t start = 0;
    uint32_t faults = 0;
    uint64_t readBytes = 0;
    Usual usual;
    // A long frame waits for the next one's stamps: how much the threads ran from then on is known only there.
    Record waiting;
    bool have = false;
};
Presenter g_p;

constexpr uint32_t kRing = 64;
Record g_ring[kRing];
std::atomic<uint32_t> g_put{0}, g_got{0};
std::atomic<uint64_t> g_frames{0}, g_lost{0};
std::atomic<int64_t> g_costTicks{0};
std::atomic<bool> g_running{false};

void Put(const Record& r) {
    const uint32_t put = g_put.load(std::memory_order_relaxed);
    if (put - g_got.load(std::memory_order_acquire) >= kRing) {
        g_lost.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    g_ring[put % kRing] = r;
    g_put.store(put + 1, std::memory_order_release);
}

// ---- The writer ----

constexpr int kLinesASecond = 8;

DWORD WINAPI Writer(void*) {
    const exiting::ThreadScope scope("long frames");
    SetThreadDescription(GetCurrentThread(), L"RubiconVR long frames");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
        Second second;
        uint64_t since = GetTickCount64(), unwritten = 0;
        int lines = 0;
        bool saidThreads = false;
        while (On() && !exiting::Leaving()) {
            Sleep(100);
            for (uint32_t got = g_got.load(std::memory_order_relaxed); got != g_put.load(std::memory_order_acquire); ++got) {
                const Record r = g_ring[got % kRing];
                g_got.store(got + 1, std::memory_order_release);
                second.Add(r);
                if (++lines <= kLinesASecond) Log("long: %s", FrameText(r, Ms(live::Ticks() - r.endTicks)).c_str());
                else ++unwritten;
            }
            const uint64_t now = GetTickCount64();
            if (now - since < 1000) continue;
            const uint64_t frames = g_frames.exchange(0, std::memory_order_relaxed), lost = g_lost.exchange(0, std::memory_order_relaxed);
            const int64_t cost = g_costTicks.exchange(0, std::memory_order_relaxed);
            if (second.n || lost)
                Log("long: %s", SecondText(second, static_cast<double>(now - since) / 1000.0, frames, g_limitMs.load(std::memory_order_relaxed),
                                           lost, unwritten, frames ? Ms(cost) * 1000.0 / static_cast<double>(frames) : 0.0)
                                    .c_str());
            if (!saidThreads && (saidThreads = second.n > 0))
                Log("long: the presenting thread is %u, the first list came from thread %u, the render thread is %u",
                    g_clock[kPresenter].thread.load(), g_clock[kFirst].thread.load(), g_clock[kRender].thread.load());
            second = Second{};
            since = now;
            unwritten = 0;
            lines = 0;
        }
        g_running.store(false, std::memory_order_release);
        // Switched on again just now, and nobody else took it over: go on.
        if (exiting::Leaving() || !On() || g_running.exchange(true, std::memory_order_acq_rel)) return 0;
    }
}

}  // namespace

void Configure(double limitMs) {
    if (g_limitMs.exchange(limitMs, std::memory_order_relaxed) == limitMs) return;
    if (limitMs <= 0) {
        g_on.store(false, std::memory_order_release);
        Log("long: OFF");
        return;
    }
    if (!On()) {
        for (auto& m : g_mark) m.store(0, std::memory_order_relaxed);
        g_generation.fetch_add(1, std::memory_order_acq_rel);
        g_on.store(true, std::memory_order_release);
    }
    Log("long: ON: a line for each game frame over %.1f ms (%d a second at most), and one for each second that had any: which "
        "part was late against its usual time, and what was counted meanwhile (pipelines made only if the word is there when "
        "the game makes its device)",
        limitMs, kLinesASecond);
    if (!g_running.exchange(true, std::memory_order_acq_rel)) {
        if (HANDLE t = CreateThread(nullptr, 0, Writer, nullptr, 0, nullptr)) {
            CloseHandle(t);
        } else {
            g_running.store(false, std::memory_order_release);
            g_on.store(false, std::memory_order_release);
            Log("long: no thread (error %lu): OFF", GetLastError());
        }
    }
}

void ShadersCounted() { g_shadersCounted.store(true, std::memory_order_release); }

namespace live {

int64_t Ticks() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

void Stamp(Mark mark, int64_t ticks) {
    int64_t none = 0;
    if (g_mark[mark].load(std::memory_order_relaxed) || !g_mark[mark].compare_exchange_strong(none, ticks, std::memory_order_relaxed)) return;
    if (mark == kFirstList) Clock(kFirst, ticks);
    else if (mark == kRenderList) Clock(kRender, ticks);
}

void FenceRead(bool reached) {
    Reads& r = reached ? g_held : g_gpu;
    const int64_t now = Ticks(), last = r.last.exchange(now, std::memory_order_relaxed);
    if (last && now > last && Ms(now - last) < kPollGapMs) r.sum.fetch_add(now - last, std::memory_order_relaxed);
}

void ShaderMade(int64_t ticks) {
    g_shaders.fetch_add(1, std::memory_order_relaxed);
    g_shaderTicks.fetch_add(ticks, std::memory_order_relaxed);
}

void FrameStart() {
    const int64_t now = Ticks();
    Presenter& p = g_p;
    const uint32_t generation = g_generation.load(std::memory_order_acquire);
    if (p.generation != generation) {
        p = Presenter{};
        p.generation = generation;
    }
    Clock(kPresenter, now);
    int64_t mark[kMarks];
    for (int m = 0; m < kMarks; ++m) mark[m] = g_mark[m].exchange(0, std::memory_order_relaxed);
    const int64_t held = g_held.sum.exchange(0, std::memory_order_relaxed), gpu = g_gpu.sum.exchange(0, std::memory_order_relaxed);
    const uint32_t shaders = g_shaders.exchange(0, std::memory_order_relaxed);
    const int64_t shaderTicks = g_shaderTicks.exchange(0, std::memory_order_relaxed);
    PROCESS_MEMORY_COUNTERS memory{};
    memory.cb = sizeof(memory);
    K32GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory));
    IO_COUNTERS io{};
    GetProcessIoCounters(GetCurrentProcess(), &io);

    if (p.start) {
        if (p.have) {
            // The first list's thread and the render thread: from their stamp in the long frame to the one in this frame,
            // unless the frame was already late at the first of the two.
            const auto after = [&](Who who, Mark own) {
                const Times& t = p.waiting.t;
                const int part = p.waiting.late.part;
                if (part >= 0 && t.at[own] >= 0 && t.at[part] <= t.at[own]) return;
                p.waiting.ran[who] = mark[own] ? RanOf(who) : Ran{};
            };
            after(kFirst, kFirstList);
            after(kRender, kRenderList);
            Put(p.waiting);
            p.have = false;
        }
        Times t;
        for (int m = 0; m < kEnd; ++m)
            if (mark[m] >= p.start) t.at[m] = Ms(mark[m] - p.start);
        t.at[kEnd] = Ms(now - p.start);
        g_frames.fetch_add(1, std::memory_order_relaxed);
        if (p.usual.Ready() && t.at[kEnd] > g_limitMs.load(std::memory_order_relaxed)) {
            Record r;
            r.t = t;
            r.usualMs = p.usual.At(kEnd);
            r.late = Judge(t, p.usual);
            r.ran[kPresenter] = RanOf(kPresenter);
            if (t.at[kFirstList] >= 0) r.ran[kFirst] = RanOf(kFirst);
            if (t.at[kRenderList] >= 0) r.ran[kRender] = RanOf(kRender);
            r.heldMs = Ms(held);
            r.gpuMs = Ms(gpu);
            r.shaders = shaders;
            r.shaderMs = Ms(shaderTicks);
            r.shadersCounted = g_shadersCounted.load(std::memory_order_relaxed);
            r.faults = static_cast<uint32_t>(memory.PageFaultCount) - p.faults;
            r.readMb = static_cast<double>(io.ReadTransferCount - p.readBytes) / 1048576.0;
            r.endTicks = now;
            p.waiting = r;
            p.have = true;
        }
        p.usual.Learn(t);
    }
    p.start = now;
    p.faults = static_cast<uint32_t>(memory.PageFaultCount);
    p.readBytes = io.ReadTransferCount;
    g_costTicks.fetch_add(Ticks() - now, std::memory_order_relaxed);
}

}  // namespace live
}  // namespace rv::longframe
