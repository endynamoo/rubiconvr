// Holsters behind the shoulders, the hands (src/carry/CarryFlow.h, CarryConfig.h, src/input/HolsterHold.h, docs/HOLSTERS.md):
// a grip behind a shoulder stows and draws and never reaches the shoulder weapon, whenever the game happens to read the pad; a
// grip from elsewhere always does and never stows, first of all from relaxed arms; the pilot's own reaches of run69; a hand the
// headset loses on its way there (src/xr/HandTrack.h holds it), controllers that go, both hands at once, a menu, a scene, long
// frames; and the magazines at the hips (src/reload/ReloadFlow.h, both flows together): thumb and grip in every order, the
// three moments of run65, and random play in which no squeeze does two things. Run:
//   build\bin\carry_flow_selftest.exe
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <random>
#include <string>
#include <vector>

#include "carry/CarryConfig.h"
#include "carry/CarryFlow.h"
#include "input/HolsterHold.h"
#include "input/TriggerHold.h"
#include "reload/HipPlace.h"
#include "reload/ReloadFlow.h"
#include "xr/HandTrack.h"

using namespace rv::carry;
namespace pm = rv::padmap;
namespace hh = rv::holsterhold;
namespace th = rv::triggerhold;
namespace rl = rv::reload;
namespace rh = rv::reload::hands;
namespace vr = rv::vrik;

namespace {
int g_failures = 0, g_checks = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    ++g_checks;
    if (!ok) ++g_failures;
}
bool Has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

uint32_t g_clock = 100000;  // ms: the holds are globals and expire, so every pilot goes on from the last one's time

// A pilot, three clocks: the headset's (it syncs the controllers and makes the pad, as xr/XrInput.cpp does), the game's
// camera writes (each one a step of ours), and the game's reads of the pad, every millisecond.
struct Pilot {
    CarryFlow flow;
    Config c;
    Mode mode = Mode::Play;
    int headsetMs = 11, gameMs = 16;
    int untilHeadset = 0, untilGame = 0;
    float sinceGame = 0;
    bool stopped = false;       // no camera is written
    // The pilot.
    V3 hand[2];
    float grip[2] = {}, trigger[2] = {};
    bool rest[2] = {};          // the thumb on its rest
    bool tracked[2] = {true, true}, there[2] = {true, true};  // there: the controller answers
    bool sees[2] = {true, true};  // a camera of the headset sees the controller; if not, its place is guessed ...
    V3 drift[2];                  // ... and the guess slides away, cm/s
    float blind[2] = {};
    rv::stereo::HandTrack track[2];  // as xr/XrInput.cpp has it
    rh::HipPlace atHip[2];
    // The XR thread's.
    uint16_t before = 0;
    pm::XPad pad;
    Grip touch[2] = {Grip::Open, Grip::Open};
    bool felt[2] = {};
    // What the game got.
    pm::XPad got;
    int shoulder[2] = {}, shots[2] = {};  // ms with the shoulder's button down, ms with the arm's trigger pulled
    // What we said.
    Output out;
    std::vector<Event> events;
    std::vector<Carry> at;      // the Carry each came with
    uint32_t seq = 0;
    bool oneByOne = true;
    float jump = 0;             // the most `way` moved a weapon in a step, as a share of the whole way
    std::vector<Why> whys;
    std::function<void(Input&)> each;         // before our step
    std::function<void(const Input&)> then;   // after it

    Pilot() {
        c.on = true;
        hand[0] = Ahead(0);
        hand[1] = Ahead(1);
        Run(600);
        Clear();
    }
    static V3 Ahead(int i) { return {i ? 15.0f : -15.0f, -25, 40}; }
    V3 Spot(int side, V3 off = {}) const { return V3{(side ? 1 : -1) * c.out, c.up, -c.back} + off; }  // behind the shoulder
    V3 Hip(int side, V3 off = {}) const { return V3{(side ? 1 : -1) * c.hips.hipOut, -rh::HipDown(c.hips), -c.hips.hipBack} + off; }
    void Clear() {
        events.clear();
        at.clear();
        whys.clear();
        shoulder[0] = shoulder[1] = shots[0] = shots[1] = 0;
        jump = 0;
    }
    static float Share(const Weapon& w) {  // 0 in the hand, 1 in the holster
        return w.Held() ? 1 - w.way : w.way;
    }
    void Camera() {
        Input in;
        in.mode = mode;
        in.dt = sinceGame;
        sinceGame = 0;
        for (int i = 0; i < 2; ++i) {
            in.hand[i].tracked = tracked[i];
            in.hand[i].seen = sees[i];
            blind[i] = sees[i] ? 0 : blind[i] + in.dt;
            in.hand[i].raw = hand[i] + drift[i] * blind[i];
            rv::stereo::Pose held;
            held.p = {in.hand[i].raw.x / 100, in.hand[i].raw.y / 100, in.hand[i].raw.z / 100};
            track[i].Step(tracked[i], sees[i], {}, in.dt, {}, &held, nullptr);
            in.hand[i].body = atHip[i].Step(V3{held.p.x, held.p.y, held.p.z} * 100, sees[i], in.dt);  // as carry/Carry.cpp has it
            in.hand[i].grip = touch[i];
            in.hand[i].trigger = there[i] && trigger[i] > pm::kPressAt;
            in.hand[i].rest = felt[i];
        }
        const Weapon was[2] = {out.carry.weapon[0], out.carry.weapon[1]};
        if (each) each(in);
        out = flow.Step(in, c);
        hh::Publish(out.carry.gripTaken, out.withhold, out.press, g_clock);
        for (int i = 0; i < 2; ++i) jump = std::max(jump, std::fabs(Share(out.carry.weapon[i]) - Share(was[i])));
        if (out.carry.events != seq) {
            oneByOne = oneByOne && out.carry.events == seq + 1;
            seq = out.carry.events;
            events.push_back(out.carry.event);
            at.push_back(out.carry);
        }
        if (out.why != Why::None) whys.push_back(out.why);
        if (then) then(in);
    }
    void Ms() {
        ++g_clock;
        sinceGame += 0.001f;
        if (--untilHeadset <= 0) {
            untilHeadset = headsetMs;
            pm::VrControls v;
            v.leftGrip = there[0] ? grip[0] : 0;
            v.rightGrip = there[1] ? grip[1] : 0;
            v.leftTrigger = there[0] ? trigger[0] : 0;
            v.rightTrigger = there[1] ? trigger[1] : 0;
            pad = pm::Map(v, before);
            before = pad.buttons;
            for (int i = 0; i < 2; ++i)
                touch[i] = !there[i] ? Grip::Gone : (pad.buttons & hh::kGripButton[i] ? Grip::Pressed : Grip::Open);
            for (int i = 0; i < 2; ++i) felt[i] = there[i] && rest[i];
        }
        if (!stopped && --untilGame <= 0) {
            untilGame = gameMs;
            Camera();
        }
        got = pad;
        th::Apply(&got, g_clock);
        hh::Apply(&got, g_clock);
        for (int i = 0; i < 2; ++i) {
            shoulder[i] += (got.buttons & hh::kGripButton[i]) != 0;
            shots[i] += (i ? got.rightTrigger : got.leftTrigger) > 0;
        }
    }
    void Run(int ms) {
        for (; ms > 0; --ms) Ms();
    }
    void Move(int i, V3 to, int ms) {
        const V3 from = hand[i];
        for (int k = 1; k <= ms; ++k) {
            hand[i] = vr::Lerp(from, to, rh::SmoothStep(static_cast<float>(k) / ms));
            Ms();
        }
    }
    void Press(int i, int ms = 150) {
        grip[i] = 1;
        Run(ms);
        grip[i] = 0;
        Run(100);
    }
    // Behind a shoulder, a squeeze there, back ahead.
    void Go(int i, int side) {
        Move(i, Spot(side, {2, 5, 3}), 350);
        Press(i, 250);
        Move(i, Ahead(i), 350);
    }
    const Weapon& W(int i) const { return out.carry.weapon[i]; }
    bool Held(int i) const { return W(i).Held() && W(i).side == i && W(i).way >= 1; }
    bool At(int i, int side) const { return !W(i).Held() && W(i).side == side && W(i).way >= 1; }
    int Count(Event e) const {
        int n = 0;
        for (Event x : events) n += x == e;
        return n;
    }
    Carry Of(Event e) const {  // the first of these
        for (size_t k = 0; k < events.size(); ++k)
            if (events[k] == e) return at[k];
        return {};
    }
    bool Only(Event e) const { return !events.empty() && Count(e) == static_cast<int>(events.size()); }
    bool Said(std::initializer_list<Event> list) const { return events == std::vector<Event>(list); }
};

void Words() {
    ConfigParse p = ParseConfig("");
    const Config d;
    Check(p.config.on && !p.config.sim && !p.config.cross && p.config.withhold && p.errors.empty() && p.config.way == 0.2f && p.config.out == 17 &&
              p.config.up == 14 && p.config.back == 4 && p.config.zone == 24 && p.config.front == 10 && p.config.keep == 4 && p.config.lost == 3,
          "an empty file: on, each hand its own shoulder, 0.2 s on the way");
    Check(Has(p.notes, "behind the hand's own shoulder: within 24 cm of a place 17 out, 14 above and 4 behind the neck, at most 10 ahead") && !Has(p.notes, "too soon") &&
              Has(p.notes, "withheld") && Has(p.notes, "counts for 3 s"),
          "the notes say what is in force");
    p = ParseConfig("sim\r\nzone_size 25   # wider\nzone_front=12\nzone_keep 6\nway 0.25\nsides either\nguard 0\nslow 300\nshoulder 22 -4 8\nwithhold off\nhint off\nband 5\nearly 0.1\nacross 12\nlost 1.5\n");
    Check(p.config.sim && p.config.zone == 25 && p.config.front == 12 && p.config.keep == 6 && p.config.way == 0.25f && p.config.cross && p.config.guard == 0 &&
              p.config.slow == 300 && p.config.out == 22 && p.config.up == -4 && p.config.back == 8 && !p.config.withhold && !p.config.hint && p.config.band == 5 &&
              p.config.early == 0.1f && p.config.across == 12 && p.config.lost == 1.5f && Has(p.notes, "0.1 s too soon") && Has(p.notes, "either shoulder") &&
              p.errors.empty() && p.others.empty(),
          "every kind of word is taken");
    p = ParseConfig("way slow\nsides both\nsound 0.4\nshoulder 1\nsim maybe\nshoulder 90 0 0\n");
    Check(Has(p.errors, "line 1: way takes a number from 0 to 2") && Has(p.errors, "line 2: sides") && Has(p.errors, "line 4: shoulder") &&
              Has(p.errors, "line 5: sim takes on or off") && Has(p.errors, "line 6: shoulder") && p.others == "sound" && p.config.way == 0.2f && !p.config.cross && p.config.out == d.out,
          "a wrong value keeps the default and names its line; another part's word is named");
    p = ParseConfig("on\nstay 1000\nsides own\nhip 18 1 12\n");
    Check(p.config.on && p.config.out == d.out && p.config.up == d.up && p.config.back == d.back && Has(p.errors, "line 2: stay") && Has(p.errors, "line 4: hip") && p.others.empty(),
          "a file from when they were at the hips: its old words are named and change nothing");
    Check(!ParseConfig("off\n").config.on && !ParseConfig("holsters off").config.on, "`off` in the file is off");
}

