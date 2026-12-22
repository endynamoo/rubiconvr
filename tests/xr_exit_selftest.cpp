// How the XR thread leaves a session (src/xr/XrExit.h, docs/EXIT.md). Run: build\bin\xr_exit_selftest.exe
#include <cstdio>
#include <string>

#include "xr/XrExit.h"

using namespace rv::xrexit;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// The XR loop against a runtime that says STOPPING `stopsAfterMs` after the request (-1: never; -2: the request
// fails), at 90 Hz: what it did, one letter a step (R render, Q request, E empty, X end session, D destroy).
std::string Run(int stopsAfterMs, uint64_t leaveAt, uint64_t* took) {
    Plan p;
    bool running = true;
    uint64_t requestedAt = 0;
    std::string did;
    const auto add = [&](char c) {
        if (did.empty() || did.back() != c) did += c;
    };
    for (uint64_t now = 0; now < 20000; now += 11) {
        if (running && p.requested && stopsAfterMs >= 0 && now - requestedAt >= static_cast<uint64_t>(stopsAfterMs)) {
            running = false;  // STOPPING came with the events: xrEndSession
            add('X');
        }
        switch (p.Next(now >= leaveAt, running, now)) {
            case Step::Render: add('R'); break;
            case Step::Request:
                add('Q');
                requestedAt = now;
                if (stopsAfterMs == -2) p.Refused();
                break;
            case Step::Empty: add('E'); break;
            case Step::Destroy:
                add('D');
                *took = now - leaveAt;
                return did;
        }
    }
    return did + "?";
}
}  // namespace

int main() {
    uint64_t took = 0;
    Check(Run(50, 100, &took) == "RQEXD" && took < 100, "asked, empty frames, ended, destroyed");
    Check(Run(0, 100, &took) == "RQXD" && took < 30, "a runtime that stops at once");
    Check(Run(-1, 100, &took) == "RQED" && took >= kStoppingMs && took < kStoppingMs + 50,
          "a runtime that never says stopping: destroyed after 0.8 s");
    Check(Run(-2, 100, &took) == "RQD" && took < 30, "the request fails (session lost): destroyed at once");

    Plan p;
    Check(p.Next(false, false, 5) == Step::Render && p.Next(false, true, 6) == Step::Render && !p.requested,
          "not leaving: as always, running or not");
    Check(p.Next(true, false, 7) == Step::Destroy && !p.requested, "leaving with no running session: destroyed at once");

    std::printf("xr_exit_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
