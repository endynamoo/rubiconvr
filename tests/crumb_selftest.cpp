// The breadcrumb (src/common/Crumb.h) and how a run is judged from it (src/launcher/RunRecord.h). Run:
//   build\bin\crumb_selftest.exe
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>

#include "common/Crumb.h"
#include "launcher/RunRecord.h"

using namespace rv;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

run::Facts Ended(uint32_t code, uint64_t quietMs = 20) {
    run::Facts f;
    f.ended = true, f.exitCode = code, f.ranMs = 720000, f.quietMs = quietMs;
    f.seen.there = f.seen.readable = true;
    f.seen.frames = 5000;
    f.seen.sceneOn = true, f.seen.scene = static_cast<uint32_t>(director::State::Play);
    return f;
}
}  // namespace

int main() {
    Check(!crumb::Look(crumb::Here()).there, "nothing written: nothing seen");
    crumb::Line("first\n", 6);
    auto shared = std::make_unique<crumb::Box>();
    crumb::Use(shared.get(), 4711);
    crumb::Line("second\n", 7);
    Check(crumb::LastLines(*shared) == "first\nsecond\n", "the shared piece takes the log's first lines along");
    Check(crumb::Look(*shared).readable, "and is readable");

    // 90 seconds of 50 frames, one of them long, then 5 s of nothing, then one frame.
    uint64_t us = 1000000000;
    for (int s = 0; s < 90; ++s) {
        for (int i = 0; i < 50; ++i) crumb::Frame(us / 1000, us), us += i == 7 && s == 80 ? 70000 : 19000;
        us = (us / 1000000 + 1) * 1000000;
    }
    std::string minute = crumb::LastMinute(*shared);
    Check(minute.find("50/70") != std::string::npos, "the last minute: a second's frames and its longest");
    us += 5000000;
    crumb::Frame(us / 1000, us);
    minute = crumb::LastMinute(*shared);
    Check(minute.size() > 20 && minute.find("0/0 0/0 0/0 0/0 0/0 1/") != std::string::npos, "seconds without a frame are 0, not old numbers");
    Check(crumb::Look(*shared).frames == 4501, "every frame counted");

    std::string line(100, 'x');
    line += '\n';
    for (int i = 0; i < 2000; ++i) crumb::Line(line.data(), line.size());
    crumb::Line("the end\n", 8);
    const std::string tail = crumb::LastLines(*shared);
    Check(tail.size() <= crumb::kTail && tail.size() > crumb::kTail - 120, "the ring is full");
    Check(tail.compare(0, 101, line) == 0 && tail.ends_with("x\nthe end\n"), "whole lines only, the newest last");
    const std::string huge(crumb::kTail * 2, 'y');
    crumb::Line(huge.data(), huge.size());
    Check(crumb::LastLines(*shared).empty(), "one endless line: nothing whole, nothing broken");
    shared->version = 99;
    Check(crumb::Look(*shared).there && !crumb::Look(*shared).readable, "another layout is said, not read");
    shared->version = crumb::kVersion;

    // What it costs a frame: the frame's note and its ten steps.
    const auto from = std::chrono::steady_clock::now();
    for (int i = 0; i < 200000; ++i) {
        crumb::Frame(us / 1000, us), us += 13900;
        for (uint32_t p = 1; p <= 10; ++p) crumb::At(static_cast<crumb::Place>(p % 10));
    }
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - from).count() / 200000;
    std::printf("      a frame's notes cost %.0f ns\n", ns);
    Check(ns < 5000, "a frame's notes cost well under a hundredth of a millisecond");

    using run::End;
    run::Facts f = Ended(0);
    f.ended = false;
    Check(run::Judge(f) == End::Running, "still running");
    f = Ended(0, 19200), f.seen.closeAsked = f.seen.windowGone = f.seen.exitCalled = f.seen.detached = true;
    Check(run::Judge(f) == End::Closed && !run::Bad(End::Closed), "run 78: asked to close, no picture for 19 s, exit 0: closed, no crash");
    f = Ended(0), f.seen.windowGone = f.seen.exitCalled = f.seen.detached = true;
    Check(run::Judge(f) == End::ClosedItself, "in play, nobody asked, exit 0: closed by itself");
    f.seen.scene = static_cast<uint32_t>(director::State::Briefing);
    Check(run::Judge(f) == End::Closed, "the same from the menus: closed");
    f.seen.deviceLost = 0x887A0006;
    Check(run::Judge(f) == End::ClosedItself && run::Says(End::ClosedItself, f).find("driver gave up") != std::string::npos, "with the graphics card gone: by itself, and said");
    Check(run::Judge(Ended(0xC0000005)) == End::Crashed, "an access violation: crashed");
    Check(run::Judge(Ended(0xE06D7363)) == End::Crashed, "a C++ exception: crashed");
    f = Ended(0xC0000005), f.seen.exitCalled = true;
    Check(run::Judge(f) == End::CrashedClosing && run::Bad(End::CrashedClosing), "the same after ExitProcess: crashed while closing");
    Check(run::Judge(Ended(1, 45000)) == End::Froze, "no picture for 45 s, then ended: froze");
    Check(run::Judge(Ended(1)) == End::Stopped && run::Judge(Ended(0xFFFFFFFF)) == End::Stopped, "gone at once with 1 or -1: ended suddenly");
    f = Ended(1), f.seen.closeAsked = true;
    Check(run::Judge(f) == End::StoppedClosing && !run::Bad(End::StoppedClosing), "run 71: ended a second after the close: no crash");
    f = Ended(0), f.seen = {};
    Check(run::Judge(f) == End::NoMod, "the mod never wrote: said");
    f = Ended(0), f.seen.frames = 0;
    Check(run::Judge(f) == End::NoPicture, "no frame at all: said");
    const uint32_t ended = f.exitCode;
    f.exitCode = run::kRefusedExit;
    Check(run::Judge(f) == End::Closed && !run::Bad(run::Judge(f)), "... but the launcher itself closed it before it ran: nothing to report");
    f.exitCode = ended;
    Check(run::Says(End::Crashed, Ended(0xC0000005)) == "The game crashed after 12 minutes.", "the sentence");
    crumb::Seen black;
    black.readable = true, black.xrState = 5, black.xrFrames = 900;
    Check(run::HeadsetSays(black) == "focused, 900 frames sent, 0 with a picture", "a black headset");

    const run::Record r = run::Parse("rubicon run 1\r\nverdict: crashed\r\nsays: a: b\r\n--- the log's last lines\r\n[1] x: y\r\n");
    Check(r.Get("verdict") == "crashed" && r.Get("says") == "a: b" && r.lines == "[1] x: y\r\n", "the record reads back");
    Check(run::Parse("something else\nverdict: crashed\n").values.empty(), "another file is not taken for one");

    std::printf("crumb_selftest: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
