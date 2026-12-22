// Holsters at the hips, the hands (src/carry/CarryFlow.h, CarryConfig.h, src/input/HolsterHold.h, docs/HOLSTERS.md): a grip
// at a hip stows and draws and never reaches the shoulder weapon, whenever the game happens to read the pad; a grip from
// elsewhere always does and never stows; lost hands and controllers, both hands at once, a menu, a scene, long frames; and
// a magazine taken by the same hand at the same hip (src/reload/ReloadFlow.h, both flows together): thumb and grip in every
// order, the three moments of run65 that stowed the sword as well, and random play in which no squeeze does two things. Run:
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
#include "reload/ReloadFlow.h"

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
        Run(300);
        Clear();
    }
    static V3 Ahead(int i) { return {i ? 15.0f : -15.0f, -25, 40}; }
    V3 Hip(int side, V3 off = {}) const {
        return V3{(side ? 1 : -1) * c.place.hipOut, -rh::HipDown(c.place), -c.place.hipBack} + off;
    }
    void Clear() {
        events.clear();
        at.clear();
        whys.clear();
        shoulder[0] = shoulder[1] = shots[0] = shots[1] = 0;
        jump = 0;
    }
    static float Share(const Weapon& w) {  // 0 in the hand, 1 at the hip
        return w.Held() ? 1 - w.way : w.way;
    }
    void Camera() {
        Input in;
        in.mode = mode;
        in.dt = sinceGame;
        sinceGame = 0;
        for (int i = 0; i < 2; ++i) {
            in.hand[i].tracked = tracked[i];
            if (tracked[i]) in.hand[i].body = hand[i];
            in.hand[i].grip = touch[i];
            in.hand[i].trigger = there[i] && trigger[i] > pm::kPressAt;
            in.hand[i].rest = felt[i];
        }
        const Weapon was[2] = {out.carry.weapon[0], out.carry.weapon[1]};
        if (each) each(in);
        out = flow.Step(in, c);
        hh::Publish(out.carry.gripTaken, out.withhold, g_clock);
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
    // To a hip, a squeeze there, back ahead.
    void Go(int i, int side) {
        Move(i, Hip(side, {2, 5, 3}), 350);
        Press(i, 250);
        Move(i, Ahead(i), 350);
    }
    const Weapon& W(int i) const { return out.carry.weapon[i]; }
    bool Held(int i) const { return W(i).Held() && W(i).side == i && W(i).way >= 1; }
    bool At(int i, int hip) const { return !W(i).Held() && W(i).side == hip && W(i).way >= 1; }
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
    Check(p.config.on && !p.config.sim && p.config.cross && p.config.withhold && p.errors.empty() && p.config.way == 0.2f,
          "an empty file: on, either hip, 0.2 s on the way");
    Check(Has(p.notes, "within 45 cm of either hip, at most 30 ahead") && !Has(p.notes, "too soon") && Has(p.notes, "withheld"), "the notes say what is in force");
    p = ParseConfig("sim\r\nzone_size 30   # wider\nzone_front=12\nway 0.25\nsides own\nguard 0\nslow 300\nhip 22 50 8\nwithhold off\nhint off\nband 5\nearly 0.1\nstay 2\nnearer 9\nacross 12\n");
    Check(p.config.sim && p.config.place.zone == 30 && p.config.place.front == 12 && p.config.way == 0.25f && !p.config.cross &&
              p.config.guard == 0 && p.config.slow == 300 && p.config.place.hipOut == 22 && p.config.place.hipDown == 50 &&
              p.config.place.hipBack == 8 && !p.config.withhold && !p.config.hint && p.config.band == 5 && p.config.early == 0.1f &&
              p.config.stay == 2 && p.config.nearer == 9 && p.config.across == 12 && Has(p.notes, "0.1 s too soon") &&
              p.errors.empty() && p.others.empty(),
          "every kind of word is taken");
    p = ParseConfig("way slow\nsides both\nsound 0.4\nhip 1\nsim maybe\n");
    Check(Has(p.errors, "line 1: way takes a number from 0 to 2") && Has(p.errors, "line 2: sides") && Has(p.errors, "line 4: hip") &&
              Has(p.errors, "line 5: sim takes on or off") && p.others == "sound" && p.config.way == 0.2f && p.config.cross,
          "a wrong value keeps the default and names its line; another part's word is named");
    Check(!ParseConfig("off\n").config.on && !ParseConfig("holsters off").config.on, "`off` in the file is off");
    rh::Config r;
    Config c;
    Check(rh::HipDown(c.place) == rh::HipDown(r) && c.place.hipOut == r.hipOut && c.place.hipBack == r.hipBack,
          "the hips are the magazines' own");
}

