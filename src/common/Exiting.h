#pragma once

// The mod's own exit (docs/EXIT.md): what the rest of the mod asks before it writes, waits or goes round its
// loop again. The game crashed as it closed (2026-12-21 and 22). Eight dumps show the same stack: our OpenXR
// session was still alive at ExitProcess, and the headset runtime's DLL destroyed it itself, too late. Others show
// the game's own heap damaged during its teardown; a late camera write of ours could do that (not proven). So the
// mod now stops first:
//
//   Running  everything as always.
//   Closing  WM_CLOSE, or the game's window destroyed: nothing of the game's is written any more, its frames are
//            neither held nor replayed. The headset's session goes on (the picture stands). Taken back when the
//            game goes on presenting (it refused the close) or presents in a new window.
//   Leaving  ExitProcess, or the window gone for 2 s without a frame: final. Every thread of ours leaves its
//            loop; the XR thread ends its session first (xr/XrExit.h). platform/CleanExit.cpp waits, bounded.
//
// Pure (atomics only, no Windows code): exiting_selftest.

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace rv::exiting {

enum class Phase : int { Running, Closing, Leaving };

inline const char* PhaseName(Phase p) {
    switch (p) {
        case Phase::Running: return "running";
        case Phase::Closing: return "closing";
        case Phase::Leaving: return "leaving";
    }
    return "?";
}

// ---- What was seen, and what it means ------------------------------------------------------------------

struct Rules {
    // After WM_CLOSE: still presenting this long after it, the game refused to close. Long on purpose: a game that
    // fades out or saves first presents for a while too, and writing again in its teardown is the worse mistake.
    uint64_t refusedMs = 10000;
    uint64_t freshMs = 200;     // ... a frame this recent is "still presenting"
    uint64_t goneMs = 2000;     // the window gone, and no frame for this long: the game is leaving
};

struct Seen {  // GetTickCount64 values; 0: not seen
    uint64_t closeAt = 0;
    uint64_t goneAt = 0;
    uint64_t presentAt = 0;
    bool exitCalled = false;
};

inline Phase Decide(const Seen& s, uint64_t now, const Rules& r = {}) {
    if (s.exitCalled) return Phase::Leaving;
    if (s.goneAt) {
        if (s.presentAt > s.goneAt) return Phase::Running;  // it presents in another window
        return now - s.goneAt >= r.goneMs ? Phase::Leaving : Phase::Closing;
    }
    if (s.closeAt) {
        const bool presents = s.presentAt > s.closeAt && now - s.presentAt <= r.freshMs;
        return presents && now - s.closeAt >= r.refusedMs ? Phase::Running : Phase::Closing;
    }
    return Phase::Running;
}

// ---- The process's state (any thread) --------------------------------------------------------------------

inline std::atomic<int> g_phase{static_cast<int>(Phase::Running)};
inline std::atomic<uint64_t> g_closeAt{0}, g_goneAt{0}, g_presentAt{0};

inline Phase Now() { return static_cast<Phase>(g_phase.load(std::memory_order_acquire)); }
// Nothing of the game's is written, held or replayed.
inline bool Quiet() { return g_phase.load(std::memory_order_acquire) != static_cast<int>(Phase::Running); }
// Every thread of ours leaves its loop.
inline bool Leaving() { return g_phase.load(std::memory_order_acquire) == static_cast<int>(Phase::Leaving); }

// Any phase to `next`, but never out of Leaving.
inline void MoveTo(Phase next) {
    int now = g_phase.load(std::memory_order_acquire);
    while (now != static_cast<int>(Phase::Leaving) && now != static_cast<int>(next) &&
           !g_phase.compare_exchange_weak(now, static_cast<int>(next), std::memory_order_acq_rel)) {
    }
}

inline void OnPresent(uint64_t now) { g_presentAt.store(now, std::memory_order_relaxed); }
inline void OnClose(uint64_t now) {
    g_closeAt.store(now, std::memory_order_relaxed);
    MoveTo(Phase::Closing);
}
inline void OnWindowGone(uint64_t now) {
    g_goneAt.store(now, std::memory_order_relaxed);
    MoveTo(Phase::Closing);
}
inline void OnExitCalled() { MoveTo(Phase::Leaving); }

// Every 50 ms, from one thread: the phase as time passes (a refused close; a window gone for good).
inline Phase Tick(uint64_t now, const Rules& r = {}) {
    Seen s;
    s.closeAt = g_closeAt.load(std::memory_order_relaxed);
    s.goneAt = g_goneAt.load(std::memory_order_relaxed);
    s.presentAt = g_presentAt.load(std::memory_order_relaxed);
    s.exitCalled = Leaving();
    if (!s.closeAt && !s.goneAt && !s.exitCalled) return Phase::Running;
    const Phase next = Decide(s, now, r);
    if (next == Phase::Running) {
        // Forgotten, or a pause in the frames later would read as closing again. Only what was looked at: a
        // close that came meanwhile stays.
        g_closeAt.compare_exchange_strong(s.closeAt, 0);
        g_goneAt.compare_exchange_strong(s.goneAt, 0);
        if (g_closeAt.load() || g_goneAt.load()) return Now();
    }
    MoveTo(next);
    return Now();
}

// ---- The mod's threads -------------------------------------------------------------------------------------

// The XR thread is waited for longest: a session left alive is what crashed in the headset's runtime.
enum class Kind : int { Worker, Headset };

inline constexpr int kMostThreads = 48;
struct Slot {
    std::atomic<const char*> name{nullptr};
    std::atomic<int> kind{0};
};
inline Slot g_slots[kMostThreads];

// At the top of every thread of ours: named here while it runs. `name` is a literal.
class ThreadScope {
public:
    explicit ThreadScope(const char* name, Kind kind = Kind::Worker) {
        for (Slot& s : g_slots) {
            const char* none = nullptr;
            // The kind first would be another thread's until the slot is ours; a reader between the two sees a
            // Worker of an earlier thread at worst, for a few instructions at the thread's start.
            if (s.name.compare_exchange_strong(none, name, std::memory_order_acq_rel)) {
                s.kind.store(static_cast<int>(kind), std::memory_order_release);
                slot_ = &s;
                return;
            }
        }
    }
    ~ThreadScope() {
        if (!slot_) return;
        slot_->kind.store(0, std::memory_order_relaxed);
        slot_->name.store(nullptr, std::memory_order_release);
    }
    ThreadScope(const ThreadScope&) = delete;
    ThreadScope& operator=(const ThreadScope&) = delete;

private:
    Slot* slot_ = nullptr;  // null: the table was full, the thread is not waited for
};

struct Alive {
    int headset = 0;
    int workers = 0;
};
inline Alive Count() {
    Alive a;
    for (const Slot& s : g_slots) {
        if (!s.name.load(std::memory_order_acquire)) continue;
        ++(s.kind.load(std::memory_order_acquire) == static_cast<int>(Kind::Headset) ? a.headset : a.workers);
    }
    return a;
}

// The running threads' names into `out` ("xr, native worker"), cut to fit. No allocation.
inline void Names(char* out, size_t size) {
    if (!size) return;
    size_t used = 0;
    for (const Slot& s : g_slots) {
        const char* n = s.name.load(std::memory_order_acquire);
        if (!n) continue;
        if (used && used + 2 < size) {
            out[used++] = ',';
            out[used++] = ' ';
        }
        while (*n && used + 1 < size) out[used++] = *n++;
    }
    out[used] = '\0';
}

// ---- The wait at the end ----------------------------------------------------------------------------------

struct WaitLimits {
    uint64_t headsetMs = 3000;
    uint64_t workersMs = 700;
};
enum class Wait : int {
    Keep,       // wait on
    Go,         // let the game's own exit go on
    Terminate,  // the headset's session is still alive: going on would crash in its runtime. End the process here
};
// `waited`: since ExitProcess was called. Never longer than the headset's limit.
inline Wait Next(uint64_t waited, const Alive& a, const WaitLimits& l = {}) {
    if (a.headset) return waited >= l.headsetMs ? Wait::Terminate : Wait::Keep;
    if (a.workers) return waited >= l.workersMs ? Wait::Go : Wait::Keep;
    return Wait::Go;
}

}  // namespace rv::exiting
