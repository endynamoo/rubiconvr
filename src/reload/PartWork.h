#pragma once
// A weapon's own parts under the player's hand (docs/RELOAD-PARTS.md "The hands"): one PartWork an arm. From the weapon's
// plan (PartTypes.h) and the other hand's place it says how far each part is open, and what happens to it. The owner,
// 2026-12-22: "slam the magazine in and press the expanded part on the top back down for this gun".
//
//   Theirs            the game's: a weapon with rounds in it, or without a plan
//   Theirs -> Out     it ran empty: every part to be pushed springs up in the game's own time    PartUp
//   Out    -> Work    the magazine is in: part by part, in the plan's order                      PartTouched, PartShut
//   Work   -> Done    the last one is shut: the weapon is loaded
//   Done   -> Theirs  it has its rounds, and the game's own reload is over by the clock
//
// THE PRESS. A part is met from its front, or from the side by a hand that is on its way along it: a hand that comes up
// from under the gun, where it just left the magazine, goes past and moves nothing. From there the part goes as far as the
// hand pushes it and no further. It is not stuck to the hand: let go before `kStays` it springs up again, past that it
// stays where it is, and in its last quarter it goes home by itself and locks. Beside the way there is room (`parts_zone`,
// a palm; more where the plan is not sure of the place), for nobody feels where a gun of the AC's ends.
//   Pull   the rack (docs/RACK.md): taken with the grip, drawn back to its stop, let go: it snaps home. Below
//   Turn   as a press, along the arc the touched place goes
//   tap    a way too short to feel: shut as the hand arrives
//
// STRAIGHT IN. Many a cover goes home on a slant: the rifle's 0.46 m back and 0.25 m down. "Press it back down" is a hand that
// goes down. So a press that sinks into the gun has two measures from where the palm met it, and the larger counts: along its
// own way, and straight into the gun (Way::in), where as far as the part itself sinks, or `kInWay`, is the whole of it. The
// part goes its own way by that share. Such a push begins at the open part's face; a hand that goes mostly sideways is on its
// way elsewhere, and one that slides over a part never leaves it lower than the palm is. A palm that comes down fast (`kSlap`)
// needs only half the way. A part that only slides along the barrel has no such measure.
//
// THE RACK. A hand with its grip closed anywhere in the zone has it; from there its own movement counts, not its place. The
// part starts slowly, runs, and stops at its end, and the drawn hand is on it all that way. Let go from three quarters on, or
// slipped off past the end, it runs on to its stop if it was not there, snaps home and bounces once: loaded as it lands. The
// drawn hand stays where it let go. Not that far: it goes home, and can be taken again.
//
// NOTHING BLOCKS. A part nobody comes to for `parts_wait` shuts by itself, and all behind it, and three times that long
// after it began whatever a hand does with it. The quick reload shuts them all. Then the weapon is loaded.
//
// Lengths are the PLAYER's centimetres in the weapon's frame: a cover's 0.4 m at the AC is 5 cm of the hand's. All numbers
// here are guesses, to be tuned in the headset, except the ones that are the magazine's (`lock`, `back`). Pure:
// reload_flow_selftest.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "body/VrikMath.h"
#include "reload/ReloadConfig.h"
#include "reload/PartTypes.h"

