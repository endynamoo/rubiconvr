#pragma once
// The energy blade in the hand (docs/BLADE.md): one step per camera write, from the weapon, the trigger, the controller
// and the arm as posed to one Blade (BladeTypes.h). Pure (no Windows or game code): blade_flow_selftest.
//
// THE SWITCH (TriggerPull). Off: a pull lights it at once, when it goes down. On: a pull puts it out when it is let go,
// so a pull that turns into a hold (the game's own slash) leaves it lit. A pull counts only when all of it was seen:
// the trigger up for a moment, down, and up again, in play, with the controller tracked. A menu, a scene, a lost
// controller, a long gap or another weapon in between makes it nobody's, and the trigger must come up again first. So
// neither the release after a menu, nor a controller that falls asleep (its trigger then reads 0), nor a trigger that
// wobbles switches anything.
//
// THE LINE. Root and tip are in the game's world, from the weapon bone as posed this frame; `before` is the last step's.
// At 229 m/s and 45 frames that is 5 m of the AC's own travel, and the swept quad has all of it: what the blade went
// through is what it cut. Over a long gap or after a jump of the AC nothing was swept (dt 0).
//
// THE SWING. The tip's speed is taken in the player's own frame (the view's yaw base, from the AC's eyes), full length
// whether or not the blade is out yet: the AC's travel, its turns, the stick's and the blade's own growing are not in
// it. One stroke is from `swing_from` until the tip slows under `swing_end` or turns back; it counts once, after
// `swing_sweep` metres. A cut is seldom one stroke: before it the arm winds up, after it the arm comes back. In run66 that
// second stroke was counted 0.09 to 0.32 s after the first, and used up the sword's second swing; two cuts that were meant
// lay 0.66 s apart or more. So with `swing_rest` a stroke that starts sooner than that after the last one's end is part of
// the same swing: it cuts, and it may make that swing stronger (`top`), but it is not another.
// The sword's last swing (its only one, since run66) may have been the wind-up: with `last` every stroke after it is part of
// it, and it is not over before `swing_wait` has gone by without one. That gives nothing away: one swing takes no more than
// one full hit from an enemy, however many strokes it has (HitBook).
//
// THE STAB (`stab`; asked for by a viewer on 2026-12-24, and the owner: "I will add stabs"). A thrust hardly moves the tip across, so it is
// no swing by the rule above. It is taken on the hand: its speed along the blade, from the AC's eyes, so that neither the
// AC's way nor its turning is in it. One thrust is from `stab_from` until that speed is under `stab_end`; it counts after
// `stab_reach` metres that went ahead and not aside (`stab_stray`). Drawing back for it, and after it, goes the other way
// and is nothing. All that follows a swing follows it: it is counted in `swings`, paid, pushed at the enemy, and one motion is
// one of the two (`Blade::stab`; a thrust that turns into a cut is a cut). For those who go by a swing's speed it has one
// (`AsSwing`): a full stab is as good as a full swing. In 122 s of the owner's hands aiming and reloading (12-22) no
// motion comes near one, not at 0.8 m/s of the hand over 18 cm either; the word asks for 1.2.
//
// WHERE THE SPEEDS COME FROM. Genkō (endynamoo/tsushimavr, MIT, same owner, src/game/Swing.h, HeavySwing.h), whose owner
// felt them: a stroke starts at 3 m/s of the tip and ends under 1.2; cuts that landed met at 24 m/s in the middle and 40
// at the fastest tenth; a cut sweeps 0.85 m. The AC's arm is 8.19 times the player's, and its 9 m blade is 1.1 m to the
// player where that sword is 0.7: about ten times. So 30 and 14. The top is lower than ten times: the arms turn at most
// 900 degrees a second (rubiconvr_vrik.txt joint_speed), which is some 160 m/s at the tip, so a full swing is 120. The
// sweep is much shorter (3 m, not 8): overpowered on purpose.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>

#include "blade/BladeConfig.h"
#include "blade/BladeTypes.h"
#include "body/VrikMath.h"

