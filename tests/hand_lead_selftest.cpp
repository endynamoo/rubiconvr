// The hand taken for the moment its picture lights up (src/xr/HandLead.h, src/xr/HandPose.h BesideHead): which moment, what is
// left of the lead when the hand brakes, and grip, aim and head kept together.
//   build\bin\hand_lead_selftest.exe
#include <cmath>
#include <cstdio>

#include "xr/HandLead.h"
#include "xr/HandPose.h"

using namespace rv::stereo;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
constexpr int64_t kPeriod = 8333333;
constexpr float kSec = 1.0f / 120;
float Cm(Vec3 a, Vec3 b) { return Length(Sub(a, b)) * 100; }
Quat About(Vec3 axis, float rad) {
    const float s = std::sin(rad / 2);
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(rad / 2)};
}

// A reach of 50 cm up in 0.4 s and a stop (the least-jerk path: 2.3 m/s at most), its wrist turning 40 degrees along.
Pose Reach(double t) {
    const double k = std::clamp((t - 0.5) / 0.4, 0.0, 1.0);
    const float s = static_cast<float>(k * k * k * (10 - 15 * k + 6 * k * k));
    return {About({1, 0, 0}, 0.7f * s), {0.2f, 1.0f + 0.5f * s, -0.4f}};
}
// A runtime that guesses straight on from the last 17 ms.
Pose Guess(double now, double ahead) {
    const Pose a = Reach(now - 0.0167), b = Reach(now);
    const float k = static_cast<float>(ahead / 0.0167);
    const Quat d = Mul(b.q, Conjugate(a.q));
    const float half = std::atan2(d.x, d.w) * k;
    return {Mul(Quat{std::sin(half), 0, 0, std::cos(half)}, b.q), Add(b.p, Scale(Sub(b.p, a.p), k))};
}

struct Seen {
    double meanCm = 0, mostCm = 0, pastCm = 0, meanDeg = 0;
};
// Every picture of the reach, shown 3 and 4 headset frames in turn after its head pose: what the eye sees against the real
// hand of that moment. `lead`: headset frames.
Seen Play(double lead, bool brakes) {
    Seen s;
    LeadBrake brake;
    int n = 0;
    for (int i = 0; i < 180; ++i) {
        const double now = i / 120.0, shown = now + (3 + i % 2) / 120.0;
        const Pose here = Reach(now), then = Guess(now, lead / 120.0);
        const LeadShare share = brake.Step(here, 1, kSec);
        const Pose used = brakes ? Led(here, then, share) : then, real = Reach(shown);
        if (now < 0.45 || now > 1.0) continue;
        const double cm = static_cast<double>(Cm(used.p, real.p));
        s.meanCm += cm;
        s.mostCm = std::max(s.mostCm, cm);
        s.pastCm = std::max(s.pastCm, static_cast<double>(used.p.y - 1.5f) * 100);
        s.meanDeg += static_cast<double>(TurnBetween(used.q, real.q)) * 57.29578;
        ++n;
    }
    s.meanCm /= n;
    s.meanDeg /= n;
    return s;
}
void Say(const char* what, const Seen& s) {
    std::printf("      %-34s off %.2f cm on average, %.2f at most, %.2f deg; past the end %.2f cm\n", what, s.meanCm, s.mostCm, s.meanDeg, s.pastCm);
}
}  // namespace

