// Snap turns and the turning speed (src/comfort/Turning.h, TurnStick.h, src/body/BodyLock.h, docs/COMFORT.md), against a made-up game that turns the
// AC with its own inertia. The stick goes the whole way: the thumb, the D-pad's judge, the pad, the turner, the body lock, the hold, the game. Run:
//   build\bin\turning_selftest.exe
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>

#include "body/BodyLock.h"
#include "body/LivePlace.h"
#include "comfort/ComfortConfig.h"
#include "comfort/Turning.h"
#include "input/StickDpad.h"
#include "input/StickFrame.h"
#include "input/TurnInject.h"

namespace bl = rv::bodylock;
namespace cf = rv::comfort;
namespace pm = rv::padmap;
namespace sf = rv::stickframe;
using bl::Wrap;

namespace {
int g_failures = 0, g_checks = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    ++g_checks;
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }
bool NearAngle(float a, float b, float eps = 1e-3f) { return std::fabs(Wrap(a - b)) <= eps; }

cf::Config Snap(int deg) {
    cf::Config c;
    c.on = true;
    c.snap = deg;
    return c;
}
cf::Config Speed(float times) {
    cf::Config c;
    c.on = true;
    c.turnSpeed = times;
    return c;
}

// The game: 72 pictures a second. Its camera takes nothing under 0.49 of the stick, then 230 degrees a second for each whole stick (run53's trace; 117 at
// full), and comes up to its speed with a time constant.
struct Sim {
    bl::Config lock;
    cf::Config words;
    cf::Turner turner;
    bl::Controller ctl;
    pm::StickDpad dpad;
    float mech = 0, rate = 0;       // M and how fast it turns
    float head = 0;                 // the pilot's own
    float x = 0, y = 0;             // the thumb
    bool click = false;
    float gameTurns = 0;            // deg/s the game turns M by itself
    float turnsBy = 1;              // times the camera's own: an assault boost turns slower
    bool still = false, assist = false, active = true, moving = true, padLost = false;
    float dt = 1.0f / 72.0f;
    double ms = 5000;
    float gameX = 0;                // what the game last read
    int kits = 0, scans = 0, steps = 0;
    bl::Inputs in;
    bl::Outputs out;
    float worstView = 0;            // the most the base moved in one tick that was no step

    Sim() { lock.on = true; }
    void Step() {
        const float a = std::fabs(gameX);
        const float want = assist ? 0 : (a > 0.49f ? (gameX > 0 ? 1.0f : -1.0f) * 230.0f * (a - 0.49f) * turnsBy : 0);
        rate = still ? 0 : rate + (want - rate) * (1 - std::exp(-dt / 0.07f));
        if (!still) mech = Wrap(mech + (rate + gameTurns) * dt);
        ms += dt * 1000.0;
        const uint32_t now = static_cast<uint32_t>(ms);
        // xr/XrInput.cpp
        pm::VrControls v;
        v.rx = x, v.ry = y, v.rightStickClick = click;
        const pm::XPad whole = pm::Map(v, 0);
        pm::XPad pad = whole;
        const pm::StickDpad::Out d = dpad.Step(x, y, click, !still, ms);
        if (d.holdY) pad.ry = 0;
        if (d.holdX) pad.rx = 0;
        kits += d.pushed > 0;
        scans += d.pushed < 0;
        if (!padLost) cf::turnstick::Publish(whole, now);
        // body/AcEyes.cpp
        in = bl::Inputs{};
        in.active = active;
        in.mech = mech;
        in.haveHead = !padLost;
        in.head = head;
        in.stick = padLost ? 0 : pad.rx / 32767.0f;
        in.dt = dt;
        in.still = still;
        in.moving = moving;
        in.locked = assist;
        turner.Look(words, cf::turnstick::Now(now), !still, assist, now, &in);
        if (!active) turner.Forget();
        const float before = ctl.base();
        const bool had = out.view;
        out = ctl.Tick(lock, in);
        steps += in.snap != 0;
        if (had && out.view) worstView = std::max(worstView, std::fabs(Wrap(ctl.base() - before - in.snap)));
        sf::PublishHold(out.hold, out.pass, now);
        rv::turninject::Publish(out.inject, now);
        // input/InputHooks.cpp
        sf::HoldRight(&pad, now);
        gameX = rv::turninject::Add(pad.rx / 32767.0f, rv::turninject::Current(now));
    }
    void Run(float seconds) {
        for (int i = 0, n = std::max(1, static_cast<int>(std::lround(seconds / dt))); i < n; ++i) Step();
    }
    // The thumb goes there in 40 ms, stays, and goes back.
    void Push(float tx, float ty, float hold) {
        for (const float s : {0.33f, 0.66f, 1.0f}) x = tx * s, y = ty * s, Step();
        Run(hold);
        for (const float s : {0.66f, 0.33f, 0.0f}) x = tx * s, y = ty * s, Step();
    }
    float Behind() const { return std::fabs(Wrap(out.viewYaw + head - mech)); }
    // Seconds until the mech is within `deg` of the view.
    float Until(float deg, float most) {
        for (float t = 0; t < most; t += dt) {
            if (Behind() <= deg) return t;
            Step();
        }
        return most;
    }
};

