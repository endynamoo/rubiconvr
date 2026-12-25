// The energy blade in the hand (src/blade/BladeFlow.h, BladeConfig.h, BladeWeapon.h, BladeInput.h, docs/BLADE.md): one
// switch for one pull whatever happens around it, the blade's line on an AC boosting at 229 m/s, a swing only from the
// player's arm, and the trigger as the game reads it. Run:
//   build\bin\blade_flow_selftest.exe
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <random>
#include <string>
#include <vector>

#include "blade/BladeConfig.h"
#include "blade/BladeFlow.h"
#include "blade/BladeInput.h"
#include "blade/BladeWeapon.h"
#include "bridge/WeaponRows.h"
#include "bridge_fake.h"

using namespace rv::blade;
using bridgetest::Check;
namespace vr = rv::vrik;
namespace br = rv::bridge;
namespace at = rv::bridge::ammo::at;
namespace bi = rv::blade::input;

namespace {

bool Near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }
float Dist(P3 a, P3 b) { return Len(ToV3(a) - ToV3(b)); }

constexpr float kScale = 8.19f;

// A player with a controller, on an AC that boosts and turns. The hand is given in the player's room (x right, y up, z
// ahead of the view's base, metres from the eyes) with the blade's direction there; the AC's arm holds it so, in the
// model's space, whatever the AC does under it: the path the arms' solve takes (body/VrikFrame.h).
struct Play {
    BladeFlow flow;
    Config c;
    Input in;
    double now = 100;
    float hz = 90;
    V3 ac{-512, 40, 1300}, speed;
    float viewYaw = 0.6f, viewTurn = 0;  // radians; and a second (the right stick)
    float acYaw = 2.9f, acTurn = 0;
    V3 hand{-0.25f, -0.35f, 0.45f};
    V3 way{0, 0.5f, 0.866f};
    float trigger = 0;
    bool tracked = true, controls = true, placed = true, own = true;
    V3 nudge;                // added to the tip in the player's frame
    bool kept = false;       // the arm keeps its last answer, as in the frames of run66 whose pose was not written
    V3 armHand, armWay{0, 0, 1};
    int64_t ns = 5'000'000'000;
    float power = 1, drain = 0;  // the energy: left, and taken a second while lit
    bool haveEnergy = true;
    int asked = 0;
    Output out;
    std::vector<Event> events;
    float peakSpeed = 0, peakSwing = 0;

    Play() {
        c.on = true;
        in.mode = Mode::Play;
        in.weaponRead = true;
        in.blade = true;
    }
    int Count(Event e) const {
        int n = 0;
        for (Event x : events) n += x == e ? 1 : 0;
        return n;
    }
    bool On() const { return out.blade.on; }
    void Step(float dt) {
        now += dt;
        ns += static_cast<int64_t>(dt * 1e9);
        ac = ac + speed * dt;
        viewYaw += viewTurn * dt;
        acYaw += acTurn * dt;
        Posed p;
        vr::MapSettings map;
        map.yawRad = vr::WrapPi(viewYaw - acYaw);
        const V3 eyes{0.1f, 8.6f, -0.3f};
        if (!kept) armHand = hand, armWay = way;
        const V3 wrist = eyes + vr::BaseToModel(armHand * kScale, map), ahead = vr::UnitOr(vr::BaseToModel(armWay, map), {0, 0, 1});
        const V3 side = vr::AnyPerpendicular(ahead);
        p.weapon.q = vr::FromAxes(ahead, side, vr::Cross(ahead, side));
        p.weapon.t = wrist + ahead * 0.64f;
        p.pos = ac;
        p.turn = vr::AxisAngle({0, 1, 0}, acYaw);
        p.yawRad = map.yawRad;
        // This frame's solve is always the hand's; only the pose in the picture may be an older one.
        Solved s;
        s.hand = eyes + vr::BaseToModel(hand * kScale, map);
        s.barrel = vr::UnitOr(vr::BaseToModel(way, map), {0, 0, 1});
        s.elbow = s.hand - s.barrel * 3;
        s.muzzle = s.hand + s.barrel * 1.94f;
        s.viewMuzzle = vr::ModelToBase(s.muzzle - eyes, map);
        p.muzzle = s.muzzle;
        p.viewMuzzle = s.viewMuzzle;
        in.line = LineOf(p, c);
        in.fresh = !kept;
        in.tip = HandTip(s, true, p.lean, p.yawRad, p.flipX, c, &in.line.viewTip, &in.line.viewHand);
        in.line.viewTip = in.line.viewTip + nudge;
        in.now = now;
        ++in.frame;
        in.placed = placed;
        in.own = own;
        in.controls = controls;
        in.tracked = tracked;
        in.trigger = trigger;
        in.poseNs = ns;
        in.hand = hand;
        in.handTurn = vr::Arc({0, 0, 1}, way);
        out = flow.Step(in, c, [&](float d, bool on, float* share) {
            ++asked;
            *share = power;
            if (on) power -= drain * d;
            return haveEnergy && power > 0;
        });
        in.recentred = false;
        for (int i = 0; i < out.events; ++i) events.push_back(out.event[i]);
        peakSpeed = std::max(peakSpeed, out.blade.tipSpeed);
        peakSwing = std::max(peakSwing, out.blade.swing);
    }
    void Run(float seconds, const std::function<void(float)>& each = {}) {
        const int n = std::max(1, static_cast<int>(std::lround(seconds * hz)));
        for (int i = 1; i <= n; ++i) {
            if (each) each(static_cast<float>(i) / n);
            Step(1.0f / hz);
        }
    }
    void Pull(float seconds = 0.12f) {
        trigger = 1;
        Run(seconds);
        trigger = 0;
        Run(0.12f);
    }
    void Fresh() {
        events.clear();
        peakSpeed = peakSwing = 0;
    }
    // The hand swings the blade from one side to the other: `deg` in `seconds`, the hand with it, slow at both ends.
    void Sweep(float deg, float seconds, float dir = 1) {
        const float from = way.x != 0 || way.z != 0 ? std::atan2(way.x, way.z) : 0;
        const V3 h = hand;
        Run(seconds, [&](float t) {
            const float a = from + dir * deg * vr::kRad * 0.5f * (1 - std::cos(vr::kPi * t));
            way = {std::sin(a), 0, std::cos(a)};
            hand = h + V3{dir * 0.45f * deg / 120 * 0.5f * (1 - std::cos(vr::kPi * t)), 0, 0};
        });
    }
};

Play Ready(float hz = 90) {
    Play p;
    p.hz = hz;
    p.Run(0.2f);
    return p;
}
Play Lit(float hz = 90) {
    Play p = Ready(hz);
    p.Pull();
    p.Run(0.3f);
    p.Fresh();
    return p;
}

// ---- The words -----------------------------------------------------------------------------------------------------

void Words() {
    const ConfigParse none = ParseConfig("");
    Check(none.config.on && none.errors.empty() && none.config.tuning.length == 9, "words: an empty file is on, with BladeTypes' numbers");
    const ConfigParse p = ParseConfig(
        "# the blade\r\nLength 12\r\ndrain 0.02 # cheap\r\nignite 0\r\nwidth 0.5\r\ndamage 10\r\naxis up\r\nroot 1 -0.5 0.25\r\nalways\r\nsim on\r\n"
        "slash_hold off\r\ntype 22\r\narm left\r\nout_time 0.3\r\nswing_from 50\r\nhum 0.4\r\n");
    const Config& c = p.config;
    Check(p.errors.empty() && c.tuning.length == 12 && c.tuning.drainShare == 0.02f && c.tuning.igniteShare == 0 && c.tuning.width == 0.5f &&
              c.tuning.damage == 10,
          "words: all of Tuning");
    Check(c.axis[0] == 0 && c.axis[1] == 1 && c.root[0] == 1 && c.root[1] == -0.5f && c.root[2] == 0.25f && c.always && c.sim &&
              c.slashHold < 0 && c.type == 22 && c.arm == 0 && c.outTime == 0.3f && c.swingFrom == 50,
          "words: axis, root and the rest");
    Check(p.others == "hum", "words: another part's word is named, not an error");
    const ConfigParse ax = ParseConfig("axis 2 0 2\nroot 0.7");
    Check(Near(ax.config.axis[0], 0.7071f) && Near(ax.config.axis[2], 0.7071f) && ax.config.root[0] == 0.7f && ax.errors.empty(),
          "words: a free axis is made one long; root takes one number too");
    const ConfigParse bad = ParseConfig("length -3\naxis 0 0 0\nroot 99\ntype 300\nslash_hold 0\nsim maybe\narm both\ndrain nan");
    int n = 1;
    for (char ch : bad.errors) n += ch == ';' ? 1 : 0;
    Check(n == 8 && bad.config.tuning.length == 9 && bad.config.axis[0] == 1 && bad.config.tuning.drainShare == 0.06f,
          "words: eight bad lines are eight errors and change nothing");
    const ConfigParse w = ParseConfig("press 0.3\nrelease 0.6");
    Check(w.config.release <= w.config.press - 0.049f && !w.errors.empty(), "words: release stays under press");
    Check(!ParseConfig("length 5\noff").config.on, "words: off");
}

