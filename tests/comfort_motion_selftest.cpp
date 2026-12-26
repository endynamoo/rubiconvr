// What moves the pilot's view, and how much of it counts (src/comfort/MotionLevel.h, docs/COMFORT.md). The flights are the owner's own.
// Run: build\\bin\\comfort_motion_selftest.exe
//      --trace <csv>   any other flight, a line a frame (present, seconds, the AC x y z, the eyes x y z, the view's yaw): what came of it, a line a frame
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <vector>

#include "comfort/MotionLevel.h"
#include "comfort_flights.h"

using namespace rv::comfort;

namespace {

int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    g_failures += ok ? 0 : 1;
}

struct Out {
    double at = 0;
    Motion m;
};

// Somebody flying: frames of `dt` seconds, moved as `f` says.
struct Pilot {
    MotionLevel level;
    Look l;
    std::vector<Out> out;
    Pilot() {
        l.at = 100;
        l.frame = 1000;
        l.play = true;
        l.ac = {500, 20, -300};
        l.eyes = {500, 30, -299};
    }
    const Motion& Go(double dt, V3 way, float turn = 0, uint64_t frames = 1) {
        l.at += dt;
        l.frame += frames;
        l.ac = {l.ac.x + way.x, l.ac.y + way.y, l.ac.z + way.z};
        l.eyes = {l.eyes.x + way.x, l.eyes.y + way.y, l.eyes.z + way.z};
        l.yaw = std::remainder(l.yaw + turn, 6.2831853f);
        const Motion& m = level.Tick(l, static_cast<uint64_t>(l.at * 1000));
        out.push_back({l.at, m});
        return m;
    }
    // `seconds` at `speed` ahead of a view that looks along +Z, turning by `turn` degrees a second.
    const Motion& Fly(double seconds, V3 speed, float turn = 0, double dt = 1.0 / 72) {
        const int n = static_cast<int>(std::lround(seconds / dt));
        const float d = static_cast<float>(dt);
        for (int i = 0; i < n; ++i) Go(dt, {speed.x * d, speed.y * d, speed.z * d}, turn * d / 57.29578f);
        return out.back().m;
    }
    template <size_t N>
    void Real(const flights::Step (&steps)[N]) {
        for (const flights::Step& s : steps) Go(s.ms10 * 1e-4, {s.x * 0.001f, s.y * 0.001f, s.z * 0.001f});
    }
    float Most(double from, double to, float Motion::*what) const {
        float r = 0;
        for (const Out& o : out)
            if (o.at >= from && o.at < to) r = std::max(r, o.m.*what);
        return r;
    }
    float Least(double from, double to, float Motion::*what) const {
        float r = 9;
        for (const Out& o : out)
            if (o.at >= from && o.at < to) r = std::min(r, o.m.*what);
        return r;
    }
    double Mean(double from, double to, float Motion::*what) const {
        double sum = 0;
        int n = 0;
        for (const Out& o : out)
            if (o.at >= from && o.at < to) sum += o.m.*what, ++n;
        return n ? sum / n : 0;
    }
    // How far it went down in all: what a picture that opens and closes does.
    double Down(double from, double to, float Motion::*what) const {
        double sum = 0;
        for (size_t i = 1; i < out.size(); ++i)
            if (out[i].at >= from && out[i].at < to) sum += std::max(0.0f, out[i - 1].m.*what - out[i].m.*what);
        return sum;
    }
};

