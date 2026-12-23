// Steady hands and the weight of a held weapon (src/body/WeaponWeight.h, docs/WEAPON-WEIGHT.md): what is left of a hand's tremor and what
// that costs, how far a gun of each class trails a quick turn and that it never passes the hand, slow aiming, and the awkward moments:
// a missed and a long frame, a lost controller, one put down, a new reference, a reload, a sword's swing, two hands at once. Run:
//   build\bin\weapon_weight_selftest.exe [rubiconvr_hand_trace.csv]     (the figures for a run's own hands; the trace stays out of the repo)
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include "aim/BarrelAim.h"
#include "body/WeaponWeight.h"

using namespace rv::heft;
using rv::stereo::Pose;
using rv::vrik::AngleBetween;
using rv::vrik::AxisAngle;
using rv::vrik::kPi;
using rv::vrik::kRad;
using rv::vrik::Len;
using rv::vrik::QAngle;
using rv::vrik::QMul;
using rv::vrik::Rot;

namespace {
int g_failures = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}
void CheckUnder(double value, double most, const std::string& what) {
    std::printf("%s: %s: %.3f (under %.3f)\n", value < most ? "ok  " : "FAIL", what.c_str(), value, most);
    if (!(value < most)) ++g_failures;
}

Quat Turn(float yawDeg, float pitchDeg = 0, float rollDeg = 0) {
    return QMul(AxisAngle({0, 1, 0}, yawDeg * kRad), QMul(AxisAngle({1, 0, 0}, pitchDeg * kRad), AxisAngle({0, 0, 1}, rollDeg * kRad)));
}
// A controller at `p` whose aim is turned by `q`; the grip is 60 degrees from it, as a Quest's is.
struct Hand {
    Pose grip, aim;
};
Hand At(Quat q, V3 p = {0.2f, 1.2f, -0.4f}) {
    Hand h;
    h.aim.q = q;
    h.grip.q = QMul(q, Turn(0, 60));
    h.grip.p = {p.x, p.y, p.z};
    const V3 a = p + Rot(q, {0, 0.02f, -0.05f});
    h.aim.p = {a.x, a.y, a.z};
    return h;
}
V3 Barrel(const Pose& aim) { return Rot(aim.q, {0, 0, -1}); }
float YawOf(const Pose& aim) {
    const V3 b = Barrel(aim);
    return std::atan2(-b.x, -b.z) / kRad;
}
bool Same(const Pose& a, const Pose& b) { return std::memcmp(&a, &b, sizeof(a)) == 0; }

Config With(const char* text) {
    const ConfigParse p = ParseConfig(text);
    if (!p.errors.empty()) Check(false, std::string("words: ") + text + ": " + p.errors);
    return p.config;
}
Weapon Gun(float mass) { return {true, false, false, 10020100, kRifleType, 30, mass}; }

// A smooth reach of `deg` in `seconds` (least jerk, as people's arms move), then still.
float Reach(float deg, float seconds, double t) {
    const float u = static_cast<float>(std::clamp(t / seconds, 0.0, 1.0));
    return deg * u * u * u * (10 + u * (-15 + 6 * u));
}

struct TurnResult {
    float trail = 0, over = 0, settle = 0, wobble = 0;  // deg behind at most, past the end, s until within half a degree, deg it ever went back
};
// The hand's yaw over time through one gun; `stop`: when the hand is there.
TurnResult Play(const Config& c, float share, const std::function<float(double)>& yaw, float end, double stop, float hz) {
    Held held;
    TurnResult r;
    float before = -1e9f;
    double late = stop;
    for (int i = 0; i < static_cast<int>((stop + 2) * hz); ++i) {
        const double t = i / static_cast<double>(hz);
        // It was in the hand, and still, before this began.
        if (i == 0)
            for (int k = 60; k > 0; --k) {
                Hand h = At(Turn(yaw(0)));
                held.Step(c, {share}, 100 + t - k / static_cast<double>(hz), true, &h.grip, &h.aim);
            }
        Hand h = At(Turn(yaw(t)));
        held.Step(c, {share}, 100 + t, true, &h.grip, &h.aim);
        const float now = YawOf(h.aim);
        r.trail = std::max(r.trail, yaw(t) - now);
        r.over = std::max(r.over, now - end);
        r.wobble = std::max(r.wobble, before - now);
        if (std::fabs(now - end) > 0.5f) late = t + 1 / static_cast<double>(hz);
        before = now;
    }
    r.settle = static_cast<float>(std::max(late - stop, 0.0));
    return r;
}

