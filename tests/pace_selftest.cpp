// Frame pacing's scheduling maths (src/pace/PaceMath.h): the switch file, the headset's grid, the frame
// time, the hold, the watchdog, the phase lock under jitter, the proof counts and the pose's display time.
// Run:
//   build\bin\pace_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>

#include "pace/PaceMath.h"

using namespace rv::pace;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

constexpr int64_t kT72 = 13888889;  // 72 Hz

// A small deterministic noise source in [-1, 1).
struct Noise {
    uint32_t s = 12345;
    double Next() {
        s = s * 1664525u + 1013904223u;
        return static_cast<double>(s >> 8) / 8388608.0 - 1.0;
    }
};

Grid GridAt(int64_t anchor, int64_t period, int64_t last) {
    Grid g;
    g.anchorNs = anchor;
    g.periodNs = period;
    g.lastNs = last;
    g.showing = 1;
    return g;
}

// A whole run: a headset picking every period (with `pickJitterNs` of noise on each wake) and a game whose
// frame takes `cpuNs` from its release to its Present and `gpuNs` more until its images are done (with
// `frameJitterNs` of noise). Returns what the headset frames got.
struct RunResult {
    ShowStats show;
    uint64_t gameFrames = 0, held = 0;
    int64_t heldMax = 0;
    double hz = 0;
};
RunResult Run(int64_t period, int64_t cpuNs, int64_t gpuNs, int64_t pickJitterNs, int64_t frameJitterNs,
              const Settings& settings, int headsetFrames, int warmup, int64_t stallAtFrame = -1) {
    Noise noise;
    PhaseLock lock;
    FrameTime frame;
    RunResult out;
    Grid grid;
    // The game: released at `release`, presents `cpuNs` later, its images done `gpuNs` after that.
    int64_t release = 1000 * kMs;
    bool haveRelease = false;
    std::deque<int64_t> pending;  // presented frames not yet seen done by a pick
    int64_t lastDone = 0;
    uint64_t doneCount = 0, shownCount = 0;
    int64_t firstCounted = 0, lastCounted = 0;
    uint64_t framesAtWarmup = 0;
    for (int k = 0; k < headsetFrames; ++k) {
        int64_t pick = 1000 * kMs + 3 * kMs + k * period + static_cast<int64_t>(noise.Next() * static_cast<double>(pickJitterNs));
        if (stallAtFrame >= 0 && k >= stallAtFrame) pick += 400 * kMs;  // the XR thread stalls for 400 ms
        // The game runs until this pick.
        for (;;) {
            const int64_t jitter = static_cast<int64_t>(noise.Next() * static_cast<double>(frameJitterNs));
            const int64_t present = release + cpuNs + jitter;
            if (present > pick) break;  // this Present comes after the pick: the next headset frame's
            const int64_t done = present + gpuNs;
            pending.push_back(done);
            if (haveRelease) frame.Add(done - release);
            ++out.gameFrames;
            HoldIn in;
            in.on = settings.on;
            in.grid = grid;
            in.nowNs = present;
            in.prevReleaseNs = haveRelease ? release : 0;
            in.frameNs = frame.Ready() ? frame.MeanNs() : 0;
            in.leadNs = LeadNs(settings, frame.DevNs());
            const Hold h = PlanHold(in);
            if (h.holdNs > out.heldMax) out.heldMax = h.holdNs;
            if (k >= warmup && h.holdNs > 0) ++out.held;
            release = h.releaseNs;
            haveRelease = true;
        }
        while (!pending.empty() && pending.front() <= pick) {
            lastDone = pending.front();
            pending.pop_front();
            ++doneCount;
        }
        lock.Update(pick, period);
        grid = lock.Get(true);
        const bool fresh = doneCount > shownCount;
        if (k == warmup) {
            out.show = {};
            framesAtWarmup = out.gameFrames;
            firstCounted = pick;
        }
        if (k >= warmup) {
            out.show.Frame(fresh);
            if (fresh) out.show.Margin(pick - lastDone);
            lastCounted = pick;
        }
        if (fresh) shownCount = doneCount;
    }
    out.gameFrames -= framesAtWarmup;
    if (lastCounted > firstCounted)
        out.hz = static_cast<double>(out.gameFrames) * 1e9 / static_cast<double>(lastCounted - firstCounted);
    return out;
}
}  // namespace

