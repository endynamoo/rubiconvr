// What the threads tell one another about each eye's temporal inputs (src/xr/EyeInputsLive.h): a want that runs out, a frame's
// jitter, what a frame was drawn with, and that ring read while it is written over. Run: build\bin\eye_inputs_selftest.exe
#include <cmath>
#include <cstdio>
#include <memory>
#include <thread>

#include "xr/EyeInputsLive.h"

using namespace rv::eyeinputs;
using rv::upscale::Jitter;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
}  // namespace

int main() {
    auto board = std::make_unique<Board>();
    Board& b = *board;
    Jitter j;
    Check(!b.WantsDepth() && !b.WantsJitter() && !b.JitterFor(7, &j), "nothing is wanted at first");
    b.Want(true, true, 18, 1000);
    Check(b.WantsDepth() && b.WantsJitter(), "wanted");
    b.Tick(1500);
    Check(b.WantsDepth(), "half a second later it still is");
    Jitter one, again, next;
    Check(b.JitterFor(41, &one) && b.JitterFor(41, &again) && b.JitterFor(42, &next) && one.x == again.x && one.y == again.y &&
              (one.x != next.x || one.y != next.y),
          "a frame keeps its jitter; the next has another");
    Check(std::fabs(one.x) <= 0.5f && std::fabs(one.y) <= 0.5f && !b.JitterFor(0, &j), "within half a pixel; no frame: none");
    Jitter round;
    Check(b.JitterFor(41 + 18, &round) && round.x == one.x && round.y == one.y, "the sequence comes round after its 18 phases");
    b.Tick(1501);
    Check(!b.WantsDepth() && !b.WantsJitter() && !b.JitterFor(41, &j), "nobody renews it: it ends by itself");
    b.Want(true, false, 0, 2000);
    Check(b.WantsDepth() && !b.JitterFor(41, &j), "the depth without a jitter");
    b.Stop();
    Check(!b.WantsDepth(), "stopped");

    Drawn d;
    Check(!b.Find(100, &d) && !b.Find(0, &d), "a frame nobody noted");
    b.NoteDrawn(100, 0.25f / 1280, -0.5f / 720, -0.0001f, 1.0001f, 2560, 1440);
    Check(b.Find(100, &d) && std::fabs(d.jitter.x - 0.25f) < 1e-4f && std::fabs(d.jitter.y - 0.5f) < 1e-4f && d.lens.b == 1.0001f,
          "what it was drawn with, in pixels right and down");
    b.NoteDrawn(100 + Board::kFrames, 0, 0, -0.0001f, 1.0001f, 2560, 1440);
    Check(!b.Find(100, &d) && b.Find(100 + Board::kFrames, &d) && d.jitter.x == 0.0f, "a later frame takes its place");
    b.NoteDrawn(200, 0, 0, 0, 0, 2560, 1440);
    Check(!b.Find(200, &d), "a depth that is not one: not found");
    b.NoteDrawn(201, 0, 0, -0.0001f, 1.0001f, 0, 0);
    Check(!b.Find(201, &d), "no image size: not noted");
    // Read while another thread writes: never half of one frame and half of another.
    {
        std::atomic<bool> stop{false};
        std::atomic<uint64_t> newest{0};
        std::thread writer([&] {
            for (uint64_t f = 1000; !stop.load(); ++f) {
                const float v = static_cast<float>(f % 97) / 100.0f;
                b.NoteDrawn(f, v / 1280, -v / 720, -0.0001f, 1.0f + v, 2560, 1440);
                newest.store(f);
            }
        });
        uint64_t found = 0, torn = 0;
        for (uint64_t i = 0; i < 3000000; ++i) {
            const uint64_t f = newest.load() - i % (Board::kFrames / 2);  // the oldest are being written over
            if (!b.Find(f, &d)) continue;
            ++found;
            const float v = static_cast<float>(f % 97) / 100.0f;
            torn += std::fabs(d.jitter.x - v) > 1e-3f || std::fabs(d.jitter.y - v) > 1e-3f || std::fabs(d.lens.b - 1 - v) > 1e-3f;
        }
        stop = true;
        writer.join();
        std::printf("      %llu found while written, %llu torn\n", static_cast<unsigned long long>(found), static_cast<unsigned long long>(torn));
        Check(found > 1000 && torn == 0, "read while it is written: whole or not at all");
    }
    // Whose offset it is: what was drawn is what is told, as long as it is one of ours.
    {
        using Whose = Board::Whose;
        auto fresh = std::make_unique<Board>();
        Board& w = *fresh;
        const Jitter own = rv::upscale::JitterOffset(41, 18), before = rv::upscale::JitterOffset(40, 18), far = rv::upscale::JitterOffset(35, 18);
        Check(w.WhoseJitter(41, own, 1000) == Whose::No, "none was ever wanted: none is ours");
        w.Want(true, true, 18, 1000);
        Check(w.WhoseJitter(41, own, 1000) == Whose::Asked && w.WhoseJitter(41, before, 1000) == Whose::Other, "a frame's own, and the frame before's");
        Check(w.WhoseJitter(41, {own.x, -own.y}, 1000) == Whose::Turned && w.WhoseJitter(41, {-own.x, own.y}, 1000) == Whose::Turned, "one with a sign turned");
        Check(w.WhoseJitter(41, far, 1000) == Whose::No && w.WhoseJitter(41, {}, 1000) == Whose::No && w.WhoseJitter(0, own, 1000) == Whose::No,
              "another frame's from long ago, none at all, no frame: not ours");
        w.Want(true, false, 18, 1200);
        Check(w.WhoseJitter(41, own, 1400) == Whose::Asked && w.WhoseJitter(41, own, 1600) == Whose::No,
              "no longer wanted: the frames that were on their way still count, half a second long");
    }
    // Which offset a frame's projections agree on.
    {
        const Offset o[3] = {{0, 0, 40}, {0.0003f, -0.0004f, 900}, {0.0001f, 0.0001f, 3}}, asked{0.0001f, 0.0001f, 0}, other{0.5f, 0, 0};
        Check(PickOffset(o, 3, nullptr) == 1 && PickOffset(o, 0, nullptr) == -1, "the most common one; none: none");
        Check(PickOffset(o, 3, &asked) == 2 && PickOffset(o, 3, &other) == 1, "the one asked for, when it is there");
        const Offset turned{0.0001f, -0.0001f, 0};
        Check(PickOffset(o, 3, &turned) == 2, "... or that one with a sign turned");
    }
    std::printf(g_failures ? "FAILED (%d failure(s))\n" : "all ok\n", g_failures);
    return g_failures ? 1 : 0;
}