namespace rv::reload::hands {

using stereo::Quat;

inline constexpr float kPalm = 3.0f;         // cm from the drawn hand's palm (body/VrikFrame.h `hand palm`) to what it pushes with
inline constexpr float kBeside = 4.0f;       // cm past the zone before a hand on the part has left it
inline constexpr float kDeep = 4.0f;         // cm: a hand this far past the part's face may still take it along, from the side
inline constexpr float kMeant = 0.8f;        // cm along the way that show it is on its way
inline constexpr float kLoose = 1.5f;        // cm back from the part: it is let go
inline constexpr float kStays = 0.5f;        // pushed this far of its way it does not spring up again
inline constexpr float kSnaps = 0.75f;       // ... and from here it goes home by itself
inline constexpr float kSpring = 0.1f;       // s to spring open
inline constexpr float kLock = 0.1f;         // s for the whole way home (the last quarter: a quarter of it)
inline constexpr float kAlongIt = 12.0f;     // cm before and behind its place in which a pulled part is still under the hand: a slide is long
inline constexpr float kClosed = 0.65f;      // this share of the zone: a hand that comes with its grip closed has it too
inline constexpr float kSettled = 0.15f;     // ... but not the one that has just put the magazine in, for this many s
inline constexpr float kTapWay = 1.2f;       // cm: a shorter way is a tap, whatever the plan says
inline constexpr float kTapNear = 0.6f;      // a tap: this share of the zone round the place
inline constexpr float kCame = 3.0f;         // cm nearer than it was: a hand that arrives
inline constexpr float kStroke = 0.3f;       // s for a part struck shut in one go; a pulled one twice that
inline constexpr float kGoneBegun = 0.1f;    // pushed less than this is no attempt
inline constexpr float kPartLost = 0.15f;    // s the hand may be untracked on a part
inline constexpr float kAgain = 0.3f;        // s between two PartTouched
inline constexpr float kReachOut = 12.0f;    // cm before the part: from here the AC's hand is drawn over it
inline constexpr float kOverIt = 0.6f;       // how much of the way sideways the AC's hand is drawn
inline constexpr float kUnsure = 0.4f;       // the zone wider by this share where the plan knows the place least
inline constexpr float kUpLate = 0.45f;      // s after the magazine flew out, when the plan does not say (its shake is over)
inline constexpr float kPartHand = 1200.0f;  // cm/s: faster is no hand
inline constexpr float kMostSeconds = 10.0f; // of a plan's reload
// Straight into the gun.
inline constexpr float kInWay = 3.0f;        // cm of the palm's that shut a part so, at least
inline constexpr float kGoesIn = 0.2f;       // a part of whose way less than this share goes into the gun only slides along it
inline constexpr float kBarrel = 0.2f;       // m: the barrel's line over the weapon bone, about
inline constexpr float kAtFace = 3.0f;       // cm: met further past its face than this, it is not pushed in
inline constexpr float kAstray = 3.0f;       // cm a push may go sideways, and
inline constexpr float kSlant = 2.0f;        // ... this much for each cm of it that goes in
inline constexpr float kSlap = 80.0f;        // cm/s, straight in: met faster than this it is struck, and `kStays` of the way shuts it
inline constexpr float kLean = 0.1f;         // s for the drawn hand to go from the one measure's place to the other's
// The rack (docs/RACK.md has the reasons).
inline constexpr float kRackHand = 5.0f;     // cm of the hand's to its stop, at least, however short the part's own way is
inline constexpr float kLatch = 0.35f;       // how fast the part goes against the hand as it gives,
inline constexpr float kFirm = 0.7f;         // ... and as it comes to its stop
inline constexpr float kRackSide = 1.0f / 3; // of what the hand goes sideways, this much counts, as long as it goes back more
inline constexpr float kRacked = 0.75f;      // of the hand's way: let go from here on it counts
inline constexpr float kFollows = 0.03f;     // s: with what the hand would still have gone in this time
inline constexpr float kSlips = 12.0f;       // cm past the stop, or out of the zone: it slips out of the hand
inline constexpr float kRunOn = 0.04f;       // s at most, on to the stop
inline constexpr float kSnapHome = 0.07f;    // s from wherever it is
inline constexpr float kBounce = 0.06f;      // of its way, once,
inline constexpr float kBounceTime = 0.05f;  // ... in this many s
inline constexpr float kItself = 0.09f;      // s back, when it goes by itself

// ---- A part's way ------------------------------------------------------------------------------------------------------

// Where a hand is on a part's way: cm along it (0: at its beginning), and beside it.
struct Spot {
    float x = 0, off = 0;
    V3 on;     // the nearest place of the way
    V3 along;  // unit, the way there
};

// From open to shut; a Pull's from home to all the way out. In cm, the weapon's frame.
class Way {
public:
    Way() = default;
    // `u`: the game's metres for one of the player's cm. `up`: 1, or -1 for the left arm's weapon, whose upper side is at -y.
    Way(const PartStep& s, float u, float zone, float up = 1) {
        const float k = u > 1e-4f ? 1.0f / u : 1.0f;
        kind = s.kind == PartKind::None ? PartKind::Press : s.kind;
        const float sure = std::isfinite(s.touchSure) ? std::clamp(s.touchSure, 0.0f, 1.0f) : 0.0f;
        catches = zone * (1.0f + kUnsure * (1.0f - sure));
        from = vrik::Finite(s.touch) ? s.touch * k : V3{};
        along = s.along;
        length = std::isfinite(s.travel) ? s.travel * k : 0.0f;
        const bool straight = vrik::Finite(along) && vrik::Unit(&along) && length > 0;
        if (kind == PartKind::Turn && !Arc(s, k)) kind = PartKind::Press;
        if (kind == PartKind::Pull) from = from - along * (straight ? length : 0.0f);
        tap = s.tap || (kind != PartKind::Turn && !straight) || !(length >= kTapWay) || length > 200;
        if (tap) length = std::clamp(std::isfinite(length) ? length : 0.0f, 0.0f, 200.0f);
        if (!straight && kind != PartKind::Turn) along = {0, -1, 0};
        if (kind != PartKind::Press || tap) return;
        // Down on a part that lies on top (up on one below), from a side toward the barrel's line.
        const V3 lies{0, s.touch.y - kBarrel * up, s.touch.z};
        in = std::fabs(lies.y) >= std::fabs(lies.z) ? V3{0, lies.y > 0 ? -1.0f : 1.0f, 0} : V3{0, -lies.y, -lies.z};
        if (!vrik::Unit(&in)) return;
        const float share = vrik::Dot(along, in);
        sinks = share * length;
        inward = std::max(kInWay, sinks);
        into = share >= kGoesIn && share * inward < 0.97f * length;  // else its own way says as much already
    }

