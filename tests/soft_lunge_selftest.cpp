// The lunge that begins and ends softly (src/push/SoftLunge.h and PushMath.h, docs/SWORD-PUSH.md "The soft lunge"): the lunges of run97 as the log has them, flown
// by the present push and by the soft one through a game that plays the movement step as it was read in the exe. Does it get there, when, and how much does the
// pilot's speed change from one frame to the next?
//      --csv <file>   both, a line a frame: which, hz, seconds, m/s of the AC along the way, metres left
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include "comfort/MotionLevel.h"
#include "comfort/SteadyExpect.h"
#include "hard_lunge_before.h"
#include "push/PushConfig.h"
#include "push/PushMath.h"
#include "push/SoftLunge.h"

using namespace rv::swordpush;

namespace {

int g_failures = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    g_failures += ok ? 0 : 1;
}
std::string Text(const char* f, double a = 0, double b = 0, double c = 0, double d = 0, double e = 0) {
    char s[400];
    std::snprintf(s, sizeof(s), f, a, b, c, d, e);
    return s;
}

// One swing and all that is around it.
struct Case {
    const char* name = "";
    float room = 25;           // metres to where it stops
    float strength = 1;
    bool air = false;
    V3 own{0, 0, 27};          // the AC's own: z is at the enemy
    float flown = 0;           // seconds until it hit in the recording; 0: not flown
    float hz = 72;
    bool pull = true;
    // What goes wrong on the way, by the real seconds since the swing.
    std::function<V3(float, V3)> ownAt;           // the AC's own velocity
    std::function<V3(float)> foeSpeed;            // m/s in the world's time
    std::function<float(float)> world;            // the world's speed
    std::function<bool(int)> lost;                // the game does not take the ask of this frame
    std::function<int(int)> skipped;              // so many frames our thread did not see
    float wall = 1e9f, goneAt = 1e9f, heldUntil = 0, raiseAt = -1, nextAt = -1;
    bool kill = false;                            // the blow kills, and the world goes slow
};
struct Frame {
    float t = 0, speed = 0, room = 0;             // real s; m/s along the way; metres
};
struct Flown {
    End end = End::None;
    float hit = -1, away = -1;                    // real seconds: the blow; the end of the push
    float jolt = 0, joltAt = 0;                   // the pilot's m/s from one frame to the next, at the most
    float start = 0, stop = 0;                    // ... until the blow, and after it
    float top = 0, left = 0, nearest = 1e9f, went = 0, over = 0, distance = 0;
    V3 last;                                      // the AC's velocity when all is over
    std::vector<Frame> frames;
    std::vector<V3> asks;
};

const Config kWords = ParseConfig("").config;