void Words() {
    const ConfigParse none = ParseConfig("");
    Check(none.errors.empty() && !none.config.Any(), "no word: off");
    Check(!With("off\n").Any() && With("light").level == Level::Light && With("on").level == Level::Light && With("Heavy  # as they are\r\n").level == Level::Heavy, "off, light, heavy; on is light");
    Check(With("light\noff").level == Level::Off && With("off\nheavy\n").level == Level::Heavy, "the last word counts: the launcher's");
    Check(With("light").Steady() && !With("off").Steady() && With("off\nsteady").Any() && !With("heavy\nsteady off").Steady() && !With("steady on\nsteady auto").Any(),
          "steady hands: with a weight, or by themselves");
    const Config c = With("heavy\nsteady_aim 2 1 0.5\nlag 90\nmost 15\nease 1\nplace 2\nsword 0.3\nmass 7000");
    Check(c.restHz == 2 && c.hzPerDeg == 1 && c.leashDeg == 0.5f && c.lagMs == 90 && c.mostDeg == 15 && c.easeDeg == 1 && c.placeCm == 2 && c.sword == 0.3f && c.mass == 7000, "every number");
    const ConfigParse bad = ParseConfig("heavy\nlag\nmost 100\nheavier\nsteady_aim 1 2\nmass 5\nsword 2\nlight 3");
    Check(bad.config.level == Level::Heavy && bad.errors == "lag; most; heavier; steady_aim; mass; sword; light", "what makes no sense is named and changes nothing: " + bad.errors);
    std::printf("      %s\n      %s\n", ParseConfig("light").notes.c_str(), c.mass > 0 ? ParseConfig("heavy\nmass 7000").notes.c_str() : "");
}

void HowHeavy() {
    const Config heavy = With("heavy"), light = With("light");
    std::printf("      weight  heft   heavy: behind, most   light: behind, most\n");
    for (float m : {800.0f, kLightMass, kMediumMass, kHeavyMass, 10000.0f}) {
        const float h = ShareOf(Gun(m), heavy), l = ShareOf(Gun(m), light);
        std::printf("      %6.0f  %.2f   %5.0f ms, %4.1f deg       %5.0f ms, %4.1f deg\n", m, HeftOf(m), heavy.lagMs * h, heavy.mostDeg * std::min(h, 1.0f), light.lagMs * l, light.mostDeg * std::min(l, 1.0f));
    }
    Check(ShareOf(Gun(kLightMass), heavy) < ShareOf(Gun(kMediumMass), heavy) && ShareOf(Gun(kMediumMass), heavy) < ShareOf(Gun(kHeavyMass), heavy), "the heavier, the more");
    Check(std::fabs(ShareOf(Gun(kHeavyMass), light) - 0.5f) < 1e-5f && ShareOf(Gun(kHeavyMass), With("off")) == 0, "light is half of heavy, off is none");
    Weapon w;
    Check(ShareOf(w, heavy) == 0, "not read: none");
    w.read = true;
    Check(ShareOf(w, heavy) == 0, "an empty hand weighs nothing");
    w = Gun(4000);
    w.melee = true;
    Check(ShareOf(w, heavy) == 0 && ShareOf(w, With("heavy\nsword 1")) > 0.5f, "a sword weighs nothing, unless the file says so");
    // The row does not say it, or nonsense: by its kind.
    for (float mass : {0.0f, -5.0f, 3.13f, 1e9f, std::nanf("")}) {
        Weapon g = Gun(mass);
        bool ok = MassOf(g, heavy) == kMediumMass;
        g.type = 0x0F;
        g.magazine = 60;
        ok &= MassOf(g, heavy) == kLightMass;
        g.magazine = 1;
        ok &= MassOf(g, heavy) == kHeavyMass;
        g.magazine = 0;
        Check(ok && MassOf(g, heavy) == kMediumMass, "a weight of " + std::to_string(mass) + " is not believed: the rifle and what heats medium, many rounds light, one shell heavy");
    }
    Check(MassOf(Gun(3130), heavy) == 3130 && MassOf(Gun(3130), With("mass 9000")) == 9000, "the game's own number, or the file's");
    std::printf("      %s\n      %s\n", WeaponText(Gun(3130), heavy).c_str(), WeaponText(w, heavy).c_str());
}

