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
#include <bit>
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
// more away at 240 frames a second), and when the next one is overdue (WriteRest::OverdueMs). That was a flat 100 ms until run79
// (WriteRest, "Overdue"). Only where the timer for WriteRest's naps is missing does the overdue part count.
inline constexpr double kYieldFromMs = 1.0, kYieldToMs = 3.0;
inline bool MayYield(double sinceMs, double overdueMs) {
    if (sinceMs < 0) return true;
    return (sinceMs >= kYieldFromMs && sinceMs <= kYieldToMs) || sinceMs >= overdueMs;
}

// How long the spinning watcher may rest after a frame's game write (docs/FRAME-PACING.md, "Our spinning threads"). The game
// writes its cameras once a frame, all slots within some tenths of a millisecond, and the next frame's cannot come sooner than a
// frame can be made. How soon that is, is measured: the shortest gap of the last kGaps frames. The rest ends at half of it, so a
// frame twice as fast as every one of the last hundred would still be caught, and a timer that wakes late has as much to spare.
//   Runs 76 and 77 (20,025 frames, 5 minutes, a fight and the first mission): the shortest gap was 3.2 and 11.7 ms; no write
//   would have come inside a rest, nor within 1 ms after one.
// Nothing learned yet, or a gap over kLoadMs (a load: what follows may be another kind of scene): spin until kGaps frames are known.
// No write for kIdleMs (a menu, a load): a look each millisecond.
//
// Overdue (run79, 2026-12-22): 98 to 103 ms from one camera write to the next, about once a second. The watcher has the highest priority
// and spun until exactly 100 ms after a write before it gave its core away: a thread of the game's that is ready on that core, and that
// the next camera write needs, waited for it that long. Of the 210 gaps over 60 ms in its log 11 were 90 to 100.4 ms
// long and 159 were 100.5 to 103.9, in the briefing too, where native stereo held nothing. So the watcher naps, kNapMs at a time with a look between two:
// - after the rest, up to three quarters of the shortest frame: what its waking pushed aside can finish;
// - from the moment a write is overdue until it comes: 1.5 times the usual frame, kOverMostMs at most, also while nothing is learned.
// On real threads, one bound to the watcher's core in every 10th frame of 8 ms: 101 to 105 ms each time as it was, 16 to 20 now.
// A nap and not SwitchToThread: the core is free for a thread of any priority, also one bound to it, and the timer brings the watcher
// back after about a millisecond, not after a time slice of the other's (run39: whole frames from the game's camera). What the game
// writes in a nap is seen by the Present or the render thread's first list if they come first (Covers).
//
// Runs 80 and 81: not always. The game's own camera came through in 60 and 48 frames of 14 and 16 seconds, 2 in as many of run74, and
// the image jumped to its lens and back (73 and 19 changes of the eye's size, 1 to 3 in every run before): a nap ends some tenths of a
// millisecond after the write it let happen. On processors no thread of the game's is tied to (OwnCores.h) nobody waits for the
// watcher, so there it does not nap in play, nor in a hitch: only when no write came for kOwnMs (a menu, a load). Until 2026-12-23 it napped
// there from three usual frames on, 42 ms at 72 a second: all three frames of the game's own camera in runs 82 to 85 ended gaps
// of 44, 55 to 108 and 59 ms, with the watcher in such a nap (docs/CAMERA-GUARD.md, "Run 87").
class WriteRest {
public:
    static constexpr double kNapMs = 0.5, kNapShare = 0.75;
    static constexpr double kOverShare = 1.5, kOverLeastMs = 6.0, kOverMostMs = 30.0;
    static constexpr double kOwnMs = 250.0;  // on processors of its own
    static constexpr int kKnown = 8;  // so many frames make a usual one
    static constexpr int kGaps = 120;
    static constexpr double kShare = 0.5, kFromMs = 1.0, kMostMs = 8.0, kLeastMs = 1.0, kLoadMs = 200.0, kIdleMs = 1000.0;

