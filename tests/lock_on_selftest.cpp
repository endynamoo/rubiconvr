// Lock-on (src/body/LockOn.h, src/body/BodyLock.h, src/input/StickFrame.h, docs/LOCK-ON.md): the AC's place while
// PlayerIns +0x5F0 is the target's point (run56's numbers), who turns the mech, the pause menu, the view and
// the right stick under Target Assist, the auto-turn's gentle start after it, and the left stick turned to where
// the player looks. Run:
//   build\bin\lock_on_selftest.exe
#include <cmath>
#include <cstdio>

#include "body/BodyLock.h"
#include "body/LockOn.h"
#include "input/StickFrame.h"
#include "input/TurnInject.h"

using namespace rv::lockon;
namespace bl = rv::bodylock;
namespace sf = rv::stickframe;
namespace ti = rv::turninject;
using bl::State;
using rv::camwrite::Len;

namespace {
int g_failures = 0, g_checks = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    ++g_checks;
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }
bool NearAngle(float a, float b, float eps = 0.05f) { return std::fabs(Wrap(a - b)) <= eps; }
bool NearV(V3 a, V3 b, float eps = 1e-3f) { return Len(a - b) <= eps; }
constexpr float kDt = 1.0f / 90.0f;

// ---- The AC's place ---------------------------------------------------------------------------------------

void Place() {
    AcPlace p;
    PlaceIn in;
    in.player = 1;
    in.dt = kDt;
    in.physOk = true;
    in.phys = {47, 0, -290};
    in.point = {47, 6, -290};
    PlaceOut o = p.Tick(in);
    Check(o.ok && NearV(o.ac, {47, 6, -290}) && NearV(o.shift, {}) && !o.target, "no target: +0x5F0 is the AC + 6 m, no shift");
    in.point = {45.5f, 5.53f, -288};
    o = p.Tick(in);
    Check(o.ok && NearV(o.ac, {47, 6, -290}) && !o.target, "+0x5F0 trailing 2.5 m at speed: the physics position, still no target");
    in.point = {0.0f, 8.17f, -165.04f};  // run56, 10:58:22
    o = p.Tick(in);
    Check(o.ok && NearV(o.ac, {47, 6, -290}) && NearV(in.point + o.shift, o.ac) && o.target && NearV(o.at, in.point) &&
              std::fabs(o.apart - 133.5f) < 1,
          "a target 133 m away: the camera's place stays the AC's, the target's place is known");
    in.phys = {-6, 0, -171};
    o = p.Tick(in);
    Check(NearV(o.ac, {-6, 6, -171}) && o.target, "the target 8.7 m away: the same");
    in.phys = {-3, 0, -163};
    o = p.Tick(in);
    Check(o.target && o.apart < 5 && o.apart > 3.5f, "4 m away: still the target (it is let go at 3.5 m)");
    in.point = {-3, 6, -163};
    o = p.Tick(in);
    Check(!o.target && NearV(o.ac, in.point), "the target dropped: +0x5F0 is the AC's again at once");

    // The physics not read.
    in.physOk = false;
    in.point = {-2, 6, -162};
    o = p.Tick(in);
    Check(o.ok && NearV(o.ac, in.point) && NearV(o.shift, {}) && !o.target, "the physics missed: +0x5F0 stands in where the AC can be");
    in.point = {0.0f, 8.17f, -100.0f};
    Check(!p.Tick(in).ok, "... but not when it is 63 m away a frame later: the read has failed");
    in.physOk = true;
    in.phys = {-2, 0, -162};
    p.Tick(in);
    in.physOk = false;
    in.point = {-2, 6, -161};
    Check(!p.Tick(in).ok, "the physics missed while there is a target: +0x5F0 is not trusted");
    in.player = 2;
    in.point = {500, 6, 500};
    Check(p.Tick(in).ok, "a new player object starts over");
    // Other legs have the point at another height: right over the feet at one height is the AC's own, not a target's.
    for (const float up : {3.2f, 11.5f}) {
        AcPlace other;
        PlaceIn q;
        q.player = 3;
        q.dt = kDt;
        q.physOk = true;
        PlaceOut w;
        for (int i = 0; i < 60; ++i) {
            q.phys = {i * 0.8f, 0, 5};
            q.point = {i * 0.8f + 0.1f, up, 5};
            w = other.Tick(q);
        }
        Check(Near(other.Up(), up, 0.02f) && !w.target && w.apart < 0.2f, "another AC's own point, lower or higher over its feet: measured, no target");
        Check(NearV(w.ac, {q.phys.x, kPointUp, 5}), "... and the AC's place stays what the camera is made for");
        q.point = {q.phys.x + 20, 4, 40};
        w = other.Tick(q);
        Check(w.target, "... and a target is one at once");
        q.point = {q.phys.x + 1, up - 0.5f, 6};
        Check(!other.Tick(q).target, "... and let go again when it is back");
    }
    {
        AcPlace two;
        PlaceIn q;
        q.player = 4;
        q.dt = kDt;
        q.physOk = true;
        q.point = {0, 6.2f, 0};
        for (int i = 0; i < 90; ++i) two.Tick(q);
        Check(two.Up() == kPointUp, "on two legs the 6 m stay as they were");
        q.point = {0, 6, 0};
        for (int i = 0; i < 90; ++i) {  // an enemy that flies right over the AC, coming down
            q.point.y = 30 - i * 0.2f;
            two.Tick(q);
        }
        Check(two.Up() == kPointUp, "an enemy passing right over it is not taken for its own point");
    }
    AcPlace never;
    PlaceIn n;
    n.point = {10, 6, 10};
    Check(never.Tick(n).ok && NearV(never.Tick(n).ac, n.point), "the physics never read (another build): +0x5F0 as before");

    Check(Near(Bearing({0, 0, 0}, {0, 0, 5}), 0) && Near(Bearing({0, 0, 0}, {5, 3, 0}), 90) && Near(Bearing({0, 0, 0}, {-1, 0, 1}), -45),
          "the bearing: 0 along +Z, 90 along +X");
}

