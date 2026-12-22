// Long frames (src/pace/LongFrame.h): the usual times, which part a frame was late at, a second's counts and the
// lines. The frames are made up after run63's `cam:` lines. Run:
//   build\bin\long_frame_selftest.exe
#include <cmath>
#include <cstdio>
#include <string>

#include "pace/LongFrame.h"

using namespace rv::longframe;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(double a, double b, double by) { return std::fabs(a - b) <= by; }
bool Has(const std::string& t, const char* what) { return t.find(what) != std::string::npos; }

// A small deterministic noise source in [-1, 1).
struct Noise {
    uint32_t s = 4711;
    double Next() {
        s = s * 1664525u + 1013904223u;
        return static_cast<double>(s >> 8) / 8388608.0 - 1.0;
    }
};

// A frame in play: our work 0.5 ms, the Present 0.1, a hold, the first list at 2.0, the render thread at 5.0 after the
// hold, the camera at 7.9, the next Present 0.4 after it.
Times Frame(Noise* n, double hold = 0.0) {
    Times t;
    const auto j = [&](double by) { return n ? n->Next() * by : 0.0; };
    t.at[kOurs] = 0.5 + j(0.1);
    t.at[kPresent] = t.at[kOurs] + 0.1;
    t.at[kReleased] = t.at[kPresent] + hold;
    t.at[kFirstList] = 2.0 + j(0.3);
    t.at[kRenderList] = 5.0 + hold + j(0.5);
    t.at[kCamera] = 7.9 + hold + j(0.2);
    t.at[kEnd] = t.at[kCamera] + 0.43;
    return t;
}
// Everything from `m` on comes `by` later.
Times LateFrom(Times t, int m, double by) {
    const double from = t.at[m];
    for (int k = 0; k < kMarks; ++k)
        if (t.at[k] > from || (t.at[k] == from && k >= m)) t.at[k] += by;
    return t;
}
}  // namespace