void Flicks() {
    cf::SnapStick s;
    uint64_t t = 1000;
    auto look = [&](float x, float y, bool click = false, bool repeat = false) { return s.Look(x, y, click, repeat, t += 14); };
    Check(look(1, 0) == 0 && look(1, 0) == 0, "a stick already out when it is switched on does nothing");
    Check(look(0, 0) == 0 && look(0.6f, 0) == 0 && look(0.75f, 0) == 1 && look(1, 0) == 0, "from the middle past 0.7: one step to the right");
    int more = 0;
    for (int i = 0; i < 300; ++i) more += look(1, 0) != 0;
    Check(more == 0, "held for four seconds: no other step");
    Check(look(0.5f, 0) == 0 && look(-0.9f, 0) == 0 && look(0.2f, 0.1f) == 0 && look(-0.9f, 0.1f) == -1, "it has to come back to the middle before the next");
    look(0, 0);
    Check(look(-1, 0) == 0, "14 ms after it came back, 56 after the last step: too soon ...");
    t += 230;
    Check(look(-1, 0) == -1, "... and as soon as a quarter of a second is over it counts");
    t += 1000;
    look(0, 0);
    Check(look(0.71f, 0.70f) == 0 && look(0.8f, 0.6f) == 0 && look(0.9f, 0.4f) == 1, "askew it waits until it is plainly sideways");
    t += 1000;
    look(0, 0);
    Check(look(0.3f, 0.9f) == 0 && look(0.9f, 0.1f) == 0, "a push up that rolls over to the side is no step");
    t += 1000;
    look(0, 0);
    Check(look(0.8f, 0, true) == 0 && look(0.8f, 0) == 0, "pressed in (Target Assist) while it slides aside: no step, not after it either");
    t += 1000;
    look(0, 0);
    Check(look(NAN, 0) == 0 && look(1, 0) == 0, "not a number: as if it was gone");
    t += 1000;
    look(0, 0);
    int held = look(1, 0, false, true);
    for (int i = 0; i < 100; ++i) held += look(1, 0, false, true);  // 1.4 s
    Check(held == 5, "`repeat on`: one at once and then one every 0.35 s, 5 in 1.4 s");
}

void Sticks() {
    std::mt19937 r(5);
    bool same = true;
    for (int i = 0; i < 2000; ++i) {
        pm::XPad p;
        p.rx = static_cast<int16_t>(r()), p.ry = static_cast<int16_t>(r());
        p.buttons = (r() & 1) ? pm::kRightThumb : pm::kLeftThumb;
        const uint32_t now = r();
        cf::turnstick::Publish(p, now);
        const cf::turnstick::Stick s = cf::turnstick::Now(now + 200);
        same = same && s.live && s.click == ((p.buttons & pm::kRightThumb) != 0) && Near(s.x, p.rx / 32767.0f, 1e-6f) && Near(s.y, p.ry / 32767.0f, 4e-5f);
        same = same && !cf::turnstick::Now(now + 251).live;
    }
    Check(same, "the stick comes through in one word, both ways and the click, and is none after a quarter of a second");
}