void Steady() {
    Pilot p;
    p.Fly(2, {});
    Check(p.Most(0, 1e9, &Motion::amount) == 0 && p.out.back().m.play, "standing: nothing");

    Pilot w;
    w.Fly(0.5, {});
    w.Fly(4, {0, 0, 29});
    const float walk = w.out.back().m.amount;
    Pilot b;
    b.Fly(0.5, {});
    b.Fly(5, {0, 0, 90});
    const float boost = b.out.back().m.amount;
    Pilot a;
    a.Fly(0.5, {});
    const double t0 = a.l.at;
    a.Fly(6, {0, 0, 229});
    const float assault = a.out.back().m.amount, start = a.Most(t0, t0 + 0.4, &Motion::amount);
    const double t1 = a.l.at;
    a.Fly(1, {});
    const float stop = a.Most(t1, t1 + 0.4, &Motion::amount);
    std::printf("      walking %.2f, boosting %.2f, a long assault boost %.2f, its start %.2f, its stop %.2f\n", walk, boost, assault, start, stop);
    Check(walk > 0.03f && walk < 0.15f && boost > walk + 0.1f && assault > boost && assault < 0.45f, "a speed that stays: little, and more the faster");
    Check(start > assault + 0.3f && stop > assault + 0.3f, "an assault boost's start and stop count far more than its middle");
    Check(a.Least(t0 + 0.4, t1, &Motion::amount) > 0.25f && a.Down(t0 + 0.4, t1, &Motion::amount) < 0.8, "and it goes from the one to the other once, evenly");
}

void Turns() {
    Pilot p;
    p.Fly(0.5, {});
    const double t = p.l.at;
    p.Fly(1, {}, 180);
    Check(p.Most(t, t + 0.25, &Motion::amount) > 0.8f && std::fabs(p.out.back().m.turn - 3.1416f) < 0.05f, "a smooth turn at 180 degrees a second, to the right: nearly all of it, at once");
    p.Fly(3, {});
    Check(p.out.back().m.amount < 0.02f && std::fabs(p.out.back().m.turn) < 0.01f, "over: it goes");
    Pilot l;
    l.Fly(0.5, {});
    Check(l.Fly(1, {}, -40).turn < -0.6f && l.out.back().m.turning > 0.2f && l.out.back().m.turning < 0.4f, "a slow one to the left: less than half");
    Pilot s;
    s.Fly(0.5, {});
    for (int i = 0; i < 4; ++i) {
        s.Go(1.0 / 72, {}, 45 / 57.29578f);
        s.Fly(0.3, {});
    }
    Check(s.Most(0, 1e9, &Motion::amount) < 0.02f, "a snap turn is no turning: the eye has nothing to follow");
}

void Seat() {
    Pilot p;
    p.l.yaw = 1.5707963f;  // it looks toward +X
    p.Fly(1, {90, 0, 0});
    const V3 v = p.out.back().m.velocity;
    Check(std::fabs(v.z - 90) < 0.5f && std::fabs(v.x) < 0.5f, "toward +X while it looks that way is ahead");
    const V3 r = p.Fly(1, {0, 0, -60}).velocity;
    Check(std::fabs(r.x - 60) < 0.5f && std::fabs(r.z) < 0.5f, "and toward -Z is to its right");
    const V3 u = p.Go(1.0 / 72, {0, 1, -60.0f / 72}).push;
    Check(u.y > 100 && std::fabs(u.x) < 10, "up is up, and a push has its way");
}

