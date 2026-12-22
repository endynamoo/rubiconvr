// M2 P2: the camera write's timing classifier, miss counter and watcher pacing
// (src/camwrite/CamTiming.h). Run:
//   build\bin\cam_timing_selftest.exe
#include <cstdio>
#include <string>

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
    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "PASSED", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