namespace rv::blade {

using camwrite::V3;
using stereo::Quat;

inline constexpr double kSameStep = 0.0005;  // s: the same frame again (a torn look is solved twice)
inline constexpr double kGap = 0.5;          // s: anything may have happened in between
inline constexpr float kLongStep = 0.1f;     // s: past this nothing was swept, and it counts as this
inline constexpr float kUpFor = 0.05f;       // s: the trigger up this long is up
inline constexpr float kFlicker = 0.1f;      // s: a controller gone this short changes nothing for the pull
inline constexpr float kWeaponHold = 0.25f;  // s: the weapon may be unread
inline constexpr float kSettle = 0.3f;       // s after a jump of the tracking: the arm is still on its way there
inline constexpr float kMostTurn = 45.0f;    // rad/s: no wrist turns faster
inline constexpr float kMostTravel = 500.0f; // m/s: the AC boosts at 229, its hand and wrist add some 200
inline constexpr float kTravelSpare = 3.0f;  // m
inline constexpr float kMostStood = 0.1f;    // s: an arm that stood still for longer sweeps nothing as it catches up
inline constexpr float kArmScale = 8.19f;    // the AC's arm against the player's (the arms' log)
inline constexpr float kNearHand = 3.0f;     // m: the blade's root from the wrist, at most about this
inline constexpr float kSpeedTime = 0.015f;  // s: evens the tip's velocity
inline constexpr float kWayTime = 0.05f;     // s: the stroke's own direction follows the tip's
inline constexpr float kFallTime = 0.15f;    // s from a full swing to rest

inline P3 ToP3(V3 v) { return {v.x, v.y, v.z}; }
inline V3 ToV3(P3 p) { return {p.x, p.y, p.z}; }

// ---- The line -----------------------------------------------------------------------------------------------------

// The arm as posed this frame, and the AC it hangs on.
struct Posed {
    body::Qs weapon;         // the weapon bone, model space
    V3 barrel{1, 0, 0}, up{0, 1, 0};  // the barrel and its upper side in the weapon bone's own frame, unit
    V3 pos;                  // the AC's matrix: world = pos + turn * model
    Quat turn;
    Quat lean;               // the AC's rotation less its yaw, undone (body/VrikFrame.h SolveInput::lean)
    float yawRad = 0;        // the view's base in the model's space
    bool flipX = false;
    V3 muzzle, viewMuzzle;   // one place in both: model space, and the view's from the eyes
};

struct Line {
    V3 root, along;   // world; `along` unit
    V3 viewTip;       // the full blade's tip in the view's frame, from the eyes
    V3 viewHand;      // ... and the hand that holds it
};

inline Line LineOf(const Posed& a, const Config& c) {
    using namespace vrik;
    const V3 ahead = Rot(a.weapon.q, a.barrel), up = Rot(a.weapon.q, a.up), right = Cross(up, ahead);  // aim::MuzzleAt's rule
    auto of = [&](const float v[3]) { return ahead * v[0] + up * v[1] + right * v[2]; };
    const V3 root = a.weapon.t + of(c.root), along = UnitOr(of(c.axis), ahead);
    Line l;
    l.root = a.pos + Rot(a.turn, root);
    l.along = Rot(a.turn, along);
    MapSettings map;
    map.yawRad = a.yawRad;
    map.flipX = a.flipX;
    l.viewTip = a.viewMuzzle + ModelToBase(Rot(QConj(a.lean), root + along * c.tuning.length - a.muzzle), map);
    l.viewHand = a.viewMuzzle + ModelToBase(Rot(QConj(a.lean), a.weapon.t - a.muzzle), map);
    return l;
}

// The full blade's tip as the player's hand has it now, in the view's frame: by the newest solve (the elbow, the hand bone,
// the barrel, one place in both frames), whether or not that pose went into the game. In run66 up to 58 of 110 frames a
// second kept the arm's last answer; a swing measured on the posed bones broke off there, and the arm that caught up looked
// like another. A swing is the player's: it is measured on this in every frame, so there is nothing to catch up with. The
// blade's `root` is left out (half a metre that turns with it). False: nothing to measure on.
struct Solved {
    V3 elbow, hand, barrel;  // model space; `barrel` unit
    V3 muzzle, viewMuzzle;
};
inline bool HandTip(const Solved& s, bool forearm, Quat lean, float yawRad, bool flipX, const Config& c, V3* viewTip,
                    V3* viewHand) {
    using namespace vrik;
    const V3 way = forearm ? s.hand - s.elbow : s.barrel;
    if (!Finite(way) || !Finite(s.hand) || !Finite(s.muzzle) || !Finite(s.viewMuzzle) || !(Len(way) > 0.2f)) return false;
    MapSettings map;
    map.yawRad = yawRad;
    map.flipX = flipX;
    const V3 tip = s.hand + way * (c.tuning.length / Len(way));
    *viewTip = s.viewMuzzle + ModelToBase(Rot(QConj(lean), tip - s.muzzle), map);
    *viewHand = s.viewMuzzle + ModelToBase(Rot(QConj(lean), s.hand - s.muzzle), map);
    return true;
}

// `mount forearm`: the game's own sword runs on from the forearm (the run65 recording), beside the fist. A frame at the
// wrist, ahead along the forearm, its upper side the weapon's own turned onto it. False: no arm to speak of, *a stays.
inline bool ForearmMount(const body::Qs& fore, const body::Qs& hand, Posed* a) {
    using namespace vrik;
    const V3 way = hand.t - fore.t, up = Rot(a->weapon.q, a->up);
    if (!Finite(way) || !(Len(way) > 0.2f)) return false;
    const V3 ahead = way * (1.0f / Len(way)), over = up - ahead * Dot(up, ahead);
    if (!(Len(over) > 0.05f)) return false;  // the weapon's upper side along the forearm: no side is up
    a->weapon.t = hand.t;
    a->barrel = Rot(QConj(a->weapon.q), ahead);
    a->up = Rot(QConj(a->weapon.q), over * (1.0f / Len(over)));
    return true;
}

// ---- The trigger --------------------------------------------------------------------------------------------------

class TriggerPull {
public:
    enum class State : uint8_t { Locked, Up, Down, Slash };
    enum class Did : uint8_t { Nothing, Pulled, LetGo, Held };  // LetGo: a short pull is over

