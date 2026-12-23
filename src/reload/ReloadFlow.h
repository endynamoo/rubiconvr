#pragma once
// Manual reloads, the hands (docs/RELOAD.md "The hands"): from both controllers and both weapons to one Flow
// (ReloadTypes.h). A thumb on the thumbrest at a hip takes a magazine, whatever that hand holds; near the OTHER arm's
// magazine well it is drawn onto the well's line and goes in by itself. Pure: reload_flow_selftest.
//
//   any                       OldOut       a weapon ran empty: the game throws its magazine out by itself
//   any                       OldOut       ... or its gun was rolled in a flick (`eject flick`): Flow::thrown
//   Idle -> InHand            Grabbed      a take at a hip (Take, below), for a weapon whose magazine is OUT
//   Idle                      NothingLeft  the same with nothing in reserve
//   InHand -> Idle            Dropped      the thumb lifted away from the well; the game's ammunition was never touched
//   InHand -> Magnet          MagnetOn     the magazine within `reach` of the well's line
//   Magnet -> InHand          MagnetOff    carried off again, the thumb still down
//   Magnet -> Seating                      on the line: from here it goes in whatever the hand does
//   Seating -> Idle           Seated       Flow::perfect when it was slammed in
//   Idle -> Seating           Grabbed      the quick reload: the weapon itself onto a hip's magazine, grip and thumb held
//                                          (QuickReload.h): Flow::own
//   Seating -> Idle           MagnetOff    ... let go before it was in: Flow::own, the magazine is back at the hip
//   any                       DryFire      the trigger pulled on an empty weapon
//   Idle -> Parts             PartUp, PartTouched, PartShut: a weapon with a plan is loaded when its own parts are shut as
//                             well (PartWork.h, one an arm); without one, with Seated. A hand at a part is not busy: the
//                             other weapon's magazine goes its way meanwhile, and Parts is told while none is on its way
//
// THE RESTING THUMB. In play a thumb lies on the rest most of the time, so a touch says little. A magazine is taken by
//   1. a NEW touch (the thumb was off for `lift`) inside a hip's zone, or made up to `early` before the hand got there;
//   2. a hand that ARRIVES in the zone with its thumb down, once per arrival;
//   3. thumb and grip together at a hip (HandIn::pair: carry/CarryFlow.h decides whose squeeze it is).
// A hand that hangs at the hip with the thumb down never takes one, nor does a hand in front of the body. While that
// hand's OWN weapon is out as well, thumb and grip load that one, so a thumb alone waits `pair` for the grip first.
//
// THE SLAM is judged by the magazine's own movement in the well's frame (SlamMeter), not by where it is: every well is a
// guess to some centimetres, and two controllers cannot meet. Toward the well, mostly along its line, at `slam` or faster
// while the magnet has it: then it goes home at that speed and is perfect. A hand that still moves gets `slam_wait` for it
// before the magnet draws the magazine in; one that stops, or pushes slowly, is seated by the magnet as ever.
//
// WHERE THE NUMBERS COME FROM. Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same owner, branch test/next,
// src/game), whose owner felt them in the headset. All are the PLAYER's centimetres and seconds; the AC's arm is some
// 8.19 times as long (vrik's log), so `scale` turns them into the game's metres.
//   zone 45 and 30  [live] run64 and run65: magazines were taken 14 to 21 cm from a hip and 11 to 16 ahead of the neck;
//                   26 and 10 (BowGrips.h's quiver) had refused them
//   keep 6, leave 8 BladeWipe.h: takes at 9, lets go at 14
//   pair 0.3        [live] run65: grip and thumb of one grab came 0.24, 0.00 and 0.03 s apart, in both orders
//   early 1.0       BowGrips.h reachingQuiver_: hands close 17 cm short of the quiver, 0.2 s early
//   grace 0.25      ThumbRest.h kThumbGraceMs: a steady rest read as off for 150 ms (so `lift` 0.17 too)
//   reach 35        [live] run65: the magnet took all three at 33 to 35 cm (BowNock.h kString 25 before)
//   lock 0.16       NativeDraw.h kTurn, DrawSheathe.h turnTime (ArrowNock.h's snap is 0.04 of a second, a small arrow's)
//   pull_in 30      DrawSheathe.h: the tanto's magnet
//   run-up 6        DrawSheathe.h: the scabbard's mouth takes within 6
//   back 0.2        ArrowNock.h kUnlockTime: the hand is the player's again
//   kHoldTake 0.15  NativeDraw.h: held this long before anything else may take it
//   slam 120        [live] in part: in run65 the pilot's plain seatings pushed at 100 cm/s at most, mostly under 75
// Guesses, to be tuned: span, arrive_time, hold, the pull's growth towards the well (kNearer), quick, after, slam_wait,
// everything of the flick.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "body/VrikMath.h"
#include "reload/HipReach.h"
#include "reload/PartTypes.h"
#include "reload/PartWork.h"
#include "reload/QuickReload.h"
#include "reload/ReloadConfig.h"
#include "reload/ReloadTypes.h"
#include "xr/StereoPose.h"

