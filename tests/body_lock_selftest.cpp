// Body lock and auto-rotate (src/body/BodyLock.h, src/input/TurnInject.h, docs/BODY-LOCK.md): the switch
// file, the threshold and its hysteresis, the wrap at +-180 degrees, the view base's bookkeeping (the
// player's turns move it, the auto-turn's never do), the stick's measured direction and rate, the gate, and
// the value handed to the input hooks (the player wins, old values let go). Run:
//   build\bin\body_lock_selftest.exe
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "body/BodyLock.h"
#include "body/LivePlace.h"
#include "input/StickFrame.h"
#include "input/TurnInject.h"

using namespace rv::bodylock;
namespace ti = rv::turninject;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }
bool NearAngle(float a, float b, float eps = 1e-2f) { return std::fabs(Wrap(a - b)) <= eps; }

Config On() {
    Config c;
    c.on = true;
    return c;
}

// A game whose camera turns `perStick` deg/s per full stick, from the stick it read a tick ago.
struct Sim {
    Config c = On();
    Controller ctl;
    float mech = 0, head = 0, player = 0;
    float perStick = 150.0f;
    float lastStick = 0;
    bool active = true, haveHead = true, align = false;
    float extraTurn = 0;  // deg/s the game turns on its own (lock-on)
    Outputs out;
    float maxInject = 0;
    static constexpr float kDt = 1.0f / 90.0f;

    void Step() {
        mech = Wrap(mech + (perStick * lastStick + extraTurn) * kDt);
        Inputs in;
        in.active = active;
        in.mech = mech;
        in.haveHead = haveHead;
        in.head = head;
        in.stick = player;
        in.align = align;
        in.dt = kDt;
        out = ctl.Tick(c, in);
        lastStick = ti::Add(player, out.inject);  // what the game reads: the hooks' rule
        if (std::fabs(out.inject) > maxInject) maxInject = std::fabs(out.inject);
    }
    void Run(float seconds) {
        for (int i = 0, n = static_cast<int>(seconds / kDt + 0.5f); i < n; ++i) Step();
    }
    float View() const { return Wrap(out.viewYaw + head); }
};

void Angles() {
    Check(Near(Wrap(190), -170) && Near(Wrap(-190), 170) && Near(Wrap(180), 180) && Near(Wrap(-180), 180) &&
              Near(Wrap(725), 5) && Wrap(NAN) == 0,
          "angles wrap to (-180, 180], not finite: 0");
}