void StowAndDraw() {
    for (int i = 0; i < 2; ++i) {
        for (int side = 0; side < 2; ++side) {
            Pilot p;
            p.c.cross = side != i;
            p.Move(i, p.Spot(side, {2, 5, 3}), 350);
            p.Run(300);
            Check(p.Only(Event::Near) && p.events.size() <= (i == side ? 1u : 2u) && p.at.back().eventWeapon == i && p.at.back().eventSide == side && p.at.back().eventHand == i,
                  "a hand that comes behind a shoulder feels one tick there");
            p.Clear();
            p.grip[i] = 1;
            p.Run(60);
            Check(!p.W(i).Held() && p.W(i).side == side && p.W(i).from == i && p.W(i).way > 0 && p.W(i).way < 1 && p.events.empty() &&
                      !Ready(p.out.carry, i),
                  "the squeeze sends the weapon on its way there");
            p.Run(200);
            Check(p.Said({Event::Stowed}) && p.At(i, side) && p.Held(1 - i) && p.at[0].eventSide == side && p.at[0].weapon[i].way == 1,
                  "it is in the holster after its way; the other weapon stays in its hand");
            Check(p.out.carry.gripTaken[i] && !p.out.carry.gripTaken[1 - i], "the grip is the holster's while it is squeezed, the other one is not");
            p.grip[i] = 0;
            p.Run(100);
            p.Move(i, Pilot::Ahead(i), 350);
            p.Run(500);
            Check(p.At(i, side) && p.Count(Event::Stowed) == 1, "the hand goes away empty");
            p.Clear();
            p.Go(i, side);
            Check(p.events[0] == Event::Near && p.Count(Event::Drawn) == 1 && p.Count(Event::Stowed) + p.Count(Event::Refused) == 0 && p.Held(i) && Ready(p.out.carry, i) &&
                      p.Of(Event::Drawn).eventSide == side && p.Of(Event::Drawn).weapon[i].from == side &&
                      (i != side || p.events.back() == Event::Drawn),
                  "the same again draws it into the hand");
            Check(p.shoulder[0] == 0 && p.shoulder[1] == 0, "the shoulder weapon got none of it");
        }
    }
    Pilot p;
    p.c.way = 0;
    p.Go(0, 0);
    Check(p.At(0, 0) && p.Said({Event::Near, Event::Stowed}), "`way 0`: at once");
    p.c.way = 0.2f;
    p.c.hint = false;
    p.Clear();
    p.Go(0, 0);
    Check(p.Said({Event::Drawn}), "`hint off`: no tick");
}

// The game reads the pad whenever it likes, and sees a press before we do.
void NothingLeaks() {
    int leaked = 0, missed = 0, runs = 0;
    for (int headset : {8, 11, 14}) {
        for (int game : {11, 16, 25, 45}) {
            for (int phase = 0; phase < 45; phase += 2) {
                Pilot p;
                p.headsetMs = headset;
                p.gameMs = game;
                p.Move(0, p.Spot(0, {0, 4, 2}), 250);
                p.Run(phase);
                p.Press(0, 150);
                p.Run(250);
                missed += !p.At(0, 0);
                p.Press(0, 150);
                p.Run(250);
                missed += !p.Held(0);
                leaked += p.shoulder[0];
                ++runs;
            }
        }
    }
    std::printf("      %d runs, 72 to 125 Hz against 22 to 90 game frames a second: %d ms leaked, %d squeezes missed\n", runs, leaked, missed);
    Check(leaked == 0, "at every moment of the frame: the game never sees a grip squeezed behind the shoulder");
    Check(missed == 0, "... and none is missed");

    // Squeezed on the way, at every moment of a brisk reach (0.3 s): stowed, or the game's; never both, never neither.
    int both = 0, neither = 0, stowed = 0, all = 0;
    for (int when = 0; when < 420; when += 3) {
        Pilot p;
        for (int k = 1; k <= 600; ++k) {
            p.hand[1] = vr::Lerp(Pilot::Ahead(1), p.Spot(1), rh::SmoothStep(k / 300.0f));
            p.grip[1] = k >= when && k < when + 180 ? 1.0f : 0.0f;
            p.Ms();
        }
        p.Run(300);
        const bool in = p.At(1, 1), game = p.shoulder[1] > 0;
        both += in && game;
        neither += !in && !game;
        stowed += in;
        ++all;
    }
    std::printf("      %d squeezes on the way: %d stowed, %d the game's\n", all, stowed, all - stowed);
    Check(both == 0 && neither == 0, "a squeeze on the way there is the holster's or the shoulder's, never both, never lost");
    Check(stowed > all / 3 && stowed < all, "... the holster's from there on, the shoulder's before that");
}

void TheShouldersGrip() {
    {
        Pilot p;
        p.Press(0, 300);
        Check(p.shoulder[0] >= 280 && p.events.empty() && p.Held(0) && p.whys.empty(), "a grip squeezed ahead fires the shoulder weapon as before");
    }
    {
        Pilot p;
        p.grip[0] = 1;
        p.Run(200);
        p.Clear();
        p.Move(0, p.Spot(0), 400);
        p.Run(600);
        Check(p.shoulder[0] == 1000 && p.Held(0) && p.events.empty(), "carried behind the shoulder it goes on firing and stows nothing");
        Check(p.whys == std::vector<Why>{Why::CarriedIn}, "... and the log says why, once");
        p.grip[0] = 0;
        p.Run(100);
        p.Clear();
        p.Run(400);
        Check(p.Said({Event::Near}), "opened there: a tick, from now on it is the holster's");
        p.Press(0, 250);
        Check(p.At(0, 0) && p.shoulder[0] == 0, "... and the next squeeze stows, without going away first");
    }
    {
        Pilot p;
        p.Move(0, p.Spot(0), 350);
        p.Run(20000);
        p.Clear();
        p.Press(0, 250);
        Check(p.At(0, 0) && p.shoulder[0] == 0, "a hand that has been there for 20 s stows like one that just came");
        p.Run(20000);
        p.Press(0, 250);
        Check(p.Held(0) && p.shoulder[0] == 0, "... and draws");
    }
    {
        Pilot p;
        p.Move(0, p.Spot(0), 350);
        p.Clear();
        p.grip[0] = 1;
        p.Run(100);
        p.Move(0, Pilot::Ahead(0), 200);
        p.Run(1500);
        Check(p.At(0, 0) && p.shoulder[0] == 0 && p.out.carry.gripTaken[0], "still squeezed far from the holster, it is not the shoulder's");
        p.grip[0] = 0;
        p.Run(60);
        Check(!p.out.carry.gripTaken[0], "opened, it is free");
        p.Press(0, 200);
        Check(p.shoulder[0] >= 180, "... and fires the shoulder weapon again");
    }
    {
        // Just outside, over the shoulder.
        Pilot p;
        p.Move(0, {-20, 70, 30}, 300);
        p.Move(0, p.Spot(0, {0, p.c.zone + 5, 0}), 300);
        p.Run(300);
        p.Clear();
        Pilot q = p;
        p.Press(0, 120);
        Check(p.Held(0) && p.shoulder[0] >= 110 && p.whys == std::vector<Why>{Why::Short}, "just outside: the shoulder's at once, and the log says how near it was");
        p.grip[0] = 1;
        p.Run(100);
        p.Move(0, p.Spot(0), 200);
        p.Run(300);
        Check(p.Held(0) && p.shoulder[0] > 600, "... and is not taken back when the hand gets there after all");
        // `early`: Genkō's hands closed before they arrived.
        q.c.early = 0.2f;
        q.Run(50);
        q.Clear();
        q.Press(0, 120);
        Check(q.Held(0) && q.shoulder[0] >= 85 && q.shoulder[0] <= 135, "with `early` a tap there reaches it one step late");
        q.Run(300);
        q.Clear();
        for (int k = 1; k <= 300; ++k) {
            q.hand[0] = vr::Lerp(q.Spot(0, {0, q.c.zone + 5, 0}), q.Spot(0), rh::SmoothStep(k / 300.0f));
            if (k == 40) q.grip[0] = 1;
            q.Ms();
        }
        q.Run(200);
        Check(q.At(0, 0) && q.shoulder[0] == 0, "... and one just before the hand arrives stows");
    }
    {
        Pilot p;
        p.Move(0, p.Spot(1), 400);
        p.Clear();
        p.Press(0, 200);
        Check(p.Held(0) && p.shoulder[0] >= 185 && p.events.empty(), "the other shoulder is nothing to that hand");
        p.Go(0, 0);
        Check(p.At(0, 0), "... its own is");
        Pilot q;  // a hand that shakes, or reaches in a little too far
        q.Move(1, {-4, 14, -4}, 400);
        q.Press(1, 250);
        Check(q.At(1, 1), "a hand a little past the middle is still behind its own");
    }
}