    // The place a hand meets the part at, this share of the way along.
    V3 At(float share) const {
        if (kind != PartKind::Turn) return from + along * (length * share);
        const float a = turn_ * share;
        return pivot_ + e0_ * (radius_ * std::cos(a)) + e1_ * (radius_ * std::sin(a));
    }
    // How far a hand is from the part where it is now. One to pull may be taken anywhere on its length.
    float Near(V3 p, float share) const {
        const V3 d = p - At(share);
        return vrik::Len(kind == PartKind::Pull ? d - along * Beside(p, share) : d);
    }
    // ... and how far along it, of what counts as on it.
    float Beside(V3 p, float share) const { return std::clamp(vrik::Dot(p - At(share), along), -kAlongIt, kAlongIt); }
    Spot Of(V3 p) const {
        Spot s;
        if (kind != PartKind::Turn) {
            s.x = vrik::Dot(p - from, along);
            s.on = from + along * s.x;
            s.along = along;
        } else {
            const V3 d = p - pivot_;
            const float a = std::atan2(vrik::Dot(d, e1_), vrik::Dot(d, e0_));
            s.x = a * radius_;
            s.on = pivot_ + e0_ * (radius_ * std::cos(a)) + e1_ * (radius_ * std::sin(a));
            s.along = e1_ * std::cos(a) - e0_ * std::sin(a);
        }
        s.off = vrik::Len(p - s.on);
        return s;
    }

    PartKind kind = PartKind::Press;
    bool tap = true;
    float length = 0;
    float catches = 0;  // cm beside it
    V3 from, along{0, -1, 0};
    // A press that is shut straight into the gun as well.
    bool into = false;
    V3 in{0, -1, 0};    // unit
    float sinks = 0;    // cm the part itself goes that way
    float inward = 0;   // cm of the palm's that way that are the whole of it

private:
    // The arc of the touched place: the turn that brings the bone from open to shut, about the point that stands still in it.
    // False: no arc to be made of it.
    bool Arc(const PartStep& s, float k) {
        const auto turnOf = [](const body::Xf& x) { return vrik::FromAxes(vrik::UnitOr(x.r0, {1, 0, 0}), vrik::UnitOr(x.r1, {0, 1, 0}), vrik::UnitOr(x.r2, {0, 0, 1})); };
        if (!vrik::Finite(s.open.t) || !vrik::Finite(s.shut.t) || !vrik::Finite(s.touch)) return false;
        const Quat open = turnOf(s.open), shut = turnOf(s.shut);
        Quat q = vrik::QNorm(vrik::QMul(shut, vrik::QConj(open)));
        if (!vrik::FiniteQ(q)) return false;
        if (q.w < 0) q = {-q.x, -q.y, -q.z, -q.w};
        V3 axis{q.x, q.y, q.z};
        const float sine = vrik::Len(axis);
        turn_ = 2 * std::atan2(sine, q.w);
        if (!(turn_ > 3 * vrik::kRad) || !vrik::Unit(&axis)) return false;
        // The touched place, carried along.
        const V3 a = s.touch, b = s.shut.t + vrik::Rot(q, a - s.open.t);
        V3 d = b - a;
        d = d - axis * vrik::Dot(d, axis);
        if (!(vrik::Len(d) > 1e-3f)) return false;
        turn_ = std::min(turn_, 175 * vrik::kRad);
        const V3 mid = a + d * 0.5f;
        const V3 still = mid + vrik::Cross(axis, d) * (0.5f / std::tan(turn_ * 0.5f));
        e0_ = a - still;
        radius_ = vrik::Len(e0_) * k;
        if (!vrik::Unit(&e0_) || !(radius_ > 0.5f) || radius_ > 200) return false;
        e1_ = vrik::Cross(axis, e0_);
        pivot_ = still * k;
        length = radius_ * turn_;
        return true;
    }