template <class P, class In, class Out>
Flown Fly(const Case& c, bool soft) {
    Flown r;
    const Config& w = kWords;
    AimIn a;
    a.ac = {0, c.air ? 40.0f : 0.0f, 0};
    a.air = c.air;
    a.view = {0, 0, 1};
    Foe foe{{0, a.ac.y, c.room + w.stopShort + 4}, 4, 10, 7};
    Aim aim;
    aim.at = At::Reticle, aim.foe = 0;
    WayTo(a, foe, w, &aim);
    V3 own = c.own, real = c.own, added;
    P push;
    soft::LetGo letGo;
    soft::Pace pace;
    double now = 5;
    auto speedOf = [&](float t) { return c.world ? c.world(t) : 1.0f; };
    double killedAt = -1;
    auto worldNow = [&] {
        float s = speedOf(static_cast<float>(now - 5));
        if (killedAt >= 0) {
            const float t = std::clamp(static_cast<float>(now - killedAt) / 0.1f, 0.0f, 1.0f);
            s = 1 - 0.7f * t * t * (3 - 2 * t);
        }
        return s;
    };
    float strength = c.strength;
    auto begin = [&](const V3& did) {
        if constexpr (std::is_same_v<P, Push>) {
            const Softly s{did, worldNow()};
            return c.pull ? push.Pull(w, strength, c.air, aim, own, now, soft ? &s : nullptr) : push.Start(w, strength, c.air, aim, own, now, soft ? &s : nullptr);
        } else {
            (void)did;
            return c.pull ? push.Pull(w, strength, c.air, aim, own, now) : push.Start(w, strength, c.air, aim, own, now);
        }
    };
    if (!begin({})) return r;
    r.distance = push.Distance();
    V3 before = real * (worldNow() / soft::kYours), ask;
    bool have = false, raised = false, next = false;  // have: an ask is written
    int quiet = 2, seen = 0, blind = 0;
    float gameDt = worldNow() / c.hz;
    r.frames.push_back({0, Dot(real, aim.way), aim.room});
    for (int i = 0; i < 900; ++i) {
        const float t = static_cast<float>(now - 5);
        // Our thread, after the game's step: the way, the push, the ask.
        if (c.skipped && !blind) blind = c.skipped(i);
        const bool looks = !blind || !blind--;
        if (looks) {
            WayTo(a, foe, w, &aim);
            const V3 foeGoes = pace.Step(foe.at, static_cast<uint32_t>(++seen), gameDt);
            if (c.raiseAt >= 0 && t >= c.raiseAt && !raised) raised = true, push.Raise(w, 1, aim.room, now);
            if (c.nextAt >= 0 && t >= c.nextAt && !next) {  // the next swing goes on from here
                next = true;
                foe.at = foe.at + V3{12, 0, 6};
                WayTo(a, foe, w, &aim);
                if constexpr (std::is_same_v<P, Push>)
                    if (soft && push.Runs()) letGo.Begin(push.Easing(), aim.way, now);  // as SwordPush.cpp Begin: it lets go, unless the next one goes on from it
                if (begin(real - own)) letGo.Stop();
                else r.end = End::Next, r.away = t, r.left = aim.room;  // in reach already: no way to go
            }
            In in;
            in.now = now, in.dt = gameDt, in.own = own, in.real = real, in.way = aim.way, in.room = aim.room;
            if constexpr (std::is_same_v<P, Push>) in.foe = foeGoes, in.world = worldNow();
            Out o;
            if (push.Runs()) {
                End e = End::None;
                if (t >= c.goneAt || killedAt >= 0) push.Stop(), e = End::Gone;
                else e = push.Step(in, &o);
                if (e != End::None) {
                    r.end = e, r.away = t;
                    r.left = aim.room;
                    if constexpr (std::is_same_v<P, Push>)
                        if (soft && e != End::Stuck) letGo.Begin(push.Easing(), aim.way, now);
                }
            }
            have = false;
            if (push.Runs()) ask = o.ask, have = Len(ask) > 0.05f;
            else if (letGo.On()) have = letGo.Step(real - own, gameDt, worldNow(), now, &ask);
            else ask = {}, have = false;
            if (!push.Runs() && !have) ask = {}, have = true;  // Mover::Rest
            r.asks.push_back(ask);
        } else {
            have = false;
        }
        // The game's step (bridge/MoveObjects.h).
        gameDt = worldNow() / c.hz;
        if (c.ownAt) own = c.ownAt(t, own);
        if (have) {
            if (!(c.lost && c.lost(i))) added = ask;
            quiet = 0;
        } else if (++quiet >= 2) {
            added = {};
        }
        if (t < c.heldUntil) real = {};
        else {
            V3 to = a.ac + (own + added) * gameDt;
            to.z = std::min(to.z, c.wall);
            real = (to - a.ac) * (1 / gameDt);
            a.ac = to;
        }
        if (c.foeSpeed) foe.at = foe.at + c.foeSpeed(t) * gameDt;
        now += 1.0 / c.hz;
        // What the pilot sees.
        const V3 sees = real * (worldNow() / soft::kYours);
        const float jolt = Len(sees - before);
        before = sees;
        WayTo(a, foe, w, &aim);
        const float after = static_cast<float>(now - 5);
        if (jolt > r.jolt) r.jolt = jolt, r.joltAt = after;
        (r.hit < 0 ? r.start : r.stop) = std::max(r.hit < 0 ? r.start : r.stop, jolt);
        r.top = std::max(r.top, Len(real));
        r.went = Len(a.ac - V3{0, c.air ? 40.0f : 0.0f, 0});
        r.nearest = std::min(r.nearest, aim.room);
        r.frames.push_back({after, Dot(real, aim.way), aim.room});
        if (c.pull && r.hit < 0 && t < c.goneAt && aim.gap <= w.stopShort + kMeet && (push.Runs() || r.away >= 0)) {
            const Frame& p = r.frames[r.frames.size() - 2];
            r.hit = p.room > kMeet ? p.t + (after - p.t) * (p.room - kMeet) / std::max(p.room - aim.room, 1e-3f) : after;
            if (c.kill) killedAt = now;
        }
        r.last = real;
        if (a.ac.z >= c.wall || t < c.heldUntil) own.z = 0;
        if (!push.Runs() && !letGo.On() && Len(added) == 0) {
            r.over = after;
            if (r.over > r.away + 0.15f || c.goneAt < 1e8f) break;
        }
    }
    return r;
}
Flown Hard(const Case& c) { return Fly<before::Push, before::PushIn, before::PushOut>(c, false); }
Flown Now(const Case& c) { return Fly<Push, PushIn, PushOut>(c, false); }
Flown Soft(const Case& c) { return Fly<Push, PushIn, PushOut>(c, true); }

