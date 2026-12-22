// Reloads by hand (src/reload/ReloadFlow.h, ReloadConfig.h, ReloadSim.h, ReloadFeel.h's player, src/input/TriggerHold.h,
// docs/RELOAD.md): every way from one stage to the next for both hands, a resting thumb that never makes a magazine, a
// hand that fires meanwhile, an AC at 85 m/s, hands and wells that are lost, long steps, a menu in the middle, and
// random play that must never get stuck. Run:
//   build\bin\reload_flow_selftest.exe
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <random>
#include <string>
#include <vector>

#include "input/TriggerHold.h"
#include "reload/ReloadConfig.h"
#include "reload/ReloadFeel.h"
#include "reload/ReloadFlow.h"
#include "reload/ReloadSim.h"
#include "xr/HandTouch.h"

using namespace rv::reload;
using namespace rv::reload::hands;
namespace vr = rv::vrik;
namespace th = rv::triggerhold;

namespace {
int g_failures = 0, g_checks = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    ++g_checks;
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

constexpr float kStep = 1.0f / 120.0f;
const char* Name(Event e) {
    static const char* n[] = {"None", "Grabbed", "NothingLeft", "OldOut", "MagnetOn", "MagnetOff", "Seated", "Dropped", "DryFire"};
    return n[static_cast<int>(e)];
}

// A player and an AC: hands in cm from the neck (x right, y up, z ahead), fists upright; the AC somewhere in the world,
// turned, maybe moving. Each arm's well is under its own fist, as `sim`'s is.
struct Play {
    ReloadFlow flow;
    Config c;
    Mode mode = Mode::Play;
    V3 hand[2];
    bool rest[2] = {}, trigger[2] = {}, tracked[2] = {true, true}, well[2] = {true, true};
    float tilt[2] = {};  // degrees each fist leans to the side
    Ammo ammo[2];
    V3 ac{-512, 40, 1300}, speed;
    rv::stereo::Quat turn = vr::AxisAngle({0, 1, 0}, 0.7f);
    float scale = 8.19f;
    Output out;
    std::vector<Event> events;
    std::vector<Arm> weapons;
    uint32_t seq = 0;
    float now = 0, jump = 0;     // jump: the most the magazine moved in a step, cm of the player's, in the AC's space
    float reached = 0;           // the most the pull was
    float held = 0;              // most seconds away from Idle without a break
    float busy = 0;
    V3 lastMag;
    bool hadMag = false;
    std::function<void()> each;

