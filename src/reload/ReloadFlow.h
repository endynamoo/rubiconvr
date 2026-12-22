#pragma once
// Manual reloads, the hands (docs/RELOAD.md "The hands"): from both controllers and both weapons to one Flow
// (ReloadTypes.h). A thumb on the thumbrest at a hip takes a magazine, whatever that hand holds; near the OTHER arm's
// magazine well it is drawn onto the well's line and goes in by itself. Pure: reload_flow_selftest.
//
//   Idle -> InHand            Grabbed      a take at a hip (Take, below)
//   Idle                      NothingLeft  the same with nothing in reserve
//   InHand -> Idle            Dropped      the thumb lifted away from the well; the game's ammunition was never touched
//   InHand -> Magnet          MagnetOn     the magazine within `reach` of the well's line
//   Magnet -> InHand          MagnetOff    carried off again, the thumb still down
//   Magnet -> Seating         OldOut       on the line: from here it goes in whatever the hand does. The old magazine
//                                          goes out only now, so a magazine that is carried off never leaves a gun open
//   Seating -> Idle           Seated
//   any                       OldOut       a weapon ran empty: the game throws its magazine out by itself
//   any                       DryFire      the trigger pulled on an empty weapon
//
// THE RESTING THUMB. In play a thumb lies on the rest most of the time, so a touch says little. A magazine is taken by
//   1. a NEW touch (the thumb was off for `lift`) inside a hip's zone, or made up to `early` before the hand got there;
//   2. a hand that ARRIVES in the zone with its thumb down, only when the weapon it would feed has `arrive` of its
//      magazine or less, and once per arrival.
// A hand that hangs at the hip with the thumb down never takes one, nor does a hand in front of the body.
//
// WHERE THE NUMBERS COME FROM. Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same owner, branch test/next,
// src/game), whose owner felt them in the headset. All are the PLAYER's centimetres and seconds; the AC's arm is some
// 8.19 times as long (vrik's log), so `scale` turns them into the game's metres.
//   zone 26         BowGrips.h: the hip quiver takes within 30 (25 was too small)
//   front 10        BowGrips.h kQuiverFront 4, wider: a hip here has no quiver to look at
//   keep 6, leave 8 BladeWipe.h: takes at 9, lets go at 14
//   early 1.0       BowGrips.h reachingQuiver_: hands close 17 cm short of the quiver, 0.2 s early
//   grace 0.25      ThumbRest.h kThumbGraceMs: a steady rest read as off for 150 ms (so `lift` 0.17 too)
//   reach 20        BowNock.h kString 25 (14 was "needs a bigger radius"), smaller: a well is a point, not a string
//   lock 0.16       NativeDraw.h kTurn, DrawSheathe.h turnTime (ArrowNock.h's snap is 0.04 of a second, a small arrow's)
//   pull_in 30      DrawSheathe.h: the tanto's magnet
//   run-up 6        DrawSheathe.h: the scabbard's mouth takes within 6
//   back 0.2        ArrowNock.h kUnlockTime: the hand is the player's again
//   kHoldTake 0.15  NativeDraw.h: held this long before anything else may take it
// Guesses, to be tuned: span, arrive, arrive_time, hold, the pull's growth towards the well (kNearer).

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "body/VrikMath.h"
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
inline constexpr float kHandHold = 2.0f;     // s the hand may be untracked with a magazine in it
inline constexpr float kAmmoHold = 0.5f;     // s the ammunition may be unread
inline constexpr float kArriveLate = 0.3f;   // s: an arrival that could not be served by then is a hand that hangs there
inline constexpr float kSettle = 1.0f;       // s after Seated for the game's count to rise before the next is taken
inline constexpr float kDropShown = 0.25f;   // s Flow::magazine stays where it was let go
inline constexpr float kLongStep = 0.1f;     // s: a longer step counts as this
inline constexpr float kBreak = 0.5f;        // s: a gap in which anything may have happened: a thumb that is down now is resting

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
    bool rest = false;     // the thumbrest is touched
    bool trigger = false;  // pulled
    V3 body;               // the player's hand from the neck: x right, y up, z ahead of the body, cm (BodyFrame)
    Place world;           // the AC's hand where the player has it, before any pull: z up out of the fist (the thumb's
                           // side), y the way the fingers point
};