// ---- The switch ------------------------------------------------------------------------------------------------------

void Switching() {
    for (float hz : {45.0f, 72.0f, 90.0f, 120.0f}) {
        Play p = Ready(hz);
        Check(p.out.withhold && !p.On() && p.out.blade.there, "switch: a melee weapon in the hand: its trigger is ours, the blade is out");
        p.trigger = 1;
        p.Step(1 / hz);
        Check(p.On() && p.Count(Event::Lit) == 1, "switch: a pull lights it in the very step it goes down");
        p.Run(0.1f);
        p.trigger = 0;
        p.Run(0.3f);
        Check(p.On() && p.events.size() == 1, "switch: letting that pull go changes nothing");
        p.trigger = 1;
        p.Run(0.1f);
        Check(p.On(), "switch: the second pull, while it is down, leaves it lit (it may become a hold)");
        p.trigger = 0;
        p.Run(0.12f);
        Check(!p.On() && p.out.blade.why == Off::Toggle && p.Count(Event::WentOut) == 1, "switch: let go, it goes out");
        for (int i = 0; i < 10; ++i) p.Pull();
        Check(!p.On() && p.Count(Event::Lit) == 6 && p.Count(Event::WentOut) == 6, "switch: ten more pulls, ten switches");
    }
    {
        Play p = Ready();
        p.trigger = 0.5f;
        p.Run(0.5f);
        Check(p.events.empty(), "switch: half a pull is none");
        // A finger that wobbles across both marks, faster than a hand can mean it.
        for (int i = 0; i < 40; ++i) {
            p.trigger = i % 2 ? 0.9f : 0.2f;
            p.Step(1 / 90.0f);
            if (i % 3) p.Step(1 / 90.0f);
        }
        p.trigger = 0;
        p.Run(0.3f);
        Check(p.Count(Event::Lit) == 1 && p.Count(Event::WentOut) == 0 && p.On(), "switch: a wobbling trigger is one pull");
        p.Fresh();
        for (int i = 0; i < 40; ++i) {
            p.trigger = i % 2 ? 0.6f : 0.3f;
            p.Step(1 / 90.0f);
        }
        p.trigger = 0;
        p.Run(0.3f);
        Check(p.Count(Event::WentOut) == 1 && p.Count(Event::Lit) == 0, "switch: ... and puts it out once");
    }
    {
        Play p = Ready();
        p.in.mode = Mode::Paused;
        p.trigger = 1;
        p.Run(0.3f);
        Check(!p.out.withhold, "switch: a menu has its trigger");
        p.in.mode = Mode::Play;
        p.Run(0.2f);
        p.trigger = 0;
        p.Run(0.3f);
        Check(p.events.empty(), "switch: a trigger held out of a menu, and its release, switch nothing");
        p.Pull();
        Check(p.On(), "switch: ... the next pull does");
        // The menu comes in the middle of a pull that would put it out.
        p.trigger = 1;
        p.Run(0.08f);
        p.in.mode = Mode::Paused;
        p.Run(0.2f);
        p.trigger = 0;
        p.Run(0.1f);
        p.in.mode = Mode::Play;
        p.Run(0.3f);
        Check(p.On() && p.Count(Event::WentOut) == 0, "switch: a pull with a menu in it is nobody's; the blade stays lit over the pause");
    }
    {
        // The game's thread stands for a second (loading, a debugger): no step at all, the trigger let go meanwhile.
        Play p = Lit();
        p.trigger = 1;
        p.Run(0.08f);
        p.trigger = 0;
        p.now += 1;
        p.Run(0.3f);
        Check(p.On() && p.events.empty(), "switch: a pull with a second missing in it is nobody's");
    }
    {
        // The controller falls asleep with the trigger down: its trigger reads 0, its pose is gone a little later.
        Play p = Lit();
        p.trigger = 1;
        p.Run(0.08f);
        p.trigger = 0;
        p.Step(1 / 90.0f);
        p.Step(1 / 90.0f);
        p.tracked = false;
        p.Run(0.6f);
        Check(p.On() && p.events.empty(), "switch: a controller that is lost with its trigger down puts nothing out");
        p.tracked = true;
        p.trigger = 1;
        p.Run(0.3f);
        p.trigger = 0;
        p.Run(0.3f);
        Check(p.On(), "switch: found again with the trigger down: that pull is nobody's either");
        p.tracked = false;
        p.Run(2.0f);
        Check(!p.On() && p.out.blade.why == Off::NotInPlay, "switch: gone for good (1.5 s), the blade goes out");
        p.tracked = true;
        p.Run(0.2f);
        p.Pull();
        Check(p.On(), "switch: ... and a pull lights it again");
        // One bad frame of tracking in the middle of a pull.
        p.trigger = 1;
        p.Run(0.05f);
        p.tracked = false;
        p.Step(1 / 90.0f);
        p.tracked = true;
        p.Run(0.05f);
        p.trigger = 0;
        p.Run(0.2f);
        Check(!p.On(), "switch: one lost frame in a pull costs nothing");
    }
}

void SlashAndHold() {
    Play p = Lit();
    p.trigger = 1;
    p.Run(0.35f);
    Check(p.out.withhold && p.On(), "slash: a pull held 0.35 s is still ours");
    p.Run(0.15f);
    Check(!p.out.withhold && p.On(), "slash: past 0.4 s the game gets it, and the blade stays lit");
    p.Run(1.0f);
    Check(!p.out.withhold, "slash: for as long as it is held (a charged one)");
    p.trigger = 0;
    p.Run(0.3f);
    Check(p.out.withhold && p.On() && p.events.empty(), "slash: let go, it is ours again and nothing was switched");
    p.Pull();
    Check(!p.On(), "slash: a short pull then puts it out");
    p.trigger = 1;
    p.Run(0.6f);
    Check(p.On() && !p.out.withhold, "slash: held from out: it lights at once and the game slashes after");
    p.trigger = 0;
    p.Run(0.2f);
    p.c.slashHold = -1;
    p.trigger = 1;
    p.Run(3.0f);
    Check(p.out.withhold, "slash: `slash_hold off`: never the game's");
}

