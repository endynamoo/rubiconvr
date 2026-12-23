// A controller out of the cameras' sight (src/xr/HandTrack.h): followed as the headset guesses it and back without a jump; with
// `hold on` held, not slid away. The slide is run68's, 15:20:36: about 40 cm in 1.2 s, then back in one frame. The other one is
// run70's, 15:46:06: the headset, just put on, gave the left hand's old place for 1.13 s, then its real one 57 cm away.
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
    {  // One to one: a hand that moves out of sight is never made to stand still.
        Rig r;
        r.Seen(1);
        float worst = 0;
        for (int i = 0; i < 120; ++i) {  // 67 cm in a second, the guess right all the way
            r.real.x += 0.0056f;
            r.Step(false);
            worst = std::max(worst, Cm(r.out, r.real));
        }
        r.jump = 0;
        r.Seen(0.1f);
        Check(worst < 1e-3f && r.jump < 0.6f && Cm(r.out, r.real) < 0.1f, "moving out of sight: where the headset has it, all the way and back into sight");
        Check(r.told.jumpCm < 1, "... with no jump to speak of");
    }
    {  // Run70's: the headset gives the old place for 1.13 s, then the real one, 57 cm away; the hand is on the move by then.
        Rig r;
        r.Seen(1);
        for (int i = 0; i < 136; ++i) r.Step(false);
        r.real = Add(r.real, {0.2f, 0.22f, 0.48f});
        r.jump = 0;
        for (int i = 0; i < 24; ++i) {
            r.real.y += 0.005f;
            r.Step(true);
        }
        Check(r.jump < 11 && Cm(r.out, r.real) < 1.2f, "run70's wake-up: 57 cm eased within 0.2 s, on top of the hand's own way");
        Check(r.told.told && r.told.jumpCm > 50, "... and told");
    }
    {  // Run68's slide, followed: off with the guess, back without a jump.
        Rig r;
        r.Seen(1);
        r.Blind(1.2f, 41);
        Check(Cm(r.out, Add(r.real, r.slide)) < 1e-3f, "run68's slide: as the headset guesses it");
        r.jump = 0;
        r.Seen(0.3f);
        std::printf("      seen again: the most it moved in a frame %.1f cm (the guess was 41 cm off)\n", r.jump);
        Check(r.jump < 7 && Cm(r.out, r.real) < 0.2f, "... seen again: eased to its place");
        Check(r.told.told && !r.told.held && r.told.jumpCm > 38 && r.told.seconds > 1.1f, "... and told");
        const Vec3 before = r.out;
        for (int i = 0; i < 12; ++i) {
            r.real.y += 0.01f;
            r.Step(true);
        }
        Check(std::fabs(r.out.y - before.y - 0.12f) < 2e-3f, "... and one to one again");
    }
    {
        Rig r;
        r.c.hold = true;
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
    {  // A swing: the hand goes 60 cm in 0.1 s out of the picture and comes back into it.
        Rig r;
        r.c.hold = true;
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
        r.c.hold = true;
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
        r.c.hold = true;
        r.Seen(1);
        r.Blind(0.3f, 5);
        const Vec3 off = Sub(r.out, r.head);
        r.head = Add(r.head, {0.4f, -0.1f, 0.2f});
        r.Step(false);
        Check(Cm(Sub(r.out, r.head), off) < 1e-3f, "held: it goes along with the head");
    }
    {  // A runtime that never says so.
        Rig r;
        r.c.hold = true;
        for (int i = 0; i < 600; ++i) {
            r.real.x += 0.001f;
            r.Step(false);
        }
        Check(Cm(r.out, r.real) < 1e-3f && !r.t.Sure(), "a runtime that never says `tracked`: nothing is held");
    }
    {  // Gone and there again.
        Rig r;
        r.c.hold = true;
        r.Seen(1);
        r.Blind(0.5f, 20);
        r.Step(false, false);
        r.slide = {};
        r.Step(true);
        Check(Cm(r.out, r.real) < 1e-3f, "switched off and on: it begins anew");
    }
    {
        std::string bad;
        const HandTrackConfig d = ParseHandTrack("", &bad),
                              c = ParseHandTrack("\xEF\xBB\xBF# hands\r\nhold on\r\ntrace\r\ngrace 0.3 # longer\r\nback 0\r\nfoo\r\ngrace -1\r\n", &bad);
        Check(!d.hold && !d.trace && d.lead == LeadKind::Auto && d.brake, "words: none: not held, the lead measured, no trace");
        Check(c.hold && c.trace && std::fabs(c.grace - 0.3f) < 1e-6f && c.back == 0 && bad == "foo; grace", "words: all of them, and what is not one");
        bad.clear();
        const HandTrackConfig off = ParseHandTrack("lead off\nbrake off", &bad), ms = ParseHandTrack("lead 33.5\n", &bad),
                              back = ParseHandTrack("lead 20\nlead auto", &bad);
        Check(off.lead == LeadKind::Off && !off.brake && ms.lead == LeadKind::Fixed && std::fabs(ms.leadMs - 33.5f) < 1e-4f && back.lead == LeadKind::Auto && bad.empty(),
              "words: lead off, a number, auto");
        const HandTrackConfig l0 = ParseHandTrack("late off", &bad), l1 = ParseHandTrack("late 12.5", &bad), l2 = ParseHandTrack("late 5\nlate auto", &bad);
        Check(d.lateMs < 0 && l0.lateMs == 0 && std::fabs(l1.lateMs - 12.5f) < 1e-4f && l2.lateMs < 0 && bad.empty(), "words: late off, a number, auto");
        bad.clear();
        Check(d.stickDpad && !ParseHandTrack("stick_dpad off", &bad).stickDpad && ParseHandTrack("stick_dpad on", &bad).stickDpad && bad.empty() &&
                  ParseHandTrack("stick_dpad", &bad).stickDpad && bad == "stick_dpad",
              "words: the right stick's D-pad, on unless it says off");
        bad.clear();
        Check(ParseHandTrack("lead 61\nlead\nlead -5", &bad).lead == LeadKind::Auto && bad == "lead; lead; lead", "words: no lead past 60 ms");
    }
    std::printf("hand_track_selftest: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