void ConfigFile() {
    const ConfigParse none = ParseConfig("");
    Check(!none.config.on && Near(none.config.threshold, 15) && Near(none.config.release, 3) && none.config.wait == 0 &&
              Near(none.config.speed, 180) && Near(none.config.gain, 4) && Near(none.config.maxStick, 1) &&
              none.config.rate == 0 && none.config.sign == 0 && !none.config.followAll && none.config.lock &&
              Near(none.config.turnRate, 120) && none.config.flick && Near(none.config.gentle, 1) && none.config.moveHead &&
              none.errors.empty(),
          "an empty file: off, threshold 15, release 3, speed 180, gain 4, maxstick 1, rate and sign auto, follow stick, "
          "lock on, turnrate 120, flick on, gentle 1, move head");
    const ConfigParse p = ParseConfig("# tuned live\r\nON\nthreshold 20\nrelease 5 # deg\nspeed 90\ngain 2.5\nmaxstick 0.6\n"
                                      "minstick 0.1\nrate 200\nsign -1\nfollow all\nlock off\nturnrate 90\nflick off\n"
                                      "gentle 0.5\nmove body\n");
    const Config& c = p.config;
    Check(c.on && Near(c.threshold, 20) && Near(c.release, 5) && Near(c.speed, 90) && Near(c.gain, 2.5f) &&
              Near(c.maxStick, 0.6f) && Near(c.minStick, 0.1f) && Near(c.rate, 200) && c.sign == -1 && c.followAll &&
              !c.lock && Near(c.turnRate, 90) && !c.flick && Near(c.gentle, 0.5f) && !c.moveHead &&
              p.errors.empty(),
          "every word is read (case, comments and CRLF ignored)");
    Check(!ParseConfig("on\noff\n").config.on && ParseConfig("off\non\n").config.on, "on and off: the last one counts");
    const ConfigParse bad = ParseConfig("on\nthreshold 500\nspeed fast\nmaxstick 2\nwarp 9\nsign 3\n");
    Check(bad.config.on && Near(bad.config.threshold, 15) && Near(bad.config.speed, 180) && Near(bad.config.maxStick, 1) &&
              bad.config.sign == 0 && bad.errors.find("line 2") != std::string::npos &&
              bad.errors.find("line 5") != std::string::npos,
          "values out of range and unknown words are refused with their line, the defaults stay");
    const ConfigParse words = ParseConfig("lock maybe\nturnrate 900\nflick 2\ngentle -1\nmove feet\n");
    Check(words.config.lock && Near(words.config.turnRate, 120) && words.config.flick && Near(words.config.gentle, 1) &&
              words.config.moveHead && words.errors.find("line 1") != std::string::npos &&
              words.errors.find("line 5") != std::string::npos,
          "the lock's words refused when they make no sense");
    const ConfigParse rel = ParseConfig("threshold 10\nrelease 12\n");
    Check(Near(rel.config.release, 5) && !rel.errors.empty(), "a release over the threshold: half the threshold");
    Check(Near(ParseConfig("maxstick 0.2\nminstick 0.5\n").config.minStick, 0.2f), "minstick never over maxstick");
    Check(Near(ParseConfig("on\nwait 0.25\n").config.wait, 0.25f) && ParseConfig("wait 9\n").config.wait == 0 && !ParseConfig("wait 9\n").errors.empty(),
          "wait in seconds, 0 by itself");
    Check(ParseConfig("rate 200\nrate auto\nsign 1\nsign auto\n").config.rate == 0 &&
              ParseConfig("rate 200\nrate auto\nsign 1\nsign auto\n").config.sign == 0,
          "rate auto and sign auto");
}

void Threshold() {
    Sim s;
    s.mech = 40;
    s.Step();
    Check(s.out.view && NearAngle(s.out.viewYaw, 40) && s.out.inject == 0 && s.ctl.state() == State::Idle,
          "engaging: the view's base is the mech's front (no jump), nothing injected");
    s.head = 14;
    s.Run(1.0f);
    Check(s.ctl.state() == State::Idle && s.maxInject == 0 && NearAngle(s.mech, 40) && NearAngle(s.ctl.off(), 14),
          "14 degrees off: inside the threshold, the mech stays");
    s.head = -14.9f;
    s.Run(0.5f);
    Check(s.ctl.state() == State::Idle && s.maxInject == 0, "14.9 degrees the other way: still inside");
    s.head = 16;
    s.Step();
    Check(s.ctl.state() == State::Turning && s.out.inject > 0, "16 degrees off: turning, the stick toward the head");
    s.head = -16;
    Sim t;
    t.head = -16;
    t.Run(0.05f);
    Check(t.ctl.state() == State::Turning && t.out.inject < 0, "16 degrees to the other side: the stick the other way");
}