// ---- Who turns the mech -------------------------------------------------------------------------------------

void Watch() {
    SteerWatch w;
    SteerIn in;
    in.dt = kDt;
    in.flagOk = true;
    Check(w.Tick(in) == Steer::None, "no flag, no target: nobody");
    in.flag = true;
    Check(w.Tick(in) == Steer::Flag && Locked(w.by()), "the flag: at once");
    in.flag = false;
    Check(w.Tick(in) == Steer::Flag, "a frame without the flag: still locked");
    for (int i = 0; i < 12; ++i) w.Tick(in);
    Check(w.Tick(in) == Steer::None, "0.1 s without it: over");
    // Once the flag was seen the bearing says nothing.
    in.target = true;
    for (int i = 0; i < 180; ++i) {
        in.bearing = in.mech = 0.1f * i;
        w.Tick(in);
    }
    Check(!Locked(w.by()), "a flag that works is the only word on the lock");

    // The bearing rule: M goes with the enemy's bearing with nobody's stick.
    SteerWatch b;
    SteerIn t;
    t.dt = kDt;
    t.target = true;
    int at = -1;
    for (int i = 0; i < 270; ++i) {
        t.bearing = 40 + 0.1f * i;   // 9 deg/s
        t.mech = t.bearing - 2;
        if (b.Tick(t) == Steer::Bearing && at < 0) at = i;
    }
    Check(at > 0 && at < 90 && b.by() == Steer::Bearing, "M turning with the target's bearing, no stick: locked within a second");
    for (int i = 0; i < 90; ++i) {
        t.bearing += 0.2f;  // it runs on, M does not follow
        b.Tick(t);
    }
    Check(b.by() == Steer::None, "M left behind by the bearing: let go");
    for (int i = 0; i < 270; ++i) {
        t.bearing += 0.1f;
        t.mech = t.bearing;
        b.Tick(t);
    }
    Check(b.by() == Steer::Bearing, "locked again");
    t.target = false;
    for (int i = 0; i < 60; ++i) b.Tick(t);
    Check(b.by() == Steer::None, "the target lost for half a second: let go");

    // Run56's automatic lock: M stands still while the enemy's bearing moves.
    SteerWatch a;
    SteerIn r;
    r.dt = kDt;
    r.target = true;
    r.mech = -25;
    bool ever = false;
    for (int i = 0; i < 270; ++i) {
        r.bearing = -28 + 0.05f * i;
        ever |= a.Tick(r) != Steer::None;
    }
    Check(!ever, "the automatic lock (M still while the bearing moves): no lock state");
    // The player walks round the enemy turning by hand: M on the bearing, but by the stick.
    SteerWatch h;
    ever = false;
    r.stick = 0.4f;
    for (int i = 0; i < 270; ++i) {
        r.bearing = 0.3f * i;
        r.mech = r.bearing;
        ever |= Locked(h.Tick(r));
    }
    Check(!ever, "the player's own stick keeps M on the enemy: not a lock");
    // The auto-turn pushes and M does not leave the enemy.
    SteerWatch p;
    r.stick = 1.0f;
    r.bearing = 10;
    r.mech = 9;
    for (int i = 0; i < 60; ++i) p.Tick(r);
    Check(p.by() == Steer::Bearing, "a full stick that leaves M on the target for 0.6 s: locked");

    // M spinning on its own (run56, 10:57:15: +232 deg with no stick).
    SteerWatch s;
    SteerIn m;
    m.dt = kDt;
    for (int i = 0; i < 30; ++i) {
        m.mech += 1.5f;
        s.Tick(m);
    }
    Check(s.by() == Steer::Turning && !Locked(s.by()), "M spinning with nobody's stick: it turns by itself, no lock");
    for (int i = 0; i < 30; ++i) s.Tick(m);
    Check(s.by() == Steer::None, "over 0.3 s after it stops");
    m.still = true;
    for (int i = 0; i < 30; ++i) {
        m.mech += 1.5f;
        s.Tick(m);
    }
    Check(s.by() == Steer::None, "the game standing still: nothing is learned");
}

