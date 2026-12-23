#pragma once

// M2 step P2: when the game writes its camera, when ours lands, and whether ours is what the frame
// used (docs/NATIVE-STEREO-RESEARCH.md section 6). A "frame" runs from one Present to the next; every
// time is in ms after that frame's Present. Pure: cam_timing_selftest.
//
// Markers (all from our hooks in the system's DLLs and our own thread; nothing in the exe):
// - game write: our watcher sees the camera matrix change to a value that is not ours;
// - our write: we wrote it (from the thread, Present, or an ExecuteCommandLists of the game thread
//   or of GXRenderThread);
// - main: the game thread's first ExecuteCommandLists on the present queue in the frame;
// - gx: GXRenderThread's first ExecuteCommandLists in the frame, the "too late" marker: if the camera
//   does not hold our value there, the frame was not drawn from ours (a miss: flicker).

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

namespace rv::camwrite {

struct FrameTimes {
    double gameWriteFirst = -1, gameWriteLast = -1;
    uint32_t gameWrites = 0;
    double ourWriteFirst = -1, ourWriteLast = -1;
    uint32_t ourWrites = 0;
    double main = -1, gx = -1;
    int heldAtMain = -1;  // -1 not checked, 0 the game's value, 1 ours
    int heldAtGx = -1;
};

enum class FrameClass {
    kNotChecked,   // no GX start seen (or nothing to compare: the write was off)
    kInTime,       // ours was there when the render thread began
    kOverwritten,  // we wrote, then the game wrote again before the render thread began
    kLate,         // our write came after the render thread began
    kNoWrite,      // the game's value was there and we had not written this frame
};

inline const char* ClassName(FrameClass c) {
    switch (c) {
        case FrameClass::kNotChecked: return "not checked";
        case FrameClass::kInTime: return "in time";
        case FrameClass::kOverwritten: return "overwritten";
        case FrameClass::kLate: return "late";
        case FrameClass::kNoWrite: return "no write";
    }
    return "?";
}

inline FrameClass Classify(const FrameTimes& f) {
    if (f.gx < 0 || f.heldAtGx < 0) return FrameClass::kNotChecked;
    if (f.heldAtGx == 1) return FrameClass::kInTime;
    if (f.ourWrites == 0) return FrameClass::kNoWrite;
    if (f.ourWriteFirst > f.gx) return FrameClass::kLate;
    if (f.gameWriteLast >= f.ourWriteLast) return FrameClass::kOverwritten;
    return FrameClass::kLate;  // ours went in before gx yet was gone: the game wrote it unseen
}

inline bool IsMiss(FrameClass c) {
    return c == FrameClass::kOverwritten || c == FrameClass::kLate || c == FrameClass::kNoWrite;
}

// A running min/mean/max.
struct Spread {
    uint64_t n = 0;
    double sum = 0, lo = 0, hi = 0;
    void Add(double v) {
        if (v < 0) return;
        lo = n ? std::min(lo, v) : v;
        hi = n ? std::max(hi, v) : v;
        sum += v;
        ++n;
    }
    double Mean() const { return n ? sum / static_cast<double>(n) : 0; }
};

// One summary period (a second).
struct TimingStats {
    uint64_t frames = 0;
    uint64_t byClass[5] = {};
    uint64_t heldMainOurs = 0, heldMainChecked = 0;
    uint64_t gameWrites = 0, ourWrites = 0;
    uint64_t framesWithGameWrite = 0;
    Spread gameWrite;    // ms after Present: the frame's first game write
    Spread ourDelayUs;   // µs from seeing the game's write to ours landing (the watcher's)
    Spread main, gx;     // ms after Present

    void AddFrame(const FrameTimes& f) {
        ++frames;
        ++byClass[static_cast<int>(Classify(f))];
        if (f.heldAtMain >= 0) {
            ++heldMainChecked;
            if (f.heldAtMain == 1) ++heldMainOurs;
        }
        gameWrites += f.gameWrites;
        ourWrites += f.ourWrites;
        if (f.gameWrites) ++framesWithGameWrite;
        gameWrite.Add(f.gameWriteFirst);
        main.Add(f.main);
        gx.Add(f.gx);
    }