void Clock() {
    // Boosting along at 80 m/s, the frames uneven.
    Pilot p;
    p.Real(flights::kCruise);
    double naive = 0, ours = 0, mean = 0, ways = 0, times = 0;
    int n = 0;
    float before = 0;
    for (size_t i = 60; i < std::size(flights::kCruise); ++i) {
        const flights::Step &s = flights::kCruise[i], &q = flights::kCruise[i - 1];
        const auto way = [](const flights::Step& x) { return std::sqrt(static_cast<float>(x.x) * x.x + static_cast<float>(x.y) * x.y + static_cast<float>(x.z) * x.z); };
        const float v = level::Len(p.out[i].m.velocity);
        naive += std::fabs(way(s) / s.ms10 - way(q) / q.ms10) * 10;
        if (before > 0) ours += std::fabs(v - before);
        before = v;
        mean += v;
        ways += way(s) * 0.001;
        times += s.ms10 * 1e-4;
        ++n;
    }
    std::printf("      the speed from one frame to the next: %.1f m/s off by the clock, %.1f as we take it; %.0f in the middle, truly %.0f\n", naive / n, ours / n, mean / n, ways / times);
    Check(std::fabs(mean / n - ways / times) < 0.05 * ways / times && naive / n > 10 && ours / n < 2.5, "run76: uneven frames make no uneven speed, and it is the right one");
    Check(p.Mean(100.5, 1e9, &Motion::pushing) < 0.2, "nor pushes");

    // A frame three times as long: the game went on for as long, or only for one frame's time.
    for (const bool whole : {true, false}) {
        Pilot h;
        h.Fly(3, {0, 0, 200});
        const double t = h.l.at;
        h.Go(3.0 / 72, {0, 0, 200.0f / 72 * (whole ? 3 : 1)});
        h.Fly(0.3, {0, 0, 200});
        Check(h.Most(t, 1e9, &Motion::pushing) < 0.05f, whole ? "a long frame at 200 m/s, the game with it: no push" : "a long frame, the game one step on: no push");
    }
    Pilot m;
    m.Fly(3, {0, 0, 200});
    const double t = m.l.at;
    for (int i = 0; i < 10; ++i) m.Go(2.0 / 72, {0, 0, 200.0f / 72 * 2}, 0, 2);
    m.Fly(0.3, {0, 0, 200});
    Check(m.Most(t, 1e9, &Motion::pushing) < 0.05f, "ten times a frame that nobody saw: no push");
    const size_t count = m.out.size();
    const Motion twice = m.level.Tick(m.l, 1);
    Check(twice.tickMs == m.out[count - 1].m.tickMs, "the same frame again says nothing new");
}

void Rates() {
    // The same flight at 40 to 144 frames a second.
    float least = 9, most = 0, peak0 = 9, peak1 = 0;
    for (const double fps : {40.0, 72.0, 90.0, 120.0, 144.0}) {
        Pilot p;
        p.Fly(0.5, {}, 0, 1 / fps);
        const double t = p.l.at;
        p.Fly(1.0, {0, 0, 90}, 0, 1 / fps);
        const float end = static_cast<float>(p.Mean(t, 1e9, &Motion::amount)), peak = p.Most(t, 1e9, &Motion::amount);
        least = std::min(least, end), most = std::max(most, end), peak0 = std::min(peak0, peak), peak1 = std::max(peak1, peak);
    }
    std::printf("      mean %.2f to %.2f, most %.2f to %.2f\n", least, most, peak0, peak1);
    Check(most - least < 0.08f && peak1 - peak0 < 0.12f, "the same at 40 frames a second and at 144");
}

void Real() {
    Pilot a;
    a.Real(flights::kAssault);
    double begins = 0;
    for (const Out& o : a.out)
        if (!begins && level::Len(o.m.velocity) > 100) begins = o.at;
    const float before = a.Most(0, begins, &Motion::amount), at = a.Most(begins, begins + 0.12, &Motion::amount), soon = a.Most(begins, begins + 0.2, &Motion::amount);
    std::printf("      run95, an assault boost: %.2f before, %.2f after 0.12 s, %.2f after 0.2 s\n", before, at, soon);
    Check(begins > 0 && before < 0.2f && at > 0.5f && soon > 0.65f, "run95: an assault boost out of a stand, and it is there within an eighth of a second");
    Check(a.Most(a.l.at - 0.4, 1e9, &Motion::amount) > 0.6f, "it is still there when the boost ends and the AC falls");
    a.Fly(0.8, {});
    Check(a.out.back().m.amount > 0.05f, "after an assault boost it goes slowly");
    a.Fly(3.5, {});
    Check(a.out.back().m.amount < 0.02f, "and then it is gone");

    Pilot c;
    c.Real(flights::kCircles);
    std::printf("      run95, circles at 17 m/s: %.2f mean, %.2f most\n", c.Mean(101, 1e9, &Motion::amount), c.Most(101, 1e9, &Motion::amount));
    Check(c.Mean(101, 1e9, &Motion::amount) > 0.1 && c.Most(101, 1e9, &Motion::amount) < 0.7f, "run95: circling on foot counts for something, not for all");

    // Five boosts in five seconds. The level against a plain follower of the same shares, which opens and closes with each of them.
    Pilot b;
    b.Real(flights::kBoosts);
    double first = 0;
    for (const Out& o : b.out)
        if (!first && o.m.pushing > 0.5f) first = o.at;
    double plain = 0, down = 0;
    float v = 0, was = 0;
    double last = first;
    for (const Out& o : b.out) {
        const float now = 1 - (1 - o.m.moving) * (1 - o.m.pushing);
        const float dt = static_cast<float>(o.at - last);
        last = o.at;
        if (o.at < first || dt <= 0) continue;
        v += (now - v) * level::Ease(dt, now > v ? level::kUp : level::kDown);
        if (o.at < 103.9) plain += std::max(0.0f, was - v);
        was = v;
    }
    down = b.Down(first + 0.1, 103.9, &Motion::amount);
    std::printf("      run76, five boosts: down by %.2f in all, a plain follower by %.2f; least between them %.2f, most %.2f\n", down, plain, b.Least(first + 0.2, 103.9, &Motion::amount),
                b.Most(first, 103.9, &Motion::amount));
    Check(down < 0.6 * plain && b.Least(first + 0.2, 103.9, &Motion::amount) > 0.4f, "run76: boost after boost, and it does not open and close with them");
    Check(b.Most(first, 103.9, &Motion::shake) > 0.3f, "the landing among them shakes");

    Pilot u;
    u.Real(flights::kUneven);
    Check(u.Most(100.2, 1e9, &Motion::amount) > 0.7f && u.Down(100, 1e9, &Motion::amount) < 1.2, "run77: the same with 40 to 70 uneven frames a second");
}

