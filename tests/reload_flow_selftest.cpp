// Reloads by hand (src/reload/ReloadFlow.h, ReloadConfig.h, ReloadSim.h, ReloadFeel.h's player, src/input/TriggerHold.h,
// docs/RELOAD.md): every way from one stage to the next for both hands, a resting thumb that never makes a magazine, a
// hand that fires meanwhile, an AC at 85 m/s, hands and wells that are lost, long steps, a menu in the middle, the
// magazine that has to be out first, the quick reload, the slam against the slow push and the tracking's jumps, the flick
// against aiming, a weapon's own parts shut by the hand after the magazine (src/reload/PartWork.h, with made-up plans), and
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
#include "reload/AmmoConfig.h"
#include "reload/PartPlain.h"
#include "reload/PartSlide.h"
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
    static const char* n[] = {"None", "Grabbed", "NothingLeft", "OldOut", "MagnetOn", "MagnetOff", "Seated", "Dropped", "DryFire", "PartUp", "PartTouched", "PartShut", "Perfect", "Halfway", "HalfwaySlam", "PerfectEnd", "StillOpen"};
    return n[static_cast<int>(e)];
}

// A player and an AC: hands in cm from the neck (x right, y up, z ahead), fists upright; the AC somewhere in the world,
// turned, maybe moving. Each arm's well is under its own fist, as `sim`'s is.
// The hands here take their time: a part waits 4 s for them. The default has a test of its own (PartsTrouble).
Config Slow() {
    Config c;
    c.partsWait = 4;
    return c;
}

struct Play {
    ReloadFlow flow;
    Config c = Slow();
    Mode mode = Mode::Play;
    V3 hand[2];
    bool rest[2] = {}, trigger[2] = {}, tracked[2] = {true, true}, well[2] = {true, true};
    float tilt[2] = {};  // degrees each fist leans to the side: the gun rolls about its barrel
    inline static int bothLit = 0;  // steps, of all tests: one gun's magazine and its part to press glow together
    float aim[2] = {};   // degrees each fist turns to the side: the barrel swings
    bool pair[2] = {};   // the holsters' word for the next step
    bool lying[2] = {};  // `take grip`: a thumb that lies on its rest all the same
    bool ejects = true;  // somebody takes a thrown magazine out ...
    float takes = 0;     // ... this many seconds later; under 0: never
    float untilOut[2] = {-1, -1};
    std::vector<Flow> flows;  // with each event
    Ammo ammo[2];
    // The weapons' own parts: a plan for each, the hands' grips, whether each gun's place is read.
    WeaponPlan plan[2];
    bool havePlan[2] = {}, gunSeen[2] = {true, true}, grip[2] = {};
    V3 palm;                     // the drawn palm from the hand bone, metres in the hand's frame
    int loads[2] = {};           // events that loaded each weapon
    PartWork::Last shut[2];      // how the newest part of each was shut: told with that event only
    float pulls = 0;             // the most the drawn hand moved in a step, cm
    bool ofPull = false;         // the newest event was of a part that is pulled
    V3 lastDrawn[2];
    bool hadDrawn = false;
    V3 ac{-512, 40, 1300}, speed;
    rv::stereo::Quat turn = vr::AxisAngle({0, 1, 0}, 0.7f);
    float scale = 8.19f;
    float pitch = 0;     // the eyes': down is less than 0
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
    bool racks = false;          // the magazines at the hips are known (`quick_way push`)
    Place rack[2];               // ... as last given