// The pilot's own hands in run69, 2026-12-22, every 0.1 s off the trace, cm from the neck: six reaches (one refused, its grip
// closed 5 to 10 cm ahead of the neck, outside of what the zone was then), and the elbows bent at rest in between.
struct Reach {
    const char* when;
    int hand;
    std::vector<V3> at;
    int from, to;  // the hand is there between these two
};
const std::vector<Reach>& Run69() {
    static const std::vector<Reach> r = {
        {"15:39:05, stowed", 1, {{15, 2, 41}, {15, 6, 38}, {17, 17, 26}, {17, 23, 1}, {13, 17, -8}, {12, 15, -10}, {12, 16, -9}, {13, 16, -7}, {14, 17, -4}, {17, 17, 0}, {18, 16, 11}, {13, 7, 26}, {9, -1, 35}, {8, -4, 38}}, 3, 9},
        {"15:39:07, drawn", 1, {{9, -2, 38}, {9, -2, 37}, {11, 3, 34}, {16, 12, 25}, {19, 18, 16}, {20, 18, 5}, {17, 15, -2}, {16, 14, -3}, {16, 16, -3}, {17, 16, -1}, {17, 16, 5}, {15, 15, 15}, {10, 8, 27}, {5, -1, 37}, {4, -6, 41}}, 5, 10},
        {"15:39:22, refused", 0, {{-17, -24, 20}, {-17, -24, 20}, {-17, -23, 21}, {-19, -18, 23}, {-21, -6, 24}, {-23, 5, 20}, {-22, 10, 14}, {-20, 12, 9}, {-18, 11, 5}, {-16, 10, 4}, {-16, 9, 4}, {-18, 9, 8}, {-20, 3, 16}, {-21, -6, 24}, {-23, -14, 29}}, 7, 11},
        {"15:39:25, stowed", 0, {{-22, -11, 37}, {-22, -5, 35}, {-21, 2, 32}, {-20, 7, 27}, {-19, 11, 21}, {-19, 15, 14}, {-18, 16, 7}, {-16, 16, 3}, {-16, 19, 3}, {-16, 18, 3}, {-15, 17, 4}, {-15, 18, 4}, {-16, 18, 4}, {-17, 18, 10}, {-16, 10, 24}, {-17, -2, 35}, {-20, -11, 40}, {-21, -14, 41}}, 6, 12},
        {"15:39:28, drawn", 0, {{-20, -7, 44}, {-21, 1, 42}, {-20, 8, 40}, {-20, 16, 33}, {-20, 20, 23}, {-18, 20, 12}, {-17, 18, 4}, {-15, 14, 0}, {-14, 13, 0}, {-15, 14, 1}, {-15, 15, 1}, {-16, 16, 4}, {-17, 19, 13}, {-17, 16, 25}, {-17, 8, 34}, {-16, 0, 39}, {-15, -7, 43}}, 6, 11},
        {"15:39:31, not squeezed", 0, {{-15, -19, 49}, {-15, -15, 49}, {-17, -8, 47}, {-21, -1, 44}, {-26, 4, 40}, {-30, 9, 33}, {-28, 13, 21}, {-24, 14, 12}, {-21, 15, 7}, {-19, 16, 4}, {-18, 17, 2}, {-17, 17, 1}, {-18, 17, 2}, {-20, 18, 4}, {-21, 18, 6}, {-21, 15, 13}, {-19, 10, 23}, {-18, 0, 35}, {-20, -9, 42}}, 8, 14},
    };
    return r;
}
void ThePilotsReaches() {
    // The grip closed at any moment the hand was there, stowing and drawing.
    auto play = [](Pilot* p, const Reach& r, int close) {
        p->Move(r.hand, r.at[0], 200);
        for (int ms = 0; ms < 100 * static_cast<int>(r.at.size() - 1); ++ms) {
            p->hand[r.hand] = vr::Lerp(r.at[ms / 100], r.at[ms / 100 + 1], (ms % 100) / 100.0f);
            p->grip[r.hand] = ms >= close && ms < close + 200 ? 1.0f : 0.0f;
            p->Ms();
        }
        p->grip[r.hand] = 0;
        p->Run(400);
    };
    for (const Reach& r : Run69()) {
        int right = 0, all = 0;
        for (int close = r.from * 100 + 30; close <= r.to * 100; close += 15) {
            ++all;
            Pilot p;
            play(&p, r, close);
            const bool in = p.At(r.hand, r.hand);
            play(&p, r, close);
            right += in && p.Held(r.hand) && p.shoulder[r.hand] == 0 && p.Count(Event::Near) <= 2;
        }
        const std::string what = std::string("run69, ") + r.when + ": a grip at any moment of it stows, and the same again draws";
        Check(right == all, what.c_str());
    }
    const V3 rest[] = {{23, -19, 17}, {24, -19, 16}, {25, -19, 15}, {26, -18, 14}, {25, -18, 13}, {23, -17, 16}, {23, -18, 15}, {20, -11, 9}, {19, -13, 10}, {18, -13, 13},
                       {19, -14, 13}, {20, -14, 14}, {20, -15, 15}, {21, -17, 15}, {22, -18, 16}, {28, -13, 24}, {27, -4, 35}, {26, 5, 42}, {26, -2, 43}};
    for (const bool after : {false, true}) {  // also with the gun just stowed: the hand comes down past there, empty
        Pilot p;
        if (after) p.Go(1, 1);
        p.Clear();
        int fired = 0, all = 0;
        for (const V3& at : rest) {
            p.Move(1, at, 300);
            const int was = p.shoulder[1];
            p.Press(1, 100);
            fired += p.shoulder[1] - was >= 95;
            ++all;
        }
        Check(fired == all && p.events.empty() && p.Held(1) == !after, after ? "... also with an empty hand" : "run69, elbows bent at rest, the hand 28 cm from the holster: every grip fires the shoulder weapon");
    }
}

// The owner after run68: "if I want to shoot my shoulder weapons, I have to hit grip, and if I'm relaxing my arms, that's
// exactly where the hip holsters are". Where the hands were then, off the log, and in run69, off the trace.
void RelaxedArms() {
    std::mt19937 rng(68);
    auto r = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); };
    auto relaxed = [&](int i) { return r(0, 1) < 0.6f ? V3{(i ? 1 : -1) * r(20, 30), r(-62, -45), r(-6, 15)} : V3{(i ? 1 : -1) * r(12, 26), r(-25, -13), r(12, 28)}; };
    int fired = 0, moved = 0, taps = 0, ticks = 0, late = 0, taken = 0;
    for (int n = 0; n < 150; ++n) {
        const int i = n & 1;
        Pilot p;
        p.gameMs = 11 + n % 30;
        p.Move(i, relaxed(i), static_cast<int>(r(200, 600)));
        p.Run(static_cast<int>(r(0, 2500)));
        p.Clear();
        for (int k = 0; k < 3; ++k) {
            const int was = p.shoulder[i];
            p.grip[i] = 1;
            p.Run(16);  // the pad is made every 11 ms: none of our steps in between
            late += p.shoulder[i] - was < 5;
            p.Run(104);
            p.grip[i] = 0;
            p.Run(static_cast<int>(r(40, 400)));
            fired += p.shoulder[i] - was >= 110;
            ++taps;
            p.Move(i, relaxed(i), static_cast<int>(r(100, 500)));
            taken += p.out.carry.gripTaken[i];
        }
        ticks += p.Count(Event::Near);
        moved += p.Count(Event::Stowed) + !p.Held(0) + !p.Held(1);
    }
    std::printf("      %d taps with relaxed arms: %d fire the shoulder weapon, %d of them late; %d weapons moved, %d ticks\n", taps, fired, late, moved, ticks);
    Check(fired == taps && late == 0, "relaxed arms: every grip fires the shoulder weapon, at once");
    Check(moved == 0 && ticks == 0 && taken == 0, "... no weapon moves, nothing ticks, no grip is taken");
}

// Guns held out, brought up to the eye, and braced against the shoulder, with the grips tapped.
void AimingHands() {
    std::mt19937 rng(69);
    auto r = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); };
    int fired = 0, taps = 0, moved = 0;
    for (int n = 0; n < 40; ++n) {
        Pilot p;
        for (int k = 0; k < 9; ++k) {
            const int i = r(0, 1) < 0.5f ? 0 : 1;
            const float out = i ? 1.0f : -1.0f;
            const V3 where[] = {{out * r(0, 30), r(-25, 0), r(25, 45)},    // run68, aiming
                                {out * r(2, 12), r(2, 14), r(14, 30)},     // sights at the eye
                                {out * r(10, 20), r(-14, -4), r(12, 20)}};  // the stock at the shoulder
            p.Move(i, where[k % 3], static_cast<int>(r(120, 400)));
            p.Run(static_cast<int>(r(0, 500)));
            const int was = p.shoulder[i];
            p.Press(i, 120);
            fired += p.shoulder[i] - was >= 110;
            ++taps;
        }
        moved += static_cast<int>(p.events.size());
    }
    Check(fired == taps && moved == 0, "aiming, sights at the eye, the stock at the shoulder: the grip is the shoulder weapon's, nothing is stowed");
    Pilot p;  // fired, and thrown back over the shoulder with the trigger only just let go
    p.trigger[1] = 1;
    p.Run(400);
    p.Move(1, p.Spot(1), 250);
    p.trigger[1] = 0;
    p.Press(1, 100);
    Check(p.Held(1), "a trigger let go this moment: the gun stays");
    p.Run(300);
    p.Press(1, 250);
    Check(p.At(1, 1), "... a moment later it stows");
}