struct Input {
    Mode mode = Mode::Away;
    float dt = 0;
    float scale = 8.19f;  // the game's metres for one of the player's
    HandIn hand[kArms];
    Ammo ammo[kArms];
    Place well[kArms];    // each arm's own weapon's
};

// Why a new touch took nothing, for the log.
enum class Miss : uint8_t { None, NotAtHip, NotRead, NoMagazine, Full, JustSeated };
inline const char* MissText(Miss m) {
    switch (m) {
        case Miss::NotAtHip: return "not at a hip";
        case Miss::NotRead: return "the other arm's weapon is not read";
        case Miss::NoMagazine: return "the other arm's weapon takes no magazine";
        case Miss::Full: return "the other arm's magazine is full";
        case Miss::JustSeated: return "one just went in";
        default: return "";
    }
}

struct Output {
    Flow flow;
    Miss miss = Miss::None;     // this step's
    Arm missHand = Arm::Left;
    bool arrived = false;       // the newest magazine was taken by a hand that arrived, not by a new touch
    bool hint[kArms] = {};      // this step: the hand came to a hip and its other arm's weapon wants a magazine
    float hipCm[kArms] = {-1, -1};  // to the nearer hip; -1: not tracked
    float wellCm = -1;          // the magazine in the hand to the well's line; -1: no magazine, or no well
    float lineCm = 0;           // on the line: how far before the well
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
            if (off_ >= c.lift) {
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
            if (off_ >= c.grace) down_ = fresh_ = false;
        }
        touched_ = touched;
    }
    bool Down() const { return down_; }  // through the sensor's gaps
    bool Touched() const { return touched_; }
    // A new touch nobody used yet, long enough to be meant.
    bool Fresh(const Config& c) const { return fresh_ && touched_ && age_ >= c.touch; }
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

// ---- The flow --------------------------------------------------------------------------------------------------------

inline bool ByHand(Feed f) { return f == Feed::Magazine || f == Feed::Single; }
inline float Share(const Ammo& a) {
    return a.magazineSize > 0 ? static_cast<float>(a.inMagazine) / a.magazineSize : (a.inMagazine > 0 ? 1.0f : 0.0f);
}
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
        }
        if (in.mode == Mode::Paused) {
            Fill(in, c, &out);
            return out;
        }
        u_ = (in.scale > 0.01f && std::isfinite(in.scale) ? in.scale : 1.0f) / 100.0f;
        for (int i = 0; i < kArms; ++i) {
            const HandIn& h = in.hand[i];
            const float cm = h.tracked ? HipDistance(c, h.body) : -1.0f;
            out.hipCm[i] = cm;
            thumb_[i].Step(h.rest, c, dt);
            zone_[i].Step(h.tracked, cm, h.body.z, c, dt);
        }
        Weapons(in, dt, &out);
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
        }
        Fill(in, c, &out);
        return out;
    }

