// The game waiting for a held signal (src/nstereo/StallWatch.h), on a made-up clock (100 ticks a millisecond): good
// frames at 120 and 40 fps never trip it, a wait does within a few ms, and a wrong one teaches it. Run:
//   build\bin\stall_watch_selftest.exe
#include "nstereo/StallWatch.h"

#include <cstdio>

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
constexpr int64_t kMs = 100;
struct Sim {
    rv::nstereo::StallWatch w{static_cast<double>(kMs)};
    int64_t t = 1000;
    int releases = 0;
    // `ms` with nothing submitted, a read every 0.2 ms when `reads`; the worker looks every ms. True: released, at `at`.
    bool Quiet(double ms, bool reads, double* at = nullptr, bool stopOnRelease = true) {
        const int64_t from = t, to = t + static_cast<int64_t>(ms * kMs);
        while (t < to) {
            t += kMs / 5;
            if (reads) w.Poll(t);
            if ((t - from) % kMs == 0 && w.Stalled(t)) {
                w.Released(t);
                ++releases;
                if (at) *at = static_cast<double>(t - from) / kMs;
                if (stopOnRelease) return true;
            }
        }
        return false;
    }
    void Frame(double frameMs, int submits, double gapMs) {  // one gap of `gapMs`, the rest evenly
        for (int i = 0; i < submits; ++i) {
            w.Work(t);
            Quiet(i == submits / 2 ? gapMs : (frameMs - gapMs) / (submits - 1), true, nullptr, false);
        }
        w.Work(t);
        w.Frame();
    }
};
}  // namespace

int main() {
    {
        Sim s;
        for (int i = 0; i < 500; ++i) s.Frame(8.3, 12, 1.6);
        Check(s.releases == 0, "good frames at 120 fps: never released early");
        std::printf("      quiet %.2f ms, limit %.2f ms\n", s.w.LearnedMs(), s.w.LimitMs());
        double at = 0;
        s.w.Work(s.t);
        const bool hit = s.Quiet(100, true, &at);
        Check(hit && at <= 6.0, "a wait: released within 6 ms, not 100");
        s.t += kMs / 2;
        s.w.Work(s.t);
        s.w.Frame();
        Check(s.w.Stalls() == 1 && s.w.Wrong() == 0 && s.w.LimitMs() < 6.0, "the game goes on at once: a stall, nothing learned from it");
        s.w.Work(s.t);
        Check(!s.Quiet(50, false), "quiet without reads (it computes): not a wait");
    }
    {
        Sim s;
        for (int i = 0; i < 20; ++i) s.Frame(25, 12, 9.0);
        const int early = s.releases;
        for (int i = 0; i < 300; ++i) s.Frame(25, 12, 9.0);
        std::printf("      %d wrong at first, then %d; limit %.1f ms\n", early, s.releases - early, s.w.LimitMs());
        Check(early >= 1 && early <= 3 && s.releases == early, "slow frames with a 9 ms quiet: learned at once");
        Check(s.w.Stalls() == 0 && s.w.Wrong() == static_cast<uint64_t>(early), "and counted as released for nothing");
        double at = 0;
        s.w.Work(s.t);
        Check(s.Quiet(100, true, &at) && at <= 16.0, "a wait there: released within 16 ms");
        for (int i = 0; i < 2000; ++i) s.Frame(8.3, 12, 1.0);
        Check(s.w.LimitMs() < 4.0, "back to fast frames: the limit comes down again");
    }
    {
        Sim s;
        s.w.Work(s.t);
        s.Quiet(200, true, nullptr, false);
        Check(s.releases == 1, "released once, not again, until the game submits");
        s.w.Work(s.t);
        s.w.Frame();
        Check(s.w.LimitMs() <= 25.0, "the limit never passes 25 ms");
    }
    std::printf(g_failures ? "FAILED: %d\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