void Hysteresis() {
    Sim s;
    s.mech = 10;
    s.Step();
    s.head = 30;
    s.Step();
    Check(s.ctl.state() == State::Turning, "30 degrees off: turning");
    // Until within the release angle, not just back under the threshold.
    bool turnedInside = false;
    for (int i = 0; i < 900 && s.ctl.state() == State::Turning; ++i) {
        s.Step();
        if (s.ctl.state() == State::Turning && std::fabs(s.ctl.off()) < 14 && std::fabs(s.ctl.off()) > 3.5f) turnedInside = true;
    }
    Check(turnedInside, "the turn goes on inside the threshold (hysteresis)");
    Check(s.ctl.state() == State::Idle && std::fabs(s.ctl.off()) < 3.0f, "it stops within the release angle");
    s.Run(1.0f);
    Check(s.ctl.state() == State::Idle && std::fabs(s.ctl.off()) < 6.0f && s.out.inject == 0,
          "and stays idle there (the coast does not start a new turn)");
    Check(NearAngle(s.out.viewYaw, 10) && NearAngle(s.View(), 40),
          "the auto-turn never moved the view: its base is where it was, the view is base + head");
    Check(std::fabs(Wrap(s.mech - 40)) < 6.0f, "the mech's front is at the head's direction");
    // Looking back a little does not start a turn; the release is only for stopping.
    s.head = 30 - 10;
    s.Run(0.5f);
    Check(s.ctl.state() == State::Idle && s.out.inject == 0, "10 degrees back from there: inside the threshold, idle");
}

// run81: 37 of 128 auto-turns turned back within a second. It was no overshoot: the player looked aside and back.
void Glance() {
    // Looks `deg` aside, `hold` seconds, and back; how often the mech began to turn, and how far it went.
    auto look = [](float wait, float deg, float hold, bool align, float* most) {
        Sim s;
        s.c.wait = wait;
        s.Run(0.5f);
        int turns = 0;
        State was = s.ctl.state();
        *most = 0;
        auto go = [&](float to, float seconds) {
            const float from = s.head;
            for (int i = 1, n = static_cast<int>(seconds / Sim::kDt + 0.5f); i <= n; ++i) {
                s.head = from + (to - from) * i / n;
                s.align = align;
                s.Step();
                turns += s.ctl.state() == State::Turning && was != State::Turning;
                was = s.ctl.state();
                *most = std::max(*most, std::fabs(Wrap(s.mech)));
            }
        };
        go(deg, 0.12f);
        go(deg, hold);
        go(0, 0.12f);
        go(0, 1.5f);
        return turns;
    };
    float most = 0;
    const int before = look(0, 40, 0.5f, false, &most);
    Check(before == 2 && most > 15, "without a wait a look aside and back turns the mech there and back");
    Check(look(0.25f, 40, 0.1f, false, &most) == 0 && most == 0, "wait 0.25: a glance turns nothing");
    Check(look(0.25f, 40, 2.0f, false, &most) == 2 && most > 35, "... a look that stays turns it as before");
    Check(look(0.25f, 40, 0.1f, true, &most) >= 1, "... and the assault boost does not wait");
    // From one side past the threshold straight to the other: the time counts for each side alone.
    Sim s;
    s.c.wait = 0.25f;
    s.Run(0.5f);
    s.head = 20;
    s.Run(0.2f);
    s.head = -20;
    s.Run(0.2f);
    Check(s.ctl.state() == State::Idle && s.maxInject == 0, "0.2 s on the one side and 0.2 s on the other are no 0.25 s");
    s.Run(0.1f);
    Check(s.ctl.state() == State::Turning && s.out.inject < 0, "... 0.3 s on that side are");
    // `wait 0` is what it was: the very first tick past the threshold.
    Sim z;
    z.Run(0.5f);
    z.head = 15.5f;
    z.Step();
    Check(z.ctl.state() == State::Turning, "wait 0: at once, as before");
}