    Play() {
        c.on = true;
        c.gripOnly = false;  // `take thumb`, unless a test says otherwise (GripAlone)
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
    Place World(V3 cm, float deg, float aside = 0) const {
        // z up out of the fist, y ahead, leaning about the way ahead.
        const auto yaw = vr::AxisAngle({0, 1, 0}, aside * vr::kRad);
        const V3 up = vr::Rot(vr::AxisAngle({0, 0, 1}, deg * vr::kRad), {0, 1, 0});
        Place p;
        p.y = vr::Rot(yaw, {0, 0, 1});
        p.z = vr::Rot(yaw, up);
        const Pose3 w = OutOf({ac, turn}, {cm * (scale / 100), TurnOf(p)});
        return At(w.pos, w.turn);
    }
    // Hand i with its gun's well this far over the mouth of a hip's magazine, along the way in.
    V3 Over(int side, float cm) const {
        const auto at = rv::reload::RackAt(c.rack, HipDown(c), c.hipBack, side);
        return at.mouth + at.into * cm + V3{0, 8, 0};
    }
    Place RackIn(int side) const {
        const auto at = rv::reload::RackAt(c.rack, HipDown(c), c.hipBack, side);
        Place p;
        p.y = at.along;
        p.z = at.into;
        const Pose3 w = OutOf({ac, turn}, {at.mouth * (scale / 100), TurnOf(p)});
        return At(w.pos, w.turn);
    }
    // Each arm's weapon bone: x along the barrel, y up for the right one and down for the left, as the game has them.
    Place Gun(int i) const {
        const Place fist = World(hand[i], tilt[i], aim[i]);
        Place g;
        g.ok = true;
        g.pos = fist.pos;
        g.x = fist.y;
        g.y = i ? fist.z : fist.z * -1.0f;
        g.z = vr::Cross(g.x, g.y);
        return g;
    }
    void Step(float dt = kStep) {
        ac = ac + speed * (std::isfinite(dt) && dt > 0 ? dt : 0);
        if (std::isfinite(dt)) now += dt;
        if (each) each();
        Input in;
        in.mode = mode;
        in.dt = dt;
        in.scale = scale;
        in.turn = turn;
        in.pitch = pitch;
        for (int s = 0; s < 2 && racks; ++s) in.rack[s] = rack[s] = RackIn(s);
        for (int i = 0; i < 2; ++i) {
            if (untilOut[i] >= 0 && (untilOut[i] -= dt) <= 0) {
                untilOut[i] = -1;
                ammo[i].reserve += ammo[i].inMagazine;
                ammo[i].inMagazine = 0;
            }
            in.ejects[i] = ejects;
            in.hand[i].pair = pair[i];
            pair[i] = false;
            in.hand[i].tracked = tracked[i];
            in.hand[i].rest = c.gripOnly ? grip[i] : rest[i];
            in.hand[i].lying = c.gripOnly ? lying[i] : rest[i];
            in.hand[i].trigger = trigger[i];
            if (tracked[i]) {
                in.hand[i].body = hand[i];
                in.hand[i].world = World(hand[i], tilt[i], aim[i]);
            }
            in.ammo[i] = ammo[i];
            in.hand[i].grip = grip[i];
            in.hand[i].palm = palm;
            if (tracked[i] && gunSeen[i]) in.gun[i] = Gun(i);
            if (havePlan[i]) in.plan[i] = &plan[i];
            if (well[i]) in.well[i] = World(hand[i] + V3{0, -8, 0}, 0);
        }
        out = flow.Step(in, c);
        const Flow& f = out.flow;
        for (int i = 0; i < 2; ++i) bothLit += out.wants[i] && out.partAt[i] >= 0;
        if (f.eventSeq != seq) {
            Check1(f.eventSeq == seq + 1);
            seq = f.eventSeq;
            if (f.event != Event::None) {
                events.push_back(f.event);
                if (f.event == Event::PartShut) shut[static_cast<int>(f.eventWeapon)] = out.lastShut[static_cast<int>(f.eventWeapon)];
                weapons.push_back(f.eventWeapon);
                ofPull = out.eventPulls;
                flows.push_back(f);
                if (Loads(f)) {
                    ++loads[static_cast<int>(f.eventWeapon)];
                    Ammo& a = ammo[static_cast<int>(f.eventWeapon)];
                    const int all = a.inMagazine + a.reserve;
                    a.inMagazine = std::min(all, a.magazineSize + f.bonus);
                    a.reserve = all - a.inMagazine;
                }
                if (f.thrown && takes >= 0) untilOut[static_cast<int>(f.eventWeapon)] = takes;
            }
        }
        // Where each AC's hand is drawn, in the AC's space: never a jump, whoever draws.
        for (int i = 0; i < 2; ++i) {
            V3 drawn = hand[i];
            if (f.pull > 0 && f.pullTo.ok && static_cast<int>(f.hand) == i)
                drawn = vr::Lerp(hand[i], Into({ac, turn}, PoseOf(f.pullTo)).pos * (100 / scale), f.pull);
            if (hadDrawn && tracked[i]) pulls = std::max(pulls, vr::Len(drawn - lastDrawn[i]));
            lastDrawn[i] = drawn;
        }
        hadDrawn = true;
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
        flows.clear();
    }
    const Flow& Last() const { return flows.back(); }
    // To a hip, thumb down there.
    void Grab(int i, int side) {
        Move(i, Hip(side) + V3{3, 6, 4}, 0.4f);
        rest[i] = true;
        Run(ammo[i].inMagazine <= 0 ? c.pair + 0.1f : 0.1f);  // its own weapon is out too: the thumb alone waits for a grip
    }
    void Full(int i) { Fill(i, 30, 150); }
};

bool Has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

void Words() {
    ConfigParse p = ParseConfig("");
    Check(p.config.on && !p.config.sim && !p.config.anywhere && p.errors.empty() && p.config.reach == 35 && !p.config.keepWalk && p.config.zone == 45 &&
              p.config.front == 30 && p.config.arrive && p.config.quick == 0.3f && p.config.slam == 120 && p.config.bonus == 0.15f && p.config.flick == 0,
          "an empty file: on, at the hips, the game's own magazines, the walk not kept");
    Check(Has(p.notes, "at the hips") && Has(p.notes, "35 cm round 15 cm") && Has(p.notes, "after 0.3 s") && Has(p.notes, "120 cm/s or more: 15 % more") &&
              Has(p.notes, "thrown out: only an empty one"),
          "the notes say what is in force");
    p = ParseConfig("sim\r\nzone any   # to compare\nreach=25\nlock 0.1\narrive off\nhip 22 50 8\nhold 5 -2\nsound 0.4\nhaptics 0.5\nkeep_walk on\narm off\nsim_rounds 12\n");
    Check(p.config.sim && p.config.anywhere && p.config.reach == 25 && p.config.lock == 0.1f && !p.config.arrive && p.config.hipOut == 22 &&
              p.config.hipDown == 50 && p.config.hipBack == 8 && p.config.holdUp == 5 && p.config.holdAhead == -2 &&
              p.config.haptics == 0.5f && p.config.keepWalk && !p.config.arm && p.config.simRounds == 12,
          "every kind of word is taken");
    Check(p.errors.empty() && p.others.empty(), "`sound` is another part's word: no warning");
    p = ParseConfig("pair 0.2\nafter 0.7\nquick 0.6\nslam 90\nslam_wait 0.1\nbonus 0.3\neject flick 80\narrive 0.5\n");
    const Config moved = ParseConfig("quick_way hold\nquick_reach 35\nquick_push 8\nrack always\nrack_at 25 10 20\nhold 9 1 4\n").config;
    Check(!moved.quickPush && moved.quickReach == 35 && moved.quickWay == 8 && moved.rack.show == rv::reload::RackShow::Always && moved.rack.out == 25 &&
              moved.rack.lift == 10 && moved.rack.ahead == 20 && moved.holdUp == 9 && moved.holdAhead == 1 && moved.holdSide == 4 &&
              Has(ParseConfig("").notes, "seen there while one is needed (22 out, 18 above, 30 ahead of the hip)") && !ParseConfig("rack sometimes").errors.empty() &&
              !ParseConfig("rack_at 1 2").errors.empty() && !ParseConfig("quick_way fast").errors.empty(),
          "the words of the hips' magazines and of the way the quick reload goes");
    Check(p.config.pair == 0.2f && p.config.after == 0.7f && p.config.quick == 0.6f && p.config.slam == 90 && p.config.slamWait == 0.1f &&
              p.config.bonus == 0.3f && p.config.flick == 80 && p.config.arrive && p.errors.empty() && p.others.empty() && Has(p.notes, "rolled 80 deg"),
          "the words of the quick and the perfect reload; the old `arrive 0.5` is on");
    p = ParseConfig("quick off\nslam off\nbonus off\neject flick\n");
    Check(p.config.quick == 0 && p.config.slam == 0 && p.config.bonus == 0 && p.config.flick == kFlick && p.errors.empty() &&
              Has(p.notes, "no quick reload") && Has(p.notes, "no perfect reload"),
          "... each off, and the flick on");
    p = ParseConfig("quick 9\nslam 3\nbonus 2\neject\neject throw\narrive maybe\npair 5");
    int wrong = 0;
    for (int k = 1; k <= 7; ++k) wrong += Has(p.errors, ("line " + std::to_string(k) + ": ").c_str());
    Check(wrong == 7 && p.config.quick == 0.3f && p.config.slam == 120 && p.config.bonus == 0.15f && p.config.flick == 0 && p.config.pair == 0.3f,
          "... and each wrong value is refused");
    p = ParseConfig("");
    Check(p.config.parts && p.config.partsZone == 14 && p.config.gripRoom == 10 && p.config.slide && p.config.partsWait == 1.5f && p.config.perfectParts == 1.2f && Has(p.notes, "a cover is a slide: pulled back and let go, 14 cm") &&
              Has(p.notes, "within 1.2 s"),
          "the weapon's own parts are worked by hand without a word");
    p = ParseConfig("parts off\nparts_zone 12\ngrip_room 4\nslide off\nparts_wait 6\nperfect_parts off\nparts_haptics 0.5");
    Check(!p.config.parts && p.config.partsZone == 12 && p.config.gripRoom == 4 && !p.config.slide && p.config.partsWait == 6 && p.config.perfectParts == 0 && p.config.partsHaptics == 0.5f && p.errors.empty() &&
              p.others.empty() && Has(p.notes, "parts off"),
          "... and each of its words");
    p = ParseConfig("parts on\nperfect_parts 2\nparts test now\nparts hide inside\nparts write off\nparts trace");
    Check(p.config.parts && p.config.perfectParts == 2 && p.errors.empty() && p.others == "parts test; parts hide; parts write; parts trace",
          "`parts` with another word is the hold's or the watch's");
    p = ParseConfig("learn off");
    Check(ParseConfig("").config.learn && !p.config.learn && p.errors.empty() && p.others.empty() && Has(p.notes, "learn off"),
          "`learn off`: no reload ever runs by itself, not even to learn from");
    p = ParseConfig("parts_zone 90\nparts_wait 0\nperfect_parts soon");
    Check(Has(p.errors, "line 1: ") && Has(p.errors, "line 2: ") && Has(p.errors, "line 3: ") && p.config.partsZone == 14 && p.config.partsWait == 1.5f &&
              p.config.perfectParts == 1.2f,
          "... wrong values are refused: a part always shuts by itself in the end");
    p = ParseConfig("reach lots\nzone neck\nmagazine 4\nlock 9\nwithhold maybe\n");
    Check(Has(p.errors, "line 1: reach takes a number from 2 to 100") && Has(p.errors, "line 2: zone") && Has(p.errors, "line 4: lock") &&
              Has(p.errors, "line 5: withhold takes on or off") && p.others == "magazine" && p.config.reach == 35 && p.config.lock == 0.16f,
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
        for (int k = 0; k < 40; ++k) p.Move(i, front + V3{(k % 3 - 1) * 14.0f, (k % 5 - 2) * 9.0f, (k % 4 - 2) * 4.0f}, 0.5f);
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
        p.Fill(1, 1, 150);
        p.rest[0] = true;
        p.Run(2);
        p.Move(0, p.Hip(0), 0.4f);
        p.Run(0.5f);
        Check(p.Count(Event::Grabbed) == 0, "a resting thumb arrives with a round left in the magazine: nothing");
        Play q;
        q.c.arrive = false;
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
        p.Full(1);
        p.rest[1] = true;
        p.Run(1);
        p.Fill(0, 25, 100);
        p.Move(1, p.Hip(1), 0.3f);
        p.ammo[0].inMagazine = 0;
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
        q.Full(0);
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
        p.Full(0);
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
            q.Full(0);
            q.ammo[1].feed = n.feed;
            q.ammo[1].ok = n.ok;
            Miss why = Miss::None;
            q.each = [&] { why = q.out.miss != Miss::None ? q.out.miss : why; };
            q.Grab(0, 0);
            Check(q.events.empty() && why == n.why, n.text);
        }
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
        p.c.quick = 0;  // each thumb is for the other's weapon at once
        p.hand[0] = p.Hip(0);
        p.hand[1] = p.Hip(1);
        p.Run(0.3f);
        p.rest[0] = p.rest[1] = true;
        p.Run(0.2f);
        Check(p.Said({Event::Grabbed}) && p.out.flow.hand == Arm::Left, "both thumbs at once, both weapons empty: one magazine");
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
        q.Full(0);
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
        // The owner, run65: "I'm able to do it even if I have a mag in". Whatever the thumb does, the old one is out first.
        for (int i = 0; i < 2; ++i) {
            for (int side = 0; side < 2; ++side) {
                Play p;
                p.Full(i);
                p.Fill(1 - i, 12, 100);
                std::vector<Miss> why;
                p.each = [&] {
                    if (p.out.miss != Miss::None) why.push_back(p.out.miss);
                };
                p.Move(i, p.Hip(side), 0.4f);
                p.rest[i] = true;
                p.Run(0.5f);
                p.rest[i] = false;
                p.Run(0.4f);
                p.rest[i] = true;
                p.pair[i] = true;  // thumb and grip
                p.Run(0.5f);
                p.Move(i, Play::Front(i), 0.4f);
                p.Move(i, p.Hip(side), 0.4f);  // arriving with the thumb down
                p.Run(0.5f);
                Check(p.events.empty() && why == std::vector<Miss>{Miss::StillIn, Miss::StillIn},
                      "a part-used magazine still in the gun: no other is given, by a new touch, thumb and grip, or a resting thumb");
                p.ammo[1 - i].inMagazine = 0;
                p.rest[i] = false;
                p.Run(0.4f);
                p.rest[i] = true;
                p.Run(0.1f);
                Check(p.Said({Event::OldOut, Event::Grabbed}) && p.weapons[1] == static_cast<Arm>(1 - i), "it is out: now there is one, at either hip for either hand");
            }
        }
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
        p.Move(0, p.AtWell(0) + V3{-25, -60, 0}, 0.4f);
        Check(p.out.flow.stage == Stage::InHand, "60 cm from the well: in the hand");
        p.rest[0] = false;  // a flick: let go 60 cm out, the hand on its way at 2.4 m/s
        p.Move(0, p.AtWell(0), 0.25f);
        p.Run(1);
        Check(p.Count(Event::Seated) == 1 && p.Count(Event::Dropped) == 0, "a flick, let go 60 cm before the well: it goes in");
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
        p.c.lock = 0.5f;  // time to change one's mind
        p.Grab(0, 0);
        p.Move(0, p.AtWell(0) + V3{0, -15, 0}, 0.4f);
        p.Run(0.05f);
        Check(p.out.flow.stage == Stage::Magnet, "the magnet has it");
        p.Move(0, p.AtWell(0) + V3{-60, -30, 0}, 0.2f);
        Check(p.Said({Event::Grabbed, Event::MagnetOn, Event::MagnetOff}) && p.out.flow.stage == Stage::InHand, "carried off again with the thumb down: back in the hand");
        p.Run(0.5f);
        Check(p.out.flow.pull == 0 && p.jump < 6, "the hand is given back, without a jump");
        p.Move(0, p.AtWell(0), 0.4f);
        p.Run(1);
        Check(p.Count(Event::Seated) == 1 && p.Count(Event::OldOut) == 0, "and brought back: in");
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
    Check(path[0].size() > 60 && worst < 0.2f, "85 m/s: the magazine's way is the same as standing still, within 2 mm of the player's");
    std::printf("      %zu and %zu places, %.3f cm apart\n", path[0].size(), path[1].size(), worst);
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
        q.c.lock = 1.0f;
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
    q.Full(0);
    q.hand[0] = q.Hip(0);
    q.Run(0.5f);
    q.rest[0] = true;
    q.Step(4.0f);  // what happened meanwhile nobody knows
    q.Run(1);
    Check(q.events.empty(), "a thumb that came down during a 4 s gap is a resting one");
    Play r;
    r.Grab(0, 0);
    r.Move(0, r.AtWell(0) + V3{0, -60, 0}, 0.4f);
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
        p.hand[0] = Play::Front(0) - V3{20, 0, 0};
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
        p.Run(0.4f);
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

// ---- The quick reload -------------------------------------------------------------------------------------------------

// The magazine on its way never backs off from its gun's well.
void Check1Line(const Play& p, int i, float* line) {
    const Flow& f = p.out.flow;
    if (f.stage != Stage::Seating || !f.magazine.ok) return;
    const V3 at = Into(PoseOf(p.World(p.hand[i] + V3{0, -8, 0}, 0)), PoseOf(f.magazine)).pos * (100 / p.scale);
    if (p.out.onGun >= 1 && (std::fabs(at.x) + std::fabs(at.y) > 0.05f || at.z > 0.01f || at.z < -8.01f))
        Check(false, "in line with the well once it is the gun's");
    *line = at.z;
}

void Quick() {
    for (int i = 0; i < 2; ++i) {
        for (int side = 0; side < 2; ++side) {
            for (int hz : {72, 90, 120, 125}) {
                Play p;
                p.Full(1 - i);
                p.Move(i, p.Hip(side), 0.4f);
                p.pair[i] = p.rest[i] = true;
                float took = 0, below = 0, last = -1e9f;
                bool forward = true, pulled = false;
                while (p.Count(Event::Seated) == 0 && took < 2) {
                    p.Step(1.0f / hz);
                    took += 1.0f / hz;
                    const Flow& f = p.out.flow;
                    pulled = pulled || f.pull > 0;
                    if (f.stage == Stage::Seating && f.magazine.ok) {
                        // How far under its own well, along the well's line, and not beside it.
                        const V3 at = Into(PoseOf(p.World(p.hand[i] + V3{0, -8, 0}, 0)), PoseOf(f.magazine)).pos * (100 / p.scale);
                        forward = forward && at.z >= last - 0.01f && at.z <= 0.01f && std::fabs(at.x) + std::fabs(at.y) < 0.05f;
                        if (last < -1e8f) below = -at.z;
                        last = at.z;
                    }
                    if (took > 0.1f && took < 0.12f) {  // let go, and away: it is loaded all the same
                        p.rest[i] = false;
                        p.hand[i] = Play::Front(i);
                    }
                }
                const bool ok = p.Said({Event::Grabbed, Event::Seated}) && p.weapons == std::vector<Arm>(2, static_cast<Arm>(i)) && p.flows[0].own && p.flows[1].own &&
                                WeaponOf(p.flows[1]) == static_cast<Arm>(i) && !p.flows[1].perfect && p.flows[1].bonus == 0;
                Check(ok && took > 0.28f && took < 0.36f && p.ammo[i].inMagazine == 30 && p.ammo[i].reserve == 120 && !pulled && forward && below > 20,
                      i ? "right gun at a hip, grip and thumb: loaded in 0.3 s, no bonus" : "left gun at a hip, grip and thumb: loaded in 0.3 s, no bonus");
            }
        }
    }
    {
        Play p;  // both guns at both hips
        p.hand[0] = p.Hip(0);
        p.hand[1] = p.Hip(1);
        p.Run(0.2f);
        p.pair[0] = p.pair[1] = p.rest[0] = p.rest[1] = true;
        p.Run(1);
        Check(p.Said({Event::Grabbed, Event::Seated, Event::Grabbed, Event::Seated}) && p.ammo[0].inMagazine == 30 && p.ammo[1].inMagazine == 30,
              "both guns brought to the hips at once: both loaded, one after the other");
    }
    {
        Play p;  // thumb and grip, but its own gun is full: a magazine for the other
        p.Full(0);
        p.Move(0, p.Hip(1), 0.4f);
        p.pair[0] = p.rest[0] = true;
        p.Run(0.05f);
        Check(p.Said({Event::Grabbed}) && !p.flows[0].own && p.out.paired && p.weapons[0] == Arm::Right && p.out.flow.stage == Stage::InHand,
              "thumb and grip with the other arm's weapon out: a magazine for that one, at once");
    }
    {
        Play p;  // both out, the thumb alone
        p.Move(0, p.Hip(0), 0.4f);
        p.rest[0] = true;
        p.Run(0.25f);
        const bool waits = p.events.empty();
        p.Run(0.1f);
        Check(waits && p.Said({Event::Grabbed}) && !p.flows[0].own, "both out, a thumb alone: it waits for a grip for 0.3 s, then a magazine for the other");
        Play q;
        q.Move(0, q.Hip(0), 0.4f);
        q.rest[0] = true;
        q.Run(0.15f);
        q.hand[0] = q.hand[0] + V3{0, 25, 45};
        q.Run(0.05f);
        Check(q.Said({Event::Grabbed}) && !q.flows[0].own, "... or till the hand is off again, whichever comes first");
        Play r;
        r.Move(0, r.Hip(0), 0.4f);
        r.rest[0] = true;
        r.Run(0.2f);
        r.pair[0] = true;
        r.Run(1);
        Check(r.Said({Event::Grabbed, Event::Seated}) && r.flows[1].own && r.weapons[1] == Arm::Left, "... and with a grip after 0.2 s: this hand's own is loaded, and only that");
    }
    {
        Play p;  // only its own is out, the thumb alone
        p.Full(1);
        Miss why = Miss::None;
        p.each = [&] { why = p.out.miss != Miss::None ? p.out.miss : why; };
        p.Move(0, p.Hip(0), 0.4f);
        p.rest[0] = true;
        p.Run(1);
        Check(p.events.empty() && why == Miss::OwnOut, "only this hand's own weapon out, the thumb alone: nothing, and the log says what is missing");
        Play q;
        q.c.quick = 0;
        q.Full(1);
        q.Move(0, q.Hip(0), 0.4f);
        q.pair[0] = q.rest[0] = true;
        q.Run(1);
        Check(q.events.empty(), "`quick off`: thumb and grip load nothing of its own");
        Play r;
        r.Full(0);
        r.Fill(1, 0, 0);
        r.Move(1, r.Hip(1), 0.4f);
        r.pair[1] = r.rest[1] = true;
        r.Run(1);
        Check(r.events.empty(), "nothing in reserve: no quick reload");
        Play s;
        s.Full(1);
        s.Move(0, s.Hip(0), 0.4f);
        s.pair[0] = s.rest[0] = true;
        s.Run(0.1f);
        s.ammo[0].weapon = 99;
        s.ammo[0].feed = Feed::Melee;
        s.Run(1);
        Check(s.Said({Event::Grabbed, Event::Dropped}) && s.out.flow.stage == Stage::Idle, "another weapon in that hand meanwhile: called off");
        Play t;
        t.Full(1);
        t.Move(0, t.Hip(0), 0.4f);
        t.pair[0] = t.rest[0] = true;
        t.Run(0.1f);
        t.well[0] = t.tracked[0] = false;
        t.Run(1);
        Check(t.Said({Event::Grabbed, Event::Seated}), "the hand and the well lost at the hip meanwhile: loaded");
    }
}

// `quick_grip off`: no button at all, the movement says it.
void QuickBare() {
    auto dip = [](Play& p, int i, int side, float from, float to, float speed, float seconds) {
        const float dt = 1.0f / 72;
        float at = from;
        for (float t = 0; t < seconds; t += dt) {
            at = std::max(at - speed * dt, to);
            p.hand[i] = p.Over(side, at);
            p.Step(dt);
        }
    };
    for (int i = 0; i < 2; ++i) {
        for (int side = 0; side < 2; ++side) {
            Play p;
            p.racks = true;
            p.c.quickGrip = false;
            p.Full(1 - i);
            p.Move(i, p.Over(side, 45), 0.4f);
            p.Run(0.5f);
            const bool none = p.events.empty();
            dip(p, i, side, 45, 10, 120, 1);
            Check(none && p.Said({Event::Grabbed, Event::Seated}) && p.flows[1].own && p.flows[1].bonus == 0 && p.weapons[1] == static_cast<Arm>(i) &&
                      p.ammo[i].inMagazine == 30 && p.out.quickIn,
                  "`quick_grip off`: the empty gun slammed down onto the hip's magazine, no button: loaded");
            Play q;  // down and up again at once, as in a fight
            q.racks = true;
            q.c.quickGrip = false;
            q.Full(1 - i);
            q.Move(i, q.Over(side, 45), 0.4f);
            dip(q, i, side, 45, 10, 180, 0.22f);
            q.Move(i, Play::Front(i), 0.2f);
            q.Run(0.5f);
            Check(q.Said({Event::Grabbed, Event::Seated}) && q.ammo[i].inMagazine == 30, "... and a quick dip is enough");
            Play g;  // the same with the grip asked for
            g.racks = true;
            g.Full(1 - i);
            g.Move(i, g.Over(side, 45), 0.4f);
            dip(g, i, side, 45, 10, 120, 1);
            Check(g.events.empty(), "with `quick_grip on` the movement alone does nothing, as before");
            Play s;  // an arm that sinks to the hip and hangs there
            s.racks = true;
            s.c.quickGrip = false;
            s.Full(1 - i);
            s.Move(i, s.Over(side, 45), 0.4f);
            dip(s, i, side, 45, 6, 20, 6);
            Check(s.events.empty(), "an arm that merely sinks to the hip and hangs there: nothing");
            Play f;  // nothing is wanted
            f.racks = true;
            f.c.quickGrip = false;
            f.Full(0);
            f.Full(1);
            f.Move(i, f.Over(side, 45), 0.4f);
            for (int n = 0; n < 5; ++n) {
                dip(f, i, side, 45, 10, 150, 0.4f);
                f.Move(i, f.Over(side, 45), 0.3f);
            }
            Check(f.events.empty(), "a loaded gun swung past the hip again and again: nothing");
            Play e;  // nothing in reserve
            e.racks = true;
            e.c.quickGrip = false;
            e.Full(1 - i);
            e.Fill(i, 0, 0);
            e.Move(i, e.Over(side, 45), 0.4f);
            dip(e, i, side, 45, 10, 120, 1);
            Check(e.events.empty(), "no rounds left for it: nothing");
        }
    }
    {
        Play p;  // past the hip, 40 cm in front of it
        p.racks = true;
        p.c.quickGrip = false;
        p.Full(0);
        p.Move(1, p.Over(1, 45) + V3{0, 0, 40}, 0.4f);
        const float dt = 1.0f / 72;
        float at = 45;
        for (int n = 0; n < 72; ++n) {
            at = std::max(at - 150 * dt, 0.0f);
            p.hand[1] = p.Over(1, at) + V3{0, 0, 40};
            p.Step(dt);
        }
        Check(p.events.empty(), "an empty gun swung down well in front of the hip: nothing");
    }
    Check(!ParseConfig("quick_grip off\n").config.quickGrip && ParseConfig("on\n").config.quickGrip && !ParseConfig("quick_grip maybe\n").errors.empty(), "the word");
}

// The gun comes down onto the magazine at a hip.
void QuickPush() {
    for (int i = 0; i < 2; ++i) {
        for (int side = 0; side < 2; ++side) {
            for (int hz : {72, 90, 125}) {
                for (int how = 0; how < 4; ++how) {
                    // 0: held still over it. 1: then pushed down. 2: brought down in one go. 3: it sinks there slowly.
                    Play p;
                    p.racks = true;
                    p.speed = {60, 5, -40};
                    p.Full(1 - i);
                    p.Move(i, p.Over(side, how >= 2 ? 45.0f : 20.0f), 0.4f);
                    // Thumb first, grip first, or both long before it is there.
                    if (how != 1) p.rest[i] = true;
                    if (how >= 1) p.grip[i] = true;
                    p.Run(0.5f);
                    const bool none = p.events.empty();
                    p.rest[i] = p.grip[i] = true;
                    const float dt = 1.0f / hz;
                    float took = 0, start = -1, first = -1, line = 0;
                    float at = how >= 2 ? 45.0f : 20.0f;
                    while (p.Count(Event::Seated) == 0 && took < 3) {
                        if (how == 1 && start >= 0 && took - start > 0.05f) at = std::max(at - 60 * dt, 12.0f);
                        if (how == 2) at = std::max(at - 120 * dt, 10.0f);
                        if (how == 3) at = std::max(at - 20 * dt, 2.0f);
                        p.hand[i] = p.Over(side, at);
                        p.Step(dt);
                        took += dt;
                        if (start < 0 && p.Count(Event::Grabbed)) {
                            start = took;
                            first = vr::Len(p.out.flow.magazine.pos - p.rack[side].pos) * 100 / p.scale;
                            Check(p.out.tookAt == side && !p.out.wants[i], "it leaves that hip, and nobody else is to bring one");
                        }
                        if (p.Count(Event::Seated) == 0) Check1Line(p, i, &line);
                    }
                    const float t = took - start;
                    const bool right = p.Said({Event::Grabbed, Event::Seated}) && p.flows[1].own && !p.flows[1].perfect && p.flows[1].bonus == 0 &&
                                       p.weapons[1] == static_cast<Arm>(i) && p.ammo[i].inMagazine == 30;
                    const float lo = how == 0 ? 0.53f : how == 3 ? 0.32f : 0.26f, hi = how == 0 ? 0.64f : how == 3 ? 0.40f : how == 1 ? 0.36f : 0.32f;
                    const bool ok = none && right && t > lo && t < hi && p.out.quickIn == (how > 0) && first >= 0 && first < 8 && p.jump < 8;
                    if (!ok) std::printf("      arm %d hip %d %d Hz how %d: %s, %.3f s, pushed %.1f, first %.1f cm, jump %.1f cm\n", i, side, hz, how, p.Text().c_str(), t,
                                         p.out.quickPushed, first, p.jump);
                    Check(ok, how == 0   ? "over the hip's magazine with both held: it jumps to the gun, and goes in by itself after 0.3 s"
                              : how == 1 ? "... pushed down onto it: in at once"
                              : how == 2 ? "... brought down in one go: the push is made on the way"
                                         : "... one that sinks there slowly has pushed nothing yet: in after 5 cm more");
                }
            }
        }
    }
    {
        Play p;  // let go too early
        p.racks = true;
        p.Full(1);
        p.Move(0, p.Over(0, 15), 0.4f);
        p.Run(0.3f);
        p.rest[0] = p.grip[0] = true;
        p.Run(0.15f);
        p.grip[0] = false;
        p.Run(0.5f);
        Check(p.Said({Event::Grabbed, Event::MagnetOff}) && p.flows[1].own && p.out.flow.stage == Stage::Idle && p.ammo[0].reserve == 150 && p.out.wants[0],
              "let go before it is in: back at the hip, nothing lost");
        p.grip[0] = true;
        p.Run(1);
        Check(p.Count(Event::Seated) == 1 && p.ammo[0].inMagazine == 30, "... and the next try loads it");
    }
    {
        Play p;  // away with it, both still held
        p.racks = true;
        p.Full(1);
        p.Move(0, p.Over(0, 15), 0.4f);
        p.rest[0] = p.grip[0] = true;
        p.Run(0.1f);
        p.Move(0, Play::Front(0), 0.3f);
        p.Run(0.3f);
        Check(p.Said({Event::Grabbed, Event::Seated}), "the gun taken away with it, both still held: it goes in on the way");
    }
    {
        Play p;  // not there yet
        p.racks = true;
        p.Full(1);
        p.Move(0, p.Over(0, 45), 0.4f);
        p.rest[0] = p.grip[0] = true;
        bool far = false, ours = false;
        p.each = [&] { far = far || p.out.quickFar[0], ours = ours || p.out.partGrip[0]; };
        p.pair[0] = true;
        p.Run(1);
        Check(p.events.empty() && far && !ours, "too far from the magazine: nothing, whatever the holsters say, and the grip is the shoulder's");
        p.Move(0, p.Over(0, 32), 0.1f);
        Check(p.events.empty() && p.out.partGrip[0], "... nearly there that squeeze is no shoulder weapon's");
        Play q;
        q.racks = true;
        q.Full(0);
        q.Full(1);
        q.Move(0, q.Over(0, 15), 0.4f);
        q.rest[0] = q.grip[0] = true;
        q.Run(1);
        Check(q.events.empty() && !q.out.partGrip[0] && !q.out.wants[0], "nothing wanted: nothing taken, and the grip is the shoulder's");
        Play h;
        h.racks = true;
        h.c.quickPush = false;
        h.Full(1);
        h.Move(0, h.Hip(0), 0.4f);
        h.pair[0] = h.rest[0] = true;
        h.Run(1);
        Check(h.Said({Event::Grabbed, Event::Seated}), "`quick_way hold`: a hand at a hip is enough");
    }
    {
        Play p;  // by hand, with the magazines known
        p.racks = true;
        p.speed = {60, 5, -40};
        p.Full(0);
        const V3 grip = rv::reload::RackAt(p.c.rack, HipDown(p.c), p.c.hipBack, 0).Grip();
        p.Move(0, grip, 0.4f);
        p.rest[0] = true;
        float first = -1;
        for (int k = 0; k < 40; ++k) {
            p.Step();
            if (first < 0 && p.Count(Event::Grabbed)) first = vr::Len(p.out.flow.magazine.pos - p.rack[0].pos) * 100 / p.scale;
        }
        Check(p.Said({Event::Grabbed}) && first >= 0 && first < 3 && p.jump < 4 && p.out.flow.stage == Stage::InHand,
              "taken at the hip by hand: from where it hung into the hand, without a jump");
        // The palm, and a gun in the hand.
        Play q;
        q.Full(0);
        q.Grab(0, 0);
        const V3 was = Into(PoseOf(q.World(q.hand[0], 0)), PoseOf(q.out.flow.magazine)).pos;
        q.palm = {0, 0.64f, 0};
        q.Run(0.1f);
        const V3 out = Into(PoseOf(q.World(q.hand[0], 0)), PoseOf(q.out.flow.magazine)).pos - was;
        Check(vr::Len(out - V3{0, 0.64f, 0}) < 0.001f, "the magazine is in the palm, not at the wrist");
    }
}

// ---- The perfect reload -----------------------------------------------------------------------------------------------

// The magazine is held still `from` cm before the well, then goes along `way` at `speed` until it is there. The hands are
// seen `hz` times a second, the flow steps `steps` times.
struct Push {
    Play p;
    float hz, steps;
    float t = 0;
    std::mt19937 rng{3};
    float noise = 0.1f;  // cm
    V3 real;
    Push(float hz_, float steps_) : hz(hz_), steps(steps_) {
        p.Full(0);
        p.Grab(0, 0);
    }
    void Step() {
        const float was = std::floor(t * hz);
        t += 1 / steps;
        if (std::floor(t * hz) != was) {
            std::uniform_real_distribution<float> r(-noise, noise);
            p.hand[0] = real + V3{r(rng), r(rng), r(rng)};
        }
        p.Step(1 / steps);
    }
    void Still(float seconds) {
        for (float u = 0; u < seconds; u += 1 / steps) Step();
    }
    bool Go(V3 from, V3 way, float speed) {
        real = p.AtWell(0) + from;
        p.hand[0] = real;
        return Swing(way, speed);
    }
    bool Swing(V3 way, float speed) {
        const V3 start = real;
        for (float u = 0; u < 1.5f && p.Count(Event::Seated) == 0; u += 1 / steps) {
            real = start + way * std::min(1.0f, u * speed / vr::Len(way));
            Step();
        }
        return p.Count(Event::Seated) == 1 && p.Last().perfect;
    }
};

void Perfect() {
    int slow = 0, fast = 0, aside = 0, runs = 0, late = 0;
    float worst = 0;
    for (float hz : {72.0f, 90.0f, 120.0f, 125.0f}) {
        for (float steps : {30.0f, 45.0f, 60.0f, 72.0f, 90.0f, 120.0f}) {
            for (float cm : {20.0f, 40.0f, 55.0f}) {
                ++runs;
                Push a(hz, steps);
                slow += a.Go({0, -cm, 0}, {0, cm, 0}, 95);
                Push b(hz, steps);
                const float t0 = b.t;
                const bool hit = b.Go({0, -cm, 0}, {0, cm, 0}, 150);
                fast += hit;
                worst = std::max(worst, b.t - t0 - cm / 150);
                late += b.t - t0 > cm / 150 + 0.08f + 2 / steps;
                if (hit && (b.p.ammo[1].inMagazine != 35 || b.p.ammo[1].reserve != 115 || b.p.Last().bonus != 5)) ++late;
                Push d(hz, steps);
                aside += d.Go({-cm, -4, -10}, {cm, 4, 10}, 250);
            }
        }
    }
    std::printf("      %d hands and frame rates: 150 cm/s perfect in %d, at most %.2f s after the hand is there; 95 cm/s in %d, 250 from the side in %d\n", runs,
                fast, worst, slow, aside);
    Check(fast == runs, "slammed in at 150 cm/s along the well's line: perfect, hands at 72 to 125 Hz, 30 to 120 frames");
    Check(late == 0, "... it is home as the hand is, with 5 rounds more: 35 of 30, 115 left of 150");
    Check(slow == 0, "pushed in at 95 cm/s: seated, not perfect");
    Check(aside == 0, "brought from the side at 250 cm/s: seated, not perfect");
    {
        Push a(90, 90);
        a.real = a.p.AtWell(0) + V3{0, -20, 0};
        a.Still(1.5f);
        Check(a.p.Count(Event::Seated) == 1 && !a.p.Last().perfect && a.p.Last().bonus == 0 && a.p.ammo[1].inMagazine == 30,
              "held still: the magnet seats it, no bonus");
        Push b(90, 90);  // under the gun first, then up, in one go
        b.real = b.p.AtWell(0) + V3{-40, -30, 0};
        b.p.hand[0] = b.real;
        Check(!b.Swing({38, 4, 0}, 200) && b.p.Count(Event::Seated) == 1, "brought under the gun at 200 cm/s and left there: seated, not perfect");
        Push d(90, 90);
        d.real = d.p.AtWell(0) + V3{-60, -34, 0};
        d.p.hand[0] = d.real;
        const V3 start = d.real;
        for (float u = 0; u < 0.3f; u += 1 / 90.0f) {
            d.real = start + V3{std::min(60.0f, u * 200), 0, 0};
            d.Step();
        }
        const bool open = d.p.Count(Event::Seated) == 0;
        Check(open && d.Swing({0, 34, 0}, 170), "brought under the gun at 200 cm/s and slammed up from there: the magnet leaves it the time");
    }
    {
        int skew = 0, wound = 0, all = 0;
        for (float hz : {72.0f, 90.0f, 120.0f}) {
            ++all;
            Push a(hz, 90);  // 160 cm/s of it toward the well, but 400 across
            skew += a.Go({-50, -18, 0}, {50, 18, 0}, 430);
            Push b(hz, 90);  // slowly up to where the magnet has it long since, and then the blow
            b.real = b.p.AtWell(0) + V3{0, -50, 0};
            b.p.hand[0] = b.real;
            const V3 start = b.real;
            for (float u = 0; u < 0.38f && b.p.Count(Event::Seated) == 0; u += 1 / 90.0f) {
                b.real = start + V3{0, std::min(30.0f, u * 80), 0};
                b.Step();
            }
            wound += b.p.Count(Event::Seated) == 0 && b.Swing({0, 20, 0}, 170);
        }
        Check(skew == 0, "swept across at 430 cm/s, 145 of it toward the well: seated, not perfect");
        Check(wound == all, "raised slowly and then slammed: the magnet waits for a hand that is still coming");
    }
    {
        // What the tracking does is no slam: a hand still under the well is suddenly 15 cm nearer; it is lost and found there.
        int jumps = 0, found = 0;
        for (float hz : {30.0f, 45.0f, 72.0f, 90.0f, 120.0f, 125.0f}) {
            for (int phase = 0; phase < 12; ++phase) {
                Push a(hz, hz);
                a.noise = 0;
                a.real = a.p.AtWell(0) + V3{0, -20, 0};
                a.p.hand[0] = a.real;
                a.Still(0.02f + 0.02f * phase);
                a.real = a.real + V3{0, 15, 0};
                a.Still(1.5f);
                jumps += a.p.Last().perfect;
                Push b(hz, hz);
                b.real = b.p.AtWell(0) + V3{0, -20, 0};
                b.p.hand[0] = b.real;
                b.Still(0.02f + 0.02f * phase);
                b.p.tracked[0] = false;
                b.Still(0.05f);
                b.p.tracked[0] = true;
                b.real = b.real + V3{0, 18, 0};
                b.p.hand[0] = b.real;
                b.Still(1.5f);
                found += b.p.Last().perfect || b.p.Count(Event::Seated) != 1;
            }
        }
        Check(jumps == 0, "the tracking jumps 15 cm toward the well: not perfect");
        Check(found == 0, "the hand lost, and found 18 cm nearer: not perfect");
    }
    {
        // The AC itself: 85 m/s, and turning half round in a second.
        Push a(90, 90);
        a.p.speed = {60, -11, 59};
        a.p.each = [&] { a.p.turn = vr::QMul(vr::AxisAngle({0, 1, 0}, 3.1f / 90), a.p.turn); };
        a.real = a.p.AtWell(0) + V3{-10, -25, 5};
        a.Still(1.5f);
        const bool quiet = a.p.Count(Event::Seated) == 1 && !a.p.Last().perfect;
        Push b(90, 90);
        b.p.speed = {60, -11, 59};
        b.p.each = [&] { b.p.turn = vr::QMul(vr::AxisAngle({0, 1, 0}, 3.1f / 90), b.p.turn); };
        Check(quiet && b.Go({0, -35, 0}, {0, 35, 0}, 150), "at 85 m/s and turning: still hands are no slam, and a slam is one");
        // The gun brought down onto the magazine: it is the way between them that counts.
        Push d(90, 90);
        d.real = d.p.AtWell(0) + V3{0, -40, 0};
        d.p.hand[0] = d.real;
        const V3 gun = d.p.hand[1];
        for (float u = 0; u < 1 && d.p.Count(Event::Seated) == 0; u += 1 / 90.0f) {
            d.p.hand[1] = gun - V3{0, std::min(38.0f, u * 160), 0};
            d.Step();
        }
        Check(d.p.Count(Event::Seated) == 1 && d.p.Last().perfect, "the gun brought down onto the magazine at 160 cm/s: perfect too");
    }
    {
        auto left = [](int reserve, Feed feed, float bonus, bool slam) {
            Push a(90, 90);
            a.p.Fill(1, 0, reserve);
            a.p.ammo[1].feed = feed;
            a.p.c.bonus = bonus;
            if (!slam) a.p.c.slam = 0;
            a.Go({0, -35, 0}, {0, 35, 0}, 160);
            return std::make_pair(a.p.Last(), a.p.ammo[1]);
        };
        auto r = left(32, Feed::Magazine, 0.15f, true);
        Check(r.first.perfect && r.first.bonus == 2 && r.second.inMagazine == 32 && r.second.reserve == 0, "32 in reserve: 30 and the last 2");
        r = left(12, Feed::Magazine, 0.15f, true);
        Check(r.first.perfect && r.first.bonus == 0 && r.second.inMagazine == 12, "12 in reserve: those, and no bonus out of nothing");

        r = left(100, Feed::Magazine, 0, true);
        Check(r.first.perfect && r.first.bonus == 0, "`bonus off`: the sound alone");
        r = left(100, Feed::Magazine, 0.15f, false);
        Check(!r.first.perfect && r.first.bonus == 0, "`slam off`: none is perfect");
        Ammo a;
        a.feed = Feed::Magazine;
        a.magazineSize = 12;
        a.reserve = 1000;
        Check(BonusRounds(a, 0.15f) == 2, "15 % of 12 rounds, rounded up: 2");
        a.magazineSize = 100;
        Check(BonusRounds(a, 0.15f) == 15 && BonusRounds(a, 0) == 0 && BonusRounds(a, -1) == 0, "of 100: 15");
        a.inMagazine = 40;
        a.reserve = 70;
        Check(BonusRounds(a, 0.15f) == 10, "the magazine is filled first");
        Check(HeardAs(left(100, Feed::Magazine, 0.15f, true).first) == Event::Perfect && HeardAs(left(100, Feed::Magazine, 0.15f, false).first) == Event::Seated,
              "a perfect one is heard and felt as such, another as seated");
    }
    {
        // A plain seating is as quick as it was: the magnet does not dawdle.
        Play p;
        p.Full(0);
        p.Grab(0, 0);
        p.Move(0, p.AtWell(0), 0.5f);
        float after = 0;
        while (p.Count(Event::Seated) == 0 && after < 2) {
            p.Step();
            after += kStep;
        }
        std::printf("      a hand that comes in half a second: seated %.2f s after it stops\n", after);
        Check(p.Count(Event::Seated) == 1 && after < 0.35f, "an unhurried reload is over within 0.35 s of the hand's coming");
    }
}

// ---- The flick --------------------------------------------------------------------------------------------------------

void Flicks() {
    auto turn = [](Play& p, float* what, float to, float seconds, float hz) {
        const float from = *what;
        const int n = std::max(1, static_cast<int>(seconds * hz + 0.5f));
        for (int k = 1; k <= n; ++k) {
            *what = from + (to - from) * SmoothStep(static_cast<float>(k) / n);
            p.Step(1 / hz);
        }
    };
    auto ready = [](Play& p, int gun) {
        p.c.flick = kFlick;
        p.Fill(gun, 12, 100);
        p.Full(1 - gun);
        p.rest[gun] = true;
        p.Run(1.5f);
        p.Clear();
    };
    int thrown = 0, slow = 0, aimed = 0, spun = 0, jumped = 0, runs = 0;
    for (int gun = 0; gun < 2; ++gun) {
        for (float hz : {45.0f, 72.0f, 90.0f, 120.0f, 125.0f}) {
            for (float sign : {-1.0f, 1.0f}) {
                ++runs;
                Play p;
                ready(p, gun);
                p.takes = 0.1f;
                turn(p, &p.tilt[gun], sign * 85, 0.18f, hz);
                turn(p, &p.tilt[gun], 0, 0.2f, hz);  // and back
                p.Run(1);
                thrown += p.Said({Event::OldOut}) && p.flows[0].thrown && p.weapons[0] == static_cast<Arm>(gun) && p.ammo[gun].inMagazine == 0 && p.ammo[gun].reserve == 112;
                Play q;
                ready(q, gun);
                turn(q, &q.tilt[gun], sign * 85, 0.7f, hz);
                turn(q, &q.tilt[gun], 0, 0.7f, hz);
                slow += !q.events.empty();
                Play r;
                ready(r, gun);
                turn(r, &r.aim[gun], sign * 100, 0.15f, hz);
                turn(r, &r.aim[gun], -sign * 60, 0.2f, hz);
                aimed += !r.events.empty();
                Play u;  // swung across to another target, the wrist rolling along
                ready(u, gun);
                for (int k = 1; k <= 0.18f * hz + 0.5f; ++k) {
                    const float share = std::min(1.0f, k / (0.18f * hz));
                    u.aim[gun] = sign * 95 * share;
                    u.tilt[gun] = sign * 75 * share;
                    u.Step(1 / hz);
                }
                u.Run(0.5f);
                aimed += !u.events.empty();
                // The AC rolls about the gun's own barrel, which is a roll in the world but not of the hand.
                Play s;
                ready(s, gun);
                for (int k = 0; k < hz; ++k) {
                    s.turn = vr::QMul(s.turn, vr::AxisAngle({0, 0, 1}, sign * 8.0f / hz));
                    s.Step(1 / hz);
                }
                spun += !s.events.empty();
                if (hz < 60) continue;
                Play t;
                ready(t, gun);
                t.tilt[gun] = sign * 90;
                t.Step(1 / hz);
                t.Run(1);
                jumped += !t.events.empty();
            }
        }
    }
    Check(thrown == runs, "a gun rolled 85 degrees in 0.18 s, and back: its part-used magazine is thrown out, once, 45 to 125 Hz");
    Check(slow == 0, "rolled as far in 0.7 s: nothing");
    Check(aimed == 0, "aimed round by 100 degrees in 0.15 s, also with the wrist rolling along: nothing");
    Check(spun == 0, "the AC spinning: nothing");
    Check(jumped == 0, "the tracking turning the gun in one step: nothing");
    auto none = [&](const char* what, auto put) {
        Play p;
        ready(p, 1);
        put(p);
        p.Clear();
        turn(p, &p.tilt[1], 85, 0.18f, 90);
        p.Run(0.5f);
        Check(p.Count(Event::OldOut) == 0 && p.ammo[1].inMagazine > 0, what);
    };
    none("`eject off`, as it is without the word: nothing", [](Play& p) { p.c.flick = 0; });
    none("a full magazine: nothing", [](Play& p) { p.ammo[1].inMagazine = 30; });
    none("the trigger held: nothing", [](Play& p) { p.trigger[1] = true; p.Run(0.1f); });
    none("the thumb off its rest: nothing", [](Play& p) { p.rest[1] = false; p.Run(0.5f); });
    none("right at the hip, on its way to a holster: nothing", [](Play& p) { p.Move(1, p.Hip(1), 0.4f); });
    none("nothing in reserve: it would stay empty: nothing", [](Play& p) { p.ammo[1].reserve = 0; p.Run(0.1f); });
    none("a hand that carries the other's magazine: nothing", [](Play& p) {
        p.ammo[0].inMagazine = 0;
        p.rest[1] = false;
        p.Grab(1, 1);
        p.Move(1, Play::Front(1) + V3{25, 0, 10}, 0.3f);
    });
    {
        Play p;
        ready(p, 1);
        p.ejects = false;
        bool told = false;
        p.each = [&] { told = told || p.out.noEject; };
        turn(p, &p.tilt[1], 85, 0.18f, 90);
        p.Run(0.5f);
        Check(p.events.empty() && told, "nobody to take it out (`hold off`): nothing, and it can be said");
        // The game never takes it out: after a while it may be thrown again, and until then the hands get no other.
        Play q;
        ready(q, 1);
        q.takes = -1;
        turn(q, &q.tilt[1], 85, 0.18f, 90);
        turn(q, &q.tilt[1], 0, 0.3f, 90);
        q.Run(1);
        turn(q, &q.tilt[1], 85, 0.18f, 90);
        turn(q, &q.tilt[1], 0, 0.3f, 90);
        const bool once = q.Count(Event::OldOut) == 1;
        q.Grab(0, 0);
        const bool nothing = q.Count(Event::Grabbed) == 0;
        q.Run(2.5f);
        turn(q, &q.tilt[1], 85, 0.18f, 90);
        q.Run(0.1f);
        Check(once && nothing && q.Count(Event::OldOut) == 2, "the game does not take it out: no other magazine, and after 3 s it may be thrown again");
    }
    {
        Play p;  // the whole of it: thrown out, another taken, slammed in
        ready(p, 1);
        turn(p, &p.tilt[1], 85, 0.18f, 90);
        turn(p, &p.tilt[1], 0, 0.3f, 90);
        p.Grab(0, 0);
        p.Move(0, p.AtWell(0) + V3{-10, -10, 0}, 0.5f);
        p.Run(1);
        Check(p.Said({Event::OldOut, Event::Grabbed, Event::MagnetOn, Event::Seated}) && p.ammo[1].inMagazine == 30 && p.ammo[1].reserve == 82,
              "thrown out with 12 in it, another put in: full, and none of the 12 lost");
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
    s.Step(true, 0.01f, c);
    s.Eject();
    Check(s.Now().inMagazine == 0 && s.Now().reserve == 141, "sim: thrown out, its rounds are the reserve's");
    s.Seated(5);
    Check(s.Now().inMagazine == 35 && s.Now().magazineSize == 30 && s.Now().reserve == 106, "sim: a perfect one: 35 of 30, out of the reserve");
    c.simReserve = 3;
    s.Reset(c, 1);
    s.Eject();
    s.Seated(5);
    Check(s.Now().inMagazine == 33 && s.Now().reserve == 0, "sim: never more than there are");
    {
        // run65: the left arm's energy sword got a made-up magazine of 30, and the picture the made-up weapon 4026531842.
        Config d;
        SimWeapon w;
        w.Reset(d, 0xF0000002u);
        Ammo sword;
        sword.ok = true;
        sword.feed = Feed::Heat;
        sword.weapon = 20010000;
        sword.inMagazine = sword.magazineSize = 1;
        Ammo got = w.Practice(sword, d);
        Check(got.ok && got.feed == Feed::Heat && got.weapon == 20010000 && got.magazineSize == 1, "sim: a sword gets no made-up magazine");
        Ammo rifle;
        rifle.ok = true;
        rifle.feed = Feed::Magazine;
        rifle.weapon = 10020100;
        rifle.inMagazine = rifle.magazineSize = 40;
        got = w.Practice(rifle, d);
        Check(got.weapon == 10020100 && got.magazineSize == 30 && got.reserve == 150, "sim: a rifle plays with 30 made-up rounds under its own id");
        w.Step(true, 0.01f, d);
        Check(w.Practice(rifle, d).inMagazine == 29 && w.Practice(Ammo{}, d).inMagazine == 29 && w.Practice(Ammo{}, d).weapon == 10020100,
              "sim: they are the hands' own to shoot, also while the game's are not read");
        rifle.weapon = 10030000;
        rifle.feed = Feed::Single;
        got = w.Practice(rifle, d);
        Check(got.weapon == 10030000 && got.feed == Feed::Single && got.inMagazine == rifle.inMagazine, "sim: a single-shot weapon stays the game's");
        Play p;
        p.ammo[1] = w.Practice(sword, d);
        p.Full(0);
        p.trigger[1] = true;
        p.Grab(0, 0);
        Check(p.events.empty() && !p.out.flow.withhold[1], "sim: no magazine for a sword, and its trigger is the game's");
    }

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
    namespace hh = rv::holsterhold;
    pad = {};
    pad.buttons = static_cast<uint16_t>(hh::kGripButton[0] | hh::kGripButton[1] | 0x1000);
    p = pad;
    th::Apply(&p, 1250);
    Check(p == pad, "hooks: no part in a hand: both grips are the shoulders'");
    th::PublishGrips(true, false, 1260);
    th::Apply(&p, 1270);
    rv::padmap::XPad b = pad;
    th::Buttons(&b, 1270);
    Check(p.buttons == (hh::kGripButton[1] | 0x1000) && b.buttons == p.buttons, "hooks: the left hand has a part: its grip fires no shoulder weapon");
    p = pad;
    th::Apply(&p, 1420);
    Check(p == pad, "hooks: ... and over 150 ms old it does again");
    th::PublishGrips(false, false, 1430);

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

// ---- The weapon's own parts (PartWork.h) ------------------------------------------------------------------------------

constexpr float kMetre = 100 / 8.19f;  // a metre of the AC's is so many cm of the player's

// The rifle of run68: a cover on top, ahead of the grip, that stands 0.4 m off the gun. `i`: the arm that holds it.
WeaponPlan Cover(int i, float travel = 0.4f, bool sure = true) {
    const float up = i ? 1.0f : -1.0f;  // the left gun's upper side is at -y
    WeaponPlan w;
    w.ok = true;
    w.weapon = 100 + i;
    w.seconds = 1.5f;
    w.parts = 1;
    PartStep& s = w.part[0];
    s.bone = 3;
    s.kind = PartKind::Press;
    s.along = {0, -up, 0};
    s.travel = travel;
    s.touch = {0.9f, 0.7f * up, 0};
    s.shut.t = {0.9f, 0.3f * up, 0};
    s.open.t = {0.9f, 0.7f * up, 0};
    s.openAt = 0.4f;
    s.shutAt = 0.9f;
    s.touchSure = sure ? 1.0f : 0.0f;
    return w;
}
void Give(Play* p, int i, WeaponPlan w) {
    p->plan[i] = w;
    p->havePlan[i] = true;
}
// The hand's place from the neck, cm, for a place in gun i's own frame (metres).
V3 InGun(const Play& p, int i, V3 at) {
    const Pose3 w = OutOf(PoseOf(p.Gun(i)), {at, {}});
    return Into({p.ac, p.turn}, w).pos * (100 / p.scale);
}
// A hand whose palm is `past` cm behind the face of gun i's part k as it stands open (under 0: before it).
V3 AtPart(const Play& p, int i, int k, float past) {
    const PartStep& s = p.plan[i].part[std::min(k, kMostParts - 1)];
    return InGun(p, i, s.touch + s.along * ((past - kPalm) / kMetre));
}
// A plan of any kind, for the random play.
void AnyPlan(Play* p, int i, int n) {
    WeaponPlan w = Cover(i, n % 5 == 0 ? 0.05f : 0.2f + 0.1f * (n % 4), n % 2 == 0);
    w.parts = 1 + n % 3;
    for (int k = 1; k < w.parts; ++k) w.part[k] = w.part[0];
    PartStep& last = w.part[w.parts - 1];
    last.kind = n % 4 == 1 ? PartKind::Pull : n % 4 == 2 ? PartKind::Turn : PartKind::Press;
    if (n % 4 == 1) last.along = {-1, 0, 0};
    if (n % 4 == 3) last.along = {-0.86f, i ? -0.51f : 0.51f, 0};
    last.shut.r0 = {0.8f, 0.6f, 0};
    last.shut.r1 = {-0.6f, 0.8f, 0};
    Give(p, i, w);
}
// Gun i has just run empty; the other gun is full.
void Empty(Play* p, int i) {
    p->Full(1 - i);
    p->Fill(i, 1, 150);
    p->Run(0.1f);
    p->ammo[i].inMagazine = 0;
}
void TillSeated(Play* p) {
    const int n = p->Count(Event::Seated);
    for (int k = 0; k < 300 && p->Count(Event::Seated) == n; ++k) p->Step();
}
// ... its magazine is put in, slowly, by the other hand, which stays under the gun.
void SeatIn(Play* p, int i) {
    p->Grab(1 - i, 1 - i);
    p->Move(1 - i, p->AtWell(1 - i) + V3{0, -14, 0}, 0.5f);
    if (p->events.back() != Event::Seated) TillSeated(p);
}
// The hand goes round the gun, to before the part.
void Over(Play* p, int i, float seconds = 0.4f) {
    const int h = 1 - i;
    p->Move(h, AtPart(*p, i, 0, 2) + V3{h ? 26.0f : -26.0f, 0, 0}, seconds * 0.5f);
    p->Move(h, AtPart(*p, i, 0, -9), seconds * 0.5f);
}
// A gun with a cover, its magazine in and the cover up; the hand still under it.
void Ready(Play* p, int i, const WeaponPlan& w) {
    Give(p, i, w);
    Empty(p, i);
    SeatIn(p, i);
}

void PartsByHand() {
    for (int i = 0; i < 2; ++i) {
        for (int run = 0; run < 3; ++run) {
            Play p;
            if (run == 1) p.speed = {60, -11, 59};
            if (run == 2) p.tilt[i] = 35, p.aim[i] = 25;  // the gun held crooked
            Give(&p, i, Cover(i));
            Empty(&p, i);
            const float at = p.now;
            float up = -1, held = -1;
            bool shutBefore = true, out = true;
            p.each = [&] {
                const PartsWanted& w = p.out.parts;
                if (held < 0 && w.hold[i]) held = p.now - at;
                if (p.Count(Event::PartUp) == 0) shutBefore = shutBefore && w.open[i][0] == 0;
                else if (up < 0) up = p.now - at;
                out = out && (!w.hold[i] || (w.magazineOut[i] && w.weapon[i] == 100u + i));
            };
            p.Run(1);
            p.each = nullptr;
            Check(held >= 0 && held < 0.03f && out && shutBefore && up > 0.58f && up < 0.65f && p.out.parts.open[i][0] == 1 && !p.out.parts.hold[1 - i],
                  i ? "right gun empty: its cover springs up when the game's own would, and stays up" : "left gun empty: the same");
            SeatIn(&p, i);
            Check(p.Said({Event::OldOut, Event::PartUp, Event::Grabbed, Event::MagnetOn, Event::Seated}) && p.Last().partsLeft == 1 && !Loads(p.Last()) &&
                      p.Last().stage == Stage::Parts && p.Last().hand == static_cast<Arm>(1 - i) && p.loads[i] == 0 && !p.out.parts.magazineOut[i],
                  "the magazine is in: the weapon is not loaded yet, a part is still open");
            p.trigger[i] = true;
            p.Run(0.1f);
            p.trigger[i] = false;
            Check(p.out.flow.withhold[i] && p.Last().event == Event::DryFire && p.Last().part == 0, "its trigger clicks: the cover is open");
            p.rest[1 - i] = false;
            Over(&p, i);
            Check(p.Count(Event::PartTouched) == 0 && p.out.parts.open[i][0] == 1, "round the gun, past its side, to over the cover: it has not moved");
            // Down slowly, the cover under the palm: never further than the hand.
            const float way = 0.4f * kMetre;
            bool honest = true;
            float part = 0;
            for (float past = -9; past < way && p.loads[i] == 0; past += 8 * kStep) {
                p.hand[1 - i] = AtPart(p, i, 0, past);
                p.Step();
                const float gone = (1 - p.out.parts.open[i][0]) * way;
                if (gone < 0.74f * way) honest = honest && std::fabs(gone - std::max(past, 0.0f)) < 0.05f;
                else part = std::max(part, past);
            }
            Check(honest && part < 0.82f * way, "pressed slowly: it goes with the hand, no further and no less, and snaps shut in its last quarter");
            Check(p.Count(Event::PartTouched) == 1 && p.Last().event == Event::PartShut && p.Last().byHand && p.Last().partsLeft == 0 && Loads(p.Last()) &&
                      !p.Last().perfect && p.Last().bonus == 0 && p.loads[i] == 1 && p.ammo[i].inMagazine == 30 && p.ammo[i].reserve == 120 && !p.ofPull,
                  "... and with that click it is loaded: 30 of 150");
            p.Run(0.5f);
            Check(p.out.flow.stage == Stage::Idle && p.out.flow.pull == 0 && !p.out.parts.hold[i] && !p.out.flow.withhold[i] && p.pulls < 8,
                  "then the parts are the game's again, the hand the player's, the trigger free");
            if (p.pulls >= 8) std::printf("      the drawn hand jumped %.1f cm\n", p.pulls);
        }
    }
    {
        // The hand that is over the gun, whatever it holds or does: "even if it's occupied".
        Play p;
        p.trigger[0] = p.grip[0] = true;  // it fires its own gun, and its shoulder weapon
        Ready(&p, 1, Cover(1));
        Over(&p, 1);
        p.Move(0, AtPart(p, 1, 0, 6), 0.5f);
        Check(p.loads[1] == 1 && p.Last().byHand && !p.out.flow.withhold[0] && !p.out.partGrip[0], "a hand that fires its own gun, thumb and grip down, shuts it as well");
        // The wrong hand: with two arms that is the gun's own.
        Play q;
        Ready(&q, 1, Cover(1));
        q.Move(0, q.Hip(0), 0.4f);
        const V3 mid = q.hand[1];
        q.each = [&] { q.hand[1] = mid + V3{std::sin(q.now * 20) * 12, std::cos(q.now * 17) * 12, 0}; };
        q.Run(2);
        q.each = nullptr;
        Check(q.Count(Event::PartTouched) == 0 && q.loads[1] == 0 && q.out.parts.open[1][0] == 1, "the gun's own hand shaking it about: nothing");
        // The gun brought up against a hand that stays where it is.
        q.hand[1] = mid;
        q.Move(0, AtPart(q, 1, 0, -10), 0.4f);
        const V3 still = q.hand[0];
        q.Move(1, mid + V3{0, 16, 0}, 0.4f);
        Check(q.hand[0].y == still.y && q.loads[1] == 1 && q.Last().byHand, "the gun lifted against a hand that stays: shut");
    }
    {
        // Let go on the way.
        Play p;
        Ready(&p, 1, Cover(1));
        p.c.partsWait = 30;
        Over(&p, 1);
        const float way = 0.4f * kMetre;
        p.Move(0, AtPart(p, 1, 0, way * 0.4f), 0.4f);
        const float at40 = p.out.parts.open[1][0];
        p.Move(0, AtPart(p, 1, 0, way * 0.4f) + V3{-30, 0, 0}, 0.15f);  // off to the side
        p.Run(0.2f);
        Check(Near(at40, 0.6f, 0.03f) && p.out.parts.open[1][0] == 1 && p.loads[1] == 0, "let go at 40 %: it springs up again");
        p.Move(0, AtPart(p, 1, 0, -8), 0.3f);
        p.Move(0, AtPart(p, 1, 0, way * 0.4f), 0.3f);
        p.Move(0, AtPart(p, 1, 0, -8), 0.3f);
        Check(p.out.parts.open[1][0] == 1 && p.loads[1] == 0, "raised again with the hand still over it: it follows it up, and does not stick");
        p.Move(0, AtPart(p, 1, 0, way * 0.6f), 0.3f);
        p.Move(0, AtPart(p, 1, 0, -8), 0.3f);
        p.Run(0.3f);
        Check(Near(p.out.parts.open[1][0], 0.4f, 0.03f) && p.loads[1] == 0, "let go at 60 %: it stays there");
        p.Move(0, AtPart(p, 1, 0, way * 0.55f), 0.2f);
        Check(Near(p.out.parts.open[1][0], 0.4f, 0.03f), "... and moves no more until the hand is there again");
        p.Move(0, AtPart(p, 1, 0, way * 0.8f), 0.2f);
        p.Run(0.1f);
        Check(p.loads[1] == 1 && p.Last().byHand, "... and then goes home");
    }
    {
        // From under the gun, where the magazine went in: up past it, waved across it.
        Play p;
        Ready(&p, 1, Cover(1));
        p.c.partsWait = 30;
        p.Move(0, AtPart(p, 1, 0, 24), 0.3f);
        p.Move(0, AtPart(p, 1, 0, -14), 0.5f);
        Check(p.loads[1] == 0 && p.Count(Event::PartTouched) == 0, "a hand that comes up from under the gun goes past the cover: nothing");
        const V3 side = AtPart(p, 1, 0, 3);
        p.Move(0, side + V3{-30, 0, 0}, 0.3f);
        p.Move(0, side + V3{30, 0, 0}, 0.3f);
        Check(p.loads[1] == 0 && p.out.parts.open[1][0] == 1, "a hand waved across it: nothing");
        p.Move(0, AtPart(p, 1, 0, 1.5f) + V3{-20, 0, 0}, 0.3f);
        p.Move(0, AtPart(p, 1, 0, 11), 0.25f);
        const bool past = p.loads[1] == 0;
        p.Move(0, AtPart(p, 1, 0, -2) + V3{-20, 0, 0}, 0.3f);
        p.Move(0, AtPart(p, 1, 0, 8), 0.25f);
        p.Run(0.1f);
        Check(past && p.loads[1] == 1, "from the side and down: under the shut cover as it gets there, nothing; a little past its face, it is taken along");
        int hit[3] = {};
        const float aside[3] = {9, 16, 16};
        for (int k = 0; k < 3; ++k) {
            Play q;
            Ready(&q, 1, Cover(1, 0.4f, k != 2));
            Over(&q, 1);
            q.Move(0, AtPart(q, 1, 0, -9) + V3{aside[k], 0, 0}, 0.2f);
            q.Move(0, AtPart(q, 1, 0, 7) + V3{aside[k], 0, 0}, 0.3f);
            q.Run(0.1f);
            hit[k] = q.loads[1];
        }
        Check(hit[0] == 1, "9 cm beside it: a palm's width, shut");
        Check(hit[1] == 0 && hit[2] == 1, "16 cm beside it: past it, unless the plan is not sure of the place");
    }
    {
        // Any speed, any frame rate: a strike that goes through the whole way between two frames.
        int hit = 0, all = 0;
        for (float fps : {30.0f, 45.0f, 72.0f, 90.0f, 120.0f})
            for (float speed : {25.0f, 60.0f, 150.0f, 400.0f, 800.0f})
                for (float aside : {0.0f, 6.0f}) {
                    Play p;
                    Ready(&p, 1, Cover(1));
                    Over(&p, 1);
                    ++all;
                    for (float past = -9; past < 20; past += speed / fps) {
                        p.hand[0] = AtPart(p, 1, 0, past) + V3{aside, 0, 0};
                        p.Step(1 / fps);
                    }
                    for (int k = 0; k < 10; ++k) p.Step(1 / fps);
                    hit += p.loads[1] == 1 && p.Last().byHand;
                }
        Check(hit == all, "25 to 800 cm/s, 30 to 120 frames a second: shut, every time");
        if (hit != all) std::printf("      %d of %d\n", hit, all);
    }
}

// ---- Straight into the gun ----

void Slam(Play* p);

// A cover that goes home on a slant, 0.43 m back and 0.255 m down: 6.1 cm of the hand's, 3.1 of them down. Made up.
WeaponPlan Slanted(int i) {
    const float up = i ? 1.0f : -1.0f;
    WeaponPlan w = Cover(i, 0.5f);
    PartStep& s = w.part[0];
    s.along = {-0.86023f, -0.5099f * up, 0};
    s.shut.t = {0.1f, 0.55f * up, 0};
    s.open.t = s.shut.t - s.along * s.travel;
    s.touch = s.open.t;
    return w;
}
// The hand with its palm so many cm further into the gun than the open part's face, ahead along the barrel, and across it.
V3 InTo(const Play& p, int i, float past, float ahead = 0, float across = 0) {
    const PartStep& s = p.plan[i].part[0];
    return InGun(p, i, s.touch + V3{ahead, (i ? -1.0f : 1.0f) * (past - kPalm), across} * (1 / kMetre));
}
// Its magazine is in, the cover up, the hand high over it; nobody shuts it for a long time.
Play Slant(int i, const WeaponPlan& w, float tilt = 0) {
    Play p;
    p.c.partsWait = 30;
    p.tilt[i] = tilt;
    Ready(&p, i, w);
    p.Move(1 - i, InTo(p, i, 3, 0, 26), 0.25f);
    p.Move(1 - i, InTo(p, i, -9, 0, 26), 0.25f);
    p.Move(1 - i, InTo(p, i, -9), 0.25f);
    return p;
}

void PartsStraight() {
    for (int i = 0; i < 2; ++i) {
        const float up = i ? 1.0f : -1.0f;
        const Way way(Slanted(i).part[0], 0.0819f, 11, up);
        Check(way.into && Near(way.in.y, -up) && Near(way.length, 6.105f, 0.01f) && Near(way.inward, 3.11f, 0.01f) && Near(way.sinks, way.inward),
              i ? "a cover on a slant on the right gun: its own way, or half as far straight down" : "the left gun, mirrored: the same, down is its own +y");
        for (float tilt : {0.0f, 35.0f}) {
            // Straight down, slowly.
            Play p = Slant(i, Slanted(i), tilt);
            Check(p.Count(Event::PartTouched) == 0 && p.out.parts.open[i][0] == 1, "over it: it has not moved");
            bool honest = true;
            float shutAt = -1, touchedAt = -99;
            for (float past = -9; past < 8 && shutAt < 0; past += 8 * kStep) {
                p.hand[1 - i] = InTo(p, i, past);
                p.Step();
                if (touchedAt < -9 && p.Count(Event::PartTouched)) touchedAt = past;
                const float gone = 1 - p.out.parts.open[i][0];
                if (gone < 0.74f) honest = honest && std::fabs(gone - std::max(past, 0.0f) / way.inward) < 0.02f;
                if (p.loads[i]) shutAt = past;
            }
            Check(honest && touchedAt >= 0 && touchedAt < 0.1f, "straight down, slowly: it moves when the palm is on it, by the palm's share of the 3 cm");
            Check(shutAt > 0.74f * way.inward && shutAt < way.inward && p.Last().byHand && p.shut[i].straight && !p.shut[i].slap && p.ammo[i].inMagazine == 30,
                  "... and is shut in its last quarter: loaded");
        }
        {
            // Along its own way, and halfway between.
            Play p = Slant(i, Slanted(i));
            p.Move(1 - i, AtPart(p, i, 0, -7), 0.2f);
            float own = -1;
            for (float past = -7; past < 9 && own < 0; past += 8 * kStep) {
                p.hand[1 - i] = AtPart(p, i, 0, past);
                p.Step();
                if (p.loads[i]) own = past;
            }
            Check(own > 0.74f * way.length && own < way.length, "back and down along its own way: that whole way, as before");
            Play q = Slant(i, Slanted(i));
            for (float past = -9; past < 5; past += 8 * kStep) {
                q.hand[1 - i] = InTo(q, i, past, -std::max(past, 0.0f));
                q.Step();
            }
            Check(q.loads[i] == 1 && q.Last().byHand, "down, and as far back with it: shut");
            // Back over 2 cm of the way first, then down.
            Play r = Slant(i, Slanted(i));
            for (float t = 0; t < 1; t += kStep) {
                r.hand[1 - i] = InTo(r, i, t < 0.5f ? -9 + 20 * t : 1 + 8 * (t - 0.5f), t < 0.5f ? 0 : -8 * std::min(t - 0.5f, 0.25f));
                r.Step();
            }
            Check(r.loads[i] == 1, "slid back and pressed: shut");
        }
        {
            // A slap: in at 2 m/s, no deeper than 1.8 cm, and up again.
            Play p = Slant(i, Slanted(i));
            const float t0 = p.now;
            for (float past = -9; past < 1.8f; past += 200 * kStep) {
                p.hand[1 - i] = InTo(p, i, std::min(past, 1.8f));
                p.Step();
            }
            p.hand[1 - i] = InTo(p, i, 1.8f);
            p.Step();
            p.Move(1 - i, InTo(p, i, -9), 0.1f);
            Check(p.loads[i] == 1 && p.shut[i].slap && p.now - t0 < 0.4f, "slapped: 1.8 cm of the 3 are enough");
            // The same way slowly is no slap.
            Play q = Slant(i, Slanted(i));
            q.Move(1 - i, InTo(q, i, 1.4f), 0.5f);
            q.Move(1 - i, InTo(q, i, -9), 0.3f);
            q.Run(0.2f);
            Check(q.loads[i] == 0 && q.out.parts.open[i][0] == 1, "half the way at leisure, and up again: it springs up with the hand");
        }
        {
            // The gun lifted against a palm that stays.
            Play p = Slant(i, Slanted(i));
            const V3 still = p.hand[1 - i], gun = p.hand[i];
            p.Move(i, gun + V3{0, 14, 0}, 0.5f);
            Check(p.hand[1 - i].y == still.y && p.loads[i] == 1 && p.shut[i].straight, "the gun lifted against a still palm: shut");
        }
    }
    {
        // A hand that rests: on the open part, on the gun beside and under it, and one that is there when its turn comes.
        const float place[4][3] = {{0.4f, 0, 0}, {2.5f, 0, 6}, {6, 0, 5}, {5, -8, 0}};
        for (const auto& at : place) {
            Play p = Slant(1, Slanted(1));
            p.Move(0, InTo(p, 1, at[0], at[1], at[2] + 26), 0.3f);  // from the side, at that height
            p.Move(0, InTo(p, 1, at[0], at[1], at[2]), 0.3f);
            const float t0 = p.now;
            p.each = [&] {
                const float t = p.now - t0;
                p.hand[0] = InTo(p, 1, at[0] + 0.5f * std::sin(t * 3), at[1] + 0.6f * std::sin(t * 2), at[2] + 0.6f * std::cos(t * 2.6f));
            };
            p.Run(6);
            Check(p.loads[1] == 0 && p.out.parts.open[1][0] > 0.4f, "a hand that rests there, breathing: not shut");
            if (p.loads[1] || p.out.parts.open[1][0] <= 0.4f) std::printf("      at %g %g %g: %.2f open\n", at[0], at[1], at[2], p.out.parts.open[1][0]);
            p.each = nullptr;
        }
        Play p = Slant(1, Slanted(1));
        p.Move(0, InTo(p, 1, 0.3f), 0.4f);
        p.Move(0, InTo(p, 1, 3.4f), 0.4f);
        Check(p.loads[1] == 1, "... and when it presses, it is");
    }
    {
        // A hand that passes over it: across and along the barrel, both ways, at any height and speed, on a shallow arc.
        int shut = 0, all = 0;
        for (float height : {-2.0f, 0.0f, 0.4f, 1.0f, 2.0f, 4.0f})
            for (float dip : {0.0f, 2.0f})
                for (float seconds : {0.15f, 0.5f, 1.5f})
                    for (int side = 0; side < 4; ++side) {
                        Play p = Slant(1, Slanted(1));
                        const auto at = [&](float u) {
                            const float past = height + dip * (1 - u * u), s = (side & 1 ? -30.0f : 30.0f) * u;
                            return side < 2 ? InTo(p, 1, past, 0, s) : InTo(p, 1, past, s, 0);
                        };
                        // It comes to its beginning high over the gun.
                        p.Move(0, InTo(p, 1, -30), 0.3f);
                        p.Move(0, at(-1) + V3{0, 25, 0}, 0.3f);
                        p.Move(0, at(-1), 0.3f);
                        const int n = std::max(1, static_cast<int>(seconds / kStep));
                        for (int k = 0; k <= n; ++k) {
                            p.hand[0] = at(-1 + 2.0f * k / n);
                            p.Step();
                        }
                        p.Run(0.3f);
                        // From ahead, and three quarters of its height too low: that hits its front and pushes it back.
                        const bool struck = side == 3 && height + dip > 2.3f;
                        ++all;
                        if (p.loads[1] && !struck) {
                            ++shut;
                            std::printf("      passing at %g, dip %g, %g s, way %d: shut\n", height, dip, seconds, side);
                        }
                    }
        Check(shut == 0 && all == 144, "passing over it, across and along: not shut");
    }
    {
        // From under the gun, where the magazine went in: up beside it and down again, past it.
        Play p;
        p.c.partsWait = 30;
        Ready(&p, 1, Slanted(1));
        p.Move(0, InTo(p, 1, 30, 0, 9), 0.3f);
        p.Move(0, InTo(p, 1, 5, 0, 7), 0.4f);
        p.Move(0, InTo(p, 1, 30, 0, 9), 0.4f);
        Check(p.loads[1] == 0, "up beside the gun to under the cover's face, and down again: nothing");
        p.Move(0, InTo(p, 1, 30), 0.3f);
        p.Move(0, InTo(p, 1, -14), 0.5f);
        Check(p.loads[1] == 0 && p.out.parts.open[1][0] == 1, "up from below, through it: nothing");
        p.Move(0, InTo(p, 1, 4), 0.3f);
        Check(p.loads[1] == 1, "... and down on it: shut");
    }
    {
        int hit = 0, all = 0;
        for (float fps : {30.0f, 45.0f, 72.0f, 90.0f, 120.0f})
            for (float speed : {12.0f, 60.0f, 150.0f, 400.0f, 800.0f})
                for (float aside : {0.0f, 6.0f, 9.0f}) {
                    Play p = Slant(1, Slanted(1));
                    p.Move(0, InTo(p, 1, -9, 0, aside), 0.1f);
                    ++all;
                    for (float past = -9; past < 20; past += speed / fps) {
                        p.hand[0] = InTo(p, 1, past, 0, aside);
                        p.Step(1 / fps);
                    }
                    for (int k = 0; k < 10; ++k) p.Step(1 / fps);
                    hit += p.loads[1] == 1 && p.Last().byHand;
                }
        Check(hit == all, "straight down at 12 to 800 cm/s, 30 to 120 frames a second, up to 9 cm beside it: shut, every time");
        if (hit != all) std::printf("      %d of %d\n", hit, all);
    }
    {
        // Slammed in, then the cover slapped straight down: perfect.
        Play p;
        Give(&p, 1, Slanted(1));
        Empty(&p, 1);
        p.Run(0.8f);
        p.Grab(0, 0);
        Slam(&p);
        p.Move(0, InTo(p, 1, 3, 0, 26), 0.2f);
        p.Move(0, InTo(p, 1, -9), 0.3f);
        p.Move(0, InTo(p, 1, 4), 0.1f);
        p.Run(0.2f);
        Check(p.loads[1] == 1 && p.Last().perfect && p.ammo[1].inMagazine == 35 && p.shut[1].slap, "slammed in and slapped shut: perfect, 35 of 30");
    }
    {
        // One that only slides along the barrel: no way into the gun.
        WeaponPlan w = Slanted(1);
        PartStep& s = w.part[0];
        s.along = {1, 0, 0};
        s.shut.t = s.open.t + s.along * s.travel;
        Check(!Way(s, 0.0819f, 11).into && !Way(Cover(1).part[0], 0.0819f, 11).into, "a slide has no way straight in, and a cover that goes straight down needs none");
        Play p = Slant(1, w);
        p.Move(0, InTo(p, 1, 9), 0.4f);
        p.Run(0.2f);
        Check(p.loads[1] == 0 && p.out.parts.open[1][0] == 1, "a slide pressed down on: nothing");
        // A hatch on the gun's side: toward the barrel.
        s.touch = {0.5f, 0.3f, -0.6f};
        s.along = {-0.8f, 0, 0.6f};
        s.open.t = s.touch;
        s.shut.t = s.open.t + s.along * s.travel;
        const Way hatch(s, 0.0819f, 11);
        Check(hatch.into && hatch.in.z > 0.98f && std::fabs(hatch.in.y) < 0.2f, "a hatch on a side: straight in is toward the barrel's line");
        Play q;
        q.c.partsWait = 30;
        Ready(&q, 1, w);
        const auto at = [&](float past) { return InGun(q, 1, s.touch + hatch.in * ((past - kPalm) / kMetre)); };
        q.Move(0, at(-12), 0.4f);
        q.Move(0, at(-3), 0.2f);
        const bool before = q.loads[1] == 0;
        q.Move(0, at(4), 0.4f);
        q.Run(0.1f);
        Check(before && q.loads[1] == 1 && q.shut[1].straight, "... pushed so: shut");
    }
    {
        // The AC's palm lies on it all the way, wherever the player's goes, and never jumps.
        Play p = Slant(1, Slanted(1));
        p.pulls = 0;
        float off = 0;
        int on = 0;
        p.each = [&] {
            const Flow& f = p.out.flow;
            if (!p.out.partTouched[1] || f.pull < 0.999f || p.now < 0) return;
            const V3 palm = Into(PoseOf(p.Gun(1)), PoseOf(f.pullTo)).pos * kMetre;
            const PartStep& s = p.plan[1].part[0];
            const V3 part = (s.touch + s.along * (s.travel * (1 - p.out.parts.open[1][0]))) * kMetre + V3{0, kPalm, 0};
            off = std::max(off, vr::Len(palm - part));
            ++on;
        };
        p.Move(0, InTo(p, 1, 2), 0.8f);
        p.Move(0, InTo(p, 1, 6), 0.4f);
        p.Run(0.4f);
        p.each = nullptr;
        std::printf("      on it for %d steps, at most %.1f cm off its middle; the drawn hand moved %.1f cm a step at most\n", on, off, p.pulls);
        Check(p.loads[1] == 1 && on > 10 && off < 2.5f && p.pulls < 5, "pressed straight down: the AC's palm rides back with the cover, without a jump");
    }
}

// The magazine slammed up from 40 cm under the well.
void Slam(Play* p) {
    const V3 from = p->AtWell(0) + V3{0, -40, 0};
    p->Move(0, from, 0.5f);
    for (float u = 0; u < 1 && p->Count(Event::Seated) == 0; u += kStep) {
        p->hand[0] = from + V3{0, std::min(40.0f, u * 170), 0};
        p->Step();
    }
}
// ... or not, then the cover struck or pressed.
Play Whole(bool slam, float after, float speed, float perfectParts = 1.2f) {
    Play p;
    p.c.perfectParts = perfectParts;
    Give(&p, 1, Cover(1));
    Empty(&p, 1);
    p.Run(0.8f);
    if (slam) {
        p.Grab(0, 0);
        Slam(&p);
    } else {
        SeatIn(&p, 1);
    }
    Over(&p, 1, after);
    for (float past = -9; past < 8; past += speed * kStep) {
        p.hand[0] = AtPart(p, 1, 0, past);
        p.Step();
    }
    p.Run(0.2f);
    return p;
}

void PartsPerfect() {
    const Play best = Whole(true, 0.5f, 90);
    Check(best.loads[1] == 1 && best.Last().perfect && best.Last().byHand && best.Last().bonus == 5 && best.ammo[1].inMagazine == 35 && best.ammo[1].reserve == 115,
          "slammed in, and the cover struck shut in one go within a second: perfect, 35 of 30");
    int seatedPerfect = 0, early = 0;
    for (const Flow& f : best.flows) {
        seatedPerfect += f.event == Event::Seated && f.perfect && f.partsLeft == 1;
        early += f.event == Event::Seated && f.bonus > 0;
    }
    Check(seatedPerfect == 1 && early == 0, "... the slam is told as it happens, its rounds come with the last part");
    const Play slow = Whole(true, 0.5f, 9), late = Whole(true, 1.6f, 90), soft = Whole(false, 0.5f, 90);
    Check(slow.loads[1] == 1 && !slow.Last().perfect && slow.ammo[1].inMagazine == 30, "slammed in, then pressed slowly: loaded, no bonus");
    Check(late.loads[1] == 1 && !late.Last().perfect && late.ammo[1].inMagazine == 30, "slammed in, struck too late: loaded, no bonus");
    Check(soft.loads[1] == 1 && !soft.Last().perfect && soft.ammo[1].inMagazine == 30, "seated by the magnet, then struck: loaded, no bonus");
    const Play only = Whole(true, 1.6f, 9, 0), wide = Whole(true, 1.6f, 90, 3);
    Check(only.Last().perfect && only.ammo[1].inMagazine == 35, "`perfect_parts off`: the slam alone brings it, with the last part");
    Check(wide.Last().perfect && wide.ammo[1].inMagazine == 35, "`perfect_parts 3`: that long after the slam");
    Play again;
    again.c.perfectParts = 5;
    Give(&again, 1, Cover(1));
    Empty(&again, 1);
    again.Run(0.8f);
    again.Grab(0, 0);
    Slam(&again);
    Over(&again, 1);
    again.Move(0, AtPart(again, 1, 0, 2), 0.1f);
    again.Move(0, AtPart(again, 1, 0, -9), 0.1f);
    again.Move(0, AtPart(again, 1, 0, 8), 0.1f);
    again.Run(0.1f);
    Check(again.loads[1] == 1 && !again.Last().perfect, "begun, let go and struck again: not in one go");
}

// The rifle's cover as a slide (PartSlide.h): at home all the time; gripped, pulled back, let go.
void Slide() {
    for (int i = 0; i < 2; ++i) {
        const int h = 1 - i;
        const float side = h ? 1.0f : -1.0f;
        WeaponPlan cover = Cover(i);
        PartStep& c = cover.part[0];  // the rifle's own numbers
        const float up = i ? 1.0f : -1.0f;
        c.shut.t = {0.05f, 0.55f * up, 0};
        c.open.t = c.touch = {0.52f, 0.79f * up, 0};
        c.along = {-0.885f, -0.466f * up, 0};
        c.travel = 0.525f;
        c.back = 0.27f;
        const WeaponPlan w = AsSlide(cover, static_cast<Arm>(i));
        const PartStep& s = w.part[0];
        Check(s.kind == PartKind::Pull && Near(s.travel, 0.27f) && Near(s.open.t.x, -0.22f) && Near(s.open.t.y, 0.55f * up) && Near(s.touch.x, -0.22f) &&
                  Near(s.touch.y, 0.55f * up) && s.along.x == -1,
              "a cover the game lifts is a slide: straight back along the barrel from where it lies");
        const auto on = [&](const Play& p, float share, V3 beside = {}) { return InGun(p, i, {0.05f - share * kRackHand / kMetre, 0.55f * up, 0}) + beside; };
        const auto ready = [&](Play* p) {
            Give(p, i, w);
            Empty(p, i);
            p->Run(1.2f);
        };
        {
            Play p;
            ready(&p);
            Check(p.Count(Event::PartUp) == 0 && p.out.parts.hold[i] && p.out.parts.magazineOut[i] && p.out.parts.open[i][0] == 0, "empty: it does not spring up, it is held where it lies");
            p.Move(h, on(p, 0, {side * 10, 6, 0}), 0.3f);
            p.Run(0.05f);
            Check(p.out.partGrip[h] && !p.out.partGrip[i], "a hand at it before the magazine is in: its grip is the gun's already");
            p.Move(h, on(p, 0, {side * 45, 0, 0}), 0.3f);
            Check(!p.out.partGrip[h], "... and away from it the shoulder weapon's");
            SeatIn(&p, i);
            Check(p.out.partAt[i] == 0 && p.loads[i] == 0 && p.out.partPulls[i] && !p.out.partPulls[h], "the magazine in: its turn, not loaded yet");
            p.Move(h, on(p, 0, {side * 9, 8, -7}), 0.4f);  // beside it, above it, and further along
            p.grip[h] = true;
            p.Step();
            Check(p.Count(Event::PartTouched) == 1 && p.out.partTouched[i] && p.out.partGrip[h], "gripped anywhere near: it is in the hand");
            PartTeeth teeth;
            int ticks = 0;
            p.each = [&] {
                Pulse tick;
                ticks += teeth.Next(p.out.partTouched[i] && p.out.partPulls[i], p.out.parts.open[i][0], Weight::Medium, &tick);
            };
            p.Move(h, on(p, 1.1f, {side * 9, 6, -7}), 0.15f);
            p.each = nullptr;
            Check(ticks == PartTeeth::kTeeth, "drawn back quickly: each of its teeth is felt");
            Check(p.out.parts.open[i][0] == 1 && p.Last().event == Event::PartUp && p.Last().byHand && p.loads[i] == 0 && p.ofPull, "pulled back, not quite straight: all the way, told");
            p.grip[h] = false;
            p.Run(0.1f);
            Check(p.out.parts.open[i][0] <= kBounce && p.Last().event == Event::PartShut && p.Last().byHand && p.loads[i] == 1 && p.ofPull && !p.out.partPulls[i], "let go: it snaps home, loaded");
            Check(!p.out.partGrip[h] && p.out.partAt[i] < 0, "... and the grip is the shoulder weapon's again, at once");
            p.Run(0.3f);
            Check(p.out.parts.open[i][0] == 0 && !p.out.partGrip[h], "... and still");
        }
        {
            Play p;
            ready(&p);
            p.grip[h] = true;  // held all along, the magazine's hand too
            SeatIn(&p, i);
            p.Run(0.3f);
            Check(p.Count(Event::PartTouched) == 0, "the hand that put the magazine in, its grip still closed: nothing taken yet");
            p.Move(h, on(p, 0, {side * 3, 4, 0}), 0.3f);
            p.Move(h, on(p, 1.2f, {side * 3, 4, 0}), 0.2f);
            p.grip[h] = false;
            p.Run(0.1f);
            Check(p.loads[i] == 1 && p.Last().byHand, "... a grip that was closed all the time takes it as well");
        }
        {
            Play p;
            ready(&p);
            SeatIn(&p, i);
            p.Move(h, on(p, 0), 0.3f);
            p.Run(0.5f);
            Check(p.Count(Event::PartTouched) == 0 && p.out.parts.open[i][0] == 0, "an open hand on it does nothing");
            p.grip[h] = true;
            p.Step();
            p.Move(h, on(p, 0.5f), 0.2f);
            p.grip[h] = false;
            p.Run(0.2f);
            Check(p.loads[i] == 0 && p.out.parts.open[i][0] == 0, "let go half way: home again, not loaded");
        }
    }
    // Its clock far from over: the shoulder weapon is not kept waiting for it.
    WeaponPlan slow = AsSlide(Cover(1), Arm::Right);
    slow.seconds = 8;
    Play p;
    Give(&p, 1, slow);
    Empty(&p, 1);
    p.Run(1.2f);
    SeatIn(&p, 1);
    const V3 at = InGun(p, 1, slow.part[0].shut.t);
    p.Move(0, at, 0.3f);
    p.grip[0] = true;
    p.Step();
    p.Move(0, at + (InGun(p, 1, slow.part[0].open.t) - at) * 3, 0.2f);
    p.grip[0] = false;
    p.Run(0.12f);
    const bool loaded = p.loads[1] == 1 && !p.out.partGrip[0];
    p.Move(0, Play::Front(0), 0.2f);
    Check(loaded && !p.out.partGrip[0] && p.out.parts.hold[1], "loaded long before the game's own reload would be: its parts are still held, and the hand's grip is the shoulder weapon's");
}

// `take grip`: no thumb anywhere. The grip takes a magazine where one is wanted, brings the gun onto one, and is the shoulder
// weapon's everywhere else.
void GripAlone() {
    ConfigParse words = ParseConfig("");
    Check(words.config.gripOnly && Has(words.notes, "the grip alone takes them"), "without a word the grip alone takes them");
    words = ParseConfig("take thumb");
    Check(!words.config.gripOnly && words.errors.empty() && words.others.empty() && Has(words.notes, "thumb and grip within"), "`take thumb`: as before");
    Check(Has(ParseConfig("take hand").errors, "line 1: "), "... and nothing else");
    const auto start = [](Play* p) {
        p->c.gripOnly = true;
        p->racks = true;
        p->Run(0.5f);
    };
    for (int h = 0; h < 2; ++h) {
        const int gun = 1 - h;
        {
            Play p;
            start(&p);
            p.Full(0);
            p.Full(1);
            int misses = 0;
            p.each = [&] { misses += p.out.miss != Miss::None; };
            for (const V3 at : {Play::Front(h), p.Hip(h) + V3{3, 6, 4}}) {
                p.Move(h, at, 0.4f);
                p.grip[h] = true;
                p.Step();
                const bool ours = p.out.partGrip[h];
                p.Run(1.5f);
                p.grip[h] = false;
                p.Run(0.3f);
                Check(!ours && !p.out.partGrip[h] && p.events.empty() && misses == 0, "both guns full: a grip is the shoulder weapon's, at a hip too, and no buzz about it");
            }
        }
        {
            Play p;
            start(&p);
            Empty(&p, gun);
            p.Move(h, p.Hip(h) + V3{3, 6, 4}, 0.4f);
            p.Run(0.5f);
            Check(p.events.empty() || p.Count(Event::Grabbed) == 0, "empty: an open hand at the hip takes nothing");
            p.grip[h] = true;
            p.Run(0.1f);
            Check(p.Last().event == Event::Grabbed && p.out.partGrip[h] && p.out.flow.stage == Stage::InHand, "... the grip alone takes a magazine, and it is not the shoulder weapon's");
            p.Move(h, p.AtWell(h) + V3{0, -14, 0}, 0.5f);
            TillSeated(&p);
            Check(p.loads[gun] == 1, "brought to the gun, the grip never opened: seated");
        }
        {
            Play p;
            start(&p);
            Empty(&p, gun);
            p.Move(h, p.Hip(h) + V3{3, 6, 4}, 0.4f);
            p.grip[h] = true;
            p.Run(0.2f);
            p.grip[h] = false;
            p.Run(0.15f);
            Check(p.Last().event == Event::Dropped && p.out.flow.stage == Stage::Idle, "the grip opened on the way: dropped");
            p.grip[h] = true;
            p.Run(0.1f);
            Check(p.Last().event == Event::Grabbed, "... and closed again: the next one");
        }
        {
            Play p;
            start(&p);
            Empty(&p, gun);
            p.grip[h] = true;  // closed on the way, a moment too soon
            p.Move(h, p.Hip(h) + V3{3, 6, 4}, 0.3f);
            p.Run(0.2f);
            Check(p.Count(Event::Grabbed) == 1 && p.out.partGrip[h], "closed on the way there: taken all the same");
        }
        {
            Play p;
            start(&p);
            Empty(&p, gun);
            p.Run(1);
            p.Move(gun, p.Over(gun, 45), 0.4f);
            const bool away = !p.out.partGrip[gun];
            p.Move(gun, p.Over(gun, 18), 0.2f);
            const bool before = p.out.partGrip[gun] && p.Count(Event::Grabbed) == 0;
            p.grip[gun] = true;
            p.Run(0.1f);
            const bool hangs = p.out.flow.stage == Stage::Seating && p.out.flow.own;
            p.Run(1);
            Check(away && before && hangs && p.loads[gun] == 1, "the gun itself over the magazine at its hip: the grip alone loads it, and was kept from the game before it closed");
        }
    }
    {
        Play p;
        start(&p);
        p.c.flick = kFlick;
        p.Full(0);
        p.Fill(1, 12, 150);
        const auto flick = [&] {
            p.Run(1);
            for (int k = 0; k <= 8; ++k) p.tilt[1] = 10.0f * k, p.Step();
            for (int k = 8; k >= 0; --k) p.tilt[1] = 10.0f * k, p.Step();
            p.Run(0.5f);
        };
        flick();
        const bool none = p.Count(Event::OldOut) == 0;
        p.lying[1] = true;
        flick();
        Check(none && p.Count(Event::OldOut) == 1, "a flick throws the old one out only while the thumb lies on its rest, as before; no grip");
    }
}

// ---- The rack (docs/RACK.md) ----

// Something on top of the gun that is drawn 0.27 m straight back. Made up.
WeaponPlan Racked(int i) {
    const float up = i ? 1.0f : -1.0f;
    WeaponPlan w = Cover(i, 0.27f);
    PartStep& s = w.part[0];
    s.kind = PartKind::Pull;
    s.along = {-1, 0, 0};
    s.shut.t = {0.3f, 0.55f * up, 0};
    s.open.t = s.shut.t + s.along * s.travel;
    s.touch = s.open.t;
    return w;
}
// The hand so many cm behind the rack's place at home, along the barrel; above it, and across.
V3 Behind(const Play& p, int i, float back, float above = 0, float across = 0) {
    const PartStep& s = p.plan[i].part[0];
    return InGun(p, i, s.shut.t + V3{-back, (i ? 1.0f : -1.0f) * above, across} * (1 / kMetre));
}
// Its magazine is in, the free hand open by the rack.
Play AtRack(int i, V3 at = {}) {
    Play p;
    p.c.partsWait = 30;
    Ready(&p, i, Racked(i));
    p.Move(1 - i, Behind(p, i, at.x, at.y, at.z + 26), 0.3f);
    p.Move(1 - i, Behind(p, i, at.x, at.y, at.z), 0.3f);
    p.events.clear();
    return p;
}
bool Loaded(const Play& p, int i) {
    return p.loads[i] == 1 && p.Last().byHand && p.events.size() >= 3 && p.Said({Event::PartTouched, Event::PartUp, Event::PartShut});
}

void PartsRack() {
    {
        bool up = true, back = true;
        float lag = 0;
        for (float h = 0; h < 1; h += 0.01f) {
            up = up && RackCurve(h + 0.01f) > RackCurve(h);
            lag = std::max(lag, h - RackCurve(h));
            back = back && Near(RackHand(RackCurve(h)), h, 0.001f);
        }
        Check(up && back && RackCurve(0) == 0 && RackCurve(1) == 1 && RackCurve(0.1f) < 0.07f && lag < 0.1f, "the pull: slow as the latch gives, never backwards, a stop at the end");
        Check(SnapAt(1, 0) == 1 && SnapAt(1, 0.035f) > 0.7f && SnapAt(1, kSnapHome) == 0 && Near(SnapAt(0.5f, 0.035f), 0.5f * SnapAt(1, 0.035f)),
              "home: slowly at first, fastest as it lands, as long from half the way");
        Check(ItselfAt(kItself) == 1 && Near(ItselfAt(kItself + kSnapHome), 0) && Near(ItselfAt(kItself + kSnapHome + 0.5f * kBounceTime), kBounce) && Near(ItselfAt(kItselfAll), 0),
              "by itself: back, home, one bounce");
    }
    for (int i = 0; i < 2; ++i) {
        Play p = AtRack(i);
        const int h = 1 - i;
        Check(p.out.parts.hold[i] && p.out.parts.open[i][0] == 0 && p.out.partGrip[h], "the magazine is in: the rack is at home, and the grip by it is the rack's");
        p.grip[h] = true;
        p.Step();
        Check(p.Last().event == Event::PartTouched && p.out.parts.open[i][0] == 0, "taken: it has not moved");
        bool with = true;
        int stopped = 0;
        for (float cm = 0; cm < 8; cm += 20 * kStep) {
            p.hand[h] = Behind(p, i, cm);
            p.Step();
            with = with && std::fabs(p.out.parts.open[i][0] - RackCurve(cm / kRackHand)) < 1e-3f;
            stopped += p.out.parts.open[i][0] == 1;
        }
        Check(with && stopped > 10 && p.Last().event == Event::PartUp && p.Last().byHand && p.loads[i] == 0, "drawn back slowly: it goes with the hand in the same step, and stops at its stop");
        // Let go: home in 70 ms, one bounce; the drawn hand stays.
        const V3 hand = Into(PoseOf(p.Gun(i)), PoseOf(p.out.flow.pullTo)).pos * kMetre;
        const bool on = p.out.flow.pull > 0.999f && vr::Len(hand - (p.plan[i].part[0].shut.t + V3{-0.27f, 0, 0}) * kMetre) < 0.05f;
        p.grip[h] = false;
        const float t0 = p.now;
        float home = -1, was = 1, bounce = 0, moved = 0;
        bool falls = true;
        while (p.now < t0 + 0.3f) {
            p.Step();
            const float open = p.out.parts.open[i][0];
            if (home < 0) falls = falls && open <= was;
            if (home < 0 && p.loads[i]) home = p.now - t0;
            else if (home >= 0) bounce = std::max(bounce, open);
            if (p.out.flow.pull > 0 && p.now < t0 + 0.09f)
                moved = std::max(moved, vr::Len(Into(PoseOf(p.Gun(i)), PoseOf(p.out.flow.pullTo)).pos * kMetre - hand));
            was = open;
        }
        Check(falls && home > 0.06f && home < 0.09f && Loaded(p, i), "let go: home in 70 ms, loaded as it lands");
        Check(bounce > 0.03f && bounce <= kBounce && p.out.parts.open[i][0] == 0, "... one small bounce, and still");
        Check(on && moved < 0.05f && p.pulls < 8, "the drawn hand was on it to the stop, and does not go home with it");
        if (!on || moved >= 0.05f || p.pulls >= 8) std::printf("      moved %.2f cm, a step %.1f\n", moved, p.pulls);
    }
    {
        // However: any speed and frame rate, from anywhere in the zone, off the line, let go late, early or never.
        int all = 0, hit = 0;
        const V3 from[] = {{0, 0, 0}, {-7, 0, 0}, {6, 6, 0}, {0, 5, 8}, {4, -8, -4}};
        const V3 way[] = {{1, 0, 0}, {0.9f, 0.43f, 0}, {0.8f, 0, 0.6f}, {0.72f, -0.5f, -0.48f}};
        for (float fps : {36.0f, 72.0f, 90.0f, 120.0f})
            for (float speed : {15.0f, 60.0f, 200.0f, 600.0f})
                for (const V3& f : from)
                    for (const V3& d : way)
                        for (float till : {4.4f, 6.0f, 11.0f, 30.0f}) {
                            Play p = AtRack(1, f);
                            p.grip[0] = true;
                            p.Step(1 / fps);
                            for (float cm = 0; cm < till; cm += speed / fps) {
                                const V3 at = f + d * std::min(cm, till);
                                p.hand[0] = Behind(p, 1, at.x, at.y, at.z);
                                p.Step(1 / fps);
                            }
                            const V3 at = f + d * till;
                            p.hand[0] = Behind(p, 1, at.x, at.y, at.z);
                            p.grip[0] = till > 20;
                            for (float t = 0; t < 0.4f; t += 1 / fps) p.Step(1 / fps);
                            const bool good = Loaded(p, 1);
                            ++all;
                            hit += good;
                            if (!good && all - hit < 6)
                                std::printf("      %g fps, %g cm/s, from %g %g %g, along %g %g %g, %g cm\n", fps, speed, f.x, f.y, f.z, d.x, d.y, d.z, till);
                        }
        Check(hit == all, "one pull, 15 to 600 cm/s, 36 to 120 frames a second, from anywhere, up to 45 degrees off, let go early, late or never: racked, every time");
        if (hit != all) std::printf("      %d of %d\n", hit, all);
    }
    {
        Play p = AtRack(1);
        p.grip[0] = true;
        p.Move(0, Behind(p, 1, 2.5f), 0.4f);
        p.Run(0.1f);
        p.grip[0] = false;
        p.Run(0.12f);
        Check(p.loads[1] == 0 && p.out.parts.open[1][0] == 0 && p.Count(Event::PartUp) == 0, "let go half way, at leisure: home, not loaded");
        p.grip[0] = true;
        p.Step();
        p.Move(0, Behind(p, 1, 9), 0.15f);
        p.grip[0] = false;
        p.Run(0.15f);
        Check(p.loads[1] == 1, "... taken again where the hand is now, and racked");
        Play q = AtRack(1);
        q.grip[0] = true;
        q.Step();
        for (float cm = 0; cm < 3.1f; cm += 100 * kStep) {
            q.hand[0] = Behind(q, 1, cm);
            q.Step();
        }
        q.hand[0] = Behind(q, 1, 3.3f);  // it opens as it goes
        q.grip[0] = false;
        float most = 0;
        for (int k = 0; k < 24; ++k) q.Step(), most = std::max(most, q.out.parts.open[1][0]);
        Check(Loaded(q, 1) && most > 0.99f, "let go at two thirds at a metre a second: it would have got there; it runs on to its stop and home");
    }
    {
        // Led home by a hand that never lets go.
        Play p = AtRack(1);
        p.grip[0] = true;
        p.Move(0, Behind(p, 1, 6), 0.2f);
        p.Move(0, Behind(p, 1, -1), 0.3f);
        Check(Loaded(p, 1), "led home by the hand: loaded too");
        p.Run(0.5f);
        Check(!p.out.parts.hold[1] || p.out.parts.open[1][0] == 0, "... and still");
        // The gun pushed away from a hand that holds the rack.
        Play q = AtRack(1);
        q.grip[0] = true;
        q.Step();
        const V3 still = q.hand[0], gun = q.hand[1], ahead = Behind(q, 1, -7) - Behind(q, 1, 0);
        q.Move(1, gun + ahead, 0.15f);
        q.grip[0] = false;
        q.Run(0.15f);
        Check(vr::Len(q.hand[0] - still) < 0.01f && Loaded(q, 1), "the gun pushed forward, the hand still: racked");
    }
    {
        // The grip closed on the way: taken as the hand is well on it, wherever on its length, and one pull does it.
        for (float before : {0.1f, 0.6f, 2.0f}) {
            Play p = AtRack(1, {0, 0, 40});
            p.grip[0] = true;
            p.Run(before);
            p.Move(0, Behind(p, 1, -9, 3, 2), 0.2f);
            const bool has = p.Count(Event::PartTouched) == 1 && p.out.parts.open[1][0] == 0;
            p.Move(0, Behind(p, 1, -1, 3, 2), 0.15f);
            p.grip[0] = false;
            p.Run(0.2f);
            Check(has && Loaded(p, 1), "a grip closed on the way takes it too, and it is racked");
        }
        // Tracking lost on the way.
        for (float cm : {2.0f, 4.5f}) {
            Play p = AtRack(1);
            p.grip[0] = true;
            p.Move(0, Behind(p, 1, cm), 0.2f);
            p.tracked[0] = false;
            p.Run(0.5f);
            Check(p.loads[1] == (cm > 4 ? 1 : 0) && p.out.parts.open[1][0] == 0, cm > 4 ? "the hand lost past three quarters: racked" : "... lost before that: home again");
        }
    }
    {
        // A gap in the picture with the rack half out: no part stays standing there.
        for (float cm : {2.0f, 6.0f}) {
            Play p = AtRack(1);
            p.grip[0] = true;
            p.Move(0, Behind(p, 1, cm), 0.2f);
            p.Run(0.1f);
            const float before = p.out.parts.open[1][0];
            p.grip[0] = false;
            p.Step(0.8f);
            p.Run(0.2f);
            Check(before > 0.2f && p.out.parts.open[1][0] == 0 && p.loads[1] == (cm > 5 ? 1 : 0), "a gap with the rack in the hand: home after it, loaded if it had been at its stop");
        }
        // Nobody comes: it does it by itself, to be seen.
        Play p = AtRack(1);
        p.c.partsWait = 1;
        p.Move(0, Behind(p, 1, 0, 0, 40), 0.1f);
        float most = 0, begun = -1, last = 0;
        for (int k = 0; k < 400 && p.loads[1] == 0; ++k) {
            last = p.out.parts.open[1][0];
            p.Step();
            most = std::max(most, p.out.parts.open[1][0]);
            if (begun < 0 && most > 0) begun = p.now;
        }
        const float took = p.now - begun;
        Check(p.loads[1] == 1 && !p.Last().byHand && p.Count(Event::PartUp) == 0 && most == 1 && last > 0.02f && took > 0.13f && took < 0.19f,
              "nobody comes: the rack goes back and home by itself, loaded as it lands");
        p.Run(0.1f);
        Check(p.out.parts.open[1][0] == 0, "... and still");
        // The quick reload has no hand for it: loaded at once, and it is seen to go all the same.
        Play g;
        Give(&g, 1, Racked(1));
        g.racks = true;
        Empty(&g, 1);
        g.Run(1.2f);
        g.c.gripOnly = true;
        g.Move(1, g.Over(1, 12), 0.4f);
        g.pitch = -40;  // the eyes on it: a gun that is not on its way there otherwise asks for none (GripAlone)
        g.grip[1] = true;
        most = 0;
        for (int k = 0; k < 300; ++k) g.Step(), most = std::max(most, g.out.parts.open[1][0]);
        Check(g.loads[1] == 1 && most > 0.97f && g.out.parts.open[1][0] == 0, "the quick reload: loaded, and the rack goes back and home by itself");
        // Slammed in, one quick pull: perfect.
        Play q;
        Give(&q, 1, Racked(1));
        Empty(&q, 1);
        q.Run(0.8f);
        q.Grab(0, 0);
        Slam(&q);
        q.Move(0, Behind(q, 1, 0, 0, 24), 0.25f);
        q.Move(0, Behind(q, 1, 0), 0.15f);
        q.grip[0] = true;
        q.Move(0, Behind(q, 1, 8), 0.15f);
        q.grip[0] = false;
        q.Run(0.15f);
        Check(q.loads[1] == 1 && q.Last().perfect && q.ammo[1].inMagazine == 35, "slammed in and racked in one go: perfect, 35 of 30");
    }
}

// ---- Whatever weapon is in a hand, it can be loaded and fired --------------------------------------------------------------

// The plain reload (PartPlain.h), as the shelf hands it out for a weapon nobody has a plan of.
WeaponPlan PlainFor(const Play& p, int i) { return rv::reload::ForHands({}, p.ammo[i], i ? Arm::Right : Arm::Left, rv::reload::kPlainUp); }
// The rack of gun i taken, pulled and let go by the other hand.
void Rack(Play* p, int i) {
    const int h = 1 - i;
    p->grip[h] = false;
    p->Move(h, Behind(*p, i, 0, 0, 26), 0.3f);
    p->Move(h, Behind(*p, i, 0), 0.3f);
    p->grip[h] = true;
    p->Step();
    p->Move(h, Behind(*p, i, 8), 0.2f);
    p->grip[h] = false;
    p->Run(0.3f);
}

void EveryGun() {
    // What is not loaded by hand: the game's from first to last, whatever the hands do and whatever plan somebody has for it.
    const struct {
        Feed feed;
        int size, rounds, reserve;
        const char* text;
    } theirs[] = {{Feed::Single, 1, 0, 50, "a single-shot weapon, empty after its shot"},
                  {Feed::Heat, 0, 0, 90, "a weapon that heats"},
                  {Feed::Heat, 6, 0, 90, "one that recharges, empty"},
                  {Feed::Melee, 0, 0, 0, "a blade"},
                  {Feed::None, 0, 0, 0, "a shield, or an empty hand"},
                  {Feed::Unknown, 0, 0, 0, "one the game has not told of yet"}};
    for (const auto& t : theirs)
        for (int i = 0; i < 2; ++i) {
            Play p;
            p.Full(1 - i);
            p.Fill(i, t.size, t.reserve);
            p.ammo[i].feed = t.feed;
            p.ammo[i].magazineSize = t.size;
            const bool none = !PlainFor(p, i).ok;
            Give(&p, i, Cover(i));
            p.Run(0.2f);
            p.ammo[i].inMagazine = t.rounds;
            bool kept = false, held = false;
            p.each = [&] { kept = kept || p.out.flow.withhold[i], held = held || p.out.parts.hold[i]; };
            p.trigger[i] = true;
            p.Run(1);
            p.trigger[i] = false;
            p.Grab(1 - i, 1 - i);
            p.Run(1);
            const bool ok = none && !kept && !held && p.events.empty() && p.loads[i] == 0;
            if (!ok || i) Check(ok, (std::string(t.text) + ": no plan, no magazine, its trigger is never kept").c_str());
        }
    // A gun without a plan of its own: its magazine and the plain rack, in either hand, also with the grip alone.
    for (int i = 0; i < 2; ++i) {
        Play p;
        p.Fill(i, 1, 150);
        const WeaponPlan w = PlainFor(p, i);
        const PartStep& s = w.part[0];
        Check(w.ok && w.plain && w.parts == 1 && w.magazineBone < 0 && s.bone < 0 && s.kind == PartKind::Pull && s.along.x == -1 && s.shut.t.y * (i ? 1 : -1) > 0.3f,
              "a weapon nobody knows: one rack without a bone, on top of the gun, straight back");
        p.c.partsWait = 30;
        Ready(&p, i, w);
        const bool waits = p.loads[i] == 0 && p.out.partWaits[i] && p.out.flow.withhold[i];
        p.trigger[i] = true;
        p.Run(0.1f);
        const bool told = p.Last().event == Event::DryFire && p.Last().part == 0;
        p.trigger[i] = false;
        Rack(&p, i);
        p.Run(0.1f);
        Check(waits && told && p.loads[i] == 1 && p.Last().byHand && !p.out.flow.withhold[i] && p.ammo[i].inMagazine == 30, "... its magazine in, racked: loaded, and it fires");
        p.Run(2);
        p.ammo[i].inMagazine = 0;
        p.rest[1 - i] = false;
        p.Run(0.6f);
        SeatIn(&p, i);
        Rack(&p, i);
        Check(p.loads[i] == 2 && !p.out.flow.withhold[i], "... and the next one the same");
    }
    {
        Play p;
        p.Fill(1, 1, 150);
        Ready(&p, 1, PlainFor(p, 1));
        p.Move(0, Play::Front(0), 0.3f);
        p.Run(5);
        Check(p.loads[1] == 1 && !p.Last().byHand && !p.out.flow.withhold[1], "nobody racks it: it racks itself after `parts_wait`");
    }
    {
        // Both empty in the same moment.
        Play p;
        p.c.partsWait = 30;
        for (int i = 0; i < 2; ++i) p.Fill(i, 1, 150), Give(&p, i, PlainFor(p, i));
        p.Run(0.1f);
        p.ammo[0].inMagazine = p.ammo[1].inMagazine = 0;
        p.Run(0.5f);
        for (int i = 1; i >= 0; --i) {
            p.rest[0] = p.rest[1] = false;
            p.Move(0, Play::Front(0), 0.3f);
            p.Move(1, Play::Front(1), 0.3f);
            p.Run(0.5f);
            SeatIn(&p, i);
            p.rest[1 - i] = false;
            Rack(&p, i);
        }
        Check(p.loads[0] == 1 && p.loads[1] == 1 && !p.out.flow.withhold[0] && !p.out.flow.withhold[1] && p.oneByOne, "two guns without a plan, empty at once: one after the other, both loaded, each once");
        Play q;
        for (int i = 0; i < 2; ++i) q.Fill(i, 1, 150), Give(&q, i, PlainFor(q, i));
        q.Run(0.1f);
        q.ammo[0].inMagazine = q.ammo[1].inMagazine = 0;
        q.Run(1);
        for (int i = 0; i < 2; ++i) q.ammo[i].inMagazine = 30, q.ammo[i].reserve = 120;  // nobody came, and the game loaded them (`loads_itself`)
        q.Run(0.1f);
        const size_t n = q.events.size();
        q.trigger[0] = q.trigger[1] = true;
        q.Run(1);
        Check(!q.out.flow.withhold[0] && !q.out.flow.withhold[1] && !q.out.parts.hold[0] && !q.out.parts.hold[1] && q.events.size() == n, "... or the game loads them after a while: both triggers are the game's again");
    }
    // While its magazine is in the hand, or the rack is still to be pulled, that arm's weapon is another one, or none (shot off, thrown
    // away by hand, the last one sold), or the sortie ends.
    for (const bool seated : {false, true})
        for (int what = 0; what < 4; ++what) {
            Play p;
            p.c.partsWait = 30;
            p.Fill(1, 1, 150);
            Give(&p, 1, PlainFor(p, 1));
            Empty(&p, 1);
            p.Run(0.5f);
            if (seated) SeatIn(&p, 1);
            else p.Grab(0, 0), p.Move(0, Play::Front(0), 0.3f);
            const bool on = seated ? p.out.partWaits[1] : p.out.flow.stage == Stage::InHand || p.out.flow.stage == Stage::Magnet;
            const char* text = "";
            if (what == 0) {
                text = "another gun, with rounds in it";
                p.Fill(1, 12, 60);
                p.ammo[1].weapon = 4711;
            } else if (what == 1) {
                text = "a sword";
                p.Fill(1, 0, 0);
                p.ammo[1] = {true, Feed::Melee, 4712, 0, 0, 0, false, 0, 0};
            } else if (what == 2) {
                text = "nothing, the arm is empty";
                p.ammo[1] = {true, Feed::None, 0, 0, 0, 0, false, 0, 0};
            } else {
                text = "a loading screen, then a full one";
                p.mode = Mode::Away;
                p.Run(3);
                p.Fill(1, 30, 150);
                p.mode = Mode::Play;
            }
            p.havePlan[1] = false;
            p.rest[0] = false;
            p.Run(1);
            const int before = p.loads[1];
            const size_t n = p.events.size();
            p.trigger[1] = true;
            p.Run(1);
            p.trigger[1] = false;
            bool ok = on && p.out.flow.stage == Stage::Idle && !p.out.parts.hold[1] && !p.out.flow.withhold[1] && before == 0 && p.events.size() == n && p.out.partAt[1] < 0;
            // ... and the gun that comes back is loaded as ever.
            p.Fill(1, 1, 150);
            Give(&p, 1, PlainFor(p, 1));
            p.Run(1.2f);
            p.ammo[1].inMagazine = 0;
            p.Run(0.5f);
            p.Move(0, Play::Front(0), 0.3f);
            SeatIn(&p, 1);
            Rack(&p, 1);
            if (!ok || p.loads[1] != 1)
                std::printf("      on %d stage %d hold %d withhold %d before %d events %d of %d part %d; then loads %d: %s\n", on, static_cast<int>(p.out.flow.stage), p.out.parts.hold[1],
                            p.out.flow.withhold[1], before, static_cast<int>(n), static_cast<int>(p.events.size()), p.out.partAt[1], p.loads[1], p.Text().c_str());
            ok = ok && p.loads[1] == 1 && !p.out.flow.withhold[1];
            Check(ok, (std::string(seated ? "its rack not pulled yet" : "its magazine in the hand") + ", and in that arm is " + text + ": forgotten, the trigger is free, the next reload works").c_str());
        }
    {
        // What the count has left may run for longer than a second once it is loaded by hand (its parts are being learned).
        Play p;
        p.Fill(1, 1, 150);
        Give(&p, 1, PlainFor(p, 1));
        Empty(&p, 1);
        p.ammo[1].reloading = true;
        p.ammo[1].total = 4;
        p.ammo[1].left = 1;
        SeatIn(&p, 1);
        p.c.partsWait = 30;
        const V3 hand = Behind(p, 1, 0);
        p.Move(0, hand, 0.3f);
        p.grip[0] = true;
        p.Step();
        p.Move(0, Behind(p, 1, 8), 0.2f);
        p.grip[0] = false;
        for (int k = 0; k < 60 && !p.loads[1]; ++k) p.Step();
        p.ammo[1].inMagazine = 0;  // not yet: the game is at it
        p.ammo[1].reserve = 150;
        const size_t n = p.events.size();
        p.Run(1.3f);
        const bool quiet = p.loads[1] == 1 && p.events.size() == n && !p.out.wants[1];
        p.ammo[1].reloading = false;
        p.ammo[1].inMagazine = 30;
        p.Run(1);
        Check(quiet && p.loads[1] == 1 && p.events.size() == n && !p.out.flow.withhold[1], "loaded, and the game needs 1.3 s more for it: no second magazine is asked for");
    }
}

void PartsKinds() {
    {
        // A bolt on the gun's side: 0.35 m back, 5 cm of the hand's, and home again.
        WeaponPlan w = Cover(1);
        PartStep& s = w.part[0];
        s.kind = PartKind::Pull;
        s.along = {-1, 0, 0};
        s.travel = 0.35f;
        s.touch = {0.4f, 0.3f, -0.3f};
        s.openAt = 0.7f;
        Play p;
        p.c.partsWait = 30;
        Give(&p, 1, w);
        Empty(&p, 1);
        p.Run(1.5f);
        Check(p.Count(Event::PartUp) == 0 && p.out.parts.hold[1] && p.out.parts.open[1][0] == 0, "a bolt: it stays home until it is taken");
        SeatIn(&p, 1);
        const auto bolt = [&](float share) { return InGun(p, 1, s.touch + V3{0.35f - share * kRackHand / kMetre, 0, 0}); };
        p.grip[0] = true;  // squeezed on the way: the shoulder weapon's
        p.Move(0, bolt(0) + V3{-45, 0, 0}, 0.3f);
        Check(!p.out.partGrip[0] && p.Count(Event::PartTouched) == 0, "... a grip closed far from it is the shoulder weapon's");
        p.grip[0] = false;
        p.Move(0, bolt(0), 0.3f);
        const bool wants = p.out.partGrip[0] && !p.out.partGrip[1];
        p.grip[0] = true;
        p.Step();
        Check(wants && p.Last().event == Event::PartTouched && p.out.partGrip[0], "squeezed at it: taken, and that squeeze is not the shoulder weapon's");
        p.Move(0, bolt(0.5f), 0.2f);
        const float half = p.out.parts.open[1][0];
        p.grip[0] = false;
        p.Run(0.2f);
        Check(Near(half, RackCurve(0.5f), 0.02f) && p.out.parts.open[1][0] == 0 && p.loads[1] == 0, "let go half way out: home again, not loaded");
        p.Move(0, bolt(0), 0.2f);
        p.grip[0] = true;
        p.Step();
        p.Move(0, bolt(1.2f), 0.2f);
        Check(p.Last().event == Event::PartUp && p.Last().byHand && p.out.parts.open[1][0] == 1 && p.loads[1] == 0 && Near(p.out.partGone[1], 0.5f, 0.01f),
              "all the way out: told, and it goes no further than that");
        p.grip[0] = false;
        p.Run(0.1f);
        Check(p.Last().event == Event::PartShut && p.Last().byHand && p.loads[1] == 1 && p.out.parts.open[1][0] < 0.07f, "let go: it springs home, loaded");
        p.Run(0.3f);
        Check(!p.out.partGrip[0] && p.pulls < 8 && p.out.parts.open[1][0] == 0, "and the grip is the shoulder weapon's again");
    }
    {
        // A lever over the gun: it stands up and is pushed 70 degrees forward and down about a hinge at (0.6, 0.4).
        WeaponPlan w = Cover(1);
        PartStep& s = w.part[0];
        s.kind = PartKind::Turn;
        const V3 hinge{0.6f, 0.4f, 0};
        const auto q = vr::AxisAngle({0, 0, 1}, -70 * vr::kRad);
        s.axis = {0, 0, -1};
        s.turnDeg = 70;
        s.touch = hinge + V3{0, 0.9f, 0};
        s.open.t = hinge;
        s.shut.r0 = vr::Rot(q, {1, 0, 0});
        s.shut.r1 = vr::Rot(q, {0, 1, 0});
        s.shut.t = hinge;
        const Way way(s, 0.0819f, 11);
        Check(way.kind == PartKind::Turn && Near(way.length, 0.9f * 70 * vr::kRad * kMetre, 0.05f) && vr::Len(way.At(1) - (hinge + vr::Rot(q, {0, 0.9f, 0})) * kMetre) < 0.02f,
              "a lever: the hand's way is the arc its end goes, about the point that stands still");
        PartStep off = s;  // the bone's origin is not on its hinge
        off.open.t = hinge + V3{0.2f, 0.1f, 0};
        off.shut.t = hinge + vr::Rot(q, V3{0.2f, 0.1f, 0});
        Check(vr::Len(Way(off, 0.0819f, 11).At(0.5f) - way.At(0.5f)) < 0.02f, "... wherever its bone sits");
        for (float upTo : {0.5f, 1.0f}) {
            Play p;
            Ready(&p, 1, w);
            const auto at = [&](float deg) { return InGun(p, 1, hinge + vr::Rot(vr::AxisAngle({0, 0, 1}, -deg * vr::kRad), {0, 0.9f, 0})); };
            p.Move(0, at(-40) + V3{-25, 0, 0}, 0.4f);
            p.Move(0, at(-40), 0.3f);
            for (float deg = -40; deg < 70 * upTo; deg += 1) {
                p.hand[0] = at(deg);
                p.Step();
            }
            const float gone = 1 - p.out.parts.open[1][0], palm = kPalm / (0.9f * kMetre) / (70 * vr::kRad);
            if (upTo < 1) {
                Check(Near(gone, 0.5f + palm, 0.04f) && p.loads[1] == 0, "half round: it goes with the hand");
            } else {
                p.Run(0.1f);
                Check(p.loads[1] == 1 && p.Last().byHand, "all the way round: it locks, loaded");
            }
        }
    }
    {
        // A cover with a way too short to feel.
        for (int kind = 0; kind < 2; ++kind) {
            WeaponPlan w = Cover(1, kind ? 0.08f : 0.3f);
            w.part[0].tap = kind == 0;
            Play p;
            Ready(&p, 1, w);
            p.Run(0.5f);
            const bool waits = p.loads[1] == 0;
            p.Move(0, AtPart(p, 1, 0, 0) + V3{-25, 0, 0}, 0.4f);
            const bool still = p.loads[1] == 0;
            p.Move(0, AtPart(p, 1, 0, 0), 0.3f);
            p.Run(0.1f);
            Check(waits && still && p.loads[1] == 1 && p.Last().byHand, kind ? "a way of 1 cm: a tap, whatever the plan says" : "`tap`: shut as the hand arrives");
        }
    }
    {
        // Three in a row, the last one a bolt: in the plan's order, one at a time.
        WeaponPlan w = Cover(1);
        w.parts = 3;
        w.part[1] = w.part[0];
        w.part[1].touch = {-0.6f, 0.7f, 0.0f};
        w.part[1].openAt = 0.6f;
        w.part[2] = w.part[0];
        w.part[2].kind = PartKind::Pull;
        w.part[2].along = {-1, 0, 0};
        w.part[2].touch = {0.4f, 0.3f, -0.3f};
        Play p;
        p.c.partsWait = 30;
        Give(&p, 1, w);
        Empty(&p, 1);
        p.Run(1.2f);
        Check(p.Count(Event::PartUp) == 2 && p.out.parts.open[1][0] == 1 && p.out.parts.open[1][1] == 1 && p.out.parts.open[1][2] == 0, "two covers and a bolt: both covers up");
        const bool notYet = p.out.partAt[1] < 0 && p.out.wants[1];
        SeatIn(&p, 1);
        Check(notYet && p.out.partAt[1] == 0 && !p.out.wants[1], "to glow: the magazines while the gun is empty, the first part as soon as one is in");
        const bool three = p.Last().partsLeft == 3;
        p.Move(0, AtPart(p, 1, 1, 6) + V3{-28, 0, 0}, 0.3f);
        p.Move(0, AtPart(p, 1, 1, -9), 0.3f);
        p.Move(0, AtPart(p, 1, 1, 6), 0.3f);
        Check(three && p.out.parts.open[1][1] == 1 && p.Count(Event::PartShut) == 0, "the second first: it waits for its turn");
        Over(&p, 1);
        p.Move(0, AtPart(p, 1, 0, 6), 0.3f);
        p.Run(0.05f);
        Check(p.Count(Event::PartShut) == 1 && p.Last().partsLeft == 2 && p.loads[1] == 0 && p.out.flow.part == 1 && p.out.partAt[1] == 1, "the first: shut, two to go, the next one glows");
        p.Move(0, AtPart(p, 1, 1, -9), 0.3f);
        p.Move(0, AtPart(p, 1, 1, 6), 0.3f);
        p.Run(0.05f);
        Check(p.Count(Event::PartShut) == 2 && p.Last().partsLeft == 1 && p.loads[1] == 0, "the second");
        p.Move(0, InGun(p, 1, {0.8f, 0.3f, -0.3f}), 0.3f);
        p.grip[0] = true;
        p.Step();
        p.Move(0, InGun(p, 1, {0.3f, 0.3f, -0.3f}), 0.3f);
        p.grip[0] = false;
        p.Run(0.1f);
        Check(p.Count(Event::PartShut) == 3 && p.loads[1] == 1 && p.ammo[1].inMagazine == 30 && p.out.partAt[1] < 0, "the bolt: loaded, once, and nothing glows");
    }
    {
        // Plans that say nonsense: never a gun that cannot be loaded.
        const float nan = std::nanf("");
        std::vector<WeaponPlan> bad(7, Cover(1));
        bad[0].part[0].touch = {nan, 0, 0};
        bad[1].part[0].along = {0, 0, 0};
        bad[2].part[0].travel = nan;
        bad[3].seconds = nan;
        bad[4].part[0].kind = PartKind::Turn;  // that does not turn
        bad[5].part[0].kind = PartKind::None;
        bad[6].part[0].openAt = 1e9f;
        int loaded = 0;
        bool finite = true;
        for (const WeaponPlan& w : bad) {
            Play p;
            Ready(&p, 1, w);
            p.each = [&] { finite = finite && std::isfinite(p.out.parts.open[1][0]) && std::isfinite(p.out.flow.pullTo.pos.x) && std::isfinite(p.out.flow.pull); };
            p.Move(0, InGun(p, 1, {0.9f, 1.5f, 0}), 0.3f);
            p.Run(4.2f);
            loaded += p.loads[1] == 1;
        }
        Check(loaded == static_cast<int>(bad.size()) && finite, "plans full of nonsense: loaded, every one");
        Play p, q;
        WeaponPlan other = Cover(1), none = Cover(1);
        other.weapon = 7;
        none.parts = 0;
        Ready(&p, 1, other);
        Ready(&q, 1, none);
        Check(p.loads[1] == 1 && q.loads[1] == 1 && Loads(p.Last()) && !p.out.parts.hold[1], "another weapon's plan, or one without parts: loaded with the magazine, as before");
    }
}

void PartsTrouble() {
    {
        // Nobody comes.
        Play p;
        p.c.partsWait = Config{}.partsWait;
        Ready(&p, 1, Cover(1));
        const float at = p.now;
        float took = 0;
        p.Move(0, Play::Front(0), 0.3f);
        p.each = [&] {
            if (p.loads[1] == 0) took = p.now - at;
        };
        p.Run(5);
        Check(p.loads[1] == 1 && !p.Last().byHand && !p.Last().perfect && took > 1.4f && took < 1.7f, "nobody comes: after 1.5 s it shuts by itself, loaded");
        Play q;
        Ready(&q, 1, Cover(1));
        Over(&q, 1);
        q.Move(0, AtPart(q, 1, 0, 1.5f), 0.3f);  // and rests there
        q.Run(8);
        const bool open = q.loads[1] == 0;
        q.Run(5);
        Check(open && q.loads[1] == 1, "a hand that rests on it half open: 12 s, then it shuts whatever the hand does");
        Play r;
        r.c.partsWait = 1;
        Ready(&r, 1, Cover(1));
        r.tracked[0] = r.tracked[1] = false;
        r.Run(1.2f);
        Check(r.loads[1] == 1, "both hands lost, `parts_wait 1`: loaded after a second");
    }
    {
        // Both arms empty, both with plans; the right gun's cover is still up while its hand fetches the left one's magazine.
        Play p;
        p.c.partsWait = 30;
        Give(&p, 0, Cover(0));
        Give(&p, 1, Cover(1));
        p.Fill(0, 1, 150);
        p.Fill(1, 1, 150);
        p.Run(0.1f);
        p.ammo[0].inMagazine = p.ammo[1].inMagazine = 0;
        p.Run(1);
        Check(p.Count(Event::OldOut) == 2 && p.Count(Event::PartUp) == 2 && p.out.parts.hold[0] && p.out.parts.hold[1], "both guns empty: both covers up");
        SeatIn(&p, 1);
        p.rest[0] = false;
        p.Move(0, Play::Front(0), 0.3f);
        p.Grab(1, 1);
        Check(p.Last().event == Event::Grabbed && p.Last().eventWeapon == Arm::Left && p.out.flow.stage == Stage::InHand && p.out.flow.hand == Arm::Right,
              "one cover still open: its hand may fetch the other gun's magazine");
        p.Move(1, p.AtWell(1) + V3{0, -14, 0}, 0.5f);
        p.Run(1);
        Check(p.Count(Event::Seated) == 2 && p.loads[0] == 0 && p.loads[1] == 0 && p.out.partWaits[0] && p.out.partWaits[1] && p.out.partAt[0] == 0 && p.out.partAt[1] == 0,
              "both magazines in, both covers up: neither is loaded");
        p.rest[0] = p.rest[1] = false;
        p.Move(1, Play::Front(1), 0.3f);
        Over(&p, 1);
        p.Move(0, AtPart(p, 1, 0, 6), 0.3f);
        p.Run(0.05f);
        Check(p.loads[1] == 1 && p.loads[0] == 0, "the right one shut: that one is loaded");
        p.Move(0, Play::Front(0), 0.3f);
        Over(&p, 0);
        p.Move(1, AtPart(p, 0, 0, 6), 0.3f);
        p.Run(0.05f);
        Check(p.loads[0] == 1 && p.loads[1] == 1 && p.oneByOne, "then the left one, each once");
    }
    {
        // Another weapon in that arm.
        Play p;
        Ready(&p, 1, Cover(1));
        const size_t n = p.events.size();
        p.ammo[1].weapon = 55;
        p.ammo[1].inMagazine = 12;
        p.Run(5);
        Check(p.events.size() == n && p.loads[1] == 0 && !p.out.parts.hold[1] && p.out.flow.stage == Stage::Idle, "another weapon there with its cover up: forgotten, and the new one is told nothing");
        // Put away with the cover open, and drawn again.
        Play q;
        Ready(&q, 1, Cover(1));
        q.ammo[1].ok = false;
        q.Run(3);
        const bool quiet = q.loads[1] == 0 && q.out.flow.stage == Stage::Idle && q.out.parts.open[1][0] == 0;
        q.ammo[1].ok = true;
        q.Run(0.1f);
        Check(quiet && q.loads[1] == 1 && !q.Last().byHand, "put away with its cover open: shut and loaded as it is drawn again");
        Play r;
        Ready(&r, 1, Cover(1));
        r.ammo[1].ok = false;
        r.Run(0.3f);
        r.ammo[1].ok = true;
        r.Run(0.1f);
        Check(r.loads[1] == 0 && r.out.partWaits[1], "its ammunition unread for 0.3 s: the cover is still open");
        r.ammo[1].inMagazine = 30;  // the game finished its own reload, or a supply
        r.Run(5);
        Check(r.loads[1] == 0 && !r.out.parts.hold[1] && r.out.flow.stage == Stage::Idle, "the game loads it itself: the parts are the game's, and it is not told again");
    }
    {
        // A menu in the middle; out of play.
        Play p;
        Ready(&p, 1, Cover(1));
        Over(&p, 1);
        p.Move(0, AtPart(p, 1, 0, 2), 0.2f);
        const float open = p.out.parts.open[1][0];
        p.mode = Mode::Paused;
        p.hand[0] = AtPart(p, 1, 0, 15);
        p.Run(20);
        Check(open < 1 && p.loads[1] == 0 && p.out.parts.hold[1] && p.out.parts.open[1][0] == open && !p.out.flow.withhold[1], "a menu, 20 s: the cover stays as it was, no wait runs");
        p.mode = Mode::Play;
        p.Run(0.1f);
        Check(p.loads[1] == 0, "back, the hand under the gun by now: nothing");
        Over(&p, 1);
        p.Move(0, AtPart(p, 1, 0, 6), 0.3f);
        p.Run(0.05f);
        Check(p.loads[1] == 1, "and it goes on where it was");
        Play q;
        Ready(&q, 1, Cover(1));
        q.mode = Mode::Away;
        q.Run(1);
        Check(!q.out.parts.hold[1] && q.out.flow.stage == Stage::Idle && q.loads[1] == 0, "shot down, or out of play: forgotten");
        q.mode = Mode::Play;
        q.rest[0] = false;
        q.Move(0, Play::Front(0), 0.4f);
        q.Run(0.5f);
        SeatIn(&q, 1);
        q.Run(4.5f);
        Check(q.loads[1] == 1, "and the weapon can be loaded the next time");
    }
    {
        // Plans that come late, and the words.
        Play p;
        Empty(&p, 1);
        p.Run(2);
        const bool none = !p.out.parts.hold[1];
        Give(&p, 1, Cover(1));
        p.Run(0.15f);
        Check(none && p.Count(Event::PartUp) == 1 && p.out.parts.open[1][0] == 1, "a plan that comes while the gun is empty: the cover springs up at once");
        Play q;
        Empty(&q, 1);
        SeatIn(&q, 1);
        Give(&q, 1, Cover(1));
        q.Run(1);
        Check(q.loads[1] == 1 && q.Count(Event::PartUp) == 0, "... after the magazine is in: loaded, nothing is opened again");
        Play r;
        Ready(&r, 1, Cover(1));
        r.havePlan[1] = false;
        Over(&r, 1);
        r.Move(0, AtPart(r, 1, 0, 6), 0.3f);
        r.Run(0.05f);
        Check(r.loads[1] == 1 && r.Last().byHand, "a plan that goes away in the middle: the one it began with is good to the end");
        Play s;
        s.c.parts = false;
        Ready(&s, 1, Cover(1));
        Check(s.loads[1] == 1 && Loads(s.Last()) && s.Count(Event::PartUp) == 0 && !s.out.parts.hold[1], "`parts off`: the reload as it was");
        Play t;
        Ready(&t, 1, Cover(1));
        t.c.parts = false;
        t.Run(0.05f);
        Check(t.loads[1] == 1, "`parts off` with a cover open: loaded at once");
        Play u;
        u.ejects = false;  // `hold off`: the game reloads by itself
        Ready(&u, 1, Cover(1));
        Check(u.loads[1] == 1 && !u.out.parts.hold[1] && u.Count(Event::PartUp) == 0, "where the game may not be held (`hold off`), its parts are not either");
    }
    {
        // The quick reload: the gun to the hip, everything at once.
        for (int i = 0; i < 2; ++i) {
            Play p;
            Give(&p, i, Cover(i));
            Empty(&p, i);
            p.Run(0.8f);
            p.Move(i, p.Hip(i), 0.4f);
            p.pair[i] = p.rest[i] = true;
            const float at = p.now;
            float took = -1;
            bool shut = false;
            p.each = [&] {
                if (took < 0 && p.loads[i]) took = p.now - at, shut = p.out.parts.open[i][0] == 0;
            };
            p.Run(1);
            Check(p.Said({Event::OldOut, Event::PartUp, Event::Grabbed, Event::Seated, Event::PartShut}) && p.Last().own && !p.Last().byHand && !p.Last().perfect && p.loads[i] == 1 &&
                      took > 0.28f && took < 0.36f && shut,
                  "the quick reload: magazine in and cover shut in the same 0.3 s, no bonus");
        }
        // The cover still open: the gun to a hip, thumb and grip, is as good.
        Play q;
        Ready(&q, 1, Cover(1));
        q.Move(0, Play::Front(0), 0.3f);
        q.Move(1, q.Hip(0), 0.4f);
        const ForGrips g = q.flow.Grips(q.c);
        q.pair[1] = q.rest[1] = true;
        q.Run(0.1f);
        Check(g.out[1] && q.loads[1] == 1 && !q.Last().byHand && q.Count(Event::Grabbed) == 1, "a cover left open: the gun at a hip, grip and thumb, shuts it, and that squeeze stows no weapon");
        // The other thumb at a hip gets no second magazine for it.
        Play r;
        Ready(&r, 1, Cover(1));
        r.rest[0] = false;
        r.Move(0, r.Hip(0), 0.4f);
        Miss why = Miss::None;
        r.each = [&] { why = r.out.miss != Miss::None ? r.out.miss : why; };
        r.rest[0] = true;
        r.Run(0.3f);
        Check(r.Count(Event::Grabbed) == 1 && why == Miss::PartOpen, "a thumb at the hip with only a cover to shut: no second magazine, and the log says what is missing");
    }
    {
        // Kept shut until the game's own animation would be over: it may lift the cover once more.
        Play p;
        Give(&p, 1, Cover(1));
        Empty(&p, 1);
        const float at = p.now;
        p.Move(1, p.Hip(1), 0.2f);
        p.pair[1] = p.rest[1] = true;
        float free = -1;
        bool stays = true;
        p.each = [&] {
            if (p.loads[1] && p.out.parts.hold[1]) stays = stays && p.out.parts.open[1][0] == 0;
            if (free < 0 && p.loads[1] && !p.out.parts.hold[1]) free = p.now - at;
        };
        p.Run(2.5f);
        Check(stays && free > 1.55f && free < 1.7f, "loaded faster than the game's own reload: the cover is kept shut until that would be over, then let go");
        p.each = nullptr;
        p.ammo[1].inMagazine = 0;
        p.Run(0.8f);
        Check(p.Said({Event::OldOut, Event::Grabbed, Event::Seated, Event::PartShut, Event::OldOut, Event::PartUp}) && p.out.parts.open[1][0] == 1,
              "loaded before it ever sprang up; empty again: up it comes");
    }
}

void PartsDrawn() {
    // The AC's hand is drawn over the part and lies on it, whatever the player's own hand does behind it.
    Play p;
    Ready(&p, 1, Cover(1));
    p.Run(0.5f);
    p.pulls = 0;
    Over(&p, 1);
    p.Move(0, AtPart(p, 1, 0, -9) + V3{8, 0, 0}, 0.2f);
    float beside = 0, along = 0;
    int on = 0;
    p.each = [&] {
        const Flow& f = p.out.flow;
        if (!p.out.partTouched[1] || f.pull < 0.999f) return;
        const V3 palm = Into(PoseOf(p.Gun(1)), PoseOf(f.pullTo)).pos * kMetre;
        const V3 part = p.plan[1].part[0].touch * kMetre - V3{0, (1 - p.out.parts.open[1][0]) * 0.4f * kMetre - kPalm, 0};
        beside = std::max(beside, std::hypot(palm.x - part.x, palm.z - part.z));
        along = std::max(along, std::fabs(palm.y - part.y));
        ++on;
    };
    p.Move(0, AtPart(p, 1, 0, 3) + V3{8, 0, 0}, 0.6f);
    Check(on > 10 && along < 0.3f && beside < 3.6f && beside > 2.5f, "pressed 8 cm beside it: the AC's palm lies on the cover, drawn most of the way over it");
    p.Move(0, AtPart(p, 1, 0, 9) + V3{8, 0, 0}, 0.2f);
    p.Run(0.3f);
    p.each = nullptr;
    Check(p.loads[1] == 1 && p.out.flow.pull == 0 && p.pulls < 5, "and it is given back without a jump");
    std::printf("      on it for %d steps, %.2f cm off along, %.2f beside; the drawn hand moved %.1f cm a step at most\n", on, along, beside, p.pulls);
    // The palm is what meets it, 0.64 m out from the hand bone (`hand palm`), however the hand is turned.
    for (float turned : {0.0f, 50.0f}) {
        Play r;
        r.palm = {0.05f, 0.62f, 0.15f};
        r.tilt[0] = turned;
        Ready(&r, 1, Cover(1));
        r.Run(0.3f);
        const auto out = [&] {  // from the bone to the palm, cm from the neck
            const Pose3 bone = PoseOf(r.World(r.hand[0], r.tilt[0], r.aim[0]));
            return Into({r.ac, r.turn}, {bone.pos + vr::Rot(bone.turn, r.palm), {}}).pos * (100 / r.scale) - r.hand[0];
        }();
        r.Move(0, AtPart(r, 1, 0, 2) - out + V3{-26, 0, 0}, 0.2f);
        r.Move(0, AtPart(r, 1, 0, -9) - out, 0.2f);
        float first = 100, off = 0;
        for (float past = -9; past < 3; past += 0.1f) {
            r.hand[0] = AtPart(r, 1, 0, past) - out + V3{4, 0, 0};
            r.Step();
            const Flow& f = r.out.flow;
            if (r.out.partTouched[1] && first > 99) first = past;
            if (!r.out.partTouched[1] || f.pull < 0.999f) continue;
            const Pose3 to = PoseOf(f.pullTo);
            const V3 palm = Into(PoseOf(r.Gun(1)), {to.pos + vr::Rot(to.turn, r.palm), {}}).pos * kMetre;
            off = std::max(off, std::fabs(palm.y - (r.plan[1].part[0].touch.y * kMetre - (1 - r.out.parts.open[1][0]) * 0.4f * kMetre + kPalm)));
        }
        const float open = r.out.parts.open[1][0];
        Check(std::fabs(first) < 0.2f && Near(open, 1 - 3 / (0.4f * kMetre), 0.04f) && off < 0.3f && r.pulls < 8,
              turned > 0 ? "... the hand turned as well" : "the drawn palm meets it, not the wrist bone 8 cm behind, and is what is drawn onto it");
        if (r.pulls >= 8 || off >= 0.3f) std::printf("      first at %.2f, open %.2f, off %.2f, moved %.1f\n", first, open, off, r.pulls);
    }
    Play q;
    q.c.arm = false;
    Ready(&q, 1, Cover(1));
    Over(&q, 1);
    q.Move(0, AtPart(q, 1, 0, 6), 0.3f);
    q.Run(0.05f);
    Check(q.loads[1] == 1 && q.reached == 0, "`arm off`: shut, the AC's hand never drawn");
}

// Anything a player and a bad connection can do, for hours: finite, one event at a time, and never stuck.
void Anything() {
    std::mt19937 rng(20261222);
    auto r = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); };
    bool finite = true, inRange = true, dropsOk = true;
    int grabbed = 0, seated = 0, dropped = 0, quick = 0, perfect = 0;
    bool sums = true;
    int stuck = 0, shut = 0, byHand = 0;
    float held = 0;
    bool oneByOne = true;
    for (int game = 0; game < 60; ++game) {
        Play p;
        p.c.anywhere = game % 5 == 0;
        p.c.flick = game % 3 == 0 ? kFlick : 0;
        p.takes = game % 7 == 0 ? -1.0f : 0.05f;
        p.racks = game % 2 == 0;
        p.speed = {r(-85, 85), r(-20, 20), r(-85, 85)};
        // Two games in three with plans: every kind of part, one to three of them.
        if (game % 3)
            for (int i = 0; i < 2; ++i) AnyPlan(&p, i, game * 2 + i);
        V3 to[2] = {p.hand[0], p.hand[1]};
        float off = 0;
        for (int k = 0; k < 6000; ++k) {
            for (int i = 0; i < 2; ++i) {
                if (r(0, 1) < 0.02f) {
                    const float where = r(0, 1);
                    if (where > 0.94f) to[i] = AtPart(p, 1 - i, 0, -8);
                    else if (where > 0.88f) to[i] = AtPart(p, 1 - i, 0, 8);
                    else if (where > 0.80f) to[i] = p.Over(i, r(-10, 30));
                    else to[i] = where < 0.4f ? p.Hip(i) + V3{r(-15, 15), r(-15, 15), r(-10, 10)} : (where < 0.7f ? p.AtWell(i) + V3{r(-15, 15), r(-15, 15), r(-15, 15)} : V3{r(-60, 60), r(-60, 40), r(-20, 70)});
                }
                p.hand[i] = vr::Lerp(p.hand[i], to[i], 0.06f);
                if (r(0, 1) < 0.01f) p.rest[i] = !p.rest[i];
                if (r(0, 1) < 0.02f) p.trigger[i] = !p.trigger[i];
                if (r(0, 1) < 0.02f) p.grip[i] = !p.grip[i];
                if (r(0, 1) < 0.0005f) p.havePlan[i] = !p.havePlan[i];
                if (r(0, 1) < 0.0003f) p.c.parts = !p.c.parts;
                if (r(0, 1) < (p.tracked[i] ? 0.002f : 0.05f)) p.tracked[i] = !p.tracked[i];
                if (r(0, 1) < (p.well[i] ? 0.002f : 0.05f)) p.well[i] = !p.well[i];
                if (r(0, 1) < (p.ammo[i].ok ? 0.002f : 0.05f)) p.ammo[i].ok = !p.ammo[i].ok;
                if (p.trigger[i] && p.ammo[i].inMagazine > 0 && !p.out.flow.withhold[i] && k % 12 == 0) --p.ammo[i].inMagazine;
                if (r(0, 1) < 0.01f && vr::Len(p.hand[i] - p.Hip(i)) < 40) p.pair[i] = p.rest[i] = true;
                if (r(0, 1) < 0.01f) p.tilt[i] = r(-90, 90);
                if (r(0, 1) < 0.0005f) p.Fill(i, static_cast<int>(r(0, 31)), static_cast<int>(r(0, 200)));
                for (float o : p.out.parts.open[i]) inRange = inRange && o >= 0 && o <= 1;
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
            off = f.stage == Stage::Idle || f.stage == Stage::Parts || p.rest[h] || p.mode != Mode::Play ? 0 : off + 0.02f;
            held = std::max(held, off);
        }
        // Everything still for as long as a part may ever take: no weapon with a magazine in it is left unloaded.
        p.mode = Mode::Play;
        for (int i = 0; i < 2; ++i) {
            p.tracked[i] = p.well[i] = p.ammo[i].ok = true;
            p.rest[i] = p.grip[i] = p.trigger[i] = false;
        }
        p.Run(13);
        stuck += p.out.flow.stage != Stage::Idle || p.out.partWaits[0] || p.out.partWaits[1] || p.out.partTouched[0] || p.out.partTouched[1];
        for (const Flow& f : p.flows) {
            shut += f.event == Event::PartShut;
            byHand += f.event == Event::PartShut && f.byHand;
        }
        grabbed += p.Count(Event::Grabbed);
        seated += p.Count(Event::Seated);
        for (const Flow& f : p.flows) {
            quick += f.event == Event::Seated && f.own;
            perfect += Loads(f) && f.perfect;
            sums = sums && f.bonus >= 0 && f.bonus <= 5 && (f.perfect || f.bonus == 0) && !(f.perfect && f.event == Event::Seated && f.own) &&
                   (Loads(f) || f.bonus == 0);
        }
        for (const Ammo& a : p.ammo) sums = sums && a.inMagazine <= 35 && a.reserve >= 0;
        dropped += p.Count(Event::Dropped);
        oneByOne = oneByOne && p.oneByOne;
        dropsOk = dropsOk && p.Count(Event::Seated) + p.Count(Event::Dropped) <= p.Count(Event::Grabbed);
    }
    std::printf("      random play: %d taken, %d in (%d quick, %d perfect), %d dropped\n", grabbed, seated, quick, perfect, dropped);
    Check(quick > 20 && perfect > 5 && sums, "... some of them quick, some perfect, and no round was ever made from nothing");
    Check(grabbed > 200 && seated > 50 && dropped > 50, "random play takes, seats and drops magazines");
    Check(finite && inRange, "every place is a number, every pull between 0 and 1");
    Check(oneByOne && dropsOk, "one event at a time, and none seated or dropped that was not taken");
    std::printf("      parts: %d shut, %d of them by a hand\n", shut, byHand);
    Check(shut > 60 && byHand > 10, "parts were shut, some of them by a hand");
    Check(stuck == 0, "13 s of quiet after each game: no part is still open, no weapon left unloaded behind one");
    Check(held < 8, "with the thumb off nothing stays in a hand");
    if (held >= 8) std::printf("      held %.1f s\n", held);
}
}  // namespace

int main() {
    // The game's count may still run after the last thing the hand does: the parts must not spring open meanwhile.
    Check(rv::weaponammo::kMostRun <= rv::reload::hands::kSettle - 0.15f, "the count's last seconds are over before the hands let go of the parts");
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
    Quick();
    QuickPush();
    QuickBare();
    Perfect();
    Flicks();
    Body();
    Stand();
    PartsByHand();
    PartsStraight();
    PartsPerfect();
    Slide();
    PartsRack();
    EveryGun();
    GripAlone();
    PartsKinds();
    PartsTrouble();
    PartsDrawn();
    Hooks();
    Anything();
    Check(Play::bothLit == 0, "in all of it no gun's magazines ever glowed together with its part");
    std::printf("reload_flow_selftest: %d checks, %d failure(s)\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