    // `seen`: the trigger was read and the controller is tracked, now.
    Did Step(float value, bool seen, float dt, const Config& c) {
        if (!seen) {
            unseen_ += dt;
            up_ = 0;  // a controller that falls asleep reads 0: that is no release
            if (unseen_ > kFlicker) Lock();
            return Did::Nothing;
        }
        unseen_ = 0;
        const bool up = !(value >= c.release);
        up_ = up ? up_ + dt : 0;
        const bool let = up_ >= kUpFor;
        switch (state) {
            case State::Locked:
                if (let) state = State::Up;
                return Did::Nothing;
            case State::Up:
                if (!(value >= c.press)) return Did::Nothing;
                state = State::Down;
                down_ = 0;
                return Did::Pulled;
            case State::Down:
                if (let) {
                    state = State::Up;
                    return Did::LetGo;
                }
                if (!up) down_ += dt;
                if (c.slashHold < 0 || up || down_ < c.slashHold) return Did::Nothing;
                state = State::Slash;
                return Did::Held;
            case State::Slash:
                if (up) Lock();
                return Did::Nothing;
        }
        return Did::Nothing;
    }
    // Whatever goes on with it is nobody's: it must come up first.
    void Lock() {
        state = State::Locked;
        up_ = down_ = 0;
    }
    State state = State::Locked;

private:
    float up_ = 0, down_ = 0, unseen_ = 0;
};

// ---- The tracking ---------------------------------------------------------------------------------------------------

// The controller's own pose in the room: a move no arm can make is the tracking finding it again, and the swing waits
// until the AC's arm has caught up. Its time is the pose's own, so the game's uneven frames are not in the speed.
class HandSense {
public:
    void Reset() {
        const uint32_t n = jumps;
        *this = HandSense{};
        jumps = n;
    }
    // Seconds between this pose and the one before; 0: no new one.
    float Step(int64_t poseNs, V3 at, Quat turn, bool recentred, float dt, const Config& c) {
        settle_ = std::max(0.0f, settle_ - dt);
        if (recentred) settle_ = kSettle;
        if (poseNs == lastNs_ && have_) return 0;
        const float s = have_ ? static_cast<float>(static_cast<double>(poseNs - lastNs_) * 1e-9) : 0.0f;
        if (have_ && !(s > 0)) settle_ = kSettle;  // time went back: another session's
        if (have_ && s > 0 && (Len(at - at_) > c.handMost * s || vrik::QAngle(turn_, turn) > kMostTurn * s)) {
            settle_ = kSettle;
            ++jumps;
        }
        have_ = true;
        lastNs_ = poseNs;
        at_ = at;
        turn_ = turn;
        return s > 0 ? s : 0;
    }
    void Settle() {
        settle_ = kSettle;
        ++jumps;
    }
    bool Settled() const { return !(settle_ > 0); }
    uint32_t jumps = 0;

private:
    bool have_ = false;
    int64_t lastNs_ = 0;
    V3 at_;
    Quat turn_;
    float settle_ = 0;
};

// ---- The swing ---------------------------------------------------------------------------------------------------------

class Swing {
public:
    void Reset() {
        const uint32_t n = count;
        const float t = top;
        const bool s = stab;
        *this = Swing{};
        count = n;
        top = t;
        stab = s;
    }
    // The hand was lost for a moment, or jumped: nothing of its motion counts. But the sword's last swing stays open for its cut.
    void Lose(float dt, const Config& c, bool last) {
        if (!last) return Reset();
        const float rest = Told() ? Rest(c, last) : rest_, since = since_;
        Reset();
        rest_ = std::max(0.0f, rest - dt);
        since_ = since + dt;
    }
    // `tip` and `hand` in the player's frame. `poseDt`: seconds since the pose it was solved from last changed (0: the same one, so
    // the tip did not move and says nothing about its speed). True: a stroke counted now.
    // `most`: m/s, no arm moves the tip faster; `wild` says that it did, and nothing is kept.
    bool Step(V3 tip, V3 hand, float poseDt, float dt, float most, const Config& c, bool last = false) {
        bool counted = false;
        wild = false;
        since_ += dt;
        rest_ = std::max(0.0f, rest_ - dt);
        if (have_ && poseDt > 0) {
            const V3 v = (tip - last_) * (1.0f / poseDt);
            if (!(Len(v) <= most)) {
                Lose(0, c, last);
                wild = true;
                return false;
            }
            v_ = moving_ ? vrik::Lerp(v_, v, 1.0f - std::exp(-poseDt / kSpeedTime)) : v;
            moving_ = true;
            speed = Len(v_);
            if (in_ && (speed <= c.swingEnd || Dot(v_, way_) < 0)) {
                in_ = false;
                if (told_) rest_ = Rest(c, last);
            }
            if (!in_ && speed >= c.swingFrom) {
                in_ = true;
                told_ = false;
                same_ = Same(c, last) || (thrust_.in && thrust_.told);
                fastest_ = 0;
                from_ = last_;
                way_ = v_;
                swept_ = 0;
            }
            if (in_) {
                way_ = vrik::Lerp(way_, v_, 1.0f - std::exp(-poseDt / kWayTime));
                swept_ = std::max(swept_, Len(tip - from_));
                fastest_ = std::max(fastest_, speed);
                if (!told_ && swept_ >= c.swingSweep) {
                    told_ = true;
                    if (!same_) {
                        counted = true;
                        Count();
                    }
                    if (!(thrust_.in && thrust_.told)) stab = false;
                }
                // A hard thrust moves the tip as fast as a cut, but ahead. Once it goes across as fast as a cut it is one.
                const V3 blade = vrik::UnitOr(tip - hand, {0, 0, 0});
                if (told_ && Len(v_ - blade * Dot(v_, blade)) >= c.swingFrom) stab = false;
                if (told_) top = std::max(top, fastest_);
            }
            if (c.stab) counted |= Thrust(tip, hand, poseDt, c, last);
            else thrust_ = {};
        }
        if (!have_ || poseDt > 0) {
            last_ = tip;
            lastHand_ = hand;
        }
        have_ = true;
        const float want = in_ ? std::clamp((speed - c.swingEnd) / (c.swingFull - c.swingEnd), 0.0f, 1.0f) : 0.0f;
        cut_ = std::max(want, cut_ - dt / kFallTime);
        const float drive = thrust_.in ? std::clamp((thrust_.speed - c.stabEnd) / (c.stabFull - c.stabEnd), 0.0f, 1.0f) : 0.0f;
        thrust_.level = std::max(drive, thrust_.level - dt / kFallTime);
        level = std::max(cut_, thrust_.level);
        return counted;
    }
    float speed = 0, level = 0;
    // The same, only of strokes that have been counted.
    float Counted() const { return std::max(told_ ? cut_ : 0.0f, thrust_.told ? thrust_.level : 0.0f); }
    // `speed`, or in a stab the swing's speed it is worth.
    float Worth(const Config& c) const { return thrust_.in && thrust_.told ? std::max(speed, AsSwing(thrust_.speed, c)) : speed; }
    // The last swing is not over: its stroke, or what may still belong to it.
    bool Open() const { return (in_ && (told_ || same_)) || (thrust_.in && (thrust_.told || thrust_.same)) || rest_ > 0; }
    float top = 0;  // m/s: the fastest of the swing counted last
    uint32_t count = 0;
    bool stab = false;  // the one counted last is a stab, so far
    bool wild = false;