// Nothing on: the arms get the very bits they got before.
void Off() {
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> d(-1, 1);
    Held held;
    const Config off = With("off");
    bool same = true;
    for (int i = 0; i < 2000; ++i) {
        Hand h = At(Turn(d(rng) * 20, d(rng) * 20, d(rng) * 20), {d(rng) * 0.1f, d(rng) * 0.1f, d(rng) * 0.1f});
        const Hand was = h;
        held.Step(off, {0}, i / 72.0, i % 200 < 150, &h.grip, &h.aim);
        same &= Same(h.grip, was.grip) && Same(h.aim, was.aim);
    }
    Check(same && held.TrailDeg() == 0, "off: every pose comes out bit for bit");
}

// A held hand's sway and tremor as the owner's traces have them (runs 69 to 77, held nearly still: 0.25 to 0.5 deg rms, 0.04 to 0.14 of it over
// 4 Hz, 0.02 to 0.08 over 8; the place 0.07 to 0.14 mm over 8): made of sines, so the trace itself stays out of the repo.
struct Tremor {
    float amp[9] = {0.40f, 0.22f, 0.10f, 0.055f, 0.045f, 0.040f, 0.035f, 0.030f, 0.020f};
    float hz[9] = {0.31f, 0.9f, 2.3f, 4.7f, 6.1f, 8.3f, 9.7f, 11.9f, 17.0f};
    V3 At(double t, int from, int to) const {  // yaw, pitch, roll, degrees
        V3 v{};
        for (int i = from; i < to; ++i) {
            const float w = static_cast<float>(std::fmod(2 * 3.14159265358979 * hz[i] * t, 2 * 3.14159265358979));
            v = v + V3{std::sin(w + i), std::sin(w + 2.1f * i + 1), std::sin(w + 3.3f * i + 2)} * (amp[i] * 0.7f);
        }
        return v;
    }
};

// What is left over 4 Hz: against the mean of a quarter of a second around it.
float Shake(const std::vector<V3>& b, int half) {
    double sum = 0;
    int n = 0;
    for (int i = half; i + half < static_cast<int>(b.size()); ++i) {
        V3 mean{};
        for (int k = -half; k <= half; ++k) mean = mean + b[static_cast<size_t>(i + k)];
        const V3 off = b[static_cast<size_t>(i)] - mean * (1.0f / static_cast<float>(2 * half + 1));
        sum += static_cast<double>(rv::vrik::Dot(off, off));
        ++n;
    }
    return n ? static_cast<float>(std::sqrt(sum / n)) / kRad : 0;
}

void Steady() {
    const Config on = With("off\nsteady on");
    const Tremor tremor;
    for (float hz : {72.0f, 120.0f}) {
        Held held;
        std::vector<V3> before, after;
        float off = 0;
        for (int i = 0; i < static_cast<int>(20 * hz); ++i) {
            const double t = i / static_cast<double>(hz);
            const V3 d = tremor.At(t, 0, 9);
            Hand h = At(Turn(d.x, d.y, d.z));
            const V3 b = Barrel(h.aim);
            held.Step(on, {0}, t, true, &h.grip, &h.aim);
            off = std::max(off, AngleBetween(b, Barrel(h.aim)) / kRad);
            if (t < 1) continue;
            before.push_back(b);
            after.push_back(Barrel(h.aim));
        }
        const int half = static_cast<int>(hz / 8);
        const float was = Shake(before, half), is = Shake(after, half);
        std::printf("      %.0f Hz, a still hand's tremor at the barrel: %.3f deg before, %.3f after\n", hz, was, is);
        CheckUnder(is / was, 0.6, "... so much of it is left");
        CheckUnder(off, 0.4, "... and the gun is never further from the hand than the leash, deg");
    }
    // What it costs: an even turn, its lag once it runs, and when it starts from still.
    std::printf("      an even turn, deg/s: behind (ms), and at most from the start on (deg)\n");
    for (float speed : {5.0f, 10.0f, 20.0f, 60.0f, 200.0f, 600.0f}) {
        Held held;
        float lag = 0, most = 0;
        for (int i = 0; i < 144; ++i) {
            const double t = i / 72.0;
            const float yaw = speed * static_cast<float>(std::max(t - 0.5, 0.0));
            Hand h = At(Turn(yaw));
            held.Step(on, {0}, t, true, &h.grip, &h.aim);
            float behind = yaw - YawOf(h.aim);
            while (behind < -180) behind += 360;
            while (behind > 180) behind -= 360;
            most = std::max(most, behind);
            lag = behind / speed * 1000;
        }
        std::printf("      %4.0f: %5.1f ms, %.2f deg\n", speed, lag, most);
        if (speed >= 10) CheckUnder(lag, 13.9, "under one frame of a 72 Hz headset");
        CheckUnder(most, 0.401, "never over the leash");
    }
}