void Stands() {
    StillWatch s;
    Check(s.Tick(true, false, false, kDt) && !s.Tick(false, false, false, kDt), "native stereo's word on the still scene is taken");
    s.Tick(false, true, false, kDt);
    bool ever = false;
    for (int i = 0; i < 60; ++i) ever |= s.Tick(false, false, false, kDt);
    Check(!ever, "once it has spoken, Start and standing still mean nothing");
    StillWatch h;
    for (int i = 0; i < 60; ++i) ever |= h.Tick(false, false, false, kDt);
    Check(!ever, "without it: standing still alone is play");
    h.Tick(false, true, true, kDt);
    for (int i = 0; i < 5; ++i) h.Tick(false, true, true, kDt);
    int at = -1;
    for (int i = 0; i < 60; ++i) {
        if (h.Tick(false, false, false, kDt) && at < 0) at = i;
    }
    Check(at > 5 && at < 20, "Start, then nothing moves for 0.15 s: a menu");
    Check(!h.Tick(false, false, true, kDt) && !h.Tick(false, false, false, kDt), "something moves: play again");
    h.Tick(false, true, true, kDt);
    for (int i = 0; i < 600; ++i) ever |= h.Tick(false, false, true, kDt);
    for (int i = 0; i < 60; ++i) ever |= h.Tick(false, false, false, kDt);
    Check(!ever, "Start while the world moves on: not a menu, nor later");
}

// ---- The whole: a game with Target Assist ---------------------------------------------------------------------

