// Long frames' Windows side (src/render/LongFrameLive.cpp) with real threads and a real clock, without the game: the
// stamps, the ring, the writer's lines, the processor time, and what it costs. About 4 s. Run:
//   build\bin\long_frame_live_selftest.exe
#include <windows.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "render/LongFrameLive.h"

namespace {
std::mutex g_mutex;
std::vector<std::string> g_lines;
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
}  // namespace

namespace rv {
// The log, kept.
void Log(_Printf_format_string_ const char* format, ...) {
    char t[2048];
    va_list a;
    va_start(a, format);
    std::vsnprintf(t, sizeof(t), format, a);
    va_end(a);
    std::lock_guard lock(g_mutex);
    g_lines.push_back(t);
}
}  // namespace rv

using namespace rv::longframe;

namespace {
double PerMs() {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return static_cast<double>(f.QuadPart) / 1000.0;
}
void Spin(double ms) {
    const int64_t until = live::Ticks() + static_cast<int64_t>(ms * PerMs());
    while (live::Ticks() < until) YieldProcessor();
}
// The lines with `what` in them.
std::vector<std::string> With(const char* what) {
    std::lock_guard lock(g_mutex);
    std::vector<std::string> v;
    for (const std::string& l : g_lines)
        if (l.find(what) != std::string::npos) v.push_back(l);
    return v;
}
bool Has(const std::vector<std::string>& v, const char* what) {
    return std::any_of(v.begin(), v.end(), [&](const std::string& l) { return l.find(what) != std::string::npos; });
}
// "ran: the presenting thread X of Y ms" -> X / Y; negative: not there.
double Share(const std::string& line, const char* who) {
    const size_t at = line.find(who);
    double x = 0, y = 0;
    if (at == std::string::npos || sscanf_s(line.c_str() + at + std::string(who).size(), " %lf of %lf", &x, &y) != 2 || y <= 0) return -1;
    return x / y;
}

enum class Kind { Usual, Sleeps, Reads, Holds };
// One frame of about 4 ms; a long one is 25 ms more: asleep, reading a fence we hold, or in our hold.
void OneFrame(Kind kind) {
    rv::longframe::FrameStart();
    Stamp(kOurs);
    Stamp(kPresent);
    if (kind == Kind::Holds) Sleep(25);
    Stamp(kReleased);
    Spin(1.0);
    std::thread([] { Stamp(kRenderList); }).join();
    Spin(1.0);
    if (kind == Kind::Sleeps) Sleep(25);
    if (kind == Kind::Reads) {
        const int64_t until = live::Ticks() + static_cast<int64_t>(25.0 * PerMs());
        while (live::Ticks() < until) FenceRead(true, true);
    }
    Stamp(kCamera);
    Stamp(kCamera);  // the game writes it three times: the first counts
    Spin(1.5);
}
}  // namespace

int main() {
    // Off: nothing.
    for (int i = 0; i < 50; ++i) OneFrame(Kind::Usual);
    Check(g_lines.empty() && !On(), "without the word: no line, off");

    Configure(15.0);
    Configure(15.0);
    Check(On() && With("long: ON").size() == 1, "on, said once");
    for (int i = 0; i < 60; ++i) OneFrame(Kind::Usual);
    OneFrame(Kind::Sleeps);
    for (int i = 0; i < 10; ++i) OneFrame(Kind::Usual);
    OneFrame(Kind::Reads);
    for (int i = 0; i < 10; ++i) OneFrame(Kind::Usual);
    OneFrame(Kind::Holds);
    ShaderMade(static_cast<int64_t>(3.0 * PerMs()));
    for (int i = 0; i < 300; ++i) OneFrame(Kind::Usual);

    const auto frames = With("long: a frame of");
    for (const std::string& l : frames) std::printf("      %s\n", l.c_str());
    // The machine may be busy with other things: other long frames may be there too, these three must be.
    std::string slept, read, held;
    for (const std::string& l : frames) {
        if (l.find("signal WE hold") != std::string::npos) read = l;
        else if (l.find(": our hold, late by") != std::string::npos) held = l;
        else if (l.find("camera write, late by") != std::string::npos && slept.empty()) slept = l;
    }
    Check(!slept.empty() && Share(slept, "the presenting thread") >= 0 && Share(slept, "the presenting thread") < 0.6,
          "asleep before the camera: said so, and the thread hardly ran");
    Check(!read.empty() && read.find("camera write, late by") != std::string::npos && Share(read, "the presenting thread") > 0.6,
          "reading a held fence: the camera late, our signal named, and the thread ran");
    double waited = 0;
    const size_t at = read.find("waited ");
    if (at != std::string::npos) sscanf_s(read.c_str() + at, "waited %lf", &waited);
    Check(waited > 20.0 && waited < 40.0, "... and how long it read");
    Check(!held.empty(), "our hold: said so");
    const auto seconds = With(" over 15.0 ms, together");
    for (const std::string& l : seconds) std::printf("      %s\n", l.c_str());
    Check(!seconds.empty() && Has(seconds, "the worst: ") && Has(seconds, "stamping "), "the second's line");
    Check(With("the presenting thread is").size() == 1, "the threads are said once");

    // What it costs on the presenting thread.
    double least = 1e9;
    for (int round = 0; round < 20; ++round) {
        const int64_t from = live::Ticks();
        for (int i = 0; i < 100; ++i) rv::longframe::FrameStart();
        least = (std::min)(least, static_cast<double>(live::Ticks() - from) / PerMs() * 1000.0 / 100.0);
    }
    std::printf("      a frame's start: %.2f us\n", least);
    Check(least < 50.0, "far under a hundredth of a frame");

    Configure(0.0);
    Check(!On() && With("long: OFF").size() == 1, "off again");
    Sleep(300);
    const size_t before = With("long:").size();
    for (int i = 0; i < 5; ++i) OneFrame(Kind::Sleeps);
    Sleep(200);
    Check(With("long:").size() == before, "... and silent");
    Configure(15.0);
    for (int i = 0; i < 40; ++i) OneFrame(Kind::Usual);
    const size_t had = With("long: a frame of").size();
    OneFrame(Kind::Sleeps);
    for (int i = 0; i < 60; ++i) OneFrame(Kind::Usual);
    Check(With("long: a frame of").size() > had, "on once more: it starts afresh");
    Configure(0.0);
    Sleep(250);

    std::printf("%s: %d failure(s)\n", g_failures ? "FAILED" : "PASSED", g_failures);
    return g_failures ? 1 : 0;
}