void OneStep() {
    for (const int deg : {45, 90, -90}) {
        Sim s;
        s.words = Snap(std::abs(deg));
        s.mech = 170;
        s.Run(0.5f);
        s.Push(deg > 0 ? 1.0f : -1.0f, 0.1f, 0.08f);
        const float to = Wrap(170.0f + static_cast<float>(deg));
        const bool at = NearAngle(s.out.viewYaw, to) && s.steps == 1;
        const float took = s.Until(5, 6);
        s.Run(3);
        char w[160];
        std::snprintf(w, sizeof(w), "a flick, snap %+d: the view is at the step at once and stays to the bit; the AC comes round in %.2f s", deg, took);
        Check(at && NearAngle(s.out.viewYaw, to, 0) && s.steps == 1 && s.worstView == 0 && s.Behind() < 3.2f && took < 1.6f, w);
    }
    Sim h;
    h.words = Snap(15);
    h.Run(0.5f);
    h.Push(1, 0, 0.05f);
    h.Run(3);
    Check(NearAngle(h.out.viewYaw, 15, 0) && std::fabs(Wrap(h.mech - 15)) < 3.2f, "a step of 15 degrees, no more than the auto-turn's threshold: the AC comes after it all the same");
    Sim p;
    p.words = Snap(45);
    p.Run(0.5f);
    p.head = 60;  // the pilot looks to the right and stays so
    p.Run(3);
    p.Push(1, 0, 0.05f);
    p.Run(4);
    Check(NearAngle(p.out.viewYaw, 45, 0) && std::fabs(Wrap(p.mech - 105)) < 3.2f, "with the head 60 degrees aside: the AC comes to where the pilot looks");
}

void Held() {
    Sim s;
    s.words = Snap(45);
    s.Run(0.5f);
    s.Push(1, 0, 3.0f);
    Check(s.steps == 1 && NearAngle(s.out.viewYaw, 45, 0) && std::fabs(Wrap(s.mech - 45)) < 5, "held for 3 s: one step, the game turns no farther than the view, and the AC came while the stick was still out");
    s.words.repeat = true;
    s.Run(0.5f);
    s.Push(1, 0, 1.2f);
    Check(s.steps == 5, "`repeat on`: four more in 1.2 s");
    const float to = s.out.viewYaw;
    s.Run(5);
    Check(NearAngle(to, 225, 0) && NearAngle(s.out.viewYaw, to, 0) && s.Behind() < 3.2f, "... 180 degrees ahead of the AC, which comes after all of them");
}

void Several() {
    Sim s;
    s.words = Snap(45);
    s.Run(0.5f);
    float most = 0;
    for (int i = 0; i < 4; ++i) {
        s.Push(1, 0, 0.05f);
        s.Run(0.15f);
        most = std::max(most, s.Behind());
    }
    Check(s.steps == 4 && NearAngle(s.out.viewYaw, 180, 0) && most > 45, "four flicks while the AC still turns after the first: they add up to 180");
    const float took = s.Until(5, 8);
    std::printf("      the AC needs %.2f s more\n", took);
    s.Run(3);
    Check(s.Behind() < 3.2f && s.worstView == 0, "... the AC comes round, the view stood still all the time");
    // To the right and back to the left before the AC has turned.
    s.Push(1, 0, 0.03f);
    s.Run(0.15f);
    s.Push(-1, 0, 0.03f);
    s.Run(3);
    Check(NearAngle(s.out.viewYaw, 180, 0) && s.Behind() < 3.2f, "one to the right, one to the left: back where it was, the AC too");
}

void Boost() {
    Sim s;
    s.words = Snap(90);
    s.turnsBy = 0.4f;  // (made up: slower in an assault boost)
    s.Run(0.5f);
    s.Push(-1, 0.2f, 0.05f);
    const float took = s.Until(15, 9);
    s.Run(5);
    Check(NearAngle(s.out.viewYaw, -90, 0) && s.worstView == 0 && s.Behind() < 3.2f && took > 1.5f, "in a boost that turns slowly: the view waits at the step, the AC comes late");
    // The walk goes along the view from the first moment.
    Sim w;
    w.words = Snap(90);
    w.Run(0.5f);
    w.Push(1, 0, 0.05f);
    float worst = 0;
    for (int i = 0; i < 200; ++i) {
        w.Step();
        float x = 0, y = 1;
        sf::Turn(&x, &y, w.out.move);
        worst = std::max(worst, std::fabs(Wrap(w.mech + std::atan2(x, y) * 57.29578f - w.out.viewYaw)));
    }
    Check(worst < 0.01f, "all the while the left stick pushed forward walks along the view, not along the AC");
}