    static float AsSwing(float along, const Config& c) {
        const float share = std::clamp((along - c.stabFrom) / (c.stabFull - c.stabFrom), 0.0f, 1.2f);
        return c.swingFrom + share * (c.swingFull - c.swingFrom);
    }

private:
    static float Rest(const Config& c, bool last) { return last ? std::max(c.swingRest, c.swingWait) : c.swingRest; }
    // A stroke that starts now is part of the swing before it.
    bool Same(const Config& c, bool last) const { return last || (rest_ > 0 && since_ < c.swingMost); }
    bool Told() const { return (in_ && told_) || (thrust_.in && thrust_.told); }
    void Count() {
        ++count;
        since_ = 0;
        top = 0;
    }
    // The hand along the blade. True: a stab counted now.
    bool Thrust(V3 tip, V3 hand, float poseDt, const Config& c, bool last) {
        Drive& d = thrust_;
        const V3 way = vrik::UnitOr(tip - hand, {0, 0, 0}), v = (hand - lastHand_) * (1.0f / poseDt);
        d.v = d.moving ? vrik::Lerp(d.v, v, 1.0f - std::exp(-poseDt / kSpeedTime)) : v;
        d.moving = true;
        d.speed = Dot(d.v, way);
        const float aside = Len(d.v - way * d.speed);
        if (d.in && d.speed <= c.stabEnd) {
            d.in = false;
            if (d.told) rest_ = Rest(c, last);
        }
        if (!d.in && d.speed >= c.stabFrom && aside <= c.stabStray * d.speed) {
            d.in = true;
            d.told = false;
            d.same = Same(c, last) || (in_ && told_);
            d.gone = d.aside = d.top = 0;
        }
        if (!d.in) return false;
        d.gone += d.speed * poseDt;
        d.aside += aside * poseDt;
        d.top = std::max(d.top, d.speed);
        bool counted = false;
        // While a cut goes on it is a cut.
        if (!d.told && !(in_ && told_) && d.gone >= c.stabReach && d.aside <= c.stabStray * d.gone) {
            d.told = true;
            counted = !d.same;
            if (counted) Count();
            stab = true;
        }
        if (d.told) top = std::max(top, AsSwing(d.top, c));
        return counted;
    }
    struct Drive {
        bool in = false, told = false, same = false, moving = false;
        V3 v;
        float speed = 0, gone = 0, aside = 0, top = 0, level = 0;
    };
    bool have_ = false, moving_ = false, in_ = false, told_ = false, same_ = false;
    V3 last_, lastHand_, v_, way_, from_;
    Drive thrust_;
    float cut_ = 0;                  // `level` of the cuts alone
    float swept_ = 0, fastest_ = 0;
    float since_ = 1e9f, rest_ = 0;  // s since the last was counted; s in which a stroke is still part of it
};

// ---- One step -----------------------------------------------------------------------------------------------------------

enum class Mode : uint8_t {
    Away,    // no AC of ours in play: the blade is out, at once
    Paused,  // the game stands still, or another program has the controls: it stays as it is, the trigger is the game's
    Play,
};

enum class Event : uint8_t {
    None,
    Lit,      // it comes out
    WentOut,  // Blade::why
    NoPower,  // a pull, and the energy does not carry it
    Swung,    // Blade::swings went up
    Hit,      // Blade::hits went up
};
inline const char* EventText(Event e) {
    switch (e) {
        case Event::Lit: return "lit";
        case Event::WentOut: return "out";
        case Event::NoPower: return "no energy to light it";
        case Event::Swung: return "swung";
        case Event::Hit: return "hit";
        default: return "nothing";
    }
}
inline const char* OffText(Off o) {
    switch (o) {
        case Off::Toggle: return "switched off";
        case Off::NoEnergy: return "no energy left";
        case Off::Stowed: return "its weapon is in the holster";
        case Off::NotInPlay: return "not in play, or its controller is gone";
        case Off::NoBlade: return "the arm holds no blade";
        case Off::Used: return "used up";
        default: return "never lit";
    }
}

struct Input {
    Mode mode = Mode::Away;
    double now = 0;           // seconds
    uint64_t frame = 0;       // the present count at the camera write
    int arm = 0;
    bool pulled = false;      // `arm` is another than before, by the pull of its trigger (PickArm)
    // The weapon.
    bool weaponRead = false;  // this look; else the last one stands for kWeaponHold
    bool blade = false;       // it can be one (IsBlade)
    bool inHand = true;       // carry::Ready
    bool end = false;         // the sword is used up (blade/Sword.h): out, by its own reason
    bool last = false;        // its last swing has been counted: whatever comes now is part of that one
    // The trigger and the controller.
    bool controls = false;    // the triggers are ours and fresh
    float trigger = 0;        // 0..1, as the player pulls it
    bool tracked = false;
    int64_t poseNs = 0;       // the pose's own time
    V3 hand;                  // the player's metres, in the room
    Quat handTurn;
    bool recentred = false;   // the head's reference is another since the last step
    // The arm.
    bool placed = false;      // `line` is this frame's
    bool fresh = true;        // ... and so is the arm in it; else the arm stands as it last was, on an AC that goes on
    bool tip = true;          // `line.viewTip` is the player's hand of this frame (HandTip)
    bool own = false;         // the arm is all the player's (no fade): its motion is the player's
    Line line;
};

struct Output {
    Blade blade;
    bool withhold = false;    // the trigger is not the game's
    bool swinging = false;    // the last counted swing is not over (Swing::Open)
    Event event[4] = {};
    int events = 0;
};

class BladeFlow {
public:
    void Reset() { *this = BladeFlow{}; }