void Hops() {
    // A quick boost every 0.8 s, for ten seconds.
    Pilot p;
    p.Fly(0.5, {});
    for (int i = 0; i < 12; ++i) {
        const float side = i % 2 ? 1.0f : -1.0f;
        p.Fly(0.12, {110 * side, 0, 0});
        p.Fly(0.68, {25 * side, 0, 0});
    }
    const double from = p.l.at - 6;
    std::printf("      hopping: between %.2f and %.2f\n", p.Least(from, 1e9, &Motion::amount), p.Most(from, 1e9, &Motion::amount));
    Check(p.Least(from, 1e9, &Motion::amount) > 0.75f * p.Most(from, 1e9, &Motion::amount), "somebody who hops about sees it stay, not pump");
    p.Fly(4, {});
    Check(p.out.back().m.amount < 0.03f, "it still ends when they stop");
}

void Own() {
    Pilot p;
    p.Fly(0.5, {});
    p.l.ownStep = true;
    p.Fly(0.5, {0, 0, 29});
    p.l.ownStep = false;
    p.Fly(0.05, {0, 0, 10});
    p.Fly(1, {});
    Check(p.Most(0, 1e9, &Motion::amount) < 0.05f, "the AC walks after a step of the pilot's own: theirs, it does not count");
}

void Breaks() {
    Pilot p;
    p.Fly(1, {0, 0, 90});
    const double t = p.l.at;
    p.Go(1.0 / 72, {4000, 0, 90});
    p.Fly(0.5, {0, 0, 0});
    Check(p.Most(t, 1e9, &Motion::pushing) <= p.Most(t - 0.1, t, &Motion::pushing) && p.Most(t, 1e9, &Motion::shake) < 0.05f, "a load puts the AC 4 km away: no push");
    Pilot s;
    s.Fly(1, {0, 0, 90});
    const Motion shown = s.out.back().m;
    Check(Aged(shown, shown.tickMs + 60).amount == shown.amount && Aged(shown, shown.tickMs + 175).amount < 0.6f * shown.amount && Aged(shown, shown.tickMs + 175).amount > 0.4f * shown.amount &&
              Aged(shown, shown.tickMs + 250).amount == 0 && !Aged(shown, shown.tickMs + 250).play && Aged(shown, shown.tickMs - 5).amount == shown.amount,
          "nobody measures any more: all of it at 60 ms, half at 175, nothing at 250");
    s.Go(5, {0, 0, 450});
    Check(s.out.back().m.amount < 0.02f && s.out.back().m.velocity.z == 0, "after a pause it begins from nothing");
    s.l.play = false;
    s.Fly(3, {0, 0, 200});
    Check(s.out.back().m.amount == 0 && !s.out.back().m.play, "a scene that flies is not the pilot's flight");
    s.l.play = true;
    const Motion good = s.out.back().m;
    Look bad = s.l;
    bad.at += 0.01, ++bad.frame, bad.ac.x = std::numeric_limits<float>::quiet_NaN();
    Check(s.level.Tick(bad, 5).tickMs == good.tickMs, "a place that is no number is left out");
    Check(std::isfinite(s.Fly(0.5, {0, 0, 90}).amount) && s.out.back().m.amount > 0.2f, "and the next good one counts again");
    Motion m;
    m.amount = 0.2f;
    Check(Held(m, 0.7f).amount == 0.2f && (m.play = true, Held(m, 0.7f).amount == 0.7f) && Held(m, -1).amount == 0.2f && Held(m, 0).amount == 0, "`test` holds the level, in play only");
}