void WhyItGoesOut() {
    {
        Play p = Ready();
        p.haveEnergy = false;
        p.Pull();
        Check(!p.On() && p.Count(Event::NoPower) == 1 && p.Count(Event::Lit) == 0 && p.out.blade.why == Off::NoEnergy,
              "off: no energy, it does not light, and says so once");
        p.haveEnergy = true;
        p.Run(1);
        Check(!p.On(), "off: energy that comes back lights nothing by itself");
        p.power = 1;
        p.drain = 1 / 16.0f;
        p.Pull();
        const float full = p.power;
        p.Run(10);
        Check(p.On() && Near(full - p.power, 10 / 16.0f, 0.01f) && Near(p.out.blade.energyShare, p.power, 0.01f), "off: it costs by the second, and tells what is left");
        p.Run(7);
        Check(!p.On() && p.out.blade.why == Off::NoEnergy && p.Count(Event::WentOut) == 1, "off: at the end of the energy it goes out, once");
    }
    {
        Play p = Lit();
        p.in.inHand = false;
        p.Step(1 / 90.0f);
        Check(!p.On() && p.out.blade.why == Off::Stowed && !p.out.withhold && p.out.blade.lit > 0.9f, "off: stowed; it goes in on the way, the trigger is the holster's");
        p.trigger = 1;
        p.Run(0.2f);
        p.in.inHand = true;
        p.Run(0.2f);
        p.trigger = 0;
        p.Run(0.2f);
        Check(!p.On() && p.Count(Event::Lit) == 0, "off: drawn with the trigger down: nothing lights");
        p.Pull();
        Check(p.On(), "off: a pull after the draw does");
    }
    {
        Play p = Lit();
        p.in.weaponRead = false;
        p.Run(0.2f);
        Check(p.On(), "off: a weapon that cannot be read for 0.2 s is still there");
        p.Run(0.2f);
        Check(!p.On() && p.out.blade.why == Off::NoBlade && !p.out.blade.there && !p.out.withhold && p.out.blade.lit == 0,
              "off: ... longer, and there is none");
        p.in.weaponRead = true;
        p.in.blade = false;  // a gun in the arm now
        p.Pull();
        Check(!p.On() && !p.out.withhold && p.Count(Event::Lit) == 0, "off: a gun's trigger is the game's");
    }
    {
        Play p = Lit();
        p.in.mode = Mode::Away;
        p.Step(1 / 90.0f);
        Check(!p.On() && p.out.blade.why == Off::NotInPlay && p.out.blade.lit == 0 && !p.out.withhold && p.Count(Event::WentOut) == 1,
              "off: the garage, loading, death: out at once, once");
        const int asked = p.asked;
        p.Run(0.5f);
        Check(p.asked == asked, "off: the energy is only asked in play");
    }
    {
        Play p = Lit();
        const int asked = p.asked;
        p.in.mode = Mode::Paused;
        p.Run(5);
        Check(p.On() && p.asked == asked && p.out.blade.lit == 1, "off: a pause costs nothing and changes nothing");
        p.controls = false;
        p.Run(2);
        Check(!p.On(), "off: the headset off for 1.5 s, or another program: out");
    }
    {
        Play p = Ready();
        p.c.always = true;
        p.Run(0.3f);
        Check(p.On(), "always: lit without a pull");
        p.Pull();
        p.Pull();
        Check(p.On() && p.Count(Event::WentOut) == 0, "always: and it stays");
    }
}

// ---- The line --------------------------------------------------------------------------------------------------------------

void OutAndIn() {
    Play p = Ready();
    p.trigger = 1;
    p.Run(0.06f);
    Check(p.out.blade.lit > 0.35f && p.out.blade.lit < 0.65f, "line: half out after 0.06 s");
    Check(Near(Dist(p.out.blade.root, p.out.blade.tip), 9 * p.out.blade.lit, 0.01f), "line: as long as it is out");
    p.Run(0.08f);
    Check(p.out.blade.lit == 1 && Near(Dist(p.out.blade.root, p.out.blade.tip), 9, 0.01f), "line: 9 m after 0.12 s");
    Check(p.peakSwing == 0 && p.peakSpeed < 1, "line: its growing (75 m/s) is no swing");
    p.trigger = 0;
    p.Run(0.1f);
    p.trigger = 1;
    p.Run(0.05f);
    p.trigger = 0;
    p.Run(0.16f);
    Check(p.out.blade.lit > 0.2f && p.out.blade.lit < 0.8f && !p.On(), "line: going in, half way after 0.1 s");
    p.Run(0.12f);
    Check(p.out.blade.lit == 0, "line: in after 0.2 s");
}

void AtSpeed() {
    for (float hz : {45.0f, 90.0f}) {
        Play p = Lit(hz);
        p.speed = {140, 20, -180};  // 229 m/s
        p.Run(1.0f);
        const Blade& b = p.out.blade;
        const V3 went = ToV3(b.root) - ToV3(b.rootBefore);
        Check(Near(b.dt, 1 / hz, 1e-4f) && Near(Len(went), Len(p.speed) / hz, 0.01f), "speed: boosting at 229 m/s, the quad has the AC's own travel, from the frame before");
        Check(p.peakSpeed < 1.0f && b.swings == 0 && p.peakSwing == 0, "speed: ... and a still hand has no speed and no swing");
        // A missed frame: the quad is two frames wide, without a hole.
        const P3 tip = b.tip;
        p.Step(2 / hz);
        Check(Dist(p.out.blade.tipBefore, tip) < 1e-4f && Near(p.out.blade.dt, 2 / hz, 1e-4f), "speed: a missed frame leaves no hole in what was swept");
        // The AC's place not read once: the line stands, nothing is swept twice.
        const P3 root = p.out.blade.root;
        p.placed = false;
        p.Step(1 / hz);
        Check(p.out.blade.frame == p.in.frame - 1, "speed: a frame without the AC's place: the blade says it is of the one before");
        Check(p.out.blade.dt == 0 && Dist(p.out.blade.root, root) == 0 && Dist(p.out.blade.rootBefore, root) == 0, "speed: a frame without the AC's place sweeps nothing");
        p.placed = true;
        p.Step(1 / hz);
        Check(Dist(p.out.blade.rootBefore, root) == 0 && Near(p.out.blade.dt, 2 / hz, 1e-4f), "speed: ... and the next sweeps for both");
        p.Step(0.3f);
        Check(p.out.blade.dt == 0 && Dist(p.out.blade.root, p.out.blade.rootBefore) == 0, "speed: after 0.3 s without a frame nothing was swept");
        p.ac = p.ac + V3{0, 0, 400};
        p.Step(1 / hz);
        Check(p.out.blade.dt == 0 && Dist(p.out.blade.root, p.out.blade.rootBefore) == 0, "speed: an AC put 400 m away swept nothing");
        p.Step(1 / hz);
        Check(p.out.blade.dt > 0 && p.out.blade.frame == p.in.frame, "speed: ... and it goes on from there, each of its own frame");
        p.placed = false;
        p.in.inHand = false;
        p.Run(0.4f);
        Check(p.out.blade.lit == 0 && p.out.blade.frame == p.in.frame, "speed: a blade that is in says so for its own frame");
    }
}

void NoSwing() {
    Play p = Lit();
    p.viewTurn = 4.0f;  // the stick turns the view 230 degrees a second, the AC follows at its own pace
    p.acTurn = 2.5f;
    p.Run(2.0f);
    Check(p.peakSpeed < 1.5f && p.out.blade.swings == 0, "no swing: turning with the stick, the AC turning under it");
    const float swept = Dist(p.out.blade.tip, p.out.blade.tipBefore);
    Check(swept > 0.3f, "no swing: ... though the tip goes through the world, and the quad has that");
    p.viewTurn = p.acTurn = 0;
    // Walking: the player bobs a little, the hand with it.
    const V3 h = p.hand;
    p.Fresh();
    p.Run(3.0f, [&](float t) { p.hand = h + V3{0.02f * std::sin(40 * t), 0.03f * std::sin(80 * t), 0}; });
    Check(p.out.blade.swings == 0 && p.peakSwing == 0, "no swing: a hand that bobs as one walks");
    // A tremble of the wrist: fast, but it goes nowhere.
    p.hand = h;
    p.Run(0.3f);
    p.Fresh();
    p.Run(1.0f, [&](float t) {
        const float a = 0.12f * std::sin(2 * vr::kPi * 9 * t);
        p.way = {std::sin(a), 0, std::cos(a)};
    });
    Check(p.peakSpeed > 40 && p.out.blade.swings == 0, "no swing: a shaking wrist is fast at the tip, and counts nothing");
}

