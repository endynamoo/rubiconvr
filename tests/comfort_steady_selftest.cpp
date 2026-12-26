// The camera's own movement (docs/COMFORT.md): the eye's soft seat (src/comfort/SteadyEye.h), the push in the hands (SteadyRumble.h) and the button
// before the push (SteadyExpect.h). The flights and the landings are the owner's own. Run: build\\bin\\comfort_steady_selftest.exe
//      --csv <file>   the landings as rows: which, seconds, the AC's height, the eye over its place
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

#include "comfort/MotionLevel.h"
#include "comfort/SteadyExpect.h"
#include "comfort/SteadyEye.h"
#include "comfort/SteadyRumble.h"
#include "comfort_landings.h"
#include "sound/Hands.h"

using namespace rv::comfort;

namespace {

int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    g_failures += ok ? 0 : 1;
}

struct Frame {
    double at, dt;
    V3 ac;
};
template <size_t N>
std::vector<Frame> Flown(const flights::Step (&steps)[N], double standsAfter = 0) {
    std::vector<Frame> f{{50, 0, {900, 60, -400}}};
    for (const flights::Step& s : steps) {
        const Frame& b = f.back();
        const double dt = s.ms10 * 1e-4;
        f.push_back({b.at + dt, dt, {b.ac.x + s.x * 0.001f, b.ac.y + s.y * 0.001f, b.ac.z + s.z * 0.001f}});
    }
    for (double t = 0; t < standsAfter; t += 1.0 / 72) f.push_back({f.back().at + 1.0 / 72, 1.0 / 72, f.back().ac});
    return f;
}

struct Ride {
    std::vector<float> off;
    float hardestAc = 0, hardestEye = 0;  // the most the speed up or down changes from one frame to the next, m/s: without, and with `steady`
    float low = 0, high = 0;
};
Ride Sit(const std::vector<Frame>& f) {
    SteadyEye eye;
    Ride r;
    float beat = 0, was = 0, wasEye = 0;
    for (size_t i = 0; i < f.size(); ++i) {
        r.off.push_back(eye.Step(f[i].at, f[i].ac));
        r.low = std::min(r.low, r.off[i]);
        r.high = std::max(r.high, r.off[i]);
        if (!i) continue;
        const float dt = static_cast<float>(f[i].dt);
        beat = beat > 0 ? beat + (std::clamp(dt, beat * 0.5f, beat * 2) - beat) / 16 : dt;
        // A long frame holds more than one of the game's steps: its speed is by its own time.
        const float over = dt > beat * 1.6f ? dt : beat, up = (f[i].ac.y - f[i - 1].ac.y) / over, upEye = up + (r.off[i] - r.off[i - 1]) / over;
        if (i > 1) {
            r.hardestAc = std::max(r.hardestAc, std::fabs(up - was));
            r.hardestEye = std::max(r.hardestEye, std::fabs(upEye - wasEye));
        }
        was = up;
        wasEye = upEye;
    }
    return r;
}

// `count` frames of `dt` at an even speed.
std::vector<Frame> Even(V3 speed, int count, double dt, double uneven = 0) {
    std::vector<Frame> f{{10, 0, {0, 100, 0}}};
    for (int i = 1; i <= count; ++i) {
        const V3 p{speed.x * static_cast<float>(i * dt), 100 + speed.y * static_cast<float>(i * dt), speed.z * static_cast<float>(i * dt)};
        // The game goes on by its own evened time; when we look is another matter.
        const double at = 10 + i * dt + uneven * std::sin(i * 2.4);
        f.push_back({at, at - f.back().at, p});
    }
    return f;
}

