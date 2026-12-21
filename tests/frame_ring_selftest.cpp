// The ring of copies between the game's present and the XR thread, the rate line and the stall
// watch (src/render/FrameRing.h). Run:
//   build\bin\frame_ring_selftest.exe
#include <cstdio>
#include <cstring>

#include "render/FrameRing.h"

using namespace rv::framering;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
}  // namespace

int main() {
    Slot s[kSlots];
    Check(PickWrite(s, kSlots, 0, 0) == 0, "all empty: the first slot");
    Check(PickShow(s, kSlots, 0, 0) == -1, "nothing written: nothing to show");

    s[0].written = 1;
    Check(PickShow(s, kSlots, 0, 0) == -1, "a copy not finished on the GPU: not shown yet");
    Check(PickShow(s, kSlots, 1, 0) == 0, "finished: shown");
    Check(PickShow(s, kSlots, 1, 1) == -1, "already shown: no new image (the screen repeats it)");
    Check(PickWrite(s, kSlots, 1, 0) == 1, "the newest image is kept: an empty slot is written");

    s[1].written = 2;
    s[2].written = 3;
    s[3].written = 4;
    Check(PickShow(s, kSlots, 4, 1) == 3, "the newest finished image wins (older ones are skipped)");
    Check(PickShow(s, kSlots, 3, 1) == 2, "the newest one not finished: the one before it");
    Check(PickWrite(s, kSlots, 4, 0) == 0, "full: the oldest image is written over");

    s[0].reading = true;
    Check(PickWrite(s, kSlots, 4, 0) == 1, "a slot the XR thread is reading is never written");
    s[0].reading = false;
    s[0].readFence = 7;
    Check(PickWrite(s, kSlots, 4, 6) == 1, "its read still on the XR queue: not written");
    Check(PickWrite(s, kSlots, 4, 7) == 0, "its read done: written again");

    Slot busy[kSlots];
    for (int i = 0; i < kSlots; ++i) busy[i].written = static_cast<uint64_t>(i + 1);
    Check(PickWrite(busy, kSlots, 2, 0) == 0, "copies still on the game's queue: only finished slots");
    Check(PickWrite(busy, kSlots, 0, 0) == -1, "no slot free: the image is skipped, never waited for");
    busy[1].recording = true;
    Check(PickShow(busy, kSlots, 4, 0) == 3, "a slot being recorded is never shown");
    busy[3].recording = true;
    Check(PickShow(busy, kSlots, 4, 0) == 2, "...nor its stale image");

    Check(!Due(4999, 0, 5000) && Due(5000, 0, 5000), "the rate line every 5 s");
    Check(PerSecond(450, 5000) == 90.0, "450 frames in 5 s: 90/s");
    Check(PerSecond(1, 0) == 0.0, "no time: 0");

    Check(!Stalled(Stage::Idle, 99999, 0, 1000), "idle is never a stall");
    Check(!Stalled(Stage::EndFrame, 999, 0, 1000), "xrEndFrame under a second: fine");
    Check(Stalled(Stage::EndFrame, 3172, 0, 1000), "xrEndFrame for 3172 ms: a stall (the earlier AC6 project's crash)");
    Check(std::strcmp(StageName(Stage::WaitFrame), "xrWaitFrame") == 0, "the stage's name for the log");

    std::printf("frame_ring_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