void Swings() {
    for (float hz : {45.0f, 72.0f, 90.0f, 144.0f}) {
        Play p = Lit(hz);
        p.speed = {140, 20, -180};
        p.viewTurn = 1.5f;
        p.Run(0.5f);
        p.way = {-0.8f, 0, 0.6f};
        p.Run(0.5f);
        const uint32_t before = p.out.blade.swings;
        p.Fresh();
        p.Sweep(120, 0.3f);
        const float most = p.peakSpeed;
        p.Run(0.3f);
        Check(p.out.blade.swings == before + 1 && p.Count(Event::Swung) == 1, "swing: 120 degrees in 0.3 s is one swing, boosting and turning");
        Check(p.peakSwing > 0.85f && most > 100 && most < 260, "swing: ... a full one");
        Check(p.out.blade.swing == 0, "swing: ... and it is over after");
        p.Fresh();
        p.Sweep(60, 0.5f, -1);
        p.Run(0.3f);
        std::printf("      %g Hz: full %.0f m/s; a lazy one %.0f m/s, level %.2f\n", hz, most, p.peakSpeed, p.peakSwing);
        Check(p.Count(Event::Swung) == 1 && p.peakSwing > 0.1f && p.peakSwing < 0.6f, "swing: a lazy one counts, and is a weak one");
        p.Fresh();
        for (int i = 0; i < 6; ++i) p.Sweep(100, 0.25f, i % 2 ? -1.0f : 1.0f);
        p.Run(0.3f);
        Check(p.Count(Event::Swung) == 6, "swing: six cuts to and fro without a rest are six");
        p.Fresh();
        p.Run(1.0f, [&](float t) {  // a figure of eight, five rounds a second: never slow
            const float a = 2 * vr::kPi * 2.5f * t;
            p.way = vr::UnitOr({std::sin(a), std::cos(a), 0.6f}, {0, 0, 1});
        });
        Check(p.Count(Event::Swung) >= 1 && p.Count(Event::Swung) <= 2, "swing: round and round without a stop is one long stroke");
    }
    {
        Play p = Ready();
        p.way = {-0.8f, 0, 0.6f};
        p.Run(0.4f);
        p.Fresh();
        p.Sweep(120, 0.3f);
        Check(p.events.empty() && p.peakSwing == 0, "swing: a blade that is out swings nothing");
        p.Run(0.3f);
        p.way = {-0.8f, 0, 0.6f};
        p.Run(0.5f);
        p.trigger = 1;
        p.Step(1 / 90.0f);
        p.Fresh();
        p.Sweep(120, 0.3f);
        Check(p.Count(Event::Swung) == 1, "swing: lit on the way into a cut, it cuts");
    }
    {
        // The headset's poses come at 72, the game's frames at 90: some frames see the same pose twice.
        Play p = Lit();
        p.way = {-0.8f, 0, 0.6f};
        p.Run(0.5f);
        p.Fresh();
        const V3 h = p.hand;
        double poseAt = p.now;
        const int64_t ns0 = p.ns;
        const double t0 = p.now;
        V3 way = p.way, hand = h;
        for (int i = 0; i < 27; ++i) {
            const double next = p.now + 1 / 90.0;
            bool fresh = false;
            while (poseAt + 1 / 72.0 <= next) poseAt += 1 / 72.0, fresh = true;
            if (fresh) {
                const float t = static_cast<float>(std::clamp((poseAt - t0) / 0.3, 0.0, 1.0)), k = 0.5f * (1 - std::cos(vr::kPi * t));
                const float a = std::atan2(-0.8f, 0.6f) + 120 * vr::kRad * k;
                way = {std::sin(a), 0, std::cos(a)};
                hand = h + V3{0.45f * k, 0, 0};
            }
            p.way = way;
            p.hand = hand;
            // Step sets the pose's time from `ns`: put it where the pose is.
            p.ns = ns0 + static_cast<int64_t>((poseAt - t0) * 1e9) - static_cast<int64_t>(1e9 / 90.0f);
            p.Step(1 / 90.0f);
        }
        std::printf("      poses at 72, frames at 90: %.0f m/s\n", p.peakSpeed);
        Check(p.Count(Event::Swung) == 1 && p.peakSpeed < 240, "swing: a pose seen twice makes no stop and no burst");
    }
}

// The arm keeps its last answer (run66: up to 58 of 110 frames a second): the swing is the hand's all the same.
void KeptArm() {
    float plain = 0;
    for (const int mode : {0, 1, 2, 3}) {  // none; every other frame; twelve in the middle; the whole cut and a little after
        Play p = Lit();
        p.speed = {100, 0, -180};
        p.way = {-0.8f, 0, 0.6f};
        p.Run(0.6f);
        p.Fresh();
        int n = 0;
        const V3 h = p.hand;
        const double from = p.now;
        double counted = 0;
        p.Run(0.3f, [&](float t) {
            ++n;
            p.kept = mode == 1 ? n % 2 == 0 : mode == 2 ? n > 8 && n <= 20 : mode == 3;
            const float k = 0.5f * (1 - std::cos(vr::kPi * t)), a = std::atan2(-0.8f, 0.6f) + 120 * vr::kRad * k;
            p.way = {std::sin(a), 0, std::cos(a)};
            p.hand = h + V3{0.45f * k, 0, 0};
            if (!counted && p.Count(Event::Swung)) counted = p.now;
        });
        if (!mode) plain = p.peakSpeed;
        const float at = p.peakSpeed;
        const bool one = p.Count(Event::Swung) == 1 && counted > 0 && counted - from < 0.2;
        p.Run(0.03f);
        p.kept = false;
        const P3 stood = p.out.blade.tip;
        p.Step(1 / 90.0f);
        const bool whole = Dist(p.out.blade.tipBefore, stood) < 1e-4f && (mode != 2 && mode != 1 || p.out.blade.dt > 0);
        p.Run(0.5f);
        const char* what[] = {"kept: none, for comparison", "kept: every other frame: one swing, as fast and at its moment",
                              "kept: twelve frames in the cut: one swing, as fast and at its moment",
                              "kept: the whole cut: one swing, as fast and at its moment"};
        Check(one && Near(at, plain, 0.5f), what[mode]);
        Check(p.Count(Event::Swung) == 1 && p.out.blade.swings == 1, "kept: ... and the arm that catches up is no other");
        Check(whole, "kept: ... it goes on from where it stood");
    }
    Play p = Lit();
    p.Run(0.3f);
    p.Fresh();
    const V3 h = p.hand;
    for (int i = 0; i < 6; ++i) {  // about slowly, the arm half a second behind each time
        p.kept = true;
        p.Run(0.5f, [&](float t) { p.hand = h + V3{(i % 2 ? 1 - t : t) * 0.5f, 0, 0}; });
        p.kept = false;
        p.Run(0.1f);
    }
    Check(p.Count(Event::Swung) == 0 && p.peakSwing == 0, "kept: an arm that jumps after a slow hand swings nothing");
    p.in.fresh = true;
    // One that never moves again is not the hand's to wave with, and the hit thread sees no 100 m sweep.
    p.kept = true;
    p.Run(0.5f, [&](float t) { p.hand = h + V3{0, t * 3, 0}; });
    p.kept = false;
    p.Step(1 / 90.0f);
    Check(p.out.blade.dt > 0 && Dist(p.out.blade.tip, p.out.blade.tipBefore) < 60, "kept: what it sweeps as it catches up is an arm's way");
}

// The stab: the hand drives the blade ahead along itself. The hand's way in the player's metres, slow at both ends.
void Thrust(Play* p, float metres, float seconds, float turn = 0) {
    const V3 h = p->hand, w = p->way;
    const float from = std::atan2(w.x, w.z);
    p->Run(seconds, [&](float t) {
        const float k = 0.5f * (1 - std::cos(vr::kPi * t)), a = from + turn * vr::kRad * k;
        if (turn != 0) p->way = {std::sin(a), 0, std::cos(a)};
        p->hand = h + w * (metres * k);
    });
}

