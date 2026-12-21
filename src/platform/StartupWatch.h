#pragma once

// Adapted from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
// src/platform/StartupWatch.h at commit 088f0ed6b (Genkō's docs/STARTUP-HANG.md). Genkō ended the
// watch at its launch stage "first game frame in the headset"; here the mod calls MarkShown() when
// that stage exists (M1 on). Until then the watch ends after giveUpMs.
//
// The start-up watch: a thread of its own that, while the start has not yet shown the game in the
// headset, notices when the log has gone quiet and writes once what every thread of the game is
// doing: which are suspended, who holds the loader lock, and whether a hook's thread freeze is in
// progress. It only reads; it never suspends, waits on or signals the game's threads. The decisions
// are here, with no Windows code, for the self-test (tests/startup_watch_selftest.cpp).

#include <cstdint>
#include <cstdio>

namespace rv::startupwatch {

struct Settings {
    uint64_t quietMs = 10000;   // no log line for this long: a report
    uint64_t giveUpMs = 300000; // the watch ends this long after the start
    uint64_t tickMs = 500;      // how often it looks
};

enum class Act { Wait, Report, Stop };

// One look. `sinceStart`: since the mod was loaded; `sinceLastLog`: since the newest log line;
// `shown`: the start reached the game's first frame in the headset; `reported`: a report was
// written in this quiet stretch already (a new line ends the stretch).
inline Act Decide(const Settings& s, uint64_t sinceStart, uint64_t sinceLastLog, bool shown, bool reported) {
    if (shown || sinceStart >= s.giveUpMs) return Act::Stop;
    if (!reported && sinceLastLog >= s.quietMs) return Act::Report;
    return Act::Wait;
}

// Whether a quiet stretch ended: a line newer than the one the report was written after.
inline bool StretchEnded(uint64_t lastLogTickAtReport, uint64_t lastLogTickNow) {
    return lastLogTickNow != lastLogTickAtReport;
}

// One thread's line. `suspendCount` < 0: not read.
inline int FormatThread(char* out, size_t size, uint32_t tid, long suspendCount, uint64_t startAddress,
                        bool loaderLockOwner, bool freezing) {
    char count[24];
    if (suspendCount < 0) std::snprintf(count, sizeof(count), "?");
    else std::snprintf(count, sizeof(count), "%ld", suspendCount);
    return std::snprintf(out, size, "startup watch:   thread %u: suspended %s, start %016llX%s%s\n", tid, count,
                         static_cast<unsigned long long>(startAddress),
                         loaderLockOwner ? ", HOLDS THE LOADER LOCK" : "",
                         freezing ? ", IN A HOOK'S THREAD FREEZE" : "");
}

// Whether a thread is worth a line: suspended, the loader lock's owner, or the freezing one.
inline bool Notable(long suspendCount, bool loaderLockOwner, bool freezing) {
    return suspendCount > 0 || loaderLockOwner || freezing;
}

// Starts the watch's thread (StartupWatch.cpp); right after the log, before any hook.
void Start();
// The game's first frame is in the headset: the watch ends.
void MarkShown();

}  // namespace rv::startupwatch
