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
//   Pull   grabbed with the grip, taken out, let go: it springs home. Not all the way out: it springs home too, and waits
//   Turn   as a press, along the arc the touched place goes
//   tap    a way too short to feel: shut as the hand arrives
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
inline constexpr float kHomeward = 0.06f;    // s for a pulled part to spring home
inline constexpr float kAllOut = 0.85f;      // a pulled part this far out is out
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
    // `u`: the game's metres for one of the player's cm.
    Way(const PartStep& s, float u, float zone) {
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
    }

    // The place a hand meets the part at, this share of the way along.
    V3 At(float share) const {
        if (kind != PartKind::Turn) return from + along * (length * share);
        const float a = turn_ * share;
        return pivot_ + e0_ * (radius_ * std::cos(a)) + e1_ * (radius_ * std::sin(a));
    }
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
    // The grip of the hand near a part that is to be pulled is the part's, not the shoulder weapon's.
    bool WantsGrip() const {
        return Working() && way_[at_].kind == PartKind::Pull && !way_[at_].tap && (touch_ || (have_ && cm_ <= way_[at_].catches * 1.5f));
    }
    // How long the game's own reload is, for the clock.
    float Seconds() const { return std::isfinite(plan_.seconds) ? std::clamp(plan_.seconds, 0.0f, kMostSeconds) : 0.0f; }

    static bool Good(const WeaponPlan* p, uint32_t weapon) {
        return p && p->ok && p->weapon == weapon && p->parts >= 1 && p->parts <= kMostParts;
    }

    void Forget() { *this = PartWork{}; }

    // The weapon is empty, its magazine out.
    void Begin(const WeaponPlan& p, float u, float zone) {
        Forget();
        plan_ = p;
        for (int k = 0; k < plan_.parts; ++k) way_[k] = Way(plan_.part[k], u, zone);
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
    // How the newest part was shut: s of its way, s since it was its turn, times it was begun before.
    struct Last {
        float stroke = 0, since = 0;
        int tries = 0;
    };
    const Last& last() const { return last_; }

    // Everything home at once, by itself: the quick reload, a weapon put away, the word taken back. The weapon is loaded.
    template <class Say>
    void ShutAll(const Config& c, Say&& say) {
        while (Working()) Shut(false, c, say);
    }
    void LoseHand() {
        have_ = touch_ = false;
        low_ = kFar;
    }

    // `since`: s since the magazine flew out.
    template <class Say>
    void Step(const PartHandIn& in, float since, float dt, const Config& c, Say&& say) {
        if (phase_ == Phase::Theirs || phase_ == Phase::Done) return;
        for (int k = std::max(at_, 0); k < plan_.parts; ++k) {
            if (way_[k].kind == PartKind::Pull) continue;  // at home until it is taken out
            if (!up_[k] && (Working() || since >= UpAt(k))) {
                up_[k] = true;
                say(Event::PartUp, k, false, false, plan_.parts - std::max(at_, 0));
            }
            if (up_[k] && !(k == at_ && (touch_ || snaps_ || Rests()))) Rise(k, dt);
        }
        if (!Working()) return;
        since_ += dt;
        if (!touch_) wait_ += dt;
        sinceSaid_ += dt;
        const int was = at_;
        if (way_[at_].kind == PartKind::Pull && !way_[at_].tap) PullStep(in, dt, c, say);
        else PressStep(in, dt, c, say);
        if (at_ != was || !Working()) return;
        if (!snaps_ && (wait_ >= c.partsWait || since_ >= 3 * c.partsWait)) ShutAll(c, say);
    }

    // Where the AC's hand is drawn to, cm in the weapon's frame, and how much of the way (0: it is the player's).
    float Draw(V3* to) const {
        if (!Working() || !have_) return 0;
        const Way& w = way_[at_];
        if (w.kind == PartKind::Pull || w.tap) {
            const V3 place = w.At(w.kind == PartKind::Pull ? open_[at_] : 1.0f - open_[at_]);
            *to = place;
            if (touch_ || snaps_) return 1;
            return cm_ < w.catches ? kOverIt * (1.0f - std::max(cm_ - kPalm, 0.0f) / w.catches) : 0.0f;
        }
        const Spot s = w.Of(hand_);
        const float d = (1.0f - open_[at_]) * w.length, x = s.x + kPalm;
        *to = hand_ + (s.on - hand_) * kOverIt;
        if (touch_ || snaps_) {
            *to = *to + s.along * (d - x);  // its palm on the part, however far the player's own has gone
            return 1;
        }
        if (x > d || x < d - kReachOut || s.off > w.catches) return 0;
        return 1.0f - (d - x) / kReachOut;
    }

private:
    static constexpr float kFar = 1e6f;

    float UpAt(int k) const {
        const float at = plan_.part[k].openAt;
        return std::isfinite(at) && at > 0 && Seconds() > 0 ? std::min(at, 1.0f) * Seconds() : kUpLate;
    }
    // Quick at first, softly into its end.
    void Rise(int k, float dt) {
        open_[k] = std::min(1.0f, open_[k] + dt / kSpring * (1.6f - open_[k]));
        rose_[k] = rose_[k] || open_[k] >= 1.0f;
    }
    // Left past the middle, it stays; on its first way up it does not.
    bool Rests() const { return Working() && rose_[at_] && open_[at_] <= 1.0f - kStays; }

    void Next() {
        since_ = wait_ = 0;
        sinceSaid_ = kFar;
        touch_ = snaps_ = pulled_ = begun_ = false;
        stroke_ = far_ = lost_ = 0;
        tries_ = 0;
        low_ = kFar;
    }

    template <class Say>
    void Shut(bool byHand, const Config& c, Say&& say) {
        const float most = way_[at_].kind == PartKind::Pull ? 2 * kStroke : kStroke;
        struck_ = struck_ && byHand && tries_ == 0 && stroke_ <= most && since_ <= c.perfectParts;
        last_ = {stroke_, since_, tries_};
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
        touch_ = begun_ = false;
        low_ = kFar;
    }

    // Reads the hand; false: it is not there this step (a part under it stays as it is for a moment).
    bool Hand(const PartHandIn& in, float dt, V3* was, bool* hadIt) {
        *hadIt = have_;
        *was = hand_;
        if (!in.seen || !vrik::Finite(in.at)) {
            have_ = false;
            low_ = kFar;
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
            const Spot s = w.Of(hand_);
            const float x = s.x + kPalm, d = depth * w.length;
            if (!touch_ && had && dt > 0) {
                const Spot b = w.Of(was);
                const float bx = b.x + kPalm;
                if (bx < d && x >= d) {  // through its face: where it was then counts, however fast it goes on
                    const float f = (d - bx) / std::max(x - bx, 1e-4f);
                    if (b.off + (s.off - b.off) * f <= w.catches) {
                        offset_ = 0;
                        Touch(say);
                    }
                } else if (s.off <= w.catches && x >= d && x <= d + kDeep + w.length) {
                    if (low_ >= kFar || x < low_) low_ = x;
                    if (low_ <= d + kDeep && x - low_ >= kMeant) {
                        offset_ = low_ - d;
                        Touch(say);
                    }
                } else {
                    low_ = kFar;
                }
            }
            if (touch_) {
                const float pushed = (x - offset_) / std::max(w.length, 1e-3f);
                if (pushed > depth) depth = std::min(pushed, 1.0f);
                else if (depth < kStays) depth = std::max({pushed, 0.0f, depth - dt / kSpring});
                open_[at_] = 1.0f - depth;
                stroke_ = depth > kGoneBegun ? stroke_ + dt : 0.0f;
                if (begun_ && depth < 0.5f * kGoneBegun) ++tries_, begun_ = false;  // up again, the hand still on it
                begun_ = begun_ || depth > kGoneBegun;
                if (depth >= kSnaps) snaps_ = true;
                else if (s.off > w.catches + kBeside || x - offset_ < depth * w.length - kLoose) LetGo();
            }
        }
        if (!snaps_) return;
        open_[at_] = std::max(0.0f, open_[at_] - dt / kLock);
        if (open_[at_] <= 0) Shut(true, c, say);
    }

    template <class Say>
    void PullStep(const PartHandIn& in, float dt, const Config& c, Say&& say) {
        const Way& w = way_[at_];
        V3 was;
        bool had = false;
        const bool here = Hand(in, dt, &was, &had);
        if (here) {
            cm_ = vrik::Len(hand_ - w.At(open_[at_]));
            const Spot s = w.Of(hand_);
            if (!touch_ && in.grip && !grip_ && cm_ <= w.catches) {
                offset_ = s.x - open_[at_] * w.length;
                Touch(say);
            }
            if (touch_) {
                open_[at_] = std::clamp((s.x - offset_) / w.length, 0.0f, 1.0f);
                if (open_[at_] >= kAllOut && !pulled_) {
                    pulled_ = true;
                    say(Event::PartUp, at_, true, false, plan_.parts - at_);
                }
                if (!in.grip || s.off > w.catches + 2 * kBeside) touch_ = false;  // `tries_` counts at home
            }
            grip_ = in.grip;
        }
        if (open_[at_] > kGoneBegun) stroke_ += dt;
        if (touch_) return;  // at home it says what became of it
        const bool wasOut = open_[at_] > 0;
        open_[at_] = std::max(0.0f, open_[at_] - dt / kHomeward);
        if (open_[at_] > 0 || !wasOut) return;
        if (pulled_) return Shut(true, c, say);
        ++tries_;  // home again, not taken all the way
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
    bool pulled_ = false;  // a Pull: it was all the way out
    float offset_ = 0;     // cm: the hand's place on the way over the part's own when they met
    float low_ = kFar;     // the least far along a hand inside the zone has been
    float far_ = 0;        // a tap: the farthest the hand has been
    float stroke_ = 0;     // s it takes
    int tries_ = 0;        // times it was begun and let go, or let up again
    bool begun_ = false;   // a press: well on its way since the hand is on it
    bool grip_ = true;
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