private:
    static constexpr int kQueue = 8;

    static int I(Arm a) { return static_cast<int>(a); }
    Arm Weapon() const { return Other(hand_); }

    void Say(Event e, Arm weapon) {
        if (queued_ >= kQueue) return;
        queue_[queued_++] = {e, weapon};
    }

    // Both weapons: run empty, changed, the trigger on nothing.
    void Weapons(const Input& in, float dt, Output* out) {
        for (int i = 0; i < kArms; ++i) {
            const Ammo& a = in.ammo[i];
            settle_[i] = std::max(0.0f, settle_[i] - dt);
            const bool pulled = in.hand[i].trigger && !trigger_[i];
            trigger_[i] = in.hand[i].trigger;
            if (!a.ok) {
                // Not read for a moment: an empty weapon stays empty, so its trigger does not slip through.
                unread_[i] += dt;
                if (unread_[i] > kAmmoHold) dry_[i] = false;
                out->flow.withhold[i] = dry_[i];
                continue;
            }
            unread_[i] = 0;
            if (seen_[i] && a.weapon == weapon_[i]) {
                if (a.inMagazine > rounds_[i]) {
                    oldOut_[i] = false;
                    settle_[i] = 0;
                } else if (a.inMagazine == 0 && rounds_[i] > 0 && a.feed == Feed::Magazine && !oldOut_[i]) {
                    oldOut_[i] = true;
                    Say(Event::OldOut, static_cast<Arm>(i));
                }
            } else {
                oldOut_[i] = false;
                settle_[i] = 0;
            }
            seen_[i] = true;
            weapon_[i] = a.weapon;
            rounds_[i] = a.inMagazine;
            dry_[i] = ByHand(a.feed) && a.inMagazine <= 0;
            out->flow.withhold[i] = dry_[i];
            if (dry_[i] && pulled) Say(Event::DryFire, static_cast<Arm>(i));
        }
    }

    // What a hand would get. None: a magazine, or an empty hand when nothing is left (`*empty`).
    Miss Ask(const Input& in, Arm hand, bool* empty) const {
        const int w = I(Other(hand));
        const Ammo& a = in.ammo[w];
        *empty = false;
        if (!a.ok) return Miss::NotRead;
        if (!ByHand(a.feed)) return Miss::NoMagazine;
        if (IsFull(a)) return Miss::Full;
        if (settle_[w] > 0) return Miss::JustSeated;
        *empty = a.reserve <= 0;
        return Miss::None;
    }

    void Take(const Input& in, const Config& c, Output* out) {
        if (blend_ > 0) return;  // the hand of the last one is still on its way back; a new touch waits
        int best = -1;
        bool bestEmpty = false, bestArrived = false;
        float bestShare = 0;
        for (int i = 0; i < kArms; ++i) {
            const Arm hand = static_cast<Arm>(i);
            Thumb& t = thumb_[i];
            bool empty = false;
            const Miss miss = Ask(in, hand, &empty);
            const float share = Share(in.ammo[I(Other(hand))]);
            const bool wants = miss == Miss::None && !empty && share <= (c.arrive >= 0 ? c.arrive : 0.5f);
            if (zone_[i].Came() && !t.Down() && wants && !c.anywhere) out->hint[i] = true;
            const bool here = c.anywhere || (zone_[i].In() && in.hand[i].tracked);
            bool take = false, arrived = false;
            if (t.Fresh(c)) {
                if (here) {
                    t.Use();
                    take = miss == Miss::None;
                    if (!take) Missed(miss, hand, out);
                } else if (t.Age() > c.early) {
                    t.Use();
                    Missed(Miss::NotAtHip, hand, out);
                }
            } else if (!c.anywhere && c.arrive >= 0 && zone_[i].Arrival(c.arriveTime) && t.Down() && wants) {
                take = arrived = true;
            }
            if (!take || (best >= 0 && share >= bestShare)) continue;  // both at once: the emptier weapon's
            best = i;
            bestShare = share;
            bestEmpty = empty;
            bestArrived = arrived;
        }
        if (best < 0) return;
        hand_ = static_cast<Arm>(best);
        if (bestEmpty) {
            Say(Event::NothingLeft, Weapon());
            return;
        }
        for (Thumb& t : thumb_) t.Use();
        arrived_ = bestArrived;
        stage_ = Stage::InHand;
        held_ = handLost_ = ammoLost_ = 0;
        blend_ = 0;
        haveWell_ = haveHand_ = both_ = false;
        Say(Event::Grabbed, Weapon());
    }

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

    V3 Hold(const Config& c) const { return V3{0, c.holdAhead, c.holdUp} * u_; }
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

    // The weapon can no longer take it.
    bool Unwanted(const Input& in, float dt) {
        const Ammo& a = in.ammo[I(Weapon())];
        ammoLost_ = a.ok ? 0.0f : ammoLost_ + dt;
        return a.ok ? !ByHand(a.feed) || IsFull(a) : ammoLost_ > kAmmoHold;
    }

    Place InTheHand(const Config& c) const {
        return haveHand_ ? At(handAt_.pos + vrik::Rot(handAt_.turn, Hold(c)), handAt_.turn) : Place{};
    }

    void Carry(const Input& in, const Config& c, float dt, Output* out) {
        held_ += dt;
        Ends(in, dt);
        const Thumb& t = thumb_[I(hand_)];
        if (Unwanted(in, dt) || handLost_ > kHandHold) return Drop(InTheHand(c));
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
        blend_ = c.lock > 0 ? std::min(1.0f, blend_ + dt / c.lock) : 1.0f;
        if (blend_ < 1.0f) return;
        stage_ = Stage::Seating;
        const int w = I(Weapon());
        const Ammo& a = in.ammo[w];
        if (a.ok && a.feed == Feed::Magazine && a.inMagazine > 0 && !oldOut_[w]) {
            oldOut_[w] = true;
            Say(Event::OldOut, Weapon());
        }
    }

    void Seat(const Input& in, const Config& c, float dt) {
        Ends(in, dt);
        seating_ += dt;
        if (Unwanted(in, dt) || wellLost_ > kWellHold) return Drop(Shown());
        const float z = InWell(c).z;
        const float push = handLost_ == 0 && dt > 0 ? std::clamp((z - handZ_) / dt, 0.0f, kPushMost) : 0.0f;
        handZ_ = z;
        const float nearness = 1.0f - std::clamp(-line_ / LineLength(c), 0.0f, 1.0f);
        line_ += std::max(c.pullIn * (1.0f + kNearer * nearness * nearness), push) * dt;
        if (line_ < 0 && seating_ < kSeatMost) return;
        line_ = 0;
        stage_ = Stage::Idle;
        const int w = I(Weapon());
        oldOut_[w] = false;
        settle_[w] = kSettle;
        Say(Event::Seated, Weapon());
    }

    // The magazine on the well's line, and the AC's hand that holds it there.
    Pose3 OnLine() const { return OutOf(wellAt_, {V3{0, 0, line_ * u_}, Quat{}}); }
    Pose3 HandAtLine(const Config& c) const {
        const Pose3 l = OnLine();
        const Quat turn = vrik::TurnToward(handAt_.turn, l.turn, c.turn * vrik::kRad);
        return {l.pos - vrik::Rot(turn, Hold(c)), turn};
    }
    Place Shown() const { return shown_; }

    void Fill(const Input& in, const Config& c, Output* out) {
        Flow& f = out->flow;
        if (stage_ == Stage::Idle && blend_ > 0 && in.mode == Mode::Play) Ends(in, 0);
        f.stage = stage_;
        f.hand = hand_;
        out->arrived = arrived_;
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
        }
        shown_ = f.magazine;
        if (stage_ == Stage::Idle && dropShown_ > 0) f.magazine = dropAt_;
        // One event a step, in the order they happened, so a reader that keeps up sees each.
        if (queued_ > 0) {
            event_ = queue_[0];
            for (int i = 1; i < queued_; ++i) queue_[i - 1] = queue_[i];
            --queued_;
            ++seq_;
        }
        f.eventSeq = seq_;
        f.event = event_.event;
        f.eventWeapon = event_.weapon;
    }

    struct Said {
        Event event = Event::None;
        Arm weapon = Arm::Right;
    };

    Mode was_ = Mode::Away;
    Stage stage_ = Stage::Idle;
    Arm hand_ = Arm::Left;
    Thumb thumb_[kArms];
    Zone zone_[kArms];
    float u_ = 0.0819f;  // the game's metres for one of the player's centimetres
    bool arrived_ = false;

    // The weapons, as last seen.
    bool seen_[kArms] = {}, trigger_[kArms] = {}, dry_[kArms] = {}, oldOut_[kArms] = {};
    uint32_t weapon_[kArms] = {};
    int rounds_[kArms] = {};
    float settle_[kArms] = {}, unread_[kArms] = {};

    // The magazine on its way.
    float held_ = 0, handLost_ = 0, wellLost_ = 0, ammoLost_ = 0;
    float blend_ = 0;    // 0: the hand's; 1: on the line (before the smooth step)
    float line_ = 0;     // cm along the well's z: 0 is home
    float handZ_ = 0;    // the hand's magazine along it, a step ago
    float seating_ = 0;  // s
    bool haveHand_ = false, haveWell_ = false, both_ = false;
    Pose3 handAt_, wellAt_, wellInHand_, handInWell_;
    Place shown_, dropAt_;
    float dropShown_ = 0;

    Said queue_[kQueue], event_;
    int queued_ = 0;
    uint32_t seq_ = 0;
};

}  // namespace rv::reload::hands