// The right stick turns M at `perStick` deg/s, unless Target Assist holds it: then M goes to the enemy's bearing by a
// tenth of the way each frame and the stick does nothing to it. The left stick moves the AC along M.
struct Game {
    bl::Config c;
    bl::Controller ctl;
    SteerWatch watch;
    AcPlace place;
    StillWatch still;
    V3 ac{0, 0, 0}, enemy{0, 2, 100};
    float mech = 0, head = 0;
    float rx = 0, lx = 0, ly = 0;  // the player's sticks
    bool assist = false, flagWorks = true, targeted = false, paused = false, haveHead = true, sceneStill = false, align = false;
    float spin = 0;                // deg/s M turns by itself
    float perStick = 60;           // run56 measured 30 to 60
    float speed = 40;
    float gameRx = 0, gameLx = 0, gameLy = 0;  // what the game reads
    bl::Outputs out;
    Steer by = Steer::None;
    float maxInject = 0, maxStep = 0, view = 0;
    V3 walked;
    bool started = false;

    Game() { c.on = true; }
    void Step() {
        const V3 before = ac;
        const float mechWas = mech;
        if (!paused) {
            if (assist) mech = Wrap(mech + 0.1f * Wrap(Bearing(ac, enemy) - mech));
            else mech = Wrap(mech + (perStick * gameRx + spin) * kDt);
            const float r = mech * 0.017453292f;
            const V3 fwd{std::sin(r), 0, std::cos(r)}, right{std::cos(r), 0, -std::sin(r)};
            ac = ac + (fwd * gameLy + right * gameLx) * (speed * kDt);
        }
        walked = ac - before;
        PlaceIn pi;
        pi.physOk = true;
        pi.phys = ac;
        pi.point = targeted || assist ? enemy : V3{ac.x, ac.y + 6, ac.z};
        pi.player = 1;
        pi.dt = kDt;
        const PlaceOut po = place.Tick(pi);
        bl::Inputs in;
        in.active = true;
        in.mech = mech;
        in.haveHead = haveHead;
        in.head = head;
        in.stick = rx;
        in.dt = kDt;
        in.align = align;
        const bool moved = Len(walked) > 1e-4f || std::fabs(Wrap(mech - mechWas)) > 1e-3f;
        in.still = still.Tick(sceneStill, false, moved, kDt);
        in.moving = Len(walked) > 1e-4f;
        SteerIn si;
        si.flagOk = flagWorks;
        si.flag = assist && !paused;
        si.mech = mech;
        si.target = po.target;
        si.bearing = Bearing(po.ac, po.at);
        si.stick = std::fabs(rx) > std::fabs(ctl.inject()) ? rx : ctl.inject();
        si.still = in.still;
        si.dt = kDt;
        by = watch.Tick(si);
        in.locked = Locked(by);
        in.turning = by == Steer::Turning;
        out = ctl.Tick(c, in);
        const float v = Wrap(out.viewYaw + head);
        if (started) maxStep = std::fmax(maxStep, std::fabs(Wrap(v - view)));
        started = true;
        view = v;
        maxInject = std::fmax(maxInject, std::fabs(out.inject));
        gameRx = ti::Add(out.hold ? out.pass : rx, out.inject);
        gameLx = lx;
        gameLy = ly;
        sf::Turn(&gameLx, &gameLy, out.move);
    }
    void Run(float seconds) {
        for (int i = 0, n = static_cast<int>(seconds / kDt + 0.5f); i < n; ++i) Step();
    }
    void Mark() { maxInject = maxStep = 0; }
    float Heading() const { return std::atan2(walked.x, walked.z) * 57.29578f; }
};

