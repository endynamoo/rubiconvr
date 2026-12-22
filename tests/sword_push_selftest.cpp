// Offline checks for the sword's push (docs/SWORD-PUSH.md): the words, one push for each swing and its raise, ground and air,
// at whom, the push from frame to frame, the proof before any write, the pad's quick boost, and the game's two modules over a
// fake address space with a fake game that plays the movement step as it was read in the exe (Channel::Add and Carry).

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
    double now = 10;
    auto step = [&](bool on, uint32_t n, float v, double dt = 0.011) {
        now += dt;
        s = -1;
        return t.Step({on, 0, n, v, now}, c, &s);
    };
    Check(step(true, 7, 90) == SwingDo::None && step(true, 7, 90) == SwingDo::None, "swing: one counted before the sword came out is none of ours");
    Check(step(true, 8, 40) == SwingDo::None, "swing: counted, but too slow yet");
    Check(step(true, 8, 85) == SwingDo::Start && Near(s, 0.5f), "swing: fast enough: a push, half strength");
    Check(step(true, 8, 86) == SwingDo::None, "swing: the same speed again is nothing new");
    Check(step(true, 8, 125) == SwingDo::Raise && Near(s, 1), "swing: the same swing gets faster: raised to full");
    Check(step(true, 8, 200) == SwingDo::None, "swing: no more than full");
    Check(step(true, 8, 10) == SwingDo::None && step(true, 8, 120) == SwingDo::None, "swing: over; without a new count no second push");
    Check(step(true, 9, 60) == SwingDo::None && step(true, 9, 100, 0.5) == SwingDo::None && t.TooSoon() == 1, "swing: too soon after the last: none, and none late");
    Check(step(true, 10, 60) == SwingDo::Start && Near(s, 0.1875f), "swing: the next one pushes again");
    Check(step(false, 11, 100) == SwingDo::None && step(true, 11, 100, 1) == SwingDo::None, "swing: the sword away and out again: that swing is old");
    Check(step(true, 12, NAN) == SwingDo::None, "swing: a speed that is no number is none");
    Check(Strength(c, 20) == 0 && Strength(c, 500) == 1, "swing: strength from 0 to 1");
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