// run97, 2026-12-26: what the log says of each swing: the way, its strength, on the ground or in the air, the AC's own speed at the enemy, and when it hit.
std::vector<Case> Run97() {
    std::vector<Case> all;
    auto add = [&](const char* name, float room, float strength, bool air, V3 own, float flown, bool pull = true) {
        Case c;
        c.name = name, c.room = room, c.strength = strength, c.air = air, c.own = own, c.flown = flown, c.pull = pull;
        all.push_back(c);
    };
    add("swing 8", 24.8f, 0.25f, false, {0, 0, 27}, 0.22f);
    add("swing 9, the kill", 26.6f, 0.76f, false, {0, 0, 27}, 0.12f);
    add("swing 11, falling", 61.3f, 1, true, {0, -71.4f, 135}, 0.33f);
    add("swing 13, the stab", 3.3f, 1, false, {0, 0, 115}, 0);
    // From runs 71 and 96: from standing, and the longest that were flown.
    add("run71 swing 1", 56.6f, 1, false, {0, 0, 28}, 0.40f);
    add("run96 swing 3", 40.8f, 1, false, {0, 0, 0}, 0.27f);
    add("run96 swing 13", 20.7f, 0.99f, false, {0, 0, 19}, 0.13f);
    add("run81 swing 5", 62.6f, 1, true, {0, 20.6f, 46}, 0.51f);
    return all;
}
std::vector<Case> Ranges() {
    std::vector<Case> all;
    for (const float d : {10.0f, 25.0f, 60.0f, 84.0f}) {
        Case c;
        c.name = d == 10 ? "10 m" : d == 25 ? "25 m" : d == 60 ? "60 m" : "84 m, the farthest";
        c.room = d, c.air = d > 64, c.own = {};
        all.push_back(c);
    }
    return all;
}

// How the present one was really flown, from our own arm traces (docs/ARM-TRUTH.md): the frame's time in tenths of a millisecond, the game's frames in it, and the
// AC's way in millimetres; without its turns: with them run78's is 27 (docs/COMFORT.md). run71 swing 2 (17.4 m, from walking, 110 frames a second) and run78 swing 1 (16.5 m, 41 frames a second).
struct Step {
    int ms10, frames, mm;
};
constexpr Step kRun71[] = {{96, 1, 267},  {78, 1, 262},   {99, 1, 259},   {380, 2, 797},  {80, 1, 273},  {91, 1, 2006}, {94, 1, 1891}, {95, 1, 1891}, {97, 1, 1884},
                           {96, 1, 1410}, {117, 1, 1383}, {90, 1, 1401},  {91, 1, 1007},  {80, 1, 1030}, {84, 1, 745},  {88, 1, 740},  {100, 1, 493}, {123, 1, 397}};
constexpr Step kRun78[] = {{216, 1, 1084}, {245, 1, 992}, {232, 1, 1012}, {253, 1, 1061}, {227, 1, 5668}, {281, 1, 5906}, {204, 1, 2486}, {271, 1, 1349}, {242, 1, 675}, {267, 1, 950}};
template <size_t N>
float JoltOf(const Step (&steps)[N], float beat) {
    float most = 0, was = 0;
    for (size_t i = 0; i < N; ++i) {
        const float v = static_cast<float>(steps[i].mm) * 0.001f / (beat * static_cast<float>(steps[i].frames)) / soft::kYours;
        if (i) most = std::max(most, std::fabs(v - was));
        was = v;
    }
    return most;
}

float Smooth(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}
// The most a soft one may change in one frame, the pilot's m/s: kMost, a little more while it brakes.
float Allowed(float hz) { return soft::kMost * soft::kBrake / hz / soft::kYours * 1.02f; }

Case Of(const char* name, float room, float strength = 1, bool air = false, V3 own = {0, 0, 27}) {
    Case c;
    c.name = name, c.room = room, c.strength = strength, c.air = air, c.own = own;
    return c;
}

void Say(const Case& c, const Flown& h, const Flown& s) {
    std::printf("      %-22s before: hit %6.3f, %4.1f m/s of yours in one frame, top %3.0f | soft: hit %6.3f, %4.1f, top %3.0f, %.2f s until it has let go (%s)\n", c.name, h.hit, h.jolt, h.top, s.hit, s.jolt, s.top, s.over,
                EndText(s.end));
}

// ---- The lunges as they were flown -----------------------------------------------------------------------------------------

