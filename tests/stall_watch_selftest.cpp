// The game waiting for a held signal (src/nstereo/StallWatch.h), on a made-up clock (100 ticks a millisecond): what is
// a wait for us and what is not (the GPU behind, a thread that only looks), what teaches it, and what never does (the
// waits it ended itself: run61's log had "good frames" of 87 to 134 ms learned from those). Run:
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
    rv::nstereo::StallWatch::Spin spin;
    int64_t t = 1000;
    int releases = 0;
    // Reads the fence every 0.2 ms, for `ms`; `waits`: only until it is let go and the GPU is through (`gpuMs` from the
    // start). `ours`: the fence has reached all that was let through. When it was let go, from the start (-1: never).
    double Reads(double ms, bool ours, bool waits, double gpuMs = 0) {
        const int64_t from = t;
        double at = -1;
        while (t - from < static_cast<int64_t>(ms * kMs)) {
            t += kMs / 5;
            if (at >= 0) {
                if (waits && t - from >= static_cast<int64_t>(gpuMs * kMs)) break;
                continue;  // nothing is held now
            }
            if (w.Read(spin, t, ours) && w.Released(t)) {
                ++releases;
                at = static_cast<double>(t - from) / kMs;
            }
        }
        return at;
    }
    void Compute(double ms) { t += static_cast<int64_t>(ms * kMs); }
    void Submit() { w.Work(t); }
    void Frame(double frameMs, int submits) {
        for (int i = 0; i < submits; ++i) {
            Compute(frameMs / submits);
            Submit();
        }
        w.Frame();
    }
};
}  // namespace

