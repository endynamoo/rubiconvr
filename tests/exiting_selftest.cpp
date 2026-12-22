// The mod's exit: the phases, the threads' register and the bounded wait (src/common/Exiting.h, docs/EXIT.md). Run:
//   build\bin\exiting_selftest.exe
#include <atomic>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#include "common/Exiting.h"

using namespace rv::exiting;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
void Reset() {
    g_phase.store(static_cast<int>(Phase::Running));
    g_closeAt.store(0);
    g_goneAt.store(0);
    g_presentAt.store(0);
}
Seen S(uint64_t close, uint64_t gone, uint64_t present, bool exit = false) {
    Seen s;
    s.closeAt = close;
    s.goneAt = gone;
    s.presentAt = present;
    s.exitCalled = exit;
    return s;
}
}  // namespace

int main() {
    // ---- What was seen, and what it means.
    Check(Decide(S(0, 0, 0), 5000) == Phase::Running, "nothing seen: running");
    Check(Decide(S(0, 0, 100), 500000) == Phase::Running, "no frame for minutes (a load), no close: running");
    Check(Decide(S(1000, 0, 990), 1000) == Phase::Closing, "WM_CLOSE: closing at once");
    Check(Decide(S(1000, 0, 10900), 10990) == Phase::Closing, "still presenting 9.9 s after it (a fade-out, a save): closing yet");
    Check(Decide(S(1000, 0, 10900), 11000) == Phase::Running, "still presenting 10 s after it: the game refused, running");
    Check(Decide(S(1000, 0, 1500), 19000) == Phase::Closing, "its frames stopped: closing for as long as it takes");
    Check(Decide(S(1000, 0, 990), 19000) == Phase::Closing, "no frame since the close: closing");
    Check(Decide(S(1000, 5000, 1500), 5001) == Phase::Closing, "the window destroyed: closing");
    Check(Decide(S(1000, 5000, 1500), 7000) == Phase::Leaving, "2 s later without a frame: leaving");
    Check(Decide(S(0, 5000, 4990), 7000) == Phase::Leaving, "the same without a WM_CLOSE (quit from the menu)");
    Check(Decide(S(0, 5000, 5400), 5500) == Phase::Running, "a frame after the window went: another window, running");
    Check(Decide(S(0, 0, 5000, true), 5001) == Phase::Leaving, "ExitProcess: leaving, whatever else");
    Check(Decide(S(0, 5000, 5400, true), 5500) == Phase::Leaving, "ExitProcess after a new window: leaving");

    // ---- The process's phases.
    Reset();
    Check(!Quiet() && !Leaving() && Tick(100) == Phase::Running, "at the start: running, nothing quiet");
    OnPresent(1000);
    OnClose(1010);
    Check(Quiet() && !Leaving(), "WM_CLOSE: quiet before the game hears of it, the threads go on");
    Check(Tick(1060) == Phase::Closing && Quiet(), "50 ms later: closing");
    OnPresent(11200);
    Check(Tick(11210) == Phase::Running && !Quiet(), "the game went on presenting: the mod works again");
    Check(Tick(60000) == Phase::Running, "and a pause in its frames later is no close");
    OnClose(70000);
    OnWindowGone(73000);
    Check(Quiet() && Tick(73050) == Phase::Closing, "closed again, its window destroyed: closing");
    Check(Tick(75000) == Phase::Leaving && Leaving() && Quiet(), "2 s without a frame: leaving, still quiet");
    OnPresent(75100);
    Check(Tick(80000) == Phase::Leaving, "leaving is final");
    MoveTo(Phase::Running);
    OnClose(80001);
    Check(Leaving(), "nothing moves it back");
    Reset();
    OnExitCalled();
    Check(Leaving() && Tick(1) == Phase::Leaving, "ExitProcess with nothing before it: leaving at once");

    // ---- The threads' register.
    Reset();
    {
        Check(Count().headset == 0 && Count().workers == 0, "no thread: none alive");
        ThreadScope xr("xr", Kind::Headset);
        {
            ThreadScope cam("camera");
            const Alive a = Count();
            char names[64];
            Names(names, sizeof(names));
            Check(a.headset == 1 && a.workers == 1, "two threads: one of each kind");
            Check(std::strcmp(names, "xr, camera") == 0, "their names");
            char small[6];
            Names(small, sizeof(small));
            Check(std::strcmp(small, "xr, c") == 0, "names cut to fit");
        }
        Check(Count().headset == 1 && Count().workers == 0, "one ended");
    }
    Check(Count().headset == 0, "both ended");
    {
        std::vector<ThreadScope*> many;
        for (int i = 0; i < kMostThreads + 5; ++i) many.push_back(new ThreadScope("t"));
        Check(Count().workers == kMostThreads, "a full table: the rest are not counted");
        for (ThreadScope* t : many) delete t;
        Check(Count().workers == 0, "and all leave it");
    }
    {
        // Threads that come and go, and leave when told: none lost, none left over.
        std::atomic<int> up{0};
        std::vector<std::thread> threads;
        for (int i = 0; i < 24; ++i)
            threads.emplace_back([&] {
                ThreadScope scope("loop");
                up.fetch_add(1);
                while (!Leaving()) std::this_thread::yield();
            });
        while (up.load() < 24) std::this_thread::yield();
        Check(Count().workers == 24, "24 threads in their loops");
        OnExitCalled();
        for (std::thread& t : threads) t.join();
        Check(Count().workers == 0, "each left its loop at ExitProcess");
    }

    // ---- The wait at the end: bounded, the headset's session first.
    const WaitLimits l;
    Check(Next(0, {0, 0}, l) == Wait::Go, "nobody left: go at once");
    Check(Next(0, {1, 3}, l) == Wait::Keep && Next(2999, {1, 0}, l) == Wait::Keep, "the session ending: waited for");
    Check(Next(3000, {1, 0}, l) == Wait::Terminate, "3 s: never longer, and never on into the runtime's crash");
    Check(Next(699, {0, 2}, l) == Wait::Keep && Next(700, {0, 2}, l) == Wait::Go, "other threads: 0.7 s at most");
    Check(Next(2500, {0, 2}, l) == Wait::Go, "the session took longer than that: no more waiting for them");
    bool bounded = true;
    for (int h = 0; h < 2; ++h)
        for (int w = 0; w < 5; ++w) bounded &= Next(l.headsetMs, {h, w}, l) != Wait::Keep;
    Check(bounded, "whoever is left, no wait past the headset's limit");

    std::printf("exiting_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
