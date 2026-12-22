// Offline checks for the sword's push (docs/SWORD-PUSH.md): the words, one push for each swing and its raise and a reason for
// each that gets none, ground and air, at whom the reticle points, the push and the magnet from frame to frame, the swing that
// lands on arrival, the proof before any write, the pad's quick boost, and the game's two modules over a fake address space
// with a fake game that plays the movement step as it was read in the exe (Channel::Add and Carry).

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "bridge_fake.h"

#include "bridge/MoveObjects.h"
#include "bridge/Status.h"
#include "push/PushConfig.h"
#include "push/PushMath.h"
#include "push/PushPad.h"

using namespace rv;
using namespace rv::swordpush;
using bridgetest::Check;

namespace {

bool Near(float a, float b, float tol = 0.01f) { return std::fabs(a - b) <= tol; }
bool Near(V3 a, V3 b, float tol = 0.01f) { return Len(a - b) <= tol; }
constexpr float kDt = 1.0f / 90;

void TestWords() {
    const Config d = ParseConfig("").config;
    Check(!Config{}.on && !Config{}.Any(), "words: no file is off");
    Check(d.on && !d.sim && !d.probe && d.way == Way::Velocity, "words: an empty file is on, by velocity");
    Check(d.air.least > d.ground.most, "words: the least in the air is more than the most on the ground");
    const ConfigParse p = ParseConfig(
        "\xEF\xBB\xBFground 5 12 # metres\r\nAIR = 20, 60\nreach 120\nstop_short 9\nmin_speed 30\nfull_speed 90\ncooldown 0.5\nlog off\nsim\n"
        "way carry\nground_time 0.2\nair_time 0.3 0.6\ncone 20\nfree 0\nmost 200\nprobe on\nquick_room 30\n");
    const Config& c = p.config;
    Check(p.errors.empty() && c.ground.least == 5 && c.ground.most == 12 && c.air.least == 20 && c.air.most == 60 && c.reach == 120 &&
              c.stopShort == 9 && c.minSpeed == 30 && c.fullSpeed == 90 && c.cooldown == 0.5f && !c.log && c.sim && c.way == Way::Carry &&
              c.groundTime.least == 0.2f && c.groundTime.most == 0.2f && c.airTime.most == 0.6f && c.cone == 20 && c.free == 0 && c.most == 200 &&
              c.probe && c.quickRoom == 30,
          "words: all of them");
    Check(ParseConfig("way boost").config.way == Way::Boost, "words: way boost");
    Check(!ParseConfig("off\nprobe").config.on && ParseConfig("off\nprobe").config.Any(), "words: off with the probe reads only");
    Check(d.magnet && d.meet && d.magnetGround.most > d.magnetGround.least && d.magnetAir.least >= d.magnetGround.most, "words: the magnet and its hit are on, further in the air");
    const Config m = ParseConfig("magnet off\nmeet off\nmagnet_ground 35\nmagnet_air 40 60\nmagnet_speed 90 150\n").config;
    Check(!m.magnet && !m.meet && m.magnetGround.least == 35 && m.magnetGround.most == 35 && m.magnetAir.least == 40 && m.magnetAir.most == 60 &&
              m.magnetSpeed.least == 90 && m.magnetSpeed.most == 150,
          "words: the magnet's");
    Check(ParseConfig("").notes.find("MAGNET") != std::string::npos && ParseConfig("way boost").notes.find("NO magnet") != std::string::npos,
          "words: the log says whether it pulls; only `way velocity` can");
    const ConfigParse bad = ParseConfig("ground 9 3\nair 1000\nreach many\nway up\npusch 3\nlog maybe\n");
    int said = 0;
    for (size_t at = 0; (at = bad.errors.find(':', at)) != std::string::npos; ++at) ++said;
    Check(said == 6 && bad.config.ground.most == d.ground.most && bad.config.air.most == d.air.most && bad.config.reach == d.reach,
          "words: six wrong lines are said and change nothing");
    Check(ParseConfig("min_speed 100\nfull_speed 50").config.fullSpeed > 100, "words: full_speed stays over min_speed");
}

void TestSwing() {
    Config c;
    c.minSpeed = 45, c.fullSpeed = 125, c.cooldown = 0.35f;
    SwingTrigger t;
    float s = -1;
    double now = 10, at = -1;
    uint32_t last = 0;
    // `top`: the fastest of the swing so far; it is counted as its number is first seen, or `late` seconds before.
    auto step = [&](bool on, uint32_t n, float top, double dt = 0.011, double late = 0) {
        now += dt;
        if (n != last) at = now - late, last = n;
        s = -1;
        return t.Step({on, n, top, at, now}, c, &s);
    };
    Check(step(true, 7, 90, 0.011, 5) == SwingDo::None && step(true, 7, 90) == SwingDo::None, "swing: one counted long before the first look is none of ours");
    Check(step(true, 8, 40) == SwingDo::None, "swing: counted, but too slow yet");
    Check(step(true, 8, 85) == SwingDo::Start && Near(s, 0.5f), "swing: fast enough: a push, half strength");
    Check(step(true, 8, 86) == SwingDo::None, "swing: hardly faster is nothing new");
    Check(step(true, 8, 125) == SwingDo::Raise && Near(s, 1), "swing: the same swing gets faster: raised to full");
    Check(step(true, 8, 200) == SwingDo::None, "swing: no more than full");
    Check(step(true, 9, 100, 0.2) == SwingDo::Skip && t.Why() == Skipped::Soon && t.Number() == 9, "swing: too soon after the last: none, and it says so");
    Check(step(true, 9, 120, 0.3) == SwingDo::None, "swing: ... nor a late one");
    Check(step(true, 10, 60) == SwingDo::Start && Near(s, 0.1875f), "swing: the next one pushes again");
    Check(step(true, 10, 120, 1.6) == SwingDo::None, "swing: a second and a half later it does not grow any more");

    // Run66: this thread was held up for 50 to 90 ms, and the swing was over by then.
    Check(step(true, 11, 60, 0.09, 0.08) == SwingDo::Start, "swing: seen 80 ms late, its tip slow again: a push all the same");
    Check(step(true, 12, 60, 1, 0.6) == SwingDo::Skip && t.Why() == Skipped::Late, "swing: seen 0.6 s late: none, and it says so");
    Check(step(true, 13, 30, 1) == SwingDo::None && step(true, 13, 30, 1.0) == SwingDo::None && step(true, 13, 30, 0.6) == SwingDo::Skip &&
              t.Why() == Skipped::Slow,
          "swing: one that stays slow: none, said once it is over");
    Check(step(true, 14, 30, 1) == SwingDo::None && step(true, 15, 90, 0.2) == SwingDo::Skip && t.Why() == Skipped::Slow && t.Number() == 14 &&
              step(true, 15, 90) == SwingDo::Start && t.Number() == 15,
          "swing: ... or as the next one comes, which is not lost by that");
    Check(step(false, 16, 100, 1) == SwingDo::Skip && t.Why() == Skipped::Away && step(true, 16, 100, 0.1) == SwingDo::None, "swing: with the sword away: none, also not after");
    Check(step(true, 17, 30, 1) == SwingDo::None && step(false, 17, 90) == SwingDo::Skip && t.Why() == Skipped::Away, "swing: a slow one does not begin behind a menu");
    Check(step(true, 18, 60, 1) == SwingDo::Start && step(false, 18, 60) == SwingDo::None && step(true, 18, 120) == SwingDo::None,
          "swing: nor does one go on after it");
    Check(step(true, 19, NAN, 1) == SwingDo::None, "swing: a speed that is no number is none");
    Check(step(true, 0, 90, 1) == SwingDo::Skip && step(true, 0, 90) == SwingDo::None && step(true, 1, 90, 1) == SwingDo::Start, "swing: counted from nothing again: the first is a swing");
    SwingTrigger early;
    Check(early.Step({true, 1, 90, 5, 5.05}, c, &s) == SwingDo::Start, "swing: the very first look at a fresh one: a push");
    Check(Strength(c, 20) == 0 && Strength(c, 500) == 1, "swing: strength from 0 to 1");
    for (Skipped w : {Skipped::Soon, Skipped::Late, Skipped::Slow, Skipped::Away}) Check(SkippedText(w)[0] != 0 && SkippedText(w)[0] != '?', "swing: each reason has its words");
}

void TestAir() {
    AirWatch a;
    Check(!a.Step({0, {30, 0, 0}, kDt}), "air: on the ground");
    Check(!a.Step({0.02f, {30, 0, 0}, kDt}), "air: a bump of 0.02 s is none");
    Check(a.Step({0.2f, {0, 0, 0}, kDt}), "air: hovering still counts, by the game's own seconds");
    Check(!a.Step({0, {30, 0, 0}, kDt}), "air: down again");
    Check(!a.Step({0, {0, 20, 0}, kDt}) && a.Step({0, {0, 20, 0}, kDt}), "air: rising fast for two frames is the air whatever the count says");
    Check(a.Step({0, {0, 0, 0}, kDt}), "air: and a moment longer at the top");
    for (int i = 0; i < 30; ++i) a.Step({0, {20, 0, 0}, kDt});
    Check(!a.Air(), "air: level for a while is the ground");
    bool slope = false;
    for (int i = 0; i < 10; ++i) slope |= a.Step({0, {40, 14, 0}, kDt});
    Check(!slope, "air: running up a slope is not");
}

AimIn Stand() {
    AimIn a;
    a.ac = {0, 0, 0};
    a.acHeight = 10;
    a.eye = {0, 9, 0};
    a.view = {0, 0, 1};
    return a;
}
V3 Toward(const AimIn& a, V3 at) { return Unit(at - a.eye, {0, 0, 1}); }

void TestAim() {
    Config c;
    c.stopShort = 7, c.reach = 90, c.cone = 35, c.magnetGround = {50, 70}, c.magnetAir = {70, 90};
    const Foe foes[] = {{{60, 0, 0}, 4, 10, 1}, {{10, 0, 50}, 4, 10, 2}, {{0, 30, 60}, 4, 10, 3}, {{0, 0, -20}, 4, 10, 4}};
    AimIn a = Stand();
    Aim g = Choose(a, foes, 4, c);
    Check(g.at == At::Reticle && g.foe == 1 && g.reaches, "aim: the one next to the reticle, not the nearer one behind");
    Check(Near(g.away, std::sqrt(2600.0f) - 4) && Near(g.room, g.away - 7) && Near(g.gap, g.away), "aim: from the AC's middle to its hull, less what is kept free");
    Check(g.way.y == 0 && Near(Len(g.way), 1), "aim: level on the ground");

    // The reticle, not the distance: two enemies, the far one under it.
    const Foe two[] = {{{-9, 0, 25}, 4, 10, 1}, {{8, 0, 55}, 4, 10, 2}};
    a.view = Toward(a, {8, 5, 55});
    g = Choose(a, two, 2, c);
    Check(g.foe == 1 && g.off == 0, "aim: the reticle is on the far one: that one, though another is nearer");
    a.view = Toward(a, {-9, 5, 25});
    Check(Choose(a, two, 2, c).foe == 0, "aim: ... and on the near one: that one");
    const Foe behind[] = {{{0, 0, 60}, 4, 10, 1}, {{1, 0, 30}, 4, 10, 2}};
    a.view = {0, 0, 1};
    Check(Choose(a, behind, 2, c).foe == 1, "aim: one behind the other: the nearer");
    const Foe beyond[] = {{{0, 0, 85}, 4, 10, 1}, {{15, 0, 40}, 4, 10, 2}};
    g = Choose(a, beyond, 2, c);
    Check(g.foe == 1, "aim: the magnet's range goes before the reticle's middle: the sword gets to this one");
    Check(Choose(a, beyond, 1, c).foe == 0 && !Pulls(c, Choose(a, beyond, 1, c), false, 1), "aim: ... with nobody in it the far one gives the way");
    // To the hull, not to the middle: a large one at 38 degrees whose side is in the cone, a small one whose is not.
    const Foe large{{39.4f, 0, 50.4f}, 12, 30, 1}, little{{39.4f, 0, 50.4f}, 2, 10, 2};
    Check(Choose(a, &large, 1, c).foe == 0 && Choose(a, &little, 1, c).foe == -1, "aim: the cone is to its hull");
    // High up: the reticle on its head is as good as on its feet.
    const Foe tall{{0, 0, 40}, 5, 60, 1};
    a.view = Toward(a, {0, 50, 40});
    Check(Choose(a, &tall, 1, c).off == 0, "aim: anywhere on a tall one is on it");

    // The lock.
    a = Stand();
    a.locked = true;
    a.lockPoint = {60, 6, 1};
    a.view = Unit(V3{0.9f, 0, 0.45f}, {});
    g = Choose(a, foes, 4, c);
    Check(g.at == At::Locked && g.foe == 0 && Near(g.way, {1, 0, 0}), "aim: the locked one, when the reticle is on nobody");
    a.view = Toward(a, {10, 5, 50});
    g = Choose(a, foes, 4, c);
    Check(g.at == At::Reticle && g.foe == 1, "aim: the reticle is clearly on another: that one, not the locked one");
    const Foe pair[] = {{{0, 0, 40}, 4, 10, 1}, {{5, 0, 38}, 4, 10, 2}};
    a.view = {0, 0, 1};
    a.lockPoint = {5, 5, 38};
    Check(Choose(a, pair, 2, c).at == At::Locked && Choose(a, pair, 2, c).foe == 1, "aim: two side by side at the reticle: the lock says which");
    const Foe out[] = {{{0, 0, 200}, 4, 10, 1}, {{12, 0, 40}, 4, 10, 2}};
    a.lockPoint = {0, 5, 200};
    g = Choose(a, out, 2, c);
    Check(g.at == At::Reticle && g.foe == 1, "aim: a locked one out of the sword's range gives way to one in it");
    a.lockPoint = {-40, 6, 0};
    a.view = {-1, 0, 0};
    g = Choose(a, foes, 4, c);
    Check(g.at == At::Locked && g.foe == -1 && g.reaches && Near(g.away, std::sqrt(1600.0f) - kLockRadius, 0.1f), "aim: a locked one that is not listed: its point will do");
    Check(!Pulls(c, g, false, 1), "aim: ... for a push, not for the magnet: nobody is known to hit");
    a = Stand();
    a.locked = true;
    a.lockPoint = {300, 6, 0};
    a.view = {1, 0, 0};
    g = Choose(a, nullptr, 0, c);
    Check(g.at == At::Locked && !g.reaches && Near(g.way, {1, 0, 0}), "aim: a locked one out of reach gives the way, and no more");

    // Up and down.
    a = Stand();
    a.view = Toward(a, {0, 35, 60});
    g = Choose(a, &foes[2], 1, c);
    Check(g.foe == 0 && g.way.y > 0.3f, "aim: one that hovers in the magnet's range: up to it, off the ground");
    c.magnet = false;
    g = Choose(a, &foes[2], 1, c);
    Check(g.way.y == 0, "aim: ... without the magnet level");
    c.magnet = true;
    a.air = true;
    g = Choose(a, &foes[2], 1, c);
    Check(g.way.y > 0.3f && Near(g.away, g.gap), "aim: from the air at it, up as well");
    a.air = false;
    const Foe step1{{0, 4, 40}, 4, 10, 1};
    a.view = {0, 0, 1};
    Check(Choose(a, &step1, 1, c).way.y == 0, "aim: one that stands a little higher: level all the same");
    Check(Pulls(c, Choose(a, &step1, 1, c), false, 0), "magnet: 36 m on the ground, a light swing: yes");
    const Foe at60{{0, 0, 64}, 4, 10, 1};
    g = Choose(a, &at60, 1, c);
    Check(!Pulls(c, g, false, 0) && Pulls(c, g, false, 1) && Pulls(c, g, true, 0), "magnet: 60 m: a hard swing on the ground, any in the air");
    c.magnet = false;
    Check(!Pulls(c, g, true, 1), "magnet: off is off");

    a = Stand();
    a.view = {-1, 0, 0};
    g = Choose(a, foes, 4, c);
    Check(g.at == At::Ahead && g.foe == -1 && !g.reaches && Near(g.way, {-1, 0, 0}), "aim: nobody there: straight ahead");
    a.view = {-0.6f, -0.8f, 0};
    Check(Near(Choose(a, foes, 4, c).way, {-1, 0, 0}), "aim: ... level, though the pilot looks down");
}

// The AC against a push: its own velocity stays what it is, the push comes on top.
struct Ran {
    float gone = 0, most = 0, first = 0, lastStep = 0;
    End end = End::None;
    int frames = 0;
    bool falls = true;  // never faster than the frame before
};
Ran Run(const Config& c, float strength, bool air, float own, float hull, float wall = 1e9f, float foeSpeed = 0, float dash = 0) {
    Ran r;
    Aim aim;
    aim.at = hull < 1e8f ? At::Reticle : At::Ahead;
    aim.reaches = hull < 1e8f;
    aim.way = {0, 0, 1};
    aim.room = hull < 1e8f ? hull - c.stopShort : 1e9f;
    Push p;
    double now = 5;
    float z = 0, foe = hull, real = own, before = 1e9f;
    if (!p.Start(c, strength, air, aim, {0, 0, own}, now)) {
        r.end = End::Done;
        return r;
    }
    for (int i = 0; i < 400; ++i) {
        PushIn in;
        in.now = now;
        in.dt = kDt;
        const float self = i >= 3 && dash > 0 ? dash : own;
        in.own = {0, 0, z >= wall ? 0 : self};
        in.real = {0, 0, real};
        in.way = {0, 0, 1};
        in.room = hull < 1e8f ? foe - z - c.stopShort : 1e9f;
        PushOut out;
        r.end = p.Step(in, &out);
        const float add = out.add;
        if (r.end != End::None) break;
        if (i == 0) r.first = add;
        if (add > before + 0.001f) r.falls = false;
        before = add;
        ++r.frames;
        const float z0 = z;
        z = std::fmin(wall, z + (self + add) * kDt);
        foe += foeSpeed * kDt;
        real = (z - z0) / kDt;
        r.gone += add * kDt;
        r.lastStep = add;
        r.most = std::fmax(r.most, add);
        now += kDt;
    }
    r.gone = std::isfinite(r.gone) ? r.gone : -1;
    return r;
}

void TestPush() {
    Config c;
    c.ground = {4, 8}, c.air = {14, 30}, c.groundTime = {0.15f, 0.25f}, c.airTime = {0.25f, 0.4f}, c.most = 160, c.stopShort = 7, c.free = 0.5f;
    const Ran light = Run(c, 0, false, 0, 200), hard = Run(c, 1, false, 0, 200), up = Run(c, 1, true, 0, 200), upLight = Run(c, 0, true, 0, 200);
    Check(Near(light.gone, 4, 0.1f) && Near(hard.gone, 8, 0.1f), "push: on the ground 4 m for a light swing, 8 for a hard one");
    Check(Near(up.gone, 30, 0.3f) && Near(upLight.gone, 14, 0.2f) && upLight.gone > hard.gone, "push: in the air 14 to 30 m, the least more than the ground's most");
    Check(hard.end == End::Done && hard.falls && hard.first > 0.8f * 2 * 8 / 0.25f && hard.lastStep < 0.15f * hard.first, "push: fast first, eased out");
    Check(Near(Run(c, 1, false, 30, 200).gone, 8, 0.1f), "push: on top of the AC's own 30 m/s");
    Check(Near(Run(c, 1, true, 0, 1e9f).gone, 15, 0.2f), "push: with nobody there half of it");
    c.free = 0;
    Check(Run(c, 1, true, 0, 1e9f).frames == 0, "push: ... or none, with `free 0`");

    // Never past the point it stops short of, at any speed of its own that it can brake for.
    bool shy = true, reached = true;
    for (float hull : {8.0f, 10.0f, 14.0f, 20.0f, 30.0f, 36.0f}) {
        const Ran r = Run(c, 1, true, 0, hull);
        shy &= r.gone <= hull - 7 + 0.05f;
        reached &= r.frames == 0 || r.gone > 0.7f * std::fmin(30.0f, hull - 7);
    }
    Check(shy, "push: never nearer than what is kept free");
    Check(reached, "push: ... and up to there");
    Check(Run(c, 1, true, 0, 7.3f).frames == 0 && Run(c, 1, true, 0, 3).frames == 0, "push: at arm's length there is none");
    const Ran run = Run(c, 1, true, 80, 40);
    Check(run.end == End::Close && run.first > 100 && run.lastStep < 25, "push: with its own 80 m/s at an enemy it has braked to that by then");
    Check(Run(c, 1, true, 0, 30, 1e9f, -60).end == End::Close, "push: an enemy coming at it ends it early");

    const Ran wall = Run(c, 1, true, 0, 200, 2);
    Check(wall.end == End::Stuck && wall.frames < 20, "push: a wall ends it within a fifth of a second");
    const Ran dash = Run(c, 1, true, 10, 200, 1e9f, 0, 150);
    Check(dash.gone < 6, "push: the AC's own 150 m/s dash from the third frame on: nothing on top");
    c.most = 60;
    const Ran slow = Run(c, 1, true, 0, 200);
    Check(slow.most <= 60.01f && Near(slow.gone, 30, 0.3f), "push: `most` makes it longer, not shorter");
    c.most = 160;

    // The raise: a swing that gets faster gives as much as one that was fast at once, or nearly.
    Aim aim;
    aim.at = At::Reticle, aim.reaches = true, aim.room = 100, aim.way = {0, 0, 1};
    Push p;
    PushOut o;
    float gone = 0;
    double now = 0;
    p.Start(c, 0, false, aim, {}, now);
    for (int i = 0; i < 100 && p.Runs(); ++i, now += kDt) {
        if (i == 4) p.Raise(c, 1, 100, now);
        if (i == 6) p.Raise(c, 0.2f, 100, now);
        PushIn in;
        in.now = now, in.dt = kDt, in.way = {0, 0, 1}, in.real = {0, 0, o.add};
        p.Step(in, &o);
        gone += o.add * kDt;
    }
    Check(gone > 5.5f && gone <= 8.05f, "push: raised on the way, and a weaker word does not lower it");

    // The wind-up has had its push, and 0.4 s later comes the cut: together what the cut alone would have given.
    {
        Push q;
        Aim to;
        to.at = At::Reticle, to.reaches = true, to.room = 100, to.way = {0, 0, 1};
        double at = 0;
        float all = 0;
        PushOut x;
        q.Start(c, 0, false, to, {}, at);
        Check(!q.More(c, 1, 100, {}, at), "push: no more while it runs");
        auto run = [&] {
            for (int i = 0; i < 100 && q.Runs(); ++i, at += kDt) {
                PushIn y;
                y.now = at, y.dt = kDt, y.way = {0, 0, 1}, y.real = {0, 0, x.add};
                q.Step(y, &x);
                all += x.add * kDt;
            }
        };
        run();
        at += 0.4;
        x = {};
        Check(Near(all, 4, 0.1f) && q.More(c, 1, 100, {}, at) && Near(q.Distance(), 4, 0.1f), "push: a wind-up at 4 m, then the cut: another 4");
        run();
        Check(Near(all, 8, 0.2f) && !q.More(c, 1, 100, {}, at) && !q.More(c, 0.5f, 100, {}, at), "push: ... 8 in all, and no more for the same strength");
        q.Start(c, 0, false, to, {}, at);
        run();
        Check(!q.More(c, 1, 0.3f, {}, at), "push: ... none where there is no room");
        q.Pull(c, 0, false, to, {}, at);
        q.Stop();
        Check(!q.More(c, 1, 100, {}, at), "push: ... and none after a pull: that one goes to the enemy or nowhere");
    }

    // Turned round: the enemy went past.
    p.Start(c, 1, true, aim, {}, 0);
    PushIn in;
    in.now = 0.05, in.dt = kDt, in.way = {0, 0, -1}, in.room = 50;
    Check(p.Step(in, &o) == End::Past && o.add == 0 && Len(o.ask) == 0 && !p.Runs(), "push: never back after an enemy that is behind");
    Check(p.Step(in, &o) == End::Done, "push: over is over");
    // Falling back at 50 m/s: the push takes no more than its own.
    p.Start(c, 1, true, aim, {0, 0, -50}, 0);
    in = {};
    in.now = 0, in.dt = kDt, in.way = {0, 0, 1}, in.room = 100, in.own = {0, 0, -50};
    p.Step(in, &o);
    Check(o.add <= 2 * 30 / 0.4f + 0.01f && p.Base() == 0, "push: going backward it adds its own and no more");
}

// The magnet: an AC with its own velocity, an enemy that may move, and what the game makes of the ask.
struct Pulled {
    End end = End::None;
    float seconds = 0, left = 0, most = 0, first = 0, low = 1e9f, askMost = 0;
    V3 ac;
};
Pulled PullTo(const Config& c, float strength, bool air, V3 own, V3 foe, V3 foeSpeed = {}, float heldFor = 0, float raiseAt = -1, float hz = 90) {
    Pulled r;
    const float dt = 1 / hz;
    AimIn a = Stand();
    a.air = air;
    if (air) a.ac.y = 40, a.eye.y = 49;
    Foe f{foe, 4, 10, 1};
    a.view = Toward(a, foe + V3{0, 5, 0});
    Aim aim = Choose(a, &f, 1, c);
    Push p;
    double now = 3;
    if (aim.foe < 0 || !p.Pull(c, strength, air, aim, own, now)) {
        r.end = End::Close;
        r.left = aim.gap;
        return r;
    }
    V3 real = own;
    for (int i = 0; i < 400; ++i) {
        WayTo(a, f, c, &aim);
        if (raiseAt >= 0 && static_cast<float>(now - 3) >= raiseAt) p.Raise(c, 1, aim.room, now);
        PushIn in;
        in.now = now, in.dt = dt, in.own = own, in.real = real, in.way = aim.way, in.room = aim.room;
        PushOut o;
        r.end = p.Step(in, &o);
        r.left = aim.gap;
        r.low = std::fmin(r.low, aim.gap);
        if (r.end != End::None) break;
        if (i == 0) r.first = o.add;
        r.most = std::fmax(r.most, o.total);
        r.askMost = std::fmax(r.askMost, Len(o.ask));
        const bool held = static_cast<float>(now - 3) < heldFor;
        real = held ? V3{} : own + o.ask;
        a.ac = a.ac + real * dt;
        f.at = f.at + foeSpeed * dt;
        now += dt;
    }
    r.seconds = static_cast<float>(now - 3);
    r.ac = a.ac;
    return r;
}

void TestMagnet() {
    const Config c = ParseConfig("").config;
    const float stop = c.stopShort;
    bool all = true, never = true, capped = true;
    float slow = 0;
    // Everywhere in range, light and hard, standing, flying at it, away from it and across, at 60 and 120 frames.
    for (const bool air : {false, true})
        for (const float s : {0.0f, 0.4f, 1.0f})
            for (const float d : {14.0f, 25.0f, 40.0f, 54.0f, 73.0f, 93.0f})
                for (const V3 own : {V3{}, V3{0, 0, 120}, V3{0, 0, -60}, V3{50, 0, 40}})
                    for (const float hz : {60.0f, 120.0f}) {
                        if (d - 4 > (air ? c.magnetAir : c.magnetGround).At(s)) continue;
                        const Pulled r = PullTo(c, s, air, own, {0, air ? 40.0f : 0.0f, d}, {}, 0, -1, hz);
                        const bool ok = r.end == End::Close && r.left <= stop + kMeet;
                        if (!ok) std::printf("      %s, strength %.1f, %.0f m, own (%.0f, %.0f): %s, %.1f m left after %.2f s\n", air ? "air" : "ground", s, d, own.x, own.z, EndText(r.end), r.left, r.seconds);
                        all &= ok;
                        never &= r.low > stop - 2.5f;
                        capped &= r.askMost <= c.most + 61 && r.most <= std::max(c.most, 121.0f);
                        slow = std::fmax(slow, r.seconds);
                    }
    std::printf("      the magnet: the longest way took %.2f s\n", slow);
    Check(all, "magnet: every swing in range arrives, from any speed of the AC's own");
    Check(never, "magnet: and stops before it, not in it");
    Check(capped && slow < 1.6f, "magnet: never over `most`, and in a second and a half at most");
    const Pulled light = PullTo(c, 0, true, {}, {0, 40, 60}), hard = PullTo(c, 1, true, {}, {0, 40, 60});
    Check(hard.seconds < 0.75f * light.seconds && hard.first > 1.4f * light.first, "magnet: a hard swing is there sooner");
    Check(PullTo(c, 0, false, {}, {0, 0, 50}).seconds > PullTo(c, 0, false, {}, {0, 0, 25}).seconds, "magnet: a longer way takes longer");
    Check(PullTo(c, 0, true, {}, {0, 40, 60}, {}, 0, 0.1f).seconds < light.seconds - 0.05f, "magnet: a swing that gets faster on the way gets there sooner");

    // An enemy that moves.
    Check(PullTo(c, 1, true, {}, {0, 40, 50}, {40, 0, 0}).end == End::Close, "magnet: after one that dashes aside");
    Check(PullTo(c, 1, true, {}, {0, 40, 50}, {0, 0, 60}).end == End::Close, "magnet: after one that backs off at 60 m/s");
    const Pulled lost = PullTo(c, 1, true, {}, {0, 40, 50}, {0, 0, 260});
    Check(lost.end == End::Away && lost.seconds < 1.2f, "magnet: one faster than we are gets away, and that is the end of it");
    Check(PullTo(c, 1, true, {}, {0, 40, 30}, {0, 0, -80}).end == End::Close, "magnet: one that comes is met");

    // The game's own attack holds the AC for a moment (run66, swing 16): it waits for longer than a push does.
    const Pulled held = PullTo(c, 0.5f, true, {}, {0, 40, 40}, {}, 0.25f);
    Check(held.end == End::Close, "magnet: held by the game for a quarter of a second, it still gets there");
    Check(PullTo(c, 0.5f, true, {}, {0, 40, 40}, {}, 9).end == End::Stuck, "magnet: held for good, it stops");
    Check(PullTo(c, 1, false, {}, {0, 0, 10}).end == End::Close, "magnet: one that is in reach already needs no way");

    // Level on the ground: the floor's business is the floor's.
    Push p;
    Aim aim;
    aim.at = At::Reticle, aim.reaches = true, aim.foe = 0, aim.way = {0, 0, 1}, aim.room = 30, aim.gap = 37;
    p.Pull(c, 1, false, aim, {5, -4, 10}, 0);
    PushIn in;
    in.now = 0, in.dt = kDt, in.own = {5, -4, 10}, in.way = {0, 0, 1}, in.room = 30;
    PushOut o;
    p.Step(in, &o);
    Check(o.ask.y == 0 && Near(o.ask.x, -5) && Near(o.ask.z + 10, o.total, 0.01f) && p.Pulling(), "magnet: on the ground it holds up a strafe, and leaves up and down alone");
    p.Pull(c, 1, true, aim, {5, -30, 10}, 0);
    in.own = {5, -30, 10};
    p.Step(in, &o);
    Check(Near(o.ask.y, 30) && Near(o.ask.x, -5), "magnet: in the air it holds up the fall");
    in.own = {500, 0, 0};
    p.Step(in, &o);
    Check(Near(std::fabs(o.ask.x), Push::kAside), "magnet: ... within limits");
}

void TestMeet() {
    Config c;
    c.stopShort = 5.5f;
    Meetings m;
    Check(!m.Any() && !m.Find(0) && !m.Find(3), "meet: nothing is owed");
    m.Owe(3, 0, 0x77, 0.2f, 40, 10, 11);
    Meetings::One* o = m.Find(3);
    Check(o && m.Any() && o->handle == 0x77, "meet: a pulled swing is owed to its enemy");
    Check(!Meetings::Due(*o, 20, true, 10.5, c), "meet: not on the way");
    Check(!Meetings::Due(*o, 7, false, 10.1, c), "meet: there at once: the blade has a moment to do it by itself");
    Check(Meetings::Due(*o, 7, true, 10.1, c), "meet: ... unless it is at rest already");
    Check(Meetings::Due(*o, 7, false, 10.21, c) && !Meetings::Due(*o, 7.6f, false, 10.21, c), "meet: then it lands, within reach");
    m.Level(3, 0.6f);
    m.Level(3, 0.1f);
    Check(o->level == 0.6f, "meet: with the best the swing had, not the last");
    o->given = o->level;
    Check(!Meetings::Due(*o, 7, true, 10.3, c), "meet: once");
    m.Level(3, 0.9f);
    Check(Meetings::Due(*o, 7, true, 10.3, c), "meet: a cut after its wind-up is worth the difference");
    c.meet = false;
    Check(!Meetings::Due(*o, 7, true, 10.3, c), "meet off: only the blade's own sweep");
    const int second = m.Owe(4, 0, 0x88, 0.5f, 30, 10.4, 11);
    Check(second == 1 && m.Find(3) && m.Find(4) && m.Find(4)->given < 0, "meet: the second swing beside the first");
    Check(m.Owe(5, 0, 0x99, 0.5f, 30, 10.6, 11) == 0 && !m.Find(3), "meet: a third takes the oldest one's place");
    m.Clear();
    Check(!m.Any(), "meet: put away: nothing is owed");
}

void TestProof() {
    Proof p;
    V3 at{100, 5, -30};
    uint32_t n = 7;
    auto run = [&](int frames, V3 v, V3 said) {
        for (int i = 0; i < frames; ++i) {
            at = at + v * kDt;
            p.Step(++n, at, said, kDt);
        }
    };
    run(200, {}, {});
    Check(!p.Proven() && p.Seen() == 0, "proof: standing still proves nothing");
    run(200, {30, 0, 10}, {});
    Check(!p.Proven(), "proof: a velocity that stays 0 while the AC moves is not it");
    run(200, {30, 0, 10}, {-30, 0, -10});
    Check(!p.Proven(), "proof: nor one the other way");
    run(200, {30, 0, 10}, {30.0f * kDt, 0, 10.0f * kDt});
    Check(!p.Proven(), "proof: nor metres a frame");
    run(200, {30, 0, 10}, {39, 0, 13});
    Check(!p.Proven(), "proof: nor a third more");
    run(200, {30, 0, 10}, {30, 12, 10});
    Check(!p.Proven(), "proof: nor one that goes up beside it");
    run(29, {30, 0, 10}, {30, 0, 10});
    Check(!p.Proven(), "proof: 29 frames are too few");
    run(20, {30, 0, 10}, {30, 0, 10});
    Check(p.Proven(), "proof: it is the AC's");
    run(20, {30, 0, 10}, {0, 0, 0});
    Check(p.Proven(), "proof: a few odd frames do not take it back");
    run(70, {30, 0, 10}, {0, 0, 0});
    Check(!p.Proven(), "proof: 60 wrong ones do");
    Proof q;
    for (int i = 0; i < 100; ++i) {
        at = at + V3{0, 0, 40 * kDt * 2};
        q.Step(n += 2, at, {0, 0, 40}, kDt);
    }
    Check(!q.Proven() && q.Seen() == 0, "proof: frames that were missed are not counted against it, nor for it");
    // Run66: the place is a frame behind the velocity while the AC speeds up and down; each frame alone agrees half the time.
    Proof lag;
    V3 before;
    int low = 100;
    for (int i = 0; i < 400; ++i) {
        const V3 v{0, 0, 60 + 50 * std::sin(i * 0.12f)};
        at = at + before * kDt;
        before = v;
        lag.Step(++n, at, v, kDt);
        if (i > 80) low = std::min(low, lag.Good());
    }
    std::printf("      proof: a place one frame behind: at least %d of 40 looks agree\n", low);
    Check(lag.Proven() && low >= 30, "proof: a place that is a frame behind is the AC's all the same");
    Proof put;
    for (int i = 0; i < 60; ++i) {
        at = at + V3{0, 0, i % 8 == 7 ? 300.0f : 40 * kDt};
        put.Step(++n, at, {0, 0, 40}, kDt);
    }
    Check(put.Seen() == 0, "proof: an AC that is put elsewhere has not moved there");
}

void TestPad() {
    using padmap::XPad;
    XPad v;
    v.lx = -32000, v.buttons = padmap::kA;
    pad::Apply(&v, 1000);
    Check(v.lx == -32000 && v.buttons == padmap::kA, "pad: nothing asked: the pilot's own");
    pad::Publish(true, pad::StickFor(90, 30, 0), 1000);
    const uint32_t changes = pad::Changes();
    pad::Apply(&v, 1010);
    Check((v.buttons & padmap::kX) && (v.buttons & padmap::kA) && Near(v.lx / 32767.0f, std::sin(1.0472f), 0.001f) && Near(v.ly / 32767.0f, 0.5f, 0.001f),
          "pad: the stick at the enemy, the quick boost down, the rest the pilot's");
    // The game reads the stick from the camera's front, and stickframe turns it after us: both together point at the enemy.
    float x = std::sin(pad::StickFor(200, 30, 50) * 0.0174533f), y = std::cos(pad::StickFor(200, 30, 50) * 0.0174533f);
    stickframe::Turn(&x, &y, 50);
    Check(Near(std::remainder(std::atan2(x, y) * 57.29578f + 30 - 200, 360.0f), 0, 0.01f), "pad: through the stick's own turn it still points there");
    XPad old;
    pad::Apply(&old, 1100);
    Check(padmap::IsNeutral(old), "pad: a writer that stopped lets go within a tenth of a second");
    pad::Publish(false, 0, 1020);
    XPad b;
    pad::Buttons(&b, 1021);
    Check(!b.buttons && pad::Changes() == changes + 1, "pad: let go");
}

// The player with its two modules, and the game's movement step as it was read in the exe.
struct Game {
    bridgetest::FakeSpace space;
    bridge::ImageLayout img = bridgetest::Ac6Layout();
    bridge::Memory mem{&space, img};
    bridge::AddressTable table;
    static constexpr uint64_t kPlayer = 0x20000000, kTable = 0x21000000, kPhysics = 0x22000000, kMove = 0x23000000;
    V3 own, at{10, 0, 20};
    uint32_t step = 100;
    float wall = 1e9f;  // on z