void Stabs() {
    auto sword = [](float hz) {
        Play p = Lit(hz);
        p.c.stab = true;
        p.c.swingFrom = 55, p.c.swingSweep = 6, p.c.swingRest = 0.25f;  // the sword's (Sword.h)
        p.way = {0, 0, 1};
        p.hand = {-0.2f, -0.3f, 0.25f};
        p.Run(0.6f);
        p.Fresh();
        return p;
    };
    for (float hz : {45.0f, 72.0f, 90.0f, 144.0f}) {
        Play p = sword(hz);
        p.speed = {140, 20, -180};
        p.viewTurn = 1.5f;
        p.acTurn = -2;
        p.Run(0.3f);
        Check(p.Count(Event::Swung) == 0, "stab: boosting and turning with the blade held out is none");
        Thrust(&p, 0.35f, 0.2f);
        const float level = p.peakSwing;
        Check(p.Count(Event::Swung) == 1 && p.out.blade.stab && p.out.blade.swings == 1, "stab: 35 cm ahead in 0.2 s is one, boosting and turning");
        Check(level > 0.8f && p.out.blade.swingTop > 85 && p.out.blade.swingTop < 160, "stab: ... nearly a full one, and worth as much as a full swing");
        Thrust(&p, -0.35f, 0.25f);
        p.Run(0.3f);
        Check(p.Count(Event::Swung) == 1 && p.out.blade.swing == 0, "stab: ... the way back is nothing, and it is over after");
        std::printf("      %g Hz: level %.2f, worth %.0f m/s\n", hz, level, p.out.blade.swingTop);
        p.Fresh();
        for (int i = 0; i < 4; ++i) Thrust(&p, 0.3f, 0.18f), Thrust(&p, -0.3f, 0.3f);
        Check(p.Count(Event::Swung) == 4 && p.out.blade.stab, "stab: four of them are four");
        p.Fresh();
        Thrust(&p, 0.3f, 0.18f, 35);
        Check(p.Count(Event::Swung) == 1 && p.out.blade.stab, "stab: with the forearm coming round by 35 degrees it is one too");
    }
    {
        Play p = sword(90);
        Thrust(&p, -0.2f, 0.25f);
        Check(p.Count(Event::Swung) == 0, "stab: drawing back for it is none");
        Thrust(&p, 0.45f, 0.2f);
        Check(p.Count(Event::Swung) == 1 && p.peakSwing > 0.95f, "stab: ... and the thrust after it is a full one");
        p.Run(0.5f);
        p.Fresh();
        Thrust(&p, -0.35f, 0.7f);
        Thrust(&p, 0.35f, 0.7f);
        Check(p.Count(Event::Swung) == 0 && p.peakSwing == 0, "stab: reaching out slowly is none");
        Thrust(&p, -0.3f, 0.5f);
        Thrust(&p, 0.1f, 0.06f);
        Check(p.Count(Event::Swung) == 0, "stab: a twitch of 10 cm is none");
    }
    {
        Play p = sword(90);
        p.c.swingSweep = 3;  // the blade's own (BladeConfig.h): the tip alone would do for a cut
        Thrust(&p, 0.8f, 0.15f);  // 8.4 m/s
        Check(p.peakSpeed > 60 && p.Count(Event::Swung) == 1 && p.out.blade.stab, "stab: the hardest thrust there is stays a stab");
    }
    {
        Play p = sword(90);
        p.way = {0, 1, 0};  // the blade upright, and the hand punches ahead
        p.Run(0.3f);
        p.Fresh();
        const V3 h = p.hand;
        p.Run(0.2f, [&](float t) { p.hand = h + V3{0, 0, 0.35f * 0.5f * (1 - std::cos(vr::kPi * t))}; });
        Check(p.Count(Event::Swung) == 0, "stab: a punch across the blade is none");
        p.way = {0, 0.7071f, 0.7071f};  // ... nor with it half upright: as much aside as ahead
        p.hand = h;
        p.Run(0.5f);
        p.Fresh();
        p.Run(0.2f, [&](float t) { p.hand = h + V3{0, 0, 0.45f * 0.5f * (1 - std::cos(vr::kPi * t))}; });
        Check(p.Count(Event::Swung) == 0, "stab: ... nor one with the blade half upright");
    }
    {
        Play p = sword(90);
        p.way = {-0.8f, 0, 0.6f};
        p.Run(0.4f);
        p.Fresh();
        p.Sweep(120, 0.3f);
        Check(p.Count(Event::Swung) == 1 && !p.out.blade.stab, "stab: a cut stays a cut");
        // An overhead chop with the arm going out: ahead at its end, and a cut all the same.
        p.way = {0, 0.94f, -0.34f};
        p.hand = {-0.2f, 0.25f, 0.1f};
        p.Run(0.6f);
        p.Fresh();
        p.Run(0.28f, [&](float t) {
            const float k = 0.5f * (1 - std::cos(vr::kPi * t)), a = (110 - 125 * k) * vr::kRad;
            p.way = {0, std::sin(a), std::cos(a)};
            p.hand = {-0.2f, 0.25f - 0.5f * k, 0.1f + 0.45f * k};
        });
        p.Run(0.1f);
        Check(p.Count(Event::Swung) == 1 && !p.out.blade.stab, "stab: neither does a chop with the arm going out become one");
        // Ahead and round at once: as soon as the tip goes across as fast as a cut, it is one.
        for (float turn : {110.0f, 150.0f}) {
            p.way = {0, 0, 1};
            p.hand = {-0.2f, -0.3f, 0.15f};
            p.Run(0.6f);
            p.Fresh();
            const V3 h2 = p.hand;
            p.Run(0.3f, [&](float s) {  // the hand goes where the blade points, all the way round
                const float a = turn * vr::kRad * std::max(0.0f, s - 0.35f) / 0.65f;
                p.way = {std::sin(a), 0, std::cos(a)};
                p.hand = p.hand + p.way * (0.6f / 27);
            });
            Check(h2.z < p.hand.z + 1 && p.Count(Event::Swung) == 1 && !p.out.blade.stab, "stab: a thrust that comes round into a cut, still driving, is a cut");
        }
        // A thrust that turns into a cut: one motion, one swing, and a cut in the end.
        p.way = {0, 0, 1};
        p.hand = {-0.2f, -0.3f, 0.2f};
        p.Run(0.6f);
        p.Fresh();
        Thrust(&p, 0.3f, 0.14f);
        Check(p.out.blade.stab, "stab: a thrust ...");
        p.Sweep(110, 0.25f);
        Check(p.Count(Event::Swung) == 1 && !p.out.blade.stab, "stab: ... that goes on as a cut is one swing, and a cut");
    }
    {
        // The sword's one swing is spent: what comes now is part of it, a stab after its cut or a cut after its stab.
        Play p = sword(90);
        p.c.sword.on = true;
        p.c.swingWait = 0.6f;
        Thrust(&p, 0.35f, 0.2f);
        p.in.last = true;
        Thrust(&p, -0.35f, 0.25f);
        Check(p.out.swinging, "stab: the sword waits after its last one, as after a swing");
        p.peakSwing = 0;
        Thrust(&p, 0.35f, 0.2f);
        Check(p.Count(Event::Swung) == 1 && p.peakSwing > 0.8f && p.out.blade.stab, "stab: ... and a second thrust belongs to it");
        p.Run(0.9f);
        Check(!p.out.swinging, "stab: ... until it has waited enough");
    }
    {
        Play p = sword(90);
        p.c.sword.on = true;
        const V3 h = p.hand;
        bool early = false;
        p.Run(0.2f, [&](float t) {
            p.hand = h + V3{0, 0, 0.35f * 0.5f * (1 - std::cos(vr::kPi * t))};
            early |= p.out.blade.swing > 0 && p.out.blade.swings == 0;
        });
        Check(!early && p.out.blade.swings == 1, "stab: the sword neither cuts nor sounds before it is counted");
        p.c.stab = false;
        p.Run(0.5f);
        Thrust(&p, -0.35f, 0.4f);
        p.Fresh();
        Thrust(&p, 0.35f, 0.2f);
        Check(p.Count(Event::Swung) == 0 && p.peakSwing == 0, "stab: `stab off`: none");
    }
    {
        // The tracking finds the hand 60 cm further ahead: not a thrust.
        Play p = sword(90);
        p.hand.z += 0.6f;
        p.Run(0.5f);
        Check(p.Count(Event::Swung) == 0, "stab: a jump of the tracking is none");
        p.tracked = false;
        p.Run(0.05f);
        p.hand.z -= 0.2f;
        p.tracked = true;
        p.Run(0.4f);
        Check(p.Count(Event::Swung) == 0, "stab: nor is a controller that is lost and found");
    }
    const ConfigParse w = ParseConfig("stab on\nstab_from 12\nstab_full 5\nstab_reach 2\nstab_stray 0.5\nstab_end 20");
    Check(w.errors.empty() && w.others.empty() && w.config.stab && w.config.stabFrom == 12 && w.config.stabFull == 13 && w.config.stabReach == 2 &&
              w.config.stabStray == 0.5f && w.config.stabEnd == 12,
          "stab: its words, in their order");
    std::string text;
    sword::Effective(true, "", false, "", &text);
    Check(ParseConfig(text).config.stab && !ParseConfig("").config.stab, "stab: on for the sword, off for the blade");
}

void HandsTip() {
    Config c;
    c.tuning.length = 8;
    V3 held;
    Solved s;
    s.elbow = {1, 5, 2}, s.hand = {1, 5, 6}, s.barrel = {0, 1, 0}, s.muzzle = {1, 6, 6}, s.viewMuzzle = {10, 20, 30};
    V3 tip;
    Check(HandTip(s, true, {}, 0, false, c, &tip, &held) && Near(Len(tip - V3{10, 19, 38}), 0, 0.01f), "tip: along the forearm, from the hand bone");
    Check(HandTip(s, false, {}, 0, false, c, &tip, &held) && Near(Len(tip - V3{10, 27, 30}), 0, 0.01f), "tip: along the barrel");
    s.hand = s.elbow;
    Check(!HandTip(s, true, {}, 0, false, c, &tip, &held), "tip: no forearm, none");
    s.hand.x = std::numeric_limits<float>::quiet_NaN();
    Check(!HandTip(s, false, {}, 0, false, c, &tip, &held), "tip: no number, none");
}