void QuickTurn() {
    struct Class {
        const char* name;
        float mass;
    };
    std::printf("      90 deg in 0.25 s (at most 675 deg/s), then still: behind at most, past the end, within 0.5 deg after\n");
    for (const char* level : {"light", "heavy"}) {
        const Config c = With(level);
        for (const Class& k : {Class{"light gun", kLightMass}, Class{"rifle", kMediumMass}, Class{"bazooka", kHeavyMass}, Class{"the heaviest", 12000}}) {
            const float share = ShareOf(Gun(k.mass), c);
            const TurnResult r = Play(c, share, [](double t) { return Reach(90, 0.25f, t); }, 90, 0.25, 72);
            const TurnResult hard = Play(c, share, [](double t) { return static_cast<float>(std::min(t * 360, 90.0)); }, 90, 0.25, 72);
            std::printf("      %s, %-12s %4.1f deg, %.3f deg, %3.0f ms | a dead stop from 360 deg/s: %4.1f deg, %.3f deg, %3.0f ms\n", level, k.name, r.trail, r.over, r.settle * 1000, hard.trail,
                        hard.over, hard.settle * 1000);
            Check(r.over < 0.02f && hard.over < 0.02f && r.wobble < 0.02f && hard.wobble < 0.02f, std::string(level) + ", " + k.name + ": it never passes the hand and never goes back");
            Check(r.trail > 0.5f && r.trail <= c.mostDeg * std::min(share, 1.0f) + 0.41f, "... it trails, and no further than it may");
            CheckUnder(r.settle, 0.2, "... and is there soon after the hand, s");
        }
    }
    // Any axis, and a turn back at once: the trail lies on the way the hand came, and nothing swings through.
    const Config c = With("heavy");
    Held held;
    float most = 0, apart = 0;
    for (int i = 0; i < 720; ++i) {
        const double t = i / 72.0;
        const float a = 40 * std::sin(static_cast<float>(t) * 7), b = 25 * std::sin(static_cast<float>(t) * 5 + 1), r = 30 * std::sin(static_cast<float>(t) * 3);
        Hand h = At(Turn(a, b, r));
        const Hand real = h;
        held.Step(c, {1}, t, true, &h.grip, &h.aim);
        most = std::max(most, QAngle(real.aim.q, h.aim.q) / kRad);
        apart = std::max(apart, std::fabs(QAngle(real.grip.q, real.aim.q) - QAngle(h.grip.q, h.aim.q)) / kRad);
        apart = std::max(apart, Len(V3{h.grip.p.x - real.grip.p.x, h.grip.p.y - real.grip.p.y, h.grip.p.z - real.grip.p.z}) * 1000);
    }
    Check(most > 6 && most < c.mostDeg + 0.41f, "a hand that waves about on every axis: up to " + std::to_string(most) + " deg behind");
    CheckUnder(apart, 1.0, "... grip and aim turn as one, and the grip stays in the hand (deg, mm)");
}

void SlowAim() {
    std::printf("      following a target at 10 and 30 deg/s, heavy: behind; a 3 deg correction in 0.4 s: behind at most, within 0.1 deg after\n");
    for (float mass : {kLightMass, kMediumMass, kHeavyMass}) {
        const Config c = With("heavy"), noEase = With("heavy\nease 0");
        const float share = ShareOf(Gun(mass), c);
        const auto follow = [&](const Config& k, float speed) { return Play(k, share, [=](double t) { return speed * static_cast<float>(std::min(t, 2.0)); }, speed * 2, 2, 72).trail; };
        const float ten = follow(c, 10), thirty = follow(c, 30), plain = follow(noEase, 10);
        Held held;
        float behind = 0;
        double late = 0.4;
        for (int i = -40; i < 100; ++i) {
            const double t = i / 72.0;
            const float yaw = Reach(3, 0.4f, t);
            Hand h = At(Turn(yaw));
            held.Step(c, {share}, 10 + t, true, &h.grip, &h.aim);
            const float off = yaw - YawOf(h.aim);
            behind = std::max(behind, off);
            if (off > 0.1f) late = t + 1 / 72.0;
        }
        std::printf("      %5.0f: %.2f deg (%.2f without the ease), %.2f deg; %.2f deg, %.0f ms\n", mass, ten, plain, thirty, behind, std::max(0.0, late - 0.4) * 1000);
        CheckUnder(ten, 0.45, "a slow target: the gun is with the hand, deg");
        CheckUnder(behind, 0.7, "a small correction: so far behind at most, deg");
        CheckUnder(late - 0.4, 0.13, "... and there after the hand is, s");
    }
}