void Eye() {
    std::printf("-- the eye's soft seat\n");
    char line[200];
    // `fall`, `dt`: from this speed an even braking over all the room there is, from the upper limit to the lower one, changes the speed by so much a frame.
    // No camera that stays within the limit can do better.
    const auto best = [](float fall, float dt) { return fall * fall / (4 * SteadyEye::kLimit) * dt; };
    const auto land = [&](const char* name, const std::vector<Frame>& f, float least, float most) {
        const Ride r = Sit(f);
        std::snprintf(line, sizeof(line), "%s: the hardest change in one frame %.1f m/s (allowed %.1f), was %.1f; the eye %.2f to %.2f m off its place", name, r.hardestEye, most, r.hardestAc,
                      r.low, r.high);
        Check(r.hardestAc > least && r.hardestEye < most && most < r.hardestAc, line);
        Check(r.low >= -SteadyEye::kLimit && r.high <= SteadyEye::kLimit, "... never past its limit");
        Check(r.off.back() == 0, "... and home again, to the bit");
        return r;
    };
    const std::vector<Frame> fall53 = Flown(flights::kFall53, 1.5);
    const Ride soft = land("a landing at 53 m/s (run95)", fall53, 35, 1.3f * best(52.5f, 0.0139f));
    land("hops, up to 17 m/s (run78)", Flown(flights::kHops, 1.5), 60, 0.7f * 67);  // (a jump at 67 m/s is in it: from its place, half the room)
    land("a landing at 80 m/s with long frames in the fall (run73)", Flown(flights::kFall80, 1.5), 50, 1.3f * best(80, 0.0083f));
    const Ride hard = Sit(Flown(flights::kFall153, 1.5));
    std::snprintf(line, sizeof(line), "the hardest, 153 m/s (run76): %.1f m/s in one frame, was %.1f: there is no room for more, but it is no worse", hard.hardestEye, hard.hardestAc);
    Check(hard.hardestEye < hard.hardestAc && hard.low >= -SteadyEye::kLimit && hard.off.back() == 0, line);

    // After the touch-down: down, and home from below. Never up past its place, and slowly.
    size_t down = 0;
    for (size_t i = 1; i < fall53.size(); ++i)
        if (fall53[i].ac.y < fall53[i - 1].ac.y - 0.05f) down = i;
    float most = -1, rise = 0;
    size_t home = 0;
    for (size_t i = down + 3; i < fall53.size(); ++i) {
        most = std::max(most, soft.off[i]);
        rise = std::max(rise, (soft.off[i] - soft.off[i - 1]) / static_cast<float>(fall53[i].dt));
        if (!home && soft.off[i] > -0.06f) home = i;
    }
    std::snprintf(line, sizeof(line), "it never comes up past its place (%.4f), rises at %.1f m/s at most, and is home after %.2f s", most, rise, fall53[home].at - fall53[down].at);
    Check(most <= 0 && rise < 2.5f && fall53[home].at - fall53[down].at < 0.6, line);

    // What must not be touched.
    const auto still = [](const Ride& r, float by) { return r.low >= -by && r.high <= by; };
    Check(still(Sit(Flown(flights::kCircles)), 0), "circling on the ground at 17 m/s (run95): not touched, to the bit");
    Check(still(Sit(Even({0, 0, 229}, 400, 1.0 / 72)), 0), "level at 229 m/s: not touched, to the bit");
    const std::vector<Frame> climb = Even({60, 40, 120}, 600, 1.0 / 72, 0.0023);
    const Ride rc = Sit(climb);
    float late = 0;
    for (size_t i = 200; i < rc.off.size(); ++i) late = std::max(late, std::fabs(rc.off[i]));
    std::snprintf(line, sizeof(line), "a steady climb at 40 m/s, seen at uneven moments (2.3 ms): %.4f m off its place, no lag", late);
    Check(late < 0.002f, line);

    // The game's three cameras, 37 us apart, the first with the AC where it was a frame before.
    SteadyEye once, thrice;
    bool same = true;
    for (size_t i = 0; i < fall53.size(); ++i) {
        const float a = once.Step(fall53[i].at, fall53[i].ac);
        thrice.Step(fall53[i].at, i ? fall53[i - 1].ac : fall53[i].ac);
        thrice.Step(fall53[i].at + 37e-6, fall53[i].ac);
        same = same && std::fabs(thrice.Step(fall53[i].at + 74e-6, fall53[i].ac) - a) < 1e-4f;
    }
    Check(same, "three cameras a frame, the first a frame behind: the same as one");

    // A pause in the middle of a fall, a load, a reset, nonsense.
    SteadyEye e;
    size_t i = 0;
    for (; i < 25; ++i) e.Step(fall53[i].at, fall53[i].ac);
    const float before = e.Off();
    const float after = e.Step(fall53[i].at + 8, fall53[i - 1].ac);
    Check(before > 0.05f && after == before, "a pause of 8 s in a fall: the eye waits where it is");
    Check(e.Step(fall53[i].at + 8.014, {0, 400, 0}) == 0, "another place at once: home at once");
    e.Reset();
    for (i = 0; i < 25; ++i) e.Step(fall53[i].at, fall53[i].ac);
    Check(e.Off() > 0.05f && e.Step(fall53[i].at + 20, {0, 400, 0}) == 0, "... and after a load of 20 s");
    for (i = 0; i < 25; ++i) e.Step(fall53[i].at, fall53[i].ac);
    e.Step(fall53[i].at, {std::numeric_limits<float>::quiet_NaN(), 0, 0});
    Check(std::isfinite(e.Step(fall53[i].at + 0.014, fall53[i].ac)), "no number is no place");
    e.Reset();
    Check(e.Off() == 0 && e.Step(1000, {5, 6, 7}) == 0, "off: 0");
}