    void OnGameWrite(double nowMs) {
        if (lastMs_ >= 0) {
            const double gap = nowMs - lastMs_;
            if (gap < 1.0) return;  // the same frame
            if (gap > kLoadMs) {
                n_ = 0;
                usual_ = 0;
            } else {
                gap_[n_++ % kGaps] = gap;
                if (n_ >= 2 * kGaps) n_ -= kGaps;  // (stays "full", never overflows)
            }
        }
        lastMs_ = nowMs;
        untilMs_ = 0;
        if (const int known = (std::min)(n_, kGaps); known >= kKnown) {
            double sorted[kGaps];
            std::copy(gap_, gap_ + known, sorted);
            std::nth_element(sorted, sorted + known / 2, sorted + known);
            usual_ = sorted[known / 2];
        }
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
    // How long to nap where it would spin (0: spin on). `afterRest`: also in the part after the rest.
    double NapMs(double nowMs, bool afterRest) const {
        if (lastMs_ < 0) return kNapMs;  // no write seen yet
        const double since = nowMs - lastMs_;
        if (since >= OverdueMs()) return kNapMs;
        return afterRest && !own_ && untilMs_ > 0 && since >= untilMs_ - 0.5 && since + kNapMs <= shortest_ * kNapShare ? kNapMs : 0;
    }
    // A write later than this after the one before is overdue.
    double OverdueMs() const {
        if (own_) return kOwnMs;
        return usual_ > 0 ? (std::clamp)(usual_ * kOverShare, kOverLeastMs, kOverMostMs) : kOverMostMs;
    }
    // Whether the watcher spins where no thread of the game's is tied to (OwnCores.h).
    void OnOwnCores(bool own) { own_ = own; }
    double UsualMs() const { return usual_; }          // the middle one of the frames known; 0: too few
    double UntilMs() const { return untilMs_; }        // after a frame's write; 0: it does not rest
    double ShortestMs() const { return n_ < kGaps ? 0 : shortest_; }

private:
    double gap_[kGaps] = {};
    int n_ = 0;
    double lastMs_ = -1, untilMs_ = 0, shortest_ = 0, usual_ = 0;
    bool own_ = false;
};

// Whether a visit at `source` (its timing bit) writes the cameras: its own word, or it stands in for the napping watcher.
inline bool Covers(uint32_t timing, uint32_t source, uint32_t thread, bool napping) {
    return (timing & source) || (napping && (timing & thread));
}

// What the watcher did with its core between two camera writes of the game's: the line for a long gap (run79 could not say), and how
// often an overdue write came right after the core was given away. Times in ms, any clock.
class CoreBook {
public:
    static constexpr double kSlowMs = 50.0, kSoonMs = 2.0;
    struct Slow {
        double gapMs = 0, usualMs = 0, overdueMs = 0;
        double restMs = 0;      // the rest and naps before it was overdue, together
        double firstNapMs = -1; // after the write before: the first nap of the overdue part (-1: none)
        double backMs = -1;     // how long the watcher had been back on its core when it saw the write (-1: it never left it)
        double longestMs = 0;   // the longest time away
        uint32_t naps = 0, core = 0, cores = 0;
    };
    // The watcher was away from its core (a rest, a nap).
    void Away(double fromMs, double toMs, bool overdue, uint32_t core) {
        core_ = core;
        back_ = toMs;
        if (fromMs < last_) return;  // a visit saw the write in this very nap: it belongs to the gap that is over
        const double ms = toMs - fromMs;
        now_.longestMs = (std::max)(now_.longestMs, ms);
        seen_ |= 1ull << (core & 63);
        if (!overdue) {
            now_.restMs += ms;
            return;
        }
        if (!now_.naps++ && last_ >= 0) now_.firstNapMs = fromMs - last_;
    }
    static constexpr uint32_t kSameCore = ~0u;  // seen by a visit: the watcher is where it was last
    // A camera write of the game's was seen. True: a long gap, `out` says what was going on.
    bool OnGameWrite(double nowMs, double usualMs, double overdueMs, uint32_t core, Slow* out) {
        const double gap = last_ >= 0 ? nowMs - last_ : 0;
        if (last_ >= 0 && gap < 1.0) return false;  // the same frame
        const bool slow = gap >= kSlowMs;
        if (last_ >= 0 && now_.naps) {
            ++overdue_;
            if (gap - now_.firstNapMs <= kSoonMs) ++soon_;
        }
        if (slow) {
            if (core == kSameCore) core = core_;
            seen_ |= 1ull << (core & 63);
            *out = now_;
            out->gapMs = gap;
            out->usualMs = usualMs;
            out->overdueMs = overdueMs;
            out->backMs = back_ >= last_ ? nowMs - back_ : -1;
            out->core = core;
            out->cores = static_cast<uint32_t>(std::popcount(seen_));
        }
        last_ = nowMs;
        now_ = Slow{};
        seen_ = 0;
        return slow;
    }
    // Since the last call: overdue writes, and those within kSoonMs of the core being given away.
    void Take(uint32_t* overdue, uint32_t* soon) {
        *overdue = overdue_;
        *soon = soon_;
        overdue_ = soon_ = 0;
    }

private:
    Slow now_;
    double last_ = -1, back_ = -1;
    uint64_t seen_ = 0;
    uint32_t overdue_ = 0, soon_ = 0, core_ = 0;
};

inline std::string SlowText(const CoreBook::Slow& s) {
    char t[640], nap[200], back[80];
    if (s.naps)
        std::snprintf(nap, sizeof(nap), "then gave its core away %u times until the write came, %.1f ms after the first of them", s.naps,
                      s.gapMs - s.firstNapMs);
    else
        std::snprintf(nap, sizeof(nap), "and SPUN ON until the write came");
    if (s.backMs >= 0) std::snprintf(back, sizeof(back), "last back on it %.1f ms before the write", s.backMs);
    else std::snprintf(back, sizeof(back), "it never left it");
    std::snprintf(t, sizeof(t),
                  "%.1f ms from one camera write of the game's to the next (usually %.1f): our watcher rested for %.1f ms, spun until a write was "
                  "overdue (%.1f), %s; %s, the longest time away %.1f ms; on core %u (%u core%s since the write before)",
                  s.gapMs, s.usualMs, s.restMs, s.overdueMs, nap, back, s.longestMs, s.core, s.cores, s.cores == 1 ? "" : "s");
    return t;
}

}  // namespace rv::camwrite
