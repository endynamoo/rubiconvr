// The assault boost steered with the head, up and down (src/body/BoostSteer.h, src/input/PitchInject.h, docs/BOOST-STEER.md):
// the words, what is an assault boost and what is not, the loop against a camera like the game's (late, smooth, with its own
// limit, upside down), the way back after the boost, who wins, and the value handed to the input hooks. Run:
//   build\bin\boost_steer_selftest.exe
#include <cmath>
#include <cstdio>
#include <deque>
#include <vector>

#include "body/BoostSteer.h"
#include "input/PitchInject.h"

using namespace rv::booststeer;
namespace pi = rv::pitchinject;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

// A game whose camera a stick tilts: read `late` frames later, eased in over `lag`, at `full` deg/s, never past `limit`.
struct Sim {
    Config c;
    Controller ctl;
    float cam = kRest, vel = 0, head = 0, sx = 0, sy = 0;
    float full = 55, lag = 0.05f, limit = 80, hz = 110, deadStick = 0.2f;
    int late = 3;
    bool boost = false, locked = false, pause = false, active = true, haveCam = true;
    float game = 0;  // deg/s the game tilts it itself (a lock)
    std::deque<float> sticks;
    float inject = 0, most = 0, least = 0;
    int flips = 0;

    Sim() { c.on = true; }
    void Step() {
        const float dt = 1 / hz;
        sticks.push_back(pi::Add(sx, sy, inject));  // what the game reads: the hooks' rule
        float s = 0;
        if (static_cast<int>(sticks.size()) > late) {
            s = sticks.front();
            sticks.pop_front();
        }
        if (std::fabs(s) < deadStick) s = 0;
        vel += (s * full - vel) * (lag > 0 ? 1 - std::exp(-dt / lag) : 1);
        cam += (vel + game) * dt;
        if (cam > limit) cam = limit, vel = 0;
        if (cam < -limit) cam = -limit, vel = 0;
        Inputs in;
        in.active = active;
        in.boost = boost;
        in.locked = locked;
        in.pause = pause;
        in.head = head;
        in.haveCam = haveCam;
        in.cam = cam;
        in.stickX = sx;
        in.stickY = sy;
        in.dt = dt;
        const float was = inject;
        inject = ctl.Tick(c, in);
        if (was == 0 && inject != 0) ++flips;
        if (cam > most) most = cam;
        if (cam < least) least = cam;
    }
    void Run(float seconds) {
        for (int i = 0, n = static_cast<int>(seconds * hz + 0.5f); i < n; ++i) Step();
    }
    void Mark() { most = least = cam, flips = 0; }
};

void Words() {
    ConfigParse p = ParseConfig("");
    Check(!Config{}.on && p.config.on && p.errors.empty(), "an empty file is on, no file is off");
    Check(!p.config.always && Near(p.config.gain, 1.2f) && Near(p.config.dead, 4) && Near(p.config.most, 60) && Near(p.config.rate, 120) &&
              !p.config.invert && p.config.sign == 0 && !p.config.lockAny && !p.config.probe && p.config.log,
          "the defaults are the document's");
    p = ParseConfig("always\r\nGAIN 2 # more\nmost 45\ndead 6\nrate 80\ninvert\nsign -1\nlock any\nprobe\nlog off\n");
    Check(p.errors.empty() && p.config.always && Near(p.config.gain, 2) && Near(p.config.most, 45) && Near(p.config.dead, 6) && Near(p.config.rate, 80) &&
              p.config.invert && p.config.sign == -1 && p.config.lockAny && p.config.probe && !p.config.log,
          "every word is read");
    p = ParseConfig("off\nprobe\nalways off\ninvert off");
    Check(!p.config.on && p.config.probe && !p.config.always && !p.config.invert, "`off` with `probe` only looks");
    p = ParseConfig("gain 9\nturbo\nmost\nsign 2\nalways maybe");
    Check(Near(p.config.gain, 1.2f) && Near(p.config.most, 60) && p.config.sign == 0 && !p.config.always && p.errors.find("line 1") != std::string::npos &&
              p.errors.find("'turbo'") != std::string::npos && p.errors.find("line 5") != std::string::npos,
          "what is not understood is named and changes nothing");
}