// The measure over a flight, as the camera write feeds it.
struct Measured {
    std::vector<Motion> m;
    std::vector<Frame> f;
};
template <size_t N>
Measured Measure(const flights::Step (&steps)[N], float yaw = 0) {
    Measured r;
    r.f = Flown(steps);
    MotionLevel level;
    uint64_t frame = 1;
    for (const Frame& f : r.f) {
        Look l;
        l.frame = ++frame;
        l.at = f.at;
        l.ac = l.eyes = f.ac;
        l.yaw = yaw;
        l.play = true;
        r.m.push_back(level.Tick(l, static_cast<uint64_t>(f.at * 1000)));
    }
    return r;
}

struct Felt {
    float most[2] = {};
    double first[2] = {-1, -1};
    std::vector<HandsHum> h;
};
Felt Feel(const Measured& r, float rumble) {
    RumbleFeel feel;
    Felt out;
    for (size_t i = 0; i < r.m.size(); ++i) {
        const HandsHum h = feel.Step(r.m[i], rumble, static_cast<float>(r.f[i].dt));
        out.h.push_back(h);
        for (int k = 0; k < 2; ++k) {
            out.most[k] = std::max(out.most[k], h.hand[k]);
            if (out.first[k] < 0 && h.hand[k] > 0.05f) out.first[k] = r.f[i].at;
        }
    }
    return out;
}

void Hands() {
    std::printf("-- the push in the hands\n");
    char line[200];
    // run95's assault boost goes to +X: with a view along +Z that is a push to the right, with one along +X ahead.
    const Felt right = Feel(Measure(flights::kAssault, 0), 1), ahead = Feel(Measure(flights::kAssault, 1.5708f), 1), left = Feel(Measure(flights::kAssault, 3.1416f), 1);
    const size_t kick = 23;  // the frame of the kick (22 stand before it)
    std::snprintf(line, sizeof(line), "a kick to the right: the left hand first (%.2f, the right %.2f)", right.h[kick].hand[0], right.h[kick].hand[1]);
    Check(right.h[kick].hand[0] > 0.3f && right.h[kick].hand[1] < 0.4f * right.h[kick].hand[0], line);
    Check(left.h[kick].hand[1] > 0.3f && left.h[kick].hand[0] < 0.4f * left.h[kick].hand[1], "... to the left: the right hand");
    std::snprintf(line, sizeof(line), "... ahead: both, from behind (%.2f, %.2f)", ahead.h[kick].hand[0], ahead.h[kick].hand[1]);
    Check(ahead.h[kick].hand[0] > 0.3f && ahead.h[kick].hand[1] > 0.6f * ahead.h[kick].hand[0], line);
    Check(right.h[kick - 2].hand[0] == 0 && right.h[kick - 2].hand[1] == 0, "standing before it: nothing");
    bool quiet = true;
    for (size_t i = kick + 25; i < kick + 45; ++i) quiet = quiet && ahead.h[i].hand[0] == 0 && ahead.h[i].hand[1] == 0;
    Check(quiet, "a third of a second later, at a steady 150 m/s: nothing");
    Check(ahead.most[0] <= RumbleFeel::kBump && Feel(Measure(flights::kAssault, 0), 0.4f).most[0] <= 0.4f * RumbleFeel::kBump + 1e-4f, "it stays soft, and goes by the word");
    const Felt none = Feel(Measure(flights::kAssault, 0), 0);
    Check(none.most[0] == 0 && none.most[1] == 0, "rumble 0: nothing");
    const Felt circles = Feel(Measure(flights::kCircles, 0), 1);
    std::snprintf(line, sizeof(line), "circling at 17 m/s for two seconds: nothing (%.3f, %.3f)", circles.most[0], circles.most[1]);
    Check(circles.most[0] == 0 && circles.most[1] == 0, line);

    // One bump for a landing, in both hands alike.
    const Measured fall = Measure(flights::kFall53, 0);
    const Felt felt = Feel(fall, 1);
    size_t touch = 0, loudest = 0;
    for (size_t i = 1; i < fall.f.size(); ++i)
        if (fall.f[i].ac.y < fall.f[i - 1].ac.y - 0.05f) touch = i;
    for (size_t i = 0; i < felt.h.size(); ++i)
        if (felt.h[i].hand[0] > felt.h[loudest].hand[0]) loudest = i;
    std::snprintf(line, sizeof(line), "a landing at 53 m/s: one bump of %.2f, %d frame(s) after the touch-down", felt.h[loudest].hand[0], static_cast<int>(loudest) - static_cast<int>(touch));
    Check(loudest >= touch && loudest <= touch + 3 && felt.h[loudest].hand[0] > 0.3f && felt.h[loudest].hand[0] == felt.h[loudest].hand[1], line);
    Motion menu = fall.m[touch];
    menu.play = false;
    RumbleFeel feel;
    Check(feel.Step(menu, 1, 0.01f).hand[0] == 0, "not in play: nothing");
    LandWatch watch;
    bool falls = false;
    for (int i = 0; i < 100; ++i) falls = falls || watch.Step(-50, 0.014f) > 0;
    for (int i = 0; i < 30; ++i) falls = falls || watch.Step(-50 + 6.0f * static_cast<float>(i), 0.014f) > 20;
    Check(!falls && watch.Step(-50, 0.014f) == 0 && watch.Step(0, 0.014f) == 50, "a fall from 50 m/s that the boosters catch in 0.1 s is hardly a landing, one that ends at once is");

    // In the hands' player a pattern (a shot, a reload, the sword) has its hand to itself.
    rv::sound::Hands hands;
    const rv::reload::Pulse shot[] = {{0, 60, 1.0f, 0}};
    hands.Start(0, rv::reload::feel::Of(shot), 1, 1000);
    rv::reload::Pulse p;
    hands.Hum(0, 0.4f);
    const bool gun = hands.Next(0, 1000, &p) && p.strength == 1.0f;
    hands.Hum(0, 0.4f);
    const bool waits = !hands.Next(0, 1035, &p);
    hands.Hum(0, 0.4f);
    Check(gun && waits && hands.Next(0, 1070, &p) && p.strength == 0.4f, "a shot comes first, and the hum after it");
}