    uint64_t Checked() const { return frames - byClass[static_cast<int>(FrameClass::kNotChecked)]; }
    uint64_t Misses() const {
        return byClass[static_cast<int>(FrameClass::kOverwritten)] + byClass[static_cast<int>(FrameClass::kLate)] +
               byClass[static_cast<int>(FrameClass::kNoWrite)];
    }
    double InTimePercent() const {
        const uint64_t c = Checked();
        return c ? 100.0 * static_cast<double>(byClass[static_cast<int>(FrameClass::kInTime)]) / static_cast<double>(c)
                 : 0.0;
    }
};

// The per-second line (after "cam: "), e.g. "1.0 s, 120 frames: game writes at +3.10 ms after Present
// (2.90..3.40) in 120 frames, ours 0.004 ms after it (max 0.020); main +3.50 ms, render thread +4.20
// ms; in time 118/120 (98.3%): overwritten 2, late 0, no write 0; at main ours 120/120".
inline std::string SummaryText(const TimingStats& s, double seconds) {
    char t[640];
    const uint64_t checked = s.Checked();
    std::snprintf(t, sizeof(t),
                  "%.1f s, %llu frames: game writes at +%.2f ms after Present (%.2f..%.2f) in %llu frames (%llu "
                  "writes), ours %.3f ms after it (max %.3f, %llu writes); main +%.2f ms (%llu), render thread +%.2f "
                  "ms (%llu); in time %llu/%llu (%.1f%%): overwritten %llu, late %llu, no write %llu; at main ours "
                  "%llu/%llu",
                  seconds, static_cast<unsigned long long>(s.frames), s.gameWrite.Mean(), s.gameWrite.lo,
                  s.gameWrite.hi, static_cast<unsigned long long>(s.framesWithGameWrite),
                  static_cast<unsigned long long>(s.gameWrites), s.ourDelayUs.Mean() / 1000.0,
                  s.ourDelayUs.hi / 1000.0, static_cast<unsigned long long>(s.ourWrites), s.main.Mean(),
                  static_cast<unsigned long long>(s.main.n), s.gx.Mean(), static_cast<unsigned long long>(s.gx.n),
                  static_cast<unsigned long long>(s.byClass[static_cast<int>(FrameClass::kInTime)]),
                  static_cast<unsigned long long>(checked), s.InTimePercent(),
                  static_cast<unsigned long long>(s.byClass[static_cast<int>(FrameClass::kOverwritten)]),
                  static_cast<unsigned long long>(s.byClass[static_cast<int>(FrameClass::kLate)]),
                  static_cast<unsigned long long>(s.byClass[static_cast<int>(FrameClass::kNoWrite)]),
                  static_cast<unsigned long long>(s.heldMainOurs), static_cast<unsigned long long>(s.heldMainChecked));
    return t;
}

// One frame in detail (the first frames after the write turns on): "+3.10 game(2) +3.11 ours(2) main
// +3.50 ours gx +4.20 ours -> in time".
inline std::string FrameText(const FrameTimes& f) {
    auto held = [](int h) { return h < 0 ? "-" : (h ? "ours" : "GAME'S"); };
    char t[256];
    std::snprintf(t, sizeof(t), "game +%.3f..+%.3f (%u), ours +%.3f..+%.3f (%u), main +%.3f %s, gx +%.3f %s -> %s",
                  f.gameWriteFirst, f.gameWriteLast, f.gameWrites, f.ourWriteFirst, f.ourWriteLast, f.ourWrites, f.main,
                  held(f.heldAtMain), f.gx, held(f.heldAtGx), ClassName(Classify(f)));
    return t;
}

// The watcher's window mode: after the game's write, sleep until `window` ms before the next one is
// due, then spin. The period is learned from the gaps between writes (several writes within 1 ms are
// one frame's: cam1 then its copies).
struct WritePacer {
    double lastMs = -1;   // the last game write (any clock in ms)
    double periodMs = 0;  // learned; 0 until two frames were seen

    void OnGameWrite(double nowMs) {
        if (lastMs >= 0) {
            const double gap = nowMs - lastMs;
            if (gap < 1.0) return;  // the same frame
            if (gap <= 100.0) periodMs = periodMs > 0 ? periodMs * 0.9 + gap * 0.1 : gap;
        }
        lastMs = nowMs;
    }