void Wants() {
    Config c;
    Check(Wanted(c, 3.9f) == 0 && Wanted(c, -4) == 0, "a glance inside the dead zone asks for nothing: level");
    Check(Near(Wanted(c, 4.5f), 0.6f, 1e-3f), "at its edge it starts from nothing, no step");
    Check(Near(Wanted(c, 30), 31.2f, 0.01f) && Near(Wanted(c, -30), -31.2f, 0.01f), "30 degrees of the head: 31 degrees of the camera, up and down");
    Check(Near(Wanted(c, 80), 60) && Near(Wanted(c, -80), -60), "never over `most`");
    c.invert = true;
    Check(Wanted(c, 30) < -30, "`invert`: up is down");
    Check(Wanted(c, std::nanf("")) == 0, "no number: level");
}

// The boosts and what is not one, as run66 had them.
bool WatchFor(BoostWatch& w, float seconds, bool button, bool noFall, float speed, float side = 0, bool hovers = false) {
    BoostIn in;
    in.ok = true;
    in.button = button;
    in.noFall = noFall;
    in.speed = speed;
    in.side = side;
    in.hovers = hovers;
    in.dt = 1 / 110.0f;
    bool on = false;
    for (int i = 0; i < static_cast<int>(seconds * 110); ++i) on = w.Tick(in) || on;
    return on;
}
void Watches() {
    BoostWatch w;
    Check(!WatchFor(w, 3, false, false, 90), "boosting along the ground at 90 m/s is not one");
    Check(!WatchFor(w, 0.5f, false, true, 155), "a quick boost, half a second at 155 m/s, is not one");
    WatchFor(w, 1, false, false, 60);
    Check(!WatchFor(w, 0.35f, false, true, 158) && !WatchFor(w, 1, false, true, 12), "the sword's lunge, and hanging in the air after it, is not one");
    WatchFor(w, 1, false, false, 30);
    Check(!WatchFor(w, 0.3f, true, false, 90), "the button alone is not one (no energy)");
    WatchFor(w, 2, false, false, 90);
    WatchFor(w, 0.1f, true, false, 60);
    Check(WatchFor(w, 0.45f, false, true, 0) && w.on() && w.byButton() && !w.reached(), "the button, then hanging still with nothing pulling it down: it begins");
    WatchFor(w, 3, false, true, 165);
    Check(w.on() && w.reached(), "and lasts while it flies");
    WatchFor(w, 0.1f, false, false, 165);
    Check(w.on(), "one or two odd frames do not end it");
    WatchFor(w, 0.3f, false, false, 120);
    Check(!w.on(), "it is over when the AC falls again");
    WatchFor(w, 2, false, false, 30);
    WatchFor(w, 0.1f, true, false, 60);
    WatchFor(w, 2.5f, false, true, 5);
    Check(!w.on(), "the button and then no speed: it was none");
    w.Reset();
    Check(WatchFor(w, 1, false, true, 160, 10), "without a button seen (a real pad): 0.7 s of fast flight along the camera");
    w.Reset();
    Check(!WatchFor(w, 2, false, true, 160, 80), "fast to the side of the camera is not one");
    w.Reset();
    WatchFor(w, 0.1f, true, true, 160);
    BoostIn gone;
    gone.dt = 0.05f;
    for (int i = 0; i < 5; ++i) w.Tick(gone);
    Check(!w.on(), "the movement no longer read: over");
}