    // `energy(dt, on, &share)`: at most once a step, only in play. True: the energy carries it. A blade that is to be lit
    // is asked for with on = true first: false, and it does not light.
    template <class Energy>
    Output Step(const Input& in, const Config& c, Energy&& energy) {
        const double gone = have_ ? in.now - last_ : 0.0;
        if (have_ && gone < kSameStep && gone > -kGap && in.mode == mode_) {
            Output same = out_;
            same.events = 0;
            return same;
        }
        const bool gap = have_ && (gone > kGap || gone < 0);
        const float dt = std::clamp(static_cast<float>(gone), 0.0f, kLongStep);
        have_ = true;
        last_ = in.now;
        mode_ = in.mode;
        out_ = Output{};
        if (gap || in.arm != b_.arm) Break();
        if (in.arm != b_.arm) {
            Put(Off::NoBlade, true);
            there_ = false;
            b_.arm = static_cast<uint8_t>(in.arm);
            if (in.pulled) pull_.state = TriggerPull::State::Up;  // it was up until this very pull
        }
        b_.dt = 0;
        b_.rootBefore = b_.root;
        b_.tipBefore = b_.tip;
        if (in.mode != Mode::Play) {
            Break();
            if (in.mode == Mode::Away) {
                Put(Off::NotInPlay, true);
                there_ = false;
                b_.energyShare = -1;
            } else if (in.controls && in.tracked) {
                seenAt_ = in.now;
            } else if (in.now - seenAt_ > c.lost) {
                Put(Off::NotInPlay, true);  // the headset is off, or another program has the controls: the game may run on
            }
            return Done(in, c, dt, false);
        }

        // Its weapon, and where that is.
        if (in.weaponRead) {
            there_ = in.blade;
            weaponAt_ = in.now;
        } else if (!(in.now - weaponAt_ <= kWeaponHold)) {
            there_ = false;
        }
        const bool seen = in.controls && in.tracked;
        if (seen) {
            seenAt_ = in.now;
            haveSeen_ = true;
        }
        if (!there_) Put(Off::NoBlade, true);
        else if (!in.inHand) Put(Off::Stowed, false);
        else if (!haveSeen_ || in.now - seenAt_ > c.lost) Put(Off::NotInPlay, false);
        if (in.end) Put(Off::Used, false);
        const bool mine = there_ && in.inHand;

        // The switch.
        bool light = false;
        if (mine) {
            switch (pull_.Step(in.trigger, seen, dt, c)) {
                case TriggerPull::Did::Pulled:
                    light = litByPull_ = !b_.on;
                    break;
                case TriggerPull::Did::LetGo:
                    if (!litByPull_ && !c.always) Put(Off::Toggle, false);
                    break;
                default: break;
            }
            if (c.always && haveSeen_ && in.now - seenAt_ <= c.lost && !b_.on) light = true;
        } else {
            pull_.Lock();
        }

        // What it costs.
        float share = -1;
        const bool carried = energy(dt, b_.on || light, &share);
        b_.energyShare = std::isfinite(share) ? share : -1;
        if (light && carried) {
            b_.on = true;
            b_.why = Off::None;
            Tell(Event::Lit);
        } else if (light) {
            b_.why = Off::NoEnergy;
            Tell(Event::NoPower);
        } else if (b_.on && !carried) {
            Put(Off::NoEnergy, false);
        }
        return Done(in, c, dt, mine);
    }