int main() {
    {
        ShownAge a;
        Check(!a.Known(), "nothing shown yet: no measure");
        Check(LeadNs(LeadKind::Auto, 0, a, 3, kPeriod) == 3 * kPeriod, "... and `auto` takes the head pose's own frames");
        for (int i = 0; i < 400; ++i) a.Note(3 + i % 2);
        Check(a.Known() && std::fabs(a.Frames() - 3.5f) < 0.06f && std::fabs(a.Spread() - 0.5f) < 0.06f, "3 and 4 frames in turn: 3.5");
        const float before = a.Frames();
        a.Note(40);
        Check(a.Frames() - before < 0.15f, "one hitch moves it by a seventh of a frame at most");
        a.Note(-1);
        const int64_t lead = LeadNs(LeadKind::Auto, 0, a, 3, kPeriod);
        Check(lead > 28'000'000 && lead < 31'000'000, "auto: that many frames in ns");
        Check(LeadNs(LeadKind::Off, 0, a, 2, kPeriod) == 2 * kPeriod, "off: the head pose's whole frames");
        Check(LeadNs(LeadKind::Fixed, 40, a, 2, kPeriod) == 40'000'000, "a number: that many ms");
        const int64_t later = LeadNs(LeadKind::Auto, 0, a, 3, kPeriod, kPeriod);
        Check(later == lead + kPeriod, "an arm drawn a frame after its camera: a frame more");
        Check(LeadNs(LeadKind::Off, 0, a, 2, kPeriod, kPeriod) == 2 * kPeriod && LeadNs(LeadKind::Fixed, 40, a, 2, kPeriod, kPeriod) == 40'000'000,
              "... but not with `lead off` or a number: those are exact");
        for (int i = 0; i < 400; ++i) a.Note(8);
        Check(LeadNs(LeadKind::Auto, 0, a, 3, kPeriod) == 60'000'000, "never more than 60 ms");
        Check(LeadNs(LeadKind::Auto, 0, a, 3, kPeriod, kPeriod) == 60'000'000, "... with the late arm in it");
        ShownAge slow;
        for (int i = 0; i < 100; ++i) slow.Note(4);
        Check(LeadNs(LeadKind::Auto, 0, slow, 0, kPeriod) == 4 * kPeriod, "the head's pose not ahead (the pacing lost its lock): the hands still are");
    }
    {
        LeadBrake b;
        Pose p;
        LeadShare s;
        for (int i = 0; i < 20; ++i) {
            p.p.x += 0.01f;
            s = b.Step(p, 1, kSec);
        }
        Check(s.place > 0.999f && s.turn > 0.999f, "an even move: all of the lead");
        for (int i = 0; i < 2; ++i) {
            p.p.x += 0.003f;
            s = b.Step(p, 1, kSec);
        }
        Check(s.place < 0.4f && s.turn > 0.999f, "braking hard: a third of it, for the place only");
        for (int i = 0; i < 10; ++i) s = b.Step(p, 1, kSec);
        Check(s.place > 0.999f, "at rest: all of it again (there is none to speak of)");
        float least = 1;
        for (int i = 0; i < 20; ++i) {
            p.p.x += 0.01f * static_cast<float>(1 + (i == 12));
            s = b.Step(p, 1 + (i == 12), kSec);
            least = std::min(least, s.place);
        }
        Check(least > 0.95f, "a headset frame missed in an even move is no braking");
        s = b.Step(p, 0, kSec);
        Check(s.place == 1.0f, "after a pause it begins anew");
    }
    {  // Grip and aim are one controller's.
        const Pose now{About({0, 1, 0}, 0.2f), {0.1f, 1.2f, -0.5f}}, then{About({0, 1, 0}, 0.5f), {0.2f, 1.3f, -0.6f}};
        const Pose inGrip{About({1, 0, 0}, -0.6f), {0.0f, 0.02f, -0.05f}};
        const Pose aim{Mul(then.q, inGrip.q), Add(then.p, Rotate(then.q, inGrip.p))};
        const Pose used = Led(now, then, {0.5f, 0.5f}), usedAim = WithGrip(then, used, aim);
        Check(Cm(ToLocal(used, usedAim.p), inGrip.p) < 1e-3f && TurnBetween(Mul(Conjugate(used.q), usedAim.q), inGrip.q) < 1e-3f, "the aim pose gets the grip's lead");
        Check(std::fabs(TurnBetween(now.q, used.q) - 0.15f) < 1e-3f && Cm(used.p, {0.15f, 1.25f, -0.55f}) < 1e-3f, "half the lead: half the way");
        const Pose all = Led(now, then, {});
        Check(Cm(all.p, then.p) < 1e-4f && TurnBetween(all.q, then.q) < 1e-3f, "all of it: the runtime's own answer");
        const Pose minus{{-then.q.x, -then.q.y, -then.q.z, -then.q.w}, then.p};
        Check(TurnBetween(Led(now, minus, {0.5f, 0.5f}).q, used.q) < 1e-3f, "the short way round");
    }
    {  // The head of the hands' moment against the head the camera was drawn from.
        HandsSnapshot s;
        s.grip[1].p = {0.3f, 1.2f, -0.5f};
        s.aim[1].p = {0.3f, 1.22f, -0.55f};
        s.raw[1] = s.grip[1].p;
        s.head.p = {0.02f, 1.6f, 0};
        Check(BesideHead(&s, {0, 1.6f, 0}) == 0.0f && s.grip[1].p.x == 0.3f, "no head of their moment: left alone");
        s.headValid = 1;
        const Vec3 off = Sub(s.grip[1].p, s.head.p);
        const float moved = BesideHead(&s, {0, 1.6f, 0});
        Check(Cm(s.raw[1], s.grip[1].p) < 1e-4f, "... the runtime's own place too (the arm trace compares them)");
        Check(std::fabs(moved - 0.02f) < 1e-5f && Cm(Sub(s.grip[1].p, {0, 1.6f, 0}), off) < 1e-3f && Cm(Sub(s.aim[1].p, s.grip[1].p), {0, 0.02f, -0.05f}) < 1e-3f,
              "the hand keeps its place from the head: walking does not make it swim");
    }
    {  // The whole of it.
        const Seen none = Play(0, false), three = Play(3, false), measured = Play(3.5, false), braked = Play(3.5, true), far = Play(7, true);
        Say("the pacing out of step (0 frames)", none);
        Say("the head's 3 frames (before)", three);
        Say("measured, 3.5", measured);
        Say("measured, less while braking", braked);
        Say("twice too far", far);
        Check(none.meanCm > 2.5 * braked.meanCm && none.meanDeg > 2 * braked.meanDeg, "the lead takes most of the lag away");
        // (The most it is off comes while the hand speeds up, where the brake does nothing: the same in both.)
        Check(braked.pastCm < 0.5 * measured.pastCm && braked.meanCm < 0.9 * measured.meanCm && braked.mostCm <= measured.mostCm + 1e-6,
              "braking: less past the end of the reach, and nearer on the whole");
        Check(far.meanCm > braked.meanCm, "too much lead is worse again");
    }
    std::printf("hand_lead_selftest: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