// Real assault boosts: the AC's speed four times a second as the probe wrote it (runs 67 to 73 and 78; two legs, 141 m/s), nothing
// pulling it down until the last one or two. Two of them hit something and go on.
const std::vector<std::vector<float>> kFlights = {
    {57, 28, 147, 143, 142, 142, 142, 142, 142, 141, 141, 168, 151, 154, 184},
    {24, 0, 148, 145, 143, 143, 141, 139, 163, 153, 150, 168, 150, 146, 143, 142, 141, 141, 141, 141, 163, 142, 159, 147, 110},
    {21, 0, 147, 144, 140, 137, 138, 166, 155, 151, 147, 144, 141, 140, 140, 139, 139, 138, 138, 139, 140, 212, 140, 62, 37, 18},
    {0, 0, 145, 142, 139, 137, 138, 137, 138, 139, 139, 140, 170, 149, 244, 140, 64, 37, 19},
    {81, 37, 147, 145, 143, 140, 139, 139, 172, 185, 194, 164, 143, 159, 135, 157, 153, 149, 124},
    {80, 35, 147, 145, 143, 143, 142, 142, 142, 168, 151, 152, 147, 145, 143, 142, 142, 142, 141, 141, 141, 141, 141, 141, 167, 147, 129},
    {52, 29, 5, 146, 144, 143, 142, 191, 196, 170},
    {21, 0, 0, 146, 144, 143, 159, 175, 137, 146, 153, 160, 147, 161, 175, 129},
    {62, 38, 148, 144, 161, 159, 150, 171, 98, 53, 17},
    {25, 0, 149, 146, 144, 143, 142, 142, 125, 156, 149, 138, 158, 150, 146, 107},
};
struct Flown {
    float until = 0;    // seconds into the flight when it was over; its length if it was not
    float slowAt = 0;   // ... when it was under three quarters of the boost's speed for good
    float length = 0;
    int begun = 0;      // boosts seen in it
};
// One flight, its speeds joined up, then `after` seconds at `hover` m/s with `fall` as nothing or something pulling it down.
Flown Fly(BoostWatch& w, const std::vector<float>& v, bool hovers, float hover = 0, float after = 0, bool noFall = false, int kickAt = -1) {
    constexpr int kHz = 110;
    Flown f;
    f.length = (v.size() - 1) * 0.25f;
    BoostIn in;
    in.ok = true;
    in.hovers = hovers;
    in.dt = 1.0f / kHz;
    bool was = w.on();
    // The button just before.
    in.button = true, in.speed = v[0];
    w.Tick(in);
    in.button = false;
    f.until = f.length + after;
    const int count = static_cast<int>((f.length + after) * kHz);
    for (int i = 0; i < count; ++i) {
        const float t = i / static_cast<float>(kHz), at = t / 0.25f;
        const size_t k = static_cast<size_t>(at);
        const bool flying = t < f.length;
        const float slide = Clamp((t - f.length) / 0.4f, 0, 1);
        in.speed = flying ? v[k] + (v[k + 1] - v[k]) * (at - k) : v.back() + (hover - v.back()) * slide;
        in.noFall = flying || noFall;
        in.button = kickAt >= 0 && i >= kickAt && i < kickAt + 12;
        if (flying && in.speed >= 106) f.slowAt = t;
        const bool on = w.Tick(in);
        if (on && !was) ++f.begun;
        if (!on && was) f.until = t;
        was = on;
    }
    return f;
}
void Hovers() {
    bool whole = true, same = true;
    float fastest = 0, slowest = 1000;
    BoostWatch sortie;  // one AC through all of them, one after the other
    int early = 0;
    for (const std::vector<float>& v : kFlights) {
        BoostWatch two, four;
        const Flown a = Fly(two, v, false), b = Fly(four, v, true);
        whole = whole && b.begun == 1 && b.until >= b.slowAt;
        same = same && a.begun == 1 && b.until <= a.until + 0.02f;
        if (four.own() > 0) fastest = std::fmax(fastest, four.own()), slowest = std::fmin(slowest, four.own());
    }
    for (int round = 0; round < 3; ++round)
        for (const std::vector<float>& v : kFlights) {
            const Flown f = Fly(sortie, v, true, 60, 3, true);
            early += f.begun != 1 || f.until < f.slowAt || sortie.on();
        }
    std::printf("      the boost's own speed, measured in each of %d real flights: %.0f to %.0f m/s\n", static_cast<int>(kFlights.size()), slowest, fastest);
    Check(whole, "legs that can hover: every real assault boost is one to its last fast moment, climbs, quick boosts and all");
    Check(same, "... and is over no later than on two legs");
    Check(slowest > 135 && fastest < 160 && sortie.own() < 160, "... and its own speed is measured, not a quick boost's");
    Check(early == 0, "... and so are 30 of them in one sortie, each with a hover after it");

    // The boost, then hovering on with nothing pulling the AC down.
    float worst = 0;
    int again = 0;
    bool ended = true;
    for (const float hover : {50.0f, 60.0f, 75.0f, 90.0f, 100.0f})
        for (const std::vector<float>& v : kFlights) {
            BoostWatch w;
            const Flown f = Fly(w, v, true, hover, 8, true, static_cast<int>((v.size() - 6) * 0.25f * 110));  // with a kick on the way
            worst = std::fmax(worst, f.until - f.length);
            again += f.begun - 1;
            ended = ended && !w.on() && (w.end() == BoostWatch::End::Hovers || w.end() == BoostWatch::End::Slow);
        }
    std::printf("      hovering on at 50 to 100 m/s after it: over at most %.2f s after the flight\n", worst);
    Check(ended && worst < 0.9f, "hovering on after the boost, at any speed: the boost is over within a second, and why is said");
    Check(again == 0, "... and a kick in full flight does not begin another one in the hover");

    BoostWatch two;
    Check(Fly(two, kFlights[0], false, 75, 8, true).until > 11 && two.on(), "(told that these legs cannot hover, it would never end: what four legs had until now)");

    // Its speed measured wrong (an AC that lost its weapons' weight and was fast for once): it puts itself right.
    BoostWatch wrong;
    Fly(wrong, {30, 0, 200, 200, 200, 200, 200}, true, 60, 3, true);
    const float was = wrong.own();
    Fly(wrong, kFlights[4], true, 60, 3, true);
    Fly(wrong, {30, 0, 147, 143, 142, 142, 142, 142, 142, 141, 141, 141, 141}, true, 60, 3, true);
    Check(was > 190 && wrong.own() < 160, "a boost's speed measured far too high is measured again");

    // Cut off before its speed was even: the first one of a sortie.
    BoostWatch cut;
    const Flown brief = Fly(cut, {30, 0, 148, 120}, true, 75, 5, true);
    Check(!cut.on() && brief.until - brief.length < 0.9f && cut.own() == 0, "a first boost cut off after a moment, then hovering at 75: over as well");
    // Out of the hover into the next one, by the button.
    BoostWatch w;
    Fly(w, kFlights[0], true, 70, 4, true);
    const Flown next = Fly(w, kFlights[5], true, 70, 4, true);
    Check(next.begun == 1 && next.until >= next.slowAt && !w.on(), "out of the hover into the next boost: one again, whole, and over again");
    // Hovering about with quick boosts, no assault boost at all.
    bool none = true;
    for (int i = 0; i < 12; ++i) none = none && !WatchFor(w, 0.9f, false, true, 70, 0, true) && !WatchFor(w, 0.5f, false, true, 155, 0, true);
    Check(none, "hovering about with quick boosts is never one");
    // A pause (no time goes by) and a missed read in the hover end nothing by themselves.
    BoostWatch p;
    Fly(p, {24, 0, 148, 145, 143, 143, 142}, true);
    BoostIn still;
    still.ok = still.noFall = still.hovers = true;
    for (int i = 0; i < 500; ++i) p.Tick(still);
    Check(p.on(), "the game paused in the boost: it is still one after it");
}