void TrackingJumps() {
    Play p = Lit();
    // The controller is found again 0.6 m off; the AC's arm follows it over some frames (its joints' speed limit), so it
    // is the hand in the room that tells, not the arm.
    const V3 to = p.hand + V3{0.6f, 0.2f, 0};
    const V3 from = p.hand;
    p.Fresh();
    int step = 0;
    const V3 way0 = p.way;
    p.Run(0.25f, [&](float t) {
        ++step;
        p.hand = step == 1 ? to : from + (to - from) * t;  // the first pose jumps
        p.way = vr::UnitOr(vr::Lerp(way0, V3{1, 0, 0.2f}, t), way0);
    });
    p.Run(0.3f);
    Check(p.Count(Event::Swung) == 0 && p.peakSwing == 0 && p.flow.Jumps() >= 1, "jump: the tracking finds the hand elsewhere: no swing while the arm goes there");
    p.way = {-0.8f, 0, 0.6f};
    p.Run(0.6f);
    p.Fresh();
    p.Sweep(120, 0.3f);
    Check(p.Count(Event::Swung) == 1, "jump: a real swing after it counts");
    p.Run(0.3f);
    // A recentre: the hand is elsewhere in the view, though it did not move in the room.
    p.Fresh();
    const V3 way1 = p.way;
    p.in.recentred = true;
    p.Run(0.2f, [&](float t) { p.way = vr::UnitOr(vr::Lerp(way1, V3{-1, 0, 0.1f}, t), way1); });
    Check(p.Count(Event::Swung) == 0, "jump: a recentre is no swing");
    p.Run(0.5f);
    // The view's base itself jumps (a yaw read badly once): faster than any arm.
    p.Fresh();
    p.nudge = {20, 0, 0};
    p.Step(1 / 90.0f);
    p.nudge = {};
    p.Run(0.1f);
    Check(p.Count(Event::Swung) == 0 && p.peakSpeed == 0, "jump: a tip faster than any arm says nothing");
    p.Run(0.5f);
    // The controller out of sight for four frames in a swing: one swing all the same.
    p.way = {-0.8f, 0, 0.6f};
    p.Run(0.6f);
    p.Fresh();
    int n = 0;
    const V3 h = p.hand;
    p.Run(0.3f, [&](float t) {
        ++n;
        p.tracked = n < 12 || n > 15;
        const float k = 0.5f * (1 - std::cos(vr::kPi * t)), a = std::atan2(-0.8f, 0.6f) + 120 * vr::kRad * k;
        p.way = {std::sin(a), 0, std::cos(a)};
        p.hand = h + V3{0.45f * k, 0, 0};
    });
    Check(p.Count(Event::Swung) == 1 && p.On(), "jump: the controller lost for four frames in a cut: still one cut");
    p.own = false;
    p.Run(0.3f);
    p.Fresh();
    p.Sweep(120, 0.3f, -1);
    Check(p.Count(Event::Swung) == 0, "jump: an arm that is the game's (fading) swings nothing");
}

void OddNumbers() {
    Play p = Lit();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    p.trigger = nan;
    p.Run(0.2f);
    p.trigger = 0;
    Check(p.On(), "odd: a trigger that is no number is up");
    p.way = {nan, 0, 1};
    p.Run(0.1f);
    p.way = {0, 0, 1};
    p.Run(0.5f);
    Check(std::isfinite(p.out.blade.tip.x) && std::isfinite(p.out.blade.swing) && std::isfinite(p.out.blade.tipSpeed), "odd: a line that is no number is not taken");
    // The same frame solved twice.
    const Output one = p.out;
    p.Step(0.00001f);
    Check(p.out.events == 0 && p.out.blade.dt == one.blade.dt && Dist(p.out.blade.tipBefore, one.blade.tipBefore) == 0, "odd: one frame solved twice is one step");

    // Anything at all, for a long time: never two switches without a pull between them, never a number that is none.
    std::mt19937 rnd(20261222);
    auto chance = [&](float share) { return std::uniform_real_distribution<float>(0, 1)(rnd) < share; };
    Play q;
    q.drain = 0.02f;
    bool ok = true;
    int ups = 0, lit = 0;
    bool was = false;
    for (int i = 0; i < 200000; ++i) {
        if (chance(0.03f)) q.trigger = chance(0.5f) ? 0.0f : std::uniform_real_distribution<float>(0, 1)(rnd);
        if (chance(0.01f)) q.tracked = chance(0.8f);
        if (chance(0.01f)) q.placed = chance(0.9f);
        if (chance(0.004f)) q.in.mode = chance(0.7f) ? Mode::Play : chance(0.5f) ? Mode::Paused : Mode::Away;
        if (chance(0.004f)) q.in.blade = chance(0.8f);
        if (chance(0.004f)) q.in.inHand = chance(0.8f);
        if (chance(0.02f)) q.power = 1;
        if (chance(0.05f)) q.way = vr::UnitOr({std::uniform_real_distribution<float>(-1, 1)(rnd), 0.3f, 0.5f}, {0, 0, 1});
        q.Step(chance(0.01f) ? 0.4f : 1 / 90.0f);
        const Blade& b = q.out.blade;
        if (q.trigger < 0.35f) was = true;
        for (int e = 0; e < q.out.events; ++e)
            if (q.out.event[e] == Event::Lit) {
                ++lit;
                ok = ok && was;
                was = false;
            }
        ups += b.on;
        ok = ok && std::isfinite(b.lit) && b.lit >= 0 && b.lit <= 1 && b.swing >= 0 && b.swing <= 1 && std::isfinite(b.tip.x + b.tipBefore.x + b.tipSpeed) &&
             b.dt >= 0 && b.dt <= 0.11f && (!b.on || (b.there && q.in.mode != Mode::Away)) && (!q.out.withhold || (q.in.mode == Mode::Play && b.there));
        q.events.clear();
    }
    std::printf("      200000 random steps: lit %d times, on in %d steps\n", lit, ups);
    Check(ok && lit > 100, "odd: 200000 random steps keep every promise");
}

// ---- Which weapon is one ------------------------------------------------------------------------------------------------------

constexpr uintptr_t kHeap = 0x2A000000000ull;
constexpr uint64_t kPlayer = kHeap + 0x1000, kTable = kHeap + 0x6000, kModule = kHeap + 0x8000, kRows = kHeap + 0x20000;

struct World {
    bridgetest::FakeSpace space;
    br::Memory m;
    br::AddressTable t;
    World() : m(&space, bridgetest::Ac6Layout()) {
        space.Add(kHeap, 0x30000, true, true, false);
        t.knownBuild = true;
        t.base = br::kImageBase;
        t.at[static_cast<int>(br::Addr::WeaponModuleVtable)].state = br::AddrState::Ok;
        t.at[static_cast<int>(br::Addr::WeaponModuleVtable)].rva = br::rva1900::kWeaponModuleVtable;
        space.Put<uint64_t>(kPlayer + at::kModules, kTable);
        space.Put<uint64_t>(kTable + at::kWeaponModule, kModule);
        space.Put<uint64_t>(kModule, br::kImageBase + br::rva1900::kWeaponModuleVtable);
        space.Put<uint64_t>(kModule + at::kModuleOwner, kPlayer);
        for (int s = 0; s < 4; ++s) {
            space.Put<uint64_t>(SlotAt(s), kPlayer);
            space.Put<uint8_t>(SlotAt(s) + at::kSlotIndex, static_cast<uint8_t>(s));
        }
    }
    static uint64_t SlotAt(int s) { return kModule + at::kSlot + static_cast<uint64_t>(s) * at::kSlotSize; }
    void Equip(int s, int id, int row, int type, int size, int rounds, float cooling) {
        const uint64_t u = SlotAt(s) + at::kUnit, r = kRows + static_cast<uint64_t>(row) * 0x1000;
        space.Put<int>(SlotAt(s) + at::kUnitCount, 1);
        space.Put<int>(SlotAt(s) + at::kUnitCurrent, 0);
        space.Put<uint64_t>(u, SlotAt(s) + at::kSlotLink);
        space.Put<int>(u + at::kWeaponId, id);
        space.Put<uint64_t>(u + at::kRow, r);
        space.Put<int>(u + at::kRounds, rounds);
        space.Put<uint8_t>(r + at::kRowType, static_cast<uint8_t>(type));
        space.Put<int>(r + at::kRowMagazine, size);
        space.Put<float>(r + at::kRowCooling, cooling);
        space.Put<float>(r + at::kRowWeight, static_cast<float>(size * 100 + 30));
    }
};

