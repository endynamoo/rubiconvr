// The `frames:` line (src/pace/FrameTimes.h): the numbers tools/mission_budget.py reads. Run:
//   build\bin\frame_times_selftest.exe
#include "pace/FrameTimes.h"

#include <thread>

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
constexpr int64_t kMs = 1000000;
}  // namespace

int main() {
    using namespace rv::pace;
    {
        FrameTimes t;
        Check(t.Empty(), "nothing yet");
        for (int i = 1; i <= 20; ++i) t.Add({i * kMs, 0});
        t.Add({0, 0});
        const std::string s = t.Take(1.0);
        std::printf("      %s\n", s.c_str());
        Check(s == "1.0 s, 20 frames; ms each: median 11.00, slowest tenth from 19.00, worst 20.00; without our hold: median 11.00, "
                   "slowest tenth from 19.00, worst 20.00; 7 over 13.9 (72 a second)",
              "twenty frames of 1 to 20 ms: the words the tool reads (tests/mission_budget_test.py has the same line)");
        Check(t.Empty(), "the next period starts empty");
    }
    {
        FrameTimes t;
        for (int i = 0; i < 72; ++i) t.Add({14 * kMs, 5 * kMs});
        t.Add({10 * kMs, 11 * kMs});
        const std::string s = t.Take(1.0);
        Check(s.find("ms each: median 14.00") != std::string::npos && s.find("without our hold: median 9.00") != std::string::npos &&
                  s.find("; 0 over 13.9") != std::string::npos,
              "a game held for the headset: only its own time counts against the goal");
    }
    {
        FrameTimes t;
        t.Add({30 * kMs, 0});
        Check(t.Take(1.0).find("median 30.00, slowest tenth from 30.00, worst 30.00") != std::string::npos, "one frame alone");
    }
    {
        FrameRing ring;
        constexpr int kFrames = 200000;
        int64_t next = 1;
        bool good = true;
        std::thread game([&] {
            for (int64_t i = 1; i <= kFrames;)
                if (ring.Put({i, i / 2})) ++i;
                else std::this_thread::yield();
        });
        while (next <= kFrames)
            ring.Take([&](const FrameSpan& f) {
                good = good && f.ns == next && f.heldNs == next / 2;
                ++next;
            });
        game.join();
        Check(good && next == kFrames + 1, "200,000 frames through the ring, in order, none lost");
    }
    std::printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