int main() {
    // ---- The switch file ----
    {
        Settings d = Parse(false, "");
        Check(d.on && d.leadNs == -1 && !d.log && d.ahead, "no file: on, the lead measured, no per-second line, pose ahead");
        Check(Parse(true, "").on, "an empty file: on");
        Check(!Parse(true, "off").on, "off");
        Check(Parse(true, "off\non").on, "the last on/off word counts");
        Settings s = Parse(true, "on\nlead 1.5\nlog\n");
        Check(s.on && s.leadNs == 1500000 && s.log, "on, lead 1.5, log");
        Check(Parse(true, "lead 2 # lead 9").leadNs == 2 * kMs, "a comment is not read");
        Check(Parse(true, "LEAD=0").leadNs == 0, "lead 0 is allowed (case and = ignored)");
        Check(Parse(true, "lead 50").leadNs == -1, "a lead over 10 ms is refused (measured)");
        Check(Parse(true, "lead -1").leadNs == -1 && Parse(true, "lead x").leadNs == -1, "a bad lead is refused");
        Check(Parse(true, "lead 2\nlead auto").leadNs == -1, "lead auto");
        Check(Parse(true, "lead").on, "a lone lead word changes nothing");
        Check(!Parse(true, "ahead off").ahead && Parse(true, "ahead off").on, "ahead off leaves the pacing on");
        Check(Parse(true, "log\noff").log && !Parse(true, "log\noff").on, "log, then off: the line every second, the pacing off");
    }

    // ---- Grid helpers ----
    Check(FloorDiv(-1, 10) == -1 && FloorDiv(-10, 10) == -1 && FloorDiv(9, 10) == 0, "floor division");
    Check(NearestGrid(100, 10, 124) == 120 && NearestGrid(100, 10, 126) == 130 && NearestGrid(100, 10, 74) == 70,
          "the nearest grid point, both sides of the anchor");
    Check(FirstGridAtOrAfter(100, 10, 120) == 120 && FirstGridAtOrAfter(100, 10, 121) == 130 &&
              FirstGridAtOrAfter(100, 10, 79) == 80,
          "the first grid point at or after a time");
    Check(!PeriodValid(0) && !PeriodValid(1 * kMs) && PeriodValid(kT72) && PeriodValid(8333333) && !PeriodValid(200 * kMs),
          "a period of 10..500 Hz");

    // ---- The phase lock ----
    {
        PhaseLock lock;
        Check(!lock.Get(true).periodNs, "no grid before the first pick");
        lock.Update(1000, kT72);
        Grid g = lock.Get(true);
        Check(g.anchorNs == 1000 && g.periodNs == kT72 && g.showing == 1, "the first pick starts the grid");
        const int64_t err = lock.Update(1000 + kT72 + 800 * kUs, kT72);
        g = lock.Get(true);
        Check(err == 800 * kUs && g.anchorNs == 1000 + kT72 + 100 * kUs, "a pick 0.8 ms late moves the grid 0.1 ms");
        Check(g.lastNs == 1000 + kT72 + 800 * kUs, "the newest pick itself is kept (the watchdog's)");
        // One missed headset frame: the grid keeps its phase.
        lock.Update(g.anchorNs + 2 * kT72, kT72);
        Check(lock.Get(true).anchorNs == g.anchorNs + 2 * kT72 && lock.Restarts() == 1, "a missed frame keeps the phase");
        // A long stall: it starts again.
        const int64_t late = lock.Get(true).anchorNs + 9 * kT72 + 5 * kMs;
        lock.Update(late, kT72);
        Check(lock.Get(true).anchorNs == late && lock.Restarts() == 2, "after a stall the grid starts again");
        lock.Update(late + 11111111, 11111111);
        Check(lock.Get(true).periodNs == 11111111 && lock.Restarts() == 3, "72 -> 90 Hz starts the grid again");
        lock.Update(late + 11111111 + 1, 0);
        Check(!lock.Get(true).periodNs, "no period: no grid");
        Check(lock.Get(false).showing == 0, "not showing is said");
    }
    {
        // Under +-0.5 ms of wake jitter the grid stays within 0.25 ms of the true phase.
        PhaseLock lock;
        Noise noise;
        int64_t worst = 0;
        for (int k = 0; k < 2000; ++k) {
            const int64_t truth = 5 * kMs + k * kT72;
            lock.Update(truth + static_cast<int64_t>(noise.Next() * 500.0 * kUs), kT72);
            if (k > 50) {
                const int64_t off = std::llabs(lock.Get(true).anchorNs - truth);
                if (off > worst) worst = off;
            }
        }
        std::printf("      the grid's worst distance from the true phase: %.3f ms\n", static_cast<double>(worst) / 1e6);
        Check(worst < 300 * kUs && lock.Restarts() == 1, "0.5 ms of wake jitter: the grid within 0.3 ms, never restarted");
    }

    // ---- The frame time and the lead ----
    {
        FrameTime f;
        Check(!f.Ready(), "no frame time before it is measured");
        for (int i = 0; i < kMeasureFrames; ++i) f.Add(7 * kMs);
        Check(f.Ready() && f.MeanNs() == 7 * kMs && f.DevNs() == 0, "eight steady frames: ready, 7 ms, no spread");
        f.Add(500 * kMs);
        f.Add(0);
        f.Add(-5);
        Check(f.MeanNs() == 7 * kMs && f.Count() == static_cast<uint64_t>(kMeasureFrames), "a load's frame is not a measurement");
        f.Add(15 * kMs);
        Check(f.MeanNs() == 8 * kMs && f.DevNs() == 1 * kMs, "a spike moves the mean and the spread by an eighth");
        Settings s;
        Check(LeadNs(s, 0) == 1 * kMs, "steady frames: 1 ms of lead");
        Check(LeadNs(s, 400 * kUs) == 1800 * kUs, "0.4 ms of spread: 1.8 ms of lead");
        Check(LeadNs(s, 5 * kMs) == 3 * kMs, "the measured lead stops at 3 ms");
        s.leadNs = 2500 * kUs;
        Check(LeadNs(s, 5 * kMs) == 2500 * kUs, "the file's lead is taken as it is");
        f.Reset();
        Check(!f.Ready() && f.Count() == 0, "reset");
    }

    // ---- The hold ----
    {
        const int64_t T = kT72, F = 7 * kMs, L = 1 * kMs;
        const int64_t pick0 = 1000 * kMs;  // a pick; the grid's anchor
        HoldIn in;
        in.grid = GridAt(pick0, T, pick0);
        in.frameNs = F;
        in.leadNs = L;
        // The last release was on the grid (one frame + lead before pick0); the game presents 5 ms later.
        const int64_t r0 = pick0 - L - F;
        in.prevReleaseNs = r0;
        in.nowNs = r0 + 5 * kMs;
        Hold h = PlanHold(in);
        Check(h.why == Why::Held && h.releaseNs == r0 + T && h.holdNs == T - 5 * kMs,
              "on time: released exactly one period after the last release");
        Check(h.pickNs == pick0 + T && h.releaseNs + F + L == h.pickNs, "the next frame is done the lead before the next pick");
        // The game needed 12 ms: still within the period, held 1.9 ms.
        in.nowNs = r0 + 12 * kMs;
        h = PlanHold(in);
        Check(h.why == Why::Held && h.holdNs == T - 12 * kMs, "a long frame within the period is held the rest");
        // The game needed longer than a period: never held.
        in.nowNs = r0 + T + 1;
        h = PlanHold(in);
        Check(h.why == Why::Slow && h.holdNs == 0 && h.releaseNs == in.nowNs, "a frame longer than the period is NOT held");
        in.nowNs = r0 + 3 * T;
        Check(PlanHold(in).holdNs == 0, "a game at a third of the headset's rate is never held");
        // The last release was late by 0.45 of a period (a hitch), this frame took 0.6: the grid point has passed.
        in.prevReleaseNs = r0 + T * 45 / 100;
        in.nowNs = in.prevReleaseNs + T * 60 / 100;
        h = PlanHold(in);
        Check(h.why == Why::Late && h.holdNs == 0, "after a hitch the frame is released at once, not held a whole period");
        // ... and the next frame is back on the grid.
        in.prevReleaseNs = in.nowNs;
        in.nowNs = in.prevReleaseNs + T * 60 / 100;
        h = PlanHold(in);
        Check(h.why == Why::Held && h.releaseNs == r0 + 2 * T, "the frame after the hitch is back on the grid");
        // No release known yet: the first grid point after now.
        in.prevReleaseNs = 0;
        in.nowNs = r0 + 100;
        h = PlanHold(in);
        Check(h.why == Why::Held && h.releaseNs == r0 + T, "the first hold goes to the next grid point");
        in.nowNs = r0;
        Check(PlanHold(in).why == Why::Late && PlanHold(in).holdNs == 0, "exactly on a grid point: no hold");
        // A frame time longer than the period (the GPU a frame behind): the grid is the same, a pick later.
        in.frameNs = T + 3 * kMs;
        in.prevReleaseNs = pick0 - L - 3 * kMs;
        in.nowNs = in.prevReleaseNs + 6 * kMs;
        h = PlanHold(in);
        Check(h.why == Why::Held && h.releaseNs == in.prevReleaseNs + T && h.pickNs == pick0 + 2 * T,
              "a frame done a period later still releases once a period");

        // Never held when it must not be.
        HoldIn base;
        base.grid = GridAt(pick0, T, pick0);
        base.frameNs = F;
        base.leadNs = L;
        base.prevReleaseNs = r0;
        base.nowNs = r0 + 5 * kMs;
        HoldIn x = base;
        x.on = false;
        Check(PlanHold(x).why == Why::Off && PlanHold(x).holdNs == 0, "off: no hold");
        x = base;
        x.grid.showing = 0;
        Check(PlanHold(x).why == Why::NoHeadset && PlanHold(x).holdNs == 0, "the game is not in the headset: no hold");
        x = base;
        x.grid = Grid{};
        Check(PlanHold(x).why == Why::NoHeadset && PlanHold(x).holdNs == 0, "no session: no hold");
        x = base;
        x.grid.periodNs = 500 * kMs;
        Check(PlanHold(x).holdNs == 0, "a period that is no headset's: no hold");
        x = base;
        x.frameNs = 0;
        Check(PlanHold(x).why == Why::Measuring && PlanHold(x).holdNs == 0, "the frame time not measured yet: no hold");
        // The watchdog: the XR thread stalled (its last pick 2.5 periods ago or more).
        x = base;
        x.grid.lastNs = x.nowNs - T * 5 / 2 - 1;
        Check(PlanHold(x).why == Why::Stalled && PlanHold(x).holdNs == 0, "the XR thread stalled: released at once");
        x.grid.lastNs = x.nowNs - T * 2;
        Check(PlanHold(x).why == Why::Held, "one missed headset frame is not a stall");

        // Whatever comes in, a hold is never longer than one period + 2 ms, and never negative.
        Noise noise;
        int64_t most = 0, least = 0;
        for (int i = 0; i < 20000; ++i) {
            HoldIn r;
            r.grid = GridAt(pick0 + static_cast<int64_t>(noise.Next() * 50.0 * kMs), T, pick0 + static_cast<int64_t>(noise.Next() * 20.0 * kMs));
            r.frameNs = static_cast<int64_t>((noise.Next() + 1.0) * 30.0 * kMs);
            r.leadNs = static_cast<int64_t>((noise.Next() + 1.0) * 5.0 * kMs);
            r.nowNs = pick0 + static_cast<int64_t>(noise.Next() * 30.0 * kMs);
            r.prevReleaseNs = (i % 3 == 0) ? 0 : r.nowNs - static_cast<int64_t>((noise.Next() + 1.0) * 10.0 * kMs);
            const Hold rh = PlanHold(r);
            if (rh.holdNs > most) most = rh.holdNs;
            if (rh.holdNs < least) least = rh.holdNs;
            if (rh.releaseNs != r.nowNs + rh.holdNs) most = INT64_MAX;
        }
        Check(least == 0 && most <= T + kWatchdogNs, "20000 random inputs: every hold within 0..period + 2 ms");
        Check(most <= T, "... and in fact never longer than one period");
    }

    // ---- The wait's two parts ----
    Check(TimerPart100ns(5 * kMs) == 45000, "5 ms: the timer for 4.5 ms, the spin for 0.5");
    Check(TimerPart100ns(400 * kUs) == 0 && TimerPart100ns(0) == 0 && TimerPart100ns(-5) == 0, "under 0.5 ms: spin only");

    // ---- Whole runs: one new pair for every headset frame ----
    {
        Settings on;
        // run49's numbers: 72 Hz, the game good for 120 (about 7 ms of frame), steady.
        RunResult r = Run(kT72, 6 * kMs, 1 * kMs, 0, 0, on, 800, 100);
        Check(r.show.repeated == 0 && r.show.once + 1 >= r.show.headset && r.show.Skipped(r.gameFrames) <= 1,
              "72 Hz, a 7 ms game: every headset frame gets exactly one new pair");
        Check(std::fabs(r.hz - 72.0) < 0.2, "... the game runs at 72.0 frames a second");
        Check(r.show.marginN > 600 && r.show.marginMin >= 900 * kUs && r.show.marginMax <= 1100 * kUs,
              "... each done 1 ms before the pick");
        Check(r.heldMax <= kT72, "... no hold longer than a period");
        // Jitter: +-0.3 ms on the headset's wakes, +-0.4 ms on the game's frames.
        r = Run(kT72, 6 * kMs, 1 * kMs, 300 * kUs, 400 * kUs, on, 3000, 200);
        Check(r.show.repeated * 100 <= r.show.headset && r.show.Skipped(r.gameFrames) * 100 <= r.show.headset,
              "under jitter (0.3 ms wakes, 0.4 ms frames): at least 99% of headset frames get exactly one new pair");
        Check(r.show.Locked(r.gameFrames), "... which counts as locked");
        Check(r.show.marginMin > 0 && r.show.marginMax < 4 * kMs, "... every pair done before its pick, by under 4 ms");
        Check(std::fabs(r.hz - 72.0) < 0.3, "... still 72 frames a second");
        // 90 Hz.
        r = Run(11111111, 6 * kMs, 1 * kMs, 200 * kUs, 200 * kUs, on, 2000, 200);
        Check(r.show.repeated * 100 <= r.show.headset && std::fabs(r.hz - 90.0) < 0.4, "90 Hz: locked at 90");
        // The same game without pacing: 143 frames a second against 72, pairs skipped all the time.
        Settings off;
        off.on = false;
        r = Run(kT72, 6 * kMs, 1 * kMs, 0, 0, off, 800, 100);
        Check(r.held == 0 && r.hz > 140.0 && r.show.Skipped(r.gameFrames) > 300,
              "off: the game runs free and half its frames never reach the headset");
        // A game slower than the headset (16 ms frames): never held, its rate untouched.
        r = Run(kT72, 15 * kMs, 1 * kMs, 0, 0, on, 800, 100);
        Check(r.held == 0 && std::fabs(r.hz - 66.67) < 0.3, "a 15 ms game at 72 Hz: never held, 66.7 frames a second as without the mod");
        // A game right at the edge (13.5 ms of its own): held a little or not at all, never below its own rate.
        r = Run(kT72, 13 * kMs, 500 * kUs, 0, 0, on, 800, 100);
        Check(r.hz > 71.5, "a 13 ms game at 72 Hz stays at 72");
        // The XR thread stalls for 400 ms: the game is not held through it.
        r = Run(kT72, 6 * kMs, 1 * kMs, 0, 0, on, 400, 100, 300);
        Check(r.heldMax <= kT72 + kWatchdogNs && r.gameFrames > 300 + 50,
              "the XR thread stalls 400 ms: the game keeps running (more than 50 frames in the stall), no long hold");
    }

    // ---- The proof counts ----
    {
        ShowStats s;
        const bool seq[] = {true, true, true, false, true, true, false, false, true};
        for (bool b : seq) s.Frame(b);
        Check(s.headset == 9 && s.fresh == 6 && s.repeated == 3, "headset frames, new pairs, repeats");
        Check(s.once == 3, "a pair counts as shown once when the next headset frame has a new one too");
        Check(s.Skipped(10) == 4 && s.Skipped(6) == 0 && s.Skipped(2) == 0, "game frames that never reached the headset");
        s.Margin(2 * kMs);
        s.Margin(1 * kMs);
        s.Margin(3 * kMs);
        Check(s.marginMin == 1 * kMs && s.marginMax == 3 * kMs && s.marginSum == 6 * kMs && s.marginN == 3, "the margin's spread");
        s.Next();
        Check(s.headset == 0 && s.marginN == 0 && s.pending, "a new period keeps only the last frame's state");
        s.Frame(true);
        Check(s.once == 1, "... so a pair across the boundary is counted");
        ShowStats all;
        for (int i = 0; i < 72; ++i) all.Frame(true);
        Check(all.Locked(72) && !all.Locked(120), "72 of 72 with 72 game frames is locked; with 120 game frames it is not");
        ShowStats few;
        for (int i = 0; i < 5; ++i) few.Frame(true);
        Check(!few.Locked(5), "too few headset frames say nothing");
    }

    // ---- The pose's display time ----
    {
        PoseAhead a;
        for (int i = 0; i < 70; ++i) a.Note(2);
        a.Note(1);
        a.Note(3);
        Check(a.Decide(true, true) == 2 && a.Held() == 2, "the pairs' pose was 2 headset frames old: predicted 2 ahead");
        Check(a.Decide(true, true) == 2, "a period without pairs keeps it");
        for (int i = 0; i < 30; ++i) a.Note(1);
        for (int i = 0; i < 40; ++i) a.Note(2);
        for (int i = 0; i < 30; ++i) a.Note(3);
        Check(a.Decide(true, true) == 2, "no value for half the pairs: kept");
        for (int i = 0; i < 72; ++i) a.Note(1);
        Check(a.Decide(true, true) == 1, "it follows a change");
        for (int i = 0; i < 72; ++i) a.Note(1);
        Check(a.Decide(true, false) == 0, "not locked: the current frame's pose, as before");
        for (int i = 0; i < 72; ++i) a.Note(1);
        Check(a.Decide(false, true) == 0, "ahead off: the current frame's pose");
        for (int i = 0; i < 72; ++i) a.Note(9);
        Check(a.Decide(true, true) == kAheadMax, "never more than 3 frames ahead");
        for (int i = 0; i < 72; ++i) a.Note(-1);
        Check(a.Decide(true, true) == kAheadMax, "an unknown age is not counted");
        for (int i = 0; i < 72; ++i) a.Note(0);
        Check(a.Decide(true, true) == 0, "a pose of the same headset frame needs nothing");
    }

    // ---- The line ----
    {
        Summary s;
        s.seconds = 1.0;
        s.periodNs = kT72;
        s.gameFrames = 72;
        s.heldFrames = 72;
        s.heldSumNs = 72 * 4810 * kUs;
        s.heldMaxNs = 5600 * kUs;
        for (int i = 0; i < 73; ++i) s.show.Frame(true);
        s.show.Margin(1120 * kUs);
        s.show.Margin(2040 * kUs);
        s.frameNs = 7300 * kUs;
        s.frameDevNs = 200 * kUs;
        s.leadNs = 1400 * kUs;
        s.ahead = 2;
        s.why = Why::Held;
        const std::string t = SummaryText(s);
        std::printf("      pace: %s\n", t.c_str());
        Check(t.rfind("headset 72.0 Hz; game frames 72.0; held avg 4.81 ms (max 5.60); frame done 1.12/1.58/2.04 ms "
                      "before the submit (min/avg/max); pairs shown once 72.0, repeated 0.0, skipped 0.0 a second",
                      0) == 0,
              "the line as specified");
        Check(t.find("lead 1.40 ms, pose 2 headset frame(s) ahead; held on the headset's grid") != std::string::npos,
              "... with the frame time, the lead, the pose and the state");
        Summary empty;
        Check(SummaryText(empty).rfind("headset 0.0 Hz; game frames 0.0; held avg 0.00 ms", 0) == 0, "an empty period divides by nothing");
        for (int w = 0; w < kWhyCount; ++w) Check(std::strcmp(WhyName(static_cast<Why>(w)), "?") != 0, "every state has a name");
    }

    std::printf("%s: %d failure(s)\n", g_failures ? "FAILED" : "PASSED", g_failures);
    return g_failures ? 1 : 0;
}
