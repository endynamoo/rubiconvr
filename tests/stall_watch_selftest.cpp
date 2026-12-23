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

// The reading thread's processor time (StallWatch::Clock): it ran, unless it slept.
int64_t g_ran = 0, g_all = 0;
rv::nstereo::StallWatch::Clock Cpu() { return {static_cast<uint64_t>(g_ran), static_cast<uint64_t>(g_all), 7}; }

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
    // `n` looks at the fence, `apart` ms from one to the next. True: taken for a wait (and let go).
    bool Looks(int n, double apart) {
        for (int i = 0; i < n; ++i) {
            Compute(apart);
            if (Look()) return true;
        }
        return false;
    }
    bool Look() {
        if (!w.Read(spin, t, true, &Cpu) || !w.Released(t)) return false;
        ++releases;
        return true;
    }
    // A thread that sleeps `ms` between its reads until something lets it go. When, from the start (over 400: never).
    double Sleeps(double ms) {
        const int64_t from = t;
        while (t - from < 400 * kMs) {
            if (Look()) return static_cast<double>(t - from) / kMs;
            Sleep(ms);
            if (w.TooQuiet(t) && w.Released(t, true)) {
                ++quiets;
                return static_cast<double>(t - from) / kMs;
            }
        }
        return 1000;
    }
    int quiets = 0;
    void Compute(double ms) {
        t += static_cast<int64_t>(ms * kMs);
        g_all += static_cast<int64_t>(ms * kMs);
        g_ran += static_cast<int64_t>(ms * kMs);
    }
    void Sleep(double ms) {
        t += static_cast<int64_t>(ms * kMs);
        g_all += static_cast<int64_t>(ms * kMs);
        g_ran += 1;
    }
    // Nothing submitted for `ms`, the worker looks each millisecond; `waits`: it goes on 1 ms after it was let go. When it was let go (-1: not).
    double Quiet(double ms, bool waits) {
        const int64_t from = t;
        double at = -1;
        while (t - from < static_cast<int64_t>(ms * kMs)) {
            Compute(1);
            if (at >= 0 && waits) break;
            if (at < 0 && w.TooQuiet(t) && w.Released(t, true)) {
                ++quiets;
                at = static_cast<double>(t - from) / kMs;
            }
        }
        Submit();
        w.Frame();
        return at;
    }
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
        // Run77 and run78, the mission: the game computes long before it submits again, and then looks at the fence, some 40 times a
        // frame, a few of them close together. 170 of 1806 frames lost their right eye to that.
        Sim s;
        for (int i = 0; i < 2000; ++i) {
            for (int k = 0; k < 3; ++k) {
                s.Compute(i % 97 == 0 ? 79 : 5 + (i * 7 + k * 5) % 13);
                s.Looks(8 + i % 5, 0.05);    // a burst of them
                s.Looks(5, 2.0);             // some between two pieces of work
                s.Looks(6, 0.1);
                s.Submit();
            }
            s.w.Frame();
        }
        std::printf("      %d let go in 2000 frames of a mission; limit %.1f ms\n", s.releases, s.w.LimitMs());
        Check(s.releases == 0, "a long piece of work, then looks: not one of them is a wait");
        s.Compute(79);
        const double at = s.Reads(100, true, true);
        Check(at > 0 && at < 3.6, "and a real wait after such a piece is still let go in under 3.6 ms from its first read");
    }
    {
        // Run58's own waits: 240 reads in 100 ms.
        Sim s;
        for (int i = 0; i < 300; ++i) s.Frame(8.3, 12);
        const int64_t from = s.t;
        const bool seen = s.Looks(240, 100.0 / 240);
        Check(seen && s.t - from < 4 * kMs, "run58's reads, 0.42 ms apart: a wait, let go in under 4 ms");
        s.Submit();
        for (int i = 0; i < 100; ++i) s.Frame(8.3, 12);
    }
    // A waiter that sleeps between its reads: Sleep(1) with the fine timer (1 to 2 ms) and without it (15.6 ms: the game's window not in front).
    for (const double apart : {1.2, 2.0, 4.9, 15.6}) {
        Sim s;
        for (int i = 0; i < 300; ++i) s.Frame(8.3, 12);
        double most = 0;
        int late = 0;
        for (int i = 0; i < 60; ++i) {
            const double at = s.Sleeps(apart);
            late += at > 32.0;
            most = at > most ? at : most;
            s.Compute(3);
            s.Submit();
            s.w.Frame();
            s.Frame(8.3, 12);
            s.Frame(8.3, 12);
        }
        std::printf("      sleeps of %.1f ms between its reads, 60 times: let go after %.1f ms at most (%d by its reads, %d by the quiet)\n", apart, most,
                    s.releases, s.quiets);
        if (apart > 5) Check(late == 1 && most < 47.0, "a waiter that sleeps 15.6 ms: let go at its second waking (once at the third, to ask), not after 100 ms");
        else Check(most < 30.1, "a waiter that sleeps some ms: never over 30 ms");
        Check(s.w.QuietLimitMs() < 36.0, "and the quiet limit stays where it was");
    }
    {
        // The same reads from a thread that computes between them: no wait (runs 77 and 78).
        Sim s;
        for (int i = 0; i < 300; ++i) {
            s.Looks(9, 2.0);
            s.Submit();
            s.Compute(12);
            s.Looks(2, 0.1);
            s.Compute(12);
            s.Looks(3, 0.1);
            s.Submit();
            s.w.Frame();
        }
        Check(s.releases == 0, "looks 2 and 12 ms apart, with work between them: none is a wait");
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
        Check(s.w.QuietLimitMs() == 30.0 && s.w.LimitMs() == 3.0, "a pause that we ended teaches nothing: 30 ms the next time too");
        s.Compute(300);
        s.Submit();
        s.w.Frame();
        Check(s.w.QuietLimitMs() == 100.0, "one of 300 ms that ended with no release: up to 100, never more");
        for (int i = 0; i < 3000; ++i) s.Frame(8.3, 12);
        Check(s.w.QuietLimitMs() == 30.0, "good frames bring it down again");
    }
    {
        // Run79: pauses that only a release for the quiet ended, about one a second for three minutes (the log's waits: 30.0, 80.7 and 91.8 ms
        // against limits that had learned from the ones before). The limit stood at 100.0.
        Sim s;
        double most = 0;
        int late = 0;
        for (int i = 0; i < 180; ++i) {
            for (int k = 0; k < 75; ++k) s.Frame(9.0, 12);
            const double at = s.Quiet(400, true);
            late += at > 31.0;
            most = at > most ? at : most;
        }
        std::printf("      180 pauses let go for the quiet: %d asked, %.1f ms at most, the limit then %.1f\n", late, most, s.w.QuietLimitMs());
        Check(s.quiets == 180 && late <= 5 && most <= 46.0 && s.w.QuietLimitMs() == 30.0,
              "a wait nobody sees, once a second for 3 minutes: 30 ms, and 45 five times to ask; it never climbs");
    }
    {
        // Every frame such a wait: one in 3000 asks (45 ms), the others are let go at 30.
        Sim s;
        int late = 0;
        double most = 0;
        for (int i = 0; i < 6500; ++i) {
            const double at = s.Quiet(400, true);
            late += at > 31.0;
            most = at > most ? at : most;
        }
        std::printf("      6500 frames in a row that wait: %d asked, %.1f ms at most\n", late, most);
        Check(late >= 2 && late <= 4 && most <= 46.0, "every frame: 30 ms, and 45 once in 3000 frames to ask");
    }
    {
        // A heavy scene: the game computes 34 to 60 ms in every frame and never needs us. A few right eyes, not all.
        Sim s;
        for (int i = 0; i < 400; ++i) s.Quiet(34 + i * 7 % 27, false);
        std::printf("      400 frames of 34 to 60 ms of work: %d right eyes lost, the limit then %.1f\n", s.quiets, s.w.QuietLimitMs());
        Check(s.quiets < 40, "a scene that computes that long in every frame keeps its right eyes");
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