void TestFlown(FILE* csv) {
    const float run71 = JoltOf(kRun71, 0.00905f), run78 = JoltOf(kRun78, 0.0243f);
    Case like = Of("run71 swing 2", 17.4f, 1, false, {0, 0, 31});
    const Flown sim = Hard(like);
    Check(run71 > 22 && run78 > 22 && std::fabs(sim.start - run71) < 2, Text("as it was recorded: %.1f and %.1f m/s of the pilot's in one frame (runs 71 and 78); the made-up game here says %.1f for the first", run71, run78, sim.start));
    for (const float hz : {60.0f, 72.0f, 90.0f, 144.0f}) {
        std::printf("      ---- %.0f frames a second\n", hz);
        bool there = true, soon = true, asFlown = true, place = true, soft1 = true, slower = true;
        float worst = 0, before = 100, late = 0;
        for (auto list : {Run97(), Ranges()})
            for (Case c : list) {
                c.hz = hz;
                const Flown h = Hard(c), s = Soft(c);
                Say(c, h, s);
                there &= h.hit >= 0 && s.hit >= 0 && s.end == End::Close;
                soon &= s.hit <= h.hit + 0.09f;
                late = std::max(late, s.hit - h.hit);
                asFlown &= c.flown == 0 || s.hit <= c.flown + 0.12f;
                // It stops where the other does; one that comes with a speed of its own goes on from there, up to a frame of it.
                place &= c.own.z == 0 ? std::fabs(h.went - s.went) <= 0.2f : std::fabs(h.left - s.left) <= 0.2f + c.own.z / hz;
                soft1 &= s.jolt <= Allowed(hz);
                worst = std::max(worst, s.jolt);
                if (c.room > 5) before = std::min(before, h.jolt), slower &= s.top < h.top;
                if (csv)
                    for (const auto* f : {&h, &s})
                        for (const Frame& x : f->frames) std::fprintf(csv, "%s,%s,%.0f,%.4f,%.2f,%.3f\n", c.name, f == &h ? "hard" : "soft", hz, x.t, x.speed, x.room);
            }
        Check(there, Text("%.0f frames a second: every lunge gets there, and lands", hz));
        Check(place, "... where the other does, within 0.2 m");
        Check(soon && asFlown, Text("... at most %.2f s after the other, and never more than 0.12 s after the recorded blow", late));
        Check(soft1 && worst * hz / 72 < 3.5f && before > 10, Text("... and never more than %.1f m/s of the pilot's in one frame, where it was %.1f at least", worst, before));
        Check(slower, "... with a lower speed at the top");
    }
}

// A smooth curve: the change of speed itself grows and goes, it is not there at once.
void TestRound() {
    Case c = Of("", 60, 1, false, {});
    c.hz = 144;
    const Flown s = Soft(c);
    std::vector<float> change;
    for (size_t i = 1; i < s.frames.size(); ++i) change.push_back((s.frames[i].speed - s.frames[i - 1].speed) / soft::kYours);
    float most = 0, turn = 0;
    for (const float x : change) most = std::max(most, std::fabs(x));
    for (size_t i = 1; i < change.size(); ++i) turn = std::max(turn, std::fabs(change[i] - change[i - 1]));
    Check(change[0] > 0.05f && change[0] < 0.5f * most && change[1] > change[0] && turn < 0.7f * most,
          Text("rounded: %.2f, %.2f, %.2f m/s in the first three frames at 144 a second, %.2f at the most", change[0], change[1], change[2], most));
}

// ---- To the bit as before --------------------------------------------------------------------------------------------------

void TestBits() {
    int flights = 0, asks = 0, wrong = 0;
    std::mt19937 rng(97);
    auto roll = [&](float lo, float hi) { return lo + (hi - lo) * static_cast<float>(rng()) / 4294967295.0f; };
    for (int i = 0; i < 3000; ++i) {
        Case c;
        c.room = roll(1, 88), c.strength = roll(0, 1), c.air = rng() & 1, c.pull = rng() % 4 != 0;
        c.own = {roll(-90, 90), c.air ? roll(-80, 40) : 0, roll(-60, 160)};
        c.hz = roll(40, 150);
        const V3 foe{roll(-90, 90), 0, roll(-90, 90)};
        if (rng() & 1) c.foeSpeed = [foe](float) { return foe; };
        if (rng() % 3 == 0) c.raiseAt = roll(0, 0.2f);
        if (rng() % 3 == 0) c.wall = roll(5, 60);
        if (rng() % 3 == 0) c.lost = [](int k) { return k % 3 == 1; };
        if (rng() % 4 == 0) c.nextAt = roll(0.05f, 0.3f);
        if (rng() % 5 == 0) c.heldUntil = roll(0, 0.4f);
        const Flown was = Hard(c), is = Now(c);
        ++flights;
        asks += static_cast<int>(was.asks.size());
        wrong += was.asks.size() != is.asks.size() || std::memcmp(was.asks.data(), is.asks.data(), was.asks.size() * sizeof(V3)) || was.end != is.end || was.hit != is.hit;
    }
    // `way carry` and the plain push that goes on after its wind-up, straight.
    for (int i = 0; i < 20000; ++i) {
        before::Push a;
        Push b;
        Aim aim;
        aim.reaches = rng() & 1, aim.room = roll(0, 60);
        const V3 own{roll(-30, 30), 0, roll(-30, 90)};
        const float strength = roll(0, 1);
        wrong += a.Start(kWords, strength, i & 1, aim, own, 1) != b.Start(kWords, strength, i & 1, aim, own, 1);
        double now = 1;
        for (int k = 0; k < 60; ++k, now += roll(0.004f, 0.03f)) {
            if (k == 30) wrong += a.More(kWords, 1, 50, own, now) != b.More(kWords, 1, 50, own, now);
            if (k == 5) a.Raise(kWords, roll(0, 0), aim.room, now), b.Raise(kWords, 0, aim.room, now);
            before::PushIn x;
            PushIn y;
            x.now = y.now = now, x.dt = y.dt = roll(0.004f, 0.03f), x.own = y.own = own, x.real = y.real = {0, 0, roll(0, 150)}, x.way = y.way = aim.way, x.room = y.room = roll(-1, 60);
            y.foe = {1, 2, 3}, y.world = 0.3f;  // what only a soft one looks at
            before::PushOut p;
            PushOut q;
            wrong += a.Step(x, &p) != b.Step(y, &q) || std::memcmp(&p, &q, sizeof(p)) || a.Given() != b.Given() || a.Gone() != b.Gone() || a.Seconds() != b.Seconds() || a.Distance() != b.Distance();
            ++asks;
        }
    }
    Check(!wrong && asks > 500000, Text("without `steady`: %.0f flights and %.0f steps, the same bits as before the soft one came", flights + 20000, asks));
}