void StowAndDraw() {
    for (int i = 0; i < 2; ++i) {
        for (int side = 0; side < 2; ++side) {
            Pilot p;
            p.Move(i, p.Hip(side, {2, 5, 3}), 350);
            p.Run(300);
            Check(p.Only(Event::Near) && p.events.size() <= (i == side ? 1u : 2u) && p.at.back().eventWeapon == i && p.at.back().eventSide == side && p.at.back().eventHand == i,
                  "a hand that comes to a hip feels one tick there");
            p.Clear();
            p.grip[i] = 1;
            p.Run(60);
            Check(!p.W(i).Held() && p.W(i).side == side && p.W(i).from == i && p.W(i).way > 0 && p.W(i).way < 1 && p.events.empty() &&
                      !Ready(p.out.carry, i),
                  "the squeeze sends the weapon on its way to that hip");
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
                p.Move(0, p.Hip(0, {0, 4, 2}), 250);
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
    Check(leaked == 0, "at every moment of the frame: the game never sees a grip squeezed at a hip");
    Check(missed == 0, "... and none is missed");

    // Squeezed on the way, at every moment of a brisk reach (0.3 s): stowed, or the game's; never both, never neither.
    int both = 0, neither = 0, stowed = 0, all = 0;
    for (int when = 0; when < 420; when += 3) {
        Pilot p;
        for (int k = 1; k <= 600; ++k) {
            p.hand[1] = vr::Lerp(Pilot::Ahead(1), p.Hip(1), rh::SmoothStep(k / 300.0f));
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
    Check(both == 0 && neither == 0, "a squeeze on the way to the hip is the holster's or the shoulder's, never both, never lost");
    Check(stowed > all / 2 && stowed < all, "... the holster's from just outside on, the shoulder's before that");
}

void TheShouldersGrip() {
    {
        Pilot p;
        p.Press(0, 300);
        Check(p.shoulder[0] >= 280 && p.events.empty() && p.Held(0), "a grip squeezed ahead fires the shoulder weapon as before");
    }
    {
        Pilot p;
        p.grip[0] = 1;
        p.Run(200);
        p.Clear();
        p.Move(0, p.Hip(0), 400);
        p.Run(600);
        Check(p.shoulder[0] == 1000 && p.Held(0) && p.events.empty(), "carried to the hip it goes on firing and stows nothing");
        Check(p.whys == std::vector<Why>{Why::CarriedIn}, "... and the log says why, once");
        p.grip[0] = 0;
        p.Run(100);
        p.Clear();
        p.Run(400);
        p.Press(0, 250);
        Check(p.Held(0) && p.shoulder[0] >= 235 && p.events.empty() && p.whys == std::vector<Why>{Why::Stayed},
              "opened and squeezed again there: still the shoulder's, for the hand did not come there open");
        p.Move(0, p.Hip(0, {0, 12, 0}), 200);
        p.Run(400);
        p.Clear();
        p.Move(0, p.Hip(0), 200);
        p.Press(0, 250);
        Check(p.At(0, 0) && p.shoulder[0] == 0 && p.events[0] == Event::Near, "lifted a hand's width and put back it has come: a tick, and it stows");
    }
    {
        Pilot p;
        p.Move(0, p.Hip(0), 350);
        p.Clear();
        p.grip[0] = 1;
        p.Run(100);
        p.Move(0, Pilot::Ahead(0), 200);
        p.Run(1500);
        Check(p.At(0, 0) && p.shoulder[0] == 0 && p.out.carry.gripTaken[0], "still squeezed far from the hip, it is not the shoulder's");
        p.grip[0] = 0;
        p.Run(60);
        Check(!p.out.carry.gripTaken[0], "opened, it is free");
        p.Press(0, 200);
        Check(p.shoulder[0] >= 180, "... and fires the shoulder weapon again");
    }
    {
        // A hand that hangs just outside and stays there: the shoulder's, one step late.
        Pilot p;
        p.Move(0, {-20, -110, 40}, 200);
        p.Move(0, p.Hip(0, {0, -p.c.place.zone - 5, 0}), 400);
        p.Run(300);
        p.Clear();
        Pilot q = p;
        p.Press(0, 120);
        std::printf("      just outside the zone: %d of 120 ms reach the game\n", p.shoulder[0]);
        Check(p.Held(0) && p.shoulder[0] >= 100 && p.shoulder[0] <= 135, "just outside and not coming nearer: a tap still reaches the shoulder weapon");
        p.grip[0] = 1;
        p.Run(100);
        p.Move(0, p.Hip(0), 200);
        p.Run(300);
        Check(p.Held(0) && p.shoulder[0] > 600, "... and is not taken back when the hand goes to the hip after all");
        // `early`: Genkō's hands closed before they arrived.
        q.c.early = 0.2f;
        q.Run(50);
        q.Clear();
        q.Press(0, 120);
        Check(q.Held(0) && q.shoulder[0] >= 85 && q.shoulder[0] <= 135, "with `early` a tap there reaches it one step late");
        q.Run(300);
        q.Clear();
        for (int k = 1; k <= 300; ++k) {
            q.hand[0] = vr::Lerp(q.Hip(0, {0, -q.c.place.zone - 5, 0}), q.Hip(0), rh::SmoothStep(k / 300.0f));
            if (k == 40) q.grip[0] = 1;
            q.Ms();
        }
        q.Run(200);
        Check(q.At(0, 0) && q.shoulder[0] == 0, "... and one just before the hand arrives stows");
    }
    {
        Pilot p;
        p.hand[0] = p.Hip(0, {0, 0, p.c.place.front + p.c.place.hipBack + p.c.band + 3});
        p.Run(300);
        p.Clear();
        p.Press(0, 200);
        Check(p.Held(0) && p.shoulder[0] >= 185, "a hand ahead of the body at the hip's height: the shoulder's at once");
    }
    {
        Pilot p;
        p.c.cross = false;
        p.Move(0, p.Hip(1), 400);
        p.Clear();
        p.Press(0, 200);
        Check(p.Held(0) && p.shoulder[0] >= 185 && p.events.empty(), "`sides own`: the other hip is nothing to that hand");
        p.Go(0, 0);
        Check(p.At(0, 0), "... its own is");
    }
}

void ByAccident() {
    {
        Pilot p;
        p.Move(1, p.Hip(1), 350);
        p.trigger[1] = 1;
        p.Run(200);
        p.Clear();
        p.Press(1, 200);
        Check(p.Held(1) && p.shoulder[1] > 165 && p.Count(Event::Stowed) == 0 && !p.whys.empty() && p.whys[0] == Why::Firing,
              "firing from the hip: the grip fires the shoulder too, the gun stays in the hand");
        p.trigger[1] = 0;
        p.Run(100);
        p.Press(1, 100);
        Check(p.Held(1), "... also just after the last shot");
        p.Run(300);
        p.Press(1, 250);
        Check(p.At(1, 1), "a moment later it stows");
        p.Move(1, Pilot::Ahead(1), 300);
        p.Go(1, 1);
        p.Move(1, p.Hip(1), 300);
        p.trigger[1] = 1;
        p.Run(2500);
        p.trigger[1] = 0;
        p.Run(500);
        p.Clear();
        p.Press(1, 250);
        Check(p.Held(1) && p.shoulder[1] >= 235 && p.events.empty(), "a gun that has been firing at the hip for a while stays: the grip is the shoulder's");
        p.Run(400);
        p.Move(1, Pilot::Ahead(1), 300);
        p.Go(1, 1);
        p.Move(1, p.Hip(1), 300);
        p.Clear();
        p.trigger[1] = 1;
        p.Run(50);
        p.Press(1, 250);
        Check(p.Held(1) && p.shoulder[1] == 0, "an empty hand draws whatever its trigger does");
    }
    {
        // A blade swung past the hip at some 9 m/s with the grip squeezed there.
        Pilot p;
        p.Move(0, {-70, 0, 0}, 300);
        p.Clear();
        const V3 from = p.hand[0], to = p.Hip(0) * 2 - from;
        for (int k = 1; k <= 160; ++k) {
            p.hand[0] = vr::Lerp(from, to, k / 160.0f);
            if (k == 70) p.grip[0] = 1;
            p.Ms();
        }
        p.Run(100);
        Check(p.Held(0) && p.Count(Event::Stowed) == 0 && p.shoulder[0] > 100, "a swing past the hip stows nothing");
        // A quick but ordinary reach, squeezed as the hand gets there.
        Pilot q;
        for (int k = 1; k <= 600; ++k) {
            q.hand[0] = vr::Lerp(Pilot::Ahead(0), q.Hip(0), rh::SmoothStep(k / 220.0f));
            if (k == 200) q.grip[0] = 1;
            q.Ms();
        }
        Check(q.At(0, 0) && q.shoulder[0] == 0, "a reach of 0.22 s does");
    }
}

// run64: where the pilot's hands were in a fight, and what they did there with the shoulder weapons.
void InAFight() {
    std::mt19937 rng(64);
    auto r = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); };
    const V3 rest[2] = {{-14, -45, 34}, {22, -37, 29}};
    {
        // Guns at rest, moving a little, the grips tapped again and again.
        Pilot p;
        for (int i = 0; i < 2; ++i) p.Move(i, rest[i], 400);
        p.Run(2500);
        p.Clear();
        int taps = 0, pressed = 0, in = 0, all = 0;
        for (int n = 0; n < 400; ++n) {
            const int i = r(0, 1) < 0.5f ? 0 : 1;
            p.Move(i, rest[i] + V3{r(-3, 3), r(-2, 2), r(-2, 2)}, static_cast<int>(r(80, 300)));
            if (r(0, 1) < 0.6f) {
                p.Press(i, 120);
                pressed += 120;
                ++taps;
            }
            const V3 b = p.hand[1];
            in += HipCm(p.c, b, 1) <= p.c.place.zone && b.z <= p.c.place.front;
            ++all;
        }
        const int got = p.shoulder[0] + p.shoulder[1];
        std::printf("      guns at rest: %d taps of %d ms, %d ms reach the shoulders; the right hand was in the zone %d%% of the time; %d stowed\n", taps, 120, got, in * 100 / all, p.Count(Event::Stowed));
        Check(p.Held(0) && p.Held(1) && p.events.empty() && got > pressed * 95 / 100 && in * 2 > all, "guns held within the hips' zone: every grip fires its shoulder, nothing is stowed");
    }
    {
        // Aiming, lowering the gun to rest, and a tap some time after it.
        int stowed[2] = {}, both = 0, neither = 0;
        const int kTries = 60;
        for (int late = 0; late < 2; ++late) {
            for (int n = 0; n < kTries; ++n) {
                Pilot p;
                const int i = n & 1;
                p.Move(i, {i ? 10.0f : -10.0f, -15, 55}, 300);
                p.Run(500);
                p.Clear();
                p.Move(i, rest[i] + V3{r(-3, 3), r(-3, 3), r(-3, 3)}, static_cast<int>(r(200, 500)));
                p.Run(static_cast<int>(late ? r(1600, 3000) : r(0, 1300)));
                p.Press(i, 120);
                p.Run(300);
                const bool in = p.At(i, i);
                stowed[late] += in;
                both += in && p.shoulder[i] > 0;
                neither += !in && !p.shoulder[i];
            }
        }
        std::printf("      gun lowered from aiming, then a tap: within 1.3 s %d of %d stow it, after 1.6 s %d\n", stowed[0], kTries, stowed[1]);
        Check(both == 0 && neither == 0 && stowed[1] == 0 && stowed[0] < kTries * 2 / 3, "a gun lowered to rest is only stowed by a grip soon after, never later");
    }
    {
        // The hands tried for the hips from there, and got this near.
        Pilot p;
        for (int i = 0; i < 2; ++i) p.Move(i, rest[i], 300);
        p.Run(3000);
        p.Clear();
        p.Move(0, {-20, -50, 20}, 400);
        p.Press(0, 250);
        p.Move(1, {24, -46, 18}, 400);
        p.Press(1, 250);
        std::printf("      reaching no nearer than %.0f and %.0f cm\n", HipCm(p.c, p.hand[0], 0), HipCm(p.c, p.hand[1], 1));
        Check(p.At(0, 0) && p.At(1, 1) && p.shoulder[0] + p.shoulder[1] == 0 && p.Count(Event::Near) == 2, "from rest towards the hips, as near as they got in run64: a tick each, and stowed");
        p.Run(5000);
        p.Clear();
        p.Press(0, 250);
        Check(p.Held(0) && p.shoulder[0] == 0, "an empty hand may wait at the hip as long as it likes, and still draws");
    }
    {
        // An empty hand held ahead fires its shoulder weapon.
        Pilot p;
        p.Go(1, 1);
        p.Move(1, rest[1], 300);
        p.Run(1700);
        p.Clear();
        p.Press(1, 200);
        Check(p.At(1, 1) && p.shoulder[1] >= 185, "an empty hand back at rest: the grip is the shoulder's");
    }
    {
        // The shoulder weapon tapped quickly while the hand comes down.
        Pilot p;
        p.Press(0, 150);
        p.Run(10);
        p.Clear();
        p.Move(0, p.Hip(0), 120);
        p.Press(0, 150);
        Check(p.Held(0) && p.shoulder[0] >= 135 && p.whys == std::vector<Why>{Why::Firing}, "a second tap just after the first is the shoulder's too, wherever the hand got to");
    }
    {
        // A hand that shakes, or crosses over a little: its own hip.
        Pilot p;
        p.Move(1, {-6, -48, 10}, 400);
        p.Press(1, 250);
        Check(p.At(1, 1), "a hand a little past the middle is still at its own hip");
    }
}

void Refusals() {
    Pilot p;
    p.Go(0, 1);  // across
    Check(p.At(0, 1) && p.Held(1), "the left weapon goes to the right hip");
    p.Clear();
    p.Go(1, 1);
    Check(p.Said({Event::Refused}) && p.Held(1) && p.At(0, 1) && p.shoulder[1] == 0 && p.whys == std::vector<Why>{Why::Taken},
          "the right weapon is refused there: taken, and the shoulder does not fire for it");
    p.Clear();
    p.Go(0, 0);
    Check(p.Said({Event::Refused}) && p.At(0, 1) && p.whys == std::vector<Why>{Why::NothingHere} && p.at[0].eventHand == 0,
          "the empty left hand finds nothing at the left hip");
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
                for (int i = 0; i < 2; ++i) p.hand[i] = vr::Lerp(Pilot::Ahead(i), p.Hip(i, {0, 3, 2}), rh::SmoothStep(down ? k / 300.0f : 1 - k / 300.0f));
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
    // Both to one hip in the same moment: one gets it.
    Pilot p;
    p.Move(0, p.Hip(1, {-4, 3, 2}), 300);
    p.Move(1, p.Hip(1, {4, 3, 2}), 300);
    p.Clear();
    p.grip[0] = p.grip[1] = 1;
    p.Run(300);
    Check(p.Count(Event::Stowed) == 1 && p.Count(Event::Refused) == 1 && p.At(0, 1) && p.Held(1), "both at one hip: one weapon goes in, the other stays in its hand");
}

void Tracking() {
    {
        Pilot p;
        p.Go(0, 0);
        p.Clear();
        p.Move(0, p.Hip(0), 300);
        p.tracked[0] = false;
        p.Run(400);
        p.Press(0, 250);
        Check(p.Held(0) && p.shoulder[0] == 0, "the headset loses the hand at the hip: a squeeze within a second still draws");
        p.Run(300);
        p.Press(0, 250);
        Check(p.Held(0) && p.shoulder[0] >= 230, "... later nobody knows where the hand is: the shoulder's");
        p.tracked[0] = true;
        p.Run(1600);
        p.Press(0, 250);
        Check(p.Held(0), "seen again there, it did not come: still the shoulder's");
        p.Run(400);
        p.Move(0, Pilot::Ahead(0), 300);
        p.Go(0, 0);
        Check(p.At(0, 0), "away and back it stows");
    }
    {
        Pilot p;
        p.Go(0, 0);
        p.Clear();
        for (int k = 0; k < 40; ++k) {
            p.tracked[0] = k % 2;
            p.tracked[1] = k % 3 == 0;
            p.Move(0, k % 4 < 2 ? p.Hip(0) : Pilot::Ahead(0), 90);
            p.Move(1, k % 4 < 2 ? p.Hip(1) : Pilot::Ahead(1), 60);
        }
        p.Run(3000);
        Check(p.At(0, 0) && p.Held(1) && p.Count(Event::Stowed) + p.Count(Event::Drawn) + p.Count(Event::Refused) == 0,
              "hands that come and go without a squeeze move nothing");
    }
    {
        // A controller that sleeps with its grip held, and wakes with it held.
        Pilot p;
        p.Move(0, p.Hip(0), 300);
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
        q.Move(0, q.Hip(0), 300);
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
    p.Move(0, p.Hip(0), 300);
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
        hh::Publish(none, trig, g_clock);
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
        p.Move(0, p.Hip(0), 300);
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
        p.Move(1, p.Hip(1), 300);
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
        Check(p.shoulder[1] >= 185 && p.events.empty(), "... and so are the grips, also at a hip");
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
        p.Move(0, p.Hip(0), 300);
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
    p.Move(0, p.Hip(0), 300);
    p.Clear();
    p.Press(0, 120);
    p.Press(0, 250);
    p.Run(400);
    Check(p.Held(0) && p.Said({Event::Drawn}), "squeezed again on its way: it turns back, and says only where it ended");
    std::printf("      the largest step of a weapon on its way: %.2f of it (a step of 16 ms is %.2f)\n", p.jump, 0.016f / 0.4f);
    Check(p.jump < 0.06f, "... from where it was, without a jump");
}

// ---- The same hand at the same hip with its thumb and its grip -------------------------------------------------------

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
    // `left`, `right`: rounds of 30.
    explicit Both(int left = 30, int right = 0) {
        rc.on = true;
        Set(0, left);
        Set(1, right);
        each = [this](Input& in) {
            in.reload = reload.Grips(rc);
            if (in.mode == Mode::Away) in.reload.on = false;
        };
        then = [this](const Input& in) {
            rh::Input r;
            r.mode = in.mode;
            r.dt = in.dt;
            for (int i = 0; i < 2; ++i) {
                r.hand[i].tracked = in.hand[i].tracked;
                r.hand[i].body = in.hand[i].body;
                r.hand[i].rest = in.hand[i].rest;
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
                        const bool still = b.Held(0) && b.Held(1) && b.Count(Event::Stowed) == 0 && b.Count(Event::Drawn) == 0 && b.shoulder[0] == 0;
                        if (m.rounds > 0) {
                            right += still && took == 0;
                            continue;
                        }
                        b.Move(0, Pilot::Ahead(1) + V3{0, -8, -8}, 400);
                        b.Run(400);
                        right += still && took == 1 && b.Of(rl::Event::Seated) == 1 && b.ammo[1].inMagazine >= 30 && b.Held(0);
                    }
                }
            }
            const std::string what = std::string("run65, ") + m.what + (holsters ? "" : " (holsters off)") +
                                     (m.rounds ? ": no magazine while one is in, and the sword stays" : ": the magazine and nothing else, and it goes in");
            Check(right == runs, what.c_str());
        }
    }

    // Every order of the two, 72 to 125 Hz, each hand at each hip.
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
            auto still = [&](const Both& b) { return b.Held(i) && b.Count(Event::Stowed) == 0 && b.shoulder[i] == 0 && b.oneByOne; };
            ++runs;
            Both b = run(30, 0, true);
            took += still(b) && b.Took() == 1 && b.Quick() == 0 && b.Carries();
            b = run(30, 0, false);
            off += still(b) && b.Took() == 1 && b.Carries();
            b = run(30, 12, true);
            part += still(b) && b.said.empty() && b.Count(Event::Refused) == 1;
            b = run(30, 30, true);
            full += b.At(i, side) && b.Count(Event::Stowed) == 1 && b.said.empty() && b.shoulder[i] == 0;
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
    Check(took == runs, "the other's magazine out, thumb and grip 0.24 s apart either way or more: one magazine, no stow, no missile");
    Check(off == runs, "... without the holsters' file too");
    Check(part == runs, "a part-used one still in: no magazine, and no stow either, in any order");
    Check(full == runs, "both full: the thumb changes nothing, the weapon is stowed");
    Check(quick == near, "its own magazine out: the weapon is loaded, no stow, no missile, with or without the holsters");
    Check(both == near, "both out: this hand's own first");

    {
        // The thumb rests all the time, as thumbs do.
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
                right += b.Held(i) && b.Quick() == 1 && b.Count(Event::Stowed) == 0 && b.shoulder[i] == 0;
            }
        }
        Check(right == all, "a thumb that rests all along, the hand at the hip for up to 3 s: the grip reloads, it does not stow");
        int kept = 0;
        for (int wait = 0; wait < 1600; wait += 16) {  // over every edge of `stay`
            Both b(30, 12);
            b.rest[0] = true;
            b.Run(1500);
            b.Move(0, b.Hip(0, {-20, 14, 14}), 300);
            b.Run(wait);
            b.Press(0, 400);
            kept += b.Count(Event::Stowed) == 0 && b.Held(0);
        }
        Check(kept == 100, "... nor with a part-used one, however long the hand was there");
        int early = 0, stows = 0;
        for (int rounds : {0, 12, 30}) {  // `early`: the grip may close a little before the hip
            for (int at = 200; at < 440; at += 6) {
                Both b(30, rounds);
                b.c.early = 0.3f;
                b.c.band = 15;
                b.rest[0] = true;
                b.Move(0, Pilot::Ahead(0) + V3{0, 10, 15}, 200);  // right out of the zone
                b.Run(1300);
                const V3 from = b.hand[0], to = b.Hip(0, {2, 5, 3});
                for (int ms = 0; ms < 1300; ++ms) {
                    b.hand[0] = vr::Lerp(from, to, rh::SmoothStep(std::min(1.0f, ms / 700.0f)));
                    b.grip[0] = ms >= at ? 1.0f : 0.0f;
                    b.Ms();
                }
                (rounds < 30 ? early : stows) += b.Count(Event::Stowed);
            }
        }
        Check(early == 0 && stows > 5, "... nor when the grip closes on the way (`early`); with full magazines it does");
    }
    {
        Both b(30, 30);
        b.Move(0, b.Hip(0), 300);
        b.grip[0] = 1;
        int ms = 0;
        for (; ms < 600 && b.Count(Event::Stowed) == 0; ++ms) b.Ms();
        Both p(30, 12);
        p.Move(0, p.Hip(0), 300);
        p.grip[0] = 1;
        int partMs = 0;
        for (; partMs < 600 && p.Count(Event::Stowed) == 0; ++partMs) p.Ms();
        Both e(30, 0);
        e.Move(0, e.Hip(0), 300);
        e.grip[0] = 1;
        int outMs = 0;
        for (; outMs < 900 && e.Count(Event::Stowed) == 0; ++outMs) e.Ms();
        std::printf("      the grip alone: stowed after %d ms, %d with a part-used magazine somewhere, %d with one out\n", ms, partMs, outMs);
        Check(ms < 260 && partMs < 380 && outMs < 580 && p.shoulder[0] + b.shoulder[0] + e.shoulder[0] == 0, "the grip alone stows as before, a little later while a magazine is wanted");
        Both t(30, 0);
        t.Move(0, t.Hip(0), 300);
        t.Press(0, 90);
        t.Run(500);
        Check(t.At(0, 0) && t.shoulder[0] == 0, "... a tap too");
        t.Go(0, 0);
        t.Run(300);
        Check(t.Held(0) && t.Took() == 0, "... and draws it again");
    }
    {
        Both b;  // it has a magazine
        b.Move(0, b.Hip(0), 300);
        b.rest[0] = true;
        b.Run(200);
        const bool took = b.Carries();
        for (int k = 0; k < 4; ++k) b.Press(0, 250);
        Check(took && b.Carries() && b.Held(0) && b.Count(Event::Stowed) == 0 && b.shoulder[0] == 0, "a hand with a magazine stows nothing, however often it squeezes");
        b.rest[0] = false;
        b.Run(320);
        const bool dropped = !b.Carries();
        b.Press(0, 250);
        Check(dropped && b.Held(0) && b.shoulder[0] == 0, "... nor just after it let go of one");
        b.Move(0, Pilot::Ahead(0), 300);
        b.Run(700);
        b.Go(0, 0);
        b.Run(300);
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
        // A gun held at rest near the hip, the thumb off, fires missiles however empty the other one is.
        for (bool holsters : {true, false}) {
            Both b;
            if (!holsters) b.NoHolsters();
            b.Move(0, b.Hip(0, {-20, 20, 20}), 300);
            b.Run(1500);
            b.Clean();
            for (int k = 0; k < 3; ++k) b.Press(0, 200);
            Check(b.shoulder[0] >= 555 && b.said.empty() && b.Held(0), "a hand that hangs by the hip fires its shoulder weapon at once, a magazine out or not");
        }
        Both b;
        b.NoHolsters();
        b.Move(0, b.Hip(0), 300);
        b.Clean();
        b.Press(0, 600);
        const int late = b.shoulder[0];
        Both q(30, 12);
        q.NoHolsters();
        q.Move(0, q.Hip(0), 300);
        q.Clean();
        q.rest[0] = true;
        q.Press(0, 200);
        const bool refused = q.shoulder[0] == 0 && q.Only(Event::Refused);
        Both a(30, 12);
        a.NoHolsters();
        a.Move(0, a.Hip(0), 300);
        a.Clean();
        a.Press(0, 200);
        Check(late > 230 && late < 330 && a.shoulder[0] >= 180, "holsters off, at the hip: a grip alone fires after 0.3 s if a magazine is out, at once if none is");
        Check(refused && !q.out.withhold[0] && q.Held(0), "... thumb and grip for a magazine that is not out yet: refused, and no missile");
        a.Move(0, Pilot::Ahead(0), 300);
        a.Clean();
        for (int k = 0; k < 5; ++k) a.Go(0, k % 2);
        Check(a.Held(0) && a.events.empty() && !a.out.withhold[0], "... and nothing is ever stowed or ticked");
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
        Check(b.Held(0) && b.Count(Event::Stowed) == 0 && b.shoulder[0] == 0, "the controller gone while the grip waits for its thumb: nothing");
        b.grip[0] = 0;
        b.Run(200);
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

// Two hands, thumbs and grips at random, both flows: no squeeze does two things, and none with the thumb down stows while a
// magazine is wanted.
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
            bool down = false, thumb = false, back = false;
            Place place = Place::Hand;
            int fired = 0;
            uint32_t pairs = 0;
        } now[2];
        auto reloads = b.then;
        b.then = [&](const Input& in) {
            for (int i = 0; i < 2; ++i) {
                Now& n = now[i];
                const rh::ForGrips& g = in.reload;
                if (!n.down && in.hand[i].grip == Grip::Pressed) {
                    n = {true, in.hand[i].rest && (g.out[0] || g.out[1] || g.part[0] || g.part[1]), false, n.place, b.shoulder[i], n.pairs};
                    ++squeezes;
                }
                if (n.down && in.hand[i].grip == Grip::Open) {
                    const bool moved = b.W(i).place != n.place, paired = b.out.pairs[i] != n.pairs, fired = b.shoulder[i] > n.fired;
                    twice += moved + paired + fired > 1;
                    wrong += n.thumb && moved && n.place == Place::Hand;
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
            if (what < 0.3f) b.Move(i, b.Hip(r(0, 1) < 0.7f ? i : 1 - i, {r(-15, 15), r(-15, 15), r(-8, 8)}), static_cast<int>(r(60, 300)));
            else if (what < 0.45f) b.Move(i, Pilot::Ahead(r(0, 1) < 0.5f ? i : 1 - i) + V3{0, r(-12, 0), 0}, static_cast<int>(r(60, 300)));
            else if (what < 0.65f) b.grip[i] = b.grip[i] > 0 ? 0.0f : 1.0f;
            else if (what < 0.85f) b.rest[i] = !b.rest[i];
            else if (what < 0.93f) b.Squeeze(i, static_cast<int>(r(-300, 300)), 300, r(0, 1) < 0.7f);
            else b.ammo[i].inMagazine = r(0, 1) < 0.7f ? 0 : 12;
            if (r(0, 1) < 0.05f) b.tracked[i] = false;
            b.Run(static_cast<int>(r(5, 90)));
            b.tracked[0] = b.tracked[1] = true;
        }
        took += b.Took();
        quick += b.Quick();
    }
    std::printf("      %d squeezes: %d magazines taken, %d quick reloads, %d stowed, %d at the shoulder\n", squeezes, took, quick, stowed, missiles);
    Check(twice == 0, "random play with both: no squeeze does two things");
    Check(wrong == 0, "... and none with the thumb down stows while a magazine is wanted");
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
        bool at;
    };
    const Case cases[] = {
        {"a hand on the hip", {0.22f, 0.99f, -0.03f}, true},
        {"a hand at the thigh, where a pistol hangs", {0.24f, 0.80f, 0.02f}, true},
        {"the arm hanging straight down", {0.25f, 0.756f, 0.05f}, true},
        {"both arms held out to aim", {0.18f, 1.25f, 0.45f}, false},
        {"elbows bent, guns at the waist", {0.22f, 1.00f, 0.28f}, true},
        {"hands on the knees of a seated pilot", {0.15f, 0.92f, 0.42f}, false},
        {"run64, the left gun held at rest", {0.14f, 1.041f, 0.34f}, false},
        {"run64, the right gun held at rest", {0.22f, 1.121f, 0.29f}, true},
        {"the arm down and a little ahead", {0.28f, 0.72f, 0.12f}, true},
    };
    bool right = true;
    for (const Case& k : cases) {
        const V3 cm = body.In({k.floor.x, k.floor.y, 0.105f - k.floor.z});
        const float d = HipCm(c, cm, 1);
        const bool at = d <= c.place.zone && cm.z <= c.place.front;
        std::printf("      %-44s %3.0f cm from the hip, %3.0f ahead: %s\n", k.what, d, cm.z, at ? "in the zone" : "not");
        right = right && at == k.at;
    }
    Check(right, "what is within the zone, and what is ahead of it: the pilot's own guns at rest are at its edge");
    // Looking down at the hip, nodding, and turning round with the hand at it.
    float most = 0;
    for (int k = 0; k <= 200; ++k) {
        const float turn = 2.6f * rh::SmoothStep(k / 150.0f), pitch = -0.9f * rh::SmoothStep(k / 60.0f);
        const V3 at{0.4f * k / 200, 0, -0.3f * k / 200};
        stand(turn, pitch, at);
        body.Step(head, 0.011f);
        const V3 hip = V3{0, 0, 0.105f} + at + vr::Rot(vr::AxisAngle({0, 1, 0}, turn), V3{0.20f, 0.978f, 0.05f});
        most = std::max(most, HipCm(c, body.In({hip.x, hip.y, hip.z}), 1));
    }
    std::printf("      turning round and looking down with a hand at the hip: at most %.0f cm off it\n", most);
    Check(most < c.place.zone, "a hand kept at the hip stays in reach while the pilot turns, walks and looks down");
}