void LockWhileLookingAside() {
    Game g;
    g.enemy = {-60, 2, 80};
    g.head = 60;  // the head well past the threshold as the lock begins
    g.Run(0.05f);
    Check(g.ctl.state() == State::Turning, "the head 60 deg off: the auto-turn runs");
    g.assist = true;
    g.Mark();
    g.ly = 1;
    g.Run(2.0f);
    Check(g.ctl.state() == State::Locked && NearAngle(g.view, 60) && g.maxStep < 0.01f,
          "Target Assist takes M to the enemy: the view does not move");
    Check(NearAngle(g.mech, Bearing(g.ac, g.enemy), 3) && g.maxInject == 0 && g.gameRx == 0,
          "M stays on the enemy, nothing is injected");
    Check(NearAngle(g.Heading(), 60, 1) && Near(Len(g.walked), g.speed * kDt, 1e-3f),
          "pushing forward walks along the view, at full speed, though M points at the enemy");
    g.lx = 1;
    g.ly = 0;
    g.Run(0.2f);
    Check(NearAngle(g.Heading(), 150, 1), "pushing right goes right of the view");

    // The player turns.
    const float before = g.view;
    g.lx = 0;
    g.rx = 1;
    g.Mark();
    g.Run(1.0f);
    Check(std::fabs(Wrap(g.view - before) - 108) < 3 && g.maxStep < 1.4f, "the player's stick turns the view: 120 deg/s after a soft start");
    Check(g.gameRx == 0 && NearAngle(g.mech, Bearing(g.ac, g.enemy), 1) && g.out.hold, "the game does not get that stick, M stays on the enemy");
    g.rx = 0;
    const float stopped = g.view;
    g.Run(0.5f);
    Check(NearAngle(g.view, stopped), "the stick let go: the view stops at once");
    Check(g.out.pass == 0 && g.gameRx == 0, "a held turn is not a flick");

    // The lock ends with M far from the head.
    g.Mark();
    g.assist = false;
    const float off = std::fabs(Wrap(g.view - g.mech));
    g.Step();
    for (int i = 0; i < 32; ++i) g.Step();
    Check(off > 30 && g.ctl.state() == State::Turning && std::fabs(g.out.inject) <= g.c.minStick + 0.05f,
          "the lock breaks: the auto-turn starts at its least stick");
    g.Run(0.4f);
    Check(std::fabs(g.out.inject) < 0.7f && std::fabs(g.out.inject) > 0.4f, "half a second later: half way up");
    g.Run(6.0f);
    Check(g.ctl.state() == State::Idle && std::fabs(g.ctl.off()) < 6 && g.maxStep < 0.01f, "M comes to the head, the view never moved");
}

void TargetBehind() {
    Game g;
    g.assist = true;
    g.enemy = {0, 2, 20};
    g.ly = 0;
    g.Run(0.5f);
    g.Mark();
    // The enemy flies over and round the AC: M swings through 180 deg.
    for (int i = 0; i < 180; ++i) {
        const float a = 2.0f * i * 0.017453292f;
        g.enemy = {20 * std::sin(a), 2, 20 * std::cos(a)};
        g.ly = 1;
        g.speed = 0.5f;
        g.Step();
        if (i == 90 || i == 135) {
            Check(std::fabs(Wrap(g.mech)) > 90 && NearAngle(g.view, 0) && NearAngle(g.Heading(), 0, 3),
                  "the target passes behind: the view and the walk keep their way");
        }
    }
    Check(g.maxStep < 0.01f && g.maxInject == 0, "all the way round: no step of the view");
    // M jumping over 45 deg in a tick under lock.
    g.mech = Wrap(g.mech + 170);
    g.Step();
    Check(NearAngle(g.view, 0), "M jumping under lock: the view does not go along");
}

void NoFlag() {
    Game g;
    g.flagWorks = false;
    g.enemy = {60, 2, 20};
    g.Run(0.05f);
    g.assist = true;
    g.Run(0.6f);
    g.lx = 1;
    g.speed = 20;
    g.Run(3.0f);
    Check(g.by == Steer::Bearing && g.ctl.state() == State::Locked && NearAngle(g.view, 0),
          "no flag: Target Assist is known by M tracking the target; the view was never dragged");
    Game h;
    h.flagWorks = false;
    h.enemy = {0, 2, 100};
    h.head = 70;
    h.Step();
    h.assist = true;
    h.Run(3.0f);
    Check(h.by == Steer::Bearing && h.out.inject == 0 && NearAngle(h.view, 70), "and with the head far off, by M that the auto-turn cannot move");
}