void WrapAround() {
    Sim s;
    s.mech = 170;
    s.Step();
    s.head = 25;  // the head at 195 = -165
    s.Step();
    Check(NearAngle(s.ctl.off(), 25) && s.out.inject > 0, "base 170 + head 25 against the mech at 170: +25, across the wrap");
    s.Run(3.0f);
    Check(s.ctl.state() == State::Idle && std::fabs(Wrap(s.mech - (-165))) < 6.0f && NearAngle(s.out.viewYaw, 170),
          "the mech turns the short way through 180 to -165; the base stays 170");
    Sim t;
    t.mech = -175;
    t.Step();
    t.head = -20;  // the head at -195 = 165
    t.Step();
    Check(NearAngle(t.ctl.off(), -20) && t.out.inject < 0, "the other way across the wrap: -20, the stick negative");
    t.Run(3.0f);
    Check(t.ctl.state() == State::Idle && std::fabs(Wrap(t.mech - 165)) < 6.0f, "the mech ends at 165");
    Sim u;
    u.Step();
    u.head = 179;
    u.Step();
    const float first = u.out.inject;
    Sim v;
    v.Step();
    v.head = -179;
    v.Step();
    Check(first > 0 && v.out.inject < 0, "almost straight behind: the short way on either side");
}

void BaseBookkeeping() {
    Sim s;
    s.mech = 0;
    s.Step();
    s.head = 10;
    // The player turns with the stick: the view goes with the game's turn.
    s.player = 0.8f;
    s.Run(0.5f);
    s.player = 0;
    s.Run(0.5f);
    Check(std::fabs(s.mech) > 40 && NearAngle(s.out.viewYaw, s.mech, 0.05f) && NearAngle(s.ctl.off(), 10, 0.05f),
          "the player's stick: the base follows the mech, the head stays 10 degrees off");
    Check(s.maxInject == 0, "nothing injected through the player's turn");
    // An auto-turn: the base does not follow.
    const float base = s.out.viewYaw;
    s.head = 60;
    s.Run(3.0f);
    Check(NearAngle(s.out.viewYaw, base) && s.ctl.state() == State::Idle && std::fabs(Wrap(s.mech - (base + 60))) < 6.0f,
          "the auto-turn: the base stays, the mech goes to base + head");
    // The player's stick in the middle of an auto-turn: the player wins at once.
    s.head = 150;
    s.Run(0.1f);
    Check(s.ctl.state() == State::Turning && s.out.inject != 0, "a new auto-turn runs");
    const float before = s.out.viewYaw, mechBefore = s.mech;
    s.player = -0.9f;
    s.Step();
    Check(s.out.inject == 0 && s.ctl.state() == State::Idle, "the player's stick during an auto-turn: nothing injected");
    s.Run(0.3f);
    Check(NearAngle(Wrap(s.out.viewYaw - before), Wrap(s.mech - mechBefore), 3.0f) && Wrap(s.mech - mechBefore) < -20,
          "and the base follows the player's turn again");
    s.player = 0;
    s.Run(4.0f);
    Check(s.ctl.state() == State::Idle && std::fabs(s.ctl.off()) < 6.0f, "the stick let go: the auto-turn finishes the turn");

    // The game's own turns outside an auto-turn (lock-on): `follow all` takes the view along, `follow stick` not.
    Sim all;
    all.c.followAll = true;
    all.Step();
    all.extraTurn = 10;
    all.Run(1.0f);
    Check(NearAngle(all.out.viewYaw, all.mech, 0.05f) && std::fabs(all.mech - 10) < 0.5f && all.maxInject == 0,
          "follow all: the game's own turn takes the view along, no auto-turn");
    Sim stick;
    stick.c.followAll = false;
    stick.Step();
    stick.extraTurn = 10;
    stick.Run(1.0f);
    Check(NearAngle(stick.out.viewYaw, 0) && NearAngle(stick.ctl.off(), -stick.mech, 0.05f),
          "follow stick: the game's own turn leaves the view where the head has it");
    // A jump (a reset, a teleport) always takes the view along.
    Sim jump;
    jump.c.followAll = false;
    jump.Step();
    jump.mech = 120;
    jump.lastStick = 0;
    Inputs in;
    in.active = true;
    in.mech = 120;
    in.haveHead = true;
    in.dt = Sim::kDt;
    const Outputs o = jump.ctl.Tick(jump.c, in);
    Check(NearAngle(o.viewYaw, 120) && o.inject == 0, "a jump of the mech's yaw in one tick: the base jumps with it");
}