// ---- What can go wrong on the way ------------------------------------------------------------------------------------------

void TestTrouble() {
    auto both = [](const Case& c, Flown* h, Flown* s) {
        *h = Hard(c), *s = Soft(c);
        Say(c, *h, *s);
    };
    Flown h, s;
    // The game misses an ask that comes between its look for one and the end of its step. It goes on as fast as before, and the next one goes on from that.
    for (const int of : {2, 3, 6}) {
        Case c = Of(of == 2 ? "every 2nd ask lost" : of == 3 ? "2 of 3 asks lost" : "lost, five in a row", 40);
        c.lost = [of](int i) { return i % of != 1 % of; };
        both(c, &h, &s);
        Check(s.hit >= 0 && s.end == End::Close && s.jolt <= Allowed(c.hz) && s.nearest > -2.5f - 0.0f - 27 * 0.4f && s.left > -1.5f, Text("asks lost: it gets there all the same (%.2f s), as softly (%.1f m/s in one frame)", s.hit, s.jolt));
    }
    {
        Case c = Of("a frame unseen", 40);
        c.skipped = [](int i) { return i == 9 ? 1 : 0; };
        both(c, &h, &s);
        Check(s.hit >= 0 && s.hit < h.hit + 0.09f && s.jolt <= Allowed(c.hz), Text("one frame our thread did not see: no jump by it (%.1f)", s.jolt));
    }
    {
        Case c = Of("gone in the middle", 50);
        c.goneAt = 0.2f;
        both(c, &h, &s);
        Check(s.end == End::Gone && s.hit < 0 && s.jolt <= Allowed(c.hz) && s.over < 0.2f + 0.16f && Len(s.last - c.own) < 0.1f,
              Text("the enemy is gone in the middle, at %.0f m/s: it lets go within %.2f s, softly (%.1f), and the AC flies on as it did", s.top, s.over - 0.2f, s.jolt));
    }
    {
        Case c = Of("80 m/s aside", 40, 1, true);
        c.foeSpeed = [](float t) { return V3{t > 0.12f ? 80.0f : 0, 0, 0}; };
        both(c, &h, &s);
        Check(s.hit >= 0 && s.jolt <= Allowed(c.hz), Text("one that dashes aside at 80 m/s in the middle is met (%.2f s), softly (%.1f)", s.hit, s.jolt));
        c.name = "80 m/s away";
        c.foeSpeed = [](float t) { return V3{0, 0, t > 0.12f ? 80.0f : 0}; };
        both(c, &h, &s);
        Check(s.hit >= 0 && s.jolt <= Allowed(c.hz), Text("one that runs at 80 m/s is met (%.2f s), softly (%.1f)", s.hit, s.jolt));
        c.name = "80 m/s at us";
        c.foeSpeed = [](float t) { return V3{0, 0, t > 0.12f ? -80.0f : 0}; };
        both(c, &h, &s);
        Check(s.hit >= 0 && s.hit < h.hit + 0.05f && s.jolt <= Allowed(c.hz) && s.left > -1.5f, Text("one that comes at 80 m/s is met (%.2f s), softly (%.1f)", s.hit, s.jolt));
        c.name = "260 m/s away";
        c.foeSpeed = [](float) { return V3{0, 0, 260}; };
        both(c, &h, &s);
        Check(s.end == End::Away && s.hit < 0 && s.away < h.away + 0.15f && s.jolt <= Allowed(c.hz), Text("one that is faster than we are gets away, and that is the end of it (%.2f s)", s.away));
    }
    {
        Case c = Of("a wall half way", 50);
        c.wall = 25;
        both(c, &h, &s);
        Check(s.end == End::Stuck && s.hit < 0 && Len(s.last) < 0.1f && s.away < h.away + 0.1f, Text("a wall half way: it stops there (%.2f s), and hits nobody behind it", s.away));
        c.name = "a wall at once", c.wall = 0, c.own = {};
        both(c, &h, &s);
        Check(s.end == End::Stuck && s.away < 0.45f && s.went == 0, "a wall right ahead: it gives up as soon as the other does");
        c = Of("held for 0.25 s", 40, 1, false, {});
        c.heldUntil = 0.25f;
        both(c, &h, &s);
        Check(s.hit >= 0 && s.jolt <= Allowed(c.hz) && h.jolt > 20, Text("held by the game's own move for a quarter of a second: it gets there, and begins softly (%.1f, was %.1f)", s.jolt, h.jolt));
    }
    {
        Case c = Of("the energy runs out", 60, 1, true, {0, 0, 135});
        c.ownAt = [](float t, V3) { return V3{0, 0, t > 0.15f ? 20.0f : 135}; };
        both(c, &h, &s);
        Check(s.hit >= 0 && s.hit < h.hit + 0.06f, Text("the boost it came on ends in the middle: it is there by %.2f s, %.2f s after the other", s.hit, s.hit - h.hit));
        c = Of("a boost begins", 50);
        c.ownAt = [](float t, V3) { return V3{0, 0, t > 0.15f ? 140.0f : 27}; };
        both(c, &h, &s);
        Check(s.hit >= 0 && s.hit < h.hit + 0.06f && s.jolt < 113 / soft::kYours + 0.5f, Text("the pilot's own boost begins in the middle: %.1f m/s in one frame, and that is the boost's", s.jolt));
        c = Of("it falls faster", 60, 1, true, {0, -20, 30});
        c.ownAt = [](float t, V3) { return V3{0, -20 - 45 * t, 30}; };
        both(c, &h, &s);
        Check(s.hit >= 0 && s.jolt <= Allowed(c.hz) && h.jolt > 20, "falling: the fall is held up, and given back, softly");
        c = Of("a strafe of 80", 40, 1, false, {80, 0, 0});
        both(c, &h, &s);
        Check(s.hit >= 0 && s.jolt <= Allowed(c.hz), "strafing at 80 m/s: the same");
    }
    {
        Case c = Of("the swing gets faster", 45, 0.1f);
        c.raiseAt = 0.08f;
        const float alone = Soft(Of("", 45, 0.1f)).hit;
        both(c, &h, &s);
        Check(s.hit >= 0 && s.hit < alone - 0.05f && s.jolt <= Allowed(c.hz), Text("a swing that gets faster on the way is there sooner: %.2f s and not %.2f", s.hit, alone));
        c = Of("the next swing", 45);
        c.nextAt = 0.15f;
        both(c, &h, &s);
        Check(s.hit >= 0 && s.jolt <= Allowed(c.hz), Text("the next swing, at one beside it: it goes on from the speed it has (%.1f)", s.jolt));
    }
}