void SoftLock() {
    Game g;
    g.targeted = true;  // the automatic lock: a target, M free
    g.enemy = {30, 8, 60};
    g.Run(0.2f);
    g.head = 50;
    g.ly = 1;
    g.Run(0.3f);
    Check(NearAngle(g.Heading(), 50, 3), "the automatic lock: walking goes where the player looks before M has come round");
    g.Run(4.0f);
    Check(g.by == Steer::None && NearAngle(g.view, 50) && std::fabs(g.ctl.off()) < 15 && g.maxInject > 0,
          "and the auto-turn works as without a target");
}

void FlickPasses() {
    Game g;
    g.assist = true;
    g.Run(0.5f);
    const float before = g.view;
    g.rx = -1;
    g.Run(0.1f);
    Check(g.gameRx == 0, "during the flick the game gets nothing");
    g.rx = 0;
    g.Step();
    Check(g.gameRx == -1.0f, "the flick ends: a full stick that way");
    g.Run(0.1f);
    const float inPulse = g.gameRx;
    g.Run(0.1f);
    Check(inPulse == -1.0f && g.gameRx == 0, "for 0.12 s, then nothing");
    Check(std::fabs(Wrap(g.view - before)) < 5, "the view has hardly moved");
    g.c.flick = false;
    g.rx = 1;
    g.Run(0.1f);
    g.rx = 0;
    g.Step();
    Check(g.gameRx == 0, "flick off: not passed on");
    bl::Flick f;
    bool any = false;
    for (float x = 0; x < 1; x += 0.02f) any |= f.Tick(x, kDt) != 0;
    for (float x = 1; x > 0; x -= 0.02f) any |= f.Tick(x, kDt) != 0;
    f.Tick(0, kDt);
    for (int i = 0; i < 8; ++i) any |= f.Tick(0.6f, kDt) != 0;
    for (int i = 0; i < 8; ++i) any |= f.Tick(0, kDt) != 0;
    Check(!any, "a slow push and a half push are not flicks");
}

void Pause() {
    Game g;
    g.sceneStill = true;  // seen once: native stereo's word counts
    g.Step();
    g.sceneStill = false;
    g.Run(0.5f);
    // Learn the stick, then pause with the head turned away (run57, 11:04:35: 124.7 deg off, a full stick injected).
    g.rx = 1;
    g.Run(1.0f);
    g.rx = 0;
    g.Run(1.0f);
    const float slope = g.ctl.slope();
    Check(g.ctl.measured() && std::fabs(slope - 60) < 5, "a stick measured at 60 deg/s");
    g.paused = g.sceneStill = true;
    g.Step();
    const float base = g.out.viewYaw, mech = g.mech;
    g.head = 125;
    g.lx = 0;
    g.ly = -1;
    g.Mark();
    g.Run(10.0f);
    Check(g.maxInject == 0 && g.ctl.state() == State::Still && g.gameRx == 0, "ten seconds of pause with the head 125 deg off: nothing injected");
    Check(g.gameLx == 0 && g.gameLy == -1.0f, "the left stick goes to the menu as pushed");
    g.rx = 0.7f;
    g.Run(0.1f);
    Check(Near(g.gameRx, 0.7f), "and so does the right stick");
    g.rx = 0;
    g.ly = 0;
    g.Run(0.3f);
    Check(g.ctl.slope() == slope, "the measured rate is untouched");
    const float seen = g.view;
    g.Mark();
    g.paused = false;
    g.Run(0.2f);
    Check(NearAngle(g.view, seen) && NearAngle(g.out.viewYaw, base) && NearAngle(g.mech, mech), "play resumes: the view is as it was last seen");
    g.sceneStill = false;
    g.Run(0.1f);
    Check(g.out.inject == 0, "a quarter of a second to settle");
    g.Run(0.3f);
    Check(g.ctl.state() == State::Turning && std::fabs(g.out.inject) < 0.4f, "the auto-turn starts gently");
    g.Run(8.0f);
    Check(g.maxStep < 0.01f && g.ctl.state() == State::Idle && std::fabs(g.ctl.off()) < 6, "M comes round, the view never jumped");

    // Run56, 10:57:15: M spins 232 deg by itself as the menu closes.
    Game s;
    s.Run(0.2f);
    s.sceneStill = s.paused = true;
    s.Run(1.0f);
    s.paused = false;
    s.spin = 141;
    s.Mark();
    s.Run(0.2f);
    s.sceneStill = false;
    s.Run(1.45f);
    Check(NearAngle(s.view, 0) && s.maxStep < 0.01f && s.maxInject == 0, "M spinning as the menu closes: the view stays, nothing pushes against it");
    s.spin = 0;
    s.Run(8.0f);
    Check(NearAngle(s.view, 0) && std::fabs(s.ctl.off()) < 6, "then M is brought back to the head");

    // A pause under lock.
    Game l;
    l.Run(0.05f);
    l.assist = true;
    l.enemy = {50, 2, 50};
    l.head = 20;
    l.Run(1.0f);
    l.sceneStill = l.paused = true;
    l.rx = 1;
    l.Run(1.0f);
    Check(NearAngle(l.view, 20) && l.gameRx == 1.0f && !l.out.hold, "a pause under lock: the stick is the menu's, the view stays");
    l.rx = 0;
    l.sceneStill = l.paused = false;
    l.Run(1.0f);
    Check(l.ctl.state() == State::Locked && NearAngle(l.view, 20), "and the lock goes on after it");
}

