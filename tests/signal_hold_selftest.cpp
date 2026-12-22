// The game's held fence signals (src/nstereo/SignalHold.h): kept and issued in order, never with the lock held.
// Case 3 is run60's hang (2026-12-22): a fake queue with its own lock, a thread that issues into it, and a thread
// that holds the queue's lock and comes back through the wait hook. With the old way (one mutex held while
// issuing) it never ends; the test gives up after 10 s. Run:
//   build\bin\signal_hold_selftest.exe
#include "nstereo/SignalHold.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
using Hold = rv::nstereo::SignalHold<int>;
using Busy = Hold::Busy;
}  // namespace

int main() {
    std::atomic<bool> done{false};
    std::thread watchdog([&] {
        for (int i = 0; i < 1000 && !done; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (done) return;
        std::printf("FAIL: hung for 10 s (the deadlock of run60)\n");
        std::fflush(stdout);
        std::_Exit(1);
    });
    {
        Hold h;
        std::vector<int> got;
        auto take = [&](const std::vector<int>& out) { got.insert(got.end(), out.begin(), out.end()); };
        Check(h.Since() == 0 && h.Release(Busy::Wait, take) == 0, "nothing kept: nothing goes out");
        h.Keep(1, 100);
        h.Keep(2, 200);
        Check(h.Since() == 100, "the age is the oldest one's");
        Check(h.Has([](int i) { return i == 2; }) && !h.Has([](int i) { return i == 3; }), "finds what is kept");
        Check(h.Release(Busy::Wait, take) == 2 && got == std::vector<int>{1, 2}, "all go out, in order");
        Check(h.Since() == 0 && !h.Has([](int) { return true; }), "and are gone after");
    }
    {
        Hold h;
        std::vector<int> got;
        h.Keep(1, 1);
        bool onTheWay = false, leftAlone = false, short_ = false;
        h.Release(Busy::Wait, [&](const std::vector<int>& out) {
            // The issuing itself comes back through the hooks: keep, look and release all return.
            h.Keep(2, 2);
            onTheWay = h.Has([](int i) { return i == 1; });
            leftAlone = h.Release(Busy::Leave, [](const std::vector<int>&) {}) == 0;
            short_ = h.Release(Busy::WaitBriefly, [](const std::vector<int>&) {}) == 0;
            got.insert(got.end(), out.begin(), out.end());
        });
        Check(onTheWay, "one on its way out is still found");
        Check(leftAlone && short_, "a second release meanwhile goes away");
        Check(got == std::vector<int>{1} && h.Since() == 2, "one kept meanwhile waits for the next release");
    }
    {
        Hold h;
        std::mutex queue;  // Direct3D's lock of its queue
        std::atomic<bool> stop{false};
        std::atomic<uint64_t> kept{0}, issued{0};
        auto issue = [&](const std::vector<int>& out) {
            for (size_t i = 0; i < out.size(); ++i) {
                std::lock_guard q(queue);
                issued.fetch_add(1);
            }
        };
        std::thread worker([&] {
            while (!stop) h.Release(Busy::Leave, issue);
        });
        std::thread render([&] {  // ExecuteCommandLists: the queue's lock, then the wait hook
            while (!stop) {
                std::lock_guard q(queue);
                if (h.Has([](int i) { return i < 0; })) h.Release(Busy::WaitBriefly, [](const std::vector<int>&) {});
            }
        });
        std::thread present([&] {
            while (!stop) {
                h.Keep(1, 1);
                kept.fetch_add(1);
                h.Release(Busy::Wait, issue);
            }
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(700));
        stop = true;
        worker.join();
        render.join();
        present.join();
        h.Release(Busy::Wait, issue);
        std::printf("      %llu kept, %llu issued\n", static_cast<unsigned long long>(kept.load()),
                    static_cast<unsigned long long>(issued.load()));
        Check(kept > 0 && kept == issued, "three threads and the queue's lock: no hang, none lost, none twice");
    }
    done = true;
    watchdog.join();
    std::printf(g_failures ? "FAILED: %d\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