// Which weapons are swords (docs/GAME-SWORD.md): made-up rows, in both hands.
void WhichIsASword() {
    World w;
    WeaponReader reader;
    ArmWeapon arm[kArms];
    std::string text;
    auto words = [&](const char* own) {
        sword::Effective(true, own, false, "", &text);
        return ParseConfig(text).config;
    };
    const Config c = words(""), more = words("kind 2005 swing\nkind 2001 game\n"), mine = ParseConfig("").config;
    int row = 0;
    auto hold = [&](int id0, int type0, int id1, int type1) {
        w.Equip(0, id0, row++ % 6, type0, 1, 1, 282);
        w.Equip(1, id1, row++ % 6, type1, 30, 30, 0);
        reader.Read(w.m, w.t, kPlayer, arm);
    };
    hold(20010000, 0x17, 10020100, 0x11);
    Check(IsBlade(arm[0], 0, c) && !IsBlade(arm[1], 1, c), "class: the pulse blade is a sword, the rifle beside it is not");
    Check(arm[0].weight == 130 && arm[1].weight == 3030, "class: ... and how heavy each is, out of its row");
    hold(10020100, 0x11, 10030000, 0x11);
    Check(!IsBlade(arm[0], 0, c) && !IsBlade(arm[1], 1, c), "class: a gun in each hand: no sword anywhere");
    hold(10050000, 0x16, 20010000, 0x17);
    Check(!IsBlade(arm[0], 0, c) && IsBlade(arm[1], 1, c), "class: the sword in the right hand: that one");
    for (int id : {20000100, 20020000, 20030000, 20040000, 20050000, 20060000, 20080000, 20090000}) {
        hold(id, 0x17, 10020100, 0x11);
        Check(arm[0].melee && !IsBlade(arm[0], 0, c) && IsBlade(arm[0], 0, mine), "class: another melee weapon keeps the game's attack; only our own blade's file takes it");
    }
    hold(20050000, 0x30, 20010100, 0x17);
    Check(arm[0].melee && IsBlade(arm[0], 0, more) && !IsBlade(arm[1], 1, more), "class: `kind 2005 swing` makes it a sword, `kind 2001 game` takes one back");
    hold(30010000, 0x0C, 20010000, 0x1A);
    Check(!arm[0].melee && !arm[1].melee, "class: a shield is no melee weapon");
    w.Equip(0, 40000000, 1, 0x05, 0, -1, 0);
    reader.Read(w.m, w.t, kPlayer, arm);
    Check(!arm[0].melee, "class: something without rounds or heat is no sword for that");
    for (const char* s : {"kind", "kind 2005", "kind 1999 swing", "kind 2010 swing", "kind 2005 maybe", "kind blade swing", "kind 2005.5 swing"}) {
        sword::Effective(true, s, false, "", &text);
        Check(!ParseConfig(text).errors.empty(), s);
    }

    // Which hand.
    ArmWeapon two[kArms], guns[kArms];
    for (ArmWeapon& x : two) x.read = true, x.empty = false, x.id = 20010000, x.type = 0x17, x.melee = true;
    for (ArmWeapon& x : guns) x.read = true, x.empty = false, x.id = 10020100, x.type = 0x11;
    ArmWeapon left[kArms] = {two[0], guns[1]}, right[kArms] = {guns[0], two[1]};
    const bool both[kArms] = {true, true}, onlyRight[kArms] = {false, true};
    const float none[kArms] = {0, 0}, pullR[kArms] = {0, 1}, pullL[kArms] = {1, 0}, pullBoth[kArms] = {1, 1};
    Check(PickArm(guns, both, pullR, 0, false, c).arm == 0 && PickArm(left, both, pullR, 1, false, c).arm == 0 && PickArm(right, both, pullL, 0, false, c).arm == 1,
          "hand: the one with the sword, whatever trigger is pulled");
    Pick p = PickArm(two, both, pullR, 0, false, c);
    Check(p.arm == 1 && p.pulled, "hand: two swords: the one whose trigger is pulled");
    Check(PickArm(two, both, pullR, 0, true, c).arm == 0, "hand: ... but not while the other is out");
    Check(PickArm(two, both, none, 1, false, c).arm == 1 && PickArm(two, both, pullBoth, 1, false, c).arm == 1, "hand: ... and nothing changes without a pull, or with both");
    Check(PickArm(two, onlyRight, none, 0, false, c).arm == 1, "hand: ... the one at the hip is not meant");

    // The pull that picks the hand draws its sword.
    Play q = Ready();
    q.Run(0.3f);
    q.in.arm = 1;
    q.in.pulled = true;
    q.trigger = 1;
    q.Step(1 / 90.0f);
    q.in.pulled = false;
    q.Run(0.1f);
    Check(q.On() && q.out.blade.arm == 1, "hand: the pull that picks it draws it");
    Play r = Ready();
    r.Run(0.3f);
    r.in.arm = 1;
    r.trigger = 1;
    r.Run(0.1f);
    Check(!r.On(), "hand: a trigger that was down before the hand changed does not");
}

// Every weapon of the game's, from made-up tables laid out as the exe reads them.
void TheList() {
    namespace rows = br::rows;
    constexpr uint64_t kParams = kHeap + 0x40000, kFile = kHeap + 0x41000, kInner = kHeap + 0x42000, kData = kHeap + 0x43000, kTexts = kHeap + 0x50000,
                       kLang = kHeap + 0x51000, kTables = kHeap + 0x52000, kNames = kHeap + 0x53000, kPlaces = kHeap + 0x54000;
    bridgetest::FakeSpace space;
    br::Memory m(&space, bridgetest::Ac6Layout());
    br::AddressTable t;
    t.knownBuild = true;
    t.base = br::kImageBase;
    space.Add(static_cast<uintptr_t>(t.base + 0x4E25000), 0x3000, true, true, false);
    space.Add(static_cast<uintptr_t>(kHeap + 0x40000), 0x20000, true, true, false);
    const char* why = "";
    Check(rows::List(m, t, &why).empty() && *why && rows::NameOf(m, t, 5).empty(), "list: nothing there yet: says so");
    space.Put<uint64_t>(t.base + rows::kParams, kParams);
    space.Put<uint32_t>(kParams + 0x80, 1);
    space.Put<uint64_t>(kParams + 0x88, kFile);
    space.Put<uint64_t>(kFile + 0x80, kInner);
    space.Put<uint64_t>(kInner + 0x80, kData);
    const int ids[] = {10020100, 20010000, 20050000}, types[] = {0x11, 0x17, 0x18};
    space.Put<uint32_t>(kData - 0x10, 0x4009);  // the pairs from the next 16 bytes on: 0x4010
    space.Put<uint32_t>(kData - 0x0C, 3);
    space.Put<uint8_t>(kData + 0x2D, 4);
    space.Put<uint8_t>(kData + 0x2E, 2);
    for (int i = 0; i < 3; ++i) {
        const int at1 = 2 - i;  // the rows lie the other way round
        space.Put<int32_t>(kData + 0x4010 + i * 8ull, ids[i]);
        space.Put<int32_t>(kData + 0x4014 + i * 8ull, at1);
        space.Put<uint64_t>(kData + 0x48 + at1 * 24ull, 0x1000 + i * 0x800ull);
        space.Put<uint8_t>(kData + 0x1000 + i * 0x800ull + at::kRowType, static_cast<uint8_t>(types[i]));
        space.Put<int>(kData + 0x1000 + i * 0x800ull + at::kRowMagazine, 7 + i);
    }
    const auto all = rows::List(m, t, &why);
    Check(!*why && all.size() == 3 && all[1].id == 20010000 && all[1].row.type == 0x17 && all[1].row.magazine == 8 && all[2].row.type == 0x18, "list: every row, by its id");
    space.Put<uint64_t>(t.base + rows::kTexts, kTexts);
    space.Put<uint32_t>(kTexts + 0x14, 40);
    space.Put<uint64_t>(kTexts + 8, kLang);
    space.Put<uint64_t>(kLang, kTables);
    space.Put<uint64_t>(kTables + 11 * 8, kNames);
    space.Put<uint32_t>(kNames + 0x0C, 2);
    space.Put<uint64_t>(kNames + 0x18, kPlaces);
    const uint32_t groups[2][3] = {{0, 10020099, 10020100}, {2, 20010000, 20010000}};
    for (int g = 0; g < 2; ++g)
        for (int k = 0; k < 3; ++k) space.Put<uint32_t>(kNames + 0x28 + g * 16ull + k * 4ull, groups[g][k]);
    space.Put<uint64_t>(kPlaces + 8, 0x200);
    space.Put<uint64_t>(kPlaces + 16, 0x300);
    const char16_t rifle[] = u"RIFLE", blade[] = u"P\u00FCLS\u30D6";
    for (size_t i = 0; i < std::size(rifle); ++i) space.Put<uint16_t>(kNames + 0x200 + i * 2, rifle[i]);
    for (size_t i = 0; i < std::size(blade); ++i) space.Put<uint16_t>(kNames + 0x300 + i * 2, blade[i]);
    Check(rows::NameOf(m, t, 10020100) == "RIFLE" && rows::NameOf(m, t, 20010000) == "P\xC3\xBCLS\xE3\x83\x96", "list: its name, in any language");
    Check(rows::NameOf(m, t, 10020099).empty() && rows::NameOf(m, t, 20050000).empty() && rows::NameOf(m, t, 1).empty() && rows::NameOf(m, t, 15000000).empty(), "list: one without a name has none");
    t.knownBuild = false;
    Check(rows::List(m, t, &why).empty() && *why && rows::NameOf(m, t, 20010000).empty(), "list: not on another build");
    t.knownBuild = true;
    space.Put<uint8_t>(kData + 0x2E, 0);
    Check(rows::List(m, t, &why).empty() && *why, "list: not in another layout");
    space.Put<uint8_t>(kData + 0x2E, 2);
    space.Put<int32_t>(kData + 0x4010 + 8, 5);
    Check(rows::List(m, t, &why).empty() && *why, "list: ids out of order are not believed");
}