// Anything at all: it always ends, asks for nothing the bridge refuses, and is never hard by itself.
void TestAny() {
    std::mt19937 rng(98);
    auto roll = [&](float lo, float hi) { return lo + (hi - lo) * static_cast<float>(rng()) / 4294967295.0f; };
    int flights = 0, hits = 0, hardHits = 0, never = 0;
    float ask = 0, jolt = 0, longest = 0, extra = 0;
    for (int i = 0; i < 4000; ++i) {
        Case c;
        c.air = rng() & 1, c.strength = roll(0, 1);
        c.room = roll(1, (c.air ? kWords.magnetAir : kWords.magnetGround).At(c.strength) - 5.5f);
        c.own = {roll(-90, 90), c.air ? roll(-90, 50) : 0, roll(-100, 160)};
        c.hz = roll(45, 150);
        const V3 foe{roll(-90, 90), 0, roll(-90, 90)};
        if (rng() & 1) c.foeSpeed = [foe](float) { return foe; };
        if (rng() % 3 == 0) c.raiseAt = roll(0, 0.2f);
        if (rng() % 3 == 0) c.lost = [](int k) { return k % 3 == 1; };
        if (rng() % 4 == 0) c.nextAt = roll(0.05f, 0.3f);
        if (rng() % 4 == 0) c.goneAt = roll(0, 0.5f);
        if (rng() % 4 == 0) c.kill = true;
        if (rng() % 6 == 0) c.heldUntil = roll(0, 0.4f);
        const Flown h = Hard(c), s = Soft(c);
        ++flights;
        if (h.distance == 0) continue;  // too near for one
        never += s.away < 0 || (s.over == 0 && c.goneAt > 1e8f);
        for (const V3& a : s.asks) ask = std::max(ask, std::isfinite(Len(a)) ? Len(a) : 1e9f);
        // (what the game itself does to the AC, a hold, and slow motion's own way in, are not the push's)
        if (c.heldUntil == 0 && !c.kill) jolt = std::max(jolt, s.jolt / (Allowed(c.hz) + soft::kGone / soft::kYours));  // the last bit is dropped
        longest = std::max(longest, s.away);
        if (h.hit >= 0 && s.hit >= 0) extra = std::max(extra, s.hit - h.hit);
        hits += s.hit >= 0, hardHits += h.hit >= 0;
    }
    std::printf("      %d flights at random: %d blows land, %d before; at most %.2f s later; the longest took %.2f s; the largest ask %.0f m/s; the hardest change %.2f of what is allowed\n", flights, hits, hardHits, extra, longest, ask, jolt);
    Check(!never && ask <= soft::kAskMost + 0.1f && ask < 300, "whatever happens: each one ends, and never asks for more than the bridge takes");
    Check(jolt <= 1, "... and none is harder than allowed");
    Check(hits >= hardHits, "... and no fewer blows land than before");
}