    V3 pivot_, e0_{1, 0, 0}, e1_{0, 1, 0};
    float radius_ = 1, turn_ = 0;  // cm, radians
};

// The part's share of its way for the hand's share of its own: slow as the latch gives, then it runs, firm at the stop.
inline float RackCurve(float h) {
    h = std::clamp(h, 0.0f, 1.0f);
    const float h2 = h * h, h3 = h2 * h;
    return kLatch * (h3 - 2 * h2 + h) + (3 * h2 - 2 * h3) + kFirm * (h3 - h2);
}
// The hand's share where the part has this one.
inline float RackHand(float share) {
    if (share <= 0) return 0;
    float lo = 0, hi = 1;
    for (int i = 0; i < 16; ++i) {
        const float mid = 0.5f * (lo + hi);
        (RackCurve(mid) < share ? lo : hi) = mid;
    }
    return 0.5f * (lo + hi);
}
// A quarter of a swing from `from`: at rest first, fastest as it lands.
inline float SnapAt(float from, float t) { return t >= kSnapHome - 1e-5f ? 0.0f : from * std::cos(0.5f * vrik::kPi * std::max(t, 0.0f) / kSnapHome); }
inline float BounceAt(float t) { return t <= 0 || t >= kBounceTime ? 0.0f : kBounce * std::sin(vrik::kPi * t / kBounceTime); }
// The whole of it, for one that goes by itself.
inline constexpr float kItselfAll = kItself + kSnapHome + kBounceTime;
inline float ItselfAt(float t) {
    if (t < kItself) return 0.5f - 0.5f * std::cos(vrik::kPi * std::max(t, 0.0f) / kItself);
    t -= kItself;
    return t < kSnapHome ? SnapAt(1, t) : BounceAt(t - kSnapHome);
}

// ---- One arm's weapon -----------------------------------------------------------------------------------------------------

// The other arm's hand, for one step.
struct PartHandIn {
    bool seen = false;  // tracked, and the weapon's place read
    V3 at;              // cm, the weapon's frame
    bool grip = false;  // squeezed
};

class PartWork {
public:
    enum class Phase : uint8_t { Theirs, Out, Work, Done };
    Phase phase() const { return phase_; }
    bool Is(Phase p) const { return phase_ == p; }
    bool Working() const { return phase_ == Phase::Work; }
    uint32_t Weapon() const { return plan_.weapon; }
    int Parts() const { return plan_.parts; }
    int At() const { return Working() ? at_ : -1; }
    float Open(int part) const { return part >= 0 && part < kMostParts ? open_[part] : 0.0f; }
    bool Touched() const { return Working() && touch_; }
    // How much of its way the part has that is worked now: a Pull's is out, and home again.
    float Gone() const {
        if (!Working()) return 0;
        return way_[at_].kind != PartKind::Pull ? 1.0f - open_[at_] : pulled_ ? 1.0f - open_[at_] * 0.5f : open_[at_] * 0.5f;
    }
    // The hand's middle to the part it is to work, cm; -1: not known.
    float HandCm() const { return Working() && have_ ? cm_ : -1.0f; }
    // The part's way, cm of the player's.
    float WayCm(int part) const { return part >= 0 && part < plan_.parts ? way_[part].length : 0.0f; }
    bool Taps(int part) const { return part >= 0 && part < plan_.parts && way_[part].tap; }
    // A rack: gripped, pulled back and let go.
    bool Pulls(int part) const { return part >= 0 && part < plan_.parts && way_[part].kind == PartKind::Pull && !way_[part].tap; }
    // The grip of the hand near the part is the part's, not the shoulder weapon's ("so when somebody's holding grip they don't
    // accidentally use their shoulder weapon instead of grabbing the object"): `grip_room` past the zone when it is the part's turn,
    // the zone alone while the magazine is still to come.
    bool WantsGrip() const { return (Working() && touch_) || ours_; }
    // How long the game's own reload is, for the clock.
    float Seconds() const { return std::isfinite(plan_.seconds) ? std::clamp(plan_.seconds, 0.0f, kMostSeconds) : 0.0f; }

    static bool Good(const WeaponPlan* p, uint32_t weapon) {
        return p && p->ok && p->weapon == weapon && p->parts >= 1 && p->parts <= kMostParts;
    }

    void Forget() { *this = PartWork{}; }

    // The weapon is empty, its magazine out. `up`: as Way has it.
    void Begin(const WeaponPlan& p, float u, float zone, float up = 1) {
        Forget();
        plan_ = p;
        for (int k = 0; k < plan_.parts; ++k) way_[k] = Way(plan_.part[k], u, zone, up);
        phase_ = Phase::Out;
    }
    // The magazine is in. `slam`: perfectly so far; `bonus`: the rounds that brings.
    void MagazineIn(bool slam, int bonus) {
        phase_ = Phase::Work;
        at_ = 0;
        slam_ = slam;
        bonus_ = bonus;
        struck_ = true;
        Next();
    }
    int Bonus() const { return bonus_; }
    // No rack is still on its way home, or bouncing there.
    bool Still() const { return std::all_of(std::begin(after_), std::end(after_), [](float t) { return t < 0; }); }
    // How the newest part was shut: s of its way, s since it was its turn, times it was begun before.
    struct Last {
        float stroke = 0, since = 0;
        int tries = 0;
        bool straight = false;  // pushed straight into the gun, more than along its own way
        bool slap = false;
    };
    const Last& last() const { return last_; }

