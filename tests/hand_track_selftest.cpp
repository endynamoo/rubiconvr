// A controller out of the cameras' sight (src/xr/HandTrack.h): held, not slid away, and back without a jump. The slide is
// run68's, 15:20:36: about 40 cm in 1.2 s, then back in one frame.
//   build\bin\hand_track_selftest.exe
#include <cmath>
#include <cstdio>
#include <vector>

#include "xr/HandTrack.h"

using namespace rv::stereo;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
constexpr float kDt = 1.0f / 120;
float Cm(Vec3 a, Vec3 b) { return Length(Sub(a, b)) * 100; }

struct Rig {
    HandTrack t;
    HandTrackConfig c;
    Vec3 head{0, 1.6f, 0}, real{0.05f, 1.5f, -0.44f}, slide{};
    Vec3 out{}, aim{};
    float jump = 0;  // cm, the most between two frames
    bool first = true;
    HandTrack::Lost told;
    void Step(bool seen, bool valid = true) {
        Pose g, a;
        g.p = Add(real, slide);
        a.p = Add(g.p, {0, 0.02f, -0.05f});
        a.q = {0, 0.1f, 0, 0.995f};
        const HandTrack::Lost l = t.Step(valid, seen, head, kDt, c, &g, &a);
        if (l.told) told = l;
        if (!first) jump = std::max(jump, Cm(g.p, out));
        first = false;
        out = g.p;
        aim = a.p;
    }
    void Seen(float s) {
        slide = {};
        for (int i = 0; i < s / kDt; ++i) Step(true);
    }
    // Out of sight for `s`, the guess going off by `cm` to the left and down by the end.
    void Blind(float s, float cm) {
        const int n = static_cast<int>(s / kDt);
        for (int i = 1; i <= n; ++i) {
            const float k = cm / 100 * static_cast<float>(i) / static_cast<float>(n);
            slide = {-0.94f * k, -0.34f * k, 0};
            Step(false);
        }
    }
};
}  // namespace

int main() {
    {
        Rig r;
        r.Seen(1);
        Check(Cm(r.out, r.real) < 1e-3f, "seen: where the runtime has it");
        r.jump = 0;
        r.Blind(1.2f, 41);
        std::printf("      after 1.2 s out of sight: the guess is %.0f cm off, the hand %.1f cm\n", Length(r.slide) * 100, Cm(r.out, r.real));
        Check(Cm(r.out, r.real) < 6, "run68's slide: the hand stays where it was");
        Check(Cm(r.aim, Add(r.out, {0, 0.02f, -0.05f})) < 1e-3f, "... and the aim's place with it");
        r.Seen(0.3f);  // the runtime has the real place again at once
        std::printf("      seen again: the most it moved in a frame %.1f cm (the guess: 41)\n", r.jump);
        Check(r.jump < 1.5f && Cm(r.out, r.real) < 0.2f, "seen again: back at its place, without a jump");
        Check(r.told.told && r.told.seconds > 1.1f && r.told.guessCm > 30 && r.told.realCm < 6, "... and told, with how far the guess had gone");
    }
    {
        Rig r;
        r.c.hold = false;
        r.Seen(1);
        r.Blind(1.2f, 41);
        Check(Cm(r.out, r.real) > 40, "hold off: as the headset guesses it (what run68 showed)");
    }
    {  // A swing: the hand goes 60 cm in 0.1 s out of the picture and comes back into it.
        Rig r;
        r.Seen(1);
        float worst = 0;
        for (int i = 1; i <= 12; ++i) {
            r.real.x = 0.05f + 0.6f * static_cast<float>(i) / 12;
            r.Step(i < 3 || i > 11);
            worst = std::max(worst, Cm(r.out, r.real));
        }
        Check(worst < 1e-3f, "a quick swing out of sight for 0.08 s: followed all the way");
        Check(!r.told.told, "... and nothing told");
    }
    {  // It really moved while it was held.
        Rig r;
        r.Seen(1);
        r.Blind(0.5f, 10);
        r.real = Add(r.real, {0.3f, 0, 0});
        r.slide = {};
        r.jump = 0;
        r.Step(true);
        const float first = r.jump;
        r.Seen(0.2f);
        Check(first < 7 && Cm(r.out, r.real) < 1, "back 30 cm from there: eased to it within 0.2 s");
    }
    {  // The player walks and leans meanwhile.
        Rig r;
        r.Seen(1);
        r.Blind(0.3f, 5);
        const Vec3 off = Sub(r.out, r.head);
        r.head = Add(r.head, {0.4f, -0.1f, 0.2f});
        r.Step(false);
        Check(Cm(Sub(r.out, r.head), off) < 1e-3f, "held: it goes along with the head");
    }
    {  // A runtime that never says so.
        Rig r;
        for (int i = 0; i < 600; ++i) {
            r.real.x += 0.001f;
            r.Step(false);
        }
        Check(Cm(r.out, r.real) < 1e-3f && !r.t.Sure(), "a runtime that never says `tracked`: nothing is held");
    }
    {  // Gone and there again.
        Rig r;
        r.Seen(1);
        r.Blind(0.5f, 20);
        r.Step(false, false);
        r.slide = {};
        r.Step(true);
        Check(Cm(r.out, r.real) < 1e-3f, "switched off and on: it begins anew");
    }
    {
        std::string bad;
        const HandTrackConfig d = ParseHandTrack("", &bad), c = ParseHandTrack("\xEF\xBB\xBF# hands\r\nhold off\r\ntrace\r\ngrace 0.3 # longer\r\nback 0\r\nfoo\r\ngrace -1\r\n", &bad);
        Check(d.hold && !d.trace, "words: none: held, no trace");
        Check(!c.hold && c.trace && std::fabs(c.grace - 0.3f) < 1e-6f && c.back == 0 && bad == "foo; grace", "words: all of them, and what is not one");
    }
    std::printf("hand_track_selftest: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