void Awkward() {
    const Config c = With("heavy");
    // The frame rate, a missed frame, a long one.
    const auto yaw = [](double t) { return Reach(60, 0.3f, t); };
    const TurnResult r72 = Play(c, 1, yaw, 60, 0.3, 72), r36 = Play(c, 1, yaw, 60, 0.3, 36), r120 = Play(c, 1, yaw, 60, 0.3, 120);
    std::printf("      the same turn at 36, 72 and 120 frames a second: %.1f, %.1f, %.1f deg behind at most; there after %.0f, %.0f, %.0f ms\n", r36.trail, r72.trail, r120.trail, r36.settle * 1000, r72.settle * 1000,
                r120.settle * 1000);
    Check(std::fabs(r36.trail - r72.trail) < 0.6f && std::fabs(r120.trail - r72.trail) < 0.4f, "the frame rate does not change the weight");
    {
        Held whole, gaps;
        float most = 0;
        for (int i = 0; i < 100; ++i) {
            const double t = i / 72.0;
            Hand a = At(Turn(yaw(t - 0.2))), b = a;
            whole.Step(c, {1}, t, true, &a.grip, &a.aim);
            if (i % 7 == 3 || i == 20 || i == 21) continue;  // frames without a solve
            gaps.Step(c, {1}, t, true, &b.grip, &b.aim);
            most = std::max(most, QAngle(a.aim.q, b.aim.q) / kRad);
        }
        CheckUnder(most, 0.8, "missed frames: the gun is where it would be without, deg");
    }
    {
        Held held;
        for (int i = 0; i < 30; ++i) {
            Hand h = At(Turn(i * 4.0f));
            held.Step(c, {1}, i / 72.0, true, &h.grip, &h.aim);
        }
        Check(held.TrailDeg() > 8, "(in a quick turn)");
        Hand h = At(Turn(29 * 4.0f + 20));
        held.Step(c, {1}, 29 / 72.0 + 0.25, true, &h.grip, &h.aim);
        CheckUnder(held.TrailDeg(), 0.01, "a frame of a quarter of a second: the gun is at the hand, deg");
        // The same look at the hands twice, and an older one: nothing moves on.
        for (int i = 0; i < 30; ++i) {
            h = At(Turn(i * 4.0f));
            held.Step(c, {1}, 10 + i / 72.0, true, &h.grip, &h.aim);
        }
        const Pose was = h.aim;
        h = At(Turn(29 * 4.0f));
        held.Step(c, {1}, 10 + 29 / 72.0, true, &h.grip, &h.aim);
        const float twice = QAngle(was.q, h.aim.q) / kRad;
        h = At(Turn(28 * 4.0f));
        held.Step(c, {1}, 10 + 28 / 72.0, true, &h.grip, &h.aim);
        Check(twice < 0.45f && std::isfinite(h.aim.q.w) && QAngle(was.q, h.aim.q) / kRad < 4.5f, "the same look twice, then an older one: it stays, and nothing breaks");
    }
    // Tracking lost and back.
    {
        Held held;
        const auto run = [&](double from, double to, float at) {
            Hand h;
            for (double t = from; t < to; t += 1 / 72.0) {
                h = At(Turn(at), {at * 0.005f, 1.2f, -0.4f});
                held.Step(c, {1}, t, true, &h.grip, &h.aim);
            }
            return h;
        };
        run(0, 1, 0);
        Hand h = At(Turn(35), {0.3f, 1.2f, -0.4f});
        const Pose real = h.aim;
        held.Step(c, {1}, 1.5, true, &h.grip, &h.aim);
        Check(Same(h.aim, real) && held.TrailDeg() == 0, "lost for half a second, back 35 deg and 30 cm on: the gun is in the hand at once, no sweep");
        run(1.5, 2.5, 35);
        h = At(Turn(35.5f), {0.175f, 1.2f, -0.4f});
        held.Step(c, {1}, 2.54, true, &h.grip, &h.aim);
        CheckUnder(QAngle(At(Turn(35.5f)).aim.q, h.aim.q) / kRad, 0.6, "lost for three frames: it goes on, deg off");
        // Put down on the desk: it lies still, and the gun points where it does.
        h = run(3, 13, 80);
        CheckUnder(QAngle(At(Turn(80)).aim.q, h.aim.q) / kRad, 0.02, "put down for ten seconds: the gun lies as the controller does, deg");
    }
    // Recentred: every pose turned and moved at once.
    {
        Held held;
        float first = 0, later = 0, step = 0;
        Quat before;
        for (int i = 0; i < 144; ++i) {
            Hand h = At(Turn(i < 72 ? 0.0f : 30.0f));
            held.Step(c, {1}, i / 72.0, true, &h.grip, &h.aim);
            if (i == 72) first = 30 - YawOf(h.aim);
            if (i > 72) step = std::max(step, QAngle(before, h.aim.q) / kRad);
            if (i >= 72 + 22) later = std::max(later, 30 - YawOf(h.aim));
            before = h.aim.q;
        }
        std::printf("      a new reference 30 deg round: %.1f deg behind in that frame, %.2f after 0.3 s\n", first, later);
        Check(first < c.mostDeg + 0.41f && later < 0.5f, "recentred: at most the usual trail, for a moment");
        Hand h = At(Turn(120));
        held.Step(c, {1}, 2.0, true, &h.grip, &h.aim);
        Check(held.TrailDeg() == 0 && std::fabs(YawOf(h.aim) - 120) < 0.01f, "... and by a quarter turn: none at all");
    }
    // A reload, and a weapon on its way to its holster: the weight goes, and comes back, without a jump.
    {
        Held held;
        float most = 0, during = 0, handStep = 0;
        Quat before, handBefore;
        for (int i = 0; i < 432; ++i) {
            const double t = i / 72.0;
            const float at = 45 * std::sin(static_cast<float>(t) * 6);
            const Hand real = At(Turn(at));
            Hand h = real;
            const bool reload = t >= 2 && t < 4;
            held.Step(c, {reload ? 0.0f : 1.0f}, t, true, &h.grip, &h.aim);
            if (i) {
                most = std::max(most, QAngle(before, h.aim.q) / kRad);
                handStep = std::max(handStep, QAngle(handBefore, real.aim.q) / kRad);
            }
            if (t > 2.25 && t < 4) during = std::max(during, QAngle(real.aim.q, h.aim.q) / kRad);
            before = h.aim.q;
            handBefore = real.aim.q;
        }
        CheckUnder(during, 0.401, "while a magazine is in the hand: only steadied, deg from the hand");
        CheckUnder(most / handStep, 1.6, "... and no jump as the weight goes and comes (the gun's quickest frame against the hand's)");
    }
}