void LostFramesAndMenus() {
    Sim s;
    s.words = Snap(45);
    s.Run(0.5f);
    s.Push(1, 0, 0.05f);
    s.dt = 0.2f;  // a hitch
    s.Step();
    s.dt = 0.4f;  // longer than the lock takes for a step
    s.Step();
    s.dt = 1.0f / 72.0f;
    s.Run(3);
    Check(NearAngle(s.out.viewYaw, 45, 0) && s.steps == 1 && s.Behind() < 3.2f, "hitches of 0.2 and 0.4 s in the middle: one step, the view on it, the AC there");
    // The headset's own menu: the controls are gone for a second, with the stick out.
    s.x = 1;
    s.Step();
    s.x = 1;
    s.Step();
    s.padLost = true;
    s.Run(1);
    s.padLost = false;
    s.Run(0.5f);
    Check(s.steps == 2, "the controls lost with the stick out: when they come back it is no new flick");
    s.x = 0;
    s.Run(3);

    // The pause menu, opened while the AC is on its way; there the stick is the menu's.
    Sim m;
    m.words = Snap(90);
    m.Run(0.5f);
    m.Push(1, 0, 0.05f);
    m.Run(0.2f);
    const float half = m.mech;
    m.still = true;
    m.Step();
    m.x = 1;
    m.Step();
    m.Step();
    Check(m.gameX > 0.9f && m.steps == 1, "the pause menu opens in the middle of it: the menu gets the stick, the view no step");
    m.Run(2);
    m.still = false;
    m.Run(0.3f);
    Check(m.steps == 1 && NearAngle(m.out.viewYaw, 90, 0) && Near(m.gameX, m.out.inject, 1e-4f), "it closes with the stick still out: no step, and the game does not get it");
    m.x = 0;
    m.Run(4);
    Check(std::fabs(Wrap(half - 90)) > 20 && m.Behind() < 3.2f && NearAngle(m.out.viewYaw, 90, 0), "... and the AC comes the rest of the way");
    // The garage: the gate closes and opens, the stick out over the opening.
    m.active = false;
    m.x = 1;
    m.Run(1);
    Check(!m.out.hold && m.gameX > 0.9f, "no play: the stick is the game's");
    m.active = true;
    m.Run(1);
    Check(m.steps == 1, "back in play with the stick out: no step");
}

void KitsAndScans() {
    // Thumbs of all kinds: what is a step takes no kit, and what takes a kit is no step.
    std::mt19937 r(11);
    std::uniform_real_distribution<float> angle(0, 6.2831853f), jitter(-0.12f, 0.12f), size(0.6f, 1.0f);
    int both = 0, steps = 0, kits = 0, scans = 0;
    for (int i = 0; i < 4000; ++i) {
        Sim s;
        s.words = Snap(45);
        s.Run(0.3f);
        float a = angle(r);
        const float roll = i % 3 == 0 ? jitter(r) * 2 : 0;  // some roll along the rim
        const float m = size(r);
        const int k = i % 5;
        for (int j = 0; j < k; ++j) s.x = m * j / k * std::cos(a), s.y = m * j / k * std::sin(a), s.Step();
        for (int j = 0; j < 12; ++j) s.x = m * std::cos(a), s.y = m * std::sin(a), s.Step(), a += roll;
        s.x = s.y = 0;
        s.Run(0.1f);
        both += s.steps && (s.kits || s.scans);
        steps += s.steps > 0, kits += s.kits, scans += s.scans;
    }
    std::printf("      4000 pushes: %d steps, %d kits, %d scans, %d of them both\n", steps, kits, scans, both);
    Check(both == 0 && steps > 900 && kits > 100 && scans > 200, "4000 pushes every way, straight, quick, rolling: none is a step and a repair kit or a scan at once");
}

