// The headset's real rate (src/pace/HeadsetRate.h): the runtime says one thing, the frames it lets through another.
#include <cmath>
#include <cstdio>
#include <random>

#include "pace/HeadsetRate.h"
#include "pace/PaceMath.h"

using rv::pace::HeadsetRate;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
constexpr int64_t kSecond = 1'000'000'000;
int64_t Of(double hz) { return static_cast<int64_t>(1e9 / hz); }
double Hz(int64_t ns) { return ns > 0 ? 1e9 / static_cast<double>(ns) : 0; }

// A headset at `hz`: xrWaitFrame returns near each frame (a late wake now and then), and `missed` of 1000 frames are not taken.
struct Headset {
    HeadsetRate rate;
    std::mt19937 rng{7};
    double at = 1e9, jitterMs = 0.4;
    int missed = 0, changes = 0;
    int64_t period = 0;
    void Run(double hz, double seconds, int64_t claimed) {
        const double T = 1e9 / hz, end = at + seconds * 1e9;
        std::uniform_real_distribution<double> late(0, jitterMs * 1e6);
        while (at < end) {
            at += T;
            if (static_cast<int>(rng() % 1000) < missed) continue;
            const double wake = rng() % 100 == 0 ? 3e6 : 0;  // one in a hundred wakes 3 ms late
            const int64_t now = rate.Step(static_cast<int64_t>(at + late(rng) + wake), claimed);
            if (now != period) ++changes, period = now;
        }
    }
};
}  // namespace

int main() {
    {
        Headset h;  // run80: 72 Hz, "120"
        h.Run(72, 0.3, Of(120));
        Check(h.period == Of(120), "before there is a measure the runtime's word stands");
        h.Run(72, 0.8, Of(120));
        Check(h.period == Of(72), "72 Hz measured within about a second, though the runtime says 120");
        Check(h.rate.Differs(), "and it says that the two differ");
        h.changes = 0;
        h.Run(72, 600, Of(120));
        Check(h.changes == 0 && h.period == Of(72), "ten minutes long it never changes its mind");
    }
    for (const double hz : {60.0, 72.0, 80.0, 90.0, 120.0, 144.0}) {
        Headset h;
        h.missed = 40;
        h.Run(hz, 60, Of(hz));
        char t[128];
        std::snprintf(t, sizeof(t), "%.0f Hz, honestly said, 4 %% missed: the runtime's own period, never another", hz);
        Check(h.period == Of(hz) && h.changes == 1 && !h.rate.Differs(), t);
        Headset w;
        w.missed = 40;
        w.jitterMs = 1.5;
        w.Run(hz, 60, Of(hz == 90 ? 72 : 90));
        std::snprintf(t, sizeof(t), "%.0f Hz, wrongly said, 4 %% missed, late wakes: measured %.2f, with %d changes", hz, Hz(w.period), w.changes);
        Check(w.period == Of(hz) && w.changes == 2, t);
    }
    {
        Headset h;
        h.Run(120, 5, Of(120));
        h.Run(72, 0.4, Of(120));
        const int64_t soon = h.period;
        h.Run(72, 1.2, Of(120));
        Check(soon == Of(120) && h.period == Of(72), "the rate changed in the middle of a game: followed within 1.6 s");
        h.Run(120, 2.0, Of(120));
        Check(h.period == Of(120) && !h.rate.Differs(), "... and back");
        Check(h.changes == 3, "each time in one step");
    }
    {
        Headset h;
        h.Run(72, 3, Of(120));
        h.at += 8e9;  // loading, or the headset taken off
        h.Run(72, 0.2, Of(120));
        Check(h.period == Of(72), "after a stop of 8 s the measured rate still stands");
        h.rate.Reset();
        h.Run(72, 0.2, Of(120));
        Check(h.period == Of(72), "... also when the session begins again");
        h.Run(90, 2, Of(120));
        Check(h.period == Of(90), "... until another is measured");
    }
    for (const int part : {2, 3}) {
        Headset h;  // the runtime lets only every second (third) frame through: that is no slower headset
        h.Run(90, 5, Of(90));
        h.Run(90.0 / part, 60, Of(90));
        Check(h.period == Of(90) && !h.rate.Differs(), part == 2 ? "every second frame of 90 let through: 90 stands, we never follow it down" : "... every third");
        h.Run(90, 5, Of(90));
        Check(h.period == Of(90) && h.changes == 1, "... and nothing changes when it lets all through again");
    }
    {
        HeadsetRate r;  // no beat at all: a runtime that lets frames through as they come
        std::mt19937 rng{3};
        int64_t at = kSecond;
        bool stood = true;
        for (int i = 0; i < 5000; ++i) {
            at += 2'000'000 + static_cast<int64_t>(rng() % 30'000'000);
            stood = stood && r.Step(at, Of(90)) == Of(90);
        }
        Check(stood, "no clean beat: the runtime's word stands");
        HeadsetRate slow;
        at = kSecond;
        for (int i = 0; i < 300; ++i) slow.Step(at += 100'000'000, Of(90));
        Check(slow.Period() == Of(90), "ten frames a second (nothing is shown): no headset's rate, the runtime's word stands");
        HeadsetRate none;
        Check(none.Step(kSecond, 0) == 0 && !none.Differs(), "a runtime that says nothing at first: nothing");
        for (int i = 1; i < 200; ++i) none.Step(kSecond + i * Of(72), 0);
        Check(none.Period() == Of(72), "... then what is measured");
    }
    {
        // What it was for: the grid the game is paced by, at 72 Hz with "120" said. With the runtime's word a pick is up to half a
        // period off that grid all the time; with the measured one it sits on it.
        for (const bool measured : {false, true}) {
            HeadsetRate r;
            rv::pace::PhaseLock lock;
            double worst = 0;
            for (int i = 0; i < 1440; ++i) {
                const int64_t now = kSecond + i * Of(72);
                const int64_t period = r.Step(now, Of(120));
                const int64_t off = lock.Update(now, measured ? period : Of(120));
                if (i > 144) worst = (std::max)(worst, std::fabs(static_cast<double>(off)) / 1e6);
            }
            char t[128];
            std::snprintf(t, sizeof(t), "the pacing's grid %s: the headset's picks up to %.2f ms off it", measured ? "by the measure" : "by the runtime's word", worst);
            Check(measured ? worst < 0.05 : worst > 1.0, t);
        }
    }
    std::printf("headset_rate_selftest: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