void ByAccident() {
    {
        Pilot p;
        p.Move(1, p.Spot(1), 350);
        p.trigger[1] = 1;
        p.Run(200);
        p.Clear();
        p.Press(1, 200);
        Check(p.Held(1) && p.shoulder[1] > 165 && p.Count(Event::Stowed) == 0 && !p.whys.empty() && p.whys[0] == Why::Firing,
              "firing from there: the grip fires the shoulder too, the gun stays in the hand");
        p.trigger[1] = 0;
        p.Run(100);
        p.Press(1, 100);
        Check(p.Held(1), "... also just after the last shot");
        p.Run(300);
        p.Press(1, 250);
        Check(p.At(1, 1), "a moment later it stows");
        p.Clear();
        p.trigger[1] = 1;
        p.Run(50);
        p.Press(1, 250);
        Check(p.Held(1) && p.shoulder[1] == 0, "an empty hand draws whatever its trigger does");
    }
    {
        // A blade swung over the shoulder at some 7 m/s with the grip squeezed there.
        Pilot p;
        p.Move(0, {-70, 0, 0}, 300);
        p.Clear();
        const V3 from = p.hand[0], to = p.Spot(0) * 2 - from;
        for (int k = 1; k <= 160; ++k) {
            p.hand[0] = vr::Lerp(from, to, k / 160.0f);
            if (k == 70) p.grip[0] = 1;
            p.Ms();
        }
        p.Run(100);
        Check(p.Held(0) && p.Count(Event::Stowed) == 0 && p.shoulder[0] > 100, "a swing over the shoulder stows nothing");
        // A quick but ordinary reach, squeezed as the hand gets there.
        Pilot q;
        for (int k = 1; k <= 600; ++k) {
            q.hand[0] = vr::Lerp(Pilot::Ahead(0), q.Spot(0), rh::SmoothStep(k / 220.0f));
            if (k == 200) q.grip[0] = 1;
            q.Ms();
        }
        Check(q.At(0, 0) && q.shoulder[0] == 0, "a reach of 0.22 s does");
    }
}

void Refusals() {
    Pilot p;
    p.c.cross = true;
    p.Go(0, 1);  // across
    Check(p.At(0, 1) && p.Held(1), "the left weapon goes behind the right shoulder");
    p.Clear();
    p.Go(1, 1);
    Check(p.Said({Event::Refused}) && p.Held(1) && p.At(0, 1) && p.shoulder[1] == 0 && p.whys == std::vector<Why>{Why::Taken},
          "the right weapon is refused there: taken, and the shoulder does not fire for it");
    p.Clear();
    p.Go(0, 0);
    Check(p.Said({Event::Refused}) && p.At(0, 1) && p.whys == std::vector<Why>{Why::NothingHere} && p.at[0].eventHand == 0,
          "the empty left hand finds nothing behind the left shoulder");
    p.Clear();
    p.Go(1, 0);
    Check(p.At(1, 0) && p.At(0, 1), "both crossed over");
    p.Go(0, 0);
    Check(p.At(1, 0) && p.At(0, 1), "the left hand does not take the right arm's weapon");
    p.Go(0, 1);
    p.Go(1, 0);
    Check(p.Held(0) && p.Held(1), "each hand draws its own from across");
}

void BothAtOnce() {
    for (int gap : {0, 5, 40}) {
        Pilot p;
        auto together = [&](bool down) {
            for (int k = 1; k <= 300; ++k) {
                for (int i = 0; i < 2; ++i) p.hand[i] = vr::Lerp(Pilot::Ahead(i), p.Spot(i, {0, 3, 2}), rh::SmoothStep(down ? k / 300.0f : 1 - k / 300.0f));
                p.Ms();
            }
        };
        together(true);
        p.grip[0] = 1;
        p.Run(gap);
        p.grip[1] = 1;
        p.Run(250);
        p.grip[0] = p.grip[1] = 0;
        p.Run(60);
        const bool in = p.At(0, 0) && p.At(1, 1) && p.Count(Event::Stowed) == 2;
        together(false);
        together(true);
        p.grip[0] = p.grip[1] = 1;
        p.Run(300);
        p.grip[0] = p.grip[1] = 0;
        together(false);
        Check(in && p.Held(0) && p.Held(1) && p.Count(Event::Drawn) == 2 && p.oneByOne && p.shoulder[0] + p.shoulder[1] == 0,
              "both hands at once: both stowed, both drawn, each event by itself");
    }
    // Both behind one shoulder in the same moment: one gets it.
    Pilot p;
    p.c.cross = true;
    p.Move(0, p.Spot(1, {-4, 3, 2}), 300);
    p.Move(1, p.Spot(1, {4, 3, 2}), 300);
    p.Clear();
    p.grip[0] = p.grip[1] = 1;
    p.Run(300);
    Check(p.Count(Event::Stowed) == 1 && p.Count(Event::Refused) == 1 && p.At(0, 1) && p.Held(1), "both behind one shoulder: one weapon goes in, the other stays in its hand");
}

void Tracking() {
    {
        Pilot p;
        p.Move(0, p.Spot(0), 300);
        p.sees[0] = false;
        p.drift[0] = {-30, -30, 10};
        p.Run(2000);
        p.Press(0, 250);
        Check(p.At(0, 0) && p.shoulder[0] == 0, "lost behind the shoulder: a squeeze two seconds later still stows, wherever the guess has slid to");
        p.Run(1500);
        p.Clear();
        p.Press(0, 250);
        Check(p.At(0, 0) && p.shoulder[0] >= 230, "... after `lost` nobody knows where the hand is: the shoulder's");
        p.sees[0] = true;
        p.Run(400);
        p.Press(0, 250);
        Check(p.Held(0), "... seen there again it draws at once");
    }
    {
        // Glimpsed in between, each time from where it is held to where it is.
        Pilot p;
        p.Move(0, p.Spot(0, {0, 0, 25}), 300);
        p.sees[0] = false;
        p.Move(0, p.Spot(0), 150);
        p.Clear();
        for (int k = 0; k < 6; ++k) {
            p.sees[0] = true;
            p.Run(40);
            p.sees[0] = false;
            p.Run(300);
        }
        Check(p.events.size() <= 1 && p.out.carry.gripTaken[0], "glimpsed there again and again: it stays the holster's, without a tick each time");
    }
    {
        Pilot p;
        p.Go(0, 0);
        p.Clear();
        for (int k = 0; k < 40; ++k) {
            p.sees[0] = k % 2;
            p.sees[1] = k % 3 == 0;
            p.tracked[0] = k % 5 != 0;
            p.Move(0, k % 4 < 2 ? p.Spot(0) : Pilot::Ahead(0), 90);
            p.Move(1, k % 4 < 2 ? p.Spot(1) : Pilot::Ahead(1), 60);
        }
        p.Run(3000);
        Check(p.At(0, 0) && p.Held(1) && p.Count(Event::Stowed) + p.Count(Event::Drawn) + p.Count(Event::Refused) == 0,
              "hands that come and go without a squeeze move nothing");
    }
    {
        // A controller that sleeps with its grip held, and wakes with it held.
        Pilot p;
        p.Move(0, p.Spot(0), 300);
        p.grip[0] = 1;
        p.Run(300);
        const bool in = p.At(0, 0);
        p.Clear();
        p.there[0] = p.tracked[0] = false;
        p.Run(700);
        p.there[0] = p.tracked[0] = true;
        p.Run(500);
        Check(in && p.At(0, 0) && p.shoulder[0] == 0 && p.events.empty(), "the controller goes and comes back with the grip still held: no draw, no shot");
        p.grip[0] = 0;
        p.Run(100);
        p.Press(0, 250);
        Check(p.Held(0), "opened and squeezed: drawn");
        // The same with the hand open before: a grip that comes back held is not a squeeze.
        Pilot q;
        q.Move(0, q.Spot(0), 300);
        q.there[0] = false;
        q.Run(200);
        q.grip[0] = 1;
        q.there[0] = true;
        q.Run(400);
        Check(q.Held(0) && q.Count(Event::Stowed) == 0, "a grip that was squeezed while nobody saw the controller stows nothing");
        // Both controllers gone for good: what is stowed stays stowed.
        Pilot r;
        r.Go(1, 1);
        r.there[0] = r.there[1] = r.tracked[0] = r.tracked[1] = false;
        r.Clear();
        r.Run(20000);
        Check(r.At(1, 1) && r.Held(0) && r.events.empty() && r.out.carry.reachCm[0] == -1, "both controllers off for 20 s: nothing is dropped or drawn");
    }
}

// The cameras lose a controller somewhere beside the head on its way back. `gone`: how far it is then, 0 at the start, 1 there.
void LostOnTheWay() {
    const V3 drifts[] = {{0, 0, 0}, {-35, -12, 0}, {30, 25, 30}, {0, -50, -20}};  // the second as run68's slide
    int runs = 0, stowed = 0, drawn = 0, leaked = 0;
    for (int i = 0; i < 2; ++i) {
        for (float gone : {0.55f, 0.7f, 0.85f}) {
            for (int ms : {250, 400, 600}) {
                for (const V3& drift : drifts) {
                    for (int wait : {0, 300, 1500}) {
                        ++runs;
                        Pilot p;
                        p.drift[i] = drift;
                        auto reach = [&] {
                            const V3 from = Pilot::Ahead(i), to = p.Spot(i, {2, 3, 2});
                            for (int k = 1; k <= ms; ++k) {
                                const float x = rh::SmoothStep(static_cast<float>(k) / ms);
                                p.sees[i] = x < gone;
                                p.hand[i] = vr::Lerp(from, to, x);
                                p.Ms();
                            }
                            p.Run(wait);
                            p.Press(i, 200);
                            for (int k = ms; k >= 0; --k) {
                                const float x = rh::SmoothStep(static_cast<float>(k) / ms);
                                p.sees[i] = x < gone;
                                p.hand[i] = vr::Lerp(from, to, x);
                                p.Ms();
                            }
                            p.Run(300);
                        };
                        reach();
                        stowed += p.At(i, i);
                        reach();
                        drawn += p.Held(i) && p.Count(Event::Drawn) == 1;
                        leaked += p.shoulder[i];
                    }
                }
            }
        }
    }
    std::printf("      %d reaches with the controller lost on the way: %d stowed, %d drawn, %d ms at the shoulder\n", runs, stowed, drawn, leaked);
    Check(stowed == runs && drawn == runs && leaked == 0, "lost on the way behind the shoulder: it stows and draws there all the same, and fires nothing");

    // Lost elsewhere, a hand is not behind the shoulder: lowered from aiming to hang, or to rest with bent elbows.
    int fired = 0, all = 0, moved = 0;
    const V3 to[] = {{15, -25, 40}, {25, -52, 4}, {25, -55, -2}, {20, -14, 14}, {20, -11, 11}};
    for (int i = 0; i < 2; ++i) {
        for (const V3& t : to) {
            for (const V3& drift : drifts) {
                for (int before : {0, 200, 1000}) {
                    ++all;
                    Pilot p;
                    p.drift[i] = {drift.x, std::min(drift.y, 0.0f), drift.z};
                    const V3 end{i ? t.x : -t.x, t.y, t.z};
                    p.Move(i, {i ? 18.0f : -18.0f, -8, 38}, 200);
                    p.sees[i] = false;
                    p.Move(i, end, 250);
                    p.Run(before);
                    p.Clear();
                    p.Press(i, 200);
                    fired += p.shoulder[i] >= 185;
                    moved += static_cast<int>(p.events.size());
                }
            }
        }
    }
    Check(fired == all && moved == 0, "lost in front of the body or at the hips: the grip stays the shoulder weapon's");
}