namespace rv::reload::hands {

using stereo::Quat;

inline constexpr float kHoldTake = 0.15f;    // s in the hand before the magnet may have it
inline constexpr float kRunUp = 6.0f;        // cm: it goes in from at least this far before the well
inline constexpr float kNearer = 3.0f;       // the pull at the well: 1 + this times as fast as at the line's end
inline constexpr float kPushMost = 300.0f;   // cm/s: a hand that pushes it in counts up to this
inline constexpr float kSeatMost = 1.5f;     // s: home by then, whatever the numbers say
inline constexpr float kWellHold = 0.25f;    // s the well may be unread while the magnet has it
inline constexpr float kFarFromHip = 999;     // cm
inline constexpr float kHandHold = 2.0f;     // s the hand may be untracked with a magazine in it
inline constexpr float kAmmoHold = 0.5f;     // s the ammunition may be unread
inline constexpr float kArriveLate = 0.3f;   // s: an arrival that could not be served by then is a hand that hangs there
inline constexpr float kSettle = 1.0f;       // s after Seated for the game's count to rise before the next is taken
inline constexpr float kDropShown = 0.25f;   // s Flow::magazine stays where it was let go
inline constexpr float kLongStep = 0.1f;     // s: a longer step counts as this
inline constexpr float kBreak = 0.5f;        // s: a gap in which anything may have happened: a thumb that is down now is resting
inline constexpr float kGripGrace = 0.08f;   // s a grip may read open and still hold the magazine: a finger is surer than a thumb
inline constexpr float kGripLift = 0.06f;    // s it was open before it closes anew
inline constexpr float kGripEarly = 0.35f;   // s before the hip a grip may have closed for the magazine there
inline constexpr float kPairKeep = 0.3f;     // s a thumb and grip wait for the hand of the last magazine to come back
inline constexpr float kQuickFrom = 25.0f;   // cm: the quick reload's magazine comes to its well from here (`quick_way hold`)
inline constexpr float kFromRack = 0.12f;    // s for a magazine from its place at the hip into the hand
inline constexpr float kQuickGrip = 12.0f;   // cm outside `quick_reach` in which a grip already is the quick reload's
// `grab reach` (HipReach.h) for the gun itself: its hand went this far within kReachBack. The dips of runs 71 to 76 did 21 to 62 cm,
// but for one of 14; a hand that fired its shoulder weapon near the hip 1 to 14. (Its well goes further: a wrist that turns is enough.)
inline constexpr float kQuickMoved = 18.0f;  // cm; with the eyes down kQuickSeen of it
inline constexpr float kQuickSeen = 0.6f;
inline constexpr float kQuickNear = 16.0f;   // cm: the eyes on it and the well this near, it needs no movement
// The slam.
inline constexpr float kSlamOver = 0.05f;    // s a hand's speed is taken over
inline constexpr float kSlamLeast = 0.03f;   // ... and at least: one tracked place alone is no speed
inline constexpr float kSlamShare = 0.6f;    // this much of the movement is along the well's line
inline constexpr float kOneStep = 0.65f;     // more than this in one step of three: the tracking jumped, not the hand
inline constexpr float kHandMost = 1200.0f;  // cm/s: faster is no hand
inline constexpr float kStill = 40.0f;       // cm/s: under this the hand has stopped
// The flick.
inline constexpr float kFlickTime = 0.2f;    // s
inline constexpr float kFlickLeast = 0.04f;  // ... and at least
inline constexpr float kFlickSwing = 45.0f;  // degrees the barrel itself may turn in it
inline constexpr float kFlickQuiet = 0.3f;   // s since that gun's trigger
inline constexpr float kFlickAgain = 0.6f;   // s to the next
inline constexpr float kFlickHip = 26.0f;    // cm: nearer a hip the gun is on its way to a holster
inline constexpr float kThrowWait = 3.2f;    // s for the game to take a thrown magazine out (AmmoHold.h kSeatWaitMs)
// The weapon's parts.
inline constexpr float kPartsMay = 0.5f;     // s the game's side may not hold this weapon before its parts are the game's again
inline constexpr float kAfterGame = 0.1f;    // s past the game's own reload its parts are kept shut: it may still lift them

inline float SmoothStep(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// ---- What goes in ----------------------------------------------------------------------------------------------

enum class Mode : uint8_t {
    Away,    // no AC of ours in play: everything is forgotten
    Paused,  // the game stands still, or another program has the controls: nothing moves, nothing is lost
    Play,
};

struct HandIn {
    bool tracked = false;
    bool rest = false;     // the thumbrest is touched; with `take grip` (Config::gripOnly): the grip is closed
    bool lying = false;    // the thumb lies on its rest, whatever takes the magazines: only a gun held so throws one out
    bool trigger = false;  // pulled
    bool grip = false;     // squeezed: takes hold of a part that is to be pulled
    bool pair = false;     // this step: thumb and grip closed at a hip, and the grip is the reload's (carry/CarryFlow.h)
    bool behind = false;   // behind a shoulder, where a holster is (carry/CarryFlow.h): then it is at no hip
    V3 body;               // the player's hand from the neck: x right, y up, z ahead of the body, cm (BodyFrame)
    Place world;           // the AC's hand where the player has it, before any pull: z up out of the fist (the thumb's
                           // side), y the way the fingers point
    V3 palm;               // its palm in that place's own frame, metres: what meets a part (`world` is the hand bone's)
    bool full = false;     // a weapon is in it: a magazine is held beside that
};

struct Input {
    Mode mode = Mode::Away;
    float dt = 0;
    float scale = 8.19f;  // the game's metres for one of the player's
    float pitch = 0;      // of the player's eyes, degrees: down is less than 0
    HandIn hand[kArms];
    Ammo ammo[kArms];
    Place well[kArms];    // each arm's own weapon's
    bool ejects[kArms] = {};  // somebody takes a thrown magazine out of this weapon (`sim`, or the game's side with `hold on`)
    Quat turn;            // the AC's in the world: its turning is not the hands'
    Place rack[kArms];    // the magazines at the hips (HipRack.h): their mouths, z the way in; not ok: not known
    // The weapons' own parts. Without either a weapon is loaded by its magazine alone.
    Place gun[kArms];     // each arm's weapon bone, its own axes: a plan's frame (PartTypes.h)
    const WeaponPlan* plan[kArms] = {};  // the plan of the weapon in it, for this step; null: none
};

// What the holsters must know before they take a grip (carry/CarryFlow.h), as of the last step.
struct ForGrips {
    bool on = false;
    float pair = 0, after = 0;               // the words
    bool gripOnly = false;
    bool out[kArms] = {};                    // this arm's magazine is out, and the reserve has another; or a part is open
    bool wants[kArms] = {};                  // ... the magazine alone, and none is on its way to it
    bool part[kArms] = {};                   // it is in, with rounds gone
    float held[kArms] = {1e9f, 1e9f};        // s since this hand had a magazine; 0: it has one
    float took[kArms] = {1e9f, 1e9f};        // s since it took one
};

// Why a new touch took nothing, for the log.
enum class Miss : uint8_t { None, NotAtHip, NotRead, NoMagazine, Full, StillIn, JustSeated, PartOpen, OwnOut };
inline const char* MissText(Miss m) {
    switch (m) {
        case Miss::NotAtHip: return "not at a hip";
        case Miss::NotRead: return "the other arm's weapon is not read";
        case Miss::NoMagazine: return "the other arm's weapon takes no magazine";
        case Miss::Full: return "the other arm's magazine is full";
        case Miss::StillIn: return "the other arm's magazine is still in: it has to be out first (fired empty, or `eject flick`)";
        case Miss::JustSeated: return "one just went in";
        case Miss::PartOpen: return "the other arm's magazine is in, but a part of that weapon is still open: shut it by hand (docs/RELOAD-PARTS.md)";
        case Miss::OwnOut: return "the other arm needs none, this hand's own weapon does: hold the grip as well";
        default: return "";
    }
}

struct Output {
    Flow flow;
    Miss miss = Miss::None;     // this step's
    Arm missHand = Arm::Left;
    bool arrived = false;       // the newest magazine was taken by a hand that arrived, not by a new touch
    bool paired = false;        // ... by thumb and grip
    bool noEject = false;       // this step: a flick that nobody can answer (Input::ejects)
    float roll[kArms] = {};     // degrees each gun rolled about its barrel within kFlickTime
    // The hand with the magnet on, for the newest magazine, cm/s: along the well's line, and in all.
    float pushCm = 0, moveCm = 0;
    bool hint[kArms] = {};      // this step: the hand came to a hip and its other arm's weapon wants a magazine
    float hipCm[kArms] = {-1, -1};  // to the nearer hip; -1: not tracked
    float grabCm[kArms] = {}, movedCm[kArms] = {}, looks[kArms] = {};  // HipReach.h
    float wellCm = -1;          // the magazine in the hand to the well's line; -1: no magazine, or no well
    float lineCm = 0;           // on the line: how far before the well
    // The magazines at the hips, and the quick reload.
    bool wants[kArms] = {};     // this arm's weapon needs a magazine, and none is on its way to it
    int tookAt = -1;            // this step: the one at that hip (0: the left) was taken
    float quickCm[kArms] = {-1, -1};  // each gun's well to the nearer hip's magazine; -1: not known
    int quickSide[kArms] = {};  // ... that hip
    bool quickFar[kArms] = {};  // thumb and grip are held for the quick reload, the gun is not there yet
    float quickPushed = 0;      // cm: the push of the newest one
    bool quickIn = false;       // ... which sent it in; else it waited
    float onGun = 1;            // Racks::onGun
    // The weapons' own parts.
    PartsWanted parts;          // all but `tickMs`
    bool partTouched[kArms] = {};         // a hand is on this weapon's part
    float partCm[kArms] = {-1, -1};       // ... or this far from it; -1: no part to be worked, or not known
    float partGone[kArms] = {};           // how much of its way that part has: 0 as it was found, 1 where it locks
    bool partTap[kArms] = {};             // ... which is too short to feel
    bool partPulls[kArms] = {};           // ... or a rack: pulled back and let go
    bool partWaits[kArms] = {};           // a part of this weapon is open, its magazine in, and no hand is on it
    int partAt[kArms] = {-1, -1};         // the part whose turn it is, its magazine in; -1: none (PartGlow.h)
    bool partGrip[kArms] = {};            // this HAND's grip is a part's, not its shoulder weapon's
    bool eventTap = false;                // Flow::part of this step's event is one too short to feel
    bool eventPulls = false;              // ... or a rack
    PartWork::Last lastShut[kArms];       // how the newest part of each weapon was shut
};

// ---- Places ------------------------------------------------------------------------------------------------------

inline Quat TurnOf(const Place& p) {
    const V3 z = vrik::UnitOr(p.z, {0, 0, 1});
    V3 y = p.y - z * vrik::Dot(p.y, z);
    if (!vrik::Unit(&y)) y = vrik::AnyPerpendicular(z);
    return vrik::FromAxes(vrik::Cross(y, z), y, z);
}
inline Place At(V3 pos, Quat q) {
    Place p;
    p.ok = true;
    p.pos = pos;
    p.x = vrik::Rot(q, {1, 0, 0});
    p.y = vrik::Rot(q, {0, 1, 0});
    p.z = vrik::Rot(q, {0, 0, 1});
    return p;
}

// A place in another's frame, and back.
struct Pose3 {
    V3 pos;
    Quat turn;
};
inline Pose3 PoseOf(const Place& p) { return {p.pos, TurnOf(p)}; }
inline Pose3 Into(const Pose3& frame, const Pose3& p) {
    const Quat inv = vrik::QConj(frame.turn);
    return {vrik::Rot(inv, p.pos - frame.pos), vrik::QNorm(vrik::QMul(inv, p.turn))};
}
inline Pose3 OutOf(const Pose3& frame, const Pose3& p) {
    return {frame.pos + vrik::Rot(frame.turn, p.pos), vrik::QNorm(vrik::QMul(frame.turn, p.turn))};
}

// ---- The player's body --------------------------------------------------------------------------------------------

// Where the hips are, from the headset alone: under the neck (which stays put as the head nods and turns), turned as the
// head is but not with every glance: the body follows once the head is kLoose off it, and slowly in between.
class BodyFrame {
public:
    static constexpr float kLoose = 35.0f * vrik::kRad;
    static constexpr float kFollow = 3.0f;  // s
    void Reset() { have_ = false; }
    void Step(const stereo::Pose& head, float dt) {
        const V3 f = vrik::Rot(head.q, {0, 0, -1}), u = vrik::Rot(head.q, {0, 1, 0});
        // Looking down, the head's up points ahead; looking up, back.
        const float x = f.x - u.x * f.y, z = f.z - u.z * f.y;
        if (x * x + z * z > 1e-4f) {
            const float yaw = std::atan2(x, -z);
            if (!have_) yaw_ = yaw;
            float off = vrik::WrapPi(yaw - yaw_);
            off *= std::exp(-std::max(dt, 0.0f) / kFollow);
            off = std::clamp(off, -kLoose, kLoose);
            yaw_ = vrik::WrapPi(yaw - off);
            have_ = true;
        }
        const V3 eye{head.p.x, head.p.y, head.p.z};
        neck_ = eye + vrik::Rot(head.q, {0, -0.147f, 0.105f});  // roomscale/RoomScale.h's kNeckUp, kNeckForward
    }
    bool Have() const { return have_; }
    // A point in OpenXR's LOCAL, cm from the neck: x right, y up, z ahead.
    V3 In(stereo::Vec3 p) const {
        const V3 d = V3{p.x, p.y, p.z} - neck_;
        const float s = std::sin(yaw_), c = std::cos(yaw_);
        return {(d.x * c + d.z * s) * 100, d.y * 100, (d.x * s - d.z * c) * 100};
    }

    // ... and back: such a place in LOCAL.
    stereo::Vec3 Out(V3 cm) const {
        const float s = std::sin(yaw_), c = std::cos(yaw_);
        const V3 p = neck_ + V3{cm.x * c + cm.z * s, cm.y, cm.x * s - cm.z * c} * 0.01f;
        return {p.x, p.y, p.z};
    }

private:
    bool have_ = false;
    float yaw_ = 0;
    V3 neck_;
};

// A hand to the nearer hip, cm.
inline float HipDistance(const Config& c, V3 body) {
    const float dy = body.y + HipDown(c), dz = body.z + c.hipBack, dx = std::fabs(body.x) - c.hipOut;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// ---- The thumb -------------------------------------------------------------------------------------------------------

class Thumb {
public:
    // Before anything is known the thumb is taken to be resting.
    void Rest() {
        down_ = true;
        fresh_ = false;
        off_ = 0;
    }
    void Step(bool touched, const Config& c, float dt) {
        if (touched) {
            if (off_ >= (c.gripOnly ? std::min(c.lift, kGripLift) : c.lift)) {
                fresh_ = true;
                age_ = 0;
            } else {
                age_ += dt;
            }
            off_ = 0;
            down_ = true;
        } else {
            off_ += dt;
            age_ += dt;
            if (off_ >= (c.gripOnly ? std::min(c.grace, kGripGrace) : c.grace)) down_ = fresh_ = false;
        }
        touched_ = touched;
    }
    bool Down() const { return down_; }  // through the sensor's gaps
    bool Touched() const { return touched_; }
    // A new touch nobody used yet, long enough to be meant.
    bool Fresh(const Config& c) const { return fresh_ && touched_ && age_ >= c.touch; }
    bool Unused() const { return fresh_; }  // ... however short
    float Age() const { return age_; }
    void Use() { fresh_ = false; }

private:
    bool down_ = true, fresh_ = false, touched_ = false;
    float off_ = 0, age_ = 0;
};

// A hand at a hip.
class Zone {
public:
    void Rest() {
        in_ = true;
        open_ = false;
    }
    void Step(bool tracked, float cm, float ahead, const Config& c, float dt) {
        came_ = false;
        if (!tracked) return;  // the hips are where a headset's cameras lose the hands: it was where it was
        if (in_) {
            in_ = cm <= c.zone + c.keep && ahead <= c.front + c.keep;
            time_ += dt;
        } else if (cm <= c.zone && ahead <= c.front) {
            in_ = came_ = open_ = true;
            time_ = 0;
        }
        if (!in_) open_ = false;
    }
    bool In() const { return in_; }
    bool Came() const { return came_; }  // this step
    // Once per arrival, `after` seconds in; not much later either (the other hand was busy with a magazine).
    bool Arrival(float after) {
        if (!open_ || time_ < after) return false;
        open_ = false;
        return time_ < after + kArriveLate;
    }

private:
    bool in_ = true, came_ = false, open_ = false;
    float time_ = 0;
};

// ---- How a hand moves ------------------------------------------------------------------------------------------------

// How fast the magazine in the hand comes to its well, cm/s, over the last kSlamOver. Its place is given in the WELL's
// frame, so the AC's speed and its turning are not in it; a gun turned in the other hand hardly is, near the line.
class SlamMeter {
public:
    void Reset() { *this = SlamMeter{}; }
    void Step(bool seen, V3 at, float dt) {
        if (!seen || !std::isfinite(dt) || dt > kLongStep) return Reset();  // found again: where it was says nothing
        if (dt <= 0) return;
        if (!have_) {
            at_ = at;
            have_ = true;
            return;
        }
        for (int i = kSteps - 1; i > 0; --i) step_[i] = step_[i - 1];
        step_[0] = {at - at_, dt};
        at_ = at;
        n_ = std::min(n_ + 1, kSteps);
        V3 way;
        float time = 0, most = 0;
        int used = 0;
        while (used < n_ && time < kSlamOver) {
            way = way + step_[used].way;
            time += step_[used].dt;
            most = std::max(most, vrik::Len(step_[used++].way));
        }
        along_ = total_ = 0;
        const float cm = vrik::Len(way);
        if (time < kSlamLeast || cm > kHandMost * time || (used >= 2 && most > kOneStep * cm)) return;
        along_ = way.z / time;
        total_ = cm / time;
    }
    float Along() const { return along_; }  // toward the well
    float Total() const { return total_; }
    bool Slams(float least) const { return least > 0 && along_ >= least && along_ >= kSlamShare * total_; }

private:
    static constexpr int kSteps = 16;
    struct One {
        V3 way;
        float dt = 0;
    };
    One step_[kSteps];
    int n_ = 0;
    bool have_ = false;
    V3 at_;
    float along_ = 0, total_ = 0;
};

// How far a gun rolled about its barrel within kFlickTime, degrees. Aiming turns the barrel and a wrist rolls slowly; a
// flick rolls the gun with the barrel nearly still.
class RollMeter {
public:
    void Reset() { n_ = 0; }
    float Step(bool seen, Quat q, float dt) {
        if (!seen || !std::isfinite(dt) || dt > kLongStep) {
            Reset();
            if (!seen) return 0;
        }
        float step = 0;
        if (n_ > 0) {
            if (dt <= 0) return 0;
            float swing = 0;
            step = std::fabs(Roll(one_[0].q, q, &swing));
        }
        for (int i = kSteps - 1; i > 0; --i) one_[i] = one_[i - 1];
        one_[0] = {q, step, dt};
        n_ = std::min(n_ + 1, kSteps);
        float best = 0, time = 0, most = 0;
        for (int i = 0; i + 1 < n_; ++i) {
            time += one_[i].dt;  // from one_[i + 1] to one_[i]
            most = std::max(most, one_[i].step);
            if (time > kFlickTime) break;
            float swing = 0;
            const float roll = std::fabs(Roll(one_[i + 1].q, q, &swing));
            // Not in one step, nor quicker than a wrist can: then the tracking turned it.
            if (time >= kFlickLeast && i >= 1 && swing <= kFlickSwing && roll > best && most <= kOneStep * roll) best = roll;
        }
        return best;
    }

private:
    static float Roll(Quat from, Quat to, float* swing) {
        const Quat d = vrik::QMul(vrik::QConj(from), to);
        *swing = 2 * std::acos(std::min(1.0f, std::sqrt(d.y * d.y + d.w * d.w))) / vrik::kRad;
        return vrik::WrapPi(2 * std::atan2(d.y, d.w)) / vrik::kRad;
    }
    static constexpr int kSteps = 32;
    struct One {
        Quat q;
        float step = 0, dt = 0;
    };
    One one_[kSteps];
    int n_ = 0;
};

// ---- The flow --------------------------------------------------------------------------------------------------------

inline bool IsFull(const Ammo& a) { return a.magazineSize > 0 && a.inMagazine >= a.magazineSize; }

class ReloadFlow {
public:
    void Reset() {
        const uint32_t seq = seq_;
        *this = ReloadFlow{};
        seq_ = seq;  // the readers count on it going up
    }

    Output Step(const Input& in, const Config& c) {
        Output out;
        const float raw = std::isfinite(in.dt) && in.dt > 0 ? in.dt : 0.0f;
        const float dt = std::min(raw, kLongStep);
        if (in.mode == Mode::Away || !c.on) {
            Reset();
            out.flow.eventSeq = seq_;
            return out;
        }
        const bool gap = in.mode != was_ || raw > kBreak;
        was_ = in.mode;
        if (gap) {
            for (Thumb& t : thumb_) t.Rest();
            for (Zone& z : zone_) z.Rest();
            for (int i = 0; i < kArms; ++i) {
                reach_[i].Rest();
                asks_[i] = false;
            }
        }
        if (in.mode == Mode::Paused) {
            Fill(in, c, &out);
            return out;
        }
        u_ = (in.scale > 0.01f && std::isfinite(in.scale) ? in.scale : 1.0f) / 100.0f;
        for (int i = 0; i < kArms; ++i) {
            const HandIn& h = in.hand[i];
            const float cm = !h.tracked ? -1.0f : h.behind ? kFarFromHip : HipDistance(c, h.body);
            out.hipCm[i] = cm;
            thumb_[i].Step(h.rest, c, dt);
            zone_[i].Step(h.tracked, cm, h.body.z, c, dt);
            reach_[i].Step(h.tracked, h.body, in.pitch, c, dt);
            out.grabCm[i] = reach_[i].Cm();
            out.movedCm[i] = reach_[i].Moved();
            out.looks[i] = reach_[i].Looks();
            if (h.tracked) palm_[i] = h.palm;
            full_[i] = h.full;
            WatchQuick(in, i, c, dt, &out);
            // The other hand's quick reload runs: this one's turn comes after it.
            if (h.pair) pair_[i] = kPairKeep;
            else if (stage_ == Stage::Idle || !own_) pair_[i] = std::max(0.0f, pair_[i] - dt);
        }
        raw_ = raw;
        Weapons(in, dt, &out);
        for (int i = 0; i < kArms; ++i) Flick(in, i, c, dt, &out);
        for (int i = 0; i < kArms; ++i) QuickParts(in, i, c);
        fromRack_ = std::min(kFromRack, fromRack_ + dt);
        if (in.rack[rackSide_].ok) rackAt_ = in.rack[rackSide_];
        dropShown_ = std::max(0.0f, dropShown_ - dt);
        switch (stage_) {
            case Stage::Idle:
                Give(c, dt);
                Take(in, c, &out);
                break;
            case Stage::InHand:
                Give(c, dt);
                Carry(in, c, dt, &out);
                break;
            case Stage::Magnet: Pull(in, c, dt); break;
            case Stage::Seating: Seat(in, c, dt); break;
            case Stage::Parts: break;  // never `stage_`: told in Fill
        }
        for (int i = 0; i < kArms; ++i) PartsOf(in, i, c, dt, gap);
        DrawToPart(c, dt);
        for (int i = 0; i < kArms; ++i) {
            sinceTook_[i] += dt;
            sinceHeld_[i] = stage_ != Stage::Idle && I(hand_) == i ? 0.0f : sinceHeld_[i] + dt;
        }
        Fill(in, c, &out);
        return out;
    }

    // For the holsters' next step.
    ForGrips Grips(const Config& c) const {
        ForGrips g;
        g.on = c.on;
        g.pair = c.pair;
        g.gripOnly = c.gripOnly;
        g.after = c.after;
        for (int i = 0; i < kArms; ++i) {
            g.out[i] = out_[i] || work_[i].Working();
            g.wants[i] = out_[i] && !work_[i].Working() && !(stage_ != Stage::Idle && I(Weapon()) == i);
            g.part[i] = part_[i];
            g.held[i] = sinceHeld_[i];
            g.took[i] = sinceTook_[i];
        }
        return g;
    }

private:
    static constexpr int kQueue = 16;  // one leaves a step; two weapons' parts all at once are eight

    static int I(Arm a) { return static_cast<int>(a); }
    Arm Weapon() const { return own_ ? hand_ : Other(hand_); }

    struct Said {
        Event event = Event::None;
        Arm weapon = Arm::Right;
        bool thrown = false, perfect = false;
        int bonus = 0, part = -1, left = 0;
        bool byHand = false;
    };
    void Say(Event e, Arm weapon) { Say(Said{e, weapon}); }
    void Say(const Said& s) {
        if (queued_ < kQueue) queue_[queued_++] = s;
    }

    // Both weapons: run empty, changed, the trigger on nothing.
    void Weapons(const Input& in, float dt, Output* out) {
        for (int i = 0; i < kArms; ++i) {
            const Ammo& a = in.ammo[i];
            settle_[i] = std::max(0.0f, settle_[i] - dt);
            sinceOut_[i] += dt;
            if (thrown_[i] > 0 && (thrown_[i] -= dt) <= 0 && rounds_[i] > 0) oldOut_[i] = false;  // the game never took it out
            const bool pulled = in.hand[i].trigger && !trigger_[i];
            trigger_[i] = in.hand[i].trigger;
            if (!a.ok) {
                // Not read for a moment: an empty weapon stays empty, so its trigger does not slip through.
                unread_[i] += dt;
                if (unread_[i] > kAmmoHold) dry_[i] = out_[i] = part_[i] = false;
                out->flow.withhold[i] = dry_[i];
                continue;
            }
            unread_[i] = 0;
            if (seen_[i] && a.weapon == weapon_[i]) {
                if (a.inMagazine > rounds_[i]) {
                    oldOut_[i] = false;
                    settle_[i] = thrown_[i] = 0;
                } else if (a.inMagazine == 0 && rounds_[i] > 0) {
                    if (!oldOut_[i]) sinceOut_[i] = 0;  // else it was thrown out, a moment ago
                    if (work_[i].Is(PartWork::Phase::Done)) work_[i].Forget();
                    if (a.feed == Feed::Magazine && !oldOut_[i]) {
                        oldOut_[i] = true;
                        Say(Event::OldOut, static_cast<Arm>(i));
                    }
                }
            } else {
                oldOut_[i] = false;
                settle_[i] = thrown_[i] = 0;
                sinceOut_[i] = 1e9f;
            }
            seen_[i] = true;
            weapon_[i] = a.weapon;
            rounds_[i] = a.inMagazine;
            last_[i] = a;
            dry_[i] = ByHand(a.feed) && a.inMagazine <= 0;
            out_[i] = dry_[i] && a.reserve > 0 && settle_[i] <= 0;
            part_[i] = ByHand(a.feed) && a.inMagazine > 0 && !IsFull(a);
            out->flow.withhold[i] = dry_[i];
            // Loaded a moment ago, the game's count not up yet: no click after the sound that says so.
            if (dry_[i] && pulled && settle_[i] <= 0) {
                Said s{Event::DryFire, static_cast<Arm>(i)};
                s.part = work_[i].At();
                Say(s);
            }
        }
    }

    // A part-used magazine thrown out on purpose: the gun rolled sharply about its barrel, the thumb on its rest.
    void Flick(const Input& in, int i, const Config& c, float dt, Output* out) {
        const HandIn& h = in.hand[i];
        sinceTrigger_[i] = h.trigger ? 0.0f : sinceTrigger_[i] + dt;
        sinceFlick_[i] += dt;
        const bool seen = h.tracked && h.world.ok;
        out->roll[i] = roll_[i].Step(seen, seen ? vrik::QMul(vrik::QConj(in.turn), TurnOf(h.world)) : Quat{}, raw_);
        if (c.flick <= 0 || out->roll[i] < c.flick || sinceFlick_[i] < kFlickAgain) return;
        const bool carries = stage_ != Stage::Idle && I(hand_) == i;  // that movement is the other weapon's magazine's
        if (sinceTrigger_[i] < kFlickQuiet || !(c.gripOnly ? h.lying : thumb_[i].Down()) || carries || out->hipCm[i] < kFlickHip) return;
        if (!part_[i] || !in.ammo[i].ok || last_[i].reserve <= 0 || oldOut_[i]) return;
        sinceFlick_[i] = 0;
        if (!in.ejects[i]) {
            out->noEject = true;
            return;
        }
        oldOut_[i] = true;
        thrown_[i] = kThrowWait;
        sinceOut_[i] = 0;
        Said s{Event::OldOut, static_cast<Arm>(i)};
        s.thrown = true;
        Say(s);
    }

    // What this arm's weapon would get. None: a magazine, or nothing when none is left (`*empty`).
    Miss Need(const Input& in, int w, bool* empty) const {
        const Ammo& a = in.ammo[w];
        *empty = false;
        if (!a.ok) return Miss::NotRead;
        if (!ByHand(a.feed)) return Miss::NoMagazine;
        if (work_[w].Working()) return Miss::PartOpen;
        if (IsFull(a)) return Miss::Full;
        if (a.inMagazine > 0) return Miss::StillIn;
        if (settle_[w] > 0) return Miss::JustSeated;
        *empty = a.reserve <= 0;
        return Miss::None;
    }

    void Begin(int hand, bool own, Stage stage) {
        hand_ = static_cast<Arm>(hand);
        own_ = own;
        stage_ = stage;
        thumb_[hand].Use();
        pair_[hand] = touched_[hand] = 0;
        held_ = handLost_ = wellLost_ = ammoLost_ = seating_ = blend_ = 0;
        slam_ = push_ = move_ = 0;
        meter_.Reset();
        haveWell_ = haveHand_ = both_ = false;
        sinceTook_[hand] = 0;
        pushing_ = false;
        fromRack_ = kFromRack;
        Say(Event::Grabbed, Weapon());
    }

    // How far each gun's well is from the magazine at a hip, and whether its hand asks for that one.
    void WatchQuick(const Input& in, int i, const Config& c, float dt, Output* out) {
        const HandIn& h = in.hand[i];
        const Place& w = in.well[i];
        for (int s = 0; s < kArms && w.ok; ++s) {
            if (!in.rack[s].ok) continue;
            const float cm = ToRack(w.pos, in.rack[s].pos, in.rack[s].z, kRackTall * u_) / u_;
            if (out->quickCm[i] >= 0 && cm >= out->quickCm[i]) continue;
            out->quickCm[i] = cm;
            out->quickSide[i] = s;
        }
        // Down onto it: against the way its mouth points.
        const RackPose at = RackAt(c.rack, HipDown(c), c.hipBack, out->quickSide[i]);
        quick_[i].Watch(h.tracked, -vrik::Dot(h.body, at.into), stage_ == Stage::Seating && own_ && I(hand_) == i, dt);
        // Near it that squeeze is no shoulder weapon's.
        bool overOne = out->quickCm[i] >= 0 && out->quickCm[i] <= c.quickReach + kQuickGrip;
        const bool asked = asks_[i];
        if (Reaches(c)) overOne = asks_[i] = Asks(in, i, c, out->quickCm[i]);
        const bool wants = out_[i] || (Reaches(c) && work_[i].Working());
        out->hint[i] = Reaches(c) && c.quickPush && c.quick > 0 && wants && overOne && !asked && !h.grip;
        const bool mine = c.quickPush && c.quick > 0 && wants && (c.gripOnly ? overOne : thumb_[i].Down() && out->quickCm[i] >= 0);
        if (mine && overOne) out->partGrip[i] = true;  // with the grip alone before it closes, or the game would have it for a moment
        out->quickFar[i] = mine && h.grip && stage_ == Stage::Idle && !Reaches(c) && out->quickCm[i] > c.quickReach;
    }
    static bool Reaches(const Config& c) { return c.gripOnly && c.reaches && !c.anywhere; }
    // `grab reach`: the gun is brought down to the magazine at a hip. By its well, as HipReach.h judges a hand; or its hand itself
    // reached for the hip, wherever the barrel points, and there is nothing else there for it. A gun that lies there asks for nothing.
    bool Asks(const Input& in, int i, const Config& c, float cm) const {
        if (cm < 0) return false;
        const float moved = kQuickMoved * (1 - (1 - kQuickSeen) * reach_[i].Looks());
        const bool brought = (reach_[i].Looks() >= 0.5f && cm <= kQuickNear) ||
                             (reach_[i].Moved() >= moved && cm <= c.quickReach);
        const bool other = out_[1 - i] && !work_[1 - i].Working();
        return brought || (reach_[i].For() && !in.hand[i].behind && !other);
    }
    // A magazine leaves this hip.
    void FromRack(const Input& in, const Config& c, int side, Output* out) {
        rackSide_ = side;
        rackAt_ = in.rack[side];
        out->tookAt = side;
        fromRack_ = rackAt_.ok && c.rack.show != RackShow::Off ? 0.0f : kFromRack;
    }

    void Take(const Input& in, const Config& c, Output* out) {
        if (blend_ > 0) return;  // the hand of the last one is still on its way back; a new touch waits
        bool own[kArms] = {};    // this hand's own weapon wants one, or a part of it shut, and may have it the quick way
        for (int i = 0; i < kArms; ++i) {
            bool empty = false;
            own[i] = c.quick > 0 && ((Need(in, i, &empty) == Miss::None && !empty) || work_[i].Working());
        }
        for (int i = 0; i < kArms; ++i) {
            if (!own[i] || work_[i].Working()) continue;  // a part: QuickParts
            const bool push = c.quickPush && out->quickCm[i] >= 0;  // (a hip's magazine that is not known cannot be met)
            // Without the grip the movement has to say it all: the gun itself comes down onto the magazine, in one go.
            const bool bare = push && !c.quickGrip && in.hand[i].tracked && !in.hand[i].behind && out->quickCm[i] <= c.quickReach &&
                              quick_[i].Pushed() >= std::max(c.quickWay, kBarePush);
            if (push ? !bare && (!Held(in, i) || !(Reaches(c) ? asks_[i] : out->quickCm[i] <= c.quickReach)) : pair_[i] <= 0) continue;
            arrived_ = false;
            paired_ = true;
            Begin(i, true, Stage::Seating);
            Ends(in, 0);  // from this very step on, or it would be nowhere for one picture
            FromRack(in, c, push ? out->quickSide[i] : in.hand[i].body.x < 0 ? 0 : 1, out);
            pushing_ = push;
            if (push) quick_[i].Begin();
            line_ = push ? -kQuickUnder : -kQuickFrom;
            return;
        }
        enum How { kNot, kArrived, kTouched, kPaired };
        int best = -1, bestHow = kNot;
        bool bestEmpty = false;
        for (int i = 0; i < kArms; ++i) {
            const Arm hand = static_cast<Arm>(i);
            Thumb& t = thumb_[i];
            bool empty = false;
            const Miss miss = Need(in, I(Other(hand)), &empty);
            const bool wants = miss == Miss::None && !empty;
            const bool reaches = Reaches(c);
            if (reaches ? reach_[i].Began() && !in.hand[i].behind && !t.Down() && wants : zone_[i].Came() && !t.Down() && (wants || own[i]) && !c.anywhere)
                out->hint[i] = true;
            // Inside the zone itself, not in its rim (`zone_keep`): that reaches to where the guns are held.
            const bool here = reaches ? reach_[i].For() && !in.hand[i].behind : c.anywhere || (zone_[i].In() && in.hand[i].tracked && out->hipCm[i] <= c.zone && in.hand[i].body.z <= c.front);
            int how = kNot;
            if (c.gripOnly && miss != Miss::None) {  // nothing to take: that grip is the shoulder weapon's, and nobody's mistake
                if (t.Age() >= c.touch) t.Use();
                touched_[i] = false;
                pair_[i] = 0;
                continue;
            }
            if (own[i] && !work_[i].Working() && c.quickPush && out->quickCm[i] >= 0 && Held(in, i) &&
                (!c.gripOnly || (reaches ? asks_[i] : out->quickCm[i] <= c.quickReach + kQuickGrip))) {
                // Both together are for this hand's own gun, wherever it still is.
                t.Use();
                touched_[i] = false;
                pair_[i] = 0;
                continue;
            }
            if (pair_[i] > 0) {
                pair_[i] = 0;
                t.Use();
                if (miss == Miss::None) how = kPaired;
                else Missed(miss, hand, out);
            } else if (t.Fresh(c)) {
                touched_[i] = touched_[i] || here;
                if (own[i] && here && t.Age() < c.pair) continue;  // both are out: a grip now means this hand's own
                if (touched_[i]) {
                    t.Use();
                    touched_[i] = false;
                    if (miss == Miss::None) how = kTouched;
                    else Missed(own[i] ? Miss::OwnOut : miss, hand, out);
                } else if (t.Age() > (c.gripOnly ? std::min(c.early, kGripEarly) : c.early)) {
                    t.Use();
                    if (!c.gripOnly) Missed(Miss::NotAtHip, hand, out);
                }
            } else {
                touched_[i] = false;
                const float after = own[i] ? std::max(c.arriveTime, c.pair) : c.arriveTime;
                // A grip held for longer is the shoulder weapon's, still firing: it becomes the magazine's only with the eyes there.
                const bool came = reaches ? here && reach_[i].Looks() >= 0.5f && reach_[i].Arrival(after, kArriveLate) : zone_[i].Arrival(after);
                if (!c.anywhere && c.arrive && !t.Unused() && came && t.Down() && wants) how = kArrived;
            }
            if (how <= bestHow) continue;  // both hands at once: one magazine
            best = i;
            bestHow = how;
            bestEmpty = empty;
        }
        if (best < 0) return;
        if (bestEmpty) {
            hand_ = static_cast<Arm>(best);
            own_ = false;
            Say(Event::NothingLeft, Weapon());
            return;
        }
        for (int i = 0; i < kArms; ++i) {
            thumb_[i].Use();
            pair_[i] = 0;
        }
        arrived_ = bestHow == kArrived;
        paired_ = bestHow == kPaired;
        Begin(best, false, Stage::InHand);
        Ends(in, 0);
        FromRack(in, c, in.hand[best].body.x < 0 ? 0 : 1, out);
    }
    bool Held(const Input& in, int i) const { return in.hand[i].grip && thumb_[i].Down(); }

    static void Missed(Miss m, Arm hand, Output* out) {
        out->miss = m;
        out->missHand = hand;
    }

    // The pull is given back.
    void Give(const Config& c, float dt) { blend_ = c.back > 0 ? std::max(0.0f, blend_ - dt / c.back) : 0.0f; }

    void Drop(const Place& where) {
        stage_ = Stage::Idle;
        dropAt_ = where;
        dropShown_ = where.ok ? kDropShown : 0.0f;
        Say(Event::Dropped, Weapon());
    }

    // Both ends for this step, each remembered in the other's frame: one that is not read for a moment is where it was
    // from the other, which moves with the AC. False: neither is there.
    bool Ends(const Input& in, float dt) {
        const HandIn& h = in.hand[I(hand_)];
        const Place& w = in.well[I(Weapon())];
        const bool haveH = h.tracked && h.world.ok, haveW = w.ok;
        handLost_ = haveH ? 0.0f : handLost_ + dt;
        wellLost_ = haveW ? 0.0f : wellLost_ + dt;
        if (haveH) handAt_ = PoseOf(h.world);
        if (haveW) wellAt_ = PoseOf(w);
        if (haveH && haveW) {
            wellInHand_ = Into(handAt_, wellAt_);
            handInWell_ = Into(wellAt_, handAt_);
            both_ = true;
        } else if (haveH && both_) {
            wellAt_ = OutOf(handAt_, wellInHand_);
        } else if (haveW && both_) {
            handAt_ = OutOf(wellAt_, handInWell_);
        }
        haveHand_ = haveH || (haveW && both_);
        haveWell_ = haveW || (haveH && both_);
        return haveHand_ || haveWell_;
    }

    // From the hand bone to the mouth of the magazine in it, in the fist's frame: the palm is where that hand holds things. A
    // hand with a gun in it has the magazine beside the gun, on the side the eyes see.
    V3 Hold(const Config& c) const {
        const int i = I(hand_);
        const float inner = hand_ == Arm::Left ? -1.0f : 1.0f;  // x of a fist points to the left
        return palm_[i] + V3{full_[i] ? inner * c.holdSide : 0.0f, c.holdAhead, c.holdUp} * u_;
    }
    // The magazine as the hand holds it, cm in the well's frame.
    V3 InWell(const Config& c) const {
        const Pose3 p = Into(wellAt_, {handAt_.pos + vrik::Rot(handAt_.turn, Hold(c)), handAt_.turn});
        return p.pos * (1.0f / u_);
    }
    static float LineDistance(const Config& c, V3 p) {
        const float along = p.z - std::clamp(p.z, -c.span, 0.0f);
        return std::sqrt(p.x * p.x + p.y * p.y + along * along);
    }
    static float LineLength(const Config& c) { return std::max(c.span, kRunUp); }

    // The weapon can no longer take it: it is another, or it has rounds again (the game's own reload, a supply).
    bool Unwanted(const Input& in, float dt) {
        const Ammo& a = in.ammo[I(Weapon())];
        ammoLost_ = a.ok ? 0.0f : ammoLost_ + dt;
        return a.ok ? !ByHand(a.feed) || a.inMagazine > 0 : ammoLost_ > kAmmoHold;
    }

    // The hand's movement in the well's frame. `counts`: the magnet has it, so a slam is one now.
    void Measure(const Config& c, bool counts) {
        const bool seen = haveHand_ && haveWell_ && handLost_ == 0 && wellLost_ == 0;
        meter_.Step(seen, seen ? InWell(c) : V3{}, raw_);
        if (!counts) return;
        push_ = std::max(push_, meter_.Along());
        move_ = std::max(move_, meter_.Total());
        if (meter_.Slams(c.slam)) slam_ = std::max(slam_, meter_.Along());
    }

    Place InTheHand(const Config& c) const {
        return haveHand_ ? At(handAt_.pos + vrik::Rot(handAt_.turn, Hold(c)), handAt_.turn) : Place{};
    }

    void Carry(const Input& in, const Config& c, float dt, Output* out) {
        held_ += dt;
        Ends(in, dt);
        Measure(c, false);
        const Thumb& t = thumb_[I(hand_)];
        if (Unwanted(in, dt) || handLost_ > kHandHold) return Drop(InTheHand(c));
        // The gun itself is brought to a hip meanwhile: it takes that one, and this one is not needed.
        const int gun = I(Weapon());
        if (Reaches(c) && !own_ && c.quickPush && c.quick > 0 && asks_[gun] && Held(in, gun) && thumb_[gun].Age() <= kGripEarly) return Drop(InTheHand(c));
        if (haveHand_ && haveWell_ && handLost_ == 0 && wellLost_ == 0) {
            const V3 p = InWell(c);
            const float cm = LineDistance(c, p);
            out->wellCm = cm;
            const float off = vrik::AngleBetween(vrik::Rot(handAt_.turn, {0, 0, 1}), vrik::Rot(wellAt_.turn, {0, 0, 1})) / vrik::kRad;
            if (held_ >= kHoldTake && cm <= c.reach && off <= c.angle + 0.01f) {
                stage_ = Stage::Magnet;
                line_ = std::clamp(p.z, -LineLength(c), -kRunUp);
                handZ_ = p.z;
                seating_ = 0;
                Say(Event::MagnetOn, Weapon());
                return;
            }
        }
        if (!t.Down()) Drop(InTheHand(c));
    }

    void Pull(const Input& in, const Config& c, float dt) {
        Ends(in, dt);
        Measure(c, true);
        const Thumb& t = thumb_[I(hand_)];
        if (Unwanted(in, dt)) return Drop(Shown());
        const V3 p = InWell(c);
        const bool away = handLost_ == 0 && t.Touched() && LineDistance(c, p) > c.reach + c.leave;
        if (away || wellLost_ > kWellHold) {
            stage_ = Stage::InHand;
            held_ = 0;
            Say(Event::MagnetOff, Weapon());
            return;
        }
        handZ_ = p.z;
        // It goes along with a hand that comes on; a slam does not wait for the lock's time.
        line_ = std::min(std::max(line_, p.z), -kRunUp);
        float rate = c.lock > 0 ? 1.0f / c.lock : 1e6f;
        if (slam_ > 0) rate = std::max(rate, slam_ / std::max(-p.z, kRunUp));
        blend_ = std::min(1.0f, blend_ + dt * rate);
        if (blend_ < 1.0f) return;
        stage_ = Stage::Seating;
    }

    // How long a weapon just loaded may go without its rounds: all that the game's count has left may still run (a weapon whose
    // parts are being learned, `time game`), and half a second more.
    float Settles(int w) const { return last_[w].reloading ? std::max(kSettle, std::min(last_[w].left, 2 * kSettle) + 0.5f) : kSettle; }

    // PartWork's events, as weapon `w`'s. The one that shuts the last part loads it.
    auto PartSay(int w) {
        return [this, w](Event e, int part, bool byHand, bool perfect, int left) {
            Said s{e, static_cast<Arm>(w)};
            s.part = part;
            s.byHand = byHand;
            s.left = left;
            s.perfect = perfect;
            if (e == Event::PartShut && left == 0) {
                s.bonus = perfect ? work_[w].Bonus() : 0;
                settle_[w] = Settles(w);
            }
            Say(s);
        };
    }

    void Seat(const Input& in, const Config& c, float dt) {
        Ends(in, dt);
        seating_ += dt;
        if (Unwanted(in, dt)) return Drop(Shown());
        if (own_ && pushing_) {
            QuickReload& q = quick_[I(hand_)];
            const QuickReload::Now now = q.Run(Held(in, I(hand_)), c.quickWay, c.quick, dt);
            line_ = q.Line();
            if (now == QuickReload::Now::OnItsWay) return;
            if (now == QuickReload::Now::LetGo) {
                stage_ = Stage::Idle;
                return Say(Event::MagnetOff, Weapon());
            }
        } else if (own_) {
            const float t = c.quick > 0 ? std::min(1.0f, seating_ / c.quick) : 1.0f;
            line_ = -kQuickFrom * (1.0f - t * t);
            if (t < 1.0f) return;
        } else {
            if (wellLost_ > kWellHold) return Drop(Shown());
            Measure(c, true);
            const float z = InWell(c).z;
            const float push = handLost_ == 0 && dt > 0 ? std::clamp((z - handZ_) / dt, 0.0f, kPushMost) : 0.0f;
            handZ_ = z;
            const float nearness = 1.0f - std::clamp(-line_ / LineLength(c), 0.0f, 1.0f);
            // A hand still on its way may yet slam it in: the magnet leaves it that long.
            const bool yet = c.slam > 0 && slam_ <= 0 && seating_ <= c.slamWait && meter_.Total() > kStill;
            const float pull = yet ? 0.0f : c.pullIn * (1.0f + kNearer * nearness * nearness);
            line_ += std::max({pull, push, slam_}) * dt;
            if (line_ < 0 && seating_ < kSeatMost) return;
        }
        line_ = 0;
        stage_ = Stage::Idle;
        const int w = I(Weapon());
        oldOut_[w] = out_[w] = false;
        thrown_[w] = 0;
        settle_[w] = Settles(w);
        Said s{Event::Seated, Weapon()};
        s.perfect = !own_ && slam_ > 0;
        s.bonus = s.perfect ? BonusRounds(last_[w], c.bonus) : 0;
        if (!work_[w].Is(PartWork::Phase::Out)) return Say(s);  // no plan: that loads it
        // Its parts are still open. The bonus comes with the last of them.
        s.left = work_[w].Parts();
        work_[w].MagazineIn(s.perfect, s.bonus);
        s.bonus = 0;
        settle_[w] = 0;
        Say(s);
        if (own_) work_[w].ShutAll(c, PartSay(w));
    }

    // ---- The weapon's own parts ------------------------------------------------------------------------------------------

    // The gun itself at a hip, thumb and grip: whatever is still open on it goes shut, even while the other hand is not done.
    void QuickParts(const Input& in, int i, const Config& c) {
        const bool asked = Reaches(c) && c.quickPush ? asks_[i] && Held(in, i) && thumb_[i].Age() <= kGripEarly : pair_[i] > 0;
        if (!asked || c.quick <= 0 || !work_[i].Working()) return;
        if (unread_[i] > 0 || weapon_[i] != work_[i].Weapon() || rounds_[i] > 0) return;
        pair_[i] = 0;
        touched_[i] = false;
        thumb_[i].Use();
        work_[i].ShutAll(c, PartSay(i));
    }

    void PartsOf(const Input& in, int i, const Config& c, float dt, bool gap) {
        using Phase = PartWork::Phase;
        PartWork& w = work_[i];
        const Ammo& a = in.ammo[i];
        const bool may = c.parts && in.ejects[i];
        mayNot_[i] = may ? 0.0f : mayNot_[i] + dt;
        const bool other = a.ok && (a.weapon != w.Weapon() || !ByHand(a.feed));
        const HandIn& h = in.hand[1 - i];
        const bool seen = h.tracked && h.world.ok;
        Place palm = h.world;
        if (seen) palmAt_[i] = h.palm;
        if (seen) palm.pos = palm.pos + vrik::Rot(TurnOf(h.world), h.palm);
        partEnds_[i].Step(seen, palm, in.gun[i].ok, in.gun[i]);
        if (gap) w.LoseHand();
        switch (w.phase()) {
            case Phase::Done:
                // Kept shut until it has its rounds and the game's own animation would be over. Never loaded: from the start.
                if (other || unread_[i] > kAmmoHold || (settle_[i] <= 0 && w.Still() && (a.inMagazine <= 0 || sinceOut_[i] >= w.Seconds() + kAfterGame))) w.Forget();
                break;
            case Phase::Work:
                if (other) {
                    w.Forget();
                    break;
                }
                if (unread_[i] > kAmmoHold) {  // put away, or not read: it is shut when it is there again
                    w.LoseHand();
                    away_[i] = true;
                }
                if (!a.ok) return;
                if (a.inMagazine > 0) return w.Forget();  // the game loaded it itself, or a supply did
                if (away_[i] || !c.parts) {
                    away_[i] = false;
                    return w.ShutAll(c, PartSay(i));
                }
                break;
            case Phase::Out:
                if (other || !out_[i] || mayNot_[i] > kPartsMay || !c.parts) w.Forget();
                break;
            case Phase::Theirs: break;
        }
        if (w.Is(Phase::Theirs)) {
            away_[i] = false;
            if (!out_[i] || !a.ok || !may || !PartWork::Good(in.plan[i], a.weapon)) return;
            w.Begin(*in.plan[i], u_, c.partsZone, i == I(Arm::Left) ? -1.0f : 1.0f);
        }
        PartHandIn hand;
        const PairOf& p = partEnds_[i];
        hand.seen = p.haveA && p.haveB;
        if (hand.seen) hand.at = p.aInB.pos * (1.0f / u_);
        hand.grip = h.grip;
        w.Step(hand, sinceOut_[i], dt, c, PartSay(i));
    }

    // The AC's hand is drawn onto the part it works, eased as onto the well's line. One hand at a time.
    void DrawToPart(const Config& c, float dt) {
        V3 to[kArms];
        float want[kArms] = {};
        for (int i = 0; i < kArms; ++i) {
            const bool carries = stage_ != Stage::Idle && I(hand_) == 1 - i;
            want[i] = carries || away_[i] ? 0.0f : work_[i].Draw(&to[i]);
        }
        if (partPull_ <= 0) partOf_ = want[0] > want[1] ? 0 : 1;
        const float w = want[partOf_];
        if (w > 0) partTo_ = to[partOf_] * u_;
        const auto step = [dt](float s) { return s > 0 ? dt / s : 1.0f; };
        partPull_ = partPull_ < w ? std::min(w, partPull_ + step(c.lock)) : std::max(w, partPull_ - step(c.back));
    }

    // The magazine on the well's line, and the AC's hand that holds it there.
    Pose3 OnLine() const { return OutOf(wellAt_, {V3{0, 0, line_ * u_}, Quat{}}); }
    Pose3 HandAtLine(const Config& c) const {
        const Pose3 l = OnLine();
        const Quat turn = vrik::TurnToward(handAt_.turn, l.turn, c.turn * vrik::kRad);
        return {l.pos - vrik::Rot(turn, Hold(c)), turn};
    }
    Place Shown() const { return shown_; }
    static Place Between(const Place& a, const Place& b, float k) {
        return At(vrik::Lerp(a.pos, b.pos, k), vrik::Nlerp(TurnOf(a), TurnOf(b), k));
    }

    // Two places, each remembered in the other's frame: one that is not read for a moment is where it was from the other.
    struct PairOf {
        bool haveA = false, haveB = false, both = false;
        Pose3 a, b, aInB, bInA;
        void Step(bool seeA, const Place& pa, bool seeB, const Place& pb) {
            haveA = seeA;
            haveB = seeB;
            if (seeA) a = PoseOf(pa);
            if (seeB) b = PoseOf(pb);
            if (seeA && seeB) {
                aInB = Into(b, a);
                bInA = Into(a, b);
                both = true;
            } else if (seeA && both) {
                b = OutOf(a, bInA);
            } else if (seeB && both) {
                a = OutOf(b, aInB);
            }
        }
    };

    // The part's pull into the Flow, on top of what the well's still has of the same hand.
    void PartPull(const Config& c, Flow* f) const {
        const float k = c.arm ? SmoothStep(partPull_) : 0.0f;
        const PairOf& p = partEnds_[partOf_];
        const Arm hand = Other(static_cast<Arm>(partOf_));
        const bool well = f->pull > 0 && f->pullTo.ok;
        if (k <= 0 || !p.both || ((well || stage_ != Stage::Idle) && f->hand != hand)) return;
        const V3 to = p.b.pos + vrik::Rot(p.b.turn, partTo_) - vrik::Rot(p.a.turn, palmAt_[partOf_]);  // the bone, for the palm there
        const float was = well ? f->pull : 0.0f, all = 1.0f - (1.0f - was) * (1.0f - k);
        const V3 pos = well ? vrik::Lerp(f->pullTo.pos, to, k / all) : to;
        const Quat turn = well ? vrik::Nlerp(TurnOf(f->pullTo), p.a.turn, k / all) : p.a.turn;
        f->hand = hand;
        f->pullTo = At(pos, turn);
        f->pull = all;
    }

    // What the parts add to the answer.
    void FillParts(const Config& c, Output* out) const {
        Flow& f = out->flow;
        // Told while no magazine is on its way: the weapon whose part a hand is on, or is drawn to.
        int w = -1;
        for (int i = 0; i < kArms; ++i)
            if (work_[i].Working() && !away_[i] && (w < 0 || work_[i].Touched() || (!work_[w].Touched() && partPull_ > 0 && partOf_ == i))) w = i;
        if (stage_ == Stage::Idle && w >= 0 && !(f.pull > 0 && hand_ != Other(static_cast<Arm>(w)))) {
            f.stage = Stage::Parts;
            f.hand = Other(static_cast<Arm>(w));
            f.own = false;
            f.part = work_[w].At();
        }
        PartPull(c, &f);
        PartsWanted& p = out->parts;
        for (int i = 0; i < kArms; ++i) {
            const PartWork& k = work_[i];
            p.hold[i] = !k.Is(PartWork::Phase::Theirs);
            p.weapon[i] = p.hold[i] ? k.Weapon() : 0;
            p.magazineOut[i] = k.Is(PartWork::Phase::Out);
            for (int n = 0; n < kMostParts; ++n) p.open[i][n] = away_[i] ? 0.0f : k.Open(n);
            out->partTouched[i] = k.Touched();
            out->partCm[i] = k.HandCm();
            out->partGone[i] = k.Gone();
            out->partTap[i] = k.Taps(k.At());
            out->partPulls[i] = k.Pulls(k.At());
            out->partWaits[i] = k.Working() && !k.Touched() && !away_[i];
            out->partAt[i] = away_[i] ? -1 : k.At();
            out->partGrip[1 - i] |= k.WantsGrip();
            out->lastShut[i] = k.last();
        }
    }

    void Fill(const Input& in, const Config& c, Output* out) {
        Flow& f = out->flow;
        if (stage_ == Stage::Idle && blend_ > 0 && in.mode == Mode::Play) Ends(in, 0);
        f.stage = stage_;
        f.hand = hand_;
        f.own = own_;
        if (c.gripOnly && stage_ != Stage::Idle) out->partGrip[I(hand_)] = true;  // it holds the magazine, or the gun over one
        out->arrived = arrived_;
        out->paired = paired_;
        out->pushCm = push_;
        out->moveCm = move_;
        out->lineCm = -line_;
        if (in.mode != Mode::Play || !c.withhold)
            for (bool& w : f.withhold) w = false;
        const float k = SmoothStep(blend_);
        if (k > 0 && haveWell_ && haveHand_) {
            const Pose3 to = HandAtLine(c);
            f.pullTo = At(to.pos, to.turn);
            f.pull = c.arm ? k : 0.0f;
        }
        if (stage_ != Stage::Idle && haveHand_ && handLost_ <= (stage_ == Stage::InHand ? 0.0f : kHandHold)) {
            const V3 inHand = handAt_.pos + vrik::Rot(handAt_.turn, Hold(c));
            if (k > 0 && haveWell_) {
                const Pose3 l = OnLine();
                f.magazine = At(vrik::Lerp(inHand, l.pos, k), vrik::Nlerp(handAt_.turn, l.turn, k));
            } else {
                f.magazine = At(inHand, handAt_.turn);
            }
            // It comes from where it hung, not from nowhere.
            if (!own_ && fromRack_ < kFromRack && rackAt_.ok) f.magazine = Between(rackAt_, f.magazine, SmoothStep(fromRack_ / kFromRack));
        }
        if (own_ && stage_ != Stage::Idle) {
            f.magazine = Place{};
            if (haveWell_) f.magazine = At(OnLine().pos, OnLine().turn);
            const QuickReload& q = quick_[I(hand_)];
            if (pushing_) out->onGun = rackAt_.ok ? q.OnGun() : 1.0f;
            if (out->onGun < 1 && f.magazine.ok) f.magazine = Between(rackAt_, f.magazine, out->onGun);
        }
        out->quickPushed = quick_[I(hand_)].Pushed();
        out->quickIn = quick_[I(hand_)].PushedIn();
        // Its magazine in and a part still open, it counts no rounds yet, but wants no other one (Miss::PartOpen).
        for (int i = 0; i < kArms; ++i) out->wants[i] = out_[i] && !work_[i].Working() && !(stage_ != Stage::Idle && I(Weapon()) == i);
        shown_ = f.magazine;
        if (stage_ == Stage::Idle && dropShown_ > 0) f.magazine = dropAt_;
        FillParts(c, out);
        // One event a step, in the order they happened, so a reader that keeps up sees each.
        if (queued_ > 0) {
            event_ = queue_[0];
            for (int i = 1; i < queued_; ++i) queue_[i - 1] = queue_[i];
            --queued_;
            ++seq_;
            f.part = event_.part;
            out->eventTap = work_[I(event_.weapon)].Taps(event_.part);
            out->eventPulls = work_[I(event_.weapon)].Pulls(event_.part);
        }
        f.eventSeq = seq_;
        f.event = event_.event;
        f.eventWeapon = event_.weapon;
        f.thrown = event_.thrown;
        f.perfect = event_.perfect;
        f.bonus = event_.bonus;
        f.partsLeft = event_.left;
        f.byHand = event_.byHand;
    }

    Mode was_ = Mode::Away;
    Stage stage_ = Stage::Idle;
    Arm hand_ = Arm::Left;
    Thumb thumb_[kArms];
    Zone zone_[kArms];
    HipReach reach_[kArms];
    bool asks_[kArms] = {};          // that hand brings its gun to a magazine at a hip
    float u_ = 0.0819f;  // the game's metres for one of the player's centimetres
    float raw_ = 0;      // s, this step, as it was
    bool arrived_ = false, paired_ = false;
    bool own_ = false;   // the quick reload
    bool pushing_ = false;       // ... by the gun coming down onto the hip's magazine
    QuickReload quick_[kArms];
    int rackSide_ = 1;            // the hip the newest magazine came from
    Place rackAt_;                // ... its place there, now
    float fromRack_ = kFromRack;  // s since then
    V3 palm_[kArms];              // each hand's palm in its fist's frame, as last seen
    bool full_[kArms] = {};
    float pair_[kArms] = {};      // s a thumb and grip still wait to be served
    bool touched_[kArms] = {};    // the new touch was made, or got to, a hip
    float sinceHeld_[kArms] = {1e9f, 1e9f}, sinceTook_[kArms] = {1e9f, 1e9f};

    // The weapons, as last seen.
    bool seen_[kArms] = {}, trigger_[kArms] = {}, dry_[kArms] = {}, oldOut_[kArms] = {};
    uint32_t weapon_[kArms] = {};
    int rounds_[kArms] = {};
    float settle_[kArms] = {}, unread_[kArms] = {};
    Ammo last_[kArms];
    bool out_[kArms] = {}, part_[kArms] = {};  // ForGrips
    // The flick.
    RollMeter roll_[kArms];
    float sinceTrigger_[kArms] = {1e9f, 1e9f}, sinceFlick_[kArms] = {1e9f, 1e9f};
    float thrown_[kArms] = {};  // s the game still has to take a thrown magazine out
    // The weapons' own parts.
    PartWork work_[kArms];
    float sinceOut_[kArms] = {1e9f, 1e9f};  // s since this magazine flew out
    float mayNot_[kArms] = {};  // s the game's side has not been able to hold it
    bool away_[kArms] = {};     // a part was open as the weapon was put away
    PairOf partEnds_[kArms];    // a: the other arm's palm; b: this arm's gun
    V3 palmAt_[kArms];          // that palm from its hand bone, in the hand's frame
    int partOf_ = 1;            // whose part a hand is drawn to
    float partPull_ = 0;        // before the smooth step
    V3 partTo_;                 // the hand's place then, metres in the weapon's frame

    // The magazine on its way.
    float held_ = 0, handLost_ = 0, wellLost_ = 0, ammoLost_ = 0;
    float blend_ = 0;    // 0: the hand's; 1: on the line (before the smooth step)
    float line_ = 0;     // cm along the well's z: 0 is home
    float handZ_ = 0;    // the hand's magazine along it, a step ago
    float seating_ = 0;  // s
    SlamMeter meter_;
    float slam_ = 0;     // cm/s: it was slammed, this fast
    float push_ = 0, move_ = 0;
    bool haveHand_ = false, haveWell_ = false, both_ = false;
    Pose3 handAt_, wellAt_, wellInHand_, handInWell_;
    Place shown_, dropAt_;
    float dropShown_ = 0;

    Said queue_[kQueue], event_;
    int queued_ = 0;
    uint32_t seq_ = 0;
};

}  // namespace rv::reload::hands
