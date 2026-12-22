// M2 P1: when the probe records (src/probe/BurstClock.h). Run:
//   build\bin\ns_burst_selftest.exe
#include <cmath>
#include <cstdio>

#include "probe/BurstClock.h"

using namespace rv::nsprobe;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
}  // namespace

int main() {
    BurstClock c;
    Check(c.OnPresent(0, false) == BurstAction::None, "nothing at the first frame");
    Check(c.OnPresent(19999, false) == BurstAction::None, "nothing before 20 s");
    Check(c.OnPresent(20000, false) == BurstAction::Start && c.Recording() && c.LastWasAuto(), "the auto burst at 20 s");
    Check(c.OnPresent(20008, false) == BurstAction::NextFrame && c.Frame() == 1, "frame 1");
    Check(c.OnPresent(20016, false) == BurstAction::NextFrame && c.Frame() == 2, "frame 2");
    Check(c.OnPresent(20024, false) == BurstAction::Stop && !c.Recording(), "stops after 3 frames");
    Check(c.OnPresent(30000, false) == BurstAction::None, "the auto burst only once");

    c.Request();
    Check(c.OnPresent(31000, true) == BurstAction::None && c.Requested(), "a request waits while the last is written");
    Check(c.OnPresent(31008, false) == BurstAction::Start && !c.LastWasAuto() && !c.Requested(),
          "then starts at the next frame");
    c.Request();  // during the recording
    c.OnPresent(31016, false);
    c.OnPresent(31024, false);
    Check(c.OnPresent(31032, false) == BurstAction::Stop, "a request does not lengthen a burst");
    Check(c.OnPresent(31040, false) == BurstAction::Start, "it starts the next one");
    Check(c.Bursts() == 3, "three bursts counted");

    BurstClock busy;
    Check(busy.OnPresent(25000, true) == BurstAction::None, "the auto burst waits while busy");
    Check(busy.OnPresent(25008, false) == BurstAction::Start, "and starts once free");

    const Rates r = RatesOver(1200, 4800, 36000, 10000);
    Check(std::fabs(r.presentsPerSecond - 120.0) < 1e-9 && std::fabs(r.eclPerPresent - 4.0) < 1e-9 &&
              std::fabs(r.listsPerPresent - 30.0) < 1e-9,
          "the 10 s rates");
    const Rates z = RatesOver(0, 5, 5, 0);
    Check(z.presentsPerSecond == 0 && z.eclPerPresent == 0, "no presents: zeros");

    std::printf("ns_burst_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