    Play() {
        c.on = true;
        hand[0] = Front(0);
        hand[1] = Front(1);
        for (int i = 0; i < 2; ++i) Fill(i, 0, 150);
        Run(0.5f);  // thumbs off long enough to be known as off
    }
    void Fill(int i, int rounds, int reserve) {
        ammo[i] = {};
        ammo[i].ok = true;
        ammo[i].feed = Feed::Magazine;
        ammo[i].weapon = 100 + i;
        ammo[i].magazineSize = 30;
        ammo[i].inMagazine = rounds;
        ammo[i].reserve = reserve;
    }
    static V3 Front(int i) { return {i ? 15.0f : -15.0f, -20, 40}; }
    V3 Hip(int side) const { return {(side ? 1 : -1) * c.hipOut, -HipDown(c), -c.hipBack}; }
    // Where hand i holds its magazine right at the other's well.
    V3 AtWell(int i) const { return hand[1 - i] + V3{0, -8 - c.holdUp, -c.holdAhead}; }
    Place World(V3 cm, float deg) const {
        // z up out of the fist, y ahead, leaning about the way ahead.
        const V3 up = vr::Rot(vr::AxisAngle({0, 0, 1}, deg * vr::kRad), {0, 1, 0});
        Place p;
        p.y = {0, 0, 1};
        p.z = up;
        const Pose3 w = OutOf({ac, turn}, {cm * (scale / 100), TurnOf(p)});
        return At(w.pos, w.turn);
    }
    void Step(float dt = kStep) {
        ac = ac + speed * (std::isfinite(dt) && dt > 0 ? dt : 0);
        if (std::isfinite(dt)) now += dt;
        if (each) each();
        Input in;
        in.mode = mode;
        in.dt = dt;
        in.scale = scale;
        for (int i = 0; i < 2; ++i) {
            in.hand[i].tracked = tracked[i];
            in.hand[i].rest = rest[i];
            in.hand[i].trigger = trigger[i];
            if (tracked[i]) {
                in.hand[i].body = hand[i];
                in.hand[i].world = World(hand[i], tilt[i]);
            }
            in.ammo[i] = ammo[i];
            if (well[i]) in.well[i] = World(hand[i] + V3{0, -8, 0}, 0);
        }
        out = flow.Step(in, c);
        const Flow& f = out.flow;
        if (f.eventSeq != seq) {
            Check1(f.eventSeq == seq + 1);
            seq = f.eventSeq;
            if (f.event != Event::None) {
                events.push_back(f.event);
                weapons.push_back(f.eventWeapon);
                if (f.event == Event::Seated) {
                    Ammo& a = ammo[static_cast<int>(f.eventWeapon)];
                    const int all = a.inMagazine + a.reserve;
                    a.inMagazine = std::min(all, a.magazineSize);
                    a.reserve = all - a.inMagazine;
                }
            }
        }
        reached = std::max(reached, f.pull);
        busy = f.stage == Stage::Idle ? 0 : busy + kStep;
        held = std::max(held, busy);
        if (f.stage != Stage::Idle && f.magazine.ok) {
            const V3 at = Into({ac, turn}, PoseOf(f.magazine)).pos * (100 / scale);
            if (hadMag) jump = std::max(jump, vr::Len(at - lastMag));
            lastMag = at;
            hadMag = true;
        } else {
            hadMag = false;
        }
    }
    bool oneByOne = true;
    void Check1(bool ok) { oneByOne = oneByOne && ok; }
    void Run(float seconds) {
        for (int n = static_cast<int>(seconds / kStep + 0.5f); n > 0; --n) Step();
    }
    void Move(int i, V3 to, float seconds) {
        const V3 from = hand[i];
        const int n = std::max(1, static_cast<int>(seconds / kStep + 0.5f));
        for (int k = 1; k <= n; ++k) {
            hand[i] = vr::Lerp(from, to, SmoothStep(static_cast<float>(k) / n));
            Step();
        }
    }
    int Count(Event e) const {
        int n = 0;
        for (Event x : events) n += x == e;
        return n;
    }
    bool Said(std::initializer_list<Event> list) const { return events == std::vector<Event>(list); }
    std::string Text() const {
        std::string s;
        for (Event e : events) s += std::string(s.empty() ? "" : " ") + Name(e);
        return s;
    }
    void Clear() {
        events.clear();
        weapons.clear();
    }
    // To a hip, thumb down there.
    void Grab(int i, int side) {
        Move(i, Hip(side) + V3{3, 6, 4}, 0.4f);
        rest[i] = true;
        Run(0.1f);
    }
};

bool Has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

void Words() {
    ConfigParse p = ParseConfig("");
    Check(p.config.on && !p.config.sim && !p.config.anywhere && p.errors.empty() && p.config.reach == 20 && !p.config.keepWalk,
          "an empty file: on, at the hips, the game's own magazines, the walk not kept");
    Check(Has(p.notes, "at the hips") && Has(p.notes, "20 cm round 15 cm"), "the notes say what is in force");
    p = ParseConfig("sim\r\nzone any   # to compare\nreach=25\nlock 0.1\narrive off\nhip 22 50 8\nhold 5 -2\nsound 0.4\nhaptics 0.5\nkeep_walk on\narm off\nsim_rounds 12\n");
    Check(p.config.sim && p.config.anywhere && p.config.reach == 25 && p.config.lock == 0.1f && p.config.arrive < 0 && p.config.hipOut == 22 &&
              p.config.hipDown == 50 && p.config.hipBack == 8 && p.config.holdUp == 5 && p.config.holdAhead == -2 &&
              p.config.haptics == 0.5f && p.config.keepWalk && !p.config.arm && p.config.simRounds == 12,
          "every kind of word is taken");
    Check(p.errors.empty() && p.others.empty(), "`sound` is another part's word: no warning");
    p = ParseConfig("reach lots\nzone neck\nmagazine 4\nlock 9\nwithhold maybe\n");
    Check(Has(p.errors, "line 1: reach takes a number from 2 to 100") && Has(p.errors, "line 2: zone") && Has(p.errors, "line 4: lock") &&
              Has(p.errors, "line 5: withhold takes on or off") && p.others == "magazine" && p.config.reach == 20 && p.config.lock == 0.16f,
          "a wrong value keeps the default and names its line; an unknown word is named");
    Check(!ParseConfig("off\n").config.on && !ParseConfig("reload off").config.on, "`off` in the file is off");
    Config c;
    Check(HipDown(c) > 45 && HipDown(c) < 57, "175 cm tall: the hips are about half a metre under the neck");
    c.hipDown = 40;
    Check(HipDown(c) == 40, "`hip` says it instead");
}

void Resting() {
    for (int i = 0; i < 2; ++i) {
        Play p;
        p.rest[0] = p.rest[1] = true;
        p.Run(2);  // the new touches in front of the body are used up
        p.Clear();
        const V3 front = p.hand[i];
        for (int k = 0; k < 40; ++k) p.Move(i, front + V3{(k % 3 - 1) * 14.0f, (k % 5 - 2) * 9.0f, (k % 4 - 2) * 12.0f}, 0.5f);
        Check(p.events.empty() && p.out.flow.stage == Stage::Idle, i ? "right: 20 s of hands in front, thumb down: nothing" : "left: 20 s of hands in front, thumb down: nothing");
        // The same with a sensor that drops out for 150 ms now and then (Genkō saw that in a steady rest).
        p.each = [&] { p.rest[0] = p.rest[1] = std::fmod(p.now, 1.3f) > 0.15f; };
        p.Run(20);
        p.each = nullptr;
        p.rest[0] = p.rest[1] = true;
        Check(p.events.empty(), "and with a thumbrest that reads off for 150 ms now and then: nothing");
    }
    {
        Play p;
        p.Fill(0, 30, 150);
        p.Fill(1, 30, 150);
        p.rest[1] = true;
        p.Run(2);
        p.Move(1, p.Hip(1), 0.4f);
        p.Run(1);
        Check(p.events.empty(), "a resting thumb arrives at the hip with a full weapon: nothing");
        p.ammo[0].inMagazine = 0;
        p.each = [&] { p.hand[1] = p.Hip(1) + V3{std::sin(p.now * 5) * 8, 0, std::cos(p.now * 3) * 6}; };
        p.Run(60);
        p.each = nullptr;
        Check(p.Count(Event::Grabbed) == 0, "the weapon runs empty while the hand hangs there for a minute, thumb down: nothing");
        // On the edge of the zone.
        const V3 edge = p.Hip(1) + V3{p.c.zone + 2, 0, 0};
        p.each = [&] { p.hand[1] = edge + V3{std::sin(p.now * 9) * 3.5f, 0, 0}; };
        p.Run(10);
        p.each = nullptr;
        Check(p.Count(Event::Grabbed) == 0, "swaying across the zone's edge is not arriving again and again");
        p.Move(1, Play::Front(1), 0.4f);
        p.Run(0.5f);
        p.Move(1, p.Hip(1), 0.4f);
        p.Run(0.3f);
        Check(p.Count(Event::Grabbed) == 1 && p.out.flow.hand == Arm::Right && p.out.arrived, "away and back again with the thumb down: that is arriving, and the weapon is empty: taken");
    }
    {
        Play p;
        p.Fill(1, 18, 150);
        p.rest[0] = true;
        p.Run(2);
        p.Move(0, p.Hip(0), 0.4f);
        p.Run(0.5f);
        Check(p.Count(Event::Grabbed) == 0, "a resting thumb arrives with 60 % in the magazine: nothing (`arrive` 0.5)");
        Play q;
        q.Fill(1, 15, 150);
        q.c.arrive = -1;
        q.rest[0] = true;
        q.Run(2);
        q.Move(0, q.Hip(0), 0.4f);
        q.Run(0.5f);
        Check(q.Count(Event::Grabbed) == 0, "`arrive off`: a resting thumb never takes one");
    }
    {
        // What the game starts with: the thumb down before the first look.
        Play p;
        p.flow.Reset();
        p.rest[0] = p.rest[1] = true;
        p.hand[0] = p.Hip(0);
        p.hand[1] = p.Hip(1);
        p.Clear();
        p.Run(5);
        Check(p.events.empty(), "both hands at the hips with thumbs down as play begins: nothing");
    }
}

void Taking() {
    for (int i = 0; i < 2; ++i) {
        for (int side = 0; side < 2; ++side) {
            Play p;
            p.trigger[i] = true;  // this hand fires its own gun all the while
            p.Fill(i, 20, 100);
            p.Grab(i, side);
            Check(p.Said({Event::Grabbed}) && p.out.flow.stage == Stage::InHand && p.out.flow.hand == static_cast<Arm>(i) &&
                      p.weapons[0] == static_cast<Arm>(1 - i) && !p.out.arrived && !p.out.flow.withhold[i],
                  i ? (side ? "right hand, right hip, while it fires: a magazine for the left weapon" : "right hand, left hip: the same")
                    : (side ? "left hand, right hip: a magazine for the right weapon" : "left hand, left hip, while it fires: a magazine for the right weapon"));
            const V3 inHand = Into({p.ac, p.turn}, PoseOf(p.out.flow.magazine)).pos * (100 / p.scale) - p.hand[i];
            Check(Near(inHand.x, 0, 0.05f) && Near(inHand.y, p.c.holdUp, 0.05f) && Near(inHand.z, p.c.holdAhead, 0.05f) && p.out.flow.pull == 0,
                  "it sits over the fist, a little ahead, and nothing pulls");
        }
    }
    {
        Play p;
        p.rest[0] = true;  // 0.3 s before the hip
        p.Move(0, p.Hip(0), 0.3f);
        p.Run(0.1f);
        Check(p.Said({Event::Grabbed}) && !p.out.arrived, "the thumb comes down on the way to the hip: taken as it gets there");
        Play q;
        q.Fill(1, 20, 100);
        q.rest[0] = true;
        q.Run(1.5f);
        q.Move(0, q.Hip(0), 0.3f);
        q.Run(0.3f);
        Check(q.events.empty(), "1.5 s before is a resting thumb (and the weapon has rounds)");
    }
    {
        Play p;
        p.rest[1] = true;
        p.Run(1);
        p.Fill(0, 25, 100);
        p.Move(1, p.Hip(1), 0.3f);
        p.rest[1] = false;
        p.Run(0.2f);
        p.rest[1] = true;
        p.Run(0.2f);
        Check(p.Count(Event::Grabbed) == 1, "a resting thumb lifted for 0.2 s at the hip is a new touch");
    }
    {
        Play p;
        p.hand[0] = p.Hip(0) + V3{0, 10, p.c.hipBack + p.c.front + 5};
        p.Run(0.2f);
        p.rest[0] = true;
        p.Run(1.2f);
        Check(p.events.empty(), "ahead of the body is not at the hip");
        Play q;
        q.c.anywhere = true;
        q.rest[0] = true;
        q.Run(0.2f);
        Check(q.Said({Event::Grabbed}), "`zone any`: the same touch takes it in front");
        Play r;
        r.c.anywhere = true;
        r.rest[0] = r.rest[1] = true;
        r.each = [&] { r.rest[0] = std::fmod(r.now, 1.3f) > 0.15f; };
        r.flow.Reset();
        r.Clear();
        r.Run(5);
        Check(r.events.empty(), "`zone any`: a resting thumb and its sensor's gaps still take nothing");
    }
    {
        Play p;
        p.Fill(1, 30, 100);
        p.Move(0, p.Hip(0), 0.4f);
        p.rest[0] = true;
        Miss seen = Miss::None;
        p.each = [&] { seen = p.out.miss != Miss::None ? p.out.miss : seen; };
        p.Run(0.2f);
        Check(p.events.empty() && seen == Miss::Full, "a full weapon: nothing, and the log can say why");
        const struct {
            Feed feed;
            bool ok;
            Miss why;
            const char* text;
        } none[] = {{Feed::Heat, true, Miss::NoMagazine, "a laser: no magazine"},
                    {Feed::Melee, true, Miss::NoMagazine, "a blade: no magazine"},
                    {Feed::Unknown, true, Miss::NoMagazine, "a weapon not known: no magazine"},
                    {Feed::Magazine, false, Miss::NotRead, "not read: no magazine"}};
        for (const auto& n : none) {
            Play q;
            q.ammo[1].feed = n.feed;
            q.ammo[1].ok = n.ok;
            Miss why = Miss::None;
            q.each = [&] { why = q.out.miss != Miss::None ? q.out.miss : why; };
            q.Grab(0, 0);
            Check(q.events.empty() && why == n.why, n.text);
        }
        Play s;
        s.ammo[1].feed = Feed::Single;
        s.Grab(0, 0);
        Check(s.Said({Event::Grabbed}), "a single-shot weapon is loaded by hand too");
    }
    {
        Play p;
        p.Fill(1, 0, 0);
        p.Grab(0, 0);
        p.Run(3);
        Check(p.Said({Event::NothingLeft}) && p.out.flow.stage == Stage::Idle && p.weapons[0] == Arm::Right, "nothing in reserve: said once, no magazine");
        Play q;
        q.Fill(1, 0, 0);
        q.rest[0] = true;
        q.Run(2);
        q.Move(0, q.Hip(0), 0.4f);
        q.Run(1);
        Check(q.events.empty(), "and a resting thumb that arrives is not told each time");
    }
    {
        Play p;
        p.Fill(0, 20, 100);
        p.Fill(1, 5, 100);
        p.hand[0] = p.Hip(0);
        p.hand[1] = p.Hip(1);
        p.Run(0.3f);
        p.rest[0] = p.rest[1] = true;
        p.Run(0.2f);
        Check(p.Said({Event::Grabbed}) && p.out.flow.hand == Arm::Left, "both thumbs at once: one magazine, for the emptier weapon");
        p.Run(3);
        Check(p.Count(Event::Grabbed) == 1, "and the other hand's touch is used up");
        // The first one in; the other hand still hangs at its hip, thumb down, its weapon empty by now.
        p.ammo[0].inMagazine = 0;
        p.Move(0, p.AtWell(0), 0.5f);
        p.Run(3);
        Check(p.Count(Event::Seated) == 1 && p.Count(Event::Grabbed) == 1, "nor is it given one when the first is in");
    }
    {
        Play p;
        int hints = 0;
        p.each = [&] { hints += p.out.hint[0]; };
        p.Move(0, p.Hip(0), 0.4f);
        p.Run(2);
        Check(hints == 1 && p.events.empty(), "an empty hand comes to the hip and the weapon is empty: one tick, no magazine");
        Play q;
        q.Fill(1, 30, 100);
        int none = 0;
        q.each = [&] { none += q.out.hint[0]; };
        q.Move(0, q.Hip(0), 0.4f);
        q.Run(1);
        Check(none == 0, "no tick with a full weapon");
    }
}

void Reloading() {
    for (int i = 0; i < 2; ++i) {
        Play p;
        p.Grab(i, i);
        p.Move(i, p.AtWell(i), 0.5f);
        p.Run(1);
        Check(p.Said({Event::Grabbed, Event::MagnetOn, Event::Seated}), i ? "right hand: an empty weapon reloaded" : "left hand: an empty weapon reloaded");
        Check(p.ammo[1 - i].inMagazine == 30 && p.out.flow.stage == Stage::Idle && p.out.flow.pull == 0 && !p.out.flow.magazine.ok && p.reached > 0.999f,
              "the hand was drawn all the way, and given back");
        Check(p.jump < 4, "the magazine never jumps: under 4 cm in a 120th of a second");
        if (p.jump >= 4) std::printf("      jump %.2f cm\n", p.jump);
        p.rest[i] = true;
        p.Run(3);
        Check(p.Count(Event::Grabbed) == 1, "the thumb still down after it: no second magazine");
    }
    {
        Play p;
        p.Fill(1, 12, 100);
        p.Grab(0, 0);
        p.Move(0, p.AtWell(0), 0.5f);
        p.Run(1);
        Check(p.Said({Event::Grabbed, Event::MagnetOn, Event::OldOut, Event::Seated}) && p.weapons[2] == Arm::Right,
              "a half-full weapon: the old magazine goes out as the magnet has the new one");
        Check(p.ammo[1].inMagazine == 30 && p.ammo[1].reserve == 82, "nothing lost");
    }
    {
        // From below, slowly, the hand stopped 14 cm short: the magnet does the rest.
        Play p;
        p.Grab(0, 0);
        const V3 at = p.AtWell(0) + V3{0, -14, 0};
        p.Move(0, at, 0.6f);
        const float before = p.now;
        while (p.Count(Event::Seated) == 0 && p.now < before + 3) p.Step();
        Check(p.Count(Event::Seated) == 1 && p.now - before < 0.7f, "a hand that stops 14 cm short: drawn in, in under 0.7 s");
        std::printf("      stopped 14 cm short: seated %.2f s later\n", p.now - before);
    }
    {
        // The well's own direction: from the side and with the fist leaning over.
        Play p;
        p.tilt[0] = 80;
        p.Grab(0, 0);
        p.Move(0, p.AtWell(0) + V3{-10, 0, 0}, 0.5f);
        float worst = 0;
        p.each = [&] {
            if (p.out.flow.stage == Stage::Seating) worst = std::max(worst, vr::AngleBetween(p.out.flow.magazine.z, p.World({}, 0).z) / vr::kRad);
        };
        p.Run(1);
        Check(p.Count(Event::Seated) == 1 && worst < 0.5f, "a fist leaning 80 degrees: the magazine turns onto the well's line and goes in straight");
        Play q;
        q.c.angle = 65;
        q.tilt[0] = 80;
        q.Grab(0, 0);
        q.Move(0, q.AtWell(0), 0.5f);
        q.Run(1);
        Check(q.Count(Event::MagnetOn) == 0, "`angle 65`: not taken when it leans 80");
    }
    {
        Play p;
        p.c.arm = false;
        p.Grab(0, 0);
        p.Move(0, p.AtWell(0) + V3{8, -5, 0}, 0.5f);
        p.Run(1);
        Check(p.Count(Event::Seated) == 1 && p.reached == 0, "`arm off`: the magazine goes in, the AC's hand is never drawn");
    }
    {
        // Where the drawn hand is, the magazine is in it.
        Play p;
        p.Grab(0, 0);
        float worst = 0;
        p.each = [&] {
            const Flow& f = p.out.flow;
            if (f.stage != Stage::Seating || !f.pullTo.ok) return;
            const V3 held = f.pullTo.pos + (f.pullTo.y * p.c.holdAhead + f.pullTo.z * p.c.holdUp) * (p.scale / 100);
            worst = std::max(worst, vr::Len(held - f.magazine.pos) * 100 / p.scale);
        };
        p.Move(0, p.AtWell(0) + V3{9, -9, 5}, 0.5f);
        p.Run(1);
        Check(p.Count(Event::Seated) == 1 && worst < 0.1f, "where the arm is drawn to, the magazine is in the hand");
    }
}

void LettingGo() {
    {
        Play p;
        p.Grab(0, 0);
        p.Move(0, Play::Front(0) + V3{-20, 0, 0}, 0.3f);
        p.rest[0] = false;
        p.Run(0.15f);
        Check(p.out.flow.stage == Stage::InHand, "the thumb reads off for 150 ms: still held");
        p.rest[0] = true;
        p.Run(0.5f);
        Check(p.out.flow.stage == Stage::InHand, "and back on: still the same one");
        p.rest[0] = false;
        p.Run(0.3f);
        const V3 fell = p.out.flow.magazine.pos;
        Check(p.Said({Event::Grabbed, Event::Dropped}) && p.out.flow.stage == Stage::Idle && p.out.flow.magazine.ok, "let go away from the well: dropped, where it was let go");
        p.speed = {10, 0, 0};
        p.Run(0.1f);
        Check(p.out.flow.magazine.ok && vr::Len(p.out.flow.magazine.pos - fell) < 1e-4f, "it stays in the world, not with the AC");
        p.Run(0.5f);
        Check(!p.out.flow.magazine.ok && p.ammo[1].reserve == 150, "then it is gone, and nothing is lost");
        p.rest[0] = false;
        p.Grab(0, 0);
        Check(p.Count(Event::Grabbed) == 2, "and another can be taken at once");
    }
    {
        Play p;
        p.Grab(0, 0);
        p.Move(0, p.AtWell(0) + V3{0, -45, 0}, 0.4f);
        Check(p.out.flow.stage == Stage::InHand, "45 cm from the well: in the hand");
        p.rest[0] = false;  // a flick: let go 45 cm out, the hand on its way at 1.8 m/s
        p.Move(0, p.AtWell(0), 0.25f);
        p.Run(1);
        Check(p.Count(Event::Seated) == 1 && p.Count(Event::Dropped) == 0, "a flick, let go 45 cm before the well: it goes in");
    }
    {
        Play p;
        p.Grab(0, 0);
        p.Move(0, p.AtWell(0) + V3{0, -16, 0}, 0.4f);
        while (p.out.flow.stage == Stage::InHand && p.now < 9) p.Step();
        p.rest[0] = false;
        p.Move(0, Play::Front(0), 0.6f);
        Check(p.Count(Event::Seated) == 1 && p.Count(Event::Dropped) == 0, "let go as the magnet takes it, the hand off again: it goes in by itself");
    }
    {
        Play p;
        p.Fill(1, 10, 100);
        p.c.lock = 0.5f;  // time to change one's mind
        p.Grab(0, 0);
        p.Move(0, p.AtWell(0) + V3{0, -15, 0}, 0.4f);
        p.Run(0.05f);
        Check(p.out.flow.stage == Stage::Magnet, "the magnet has it");
        p.Move(0, p.AtWell(0) + V3{-40, -30, 0}, 0.2f);
        Check(p.Said({Event::Grabbed, Event::MagnetOn, Event::MagnetOff}) && p.out.flow.stage == Stage::InHand, "carried off again with the thumb down: back in the hand, the old magazine still in the gun");
        p.Run(0.5f);
        Check(p.out.flow.pull == 0 && p.jump < 6, "the hand is given back, without a jump");
        p.Move(0, p.AtWell(0), 0.4f);
        p.Run(1);
        Check(p.Count(Event::Seated) == 1 && p.Count(Event::OldOut) == 1, "and brought back: in, the old one out once");
    }
}

void Moving() {
    std::vector<V3> path[2];
    for (int run = 0; run < 2; ++run) {
        Play p;
        if (run) p.speed = {60, -11, 59};  // 85 m/s
        p.each = [&] {
            const Flow& f = p.out.flow;
            if (f.stage != Stage::Idle && f.magazine.ok)
                path[run].push_back(Into({p.ac - p.speed * kStep, p.turn}, PoseOf(f.magazine)).pos * (100 / p.scale));
        };
        p.Grab(0, 0);
        p.Move(0, p.AtWell(0) + V3{6, -8, 3}, 0.5f);
        p.Run(1);
        Check(p.Said({Event::Grabbed, Event::MagnetOn, Event::Seated}), run ? "85 m/s: reloaded" : "standing: reloaded");
    }
    float worst = path[0].size() == path[1].size() ? 0.0f : 1e9f;
    for (size_t k = 0; k < path[0].size() && k < path[1].size(); ++k) worst = std::max(worst, vr::Len(path[0][k] - path[1][k]));
    Check(path[0].size() > 100 && worst < 0.2f, "85 m/s: the magazine's way is the same as standing still, within 2 mm of the player's");
    if (worst >= 0.2f) std::printf("      %zu and %zu places, %.3f cm apart\n", path[0].size(), path[1].size(), worst);
    // The weapon's arm waves about while the magazine goes in.
    Play p;
    p.speed = {60, -11, 59};
    p.Grab(0, 0);
    p.Move(0, p.AtWell(0) + V3{0, -15, 0}, 0.5f);
    const V3 mid = p.hand[1];
    p.each = [&] { p.hand[1] = mid + V3{std::sin(p.now * 12) * 6, std::cos(p.now * 9) * 5, 0}; };
    p.Run(1);
    Check(p.Count(Event::Seated) == 1, "the well itself waving about at 85 m/s: in");
}

void Losing() {
    {
        Play p;
        p.Grab(0, 0);
        p.tracked[0] = false;
        p.Run(1);
        Check(p.out.flow.stage == Stage::InHand && !p.out.flow.magazine.ok, "the hand is not tracked for a second: kept, not drawn");
        p.tracked[0] = true;
        p.Run(0.1f);
        Check(p.out.flow.magazine.ok && p.events.size() == 1, "seen again: still there");
        p.tracked[0] = false;
        p.Run(2.5f);
        Check(p.Said({Event::Grabbed, Event::Dropped}), "lost for over 2 s: dropped");
    }
    {
        Play p;
        p.Grab(0, 0);
        p.Move(0, p.AtWell(0) + V3{0, -15, 0}, 0.5f);
        while (p.out.flow.stage == Stage::InHand && p.now < 9) p.Step();
        p.tracked[0] = false;
        p.rest[0] = false;
        p.Run(1);
        Check(p.Count(Event::Seated) == 1 && p.jump < 4, "the hand lost with the magnet on: it goes in");
    }
    {
        Play p;
        p.Grab(0, 0);
        p.Move(0, p.AtWell(0) + V3{0, -15, 0}, 0.5f);
        while (p.out.flow.stage == Stage::InHand && p.now < 9) p.Step();
        p.well[1] = false;
        p.Run(0.1f);
        p.well[1] = true;
        p.Run(1);
        Check(p.Count(Event::Seated) == 1 && p.Count(Event::MagnetOff) == 0 && p.jump < 4, "the well not read for 0.1 s: it still goes in");
        Play q;
        q.c.lock = 0.6f;
        q.Grab(0, 0);
        q.Move(0, q.AtWell(0) + V3{0, -15, 0}, 0.5f);
        q.well[1] = false;
        q.Run(0.5f);
        Check(q.Count(Event::MagnetOff) == 1 && q.out.flow.stage == Stage::InHand, "the well gone for longer: back in the hand");
        q.Run(1);
        Check(q.out.flow.pull == 0 && q.events.back() == Event::MagnetOff, "and it waits there");
    }
    {
        Play p;
        p.Grab(0, 0);
        p.ammo[1].feed = Feed::Melee;  // the weapon was put away for a blade
        p.ammo[1].weapon = 7;
        p.Run(0.1f);
        Check(p.events.back() == Event::Dropped && p.out.flow.stage == Stage::Idle, "the weapon changes for one without a magazine: dropped");
        Play q;
        q.Grab(0, 0);
        q.ammo[1].ok = false;
        q.Run(0.3f);
        Check(q.out.flow.stage == Stage::InHand, "ammunition unread for 0.3 s: kept");
        q.Run(0.5f);
        Check(q.events.back() == Event::Dropped, "for longer: dropped");
    }
    {
        Play p;
        p.Fill(1, 1, 100);
        p.tracked[0] = p.tracked[1] = false;
        p.hand[0] = p.Hip(0);
        p.rest[0] = true;
        p.Run(1);
        Check(p.events.empty() && p.out.hipCm[0] < 0, "no hands at all: nothing");
    }
}

void LongSteps() {
    Play p;
    p.Grab(0, 0);
    p.Step(2.0f);
    p.Step(0);
    p.Step(-1);
    p.Step(std::numeric_limits<float>::quiet_NaN());
    p.Step(std::numeric_limits<float>::infinity());
    p.Run(0.1f);
    Check(p.out.flow.stage == Stage::InHand && p.out.flow.magazine.ok && std::isfinite(p.out.flow.magazine.pos.x), "steps of 2 s, 0, -1, not a number: still in the hand");
    p.Move(0, p.AtWell(0), 0.4f);
    p.Step(3.0f);
    p.Run(1);
    Check(p.Count(Event::Seated) == 1 && p.ammo[1].inMagazine == 30, "a 3 s step at the well: in, once");
    Play q;
    q.Fill(1, 20, 100);
    q.hand[0] = q.Hip(0);
    q.Run(0.5f);
    q.rest[0] = true;
    q.Step(4.0f);  // what happened meanwhile nobody knows
    q.Run(1);
    Check(q.events.empty(), "a thumb that came down during a 4 s gap is a resting one");
    Play r;
    r.Grab(0, 0);
    r.Move(0, r.AtWell(0) + V3{0, -45, 0}, 0.4f);
    for (int k = 0; k < 40; ++k) {
        r.hand[0] = vr::Lerp(r.hand[0], r.AtWell(0), 0.3f);
        r.Step(k % 7 == 0 ? 0.35f : 0.004f);
    }
    r.Run(0.5f);
    Check(r.Count(Event::Seated) == 1, "stuttering between 4 and 350 ms on the way in: in");
}

void Menu() {
    {
        Play p;
        p.Grab(0, 0);
        p.mode = Mode::Paused;
        p.rest[0] = false;
        p.hand[0] = Play::Front(0);
        p.trigger[1] = true;
        p.Run(5);
        Check(p.events.size() == 1 && p.out.flow.stage == Stage::InHand && !p.out.flow.withhold[1], "a pause: the magazine waits, and the menu gets every trigger");
        p.trigger[1] = false;
        p.rest[0] = true;
        p.mode = Mode::Play;
        p.Run(0.5f);
        Check(p.events.size() == 1 && p.out.flow.stage == Stage::InHand && p.out.flow.withhold[1], "back with the thumb down: still in the hand");
        p.mode = Mode::Paused;
        p.Run(1);
        p.rest[0] = false;
        p.mode = Mode::Play;
        p.Run(0.5f);
        Check(p.Said({Event::Grabbed, Event::Dropped}), "back with the thumb off: dropped");
    }
    {
        Play p;
        p.Grab(0, 0);
        p.Move(0, p.AtWell(0) + V3{0, -15, 0}, 0.5f);
        while (p.out.flow.stage == Stage::InHand && p.now < 9) p.Step();
        p.mode = Mode::Paused;
        p.Run(3);
        Check(p.Count(Event::Seated) == 0, "a pause with the magnet on: it stops");
        p.mode = Mode::Play;
        p.Run(1);
        Check(p.Count(Event::Seated) == 1, "and goes on after it");
    }
    {
        Play p;
        p.Grab(0, 0);
        const uint32_t seq = p.out.flow.eventSeq;
        p.mode = Mode::Away;
        p.Run(1);
        Check(p.out.flow.stage == Stage::Idle && p.out.flow.eventSeq == seq && p.out.flow.event == Event::None && !p.out.flow.withhold[1], "out of play: forgotten, without an event");
        p.mode = Mode::Play;
        p.Run(2);
        Check(p.events.size() == 1, "the next sortie begins with the thumb down at the hip: nothing");
        p.rest[0] = false;
        p.Run(0.4f);
        p.rest[0] = true;
        p.Run(0.2f);
        Check(p.events.size() == 2 && p.out.flow.eventSeq == seq + 1, "a new touch: taken, and the count went on from where it was");
    }
}

void Weapons() {
    for (int i = 0; i < 2; ++i) {
        Play p;
        p.Fill(i, 3, 100);
        p.trigger[i] = true;
        p.Run(0.2f);
        Check(p.events.empty() && !p.out.flow.withhold[i], "rounds in it: the trigger is the game's");
        p.ammo[i].inMagazine = 0;
        p.Run(0.2f);
        Check(p.Said({Event::OldOut}) && p.weapons[0] == static_cast<Arm>(i) && p.out.flow.withhold[i], "it runs empty with the trigger held: the magazine is out, the trigger withheld");
        p.trigger[i] = false;
        p.Run(0.2f);
        for (int k = 0; k < 3; ++k) {
            p.trigger[i] = true;
            p.Run(0.3f);
            p.trigger[i] = false;
            p.Run(0.1f);
        }
        Check(p.Count(Event::DryFire) == 3 && p.weapons.back() == static_cast<Arm>(i), "three pulls: three dry clicks at that arm");
        p.ammo[i].ok = false;
        p.Run(0.2f);
        Check(p.out.flow.withhold[i], "not read for a moment: still withheld");
        p.Run(0.5f);
        Check(!p.out.flow.withhold[i], "for longer: the player's again");
        p.ammo[i].ok = true;
        p.Run(0.1f);
        p.ammo[i].inMagazine = 30;
        p.Run(0.1f);
        Check(!p.out.flow.withhold[i] && p.Count(Event::OldOut) == 1, "full again: free");
    }
    {
        Play p;
        p.c.withhold = false;
        p.trigger[1] = true;
        p.Run(0.1f);
        Check(p.Said({Event::DryFire}) && !p.out.flow.withhold[1], "`withhold off`: the click, and the trigger goes to the game");
        Play q;
        q.Fill(0, 4, 100);
        q.Fill(1, 4, 100);
        q.ammo[1].feed = Feed::Single;
        q.Run(0.1f);
        q.ammo[1].inMagazine = 0;
        q.ammo[0].weapon = 55;
        q.ammo[0].inMagazine = 0;
        q.Run(0.1f);
        Check(q.events.empty(), "a single-shot weapon, and another weapon in that hand: no old magazine flies");
    }
    {
        // The carrying hand's own weapon runs dry meanwhile.
        Play p;
        p.Fill(0, 5, 100);
        p.trigger[0] = true;
        p.Grab(0, 0);
        p.ammo[0].inMagazine = 0;
        p.Run(0.1f);
        Check(p.events.back() == Event::OldOut && p.weapons.back() == Arm::Left && p.out.flow.hand == Arm::Left && p.out.flow.stage == Stage::InHand,
              "the carrying hand's own gun runs empty: its magazine out, the other's still in the hand");
    }
}

void Body() {
    rv::stereo::Pose head;
    head.p = {0.3f, 1.62f, -0.4f};
    BodyFrame b;
    b.Step(head, 0);
    // XR's -Z is ahead. The hands: right hip of a 175 cm player.
    const float neckY = 1.62f - 0.147f, neckZ = -0.4f + 0.105f;
    V3 h = b.In({0.3f + 0.20f, neckY - 0.51f, neckZ + 0.05f});
    Check(Near(h.x, 20, 0.1f) && Near(h.y, -51, 0.1f) && Near(h.z, -5, 0.1f), "a hand at the right hip, in the body's own directions");
    Config c;
    Check(HipDistance(c, h) < 1 && HipDistance(c, {-20, -51, -5}) < 1 && HipDistance(c, {15, -20, 40}) > 45, "at either hip, and in front");
    // Looking down at the hip and to the side.
    auto look = [&](float yaw, float pitch) {
        rv::stereo::Pose p = head;
        p.q = vr::QMul(vr::AxisAngle({0, 1, 0}, -yaw * vr::kRad), vr::AxisAngle({1, 0, 0}, -pitch * vr::kRad));
        const V3 eye = V3{0.3f, neckY, neckZ} + vr::Rot(p.q, {0, 0.147f, -0.105f});
        p.p = {eye.x, eye.y, eye.z};
        return p;
    };
    b.Step(look(0, 80), 0.01f);
    h = b.In({0.5f, neckY - 0.51f, neckZ + 0.05f});
    Check(HipDistance(c, h) < 1.5f, "looking straight down at it: the hip stays");
    for (int k = 0; k < 30; ++k) b.Step(look(30, 40), 1 / 120.0f);
    h = b.In({0.5f, neckY - 0.51f, neckZ + 0.05f});
    Check(HipDistance(c, h) < 4, "a glance to the side: the hip stays");
    for (int k = 0; k < 120 * 15; ++k) b.Step(look(90, 0), 1 / 120.0f);
    // Facing right (+X): the right hip is behind, at +Z.
    h = b.In({0.3f - 0.05f, neckY - 0.51f, neckZ + 0.20f});
    Check(HipDistance(c, h) < 2, "turned round for good: the hips came along");
    b.Step(look(90, 179), 0.01f);
    Check(b.Have(), "a head upside down is no trouble");
}

void Stand() {
    Config c;
    SimWeapon s;
    s.Reset(c, 1);
    s.Step(true, 0.01f, c);
    Check(s.Now().inMagazine == 29, "sim: the first round goes with the pull");
    float t = 0;
    while (s.Now().inMagazine > 0 && t < 10) {
        s.Step(true, 0.01f, c);
        t += 0.01f;
    }
    Check(t > 3.4f && t < 3.9f, "sim: 30 rounds at 8 a second");
    s.Seated();
    Check(s.Now().inMagazine == 30 && s.Now().reserve == 120, "sim: a new magazine from the reserve");
    for (int k = 0; k < 8; ++k) {
        s.Step(true, 0.01f, c);
        s.Step(false, 0.5f, c);
    }
    s.Seated();
    Check(s.Now().inMagazine == 30 && s.Now().reserve == 112, "sim: a half-full one goes back to the reserve");

    KeptWalk w;
    float x = 0, y = 0;
    bool kept = false;
    for (int k = 0; k < 60; ++k) kept = w.Step(true, false, 0.2f, 0.9f, kStep, &x, &y);
    Check(!kept, "walk: nothing kept without a magazine");
    for (int k = 0; k < 30; ++k) kept = w.Step(true, false, 0, 0, kStep, &x, &y);  // the thumb leaves the stick: 0.25 s
    kept = w.Step(true, true, 0, 0, kStep, &x, &y);
    Check(kept && Near(x, 0.2f) && Near(y, 0.9f), "walk: it goes on as it was while the left hand has the magazine");
    Check(!w.Step(true, true, -0.6f, 0, kStep, &x, &y) && !w.Step(true, true, 0, 0, kStep, &x, &y), "walk: the player's stick ends it");
    KeptWalk v;
    for (int k = 0; k < 60; ++k) v.Step(true, false, 0, 0.9f, kStep, &x, &y);
    for (int k = 0; k < 30; ++k) v.Step(true, false, 0, 0, kStep, &x, &y);
    float ran = 0;
    while (v.Step(true, true, 0, 0, kStep, &x, &y) && ran < 10) ran += kStep;
    Check(ran > 3.5f && ran < 4.5f, "walk: 4 s at most");
    KeptWalk u;
    for (int k = 0; k < 60; ++k) u.Step(true, false, 0, 0.9f, kStep, &x, &y);
    for (int k = 0; k < 120; ++k) u.Step(true, false, 0, 0, kStep, &x, &y);
    Check(!u.Step(true, true, 0, 0, kStep, &x, &y), "walk: standing for a second first is standing");
}

void Hooks() {
    rv::padmap::XPad pad;
    pad.leftTrigger = 200;
    pad.rightTrigger = 90;
    rv::padmap::XPad p = pad;
    th::Apply(&p, 1000);
    Check(p == pad, "hooks: nothing published, nothing changed");
    th::Publish(true, false, 1000);
    th::Apply(&p, 1100);
    Check(p.leftTrigger == 0 && p.rightTrigger == 90 && th::Withheld() == 1, "hooks: the left trigger withheld, the right not");
    p = pad;
    th::Apply(&p, 1151);
    Check(p == pad, "hooks: over 150 ms old: the player's again");
    const uint32_t n = th::Changes();
    th::Publish(true, false, 1200);
    Check(th::Changes() == n, "hooks: the same again is no change");
    th::Publish(false, true, 1210);
    p = pad;
    th::Apply(&p, 1220);
    Check(th::Changes() == n + 2 && p.leftTrigger == 200 && p.rightTrigger == 0, "hooks: the other way round, two changes");
    th::Publish(false, false, 1230);
    th::PublishWalk(true, 0.0f, 1.0f, 1230);
    p = pad;
    th::Apply(&p, 1240);
    Check(p.lx == 0 && p.ly == 32767 && p.leftTrigger == 200, "hooks: the walk kept");
    p.lx = -9000;
    p.ly = 0;
    th::Apply(&p, 1240);
    Check(p.lx == -9000 && p.ly == 0, "hooks: the player's own stick wins");
    th::PublishWalk(false, 0, 0, 1250);

    float s = 0, ms = 0, hz = 0;
    Check(rv::xrinput::UnpackPulse(rv::xrinput::PackPulse(0.55f, 35, 70), &s, &ms, &hz) && Near(s, 0.55f) && ms == 35 && hz == 70, "a vibration goes through one word");
    Check(!rv::xrinput::UnpackPulse(0, &s, &ms, &hz) && !rv::xrinput::UnpackPulse(rv::xrinput::PackPulse(-1, 30, 0), &s, &ms, &hz), "none is none");

    PatternPlayer play;
    Pulse one;
    const Feel seated = FeelOf(Event::Seated), on = FeelOf(Event::MagnetOn);
    play.Start(seated.weapon, Weight::Medium, 10.0, true);
    int given = 0;
    double first = -1, last = -1;
    for (double t = 10.0; t < 11.0; t += 1 / 120.0) {
        if (!play.Next(t, &one)) continue;
        if (first < 0) first = t;
        last = t;
        ++given;
    }
    Check(given == seated.weapon.count && first == 10.0 && std::fabs(last - 10.265) < 0.01, "the thump's pattern: each pulse once, the first at once, the bolt at 0.265 s");
    play.Start(on.magazine, Weight::Medium, 20.0, false);
    for (double t = 20.0; t < 20.1; t += 1 / 120.0) play.Next(t, &one);
    play.Start({}, Weight::Medium, 20.1, false);
    Check(play.Next(20.17, &one), "an event without a pattern for this hand leaves the running one");
    play.Start({}, Weight::Medium, 20.2, true);
    Check(!play.Next(20.35, &one), "unless it ends it");
}

// Anything a player and a bad connection can do, for hours: finite, one event at a time, and never stuck.
void Anything() {
    std::mt19937 rng(20261222);
    auto r = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); };
    bool finite = true, inRange = true, dropsOk = true;
    int grabbed = 0, seated = 0, dropped = 0;
    float held = 0;
    bool oneByOne = true;
    for (int game = 0; game < 60; ++game) {
        Play p;
        p.c.anywhere = game % 5 == 0;
        p.speed = {r(-85, 85), r(-20, 20), r(-85, 85)};
        V3 to[2] = {p.hand[0], p.hand[1]};
        float off = 0;
        for (int k = 0; k < 6000; ++k) {
            for (int i = 0; i < 2; ++i) {
                if (r(0, 1) < 0.02f) {
                    const float where = r(0, 1);
                    to[i] = where < 0.4f ? p.Hip(i) + V3{r(-15, 15), r(-15, 15), r(-10, 10)} : (where < 0.7f ? p.AtWell(i) + V3{r(-15, 15), r(-15, 15), r(-15, 15)} : V3{r(-60, 60), r(-60, 40), r(-20, 70)});
                }
                p.hand[i] = vr::Lerp(p.hand[i], to[i], 0.06f);
                if (r(0, 1) < 0.01f) p.rest[i] = !p.rest[i];
                if (r(0, 1) < 0.02f) p.trigger[i] = !p.trigger[i];
                if (r(0, 1) < (p.tracked[i] ? 0.002f : 0.05f)) p.tracked[i] = !p.tracked[i];
                if (r(0, 1) < (p.well[i] ? 0.002f : 0.05f)) p.well[i] = !p.well[i];
                if (r(0, 1) < (p.ammo[i].ok ? 0.002f : 0.05f)) p.ammo[i].ok = !p.ammo[i].ok;
                if (p.trigger[i] && p.ammo[i].inMagazine > 0 && !p.out.flow.withhold[i] && k % 12 == 0) --p.ammo[i].inMagazine;
                if (r(0, 1) < 0.0005f) p.Fill(i, static_cast<int>(r(0, 31)), static_cast<int>(r(0, 200)));
            }
            const float m = r(0, 1);
            if (m < 0.0005f) p.mode = Mode::Paused;
            else if (m < 0.0007f) p.mode = Mode::Away;
            else if (m > 0.98f) p.mode = Mode::Play;
            p.Step(m > 0.995f ? r(0, 3) : r(0.002f, 0.02f));
            const Flow& f = p.out.flow;
            const Place& a = f.magazine;
            finite = finite && std::isfinite(a.pos.x + a.pos.y + a.pos.z + a.z.x + f.pullTo.pos.x + f.pullTo.pos.y + f.pull);
            inRange = inRange && f.pull >= 0 && f.pull <= 1;
            // With the thumb off and the game running nothing stays in a hand.
            const int h = static_cast<int>(f.hand);
            off = f.stage == Stage::Idle || p.rest[h] || p.mode != Mode::Play ? 0 : off + 0.02f;
            held = std::max(held, off);
        }
        grabbed += p.Count(Event::Grabbed);
        seated += p.Count(Event::Seated);
        dropped += p.Count(Event::Dropped);
        oneByOne = oneByOne && p.oneByOne;
        dropsOk = dropsOk && p.Count(Event::Seated) + p.Count(Event::Dropped) <= p.Count(Event::Grabbed);
    }
    std::printf("      random play: %d taken, %d in, %d dropped\n", grabbed, seated, dropped);
    Check(grabbed > 200 && seated > 50 && dropped > 50, "random play takes, seats and drops magazines");
    Check(finite && inRange, "every place is a number, every pull between 0 and 1");
    Check(oneByOne && dropsOk, "one event at a time, and none seated or dropped that was not taken");
    Check(held < 8, "with the thumb off nothing stays in a hand");
    if (held >= 8) std::printf("      held %.1f s\n", held);
}
}  // namespace

int main() {
    Words();
    Resting();
    Taking();
    Reloading();
    LettingGo();
    Moving();
    Losing();
    LongSteps();
    Menu();
    Weapons();
    Body();
    Stand();
    Hooks();
    Anything();
    std::printf("reload_flow_selftest: %d checks, %d failure(s)\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