    // Everything home at once, by itself: the quick reload, a weapon put away, the word taken back. The weapon is loaded.
    template <class Say>
    void ShutAll(const Config& c, Say&& say) {
        while (Working()) Shut(false, c, say);
    }
    void LoseHand() {
        have_ = touch_ = ours_ = false;
        low_ = lowIn_ = kFar;
    }

    // `since`: s since the magazine flew out.
    template <class Say>
    void Step(const PartHandIn& in, float since, float dt, const Config& c, Say&& say) {
        After(dt);
        ours_ = false;
        if (phase_ == Phase::Theirs || phase_ == Phase::Done) return;
        for (int k = std::max(at_, 0); k < plan_.parts; ++k) {
            if (way_[k].kind == PartKind::Pull) continue;  // at home until it is taken out
            if (!up_[k] && (Working() || since >= UpAt(k))) {
                up_[k] = true;
                say(Event::PartUp, k, false, false, plan_.parts - std::max(at_, 0));
            }
            if (up_[k] && !(k == at_ && (touch_ || snaps_ || Rests()))) Rise(k, dt);
        }
        const Way& now = way_[std::max(at_, 0)];
        ours_ = plan_.parts > 0 && in.seen && vrik::Finite(in.at) &&
                now.Near(in.at, now.kind == PartKind::Pull ? open_[std::max(at_, 0)] : 1.0f - open_[std::max(at_, 0)]) <= now.catches + (Working() ? c.gripRoom : 0.0f);
        if (!Working()) return;
        since_ += dt;
        if (!touch_) wait_ += dt;
        sinceSaid_ += dt;
        const int was = at_;
        if (Racks()) PullStep(in, dt, c, say);
        else PressStep(in, dt, c, say);
        if (at_ != was || !Working()) return;
        if (snaps_ || run_ != Run::Hand || (wait_ < c.partsWait && since_ < 3 * c.partsWait)) return;
        if (Racks() && !touch_) {  // nobody comes: it racks itself, to be seen, and is loaded as it lands
            itself_ = true;
            run_ = Run::On;
            speed_ = 1 / kItself;
        } else {
            ShutAll(c, say);
        }
    }

    // Where the AC's hand is drawn to, cm in the weapon's frame, and how much of the way (0: it is the player's).
    float Draw(V3* to) const {
        if (!Working() || !have_) return 0;
        const Way& w = way_[at_];
        if (Racks()) {  // on it from the grab to the release; the snap is the part's own
            *to = w.At(open_[at_]) + w.along * (touch_ ? slid_ : w.Beside(hand_, open_[at_]));  // where on its length it has it
            if (run_ != Run::Hand || let_ > 0) return 0;
            return touch_ ? 1.0f : cm_ < w.catches ? kOverIt * (1.0f - std::max(cm_ - kPalm, 0.0f) / w.catches) : 0.0f;
        }
        if (w.tap) {
            *to = w.At(1.0f - open_[at_]);
            if (touch_ || snaps_) return 1;
            return cm_ < w.catches ? kOverIt * (1.0f - std::max(cm_ - kPalm, 0.0f) / w.catches) : 0.0f;
        }
        const Palm s = PalmAt(w, hand_);
        const float depth = 1.0f - open_[at_], d = depth * w.length, dIn = depth * w.sinks;
        const Spot on = w.Of(hand_);
        const V3 rel = hand_ - w.At(depth), beside = rel - w.in * vrik::Dot(rel, w.in);
        V3 own = hand_ + (on.on - hand_) * kOverIt, in = hand_ - beside * kOverIt;
        const bool held = touch_ || snaps_;
        if (held) {  // its palm on the part, however far the player's own has gone
            own = own + on.along * (d - s.x);
            in = in + w.in * (dIn - s.in);
        }
        *to = w.into ? vrik::Lerp(own, in, lean_) : own;
        if (held) return 1;
        const bool last = w.into && s.in - dIn < s.x - d;  // which of the two it has yet to come to
        const float before = last ? dIn - s.in : d - s.x;
        if (before < 0 || before > kReachOut || (last ? s.offIn : s.off) > w.catches) return 0;
        return 1.0f - before / kReachOut;
    }

private:
    static constexpr float kFar = 1e6f;

    // The palm at a press, cm from the open part's face: along the part's own way and beside that, straight in and beside that.
    struct Palm {
        float x = 0, off = 0, in = 0, offIn = 0;
    };
    static Palm PalmAt(const Way& w, V3 p) {
        const Spot s = w.Of(p);
        const V3 d = p - w.from;
        const float in = vrik::Dot(d, w.in);
        return {s.x + kPalm, s.off, in + kPalm, vrik::Len(d - w.in * in)};
    }