void StickMeasured() {
    // The stick turns the yaw the other way: found from the first turn, and the turn still arrives.
    Sim s;
    s.perStick = -140;
    s.Step();
    s.head = 40;
    s.Run(4.0f);
    Check(s.ctl.measured() && s.ctl.Sign(s.c) == -1 && std::fabs(s.ctl.slope() + 140) < 25,
          "a stick that turns the yaw the other way: sign -1 and about 140 deg/s measured");
    Check(s.ctl.state() == State::Idle && std::fabs(Wrap(s.mech - 40)) < 6.0f && NearAngle(s.out.viewYaw, 0),
          "and the mech still arrives at the head; the base stays");
    Sim p;
    p.Step();
    p.player = 1.0f;
    p.Run(0.5f);
    p.player = 0;
    Check(p.ctl.measured() && p.ctl.Sign(p.c) == 1 && std::fabs(p.ctl.FullRate(p.c) - 150) < 20,
          "the player's own turn is measured too: about 150 deg/s per full stick");
    Sim g;
    g.c.sign = -1;
    g.c.rate = 300;
    g.Step();
    g.head = 20;
    g.Step();
    Check(g.out.inject < 0 && g.ctl.FullRate(g.c) == 300, "a given sign and rate win over the measurement");
    // The cap and the floor of the stick.
    Sim m;
    m.c.maxStick = 0.4f;
    m.c.minStick = 0.3f;
    m.Step();
    m.head = 170;
    m.Step();
    Check(Near(m.out.inject, 0.4f), "far off: the stick is capped at maxstick");
    Sim n;
    n.c.minStick = 0.3f;
    n.c.threshold = 5;
    n.c.release = 1;
    n.Step();
    n.head = 5.5f;
    n.Step();
    Check(Near(n.out.inject, 0.3f), "just over the threshold: the stick is at least minstick");
    Sim sp;
    sp.c.speed = 30;
    sp.c.rate = 120;
    sp.c.minStick = 0;
    sp.Step();
    sp.head = 80;
    sp.Step();
    Check(Near(sp.out.inject, 0.25f), "speed 30 deg/s of a 120 deg/s stick: a quarter of the stick");
}

void Gate() {
    Sim s;
    s.c.on = false;
    s.head = 50;
    s.Run(0.2f);
    Check(!s.out.view && s.out.inject == 0 && s.ctl.state() == State::Waiting, "off: no view base, nothing injected");
    s.c.on = true;
    s.active = false;
    s.Run(0.2f);
    Check(!s.out.view && s.out.inject == 0 && s.ctl.state() == State::Waiting,
          "the gate closed (garage, menu, not Follow): no view base, nothing injected");
    s.active = true;
    s.Step();
    Check(s.out.view && s.ctl.state() != State::Waiting, "the gate opens: engaged");
    s.Run(0.2f);
    Check(s.out.inject != 0, "and turning toward the head");
    s.active = false;
    s.Step();
    Check(!s.out.view && s.out.inject == 0 && s.ctl.state() == State::Waiting, "the gate closes mid-turn: let go at once");
    s.active = true;
    s.mech = -90;
    s.lastStick = 0;
    s.Step();
    Check(NearAngle(s.out.viewYaw, -90), "engaging again: the base is the mech's front of that moment");
    // No head pose: nothing injected, the base held.
    Sim h;
    h.Step();
    h.head = 40;
    h.Run(0.1f);
    Check(h.out.inject != 0, "a turn runs");
    h.haveHead = false;
    h.Step();
    Check(h.out.inject == 0 && h.out.view && h.ctl.state() == State::Idle, "the head pose lost: nothing injected, the view kept");
    Inputs in;
    in.active = true;
    in.mech = NAN;
    Check(!h.ctl.Tick(h.c, in).view, "a yaw that is not finite: waiting");
}