    const TriggerPull& Pull() const { return pull_; }
    uint32_t Jumps() const { return hand_.jumps; }

private:
    void Tell(Event e) {
        if (out_.events < static_cast<int>(std::size(out_.event))) out_.event[out_.events++] = e;
    }
    // Out. `now`: without going in first (nothing is there to go into).
    void Put(Off why, bool now) {
        if (now) b_.lit = 0;
        if (!b_.on) return;
        b_.on = false;
        b_.why = why;
        Tell(Event::WentOut);
    }
    // Nothing goes on from before: no pull, no stroke, nothing swept.
    void Break() {
        pull_.Lock();
        swing_.Reset();
        hand_.Reset();
        haveLine_ = false;
    }

    Output Done(const Input& in, const Config& c, float dt, bool mine) {
        const float litBefore = b_.lit;
        if (in.mode == Mode::Play) {
            const float t = b_.on ? c.outTime : c.inTime, by = t > 1e-3f ? dt / t : 1.0f;
            b_.lit = std::clamp(b_.lit + (b_.on ? by : -by), 0.0f, 1.0f);
        }
        b_.there = there_;

        // The line, and what it swept.
        if (in.placed && in.mode == Mode::Play && there_ && vrik::Finite(in.line.root) && vrik::Finite(in.line.along)) {
            const V3 root = in.line.root, tip = root + in.line.along * (c.tuning.length * b_.lit);
            const float since = static_cast<float>(in.now - lineAt_);
            // An arm that stood still for some frames comes after its hand at once: that way is swept too.
            const float stood = std::min(static_cast<float>(in.now - armAt_), kMostStood);
            const float most = kMostTravel * std::max(since, stood) + kTravelSpare;
            const bool swept = haveLine_ && since <= kLongStep && litBefore > 0 && Len(root - ToV3(b_.root)) <= most &&
                               Len(tip - ToV3(b_.tip)) <= most + c.tuning.length * std::fabs(b_.lit - litBefore);
            b_.root = ToP3(root);
            b_.tip = ToP3(tip);
            if (swept) {
                b_.dt = since;
            } else {
                b_.rootBefore = b_.root;
                b_.tipBefore = b_.tip;
            }
            haveLine_ = true;
            b_.at = lineAt_ = in.now;
            if (in.fresh) armAt_ = in.now;
            b_.frame = in.frame;
        }
        // Without a line this once the blade stays the last frame's, and says so. One that is not to be seen is this one's.
        if (!b_.there || !(b_.lit > 0)) b_.frame = in.frame;

        // The swing: only of a blade that is lit, by an arm that is the player's.
        const float poseDt = in.tracked && in.mode == Mode::Play ? hand_.Step(in.poseNs, in.hand, in.handTurn, in.recentred, dt, c) : 0.0f;
        if (!b_.on || !in.tracked || !in.placed || !in.tip || !in.own || !hand_.Settled() || !vrik::Finite(in.line.viewTip) ||
            !vrik::Finite(in.line.viewHand)) {
            // One frame without a line, or a controller that flickers, does not end a stroke.
            unswung_ += dt;
            if (!b_.on) swing_.Reset();
            else if (!hand_.Settled() || (in.placed && !in.own) || unswung_ > kFlicker) swing_.Lose(dt, c, in.last);
        } else {
            // Frames in between had no line: the pose has moved for all of them.
            const float since = poseDt > 0 ? poseDt + owed_ : 0.0f;
            owed_ = 0;
            unswung_ = 0;
            const float most = kMostTurn * (c.tuning.length + kNearHand) + c.handMost * kArmScale;
            if (swing_.Step(in.line.viewTip, in.line.viewHand, since, dt, most, c, in.last)) {
                b_.swungAt = in.now;
                Tell(Event::Swung);
            }
            if (swing_.wild) hand_.Settle();
        }
        if (unswung_ > 0) owed_ += poseDt;
        // For the force of a touch: an arm that was lost for a while comes back to its hand in one go, and that is no blow.
        if (in.mode == Mode::Play && in.tracked && in.own) {
            if (!(in.now - ownAt_ <= kFlicker)) backAt_ = in.now;
            ownAt_ = in.now;
        }
        b_.steady = in.mode == Mode::Play && hand_.Settled() && in.now - ownAt_ <= kFlicker && in.now - backAt_ >= kSettle;
        b_.tipSpeed = swing_.Worth(c);
        // The sword is paid by the counted swing: one that is not (yet) counted neither cuts nor sounds.
        b_.swing = c.sword.on ? swing_.Counted() : swing_.level;
        b_.swings = swing_.count;
        b_.stab = swing_.stab;
        if (b_.on) b_.swingTop = swing_.top;  // the last one's stays when the blade goes in
        out_.swinging = b_.on && swing_.Open();

        out_.blade = b_;
        out_.withhold = mine && pull_.state != TriggerPull::State::Slash;
        return out_;
    }

    Blade b_;
    Output out_;
    Mode mode_ = Mode::Away;
    bool have_ = false, there_ = false, haveSeen_ = false, haveLine_ = false, litByPull_ = false;
    double last_ = 0, weaponAt_ = -1e9, seenAt_ = 0, lineAt_ = 0, armAt_ = 0;
    double ownAt_ = -1e9, backAt_ = -1e9;  // the arm was last the player's; ... again, after a while without
    float unswung_ = 0, owed_ = 0;
    TriggerPull pull_;
    HandSense hand_;
    Swing swing_;
};

}  // namespace rv::blade