    float UpAt(int k) const {
        const float at = plan_.part[k].openAt;
        return std::isfinite(at) && at > 0 && Seconds() > 0 ? std::min(at, 1.0f) * Seconds() : kUpLate;
    }
    // Quick at first, softly into its end.
    void Rise(int k, float dt) {
        open_[k] = std::min(1.0f, open_[k] + dt / kSpring * (1.6f - open_[k]));
        rose_[k] = rose_[k] || open_[k] >= 1.0f;
    }
    bool Racks() const { return Working() && way_[at_].kind == PartKind::Pull && !way_[at_].tap; }
    // Left past the middle, it stays; on its first way up it does not.
    bool Rests() const { return Working() && rose_[at_] && open_[at_] <= 1.0f - kStays; }

    void Next() {
        since_ = wait_ = 0;
        sinceSaid_ = kFar;
        touch_ = snaps_ = pulled_ = begun_ = straight_ = leads_ = slap_ = false;
        stroke_ = far_ = lost_ = lean_ = let_ = 0;
        run_ = Run::Hand;
        itself_ = false;
        tries_ = 0;
        low_ = lowIn_ = kFar;
    }

    template <class Say>
    void Shut(bool byHand, const Config& c, Say&& say) {
        const bool rack = Racks(), landed = byHand || run_ == Run::Snap;
        const float most = rack ? 2 * kStroke : kStroke;
        struck_ = struck_ && byHand && tries_ == 0 && stroke_ <= most && since_ <= c.perfectParts;
        last_ = {stroke_, since_, tries_, leads_, slap_};
        const int k = at_;
        open_[k] = 0;
        ++at_;
        const int left = plan_.parts - at_;
        const bool perfect = left == 0 && slam_ && (struck_ || c.perfectParts <= 0);
        if (!perfect && left == 0) bonus_ = 0;
        if (left == 0) {
            phase_ = Phase::Done;
            for (float& o : open_) o = 0;
        }
        if (rack) after_[k] = landed ? kItself + kSnapHome : 0.0f;  // only the bounce is left; or all of it, to be seen
        Next();
        say(Event::PartShut, k, byHand, perfect, left);
    }

    template <class Say>
    void Touch(Say&& say) {
        touch_ = rose_[at_] = true;
        lost_ = 0;
        if (sinceSaid_ < kAgain) return;
        sinceSaid_ = 0;
        say(Event::PartTouched, at_, true, false, plan_.parts - at_);
    }
    void LetGo() {
        if (begun_) ++tries_;
        touch_ = begun_ = slap_ = false;
        low_ = lowIn_ = kFar;
    }
    // A palm meets the press at `at`: from here on both measures count, the second only at the face.
    template <class Say>
    void Meet(const Way& w, float depth, float x, float in, V3 at, bool slap, Say&& say) {
        offset_ = x - depth * w.length;
        offsetIn_ = in - depth * w.inward;
        straight_ = w.into && in - depth * w.sinks <= kAtFace;
        met_ = at;
        slap_ = slap && (straight_ || !w.into);
        Touch(say);
    }
    // How much of the way the palm has pushed it, the larger of both measures.
    float Pushed(const Way& w, float depth, const Palm& s) {
        float own = (s.x - offset_) / std::max(w.length, 1e-3f);
        leads_ = false;
        if (!w.into) return own;
        const V3 gone = hand_ - met_;
        const auto astray = [&](V3 way, float room, float slant) {
            const float by = vrik::Dot(gone, way);
            return vrik::Len(gone - way * by) > room + slant * std::max(by, 0.0f);
        };
        // Met further down the gun: only a push along its own way, not a hand that drops past it.
        if (!straight_) return astray(w.along, 1.0f, 1.2f) ? std::min(own, depth) : own;
        own = std::min(own, s.in / w.sinks);  // never lower than the palm that slides over it
        float in = (s.in - offsetIn_) / w.inward;
        if (astray(w.in, kAstray, kSlant)) in = std::min(in, depth);
        leads_ = in > own;
        return std::max(own, in);
    }

    // Reads the hand; false: it is not there this step (a part under it stays as it is for a moment).
    bool Hand(const PartHandIn& in, float dt, V3* was, bool* hadIt) {
        *hadIt = have_;
        *was = hand_;
        if (!in.seen || !vrik::Finite(in.at)) {
            have_ = false;
            low_ = lowIn_ = kFar;
            lost_ += dt;
            if (touch_ && lost_ > kPartLost) LetGo();
            return false;
        }
        lost_ = 0;
        if (have_ && vrik::Len(in.at - hand_) > kPartHand * dt) {  // the tracking jumped, not the hand
            *hadIt = false;
            if (dt > 0) LetGo();
        }
        have_ = true;
        hand_ = in.at;
        return true;
    }