void WhichWeapon() {
    World w;
    WeaponReader reader;
    ArmWeapon arm[kArms];
    Config c;
    w.Equip(0, 500, 0, 0x17, 0, -1, 0);
    w.Equip(1, 600, 1, 7, 30, 30, 0);
    reader.Read(w.m, w.t, kPlayer, arm);
    Check(arm[0].read && arm[0].melee && IsBlade(arm[0], 0, c), "weapon: type 0x17 is a melee weapon, whatever its number");
    Check(arm[1].read && !arm[1].melee && !IsBlade(arm[1], 1, c), "weapon: a rifle is none");
    c.arm = 1;
    Check(!IsBlade(arm[0], 0, c), "weapon: `arm right` leaves the left alone");
    c.arm = -1;
    c.type = 7;
    Check(IsBlade(arm[1], 1, c), "weapon: `type 7` takes the type the log named");
    c.type = -1;
    c.any = true;
    Check(IsBlade(arm[1], 1, c), "weapon: `any` takes whatever is there");
    c.any = false;
    w.Equip(1, 700, 2, 9, 0, -1, 120);
    reader.Read(w.m, w.t, kPlayer, arm);
    Check(arm[1].read && !arm[1].melee && arm[1].id == 700, "weapon: one that cools is an energy weapon; the row is read again when the weapon changes");
    // The player's own sword, as run64 logged it: it cools, and has one round of one.
    w.Equip(0, 20010000, 3, 0x17, 1, 1, 282);
    w.Equip(1, 10020100, 4, 0x11, 30, 30, 0);
    reader.Read(w.m, w.t, kPlayer, arm);
    Check(arm[0].melee && IsBlade(arm[0], 0, c) && !arm[1].melee, "weapon: run64's sword is a melee weapon by its type, the rifle beside it is not");
    w.space.Put<int>(World::SlotAt(0) + at::kUnitCount, 0);
    reader.Read(w.m, w.t, kPlayer, arm);
    c.any = true;
    Check(arm[0].read && arm[0].empty && !IsBlade(arm[0], 0, c), "weapon: an empty arm holds none, whatever the words");
    w.space.Put<uint64_t>(World::SlotAt(1), 0);
    reader.Read(w.m, w.t, kPlayer, arm);
    Check(!arm[1].read && arm[1].why[0], "weapon: a slot that is not the player's is not read, and says why");
    w.space.Put<uint64_t>(kModule, 0);
    reader.Read(w.m, w.t, kPlayer, arm);
    Check(!arm[0].read && !arm[1].read, "weapon: no module, no weapons");
}

// ---- The trigger as the game reads it ----------------------------------------------------------------------------------------------

void TheGamesTrigger() {
    using rv::padmap::XPad;
    auto read = [](uint8_t left, uint8_t right, uint32_t ms) {
        XPad p;
        p.leftTrigger = left;
        p.rightTrigger = right;
        p.buttons = rv::padmap::kA;
        bi::Apply(&p, ms);
        return p;
    };
    uint32_t ms = 0xFFFFFF00u;  // the clock wraps in here
    XPad p = read(200, 100, ms);
    Check(p.leftTrigger == 200 && p.rightTrigger == 100, "trigger: before anybody writes, the player's own");
    Check(!bi::AskSlash(0, ms), "trigger: a slash is refused while the trigger is not the blade's");
    bi::Publish(0, true, ms);
    bi::Publish(1, false, ms);
    const uint32_t changes = bi::Changes();
    p = read(200, 100, ms + 10);
    Check(p.leftTrigger == 0 && p.rightTrigger == 100 && p.buttons == rv::padmap::kA, "trigger: two hands at once: the blade's is withheld, the gun's fires on");
    Check(bi::Changes() == changes + 1, "trigger: a new packet for the game when it changes");
    read(200, 100, ms + 20);
    Check(bi::Changes() == changes + 1, "trigger: ... and none when it does not");
    p = read(200, 0, ms + 500);
    Check(p.leftTrigger == 200, "trigger: the writer gone for 400 ms: the player's own");
    ms += 500;
    bi::Publish(0, true, ms);
    Check(bi::AskSlash(0, ms) && !bi::AskSlash(0, ms + 5), "trigger: an asked slash is taken once");
    Check(read(0, 0, ms + 5).leftTrigger == 255 && read(0, 90, ms + 5).rightTrigger == 90, "trigger: the game reads a full pull");
    bi::Publish(0, true, ms + 130);
    Check(read(0, 0, ms + 130).leftTrigger == 0 && !bi::AskSlash(0, ms + 130), "trigger: ... let go after 120 ms, and not asked again at once");
    bi::Publish(0, true, ms + 210);
    Check(bi::AskSlash(0, ms + 210), "trigger: the next after 80 ms more");
    bi::Publish(0, false, ms + 220);
    Check(read(0, 0, ms + 230).leftTrigger == 0, "trigger: a slash ends with the blade (a menu)");
    Check(!bi::AskSlash(1, ms + 230) && !bi::AskSlash(2, ms + 230) && !bi::AskSlash(-1, ms + 230), "trigger: no slash for a gun or for no arm");

    // The flow and the pad together: what the game sees of a pull, of a hold.
    Play q = Ready();
    ms += 1000;
    int pulled = 0;
    auto run = [&](float seconds) {
        q.Run(seconds, [&](float) {
            ms += 11;
            bi::Publish(0, q.out.withhold, ms);
            pulled += read(static_cast<uint8_t>(q.trigger * 255), 0, ms).leftTrigger > 0;
        });
    };
    run(0.1f);
    q.trigger = 1;
    run(0.15f);
    q.trigger = 0;
    run(0.3f);
    Check(q.On() && pulled == 0, "trigger: the game sees nothing of a short pull");
    q.trigger = 1;
    run(0.8f);
    q.trigger = 0;
    run(0.2f);
    Check(pulled > 30 && pulled < 40 && q.On(), "trigger: of a hold it sees what is past 0.4 s");
}

}  // namespace

int main() {
    Words();
    Switching();
    SlashAndHold();
    WhyItGoesOut();
    OutAndIn();
    AtSpeed();
    NoSwing();
    Swings();
    KeptArm();
    Stabs();
    HandsTip();
    TrackingJumps();
    OddNumbers();
    WhichWeapon();
    WhichIsASword();
    TheList();
    TheGamesTrigger();
    std::printf("%s (%d failures)\n", bridgetest::g_failures ? "FAILED" : "all passed", bridgetest::g_failures);
    return bridgetest::g_failures ? 1 : 0;
}