// The sword: weighs nothing, and steadying does not slow its swing.
void Swing() {
    const Config c = With("heavy");
    Held held;
    V3 before{}, realBefore{};
    float peak = 0, realPeak = 0, peakTurn = 0, realTurn = 0;
    Quat q0, r0;
    for (int i = -36; i < 72; ++i) {
        const double t = i / 72.0;
        // 110 deg and 0.9 m in 0.22 s: about 940 deg/s and 7.7 m/s at the most.
        const float a = Reach(110, 0.22f, t), p = Reach(0.9f, 0.22f, t);
        const Hand real = At(Turn(a), {-0.4f + p, 1.5f - 0.5f * p, -0.4f});
        Hand h = real;
        Weapon sword{true, false, true, 20010000, 0x17, 1, 3250};
        held.Step(c, {ShareOf(sword, c)}, 5 + t, true, &h.grip, &h.aim);
        const V3 at{h.grip.p.x, h.grip.p.y, h.grip.p.z}, realAt{real.grip.p.x, real.grip.p.y, real.grip.p.z};
        if (i > -36) {
            peak = std::max(peak, Len(at - before) * 72);
            realPeak = std::max(realPeak, Len(realAt - realBefore) * 72);
            peakTurn = std::max(peakTurn, QAngle(q0, h.aim.q) / kRad * 72);
            realTurn = std::max(realTurn, QAngle(r0, real.aim.q) / kRad * 72);
        }
        before = at, realBefore = realAt, q0 = h.aim.q, r0 = real.aim.q;
    }
    std::printf("      a swing: the hand %.2f m/s and %.0f deg/s, the sword's %.2f m/s and %.0f deg/s\n", realPeak, realTurn, peak, peakTurn);
    Check(peak > realPeak * 0.99f && peakTurn > realTurn * 0.99f, "a sword's swing loses less than a hundredth of its speed");
}