    template <class Say>
    void PressStep(const PartHandIn& in, float dt, const Config& c, Say&& say) {
        const Way& w = way_[at_];
        V3 was;
        bool had = false;
        float depth = 1.0f - open_[at_];
        const bool here = Hand(in, dt, &was, &had);
        if (here) cm_ = vrik::Len(hand_ - w.At(depth));
        if (here && w.tap && !snaps_) {
            far_ = std::max(far_, cm_);
            if (cm_ <= w.catches * kTapNear && far_ - cm_ >= kCame) {
                Touch(say);
                snaps_ = true;
            }
        } else if (here && !snaps_) {
            const Palm s = PalmAt(w, hand_);
            const float d = depth * w.length, dIn = depth * w.sinks;
            const bool there = s.x >= d && (!w.into || s.in >= dIn);
            if (!touch_ && had && dt > 0) {
                const Palm b = PalmAt(w, was);
                const bool own = b.x < d, in = w.into && b.in < dIn;
                if (there && (own || in)) {  // through its face: where it was then counts, however fast it goes on
                    const float f = own ? (d - b.x) / std::max(s.x - b.x, 1e-4f) : 0.0f, fIn = in ? (dIn - b.in) / std::max(s.in - b.in, 1e-4f) : 0.0f;
                    const float at = std::max(f, fIn);
                    const auto then = [at](float from, float to) { return from + (to - from) * at; };
                    if ((fIn > f ? then(b.offIn, s.offIn) : then(b.off, s.off)) <= w.catches)
                        Meet(w, depth, then(b.x, s.x), then(b.in, s.in), vrik::Lerp(was, hand_, at), (w.into ? s.in - b.in : s.x - b.x) > kSlap * dt, say);
                } else if (there && s.off <= w.catches && s.x <= d + kDeep + w.length) {
                    low_ = std::min(low_, s.x);
                    lowIn_ = std::min(lowIn_, s.in);
                    if (low_ <= d + kDeep && s.x - low_ >= kMeant) Meet(w, depth, low_, s.in, hand_, false, say);
                    else if (w.into && lowIn_ <= dIn + kAtFace && s.in - lowIn_ >= kMeant) Meet(w, depth, s.x, s.in, hand_, false, say);
                } else {
                    low_ = lowIn_ = kFar;
                }
            }
            if (touch_) {
                const float pushed = Pushed(w, depth, s);
                if (pushed > depth) depth = std::min(pushed, 1.0f);
                else if (depth < kStays) depth = std::max({pushed, 0.0f, depth - dt / kSpring});
                open_[at_] = 1.0f - depth;
                stroke_ = depth > kGoneBegun ? stroke_ + dt : 0.0f;
                if (begun_ && depth < 0.5f * kGoneBegun) ++tries_, begun_ = false;  // up again, the hand still on it
                begun_ = begun_ || depth > kGoneBegun;
                const bool back = s.x - offset_ < depth * w.length - kLoose && (!straight_ || s.in - offsetIn_ < depth * w.inward - kLoose);
                if (depth >= (slap_ ? kStays : kSnaps)) snaps_ = true;
                else if (back || (straight_ ? std::min(s.off, s.offIn) : s.off) > w.catches + kBeside) LetGo();
            }
            const bool in = w.into && (touch_ || snaps_ ? leads_ : s.in - dIn < s.x - d);
            lean_ = std::clamp(lean_ + (in ? dt : -dt) / kLean, 0.0f, 1.0f);
        }
        if (!snaps_) return;
        open_[at_] = std::max(0.0f, open_[at_] - dt / kLock);
        if (open_[at_] <= 0) Shut(true, c, say);
    }

    // The racks that are done with: the bounce, or the whole of it when nobody did it.
    void After(float dt) {
        for (int k = 0; k < plan_.parts; ++k) {
            if (after_[k] < 0) continue;
            after_[k] += dt;
            open_[k] = ItselfAt(after_[k]);
            if (after_[k] >= kItselfAll) after_[k] = -1, open_[k] = 0;
        }
    }