void Assist() {
    Sim s;
    s.words = Snap(45);
    s.Run(0.5f);
    s.assist = true;
    s.gameTurns = 15;  // the mech follows its target
    s.Run(1);
    s.Push(1, 0, 0.05f);
    const float m0 = s.mech;
    bool quiet = true;
    for (int i = 0; i < 72; ++i) s.Step(), quiet = quiet && s.gameX == 0;
    Check(NearAngle(s.out.viewYaw, 45, 0) && s.worstView == 0 && quiet, "Target Assist: the flick steps the view, and the game gets neither stick nor flick, so the lock stays");
    Check(std::fabs(Wrap(s.mech - m0 - 15)) < 0.1f, "... the mech stays with its target");
    s.assist = false;
    s.gameTurns = 0;
    s.Run(5);
    Check(NearAngle(s.out.viewYaw, 45, 0) && s.Behind() < 3.2f, "the lock ends: the view stays, the AC comes to it");
    // Without snap turns a flick under it goes on to the game, as it always did.
    Sim o;
    o.Run(0.5f);
    o.assist = true;
    o.Run(0.5f);
    float most = 0;
    o.Push(1, 0, 0.02f);
    for (int i = 0; i < 20; ++i) o.Step(), most = std::max(most, o.gameX);
    Check(most == 1, "snap 0: the flick still goes to the game there");
    // `turnspeed` under it: the lock's own turn, faster or slower.
    auto turned = [](float speed) {
        Sim q;
        if (speed != 1) q.words = Speed(speed);
        q.Run(0.5f);
        q.assist = true;
        q.Run(0.5f);
        q.x = 1;
        q.Run(0.7f);
        return q.out.viewYaw;
    };
    const float one = turned(1), half = turned(0.5f);
    std::printf("      Target Assist, the stick held 0.7 s: %.1f deg, at half the speed %.1f\n", one, half);
    Check(one > 65 && half > 0.45f * one && half < 0.6f * one, "`turnspeed 0.5` under Target Assist: half as far");
}

void NoDrift() {
    Sim s;
    s.words = Snap(45);
    s.mech = 33.3f;
    s.Run(0.5f);
    std::mt19937 r(3);
    int sum = 0;
    float worst = 0;
    for (int i = 0; i < 100; ++i) {
        const int way = (r() % 3) ? 1 : -1;
        sum += way;
        s.Push(static_cast<float>(way), 0, 0.05f);
        s.Run(0.12f + 0.01f * static_cast<float>(r() % 250));
        worst = std::max(worst, std::fabs(Wrap(s.out.viewYaw - 33.3f - 45.0f * static_cast<float>(sum))));
    }
    s.Run(5);
    std::printf("      after 100 snaps the view is %.6f deg off the sum of its steps, the AC %.2f off the view\n", worst, s.Behind());
    Check(s.steps == 100 && worst < 1e-3f && s.Behind() < 3.2f && s.turner.stepped() == sum * 45, "100 snaps, some before the AC is there: no drift of the view, none of the AC against it");
    // The game turns the AC by itself, a little all the time: the view does not go along, and the AC never gets away.
    Sim g;
    g.words = Snap(45);
    g.gameTurns = 4;
    g.Run(0.5f);
    const float to = Wrap(g.out.viewYaw + 45);
    g.Push(1, 0, 0.05f);
    g.Run(30);
    std::printf("      ... the AC %.1f deg off then\n", g.Behind());
    Check(NearAngle(g.out.viewYaw, to, 0) && g.Behind() < 20, "a game that turns the AC by itself for 30 s: it never turns the view");
}