void Loop() {
    Sim s;
    s.head = 30;
    s.Run(1);
    Check(s.inject == 0 && Near(s.cam, kRest), "no boost: the head tilts nothing");
    s.boost = true;
    s.Run(1.2f);
    Check(Near(s.cam, 31.2f, 1.6f), "boosting, the head up 30: the camera comes to 31 within 1.2 s");
    s.Mark();
    s.Run(2);
    Check(s.most < 33.5f && s.least > 29.5f && s.flips <= 2, "and rests there: no overshoot, no hunting");
    s.head = -25;
    s.Run(2);
    Check(Near(s.cam, -25.2f, 1.6f), "the head down: it dives");
    s.head = 2;
    s.Run(1.2f);
    Check(Near(s.cam, 0, 1.6f), "the head level: level");
    s.head = 40;
    s.Run(1.5f);
    s.boost = false;
    s.Run(1.5f);
    Check(Near(s.cam, kRest, 1.8f) && s.inject == 0 && !s.ctl.owed() && s.ctl.state() == State::Ready, "after the boost the camera goes back to its resting pitch, then the stick is let go");
    s.Mark();
    s.Run(2);
    Check(s.flips == 0, "and nothing is added any more");

    // Slow, fast, late, smooth cameras; the headset's rates.
    bool settled = true, calm = true;
    for (float full : {35.0f, 55.0f, 120.0f, 200.0f})
        for (float lag : {0.0f, 0.05f, 0.12f})
            for (float hz : {60.0f, 90.0f, 120.0f}) {
                Sim g;
                g.full = full;
                g.lag = lag;
                g.hz = hz;
                g.head = 30;
                g.boost = true;
                g.Run(2.5f);
                const bool ok = Near(g.cam, 31.2f, std::fmax(1.6f, 0.015f * full + 0.3f));  // where the stick is not used yet
                g.Mark();
                g.Run(3);
                const bool still = g.most - g.least < 2.5f && g.flips <= 3;
                if (!ok || !still) std::printf("      full %.0f lag %.2f hz %.0f: cam %.1f, then %.1f..%.1f, %d starts\n", full, lag, hz, g.cam, g.least, g.most, g.flips);
                settled = settled && ok;
                calm = calm && still;
            }
    Check(settled, "cameras of 35 to 200 deg/s, late and smooth, at 60 to 120 frames: all get there");
    Check(calm, "and none of them hunts");

    // A steady nod: the camera keeps up, and the stick is not shaken.
    Sim n;
    n.boost = true;
    n.Run(0.5f);
    float worst = 0;
    int turns = 0;
    float was = 0;
    for (int i = 0; i < 6 * 110; ++i) {
        n.head = 20 * std::sin(i / 110.0f * 6.2832f / 3);
        n.Step();
        const float want = Wanted(n.c, n.head);
        if (i > 110 && std::fabs(n.cam - want) > worst) worst = std::fabs(n.cam - want);
        if (n.inject * was < 0) {
            ++turns;
        }
        if (n.inject != 0) was = n.inject;
    }
    // The camera is asked for up to 50 deg/s here, nearly all its stick has: 10 degrees are 0.2 s. Two swings a nod; each turns the
    // stick round at its end, and may tap it back once where it stops at level.
    std::printf("      the nod: at most %.1f deg behind, %d turns\n", worst, turns);
    Check(worst < 10 && turns <= 12, "a nod of 20 degrees in 3 s: the camera is at most 0.2 s behind, and the stick is not shaken");

    // A camera upside down in the game's options.
    Sim u;
    u.full = -55;
    u.head = 30;
    u.boost = true;
    u.Run(2.5f);
    Check(Near(u.cam, 31.2f, 2) && u.ctl.Sign(u.c) == -1 && u.least > -15, "a camera turned upside down is found out and followed the right way");
    Sim r;
    r.full = -55;
    r.c.sign = -1;
    r.head = 30;
    r.boost = true;
    r.Run(1.5f);
    Check(Near(r.cam, 31.2f, 2) && r.least > -1.6f, "`sign -1`: the right way from the start");

    // `rate`.
    Sim q;
    q.c.rate = 20;
    q.full = 120;
    q.head = 40;
    q.boost = true;
    q.Run(1);
    Check(q.cam > 10 && q.cam < 24, "`rate 20`: about 20 degrees in the first second");
}