    // How long to sleep before polling again (ms; 0: poll now). The watcher spins within `windowMs` of
    // each expected write (the last one plus whole periods: a frame without a write does not leave it
    // spinning), and sleeps between. Window 0, or nothing learned yet: always poll.
    double SleepMs(double nowMs, double windowMs) const {
        if (windowMs <= 0 || periodMs <= 0 || lastMs < 0 || windowMs * 2 >= periodMs) return 0;
        const double since = nowMs - lastMs;
        if (since < 0) return 0;
        const double phase = since - periodMs * static_cast<double>(static_cast<long long>(since / periodMs));
        if (phase >= periodMs - windowMs || (phase <= windowMs && since >= periodMs - windowMs)) return 0;
        return periodMs - windowMs - phase;
    }
};

// Whether the spinning watcher may hand its core to another thread now (SwitchToThread: when another thread is
// ready there, a whole time slice goes, and a game write in it stays the game's camera for that long). `sinceMs`:
// since this frame's first game write was seen (negative: none seen yet). Yes: 1 to 3 ms after it (the frame's
// cameras are written, each slot within some tenths of a millisecond of the first; the next frame's are 4 ms or
// more away at 240 frames a second), and when the game has written none for 100 ms (menus, loading: nothing to
// lose).
inline constexpr double kYieldFromMs = 1.0, kYieldToMs = 3.0, kYieldIdleMs = 100.0;
inline bool MayYield(double sinceMs) {
    if (sinceMs < 0) return true;
    return (sinceMs >= kYieldFromMs && sinceMs <= kYieldToMs) || sinceMs >= kYieldIdleMs;
}

// How long the spinning watcher may rest after a frame's game write (docs/FRAME-PACING.md, "Our spinning threads"). The game
// writes its cameras once a frame, all slots within some tenths of a millisecond, and the next frame's cannot come sooner than a
// frame can be made. How soon that is, is measured: the shortest gap of the last kGaps frames. The rest ends at half of it, so a
// frame twice as fast as every one of the last hundred would still be caught, and a timer that wakes late has as much to spare.
//   Runs 76 and 77 (20,025 frames, 5 minutes, a fight and the first mission): the shortest gap was 3.2 and 11.7 ms; no write
//   would have come inside a rest, nor within 1 ms after one.
// Nothing learned yet, or a gap over kLoadMs (a load: what follows may be another kind of scene): spin until kGaps frames are known.
// No write for kIdleMs (a menu, a load): a look each millisecond.
class WriteRest {
public:
    static constexpr int kGaps = 120;
    static constexpr double kShare = 0.5, kFromMs = 1.0, kMostMs = 8.0, kLeastMs = 1.0, kLoadMs = 200.0, kIdleMs = 1000.0;

    void OnGameWrite(double nowMs) {
        if (lastMs_ >= 0) {
            const double gap = nowMs - lastMs_;
            if (gap < 1.0) return;  // the same frame
            if (gap > kLoadMs) {
                n_ = 0;
            } else {
                gap_[n_++ % kGaps] = gap;
                if (n_ >= 2 * kGaps) n_ -= kGaps;  // (stays "full", never overflows)
            }
        }
        lastMs_ = nowMs;
        untilMs_ = 0;
        if (n_ < kGaps) return;
        shortest_ = *std::min_element(gap_, gap_ + kGaps);
        const double until = std::min(shortest_ * kShare, kMostMs);
        if (until - kFromMs >= kLeastMs) untilMs_ = until;
    }
    // How long to sleep now (0: look again at once).
    double SleepMs(double nowMs) const {
        if (lastMs_ < 0) return 0;
        const double since = nowMs - lastMs_;
        if (since >= kIdleMs) return 1.0;
        return since >= kFromMs && since < untilMs_ - 0.5 ? untilMs_ - since : 0;
    }
    double UntilMs() const { return untilMs_; }        // after a frame's write; 0: it does not rest
    double ShortestMs() const { return n_ < kGaps ? 0 : shortest_; }

private:
    double gap_[kGaps] = {};
    int n_ = 0;
    double lastMs_ = -1, untilMs_ = 0, shortest_ = 0;
};

}  // namespace rv::camwrite