void Faster() {
    Check(cf::ScaledStick(0.83f, 1) == 0.83f && cf::ViewShare(1, 1) == 1 && cf::ScaledStick(0.3f, 0.5f) == 0.3f, "turnspeed 1: the stick as it is; a stick that turns nothing yet as well");
    Check(Near(cf::ScaledStick(1, 0.5f), 0.745f) && Near(cf::ScaledStick(-1, 0.5f), -0.745f) && cf::ScaledStick(1, 2) == 1 && Near(cf::ScaledStick(0.6f, 2), 0.71f),
          "half the speed is half of what is over the game's dead zone, twice is twice of it, never over 1");
    Check(cf::ViewShare(0.6f, 2) == 1 && Near(cf::ViewShare(1, 2), 2) && Near(cf::ViewShare(-1, 1.5f), 1.5f) && cf::ViewShare(1, 0.5f) == 1, "the view goes ahead only of a game that is at its full stick");
    // How fast the view turns with the stick held full, after it is up to speed, and how far the AC is behind it at the end.
    struct R {
        float rate, lead, behind, even;
    };
    auto turn = [](float speed, float stick, float seconds) {
        Sim s;
        if (speed != 1) s.words = Speed(speed);
        s.Run(0.5f);
        s.x = stick;
        s.Run(0.35f);
        const float b0 = s.out.viewYaw, m0 = s.mech;
        s.Run(0.25f);
        R r{Wrap(s.out.viewYaw - b0) / 0.25f, 0, 0, 0};
        r.even = std::fabs(Wrap(s.out.viewYaw - b0) - Wrap(s.mech - m0));
        s.Run(seconds);
        r.lead = s.Behind();
        s.x = 0;
        s.Run(6);
        r.behind = s.Behind();
        return r;
    };
    const R one = turn(1, 1, 0.2f);
    for (const float k : {0.2f, 0.5f, 0.8f}) {
        const R q = turn(k, 1, 0.2f);
        char w[160];
        std::snprintf(w, sizeof(w), "turnspeed %.1f: %.0f deg/s in place of %.0f, AC and view together to the hundredth", k, q.rate, one.rate);
        Check(Near(q.rate / one.rate, k, 0.03f) && q.even < 0.01f && q.behind < 0.5f, w);
    }
    const R two = turn(2, 1, 0.2f), back = turn(2, -1, 0.2f), weak = turn(2, 0.7f, 0.2f);
    std::printf("      turnspeed 2: %.0f deg/s, the AC %.0f behind; with 0.7 of the stick %.0f, %.2f behind\n", two.rate, two.lead, weak.rate, weak.lead);
    Check(Near(two.rate / one.rate, 2, 0.05f) && Near(back.rate, -two.rate, 0.5f) && two.behind < 3.2f && two.lead > 40, "turnspeed 2: twice as fast either way, the AC behind it, and it comes after");
    Check(weak.even < 0.01f && weak.behind < 0.5f, "... with less stick the game can do it: together again");
    const R far = turn(2, 1, 6.0f);
    std::printf("      held for 6 s: %.0f ahead; 6 s after that %.1f\n", far.lead, far.behind);
    Check(far.lead > 90 && far.lead < 111 && far.behind < 3.2f, "held for 6 s: the view never gets more than 110 degrees ahead");
    // What a full stick turns is measured as before: with the stick the game gets.
    Sim m, n;
    n.words = Speed(0.5f);
    for (Sim* s : {&m, &n}) {
        s->Run(0.5f);
        s->x = s == &m ? 0.745f * 0.86f + 0.12f : 1.0f;  // (the pad's own dead zone taken off)
        s->Run(1.5f);
    }
    Check(m.ctl.measured() && Near(m.ctl.slope(), n.ctl.slope(), 0.2f), "a full stick at half the speed measures what the same turn without it does");
}

// Everything off: not a bit of what the body lock gets is touched, and what it is given by default changes nothing.
void Untouched() {
    std::mt19937 r(17);
    bool same = true;
    cf::Turner t;
    for (int i = 0; i < 5000; ++i) {
        bl::Inputs a;
        a.active = (r() & 7) != 0;
        a.mech = static_cast<float>(r() % 36000) * 0.01f;
        a.stick = static_cast<float>(static_cast<int16_t>(r())) / 32767.0f;
        a.locked = (r() & 3) == 0;
        a.still = (r() & 7) == 0;
        a.head = static_cast<float>(r() % 100);
        a.dt = 0.0139f;
        bl::Inputs b;
        std::memcpy(&b, &a, sizeof(a));
        cf::Config off;  // no file; a file that says only other things; the words at their rest
        if (i % 3 == 1) off = Speed(1);
        if (i % 3 == 2) off = cf::ParseConfig("vignette strong\nblink on\nrepeat on\n").config;
        cf::turnstick::Stick s;
        s.live = true, s.x = a.stick, s.y = 0;
        t.Look(off, s, !a.still, a.locked, static_cast<uint64_t>(i) * 14, &b);
        same = same && std::memcmp(&a, &b, sizeof(a)) == 0;
    }
    Check(same && t.stepped() == 0, "snap 0 and turnspeed 1: the body lock gets every bit as it was, 5000 random ticks");
    const bl::Inputs d;
    Check(d.snap == 0 && d.share == 1 && !d.mine && d.pass == 0 && rv::liveplace::Source{}.baseShare == 1, "and that is what it takes for nothing asked");
}

void Words() {
    const cf::ConfigParse p = cf::ParseConfig("snap 30\nrepeat on\nturnspeed 0.6\nblink on\n");
    Check(p.errors.empty() && p.config.snap == 30 && p.config.repeat && Near(p.config.turnSpeed, 0.6f) && p.config.blink, "the words are read");
    Check(!cf::ParseConfig("snap 45\n").config.repeat && !cf::ParseConfig("repeat maybe\n").errors.empty(), "repeat is off by itself, and only on or off");
}