void Limits() {
    Sim s;
    s.limit = 20;
    s.head = 45;
    s.boost = true;
    s.Run(1.2f);
    Check(s.ctl.limit() == 1 && s.inject == 0 && Near(s.ctl.limitAt(), 20, 1), "the game's camera goes no further than 20: known, and the stick is not leant on");
    s.head = -10;
    s.Run(1);
    Check(s.ctl.limit() == 0 && Near(s.cam, -7.2f, 1.6f), "the head comes down again: so does the camera, at once");
}

void WhoWins() {
    Sim s;
    s.head = 30;
    s.boost = true;
    s.Run(1.5f);
    s.sy = -0.6f;
    s.Step();
    Check(s.inject == 0 && s.ctl.state() == State::Player, "the player's stick down: ours lets go at once");
    s.Run(0.5f);
    Check(s.cam < 25, "and theirs tilts the camera");
    s.boost = false;
    s.Run(0.2f);
    s.sy = 0;
    const float left = s.cam;
    s.Run(1.5f);
    Check(Near(s.cam, left, 6) && !s.ctl.owed(), "where the player left it after the boost it stays");

    Sim t;
    t.head = 30;
    t.boost = true;
    t.sx = 0.9f;
    t.sy = 0.15f;
    t.Run(1.5f);
    Check(Near(t.cam, 31.2f, 2), "turning with the stick, a little askew: the head still tilts");

    Sim l;
    l.head = 30;
    l.boost = true;
    l.Run(1);
    l.locked = true;
    l.game = -20;
    l.Step();
    Check(l.inject == 0 && l.ctl.state() == State::Locked, "Target Assist: the camera is the game's at once");
    l.Run(0.5f);
    l.locked = false;
    l.game = 0;
    l.boost = false;
    const float at = l.cam;
    l.Run(1);
    Check(Near(l.cam, at, 0.5f), "and where the lock left it is not ours to put back");

    Sim p;
    p.head = 30;
    p.boost = true;
    p.Run(1);
    p.pause = true;
    p.Step();
    Check(p.inject == 0 && p.ctl.state() == State::Paused, "a menu, a lost head or controller: let go at once");
    p.Run(1);
    p.boost = false;
    p.pause = false;
    p.Run(1.5f);
    Check(Near(p.cam, kRest, 1.8f), "and afterwards the camera still goes back");
    p.boost = true;
    p.Run(1);
    p.active = false;
    p.Step();
    Check(p.inject == 0 && p.ctl.state() == State::Off && p.ctl.measured(), "out of play (a scene, the garage, death): off, but what a stick does is remembered");

    Sim a;
    a.c.always = true;
    a.head = 20;
    a.Run(1.5f);
    Check(Near(a.cam, 19.2f, 1.6f), "`always`: without a boost too");
    a.haveCam = false;
    a.Step();
    Check(a.inject == 0, "the game's camera not read: nothing");

    // A jump of the camera (a reset) is not taken for what a stick does.
    Sim j;
    j.head = 30;
    j.boost = true;
    j.Run(1.5f);
    const float slope = j.ctl.slope();
    j.cam = -40;
    j.Run(0.1f);
    Check(j.ctl.slope() > 0 && Near(j.ctl.slope(), slope, 20), "a jump of the camera does not teach a wrong stick");
}