void AnyPlay() {
    // Random hands, grips, thumbs lost and found, menus: never stuck, never two in one holster, never a grip kept for good.
    std::mt19937 rng(7);
    auto r = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); };
    bool sane = true, sameHolster = false;
    Pilot p;
    for (int n = 0; n < 6000; ++n) {
        const int i = r(0, 1) < 0.5f ? 0 : 1;
        const float what = r(0, 1);
        if (what < 0.35f) p.Move(i, p.Hip(r(0, 1) < 0.7f ? i : 1 - i, {r(-15, 15), r(-15, 15), r(-8, 8)}), static_cast<int>(r(60, 300)));
        else if (what < 0.5f) p.Move(i, Pilot::Ahead(i), static_cast<int>(r(60, 300)));
        else if (what < 0.8f) p.grip[i] = p.grip[i] > 0 ? 0.0f : r(0.3f, 1.0f);
        else if (what < 0.86f) p.trigger[i] = p.trigger[i] > 0 ? 0.0f : 1.0f;
        else if (what < 0.92f) p.tracked[i] = !p.tracked[i];
        else if (what < 0.95f) p.there[i] = !p.there[i];
        else if (what < 0.97f) p.mode = p.mode == Mode::Play ? Mode::Paused : Mode::Play;
        if (r(0, 1) < 0.3f) {  // what is lost is soon found again, and no trigger is held for long
            p.mode = Mode::Play;
            for (int k = 0; k < 2; ++k) {
                p.tracked[k] = p.there[k] = true;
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
        p.tracked[i] = p.there[i] = true;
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
    InAFight();
    Refusals();
    BothAtOnce();
    Tracking();
    Triggers();
    LettingGo();
    TurnedBack();
    ThumbAndGrip();
    AnyReload();
    Postures();
    AnyPlay();
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
