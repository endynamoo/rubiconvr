// Copied from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
// tests/freeze_race_selftest.cpp at commit 088f0ed6b (Genkō's docs/STARTUP-HANG.md).
// safetyhook's thread freeze (execute_while_frozen) used from more than one thread at once, and
// while threads come and go: the start-up hang's mechanism (docs/STARTUP-HANG.md). Every hook the
// mod makes suspends every other thread of the game for a moment; two freezes at once suspended
// each other, and a thread one freeze suspended could be resumed by the other's pass or never.
// Run:
//   build\bin\freeze_race_selftest.exe
// Exit code 0 when every case finished with no thread left suspended.
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>

#include "safetyhook.hpp"

namespace {

int g_failures = 0;

void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

std::atomic<bool> g_stop{false};

struct Worker {
    std::atomic<uint64_t> count{0};
    std::thread thread;
};

void Spin(Worker* w) {
    while (!g_stop.load(std::memory_order_relaxed)) {
        w->count.fetch_add(1, std::memory_order_relaxed);
        if ((w->count.load(std::memory_order_relaxed) & 0xFFF) == 0) SwitchToThread();
    }
}

// Runs `body` on a thread of its own; false when it did not end within `ms` (a deadlock). On a
// deadlock the process is ended: its threads are suspended for good.
template <class F>
bool FinishesWithin(DWORD ms, F body) {
    std::atomic<bool> done{false};
    std::thread t([&] {
        body();
        done.store(true);
    });
    const ULONGLONG start = GetTickCount64();
    while (!done.load() && GetTickCount64() - start < ms) Sleep(10);
    if (!done.load()) {
        std::printf("FAIL: still running after %lu ms: a deadlock (the threads stay suspended)\n", ms);
        std::fflush(stdout);
        TerminateProcess(GetCurrentProcess(), 3);
    }
    t.join();
    return true;
}

// Every worker still counts: none was left suspended.
bool AllRun(std::vector<Worker>& workers) {
    std::vector<uint64_t> before;
    for (auto& w : workers) before.push_back(w.count.load());
    Sleep(200);
    for (size_t i = 0; i < workers.size(); ++i) {
        if (workers[i].count.load() == before[i]) {
            std::printf("     worker %zu did not run in 200 ms (left suspended)\n", i);
            return false;
        }
    }
    return true;
}

}  // namespace

int main() {
    std::vector<Worker> workers(6);
    for (auto& w : workers) w.thread = std::thread(Spin, &w);

    // 1. Two freezes at once, many times (the camera's thread and the start's, the XR thread's).
    {
        std::atomic<int> runs{0};
        const bool ok = FinishesWithin(30000, [&] {
            auto freezer = [&] {
                for (int i = 0; i < 400; ++i) {
                    safetyhook::execute_while_frozen([&] { runs.fetch_add(1); }, {});
                }
            };
            std::thread a(freezer), b(freezer), c(freezer);
            a.join();
            b.join();
            c.join();
        });
        Check(ok && runs.load() == 1200, "three threads freezing at once: every freeze ran, no deadlock");
        Check(AllRun(workers), "after them every worker runs (none left suspended)");
    }

    // 2. A freeze while threads start and end (the game's job threads at start, the mod's own).
    {
        std::atomic<bool> churnStop{false};
        std::thread churn([&] {
            while (!churnStop.load()) {
                std::thread([] { Sleep(0); }).join();
            }
        });
        std::atomic<int> runs{0};
        const bool ok = FinishesWithin(30000, [&] {
            auto freezer = [&] {
                for (int i = 0; i < 300; ++i) {
                    safetyhook::execute_while_frozen([&] { runs.fetch_add(1); }, {});
                }
            };
            std::thread a(freezer), b(freezer);
            a.join();
            b.join();
        });
        churnStop.store(true);
        churn.join();
        Check(ok && runs.load() == 600, "freezes while threads start and end: every freeze ran, no deadlock");
        Check(AllRun(workers), "after them every worker runs (none left suspended)");
    }

    // 3. Inside a freeze every other thread is really stopped (the hooks' patching needs that).
    {
        bool still = true;
        safetyhook::execute_while_frozen(
            [&] {
                std::vector<uint64_t> before;
                for (auto& w : workers) before.push_back(w.count.load());
                Sleep(30);
                for (size_t i = 0; i < workers.size(); ++i) still = still && workers[i].count.load() == before[i];
            },
            {});
        Check(still, "inside a freeze no worker moves");
        Check(AllRun(workers), "after it every worker runs");
    }

    // 4. A thread suspended by someone else before the freeze stays suspended after it.
    {
        Worker held;
        held.thread = std::thread(Spin, &held);
        HANDLE h = OpenThread(THREAD_SUSPEND_RESUME, FALSE, GetThreadId(held.thread.native_handle()));
        SuspendThread(h);
        Sleep(20);
        safetyhook::execute_while_frozen([] {}, {});
        const uint64_t was = held.count.load();
        Sleep(50);
        Check(held.count.load() == was, "a thread suspended before the freeze is still suspended after it");
        ResumeThread(h);
        Sleep(50);
        Check(held.count.load() != was, "and runs once its own owner resumes it");
        CloseHandle(h);
        g_stop.store(true);
        held.thread.join();
    }

    g_stop.store(true);
    for (auto& w : workers) w.thread.join();
    std::printf("freeze_race_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