void Buttons() {
    std::printf("-- the button before the push\n");
    char line[200];
    rv::padmap::XPad pad;
    BoostButtons b;
    V3 way;
    using Asks = BoostButtons::Asks;
    b.Step(pad, true, 0, &way);
    pad.buttons = rv::padmap::kX;
    pad.lx = 32767;
    Check(b.Step(pad, true, 0, &way) == Asks::Quick && way.x > 0.99f && std::fabs(way.z) < 0.01f, "the quick boost's button with the stick to the right: a push to the right");
    Check(b.Step(pad, true, 0, &way) == Asks::Nothing, "... once, while it is held");
    pad.buttons = 0;
    b.Step(pad, true, 0, &way);
    pad.buttons = rv::padmap::kX;
    pad.lx = 0;
    pad.ly = 32767;
    Check(b.Step(pad, true, 90, &way) == Asks::Quick && way.x > 0.99f, "stick ahead with the head turned to the right: to the right of the seat");
    pad.buttons = 0;
    b.Step(pad, true, 0, &way);
    pad.buttons = rv::padmap::kX;
    pad.ly = 0;
    Check(b.Step(pad, true, 0, &way) == Asks::Quick && way.x == 0 && way.z == 0, "no stick: a push, and nobody knows which way");
    pad.buttons = 0;
    b.Step(pad, true, 0, &way);
    pad.buttons = rv::padmap::kLeftThumb;
    Check(b.Step(pad, true, 0, &way) == Asks::Assault && way.z > 0.99f, "the left stick's click: ahead");
    pad.buttons = 0;
    b.Step(pad, false, 0, &way);
    pad.buttons = rv::padmap::kX;
    const Asks menu = b.Step(pad, false, 0, &way);
    Check(menu == Asks::Nothing && b.Step(pad, true, 0, &way) == Asks::Nothing, "pressed in a menu and still held after it: nothing");

    Expect({-1, 0, 0}, 4294967290u, 300);
    const Expected e = LatestExpected();
    Check(e.any && e.direction.x < -0.999f && e.inMs == 300 && ExpectShare(e, 200) == 0 && ExpectShare(e, 294 + 100) == 1 && ExpectShare(e, 294 + 700) == 0,
          "said for in 300 ms: nothing before, all of it then, over by itself (across the tick's wrap)");
    Expect({}, 1000);
    Check(LatestExpected().any && LatestExpected().direction.x == 0 && LatestExpected().direction.z == 0, "a way that is not known stays unknown");
    Motion closed;
    closed.play = true;
    closed.amount = 0.95f;
    closed.push = {1, 2, 3};
    const Motion kept = WithExpected(closed, LatestExpected(), 1100);
    Check(kept.amount == 0.95f && kept.pushing == 1 && kept.push.x == 1 && kept.push.z == 3, "it only ever adds, and says nothing about the push itself");
    closed.play = false;
    Check(WithExpected(closed, LatestExpected(), 1100).pushing == 0, "not in play: nothing");

    // run95's assault boost: 0.41 s from the click to the kick.
    const Measured fly = Measure(flights::kAssault, 0);
    const size_t kick = 23;
    const uint32_t click = static_cast<uint32_t>(fly.f[kick].at * 1000) - 410;
    Expect({0, 0, 1}, click, kAssaultIn);
    const float without = fly.m[kick].amount, with = WithExpected(fly.m[kick], LatestExpected(), static_cast<uint32_t>(fly.f[kick].at * 1000)).amount;
    std::snprintf(line, sizeof(line), "an assault boost (run95): in the frame of the kick the view is closed to %.2f; without the button %.2f", with, without);
    Check(with > 0.85f && without < 0.4f, line);
    float leastAfter = 1;
    for (size_t i = kick; i < kick + 40; ++i) leastAfter = std::min(leastAfter, WithExpected(fly.m[i], LatestExpected(), static_cast<uint32_t>(fly.f[i].at * 1000)).amount);
    std::snprintf(line, sizeof(line), "... and the measure takes over: %.2f at least in the 0.55 s after it", leastAfter);
    Check(leastAfter > 0.5f, line);

    // The clock from the button to the push.
    const auto clocked = [](const std::vector<Frame>& f, uint32_t said) {
        PushClock c;
        Expect({}, said);
        float ms = -1;
        int times = 0;
        for (const Frame& x : f) {
            const uint32_t tick = static_cast<uint32_t>(x.at * 1000);
            if (const float d = c.Step(x.at, tick, x.ac, tick >= said ? LatestExpected() : Expected{}); d >= 0) ms = d, ++times;
        }
        return times == 1 ? ms : -static_cast<float>(times) - 1;
    };
    // (the flight is cut 23 frames before the kick: a press 200 ms before it)
    const float ms = clocked(fly.f, static_cast<uint32_t>(fly.f[kick].at * 1000) - 200);
    std::snprintf(line, sizeof(line), "the clock from the button to the push: %.0f ms of 200", ms);
    Check(ms > 185 && ms < 215, line);
    Check(clocked(Flown(flights::kCircles), 50100) == -1, "circling at 17 m/s is no push");
    const std::vector<Frame> uneven = Even({0, 0, 90}, 200, 1.0 / 72, 0.0023);
    Check(clocked(uneven, 10500) == -1, "level at 90 m/s, seen at uneven moments, is none");
}

template <size_t N>
void Rows(FILE* out, const char* name, const flights::Step (&steps)[N]) {
    const std::vector<Frame> f = Flown(steps, 0.8);
    const Ride r = Sit(f);
    for (size_t i = 0; i < f.size(); ++i) std::fprintf(out, "%s,%.4f,%.4f,%.4f\n", name, f[i].at - 50, static_cast<double>(f[i].ac.y), static_cast<double>(r.off[i]));
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "--csv") == 0) {
        FILE* out = nullptr;
        if (fopen_s(&out, argv[2], "w") || !out) return 2;
        std::fprintf(out, "which,s,height,off\n");
        Rows(out, "53 m/s (run95)", flights::kFall53);
        Rows(out, "hops (run78)", flights::kHops);
        Rows(out, "80 m/s (run73)", flights::kFall80);
        Rows(out, "153 m/s (run76)", flights::kFall153);
        std::fclose(out);
        return 0;
    }
    Eye();
    Hands();
    Buttons();
    std::printf(g_failures ? "FAILED (%d failures)\n" : "all passed (%d failures)\n", g_failures);
    return g_failures != 0;
}