void Triggers() {
    Pilot p;
    p.trigger[0] = p.trigger[1] = 1;
    p.Run(200);
    Check(p.shots[0] >= 185 && p.shots[1] >= 185, "weapons in the hands fire");
    p.trigger[0] = 0;
    p.Run(400);
    p.Go(0, 0);
    p.Clear();
    p.trigger[0] = 1;
    p.Run(300);
    Check(p.shots[0] == 0 && p.shots[1] == 300, "a stowed weapon's trigger does not reach the game, the other's does");
    // A real pad's trigger and bumper, merged after ours (input/InputHooks.cpp).
    pm::XPad real;
    real.leftTrigger = 255;
    real.buttons = pm::kLeftShoulder;
    const pm::XPad both = pm::Merge(real, p.got);
    Check(both.leftTrigger == 255 && (both.buttons & pm::kLeftShoulder), "a real pad is not held back");
    p.Move(0, p.Spot(0), 300);
    p.grip[0] = 1;
    int first = 0;
    for (int k = 0; k < 400 && !first; ++k) {
        p.Ms();
        if (p.shots[0]) first = p.W(0).way >= 1 ? 1 : -1;
    }
    Check(first == 1, "drawn with the trigger held it fires once it is in the hand, not on the way");

    // The reload's own hold beside ours: either one holds.
    auto left = [](bool dry, bool stowed) {
        const bool none[2] = {false, false}, trig[2] = {stowed, false};
        th::Publish(dry, false, g_clock);
        hh::Publish(none, trig, none, g_clock);
        pm::XPad x;
        x.leftTrigger = x.rightTrigger = 200;
        x.buttons = pm::kLeftShoulder | pm::kA;
        th::Apply(&x, g_clock);
        hh::Apply(&x, g_clock);
        return x.rightTrigger == 200 && x.buttons == (pm::kLeftShoulder | pm::kA) ? static_cast<int>(x.leftTrigger) : -1;
    };
    Check(left(false, false) == 200 && left(true, false) == 0 && left(false, true) == 0 && left(true, true) == 0, "empty or stowed: either one holds the trigger, nothing else");
    th::Publish(false, false, g_clock);
    Check(hh::kGripButton[0] == pm::kLeftShoulder && hh::kGripButton[1] == pm::kRightShoulder, "the grips' buttons are read off the layout");

    {
        // A press handed on late: that grip's button, for as long as somebody says so, and 150 ms at most.
        const bool none[2] = {false, false}, right[2] = {false, true};
        hh::Publish(right, none, right, g_clock);
        pm::XPad x, y;
        hh::Buttons(&x, g_clock);
        hh::Buttons(&y, g_clock + hh::kPressAgeMs + 1);
        Check(x.buttons == pm::kRightShoulder && y.buttons == 0, "a press that waited: the game gets that grip's button, and an old one ends by itself");
        hh::Publish(none, none, none, g_clock);
        x = {};
        hh::Buttons(&x, g_clock);
        Check(x.buttons == 0, "... and at once when it is over");
    }

    Pilot q;
    q.c.withhold = false;
    q.Go(1, 1);
    q.Clear();
    q.trigger[1] = 1;
    q.Run(100);
    Check(q.At(1, 1) && q.shots[1] >= 85, "`withhold off`: passed on");
}

void LettingGo() {
    {
        // Our thread stops with a grip taken and a weapon stowed: everything is the player's own again.
        Pilot p;
        p.Go(1, 1);
        p.Move(0, p.Spot(0), 300);
        p.grip[0] = 1;
        p.trigger[1] = 1;
        p.Run(100);
        p.Clear();
        p.stopped = true;
        p.Run(1000);
        std::printf("      after the last camera write: grip back after %d ms, trigger after %d\n", 1000 - p.shoulder[0], 1000 - p.shots[1]);
        Check(p.shoulder[0] >= 590 && p.shoulder[0] < 650 && p.shots[1] >= 590, "our thread stands still: grips and triggers come back by themselves");
    }
    {
        Pilot p;
        p.Go(0, 0);
        p.Move(1, p.Spot(1), 300);
        p.grip[1] = 1;
        p.Run(80);  // on its way
        const float way = p.W(1).way;
        p.mode = Mode::Paused;
        p.trigger[0] = 1;
        p.Clear();
        p.Run(5000);
        Check(p.W(1).way == way && p.At(0, 0) && p.shots[0] > 4900 && p.shoulder[1] == 0, "the menu: everything stands still, the triggers are the menu's");
        p.grip[1] = 0;
        p.Run(100);
        p.Clear();
        p.Press(1, 200);
        Check(p.shoulder[1] >= 185 && p.events.empty(), "... and so are the grips, also behind a shoulder");
        p.grip[1] = 1;
        p.Run(100);
        p.mode = Mode::Play;
        p.trigger[0] = 0;
        p.Run(400);
        Check(p.At(1, 1) && p.At(0, 0) && p.Count(Event::Drawn) == 0, "back in play the weapon arrives, and the menu's squeeze draws nothing");
    }
    {
        Pilot p;
        p.Go(0, 0);
        p.mode = Mode::Away;
        p.Clear();
        p.Run(1500);
        Check(p.Held(0) && !p.out.carry.gripTaken[0] && !p.out.withhold[0] && p.events.empty(), "a scene: for everybody both weapons are in the hands");
        p.mode = Mode::Play;
        p.Run(100);
        Check(p.At(0, 0), "a short one: it is where it was");
        p.mode = Mode::Away;
        p.Run(3200);
        p.mode = Mode::Play;
        p.Run(100);
        Check(p.Held(0) && p.events.empty(), "the garage, a loading: both weapons are in the hands again, without a word");
        const uint32_t before = p.out.carry.events;
        p.Go(0, 0);
        Check(p.out.carry.events > before && p.oneByOne, "the count of events goes on");
        p.c.on = false;
        p.Run(50);
        Check(p.Held(0) && !p.out.carry.gripTaken[0] && !p.out.withhold[0], "switched off: in the hand at once");
    }
    {
        // Frames that take their time: one missed, one of a third of a second in the middle of everything.
        Pilot p;
        p.Move(0, p.Spot(0), 300);
        p.grip[0] = 1;
        p.Run(20);
        p.stopped = true;
        p.Run(33);
        p.stopped = false;
        p.Run(20);
        Check(!p.W(0).Held() && p.shoulder[0] == 0, "a missed frame changes nothing");
        p.stopped = true;
        p.Run(330);
        p.stopped = false;
        p.Run(300);
        Check(p.At(0, 0) && p.Count(Event::Stowed) == 1 && p.shoulder[0] == 0, "a frame of a third of a second: it arrives once");
    }
    {
        CarryFlow f;
        Config c;
        c.on = true;
        Input in;
        in.mode = Mode::Play;
        bool sane = true;
        for (float dt : {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), 1e9f}) {
            in.dt = dt;
            const Output o = f.Step(in, c);
            sane = sane && Ready(o.carry, 0) && Ready(o.carry, 1);
        }
        Check(sane, "a nonsense time step moves nothing");
    }
}

void TurnedBack() {
    Pilot p;
    p.c.way = 0.4f;
    p.Move(0, p.Spot(0), 300);
    p.Clear();
    p.Press(0, 120);
    p.Press(0, 250);
    p.Run(400);
    Check(p.Held(0) && p.Said({Event::Drawn}), "squeezed again on its way: it turns back, and says only where it ended");
    std::printf("      the largest step of a weapon on its way: %.2f of it (a step of 16 ms is %.2f)\n", p.jump, 0.016f / 0.4f);
    Check(p.jump < 0.06f, "... from where it was, without a jump");
}

// ---- The magazines at the hips: thumb and grip  -------------------------------------------------------

