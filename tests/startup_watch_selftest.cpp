// Copied from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
// tests/startup_watch_selftest.cpp at commit 088f0ed6b.
// The start-up watch's decisions (src/platform/StartupWatch.h). Run:
//   build\bin\startup_watch_selftest.exe
#include <cstdio>
#include <cstring>

#include "platform/StartupWatch.h"

using namespace rv::startupwatch;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
}  // namespace

int main() {
    const Settings s;
    Check(Decide(s, 2000, 500, false, false) == Act::Wait, "a busy log: wait");
    Check(Decide(s, 12000, 9999, false, false) == Act::Wait, "quiet just under the limit: wait");
    Check(Decide(s, 12000, 10000, false, false) == Act::Report, "quiet for the limit before the headset: report");
    Check(Decide(s, 60000, 50000, false, true) == Act::Wait, "reported in this quiet stretch: no second report");
    Check(Decide(s, 60000, 50000, true, false) == Act::Stop, "the game shown in the headset: the watch ends");
    Check(Decide(s, s.giveUpMs, 50000, false, false) == Act::Stop, "past the give-up time: the watch ends");
    Check(Decide(s, s.giveUpMs - 1, 50000, false, false) == Act::Report, "just before the give-up time: report");

    Check(!StretchEnded(1234, 1234), "the same newest line: the stretch goes on");
    Check(StretchEnded(1234, 1300), "a newer line: the stretch ended (a later quiet one is reported again)");

    Check(!Notable(0, false, false), "a running thread: no line");
    Check(Notable(1, false, false), "a suspended thread: a line");
    Check(Notable(0, true, false), "the loader lock's owner: a line");
    Check(Notable(0, false, true), "the freezing thread: a line");
    Check(!Notable(-1, false, false), "a count not read: no line on its own");

    char line[256];
    FormatThread(line, sizeof(line), 4242, 2, 0x7FF6B05E1234ull, true, false);
    Check(std::strstr(line, "thread 4242: suspended 2, start 00007FF6B05E1234, HOLDS THE LOADER LOCK\n") != nullptr,
          "a thread's line: id, count, start, the loader lock");
    FormatThread(line, sizeof(line), 7, -1, 0, false, true);
    Check(std::strstr(line, "suspended ?") && std::strstr(line, "IN A HOOK'S THREAD FREEZE"),
          "a count not read and the freezing thread");

    std::printf("startup_watch_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