void TwoHands() {
    const Config c = With("heavy");
    Held alone, left, right;
    bool same = true;
    float quick = 0;
    for (int i = 0; i < 200; ++i) {
        const double t = i / 72.0;
        const float a = 50 * std::sin(static_cast<float>(t) * 8);
        Hand x = At(Turn(a)), l = x, r = At(Turn(0.2f * a, 10));
        alone.Step(c, {1}, t, true, &x.grip, &x.aim);
        left.Step(c, {1}, t, true, &l.grip, &l.aim);
        right.Step(c, {0.4f}, t, true, &r.grip, &r.aim);
        same &= Same(x.aim, l.aim) && Same(x.grip, l.grip);
        quick = std::max(quick, right.TrailDeg());
    }
    Check(same && quick < c.mostDeg * 0.4f + 0.01f, "two hands at once: neither knows of the other");
}

void Cost() {
    const Config c = With("heavy");
    Held held;
    const auto from = std::chrono::steady_clock::now();
    float sum = 0;
    constexpr int kFrames = 20000;
    for (int i = 0; i < kFrames; ++i) {
        Hand h = At(Turn(40 * std::sin(i * 0.1f)));
        held.Step(c, {1}, i / 72.0, true, &h.grip, &h.aim);
        sum += h.aim.q.y;
    }
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - from).count() / kFrames;
    std::printf("      one hand, one frame: %.1f us (%s)\n", us, std::isfinite(sum) ? "finite" : "NOT finite");
    Check(std::isfinite(sum) && us < 100, "it costs next to nothing");
}

void Place() {
    const auto run = [](const char* text, float speed, float* most) {
        const Config c = With(text);
        Held held;
        float end = 0;
        *most = 0;
        for (int i = 0; i < 144; ++i) {
            const double t = i / 72.0;
            const float x = Reach(speed * 0.5f, 0.5f, t - 0.5);  // about 1.9 times that at the most
            Hand h = At(Turn(0), {x, 1.2f, -0.4f});
            held.Step(c, {1}, t, true, &h.grip, &h.aim);
            *most = std::max(*most, (x - h.grip.p.x) * 100);
            end = (x - h.grip.p.x) * 100;
        }
        return end;
    };
    float most = 0;
    run("heavy", 1.5f, &most);
    CheckUnder(most, 0.101, "the hand's place, as it ships: never more than a millimetre from the hand, cm");
    const float end = run("heavy\nplace 2", 1.5f, &most);
    Check(most > 0.8f && most < 2.15f && std::fabs(end) < 0.05f, "`place 2`: it trails up to " + std::to_string(most) + " cm and comes back");
    run("heavy\nplace 2", 0.05f, &most);
    CheckUnder(most, 0.35, "... and hardly at 5 cm/s (9 at the most), cm");
}