void Stall() {
    // A menu nobody told us of: the pushed stick turns nothing.
    Game g;
    g.Run(0.2f);
    g.paused = true;
    g.head = 100;
    g.Run(0.5f);
    Check(g.maxInject > 0, "a menu without a sign: the auto-turn pushes at first");
    g.Run(0.5f);
    g.Mark();
    g.Run(2.0f);
    Check(g.maxInject == 0 && g.ctl.stalled(), "0.6 s that turned nothing: it lets go");
    g.paused = false;
    g.ly = 1;
    g.Run(0.1f);
    Check(!g.ctl.stalled() && g.ctl.state() == State::Turning, "the AC moves: it turns again");
}

void StalePad() {
    Game g;
    g.assist = true;
    g.head = 30;
    g.ly = 1;
    g.Run(1.0f);
    g.haveHead = false;  // the pad and the head pose stale: AcEyes ticks with no head and the stick at 0
    g.Run(0.5f);
    Check(NearAngle(g.view, 30) && NearAngle(g.out.move, Wrap(30 - g.mech)), "stale pads under lock: the view's base and the walk's way are kept");
    // The writer stopped: the words let go by themselves.
    sf::PublishMove(40, 1000);
    sf::PublishHold(true, 0, 1000);
    rv::padmap::XPad p;
    p.rx = 20000;
    p.ry = -9000;
    p.lx = 100;
    rv::padmap::XPad held = p;
    sf::HoldRight(&held, 1100);
    Check(sf::MoveDeg(1100) == 40 && held.rx == 0 && held.ry == 0 && held.lx == 100, "the hooks: turned, and the right stick withheld");
    rv::padmap::XPad old = p;
    sf::HoldRight(&old, 1151);
    Check(sf::MoveDeg(1151) == 0 && old == p, "over 150 ms old: the player's own sticks");
    sf::PublishHold(true, -1, 2000);
    held = p;
    sf::HoldRight(&held, 2000);
    Check(held.rx == -32767 && held.ry == 0, "a flick passed on");
    sf::PublishHold(false, 0, 2010);
    held = p;
    sf::HoldRight(&held, 2010);
    Check(held == p, "not held: untouched");
    const uint32_t changes = sf::Changes();
    sf::PublishHold(false, 0, 2020);
    Check(sf::Changes() == changes, "the same words again are not a change");
    sf::PublishMove(NAN, 2020);
    Check(sf::MoveDeg(2020) == 0, "not finite: no turn");
    sf::PublishMove(-25, 0xFFFFFFF0u);
    Check(sf::MoveDeg(0x10u) == -25 && sf::MoveDeg(0xF0u) == 0, "the age is right across the clock's wrap");
}