// Both flows, as carry/Carry.cpp and reload/Reload.cpp run them in one camera write: the holsters first, with what the
// reload said the last time, then the reload with their word.
struct Both : Pilot {
    rh::ReloadFlow reload;
    rh::Config rc;
    rl::Ammo ammo[2];
    std::vector<rl::Flow> said;
    uint32_t rseq = 0, paired[2] = {};
    rh::Output ro;
    bool ask = true;  // reload/Reload.cpp: a weapon that is not in its hand is not read
    bool ours[2] = {};  // ... and the grips it keeps
    float pitch = 0;    // the eyes': down is less than 0
    // `left`, `right`: rounds of 30.
    explicit Both(int left = 30, int right = 0) {
        rc.on = true;
        rc.gripOnly = false;  // `take thumb`, unless a test says otherwise (GripAlone)
        Set(0, left);
        Set(1, right);
        each = [this](Input& in) {
            in.reload = reload.Grips(rc);
            c.hips = rc;
            for (int i = 0; i < 2 && rc.gripOnly; ++i) in.hand[i].rest = in.hand[i].grip == Grip::Pressed;
            if (in.mode == Mode::Away) in.reload.on = false;
            in.pitch = pitch;
        };
        then = [this](const Input& in) {
            rh::Input r;
            r.mode = in.mode;
            r.dt = in.dt;
            r.pitch = in.pitch;
            for (int i = 0; i < 2; ++i) {
                r.hand[i].tracked = in.hand[i].tracked;
                r.hand[i].body = in.hand[i].body;
                r.hand[i].behind = out.behind[i];
                r.hand[i].rest = in.hand[i].rest;
                r.hand[i].grip = rc.gripOnly && in.hand[i].grip == Grip::Pressed;
                r.hand[i].trigger = in.hand[i].trigger;
                r.hand[i].pair = out.pairs[i] != paired[i];
                paired[i] = out.pairs[i];
                r.hand[i].world = rh::At(in.hand[i].body * (r.scale / 100), vr::AxisAngle({1, 0, 0}, -90 * vr::kRad));
                r.ammo[i] = ammo[i];
                // Under the fist, going up into it.
                r.well[i] = rh::At((in.hand[i].body + V3{0, -8, 0}) * (r.scale / 100), vr::AxisAngle({1, 0, 0}, -90 * vr::kRad));
                if (ask && !Ready(out.carry, i)) r.ammo[i].ok = false;
            }
            ro = reload.Step(r, rc);
            for (int i = 0; i < 2 && rc.gripOnly; ++i) ours[i] = in.mode == Mode::Play && (ro.partGrip[i] || (ours[i] && r.hand[i].grip));
            if (rc.gripOnly) th::PublishGrips(ours[0], ours[1], g_clock);
            if (ro.flow.eventSeq != rseq) {
                rseq = ro.flow.eventSeq;
                if (ro.flow.event != rl::Event::None) said.push_back(ro.flow);
                if (ro.flow.event == rl::Event::Seated) {
                    rl::Ammo& a = ammo[static_cast<int>(ro.flow.eventWeapon)];
                    const int all = a.inMagazine + a.reserve;
                    a.inMagazine = std::min(all, a.magazineSize + ro.flow.bonus);
                    a.reserve = all - a.inMagazine;
                }
            }
        };
        Run(300);
        Clean();
    }
    void Set(int i, int rounds) {
        ammo[i] = rl::Ammo{};
        ammo[i].ok = true;
        ammo[i].feed = rl::Feed::Magazine;
        ammo[i].weapon = 10 + i;
        ammo[i].magazineSize = 30;
        ammo[i].inMagazine = rounds;
        ammo[i].reserve = 90;
    }
    void Sword(int i) {
        ammo[i] = rl::Ammo{};
        ammo[i].ok = true;
        ammo[i].feed = rl::Feed::Heat;
        ammo[i].weapon = 20;
    }
    void NoHolsters() { c = Config::ForReloads(rc); }
    bool Quiet(int i) const { return Held(i) && events.empty() && oneByOne; }  // no weapon moved, nothing ticked
    void Clean() {
        said.clear();
        Clear();
    }
    int Of(rl::Event e, int own = -1) const {
        int n = 0;
        for (const rl::Flow& f : said) n += f.event == e && (own < 0 || f.own == (own != 0));
        return n;
    }
    int Took() const { return Of(rl::Event::Grabbed, 0); }
    int Quick() const { return Of(rl::Event::Seated, 1); }
    bool Carries() const { return ro.flow.stage == rl::Stage::InHand; }
    // At `at`, both come down, the grip `order` ms after the thumb, and are held for `ms`.
    void Squeeze(int i, int order, int ms = 700, bool lift = false) {
        const int thumb = std::max(0, -order), close = std::max(0, order);
        for (int k = 0; k < std::max(thumb, close) + ms; ++k) {
            rest[i] = k >= thumb;
            grip[i] = k >= close ? 1.0f : 0.0f;
            Ms();
        }
        grip[i] = 0;
        if (lift) rest[i] = false;
        Run(150);
    }
};

// `take grip`: the grip alone, each millisecond of what the game reads.
void GripAlone() {
    for (int i = 0; i < 2; ++i) {
        const int gun = 1 - i;
        const V3 hip{i ? 23.0f : -23.0f, -45, 6};
        for (int holsters = 0; holsters < 2; ++holsters) {
            const auto begin = [&](Both* p) {
                p->rc.gripOnly = true;
                if (!holsters) p->NoHolsters();
                p->Run(300);
                p->shoulder[0] = p->shoulder[1] = 0;
            };
            {
                Both p(i ? 0 : 30, i ? 30 : 0);  // the other arm's gun is empty
                begin(&p);
                p.Move(i, hip, 300);
                p.Run(200);
                p.grip[i] = 1;
                p.Run(400);
                Check(p.Took() == 1 && p.Carries() && p.shoulder[i] == 0, "a gun empty, a grip at the hip: a magazine at once, and never a missile");
                p.Move(i, p.Ahead(i) + V3{i ? 12.0f : -12.0f, 10, 0}, 300);
                p.Run(300);
                Check(p.shoulder[i] == 0 && p.Quiet(i), "... nor while it is carried, however long");
                p.grip[i] = 0;
                p.Run(300);
                Check(!p.Carries() && p.shoulder[i] == 0, "let go: gone");
                p.grip[i] = 1;
                p.Run(300);
                Check(p.shoulder[i] > 200 && p.Took() == 1, "away from the hip the next grip is the shoulder weapon's, at once");
            }
            {
                Both p(30, 30);
                begin(&p);
                p.Move(i, hip, 300);
                p.grip[i] = 1;
                p.Run(300);
                Check(p.Took() == 0 && p.shoulder[i] > 250, "both guns full: at the hip as well, without a wait");
            }
            {
                Both p(i ? 30 : 0, i ? 0 : 30);  // this arm's own gun is empty
                begin(&p);
                p.Move(i, hip, 300);
                p.grip[i] = 1;
                p.Run(300);
                Check(p.Took() == 0 && p.shoulder[i] > 250, "only this arm's own gun is empty, and not over a magazine: the shoulder weapon's too");
            }
            for (const bool looks : {true, false}) {
                Both p(i ? 0 : 30, i ? 30 : 0);
                begin(&p);
                if (looks) p.pitch = -42;
                p.grip[i] = 1;  // fired ahead of the body, and held while the hand comes down
                p.Run(500);
                const int fired = p.shoulder[i];
                p.Move(i, hip, 300);
                p.Run(300);
                if (looks) Check(fired > 400 && p.Took() == 1 && p.Carries(), "a grip held all the way down to the hip, the eyes there: it takes one as it arrives");
                else Check(p.Took() == 0 && p.shoulder[i] > 1050, "... the eyes ahead: the shoulder weapon goes on firing, down there too");
                (void)gun;
            }
        }
    }
}