// The blow kills: the enemy is gone, and the world goes slow within 0.1 s (blade/KillSlow.h). What the pilot sees is the AC's speed times the world's.
void TestSlow() {
    Case c = Of("it kills", 26.6f, 0.76f);
    c.kill = true;
    Flown h = Hard(c), s = Soft(c);
    Say(c, h, s);
    Check(s.end == End::Gone && s.hit >= 0 && s.jolt <= Allowed(c.hz) && s.stop < 0.5f * h.stop && Len(s.last - c.own) < 0.1f,
          Text("a kill, and slow motion from the arrival on: %.1f m/s of the pilot's in one frame after it, was %.1f", s.stop, h.stop));
    c = Of("slow in the middle", 45);
    c.world = [](float t) { return 1 - 0.7f * Smooth((t - 0.1f) / 0.1f); };
    h = Hard(c), s = Soft(c);
    Say(c, h, s);
    // (the slow motion's own way in is up to 4 m/s: docs/COMFORT.md)
    Check(s.hit >= 0 && s.hit < h.hit + 0.09f && s.jolt < Allowed(c.hz) + 1, Text("the world goes slow in the middle: there %.2f s after the other", s.hit - h.hit));
    c = Of("begun in slow motion", 45);
    c.world = [](float t) { return 0.3f + 0.7f * Smooth((t - 1.2f) / 0.3f); };
    h = Hard(c), s = Soft(c);
    Say(c, h, s);
    Check(s.hit >= 0 && s.hit < h.hit + 0.09f && s.jolt <= Allowed(c.hz), Text("a second swing in slow motion: there %.2f s after the other, as softly to the eye (%.1f)", s.hit - h.hit, s.jolt));
    c = Of("slow, then not", 60);
    c.world = [](float t) { return 0.3f + 0.7f * Smooth((t - 0.1f) / 0.3f); };
    h = Hard(c), s = Soft(c);
    Say(c, h, s);
    Check(s.hit >= 0 && s.hit < h.hit + 0.09f && s.jolt <= Allowed(c.hz), Text("the world comes back on the way: there %.2f s after the other (%.1f)", s.hit - h.hit, s.jolt));
}

// The push of a swing with nobody in reach.
void TestPlain() {
    struct One {
        const char* name;
        float hull, strength;
        bool air;
        V3 own;
    };
    for (const One& o : {One{"plain, ground", 80, 1, false, {}}, One{"plain, light", 80, 0, false, {0, 0, 27}}, One{"plain, air", 80, 1, true, {}}, One{"plain, before an enemy", 6, 1, true, {}}}) {
        Case c = Of(o.name, o.hull, o.strength, o.air, o.own);
        c.pull = false;
        const Flown h = Hard(c), s = Soft(c);
        Say(c, h, s);
        const float hard = h.went - c.own.z * h.over, soft1 = s.went - c.own.z * s.over;  // what the push did
        Check(std::fabs(hard - soft1) < 0.35f && s.jolt <= Allowed(c.hz) && s.away < h.away + 0.12f && s.jolt < 0.55f * h.jolt,
              Text("a push with nobody in reach: %.1f m, as before (%.1f); %.1f m/s in one frame, was %.1f; %.2f s longer", soft1, hard, s.jolt, h.jolt, s.away - h.away));
    }
    Case c = Of("plain, a wall", 80, 1, false, {});
    c.pull = false, c.wall = 0;
    const Flown s = Soft(c);
    Check(s.end == End::Stuck && s.away < 0.3f, "... and a wall ends it");
    // Its wind-up had its push, and then comes the cut.
    Push p;
    Aim aim;
    aim.at = At::Reticle, aim.reaches = true, aim.room = 100, aim.way = {0, 0, 1};
    const Softly still;
    double now = 0;
    V3 real;
    float all = 0, most = 0;
    soft::LetGo end;
    auto run = [&] {
        for (int i = 0; i < 200 && (p.Runs() || end.On()); ++i, now += 1.0 / 90) {
            PushIn in;
            in.now = now, in.dt = 1.0f / 90, in.way = {0, 0, 1}, in.real = real;
            PushOut o;
            if (p.Runs() && p.Step(in, &o) != End::None) end.Begin(p.Easing(), in.way, now);
            if (!p.Runs() && !end.Step(real, in.dt, 1, now, &o.ask)) o.ask = {};
            most = std::max(most, Len(o.ask - real));
            real = o.ask;
            all += real.z / 90;
        }
    };
    p.Start(kWords, 0, false, aim, {}, now, &still);
    run();
    const float first = all;
    now += 0.4;
    const bool more = p.More(kWords, 1, 100, {}, now, &still);
    run();
    Check(more && std::fabs(first - 4) < 0.3f && std::fabs(all - 8) < 0.5f && most / soft::kYours <= Allowed(90), Text("a wind-up at %.1f m, then the cut: %.1f in all, softly", first, all));
}