// A run's own hands: the figures of the document.
void Replay(const char* path) {
    std::ifstream in(path);
    std::string line;
    std::vector<std::string> head;
    std::vector<std::vector<double>> rows;
    const auto split = [](const std::string& s) {
        std::vector<std::string> v(1);
        for (char ch : s) {
            if (ch == ',') v.emplace_back();
            else if (ch != '\r') v.back() += ch;
        }
        return v;
    };
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        const std::vector<std::string> f = split(line);
        if (head.empty()) {
            head = f;
            continue;
        }
        if (f.size() != head.size()) continue;
        std::vector<double> v;
        for (const std::string& s : f) v.push_back(std::strtod(s.c_str(), nullptr));
        rows.push_back(std::move(v));
    }
    const auto column = [&](const std::string& name) {
        for (size_t i = 0; i < head.size(); ++i)
            if (head[i] == name) return static_cast<int>(i);
        return -1;
    };
    const bool led = column("rvqx") >= 0;  // the aim the arms got; an older trace has the runtime's alone
    const int clock = column("display_ns") >= 0 ? column("display_ns") : column("time_ns");
    std::printf("\n      %s: %d rows%s\n", path, static_cast<int>(rows.size()), led ? "" : " (an older trace: the runtime's aim)");
    if (clock < 0) return;
    // The filter and the prediction: docs/WEAPON-WEIGHT.md 2 has what is before it and after it.
    struct Way {
        const char* name;
        Config c;
        float share;
    };
    std::vector<Way> ways = {{"aim_steady 10 2, as until now", With("off"), -1}, {"steady", With("off\nsteady on"), 0}};
    for (const char* level : {"light", "heavy"})
        for (float m : {kLightMass, kMediumMass, kHeavyMass}) ways.push_back({level, With(level), ShareOf(Gun(m), With(level))});
    for (const Way& w : ways) {
        double was = 0, is = 0;
        int windows = 0;
        std::vector<float> trails[3];  // slow aiming (5 to 30 deg/s), turning (30 to 150), quick (over 150)
        double lagged[3] = {}, moved[3] = {};
        for (const char* side : {"l", "r"}) {
            const std::string s = side, aim = led ? s + "vq" : s + "aq";
            const int q0 = column(aim + "x"), f = column(s + "flags"), p0 = column(s + "ux");
            if (q0 < 0 || f < 0 || p0 < 0) continue;
            Held held;
            rv::aim::SteadyTurn plain;
            std::vector<V3> before, after;
            double last = 0;
            Pose lastReal;
            const auto judge = [&] {
                // Held nearly still, but held: a second within 2 degrees whose tremor is a hand's (one on a desk has none).
                const size_t n = 120;
                for (size_t i = 0; i + n <= before.size(); i += n) {
                    const std::vector<V3> a(before.begin() + static_cast<long long>(i), before.begin() + static_cast<long long>(i + n)), b(after.begin() + static_cast<long long>(i), after.begin() + static_cast<long long>(i + n));
                    float off = 0;
                    for (const V3& v : a) off = std::max(off, AngleBetween(a[n / 2], v) / kRad);
                    const float x = Shake(a, 15);
                    if (off > 2 || x < 0.015f) continue;
                    was += static_cast<double>(x);
                    is += static_cast<double>(Shake(b, 15));
                    ++windows;
                }
                before.clear(), after.clear();
            };
            for (const std::vector<double>& r : rows) {
                const double t = r[static_cast<size_t>(clock)] * 1e-9;
                if (static_cast<int>(r[static_cast<size_t>(f)]) != 15 || t <= last) continue;
                if (t - last > 0.05) judge(), held.Reset();
                const auto at = [&](int c) { return static_cast<float>(r[static_cast<size_t>(c)]); };
                Hand h = At(rv::vrik::QNorm({at(q0), at(q0 + 1), at(q0 + 2), at(q0 + 3)}), {at(p0), at(p0 + 1), at(p0 + 2)});
                const Pose real = h.aim;
                if (w.share < 0) h.aim.q = plain.Step(real.q, static_cast<float>(t - last), 10, 2);
                else held.Step(w.c, {w.share}, t, true, &h.grip, &h.aim);
                if (t - last < 0.05) {
                    const float speed = QAngle(lastReal.q, real.q) / kRad / static_cast<float>(t - last), off = AngleBetween(Barrel(real), Barrel(h.aim)) / kRad;
                    const int k = speed < 5 ? -1 : speed < 30 ? 0 : speed < 150 ? 1 : 2;
                    if (k >= 0) {
                        trails[k].push_back(off);
                        lagged[k] += static_cast<double>(off);
                        moved[k] += static_cast<double>(speed);
                    }
                }
                before.push_back(Barrel(real));
                after.push_back(Barrel(h.aim));
                last = t;
                lastReal = real;
            }
            judge();
        }
        std::printf("      %s %.2f: tremor over 4 Hz %.3f deg -> %.3f (%d seconds held still)", w.name, w.share, windows ? was / windows : 0, windows ? is / windows : 0, windows);
        for (int k = 0; k < 3; ++k) {
            if (trails[k].empty()) continue;
            std::sort(trails[k].begin(), trails[k].end());
            std::printf(" | %s: %.2f deg, 95 %% %.2f", k == 0 ? "5 to 30 deg/s" : k == 1 ? "to 150" : "over", lagged[k] / static_cast<double>(trails[k].size()),
                        static_cast<double>(trails[k][trails[k].size() * 95 / 100]));
        }
        std::printf("\n");
    }
}

}  // namespace

int main(int argc, char** argv) {
    Words();
    HowHeavy();
    Off();
    Steady();
    QuickTurn();
    SlowAim();
    Awkward();
    Swing();
    TwoHands();
    Place();
    Cost();
    for (int i = 1; i < argc; ++i) Replay(argv[i]);
    std::printf("%s\n", g_failures ? "FAILED" : "all ok");
    return g_failures ? 1 : 0;
}