// A step taken while the game writes its three cameras, and the drawn base of a view that turns faster than the mech.
void AtTheCamera() {
    cf::StepLatch l;
    double ms = 100;
    l.Write(0, ms);
    bool mixed = false;
    int stepped = 0, shown = 0;
    std::mt19937 r(23);
    int frames = 0;
    for (int f = 0; f < 2000; ++f) {
        ms += 13.9;
        const int when = static_cast<int>(r() % 40);  // before which camera's write the step's read is out, if any
        float first = 0;
        for (int c = 0; c < 3; ++c) {
            if (when == c) stepped += 45;
            l.Write(stepped, ms + 0.04 * c);
            const float base = static_cast<float>(stepped) - l.Early(stepped);
            if (c == 0) first = base;
            else mixed = mixed || base != first;
        }
        shown = l.shown();
        frames += when < 3;
    }
    ms += 13.9;
    l.Write(stepped, ms);
    Check(!mixed && frames > 100 && l.shown() == stepped && stepped - shown <= 45, "a step taken between a frame's three cameras: all three have the same base, the next frame has the step");
    rv::liveplace::Source s;
    s.baseFollows = true;
    s.yawDeg = 10;
    const float as = rv::liveplace::BaseNow(s, 1.0f, true, 12, 0.0139);
    s.baseShare = 2;
    Check(Near((as - 1.0f) * 57.29578f, 2, 1e-3f) && Near((rv::liveplace::BaseNow(s, 1.0f, true, 12, 0.0139) - 1.0f) * 57.29578f, 4, 1e-3f), "a read of the frame before: the view goes on by its own share of the turn");
}

void Watching() {
    using Say = cf::ComesAfter::Say;
    cf::ComesAfter a;
    Check(a.Look(false, true, 170, 0, 0.1f) == Say::Nothing, "no step: nothing to watch, wherever the AC looks");
    a.Look(true, true, 45, 0, 0.0f);
    Say got = Say::Nothing;
    float m = 0;
    for (int i = 0; i < 40 && got == Say::Nothing; ++i) got = a.Look(false, true, 45 - (m += 4), m, 0.05f);
    Check(got == Say::There && Near(a.seconds(), 0.4f, 0.051f), "it comes round: said once, with the time it took");
    a.Look(true, true, 45, 0, 0);
    int said = 0;
    for (int i = 0; i < 200; ++i) said += a.Look(false, true, 45, 0.5f, 0.05f) == Say::Stuck;
    Check(said == 1, "it does not come: said once, after 2 s");
    a.Look(true, true, 45, 0, 0);
    said = 0;
    for (int i = 0; i < 200; ++i) said += a.Look(false, false, 45, 0, 0.05f) != Say::Nothing;
    Check(said == 0, "a lock or a menu holds it: nothing to say");
    a = {};
    a.Look(true, true, 180, 0, 0);
    said = 0;
    for (int i = 0; i < 100; ++i) said += a.Look(false, true, 180 - 1.5f * static_cast<float>(i), 1.5f * static_cast<float>(i), 0.05f) == Say::Stuck;
    Check(said == 0, "slowly, 180 degrees in 6 s: it comes, nothing wrong with that");

    cf::JumpWatch j;
    int n = 0;
    float b = 0;
    for (int i = 0; i < 500; ++i) n += j.Look(true, b = Wrap(b + 3.6f), 0, 0.0139f);
    n += j.Look(true, b = Wrap(b + 45), 45, 0.0139f);
    n += j.Look(true, b = Wrap(b + 30), 0, 0.11f);  // a hitch while it turns
    Check(n == 0, "260 degrees a second, a step, a hitch in a turn: no jumps");
    Check(j.Look(true, b = Wrap(b + 114), 0, 0.0139f), "run92, 12:48:22: a menu closes on another shot, 114 degrees at once: one");
    j.Look(false, 0, 0, 0.5f);
    j.Look(false, 0, 0, 0.7f);
    Check(!j.Look(true, 100, 0, 0.0139f), "after a second without a base it is another place, not a jump");
}

}  // namespace

int main() {
    Words();
    Flicks();
    Sticks();
    OneStep();
    Held();
    Several();
    Boost();
    LostFramesAndMenus();
    KitsAndScans();
    Assist();
    NoDrift();
    Faster();
    Untouched();
    AtTheCamera();
    Watching();
    if (g_failures) {
        std::printf("%d of %d check(s) FAILED\n", g_failures, g_checks);
        return 1;
    }
    std::printf("turning_selftest: all %d checks passed\n", g_checks);
    return 0;
}