// ---- The view ------------------------------------------------------------------------------------------------------------------

// The lunge is ours, so the view may begin to close as it begins (comfort/SteadyExpect.h), and not when the measure has seen it.
void TestView() {
    using namespace rv;
    for (const bool hard : {true, false}) {
        const Case c = Of("", 40);
        const Flown f = hard ? Hard(c) : Soft(c);
        comfort::MotionLevel level;
        const auto look = [&](float t, float z) {
            comfort::Look l;
            l.frame = static_cast<uint64_t>(std::lround((t + 1) * c.hz)) + 1;
            l.at = 10 + static_cast<double>(t);
            l.ac = l.eyes = {0, 0, z};
            l.play = true;
            return level.Tick(l, static_cast<uint64_t>(l.at * 1000));
        };
        for (int i = -40; i < 0; ++i) look(static_cast<float>(i) / c.hz, c.own.z * static_cast<float>(i) / c.hz);
        comfort::Expect({}, 10000);
        float with = 0, without = 0, fast = 0, z = 0;
        for (const Frame& x : f.frames) {
            if (x.t > 0) z += x.speed / c.hz;
            const comfort::Motion m = look(x.t, z);
            if (fast == 0 && x.speed > 27 + 0.5f * (f.top - 27)) {  // half of the lunge's speed
                fast = x.t;
                without = m.amount;
                with = comfort::WithExpected(m, comfort::LatestExpected(), static_cast<uint32_t>((10 + x.t) * 1000)).amount;
            }
        }
        if (hard) std::printf("      the view, when half the speed is there: as before after %.3f s, closed to %.2f\n", fast, without);
        else Check(with > 0.75f && with > without + 0.05f, Text("... softly after %.3f s: closed to %.2f; without a word of it beforehand %.2f", fast, with, without));
    }
}

// What it takes: our own thread's, as a swing begins and once a frame.
void TestCost() {
    using Clock = std::chrono::steady_clock;
    Aim aim;
    aim.foe = 0, aim.reaches = true, aim.room = 84, aim.gap = 90, aim.way = {0, 0, 1};
    const Softly still;
    Push p;
    float sum = 0;
    const auto a = Clock::now();
    for (int i = 0; i < 2000; ++i) p.Pull(kWords, static_cast<float>(i % 100) * 0.01f, true, aim, {0, 0, 20}, 0, &still), sum += p.Seconds();
    const auto b = Clock::now();
    int steps = 0;
    for (int i = 0; i < 2000; ++i) {
        p.Pull(kWords, static_cast<float>(i % 100) * 0.01f, true, aim, {0, 0, 20}, 0, &still);
        PushIn in;
        in.dt = 0.0139f, in.way = {0, 0, 1}, in.room = 80, in.own = {0, 0, 20}, in.real = {0, 0, 20};
        PushOut o;
        for (int k = 0; k < 30 && p.Step(in, &o) == End::None; ++k) in.real = in.own + o.ask, in.now += 0.0139, sum += o.add, ++steps;
    }
    const auto d = Clock::now();
    const double plan = std::chrono::duration<double, std::micro>(b - a).count() / 2000, step = (std::chrono::duration<double, std::micro>(d - b).count() - plan * 2000) * 1000 / steps;
    Check(sum > 0 && plan < 500 && steps == 60000, Text("on this PC: %.0f us as a swing begins, %.0f ns a frame", plan, step));
}

}  // namespace

int main(int argc, char** argv) {
    FILE* csv = nullptr;
    if (argc == 3 && !std::strcmp(argv[1], "--csv") && fopen_s(&csv, argv[2], "w")) csv = nullptr;
    TestFlown(csv);
    if (csv) std::fclose(csv);
    TestRound();
    TestBits();
    TestTrouble();
    TestAny();
    TestSlow();
    TestPlain();
    TestView();
    TestCost();
    std::printf(g_failures ? "FAILED (%d failures)\n" : "all passed (%d failures)\n", g_failures);
    return g_failures != 0;
}