int main() {
    {
        Sim s;
        for (int i = 0; i < 300; ++i) s.Frame(8.3, 12);
        Check(s.w.LimitMs() == 3.0, "good frames: the limit is 3 ms");
        const double first = s.Reads(100, true, true);
        s.Compute(6);  // its own work before it submits again
        s.Submit();
        s.w.Frame();
        Check(first > 0 && first < 3.6, "a wait for us: let go in under 3.6 ms, not 100");
        Check(s.w.Stalls() == 1 && s.w.Wrong() == 0 && s.w.LearnedMs() == 0.0, "and nothing is learned from it");
        const double second = s.Reads(100, true, true);
        s.Compute(6);
        s.Submit();
        s.w.Frame();
        std::printf("      let go after %.1f ms, then %.1f ms\n", first, second);
        Check(second > first + 1.0 && second < 8.0, "the next one is let go later, to ask");
        double most = 0;
        int late = 0;
        for (int i = 0; i < 80; ++i) {
            const double at = s.Reads(100, true, true);
            s.Compute(6);
            s.Submit();
            s.w.Frame();
            most = at > most ? at : most;
            late += at > 3.6;
        }
        Check(late >= 8 && late <= 10 && most < 8.0, "its pause grew with it: it waits for us; 3 ms again, one in nine asks once more");
        Check(s.w.Wrong() == 0 && s.w.LearnedMs() == 0.0, "82 waits in a row teach it nothing wrong");
        for (int i = 0; i < 61; ++i) s.Frame(8.3, 12);
        Check(s.w.LimitMs() == 3.0, "60 frames without one: forgotten");
    }
    {
        Sim s;
        s.Frame(50, 12);
        Check(s.Reads(40, false, true) < 0, "the fence has not reached what was let through: the game waits for the GPU, not for us");
        s.Submit();
        s.w.Frame();
        Check(s.w.LearnedMs() == 0.0 && s.w.LimitMs() == 3.0, "and the GPU's time is not taken for a good frame's reading");
        s.Reads(20, false, true);
        const double at = s.Reads(100, true, true);
        Check(at > 0 && at < 3.6, "the GPU catches up, and it still reads: 3 ms from there");
    }
    {
        // The GPU takes 25 ms for the lists it waits for, whenever their signal is let go.
        Sim s;
        for (int i = 0; i < 40; ++i) {
            s.Frame(50, 12);
            s.Reads(200, true, true, 25.0);
            s.Submit();
            s.w.Frame();
        }
        std::printf("      limit %.1f ms, %llu waits, %llu taken for normal\n", s.w.LimitMs(), static_cast<unsigned long long>(s.w.Stalls()),
                    static_cast<unsigned long long>(s.w.Wrong()));
        Check(s.w.LearnedMs() < 26.0 && s.w.LimitMs() < 36.0, "the GPU's own time is the most it learns; asking costs 8 ms more at most");
    }
    {
        // A ring buffer looks at the fence all the time; the game submits every 4 ms.
        Sim s;
        for (int i = 0; i < 300; ++i) {
            for (int k = 0; k < 5; ++k) {
                s.Submit();
                s.Reads(4, true, false);
            }
            s.Submit();
            s.w.Frame();
        }
        std::printf("      %d let go for nothing in 300 frames; limit %.1f ms\n", s.releases, s.w.LimitMs());
        Check(s.releases == 1 && s.w.Wrong() == 1, "a thread that only looks: wrong once, then left alone");
        s.Submit();
        const double at = s.Reads(100, true, true);
        Check(at > 4.0 && at < 5.6, "a wait there: 1 ms over the longest look");
        s.Submit();
        for (int i = 0; i < 2000; ++i) s.Frame(8.3, 12);
        Check(s.w.LimitMs() == 3.0, "when it stops looking, the limit comes down again");
    }
    {
        // It looks, and its pauses grow from 4 to 40 ms (the frame rate collapses).
        Sim s;
        for (int i = 0; i < 200; ++i) {
            const double pause = i < 50 ? 4.0 : (i < 100 ? 10.0 : 40.0);
            s.Submit();
            s.Reads(pause, true, false);
            s.Submit();
            s.w.Frame();
        }
        std::printf("      %d let go for nothing in 200 frames; limit %.1f ms\n", s.releases, s.w.LimitMs());
        Check(s.releases <= 9, "pauses that grow ten times longer: a few right eyes, not all of them");
    }
    {
        Sim s;
        s.Frame(8.3, 12);
        for (int i = 0; i < 20; ++i) {
            s.Compute(4);
            s.w.Read(s.spin, s.t, true);
        }
        Check(!s.w.Waiting(s.spin, s.t), "reads 4 ms apart: no wait (the whole machine is slow: run61's pause)");
        s.Submit();
        for (int i = 0; i < 30; ++i) {
            s.t += kMs / 5;
            s.w.Read(s.spin, s.t, true);
        }
        Check(s.w.Waiting(s.spin, s.t), "one the hook may not end itself: the worker sees it still goes on");
        s.Submit();
        Check(!s.w.Waiting(s.spin, s.t), "the game went on meanwhile: not any more");
    }
    {
        Sim s;
        for (int i = 0; i < 300; ++i) s.Frame(8.3, 12);
        Check(s.w.QuietLimitMs() == 30.0, "nothing submitted, nothing read: 30 ms at 120 fps");
        s.Compute(31);
        Check(s.w.TooQuiet(s.t) && s.w.Released(s.t, true) && !s.w.TooQuiet(s.t), "let go once");
        s.Compute(1);
        s.Submit();
        s.w.Frame();
        Check(s.w.QuietLimitMs() > 60.0 && s.w.QuietLimitMs() < 70.0 && s.w.LimitMs() == 3.0,
              "whatever it was: twice as long the next time; the limit on reading is not touched");
        s.Compute(300);
        s.Submit();
        s.w.Frame();
        Check(s.w.QuietLimitMs() == 100.0, "and never over 100");
        for (int i = 0; i < 3000; ++i) s.Frame(8.3, 12);
        Check(s.w.QuietLimitMs() == 30.0, "good frames bring it down again");
    }
    {
        Sim s;
        s.w.Work(s.t, false);
        s.Compute(80);
        s.w.Work(s.t, false);
        s.w.Frame();
        Check(s.w.LearnedQuietMs() == 0.0, "with nothing held, nothing is learned");
        Check(s.w.Released(s.t) && !s.w.Released(s.t), "two threads at once: one lets go");
        s.w.NotReleased();
        Check(!s.w.Awaiting(), "there was nothing to let go: as if never tried");
    }
    std::printf(g_failures ? "FAILED: %d\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