void StickMaths() {
    float x = 0, y = 1;
    sf::Turn(&x, &y, 90);
    Check(Near(x, 1) && Near(y, 0), "the view 90 deg right of M: forward is the game's right");
    x = 0;
    y = 1;
    sf::Turn(&x, &y, 180);
    Check(Near(x, 0) && Near(y, -1), "straight behind: forward is the game's back");
    x = 0.3f;
    y = -0.4f;
    sf::Turn(&x, &y, -137);
    Check(Near(std::sqrt(x * x + y * y), 0.5f), "the length is kept");
    x = y = 0;
    sf::Turn(&x, &y, 77);
    Check(x == 0 && y == 0, "a stick at rest stays at rest");
    x = 0.123f;
    y = 0.456f;
    sf::Turn(&x, &y, 0);
    Check(x == 0.123f && y == 0.456f, "no turn: not a bit changed");
    x = 1;
    y = 1;
    sf::Turn(&x, &y, 45);
    Check(Near(x, 1) && Near(y, 0), "a real pad's corner, over 1 long: its direction kept");
}

void WalkWithoutLock() {
    Game g;
    g.ly = 1;
    g.head = 14;  // inside the threshold: M stays, the walk does not
    g.Run(1.0f);
    Check(NearAngle(g.mech, 0) && NearAngle(g.Heading(), 14, 0.5f), "no lock, the head 14 deg off: walking goes along the view");
    g.c.moveHead = false;
    g.Run(0.1f);
    Check(NearAngle(g.Heading(), 0, 0.5f) && g.out.move == 0, "move body: along the mech's front");
    g.c.moveHead = true;
    // M spinning fast: the walk's way in the world holds to a frame's turn.
    g.head = 0;
    g.Run(0.5f);
    g.spin = 300;
    float worst = 0;
    for (int i = 0; i < 200; ++i) {
        g.Step();
        worst = std::fmax(worst, std::fabs(Wrap(g.Heading() - g.view)));
    }
    Check(worst < (300 + g.perStick) * kDt + 0.1f && NearAngle(g.view, 0), "M spinning at 300 deg/s: the walk stays within a frame's turn of the view");
    g.spin = 0;
    // The assault boost: L3 brings M to the head inside the threshold.
    Game a;
    a.head = 10;
    a.Run(0.5f);
    Check(NearAngle(a.mech, 0), "10 deg off: M stays");
    a.align = true;
    a.Run(0.1f);
    a.align = false;
    a.Run(2.0f);
    Check(std::fabs(Wrap(a.mech - 10)) < 3.5f && NearAngle(a.view, 10), "the assault boost's button: M comes to the head");
    Game off;
    off.c.lock = false;
    off.assist = true;
    off.enemy = {60, 2, 60};
    off.rx = 1;
    off.Run(0.3f);
    Check(!off.out.hold && off.gameRx == 1.0f && off.ctl.state() != State::Locked, "lock off: the stick is the game's");
}
}  // namespace

int main() {
    Place();
    Watch();
    Stands();
    LockWhileLookingAside();
    TargetBehind();
    NoFlag();
    SoftLock();
    FlickPasses();
    Pause();
    Stall();
    StalePad();
    StickMaths();
    WalkWithoutLock();
    if (g_failures) {
        std::printf("%d of %d check(s) FAILED\n", g_failures, g_checks);
        return 1;
    }
    std::printf("lock_on_selftest: all %d checks passed\n", g_checks);
    return 0;
}