    template <class Say>
    void PullStep(const PartHandIn& in, float dt, const Config& c, Say&& say) {
        const Way& w = way_[at_];
        float& open = open_[at_];
        V3 was;
        bool had = false;
        const bool held = touch_, here = Hand(in, dt, &was, &had);
        if (here) cm_ = w.Near(hand_, open);
        let_ = std::max(0.0f, let_ - dt);
        const float reach = std::max(w.length, kRackHand);
        const bool takes = in.grip && (grip_ ? cm_ <= w.catches * kClosed && since_ >= kSettled : cm_ <= w.catches);
        if (here) grip_ = in.grip;
        if (run_ == Run::Hand && here && !held && takes) {
            met_ = hand_;
            offset_ = RackHand(open);
            slid_ = w.Beside(hand_, open);
            went_ = offset_;
            speed_ = 0;
            pulled_ = false;
            Touch(say);
        }
        if (touch_) {
            const V3 gone = hand_ - met_;
            const float back = vrik::Dot(gone, w.along), side = vrik::Len(gone - w.along * back);
            const float share = offset_ + (back + kRackSide * std::min(side, std::max(back, 0.0f))) / reach;
            if (here && dt > 0) {
                speed_ += (std::clamp((share - went_) / dt, -60.0f, 60.0f) - speed_) * std::min(1.0f, dt / 0.015f);
                went_ = share;
            }
            open = RackCurve(went_);
            if (went_ >= 1 && !pulled_) {
                pulled_ = true;
                say(Event::PartUp, at_, true, false, plan_.parts - at_);
            }
            if (!in.grip || side > w.catches + 2 * kBeside || (went_ - 1) * reach > kSlips) touch_ = false;
            else if (pulled_ && went_ <= 0) return Shut(true, c, say);  // led home by the hand
        }
        if (open > kGoneBegun) stroke_ += dt;
        if (touch_) return;
        if (held || (run_ == Run::Hand && open > 0)) {  // let go, slipped, or lost (LoseHand)
            let_ = c.back;
            from_ = open;
            t_ = 0;
            run_ = pulled_ || went_ + std::max(speed_, 0.0f) * kFollows < kRacked ? Run::Snap : Run::On;
        }
        if (run_ == Run::On) {
            open = std::min(1.0f, open + dt * (itself_ ? speed_ : std::max(speed_, 1.0f / kRunOn)));
            if (open < 1) return;
            pulled_ = true;
            from_ = 1;
            run_ = Run::Snap;
            t_ = 0;
            if (!itself_) say(Event::PartUp, at_, true, false, plan_.parts - at_);
            return;
        }
        if (run_ != Run::Snap) return;
        t_ += dt;
        open = SnapAt(from_, t_);
        if (open > 0) return;
        if (pulled_) return Shut(!itself_, c, say);
        run_ = Run::Hand;  // home again, not taken far enough
        tries_ += from_ > kGoneBegun;
        stroke_ = 0;
    }

    Phase phase_ = Phase::Theirs;
    WeaponPlan plan_;
    Way way_[kMostParts];
    float open_[kMostParts] = {};
    bool up_[kMostParts] = {}, rose_[kMostParts] = {};  // on its way up; all the way up, or met by a hand
    int at_ = 0;
    // The part that is worked.
    float since_ = 0, wait_ = 0;  // s since it was its turn; and of those with no hand on it
    float sinceSaid_ = kFar;
    bool touch_ = false;   // the hand has it
    bool snaps_ = false;   // going home by itself
    // The rack: in the hand or at home; on to its stop; home by itself.
    enum class Run : uint8_t { Hand, On, Snap } run_ = Run::Hand;
    bool pulled_ = false;        // it was at its stop
    bool itself_ = false;        // nobody came: it goes without a hand
    float went_ = 0, speed_ = 0; // the hand's share of its way, and that a second
    float from_ = 0, t_ = 0;     // home from here, for so long
    float let_ = 0;              // s the drawn hand is not drawn to it again
    static_assert(kMostParts == 3);
    float after_[kMostParts] = {-1, -1, -1};  // s into its motion by itself, one that is done with; -1: at rest
    float offset_ = 0;     // cm: the hand's place on the way over the part's own when they met
    float low_ = kFar;     // the least far along a hand inside the zone has been
    // ... and the same straight into the gun.
    float offsetIn_ = 0, lowIn_ = kFar;
    bool straight_ = false;  // they met at its face: that measure counts
    bool leads_ = false;     // ... and is the larger one
    bool slap_ = false;      // struck
    V3 met_;                 // where the hand was then
    float lean_ = 0;         // the drawn hand: 0 on the part's own way, 1 straight over it
    float far_ = 0;        // a tap: the farthest the hand has been
    float stroke_ = 0;     // s it takes
    int tries_ = 0;        // times it was begun and let go, or let up again
    bool begun_ = false;   // a press: well on its way since the hand is on it
    bool grip_ = true;
    float slid_ = 0;       // a pull: where on the part's length the hand has it, cm along its way
    bool ours_ = false;    // a grip where the hand is now is the part's
    // The hand.
    bool have_ = false;
    V3 hand_;
    float cm_ = -1, lost_ = 0;
    // Perfect.
    bool slam_ = false, struck_ = true;
    int bonus_ = 0;
    Last last_;
};

}  // namespace rv::reload::hands
