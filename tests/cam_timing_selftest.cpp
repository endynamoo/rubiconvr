// M2 P2: the camera write's timing classifier, miss counter and watcher pacing
// (src/camwrite/CamTiming.h). Run:
//   build\bin\cam_timing_selftest.exe
#include <cstdio>
#include <algorithm>
#include <string>
#include <vector>

#include "camwrite/CamTiming.h"

using namespace rv::camwrite;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

FrameTimes Frame(double game, double ours, double gx, int held) {
    FrameTimes f;
    if (game >= 0) {
        f.gameWriteFirst = f.gameWriteLast = game;
        f.gameWrites = 1;
    }
    if (ours >= 0) {
        f.ourWriteFirst = f.ourWriteLast = ours;
        f.ourWrites = 1;
    }
    f.gx = gx;
    f.heldAtGx = held;
    return f;
}
}  // namespace

int main() {
    // ---- Classify ----
    Check(Classify(Frame(3.0, 3.01, 4.0, 1)) == FrameClass::kInTime, "game, ours, then the render thread: in time");
    Check(Classify(Frame(-1, -1, 4.0, 1)) == FrameClass::kInTime, "no writes, ours still there: in time");
    Check(Classify(Frame(3.0, 4.5, 4.0, 0)) == FrameClass::kLate, "ours after the render thread began: late");
    FrameTimes over = Frame(3.0, 3.01, 4.0, 0);
    over.gameWriteLast = 3.5;
    over.gameWrites = 2;
    Check(Classify(over) == FrameClass::kOverwritten, "the game wrote again after ours: overwritten");
    Check(Classify(Frame(3.0, -1, 4.0, 0)) == FrameClass::kNoWrite, "the game's value and no write of ours: no write");
    Check(Classify(Frame(3.0, 3.01, -1, -1)) == FrameClass::kNotChecked, "no render-thread start: not checked");
    Check(Classify(Frame(3.0, 3.01, 4.0, -1)) == FrameClass::kNotChecked, "nothing to compare: not checked");
    Check(Classify(Frame(3.0, 3.5, 4.0, 0)) == FrameClass::kLate, "ours in before gx yet gone, no game write seen after: late");
    Check(IsMiss(FrameClass::kLate) && IsMiss(FrameClass::kOverwritten) && IsMiss(FrameClass::kNoWrite) &&
              !IsMiss(FrameClass::kInTime) && !IsMiss(FrameClass::kNotChecked),
          "the misses");

    // ---- Stats over a second ----
    TimingStats s;
    for (int i = 0; i < 96; ++i) s.AddFrame(Frame(3.0 + i * 0.001, 3.01 + i * 0.001, 4.0, 1));
    for (int i = 0; i < 3; ++i) s.AddFrame(Frame(3.0, 4.5, 4.0, 0));
    s.AddFrame(Frame(3.0, -1, 4.0, 0));
    s.AddFrame(Frame(3.0, 3.01, -1, -1));
    Check(s.frames == 101 && s.Checked() == 100, "101 frames, 100 checked");
    Check(s.Misses() == 4, "4 misses (3 late, 1 no write)");
    Check(s.InTimePercent() > 95.99 && s.InTimePercent() < 96.01, "96% in time");
    Check(s.gameWrite.n == 101 && s.gameWrite.lo == 3.0 && s.gameWrite.hi > 3.09, "the game's write times");
    Check(s.framesWithGameWrite == 101 && s.ourWrites == 100, "write counts");
    s.ourDelayUs.Add(4);
    s.ourDelayUs.Add(20);
    Check(s.ourDelayUs.Mean() == 12 && s.ourDelayUs.hi == 20, "our delay's mean and max");
    const std::string text = SummaryText(s, 1.0);
    Check(text.find("101 frames") != std::string::npos && text.find("96.0%") != std::string::npos &&
              text.find("late 3") != std::string::npos && text.find("no write 1") != std::string::npos,
          "the summary line");
    Check(FrameText(Frame(3.0, 3.01, 4.0, 1)).find("in time") != std::string::npos, "a frame's line");
    Spread sp;
    sp.Add(-1);
    Check(sp.n == 0, "a missing time (-1) is not counted");

    // ---- The watcher's pacing ----
    WritePacer p;
    Check(p.SleepMs(0, 2) == 0, "nothing learned: poll");
    p.OnGameWrite(100.0);
    p.OnGameWrite(100.3);  // the same frame's copies
    Check(p.lastMs == 100.0 && p.periodMs == 0, "writes within 1 ms are one frame");
    p.OnGameWrite(108.33);
    Check(p.periodMs > 8.3 && p.periodMs < 8.4, "the period from two frames");
    Check(p.SleepMs(109.0, 0) == 0, "window 0: always poll");
    const double sleep = p.SleepMs(109.0, 2.0);
    Check(sleep > 5.6 && sleep < 5.7, "just after a write: sleep until 2 ms before the next");
    Check(p.SleepMs(115.0, 2.0) == 0, "inside the window before the next write: spin");
    Check(p.SleepMs(117.5, 2.0) == 0, "just after the expected time with no write: still spinning");
    Check(p.SleepMs(120.0, 2.0) > 0, "a frame without a write: sleep to the next window, not spin");
    Check(p.SleepMs(109.0, 5.0) == 0, "a window over half the period: always poll");
    p.OnGameWrite(500.0);
    Check(p.periodMs > 8.3 && p.periodMs < 8.4 && p.lastMs == 500.0, "a long gap (a load) keeps the period");

    // The spinning watcher hands its core away only where a game write is least likely.
    Check(MayYield(-1.0), "no game write seen yet: the watcher may yield");
    Check(!MayYield(0.0) && !MayYield(0.4) && !MayYield(0.99), "within 1 ms of a game write (the other slots follow): no yield");
    Check(MayYield(1.0) && MayYield(2.0) && MayYield(3.0), "1 to 3 ms after the frame's write: yield");
    Check(!MayYield(3.1) && !MayYield(8.3) && !MayYield(50.0), "later (the next frame's write may come): no yield");
    Check(MayYield(100.0) && MayYield(5000.0), "no game write for 100 ms (a menu): yield");

    // ---- The rest after a write ----
    {
        // A made-up game played through the rule: the watcher looks, sleeps as told (its timer `lateMs` late), looks again. How long each
        // write waited to be seen, and how much of the time was rested.
        struct Played {
            double worstMs = 0, rested = 0, total = 0;
            int late = 0;
        };
        double clock = 1000.0;  // one clock for all: it never goes back
        auto play = [&clock](const std::vector<double>& gaps, double lateMs, WriteRest* rest) {
            Played r;
            double at = clock;
            rest->OnGameWrite(at);
            for (const double g : gaps) {
                const double next = at + g;
                // The other slots of the same frame, 0.3 ms on.
                rest->OnGameWrite(at + 0.3);
                double now = at + 0.3;
                while (now < next) {
                    const double s = rest->SleepMs(now);
                    if (s > 0) {
                        const double woke = now + s + lateMs;
                        r.rested += std::min(woke, next) - now;
                        now = woke;
                    } else {
                        now += 0.01;
                    }
                }
                // Seen once the watcher looks: `now`.
                if (now - next > 0.05) ++r.late;
                r.worstMs = std::max(r.worstMs, now - next);
                r.total += g;
                at = next;
                rest->OnGameWrite(at);
            }
            clock = at;
            return r;
        };
        WriteRest r;
        Check(r.SleepMs(5.0) == 0, "rest: no write seen yet: it looks");
        r.OnGameWrite(100.0);
        Check(r.SleepMs(102.0) == 0 && r.SleepMs(1099.0) == 0 && r.SleepMs(1100.0) == 1.0, "rest: one write: it looks; none for a second (a menu): once a millisecond");
        WriteRest even;
        const Played learn = play(std::vector<double>(WriteRest::kGaps, 8.33), 0, &even);
        Check(learn.rested < 0.05 * learn.total && learn.late == 0, "rest: the first 120 frames: none (but the last of them)");
        const Played steady = play(std::vector<double>(600, 8.33), 0.5, &even);
        Check(steady.late == 0 && steady.rested > 0.35 * steady.total && steady.rested < 0.5 * steady.total, "rest: 120 frames a second, a timer half a ms late: two fifths of the time, no write late");
        std::vector<double> mission;
        for (int i = 0; i < 2000; ++i) mission.push_back(12.0 + (i * 7919 % 100) * 0.2);  // 12 to 32 ms, as in run 77
        WriteRest m;
        const Played far = play(mission, 1.0, &m);
        Check(far.late == 0 && far.rested > 0.2 * far.total, "rest: the mission's 12 to 32 ms frames, a timer 1 ms late: over a fifth of the time, no write late");
        // The game twice as fast from one frame to the next, and nearly so.
        WriteRest s;
        play(std::vector<double>(200, 12.0), 0, &s);
        Check(s.UntilMs() == 6.0 && s.ShortestMs() == 12.0, "rest: until half of the shortest frame");
        Check(play({6.1, 6.1, 6.1}, 0, &s).late == 0, "rest: a frame at half of the shortest one is still seen at once");
        Check(s.UntilMs() > 3.0 && s.UntilMs() < 3.1, "rest: ... and the rest is shorter from the next frame on");
        play(std::vector<double>(WriteRest::kGaps + 3, 12.0), 0, &s);
        Check(s.UntilMs() == 6.0, "rest: 120 long frames later it is as before");
        // Frames too short to rest in; a load; long frames.
        WriteRest fast;
        const Played quick = play(std::vector<double>(500, 3.5), 0, &fast);
        Check(quick.rested == 0, "rest: 280 frames a second: none");
        play({500.0}, 0, &s);
        Check(s.UntilMs() == 0, "rest: after a load it learns anew");
        WriteRest slow;
        play(std::vector<double>(200, 60.0), 0, &slow);
        Check(slow.UntilMs() == WriteRest::kMostMs, "rest: 8 ms at most");
        // It never stops learning (the ring's counter).
        WriteRest lasting;
        const Played hour = play(std::vector<double>(5000, 10.0), 0.3, &lasting);
        Check(hour.late == 0 && lasting.UntilMs() == 5.0, "rest: 5000 frames: the same rule at the end");
    }
    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "PASSED", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