void Shakes() {
    // The AC's head thrown about by 0.3 m, ten times a second, while it stands; and a fall that ends.
    Pilot p;
    p.Fly(0.5, {});
    for (int i = 0; i < 36; ++i) {
        p.l.eyes.y = 30 + 0.3f * std::sin(static_cast<float>(i) * 0.9f);
        p.Go(1.0 / 72, {});
    }
    Check(p.out.back().m.shake > 0.5f && p.out.back().m.amount > 0.1f, "its head shaken where it stands: seen");
    Pilot f;
    f.Fly(0.5, {});
    for (int i = 0; i < 90; ++i) f.Go(1.0 / 72, {0, -45.0f * static_cast<float>(i) / 72 / 72, 0});
    const float falling = f.out.back().m.pushing, calm = f.Most(0, 1e9, &Motion::shake);
    f.Fly(0.05, {});
    Check(falling < 0.05f && calm < 0.05f && f.out.back().m.shake > 0.6f && f.out.back().m.pushing > 0.5f, "falling is no push, landing is one, and it shakes");
    Pilot s;
    s.Fly(0.5, {});
    for (int i = 0; i < 72; ++i) s.Go(1.0 / 72, {0, 0, 90.0f / 72 * std::min(1.0f, static_cast<float>(i) / 10)});
    Check(s.Most(0, 1e9, &Motion::shake) < 0.2f, "a boost that comes up evenly does not shake");
}

void Cost() {
    Pilot p;
    p.out.reserve(400000);
    const auto from = std::chrono::steady_clock::now();
    p.Fly(4000, {30, 0, 90}, 20);
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - from).count() / static_cast<double>(p.out.size());
    std::printf("      a look costs about %.0f ns\n", ns);
    Check(ns < 5000, "one look a frame is nothing");
}

int Trace(const char* path) {
    std::FILE* f = nullptr;
    if (fopen_s(&f, path, "r") || !f) return 2;
    MotionLevel m;
    Look l;
    l.play = true;
    unsigned long long frame = 0;
    while (fscanf_s(f, "%llu,%lf,%f,%f,%f,%f,%f,%f,%f\n", &frame, &l.at, &l.ac.x, &l.ac.y, &l.ac.z, &l.eyes.x, &l.eyes.y, &l.eyes.z, &l.yaw) == 9) {
        l.frame = frame;
        const Motion& o = m.Tick(l, static_cast<uint64_t>(l.at * 1000));
        std::printf("%.4f,%.1f,%.1f,%.1f,%.0f,%.3f,%.3f,%.3f,%.3f,%.3f\n", l.at, o.velocity.x, o.velocity.y, o.velocity.z, level::Len(o.push), o.shake, o.moving, o.pushing, o.turning, o.amount);
    }
    std::fclose(f);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 3 && !std::strcmp(argv[1], "--trace")) return Trace(argv[2]);
    Steady();
    Turns();
    Seat();
    Clock();
    Rates();
    Real();
    Hops();
    Own();
    Breaks();
    Shakes();
    Cost();
    std::printf(g_failures ? "FAILED (%d failures)\n" : "all passed (%d failures)\n", g_failures);
    return g_failures != 0;
}