void Handed() {
    pi::Publish(0.5f, 1000);
    Check(Near(pi::Current(1100), 0.5f) && pi::Current(1151) == 0, "the stick's value lets go 150 ms after our last word");
    pi::Publish(0.5f, 0xFFFFFFF0u);
    Check(Near(pi::Current(20), 0.5f), "also across the clock's wrap");
    const uint32_t before = pi::Changes();
    pi::Publish(0.5f, 30);
    pi::Publish(-0.25f, 40);
    Check(pi::Changes() == before + 1, "only a changed value counts as a change");
    Check(Near(pi::Add(0, 0, -0.25f), -0.25f) && Near(pi::Add(0, 0.8f, -0.25f), 0.8f), "added to a stick at rest, never to the player's");
    Check(Near(pi::Add(0.9f, 0.2f, 0.5f), 0.7f) && Near(pi::Add(0.3f, 0.2f, 0.5f), 0.2f), "a turn a little askew is not a tilt, a diagonal is");
    Check(pi::Add(0, 0.05f, 1) == 1, "never over a full stick");
    pi::Publish(std::nanf(""), 50);
    Check(pi::Current(50) == 0, "no number: nothing");
}

void Climbs() {
    Climb c;
    for (int i = 0; i < 110; ++i) c.Step(0, 0.1f, 0.3f, 1 / 110.0f);
    Check(c.share() == 0 && c.tilted() == 0, "a level boost says nothing about the climb");
    for (int i = 0; i < 110; ++i) c.Step(20, 15, 40, 1 / 110.0f);
    for (int i = 0; i < 110; ++i) c.Step(-20, -15, -40, 1 / 110.0f);
    Check(Near(c.share(), 0.75f, 0.01f) && Near(c.rose(), 0.3f, 0.1f) && c.camMost() == 20 && c.least() == -15, "15 degrees of climb for 20 of the camera: 0.75");
}
}  // namespace

int main() {
    Words();
    Wants();
    Watches();
    Hovers();
    Loop();
    Limits();
    WhoWins();
    Handed();
    Climbs();
    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