    Game() {
        using namespace bridge;
        table.base = img.base;
        table.knownBuild = true;
        for (int i = 0; i < kAddrCount; ++i) table.at[i] = {AddrState::Ok, Defs()[i].rva, ""};
        space.Add(img.base + 0x3704000, 0x15A5400, true, false, false);
        space.Add(kPlayer, 0x6000, true, true, false);
        space.Add(kTable, 0x1000, true, true, false);
        space.Add(kPhysics, 0x1000, true, true, false);
        space.Add(kMove, 0x2000, true, true, false);
        space.Put<uint64_t>(kPlayer, table.Get(Addr::PlayerInsVtable));
        space.Put<uint64_t>(kPlayer + layout::kChrModules, kTable);
        space.Put<uint64_t>(kTable + layout::kModulePhysics, kPhysics);
        space.Put<uint64_t>(kTable + layout::kModuleMove, kMove);
        space.Put<uint64_t>(kPhysics, table.Get(Addr::PhysicsModuleVtable));
        space.Put<uint64_t>(kPhysics + 8, kPlayer);
        space.Put<uint64_t>(kMove, table.Get(Addr::MoveModuleVtable));
        space.Put<uint64_t>(kMove + 8, kPlayer);
        Tell({});
    }
    template <class T>
    T At(uint64_t a) {
        T v{};
        space.RawRead(static_cast<uintptr_t>(a), &v, sizeof(v));
        return v;
    }
    void Vec(uint64_t a, V3 v) {
        const float f[4] = {v.x, v.y, v.z, 0};
        space.RawWrite(static_cast<uintptr_t>(a), f, sizeof(f));
    }
    V3 Vec(uint64_t a) { return {At<float>(a), At<float>(a + 4), At<float>(a + 8)}; }
    void Tell(V3 real) {
        space.Put(kPhysics + 0x60, at.x), space.Put(kPhysics + 0x64, at.y), space.Put(kPhysics + 0x68, at.z);
        Vec(kMove + 0x1A0, own);
        Vec(kMove + 0x1B0, real);
        space.Put(kMove + 0x248, kDt);
        space.Put(kPhysics + 0x1D0, step);
    }
    // +0x84E4E0, the move, +0x84FCB0 with +0x851050: only what the two channels do.
    void Step() {
        if (At<uint8_t>(kMove + 0x6D1)) Vec(kMove + 0x6B0, Vec(kMove + 0x6C0));
        const V3 added = Vec(kMove + 0x6B0);
        V3 v = own + added;
        if (At<uint8_t>(kMove + 0x454)) {
            const V3 to = Vec(kMove + 0x460) * 1.01f;
            const float d = Dot(to, to);
            const V3 along = d > 0 ? to * (Dot(v, to) / d) : V3{};
            if (d > Dot(along, to)) v = v + (to - along);
            space.Put<uint8_t>(kMove + 0x454, 0);
        }
        const V3 before = at;
        at = at + v * kDt;
        at.z = std::fmin(at.z, wall);
        const V3 real = (at - before) * (1 / kDt);
        own = real - added;
        if (at.z >= wall) own.z = std::fmax(0.0f, own.z);  // what a wall took is the push's first
        if (!At<uint8_t>(kMove + 0x6D1) && At<uint8_t>(kMove + 0x6D0)) Vec(kMove + 0x6B0, {});
        space.Put(kMove + 0x6D0, At<uint8_t>(kMove + 0x6D1));
        space.Put<uint8_t>(kMove + 0x6D1, 0);
        ++step;
        Tell(real);
    }
};

void TestObjects() {
    using namespace bridge;
    Game g;
    const char* why = "";
    Mover m = Mover::Find(g.mem, g.table, Game::kPlayer, &why);
    Check(m.Valid() && m.Owned() && !*why, "objects: found");
    MoveFrame f;
    uint32_t n = 0;
    g.own = {0, 0, 30};
    for (int i = 0; i < 3; ++i) g.Step();
    g.space.Put(Game::kPhysics + 0x248, 0.5f);
    Check(m.Step(&n) && n == 103 && m.Read(&f) && f.step == 103 && Near(f.real, {0, 0, 30}, 0.05f) && Near(f.own, {0, 0, 30}, 0.05f) &&
              Near(f.at, g.at) && f.airTime == 0.5f && f.dt == kDt,
          "objects: a frame");
    Check(f.set == 0, "objects: ... which the game left to its own sum");
    g.space.Put<uint8_t>(Game::kMove + 0x3DD, 1);
    g.space.Put<int32_t>(Game::kMove + 0x3E8, 2);
    Check(m.Read(&f) && f.set == 3, "objects: ... and one in which it sets the velocity itself, and how");
    g.space.Put<uint8_t>(Game::kMove + 0x3DD, 0);
    g.space.Put<int32_t>(Game::kMove + 0x3E8, 0);

    // One ask moves the AC for its frame, and once more unless the next one says none; its own speed stays.
    V3 from = g.at;
    Check(m.Ask(Channel::Add, {0, 0, 90}) == AskNo::None && m.Ask(Channel::Add, {0, 0, 80}) == AskNo::NotTaken, "add: asked; the next waits for the game");
    g.Step();
    Check(Near(g.at.z - from.z, 120 * kDt, 0.01f) && Near(g.own, {0, 0, 30}, 0.05f), "add: on top of the AC's own, for this frame");
    Check(m.Read(&f) && Near(f.own, {0, 0, 30}, 0.05f) && Near(f.real, {0, 0, 120}, 0.05f) && Near(f.added, {0, 0, 90}),
          "add: its own, what it travelled and what was added are told apart");
    Check(m.Rest() && m.Ask(Channel::Add, {0, 0, 50}) == AskNo::NotTaken, "add: and rest; a new push waits for it, and does not take it for the game's");
    from = g.at;
    g.Step();
    g.Step();
    Check(Near(g.at.z - from.z, 2 * 30 * kDt, 0.01f) && Near(g.own, {0, 0, 30}, 0.05f), "add: nothing is left of it");
    m.Ask(Channel::Add, {0, 0, 90});
    from = g.at;
    for (int i = 0; i < 10; ++i) g.Step();
    Check(Near(g.at.z - from.z, (10 * 30 + 2 * 90) * kDt, 0.02f), "add: a writer that dies pushes two frames, and no more");

    // The game stands still: taken back.
    m.Ask(Channel::Add, {0, 0, 90});
    Check(m.Withdraw() && !g.At<uint8_t>(Game::kMove + 0x6D1) && !m.Withdraw(), "add: taken back while the game stands still");
    // The game's own use of it is left alone.
    g.Vec(Game::kMove + 0x6C0, {0, -40, 0});
    g.space.Put<uint8_t>(Game::kMove + 0x6D1, 1);
    Check(m.Ask(Channel::Add, {0, 0, 90}) == AskNo::Others && !m.Withdraw() && !m.Rest() && Near(g.Vec(Game::kMove + 0x6C0), {0, -40, 0}),
          "add: the game's own ask is not written over");
    g.Step();

    // Carried: at least so fast that way; the other ways and a faster AC are left alone; the speed stays.
    Game h;
    h.own = {20, 0, 5};
    Mover c = Mover::Find(h.mem, h.table, Game::kPlayer, &why);
    c.Ask(Channel::Carry, {0, 0, 60});
    h.Step();
    Check(Near(h.own, {20, 0, 60.6f}, 0.1f), "carry: raised to it, the way across untouched");
    c.Ask(Channel::Carry, {0, 0, 40});
    h.Step();
    Check(Near(h.own, {20, 0, 60.6f}, 0.1f) && !h.At<uint8_t>(Game::kMove + 0x454), "carry: a faster AC gets nothing");

    // What is refused.
    Check(m.Ask(Channel::Add, {0, 0, NAN}) == AskNo::Vector && m.Ask(Channel::Add, {0, 400, 0}) == AskNo::Vector && m.Ask(Channel::Add, {}) == AskNo::Vector,
          "refused: no number, too fast, none");
    g.space.Put<uint8_t>(Game::kMove + 0x6D1, 7);
    Check(m.Ask(Channel::Add, {0, 0, 9}) == AskNo::NotAFlag, "refused: a flag that is none");
    g.space.Put<uint8_t>(Game::kMove + 0x6D1, 0);
    g.space.Put<uint64_t>(Game::kMove + 8, 0x999);
    Check(m.Ask(Channel::Add, {0, 0, 9}) == AskNo::Gone && !m.Read(&f), "refused: another's module");
    g.space.Put<uint64_t>(Game::kMove + 8, Game::kPlayer);
    g.space.Put<uint64_t>(Game::kPhysics, g.table.Get(Addr::ChrDataVtable));
    Check(m.Ask(Channel::Add, {0, 0, 9}) == AskNo::Gone && !Mover::Find(g.mem, g.table, Game::kPlayer, &why).Valid() && *why, "refused: another class");
    g.space.Put<uint64_t>(Game::kPhysics, g.table.Get(Addr::PhysicsModuleVtable));
    g.space.Put(Game::kPhysics + 0x82, uint8_t{9});
    Check(!m.Read(&f), "refused: a byte that is no yes or no");
    AddressTable other = g.table;
    other.knownBuild = false;
    const uint32_t on = Available(other, Defs());
    Check(!(on & Bit(Feature::MoveWrite)) && (on & Bit(Feature::MoveRead)), "refused: another build of the game: read, never write");
}

// The whole of it: the proof, a swing, the push into the fake game, an enemy 40 m off.
void TestWhole(bool wall, bool magnet) {
    using namespace bridge;
    Game g;
    const char* why = "";
    Mover m = Mover::Find(g.mem, g.table, Game::kPlayer, &why);
    Config c;
    c.air = {14, 30};
    Proof proof;
    MoveFrame f;
    g.own = {0, 0, 20};
    for (int i = 0; i < 60; ++i) {
        g.Step();
        m.Read(&f);
        proof.Step(f.step, f.at, f.real, f.dt);
    }
    Check(proof.Proven(), "whole: the fake game's velocity is proven");
    const Foe foe{{f.at.x + 3, 0, f.at.z + 40}, 4, 10, 1};
    if (wall) g.wall = f.at.z + 5;
    AimIn a = Stand();
    a.ac = f.at;
    a.air = true;
    a.eye = {f.at.x, 9, f.at.z};
    const Aim aim = Choose(a, &foe, 1, c);
    Push p;
    double now = 0;
    if (magnet) p.Pull(c, 1, true, aim, f.own, now);
    else p.Start(c, 1, true, aim, f.own, now);
    Meetings owed;
    if (magnet) owed.Owe(1, 0, foe.handle, 0.8f, aim.gap, now, now + 2);
    int landed = 0;
    const float z0 = f.at.z;
    float nearest = 1e9f;
    End end = End::None;
    int frames = 0;
    for (; frames < 200 && end == End::None; ++frames, now += kDt) {
        Aim to = aim;
        a.ac = f.at;
        WayTo(a, foe, c, &to);
        PushIn in;
        in.now = now, in.dt = f.dt, in.own = f.own, in.real = f.real, in.way = to.way, in.room = to.room;
        PushOut o;
        end = p.Step(in, &o);
        if (end == End::None && Len(o.ask) > 0.05f) m.Ask(Channel::Add, o.ask);
        g.Step();
        m.Read(&f);
        nearest = std::fmin(nearest, Len(Flat(foe.at - f.at)) - foe.radius);
        a.ac = f.at;
        WayTo(a, foe, c, &to);
        if (Meetings::One* o1 = owed.Find(1); o1 && Meetings::Due(*o1, to.gap, true, now, c)) ++landed, o1->given = o1->level;
    }
    m.Rest();
    g.Step();
    if (wall) {
        Check(end == End::Stuck && frames < (magnet ? 60 : 25) && landed == 0, magnet ? "whole: a wall ends the magnet's way too, and nothing lands" : "whole: a wall ends it");
        return;
    }
    if (magnet) Check(end == End::Close && landed == 1, "whole: the magnet gets there, and the swing lands once");
    Check(nearest >= c.stopShort - (magnet ? 2.5f : 0.8f) && f.at.z - z0 > 20, "whole: it closes on the enemy and stops short of it");
    Check(Near(g.own.z, 20, 0.5f) && Near(Len(g.Vec(Game::kMove + 0x6B0)), 0), "whole: afterward the AC flies on as before");
}

}  // namespace

int main() {
    TestWords();
    TestSwing();
    TestAir();
    TestAim();
    TestPush();
    TestMagnet();
    TestMeet();
    TestProof();
    TestPad();
    TestObjects();
    for (const bool magnet : {false, true})
        for (const bool wall : {false, true}) TestWhole(wall, magnet);
    std::printf("%d failed\n", bridgetest::g_failures);
    return bridgetest::g_failures ? 1 : 0;
}