int main() {
    Noise noise;
    Usual usual;
    for (int i = 0; i < 29; ++i) usual.Learn(Frame(&noise));
    Check(!usual.Ready() && Judge(LateFrom(Frame(nullptr), kCamera, 10), usual).part < 0, "nothing is judged by fewer than 30 frames");
    for (int i = 0; i < 200; ++i) usual.Learn(Frame(&noise));
    Check(Near(usual.At(kEnd), 8.33, 0.2) && Near(usual.At(kRenderList), 5.0, 0.4), "the usual times are learned");

    // ---- Which part ----
    for (int m = 0; m < kMarks; ++m) {
        const Late l = Judge(LateFrom(Frame(nullptr), m, 9.0), usual);
        char what[96];
        std::snprintf(what, sizeof(what), "all from here on 9 ms later: %s", PartName(m));
        Check(l.part == m && Near(l.byMs, 9.0, 0.7) && Near(l.overMs, 9.0, 0.3), what);
    }
    {
        // A little late early on, much later: the bigger step.
        Times t = LateFrom(LateFrom(Frame(nullptr), kRenderList, 1.5), kCamera, 12.0);
        const Late l = Judge(t, usual);
        Check(l.part == kCamera && Near(l.byMs, 12.0, 0.7) && Near(l.overMs, 13.5, 0.3), "the bigger of two steps, not the first");
    }
    {
        // The render thread late by itself, the camera in time, the next Present waits for the render thread.
        Times t = Frame(nullptr);
        t.at[kRenderList] += 8.0;
        t.at[kEnd] += 8.0;
        const Late l = Judge(t, usual);
        Check(l.part == kRenderList && Near(l.byMs, 8.0, 0.7), "a thread late beside the others: the Present after it is not blamed");
    }
    {
        // Not seen: the step goes to the next moment seen.
        Times t = LateFrom(Frame(nullptr), kRenderList, 9.0);
        t.at[kRenderList] = -1;
        Check(Judge(t, usual).part == kCamera, "a moment not seen: the next one seen");
        Times none;
        none.at[kEnd] = 30.0;
        const Late l = Judge(none, usual);
        Check(l.part == kEnd && Near(l.overMs, 21.7, 0.3), "only the Presents seen (a menu, a load)");
    }
    Check(Judge(Frame(nullptr), usual).overMs < 0.3, "a usual frame is not late");

    // ---- Run63, 12:36:47: the headset's period doubled and our hold followed it ----
    {
        Usual u;
        for (int i = 0; i < 100; ++i) u.Learn(Frame(&noise, 0.0));
        int ours = 0;
        for (int i = 0; i < 60; ++i) {
            const Times t = Frame(&noise, 8.3);
            if (t.at[kEnd] > kDefaultMs && Judge(t, u).part == kReleased) ++ours;
            u.Learn(t);
        }
        Check(ours >= 55, "a second at 60 fps because of our hold is said to be our hold");
        for (int i = 0; i < 30; ++i) u.Learn(Frame(&noise, 0.0));
        Check(Near(u.At(kEnd), 8.33, 0.4), "... and forgotten a quarter of a second after it");
    }
    // ---- One frame in ten is 20 ms: the usual time stays; a slower scene is learned ----
    {
        Usual u;
        for (int i = 0; i < 600; ++i) u.Learn(i % 10 ? Frame(&noise) : LateFrom(Frame(&noise), kCamera, 12.0));
        Check(Near(u.At(kEnd), 8.4, 0.35), "single long frames hardly move the usual time");
        Usual first;
        first.Learn(LateFrom(Frame(nullptr), kCamera, 90.0));
        for (int i = 0; i < 40; ++i) first.Learn(Frame(&noise));
        Check(Near(first.At(kEnd), 8.4, 0.6), "begun in a hitch: right within 40 frames");
        for (int i = 0; i < 120; ++i) u.Learn(LateFrom(Frame(&noise), kCamera, 4.0));
        Check(Judge(LateFrom(Frame(nullptr), kCamera, 4.0), u).overMs < 0.6, "a scene at 81 fps is the usual one after 1.5 s");
    }

    // ---- The lines ----
    {
        Record r;
        r.t = LateFrom(Frame(nullptr), kCamera, 13.2);
        r.usualMs = usual.At(kEnd);
        r.late = Judge(r.t, usual);
        r.ran[kPresenter] = {3.1f, 21.5f};
        r.ran[kRender] = {6.0f, 21.4f};
        r.heldMs = 12.8;
        r.faults = 212;
        r.readMb = 4.1;
        const std::string t = FrameText(r, 40.0);
        std::printf("      long: %s\n", t.c_str());
        Check(Has(t, "a frame of 21.5 ms (usually 8.") && Has(t, "the game's camera write, late by 13."), "the line: how long, and what was late");
        Check(Has(t, "camera 21.1") && Has(t, "waited 12.8 ms for a signal WE hold") && !Has(t, "for the GPU"), "... the moments, and our held signal");
        Check(Has(t, "ran: the presenting thread 3.1 of 21.5 ms, the render thread 6.0 of 21.4 ms"), "... who ran, only those known");
        Check(Has(t, "page faults 212, read 4.1 MB, shaders not counted"), "... and the counts");
        r.shadersCounted = true;
        r.shaders = 2;
        r.shaderMs = 31.5;
        Check(Has(FrameText(r, 40.0), "shaders made 2 (31.5 ms)"), "... with the shaders when they are counted");
        r.t.at[kFirstList] = -1;
        Check(Has(FrameText(r, 40.0), "first list -"), "a moment not seen is a dash");

        Second s;
        for (int i = 0; i < 5; ++i) {
            Record x = r;
            x.t = LateFrom(Frame(nullptr), i < 3 ? kCamera : kReleased, 4.0 + i);
            x.late = Judge(x.t, usual);
            x.heldMs = i == 1 ? 5.0 : 0.0;
            x.shaders = i == 2;
            s.Add(x);
        }
        const std::string l = SecondText(s, 1.0, 114, kDefaultMs, 0, 0, 3.2);
        std::printf("      long: %s\n", l.c_str());
        Check(Has(l, "1.0 s, 114 frames, 5 over 11.0 ms, together 30 ms too long (3."), "the second: how many, and the frames they cost");
        Check(Has(l, "late: our hold 2, the game's camera write 3;"), "... by part");
        Check(Has(l, "a signal WE hold 1, for the GPU 0, a shader made 1, many page faults 0, files read 5"), "... by what was counted");
        Check(Has(l, "the worst: 16.3 ms (our hold), 15.3 ms (our hold), 14.3 ms (the game's camera write)"), "... the worst three, the longest first");
        Check(!Has(l, "without a line") && !Has(l, "not looked at") && Has(l, "stamping 3.2 us a frame"), "... and what it cost");
        const std::string more = SecondText(s, 1.0, 114, kDefaultMs, 7, 2, 3.2);
        Check(Has(more, "12 over 11.0 ms") && Has(more, "2 without a line; 7 not looked at"), "long frames without a line of their own are said");
        Check(Has(SecondText(Second{}, 0.0, 0, kDefaultMs, 0, 0, 0.0), "0 frames, 0 over"), "an empty second divides by nothing");
    }

    std::printf("%s: %d failure(s)\n", g_failures ? "FAILED" : "PASSED", g_failures);
    return g_failures ? 1 : 0;
}