void ThumbAndGrip() {
    // The three moments of run65, 2026-12-22, in which a magazine was taken and the sword went into its holster as well.
    // When each came down, and where, off the log; the left hand has the sword, the right a rifle of 30.
    struct Moment {
        const char* what;
        int order;  // ms the grip came after the thumb
        V3 at;
        int rounds;
    };
    const Moment moments[] = {{"13:35:33, the grip 0.24 s before the thumb, the rifle empty", -244, {-20, -46, 16}, 0},
                              {"13:35:39, both at once, the rifle empty", -1, {-25, -45, 12}, 0},
                              {"13:35:45, the thumb 0.03 s before the grip, 25 of 30 in the rifle", 25, {-25, -44, 11}, 25}};
    for (const Moment& m : moments) {
        for (bool holsters : {true, false}) {
            int right = 0, runs = 0;
            for (int headset : {8, 11, 14}) {
                for (int game : {11, 16, 22, 33, 45}) {
                    for (int early = 0; early < 3; ++early) {
                        ++runs;
                        Both b(30, m.rounds);
                        b.Sword(0);
                        if (!holsters) b.NoHolsters();
                        b.headsetMs = headset;
                        b.gameMs = game;
                        b.Move(0, m.at, 300);
                        b.Run(100 + 7 * early);
                        b.Clean();
                        b.Squeeze(0, m.order, 1100);
                        const int took = b.Took();
                        if (m.rounds > 0) {
                            right += b.Quiet(0) && took == 0 && b.shoulder[0] >= 1085;
                            continue;
                        }
                        const bool still = b.Quiet(0) && b.shoulder[0] == 0;
                        b.Move(0, Pilot::Ahead(1) + V3{0, -8, -8}, 400);
                        b.Run(400);
                        right += still && took == 1 && b.Of(rl::Event::Seated) == 1 && b.ammo[1].inMagazine >= 30 && b.Held(0);
                    }
                }
            }
            const std::string what = std::string("run65, ") + m.what + (holsters ? "" : " (holsters off)") +
                                     (m.rounds ? ": no magazine while one is in, so the grip is the shoulder weapon's at once" : ": the magazine and nothing else, and it goes in");
            Check(right == runs, what.c_str());
        }
    }

    // Every order of the two, 72 to 125 Hz, each hand at each hip, a gun in it.
    int took = 0, quick = 0, part = 0, off = 0, both = 0, full = 0, runs = 0;
    for (int order = -240; order <= 400; order += 40) {
        for (int k = 0; k < 4; ++k) {
            const int i = k % 2, side = k / 2;
            auto run = [&](int own, int other, bool holsters) {
                Both b(i ? other : own, i ? own : other);
                if (!holsters) b.NoHolsters();
                b.headsetMs = 8 + (k * 5 + order / 40 + 6) % 7;
                b.gameMs = 11 + (k * 7 + order / 40 + 6) % 23;
                b.Move(i, b.Hip(side, {2, 5, 3}), 300);
                b.Run(60);
                b.Clean();
                b.Squeeze(i, order);
                return b;
            };
            auto still = [&](const Both& b) { return b.Quiet(i) && b.shoulder[i] == 0; };
            auto fires = [&](const Both& b) { return b.Quiet(i) && b.said.empty() && b.shoulder[i] >= 685; };
            ++runs;
            Both b = run(30, 0, true);
            took += still(b) && b.Took() == 1 && b.Quick() == 0 && b.Carries();
            b = run(30, 0, false);
            off += still(b) && b.Took() == 1 && b.Carries();
            part += fires(run(30, 12, true)) && fires(run(30, 12, false));
            full += fires(run(30, 30, true));
            if (order > 240) continue;
            b = run(0, 30, true);
            const bool one = still(b) && b.Quick() == 1 && b.Took() == 0 && b.ammo[i].inMagazine == 30;
            b = run(0, 30, false);
            quick += one && still(b) && b.Quick() == 1;
            b = run(0, 0, true);
            both += still(b) && b.said.size() >= 2 && b.said[0].own && b.said[1].own && b.said[1].event == rl::Event::Seated;
        }
    }
    const int near = runs - 4 * 4;
    std::printf("      %d orders and hips: %d, %d without holsters, %d part-used, %d full; %d of %d its own, %d both out\n", runs, took, off, part, full, quick, near, both);
    Check(took == runs, "a gun in the hand, the other's magazine out, thumb and grip 0.24 s apart either way or more: one magazine, no stow, no missile");
    Check(off == runs, "... without the holsters' file too");
    Check(part == runs && full == runs, "no magazine out: the grip fires the shoulder weapon at once, whatever the thumb does");
    Check(quick == near, "its own magazine out: the quick reload, no stow, no missile, with or without the holsters");
    Check(both == near, "both out: this hand's own first");

    {
        // The thumb rests all the time, as thumbs do, and the arms hang.
        int right = 0, all = 0;
        for (int i = 0; i < 2; ++i) {
            for (int wait : {0, 100, 500, 1500, 3000}) {
                ++all;
                Both b(i ? 30 : 0, i ? 0 : 30);
                b.rest[i] = true;
                b.Run(2000);
                b.Move(i, b.Hip(i, {2, 5, 3}), 300);
                b.Run(wait);
                b.Clean();
                b.Press(i, 400);
                right += b.Quiet(i) && b.Quick() == 1 && b.shoulder[i] == 0;
            }
        }
        Check(right == all, "a thumb that rests all along, the hand at the hip for up to 3 s: the grip reloads");
        // Both guns loaded the quick way in one go.
        Both b(0, 0);
        for (int i = 0; i < 2; ++i) b.Move(i, b.Hip(i, {2, 5, 3}), 300);
        b.Run(1000);
        b.Clean();
        for (int i = 0; i < 2; ++i) b.rest[i] = true, b.grip[i] = 1;
        b.Run(1500);
        Check(b.Quick() == 2 && b.ammo[0].inMagazine == 30 && b.ammo[1].inMagazine == 30 && b.Quiet(0) && b.Quiet(1) && b.shoulder[0] + b.shoulder[1] == 0,
              "both hands at once: both guns are loaded, one after the other, and nothing fires");
    }
    {
        // The grip alone at the hip, from arms that have hung there for a while.
        auto after = [&](int rounds, bool holsters) {
            Both b(30, rounds);
            if (!holsters) b.NoHolsters();
            b.Move(0, b.Hip(0), 300);
            b.Run(3000);
            b.Clean();
            b.grip[0] = 1;
            int ms = 0;
            for (; ms < 900 && !b.shoulder[0]; ++ms) b.Ms();
            return b.Quiet(0) && b.said.empty() ? ms : -1;
        };
        const int full = after(30, true), part = after(12, true), out = after(0, true), plain = after(0, false);
        std::printf("      the grip alone at a hip reaches the game after %d ms, %d with a part-used magazine somewhere, %d with one out (%d without holsters)\n", full, part, out, plain);
        Check(full > 0 && full <= 12 && part > 0 && part <= 12, "the grip alone at a hip: the shoulder weapon's at once");
        Check(out > 250 && out < 350 && plain > 250 && plain < 350, "... while a magazine is out it waits 0.3 s for the thumb, no longer");
        int taps = 0, runs = 0;
        for (int ms : {30, 60, 90, 150, 250}) {
            for (int game : {11, 22, 45}) {
                ++runs;
                Both b(30, 0);
                b.gameMs = game;
                b.Move(0, b.Hip(0), 300);
                b.Run(1000);
                b.Clean();
                b.Press(0, std::max(ms, game + 12));
                b.Run(600);
                taps += b.shoulder[0] >= 60 && b.shoulder[0] <= ms + 150 && b.Quiet(0) && b.said.empty();
            }
        }
        Check(taps == runs, "... and a tap shorter than that still reaches the shoulder weapon, once it is clear that no thumb comes");
        Both b(30, 0);
        b.Move(0, b.Hip(0), 300);
        b.Run(1000);
        b.Clean();
        for (int k = 0; k < 5; ++k) b.Press(0, 100);
        std::printf("      five quick taps of 100 ms with a magazine out: %d ms reach the shoulder weapon\n", b.shoulder[0]);
        Check(b.shoulder[0] >= 385 && b.Quiet(0), "... of quick taps one after another only the first may be lost in the second");
    }
    {
        // Behind the shoulder the thumb means nothing, also where the reload's hip still reaches.
        int right = 0, all = 0;
        for (int rounds : {0, 12, 30}) {
            for (int i = 0; i < 2; ++i) {
                for (int order : {-200, 0, 200}) {
                    ++all;
                    Both b(rounds, rounds);
                    b.Move(i, b.Spot(i), 300);
                    b.Move(i, b.Spot(i, {0, -22, 0}), 200);
                    b.Run(200);
                    b.Clean();
                    b.Squeeze(i, order, 600);
                    right += b.At(i, i) && b.said.empty() && b.shoulder[i] == 0 && rh::HipDistance(b.rc, b.hand[i]) < b.rc.zone;
                }
            }
        }
        Check(right == all, "behind the shoulder, thumb and grip in any order, magazines out or not: the weapon is stowed, no magazine is taken");
        Both b(30, 0);
        b.rest[0] = true;
        b.Run(1000);
        b.Move(0, b.Spot(0), 300);
        b.Move(0, b.Spot(0, {0, -22, 0}), 200);
        b.Run(1000);
        Check(b.said.empty(), "... nor does a thumb that rests take one there");
    }
    {
        Both b;  // it has a magazine
        b.Move(0, b.Hip(0), 300);
        b.rest[0] = true;
        b.Run(200);
        const bool took = b.Carries();
        for (int k = 0; k < 4; ++k) b.Press(0, 250);
        Check(took && b.Carries() && b.Quiet(0) && b.shoulder[0] == 0, "a hand with a magazine fires nothing at the hip, however often it squeezes");
        b.Move(0, b.Spot(0, {-10, 0, 0}), 300);
        for (int k = 0; k < 3; ++k) b.Press(0, 250);
        Check(b.Carries() && b.Held(0) && b.Count(Event::Stowed) == 0 && b.shoulder[0] == 0, "... and stows nothing behind the shoulder");
        b.rest[0] = false;
        b.Run(320);
        const bool dropped = !b.Carries();
        b.Press(0, 100);
        Check(dropped && b.Held(0) && b.shoulder[0] == 0, "... nor just after it let go of one");
        b.Run(700);
        b.Press(0, 250);
        Check(b.At(0, 0), "... a second later it does again");
    }
    {
        Both b;
        b.Move(0, b.Hip(0), 300);
        b.rest[0] = true;
        b.Run(200);
        b.Move(0, b.Hip(0, {0, 5, 60}), 150);
        b.Clear();
        b.Press(0, 100);
        const bool holding = b.shoulder[0] == 0 && b.Carries();
        b.Run(400);
        b.Press(0, 200);
        Check(holding && b.shoulder[0] >= 185 && b.Carries(), "carried off: the grip that closes at once only holds it; half a second later it fires the shoulder weapon");
    }
    {
        Both a(30, 12);
        a.NoHolsters();
        for (int k = 0; k < 5; ++k) a.Go(0, 0);
        Check(a.Held(0) && a.events.empty() && !a.out.withhold[0] && a.shoulder[0] >= 5 * 235, "holsters off: behind the shoulder the grip fires, nothing is ever stowed or ticked");
    }
    {
        // Lost in the middle of it.
        Both b;
        b.Move(0, b.Hip(0), 300);
        b.grip[0] = 1;
        b.Run(120);
        b.there[0] = false;
        b.Run(400);
        b.there[0] = true;
        b.Run(400);
        Check(b.Quiet(0) && b.shoulder[0] == 0, "the controller gone while the grip waits for its thumb: nothing");
        Both m;
        m.Move(0, m.Hip(0), 300);
        m.grip[0] = 1;
        m.Run(120);
        m.mode = Mode::Paused;
        m.Run(300);
        const bool quiet = m.shoulder[0] == 0;
        m.grip[0] = 0;
        m.Run(100);
        m.Press(0, 200);
        Check(quiet && m.shoulder[0] >= 185 && m.Held(0), "a menu meanwhile: that squeeze is nobody's, the next is the menu's");
        // The headset loses the hand at the hip, for as long as it likes: it is held there (reload/HipPlace.h).
        Both h(0, 30);
        h.Move(0, h.Hip(0, {2, 5, 3}), 300);
        h.sees[0] = false;
        h.drift[0] = {-35, -12, 0};
        h.Run(5000);
        h.Clean();
        h.Squeeze(0, -100, 900);
        Check(h.Quick() == 1 && h.shoulder[0] == 0 && h.Quiet(0), "out of the cameras' sight at the hip for 5 s: the quick reload works all the same");
    }
    {
        // The magazine is for the other arm's weapon; that one goes into its holster meanwhile.
        Both b;
        b.Move(0, b.Hip(0), 300);
        b.rest[0] = true;
        b.Run(200);
        b.Go(1, 1);
        b.Run(700);
        Check(b.At(1, 1) && !b.Carries() && b.said.back().event == rl::Event::Dropped, "its weapon stowed, a magazine is let go");
        b.rest[0] = false;
        b.Run(300);
        b.said.clear();
        b.rest[0] = true;
        b.Run(300);
        Check(b.said.empty() && b.Count(Event::Drawn) == 0, "a stowed weapon takes no magazine, and the thumb moves no weapon");
        b.rest[0] = false;
        b.Run(300);
        b.Go(1, 1);
        b.rest[0] = true;
        b.Run(400);
        Check(b.Held(1) && b.Carries(), "drawn again, it takes one");
    }
}