void Inject() {
    Check(ti::Add(0.0f, 0.5f) == 0.5f && ti::Add(0.05f, -0.5f) == -0.45f, "the auto-turn is added to a stick at rest");
    Check(ti::Add(0.3f, 0.5f) == 0.3f && ti::Add(-1.0f, 0.5f) == -1.0f, "a stick off centre is the player's: nothing added");
    Check(ti::Add(0.1f, 1.0f) == 1.0f && ti::Add(-0.1f, -1.0f) == -1.0f, "the sum is clamped to the stick's range");
    Check(ti::Add(0.02f, 0.0f) == 0.02f, "no auto-turn: the stick as it is");
    Check(ti::AddShort(0, 0.5f) == 16384 && ti::AddShort(20000, 0.5f) == 20000 && ti::AddShort(0, -1.0f) == -32767,
          "the same for XInput's stick");
    ti::Publish(0.0f, 1000);
    Check(ti::Current(1000) == 0.0f, "nothing published: 0");
    const uint32_t changes = ti::Changes();
    ti::Publish(0.6f, 2000);
    Check(ti::Current(2000) == 0.6f && ti::Current(2000 + ti::kMaxAgeMs) == 0.6f, "a published value is read back");
    Check(ti::Current(2001 + ti::kMaxAgeMs) == 0.0f, "an old value lets go on its own (the writer stopped)");
    ti::Publish(0.6f, 2050);
    Check(ti::Changes() == changes + 1, "the same value again is not a change");
    ti::Publish(-0.25f, 0xFFFFFFF0u);
    Check(ti::Current(0x00000010u) == -0.25f && ti::Current(0x000000F0u) == 0.0f, "the age is right across the clock's wrap");
    ti::Publish(5.0f, 100);
    Check(ti::Current(100) == 1.0f, "a value out of range is clamped");
    ti::Publish(NAN, 100);
    Check(ti::Current(100) == 0.0f, "not finite: 0");
}
// The view base the DRAWN camera gets (liveplace::BaseNow; run86, 2026-12-23). 72 frames a second; in each the game turns the mech, writes its
// first camera (that wakes the anchor thread), and 40 microseconds later the drawn one. The thread's read makes it in between, but not in
// every 18th frame (four a second): there the drawn camera has the base of the frame before.
struct Seen {
    float worst = 0, worstOld = 0;  // the base's step from drawn camera to drawn camera against the even one, degrees: with BaseNow, without
    int odd = 0, oddOld = 0;        // frames over a tenth of a degree
};
Seen Drawn(float stick, float mechDegS, bool locked, float evenDegS, float from) {
    namespace lp = rv::liveplace;
    Config c = On();
    c.lock = true;
    Controller ctl;
    lp::Source read;
    float baseRead = 0, mech = from, last = 0, lastOld = 0;
    Seen r;
    constexpr float kDt = 1.0f / 72.0f;
    for (int i = 0; i < 288; ++i) {
        mech = Wrap(mech + mechDegS * kDt);
        auto tick = [&] {
            Inputs in;
            in.active = true;
            in.dt = kDt;
            in.mech = mech;
            in.stick = stick;
            in.locked = locked;
            const Outputs o = ctl.Tick(c, in);
            read.yawDeg = mech;
            read.baseFollows = ctl.follows();
            read.baseTurn = ctl.turning();
            baseRead = o.viewYaw / 57.29578f;
        };
        const bool late = i % 18 == 17;
        if (!late) tick();
        const float base = lp::BaseNow(read, baseRead, true, mech, late ? kDt : 0.00004) * 57.29578f, old = baseRead * 57.29578f;
        if (i > 60) {  // (the lock's own turn has its speed by then)
            const float even = evenDegS * kDt, a = std::fabs(Wrap(base - last) - even), b = std::fabs(Wrap(old - lastOld) - even);
            r.worst = std::max(r.worst, a);
            r.worstOld = std::max(r.worstOld, b);
            r.odd += a > 0.1f;
            r.oddOld += b > 0.1f;
        }
        last = base;
        lastOld = old;
        if (late) tick();
    }
    return r;
}