void TestAim() {
    Config c;
    c.stopShort = 7, c.reach = 90, c.cone = 35;
    const Foe foes[] = {{{60, 0, 0}, 4, 10, 1}, {{10, 0, 50}, 4, 10, 2}, {{0, 30, 80}, 4, 10, 3}, {{0, 0, -20}, 4, 10, 4}};
    AimIn a = Stand();
    Aim g = Choose(a, foes, 4, c);
    Check(g.at == At::Near && g.foe == 1 && g.reaches, "aim: the nearest in view, not the nearer one behind");
    Check(Near(g.away, std::sqrt(2600.0f) - 4) && Near(g.room, g.away - 7), "aim: from the AC's middle to its hull, less what is kept free");
    Check(g.way.y == 0 && Near(Len(g.way), 1), "aim: level on the ground");
    a.locked = true;
    a.lockPoint = {60, 6, 1};
    g = Choose(a, foes, 4, c);
    Check(g.at == At::Locked && g.foe == 0 && Near(g.way, {1, 0, 0}), "aim: the locked one goes before the view");
    a.lockPoint = {0, 36, 80};
    g = Choose(a, foes, 4, c);
    Check(g.foe == 2 && g.way.y == 0, "aim: a locked one in the air, from the ground: level");
    a.air = true;
    g = Choose(a, foes, 4, c);
    Check(g.way.y > 0.3f && Near(g.away, std::sqrt(6400.0f + 900) - 4), "aim: ... from the air: at it, up as well");
    a.lockPoint = {-40, 6, 0};
    g = Choose(a, foes, 4, c);
    Check(g.at == At::Locked && g.foe == -1 && g.reaches && Near(g.away, std::sqrt(1600.0f + 1) - kLockRadius, 0.05f),
          "aim: a locked one that is not listed: its point will do");
    a = Stand();
    a.locked = true;
    a.lockPoint = {300, 6, 0};
    g = Choose(a, foes, 4, c);
    Check(g.at == At::Locked && !g.reaches && Near(g.way, {1, 0, 0}), "aim: a locked one out of reach gives the way, and no more");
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
    aim.at = hull < 1e8f ? At::Near : At::Ahead;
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
        float add = 0, total = 0;
        r.end = p.Step(in, &add, &total);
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
    aim.at = At::Near, aim.reaches = true, aim.room = 100, aim.way = {0, 0, 1};
    Push p;
    float add = 0, total = 0, gone = 0;
    double now = 0;
    p.Start(c, 0, false, aim, {}, now);
    for (int i = 0; i < 100 && p.Runs(); ++i, now += kDt) {
        if (i == 4) p.Raise(c, 1, 100);
        if (i == 6) p.Raise(c, 0.2f, 100);
        PushIn in;
        in.now = now, in.dt = kDt, in.way = {0, 0, 1}, in.real = {0, 0, add};
        p.Step(in, &add, &total);
        gone += add * kDt;
    }
    Check(gone > 5.5f && gone <= 8.05f, "push: raised on the way, and a weaker word does not lower it");

    // Turned round: the enemy went past.
    p.Start(c, 1, true, aim, {}, 0);
    PushIn in;
    in.now = 0.05, in.dt = kDt, in.way = {0, 0, -1}, in.room = 50;
    Check(p.Step(in, &add, &total) == End::Past && add == 0 && !p.Runs(), "push: never back after an enemy that is behind");
    Check(p.Step(in, &add, &total) == End::Done, "push: over is over");
    // Falling back at 50 m/s: the push takes no more than its own.
    p.Start(c, 1, true, aim, {0, 0, -50}, 0);
    in = {};
    in.now = 0, in.dt = kDt, in.way = {0, 0, 1}, in.room = 100, in.own = {0, 0, -50};
    p.Step(in, &add, &total);
    Check(add <= 2 * 30 / 0.4f + 0.01f && p.Base() == 0, "push: going backward it adds its own and no more");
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
    run(29, {30, 0, 10}, {30, 0, 10});
    Check(!p.Proven(), "proof: 29 frames are too few");
    run(12, {30, 0, 10}, {30, 0, 10});
    Check(p.Proven(), "proof: it is the AC's");
    run(20, {30, 0, 10}, {0, 0, 0});
    Check(p.Proven(), "proof: a few odd frames do not take it back");
    run(60, {30, 0, 10}, {0, 0, 0});
    Check(!p.Proven(), "proof: 60 wrong ones do");
    Proof q;
    for (int i = 0; i < 100; ++i) {
        at = at + V3{0, 0, 40 * kDt * 2};
        q.Step(n += 2, at, {0, 0, 40}, kDt);
    }
    Check(!q.Proven() && q.Seen() == 0, "proof: frames that were missed are not counted against it, nor for it");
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
void TestWhole(bool wall) {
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
    p.Start(c, 1, true, aim, f.own, now);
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
        float add = 0, total = 0;
        end = p.Step(in, &add, &total);
        if (end == End::None && add > 0.05f) m.Ask(Channel::Add, to.way * add);
        g.Step();
        m.Read(&f);
        nearest = std::fmin(nearest, Len(Flat(foe.at - f.at)) - foe.radius);
    }
    m.Rest();
    g.Step();
    if (wall) {
        Check(end == End::Stuck && frames < 25, "whole: a wall ends it");
        return;
    }
    Check(nearest >= c.stopShort - 0.8f && f.at.z - z0 > 20, "whole: it closes on the enemy and stops short of it");
    Check(Near(g.own.z, 20, 0.5f) && Near(Len(g.Vec(Game::kMove + 0x6B0)), 0), "whole: afterward the AC flies on as before");
}

}  // namespace

int main() {
    TestWords();
    TestSwing();
    TestAir();
    TestAim();
    TestPush();
    TestProof();
    TestPad();
    TestObjects();
    TestWhole(false);
    TestWhole(true);
    std::printf("%d failed\n", bridgetest::g_failures);
    return bridgetest::g_failures ? 1 : 0;
}