// Two hands, thumbs and grips at random, both flows: no squeeze does two things, and each place has its own.
void AnyReload() {
    int squeezes = 0, twice = 0, wrong = 0, took = 0, quick = 0, stowed = 0, missiles = 0;
    for (int game = 0; game < 20; ++game) {
        std::mt19937 rng(100 + game);
        auto r = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); };
        Both b(20, 20);
        if (game % 4 == 3) b.NoHolsters();
        b.headsetMs = 8 + game % 7;
        b.gameMs = 11 + (game * 5) % 34;
        struct Now {
            bool down = false, behind = false;
            Place place = Place::Hand;
            int fired = 0;
            uint32_t pairs = 0;
        } now[2];
        auto reloads = b.then;
        b.then = [&](const Input& in) {
            for (int i = 0; i < 2; ++i) {
                Now& n = now[i];
                if (!n.down && in.hand[i].grip == Grip::Pressed) {
                    n = {true, b.out.behind[i], n.place, b.shoulder[i], n.pairs};
                    ++squeezes;
                }
                if (n.down && in.hand[i].grip == Grip::Open) {
                    const bool moved = b.W(i).place != n.place, paired = b.out.pairs[i] != n.pairs, fired = b.shoulder[i] > n.fired;
                    twice += moved + paired + fired > 1;
                    wrong += (moved && !n.behind) || (paired && n.behind);
                    stowed += moved && n.place == Place::Hand;
                    missiles += fired;
                    n.down = false;
                }
                if (!n.down) {
                    n.place = b.W(i).place;
                    n.pairs = b.out.pairs[i];
                }
            }
            reloads(in);
        };
        for (int n = 0; n < 1500; ++n) {
            const int i = r(0, 1) < 0.5f ? 0 : 1;
            const float what = r(0, 1);
            if (what < 0.2f) b.Move(i, b.Hip(r(0, 1) < 0.7f ? i : 1 - i, {r(-15, 15), r(-15, 15), r(-8, 8)}), static_cast<int>(r(60, 300)));
            else if (what < 0.3f) b.Move(i, b.Spot(i, {r(-12, 12), r(-15, 12), r(-8, 8)}), static_cast<int>(r(60, 300)));
            else if (what < 0.45f) b.Move(i, Pilot::Ahead(r(0, 1) < 0.5f ? i : 1 - i) + V3{0, r(-12, 0), 0}, static_cast<int>(r(60, 300)));
            else if (what < 0.65f) b.grip[i] = b.grip[i] > 0 ? 0.0f : 1.0f;
            else if (what < 0.85f) b.rest[i] = !b.rest[i];
            else if (what < 0.93f) b.Squeeze(i, static_cast<int>(r(-300, 300)), 300, r(0, 1) < 0.7f);
            else b.ammo[i].inMagazine = r(0, 1) < 0.7f ? 0 : 12;
            if (r(0, 1) < 0.05f) b.tracked[i] = false;
            b.Run(static_cast<int>(r(5, 90)));
            b.tracked[0] = b.tracked[1] = true;
            if (r(0, 1) < 0.1f) b.sees[i] = !b.sees[i];
        }
        took += b.Took();
        quick += b.Quick();
    }
    std::printf("      %d squeezes: %d magazines taken, %d quick reloads, %d stowed, %d at the shoulder\n", squeezes, took, quick, stowed, missiles);
    Check(twice == 0, "random play with both: no squeeze does two things");
    Check(wrong == 0, "... none at a hip moves a weapon, none behind a shoulder takes a magazine");
    Check(took > 50 && quick > 30 && stowed > 50 && missiles > 50, "... and each of them happens");
}

// Where a pilot of 175 cm has the hands, by the headset alone (xr poses in metres, LOCAL).
void Postures() {
    const Config c;
    rh::BodyFrame body;
    rv::stereo::Pose head;
    auto stand = [&](float yaw, float pitch, V3 at) {
        head.q = vr::QMul(vr::AxisAngle({0, 1, 0}, yaw), vr::AxisAngle({1, 0, 0}, pitch));
        const V3 neck = at + V3{0, 1.638f - 0.147f, 0.105f};
        const V3 eye = neck - vr::Rot(head.q, {0, -0.147f, 0.105f});
        head.p = {eye.x, eye.y, eye.z};
    };
    stand(0, 0, {});
    body.Step(head, 0.011f);
    struct Case {
        const char* what;
        V3 floor;  // x right, y up from the floor, z ahead of the neck; metres
        bool behind;
    };
    const Case cases[] = {
        {"run69, beside the neck and a bit above it", {0.16f, 1.64f, 0.00f}, true},
        {"over the shoulder, as for a quiver", {0.16f, 1.55f, -0.16f}, true},
        {"the hand on its own shoulder blade", {0.14f, 1.45f, -0.14f}, true},
        {"held high behind the head", {0.10f, 1.80f, -0.10f}, true},
        {"both arms held out to aim", {0.18f, 1.25f, 0.45f}, false},
        {"the stock at the shoulder, the grip at the chest", {0.15f, 1.40f, 0.15f}, false},
        {"sights at the eye", {0.06f, 1.58f, 0.25f}, false},
        {"run69, elbows bent at rest", {0.18f, 1.36f, 0.13f}, false},
        {"elbows bent, guns at the waist", {0.22f, 1.00f, 0.28f}, false},
        {"a hand on the hip", {0.22f, 0.99f, -0.03f}, false},
        {"the arm hanging straight down", {0.25f, 0.756f, 0.05f}, false},
        {"the arm hanging a little behind", {0.26f, 0.80f, -0.10f}, false},
    };
    bool right = true;
    for (const Case& k : cases) {
        const V3 cm = body.In({k.floor.x, k.floor.y, 0.105f - k.floor.z});
        const bool there = ShortOfCm(c, cm, 1) <= 0;
        std::printf("      %-50s %3.0f cm from the holster, %3.0f from the hip, %3.0f ahead: %s\n", k.what, HolsterCm(c, cm, 1), rh::HipDistance(c.hips, cm), cm.z, there ? "behind the shoulder" : "not");
        right = right && there == k.behind;
    }
    Check(right, "what counts as behind the shoulder, and what does not");
    // Looking down, nodding, and turning round with a hand behind the shoulder.
    float most = 0;
    for (int k = 0; k <= 200; ++k) {
        const float turn = 2.6f * rh::SmoothStep(k / 150.0f), pitch = -0.9f * rh::SmoothStep(k / 60.0f);
        const V3 at{0.4f * k / 200, 0, -0.3f * k / 200};
        stand(turn, pitch, at);
        body.Step(head, 0.011f);
        const V3 there = V3{0, 0, 0.105f} + at + vr::Rot(vr::AxisAngle({0, 1, 0}, turn), V3{0.17f, 1.631f, 0.04f});
        most = std::max(most, HolsterCm(c, body.In({there.x, there.y, there.z}), 1));
    }
    std::printf("      turning round and looking down with a hand behind the shoulder: at most %.0f cm off it\n", most);
    Check(most < c.zone, "a hand kept behind the shoulder stays in reach while the pilot turns, walks and looks down");
}

void AnyPlay() {
    // Random hands, grips, controllers lost and found, menus: never stuck, never two in one holster, never a grip kept for good.
    std::mt19937 rng(7);
    auto r = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); };
    bool sane = true, sameHolster = false;
    Pilot p;
    p.c.cross = true;
    for (int n = 0; n < 6000; ++n) {
        const int i = r(0, 1) < 0.5f ? 0 : 1;
        const float what = r(0, 1);
        if (what < 0.35f) p.Move(i, p.Spot(r(0, 1) < 0.7f ? i : 1 - i, {r(-15, 15), r(-15, 15), r(-8, 8)}), static_cast<int>(r(60, 300)));
        else if (what < 0.5f) p.Move(i, Pilot::Ahead(i), static_cast<int>(r(60, 300)));
        else if (what < 0.8f) p.grip[i] = p.grip[i] > 0 ? 0.0f : r(0.3f, 1.0f);
        else if (what < 0.86f) p.trigger[i] = p.trigger[i] > 0 ? 0.0f : 1.0f;
        else if (what < 0.92f) p.tracked[i] = !p.tracked[i];
        else if (what < 0.94f) p.sees[i] = !p.sees[i];
        else if (what < 0.95f) p.there[i] = !p.there[i];
        else if (what < 0.97f) p.mode = p.mode == Mode::Play ? Mode::Paused : Mode::Play;
        if (r(0, 1) < 0.3f) {  // what is lost is soon found again, and no trigger is held for long
            p.mode = Mode::Play;
            for (int k = 0; k < 2; ++k) {
                p.tracked[k] = p.there[k] = p.sees[k] = true;
                p.trigger[k] = 0;
            }
        }
        p.Run(static_cast<int>(r(5, 120)));
        const Carry& c = p.out.carry;
        for (const Weapon& w : c.weapon) sane = sane && w.way >= 0 && w.way <= 1 && w.side < 2 && w.from < 2;
        sameHolster = sameHolster || (!c.weapon[0].Held() && !c.weapon[1].Held() && c.weapon[0].side == c.weapon[1].side);
    }
    const int stowed = p.Count(Event::Stowed), drawn = p.Count(Event::Drawn), refused = p.Count(Event::Refused);
    std::printf("      %d stowed, %d drawn, %d refused\n", stowed, drawn, refused);
    Check(sane && !sameHolster && p.oneByOne && p.jump < 0.2f, "random play: never two weapons in one holster, every event by itself, no jumps");
    Check(stowed > 20 && drawn > 20 && refused > 5, "... and it goes both ways");
    p.mode = Mode::Play;
    for (int i = 0; i < 2; ++i) {
        p.grip[i] = p.trigger[i] = 0;
        p.tracked[i] = p.there[i] = p.sees[i] = true;
        p.Move(i, Pilot::Ahead(i), 200);
    }
    p.Run(500);
    p.Clear();
    p.grip[0] = p.grip[1] = 1;
    p.Run(200);
    Check(p.shoulder[0] >= 185 && p.shoulder[1] >= 185, "... after it the grips are the shoulders' again");
    p.grip[0] = p.grip[1] = 0;
    p.Run(100);
    for (int i = 0; i < 2; ++i)
        for (int side = 0; side < 2; ++side)
            if (!p.Held(i)) p.Go(i, side);
    Check(p.Held(0) && p.Held(1), "... and both weapons come back to the hands");
}

}  // namespace

int main() {
    Words();
    StowAndDraw();
    NothingLeaks();
    TheShouldersGrip();
    ByAccident();
    ThePilotsReaches();
    RelaxedArms();
    AimingHands();
    Refusals();
    BothAtOnce();
    Tracking();
    LostOnTheWay();
    Triggers();
    LettingGo();
    TurnedBack();
    ThumbAndGrip();
    GripAlone();
    AnyReload();
    Postures();
    AnyPlay();
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