void BaseAtTheWrite() {
    const Seen p = Drawn(1.0f, 80.0f, false, 80.0f, 150.0f);  // (past 180 degrees on the way)
    std::printf("      the player turns at 80 deg/s: the drawn base off its even step by %.3f deg at most, %d frames; without BaseNow %.3f, %d\n", p.worst, p.odd,
                p.worstOld, p.oddOld);
    Check(p.oddOld >= 20 && Near(p.worstOld, 80.0f / 72.0f, 0.02f), "THE FAULT: with the read a frame late the view stands 1.1 deg back for a frame, and goes on twice as far");
    Check(p.odd == 0 && p.worst < 0.01f, "the base at the write: an even turn in every frame");
    const Seen a = Drawn(0.0f, 60.0f, false, 0.0f, 0.0f);
    Check(a.worst < 1e-3f && a.worstOld < 1e-3f, "the mech turning without the player's stick: the view stays, late read or not");
    const Seen l = Drawn(1.0f, 0.0f, true, On().turnRate, 0.0f);
    std::printf("      under Target Assist, the view turning by itself at %.0f deg/s: %.3f deg at most; without %.3f\n", On().turnRate, l.worst, l.worstOld);
    Check(l.worst < 0.05f && l.worstOld > 1.0f, "under Target Assist: the lock's own turn goes on at the write too");

    rv::liveplace::Source s;
    s.baseFollows = true;
    s.yawDeg = 10;
    Check(Near(rv::liveplace::BaseNow(s, 1.0f, false, 12, 0.0139), 1.0f), "no yaw at the write: the base as it was read");
    Check(Near(rv::liveplace::BaseNow(s, 1.0f, true, NAN, 0.0139), 1.0f) && Near(rv::liveplace::BaseNow(s, 1.0f, true, 80, 0.0139), 1.0f), "not a number, or a jump of 70 deg: left to the lock");
    s.baseFollows = false;
    s.baseTurn = 120;
    Check(Near(rv::liveplace::BaseNow(s, 1.0f, true, 12, 0.00004), 1.0f) && Near(rv::liveplace::BaseNow(s, 1.0f, true, 12, 0.5), 1.0f), "a read of this frame, or a very old one: no turn added");
}

}  // namespace

// run84's failed mission: the menu gets the stick as it is pushed.
void Destroyed() {
    Outputs o;
    o.view = true;
    o.viewYaw = -25.5f;
    o.inject = 1;
    o.hold = true;
    o.pass = 0.5f;
    o.move = 178.6f;
    float x = 0, y = 1;
    rv::stickframe::Turn(&x, &y, o.move);
    Check(y < -0.99f, "with the view half a turn off the AC, forward becomes back (right in play)");
    const Outputs d = LetGo(o);
    x = 0, y = 1;
    rv::stickframe::Turn(&x, &y, d.move);
    Check(x == 0 && y == 1, "the AC destroyed: up is up in the menu");
    Check(d.inject == 0 && !d.hold && d.pass == 0, "... no auto-turn, and the right stick is the player's");
    Check(d.view && d.viewYaw == o.viewYaw, "... and the view stays where it was");
}

int main() {
    Destroyed();
    Angles();
    ConfigFile();
    Threshold();
    Hysteresis();
    Glance();
    WrapAround();
    BaseBookkeeping();
    StickMeasured();
    Gate();
    Inject();
    BaseAtTheWrite();
    if (g_failures) {
        std::printf("%d check(s) FAILED\n", g_failures);
        return 1;
    }
    std::printf("body_lock_selftest: all checks passed\n");
    return 0;
}
