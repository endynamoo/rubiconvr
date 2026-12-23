#pragma once
// Holsters behind the shoulders, the hands (docs/HOLSTERS.md "The hands"): from both controllers to one Carry (CarryTypes.h).
// A grip squeezed behind a shoulder puts that hand's weapon there, or takes it from there. Pure: carry_flow_selftest.
//
//   Hand, way 1    -> Holster, way 0..1   a grip at a holster that is free           Stowed when way is 1
//   Holster, way 1 -> Hand, way 0..1      a grip at the holster with this weapon     Drawn when way is 1
//   on the way     -> back                the grip once more: from where it is
//   nothing                               Refused (`sides either` only): taken, or this hand's weapon is behind the other one
//
// WHOSE GRIP IS IT. In play a grip fires that side's shoulder weapon (input/PadMap.h), and the game reads the pad at
// moments of its own, sooner than we see a press here. So the grip is taken BEFORE it is squeezed: while an open hand is behind
// its shoulder, `gripTaken` is true and a press there reaches nobody but us (input/HolsterHold.h); it is the holster's until it
// opens, wherever the hand goes. A press that was not taken beforehand is the game's until it opens, so no press does both.
//
// BEHIND THE SHOULDER nobody rests a hand and nobody aims, so being there with an open grip is enough, however long. (At the
// hips, where the holsters were until run68, it was not: relaxed arms hang there, and the grip is wanted for the shoulder
// weapons.) The game keeps the grip
//   of a hand that came there with it closed, until it opens
//   within `guard` of that hand's trigger or its shoulder weapon, and when the hand swings past faster than `slow`
// `early` (off) lets a grip close too soon: just outside and coming it waits for the hand; not coming, the game gets it one
// of our steps late.
//
// OUT OF SIGHT. Behind the shoulder a headset's cameras mostly do not see the controller (HandIn::seen), often from beside the
// head on. Its place is then only guessed, well enough for kGuess, and later not at all (docs/HAND-TRACKING.md). So a hand
// counts as there when it was seen there, when the guess gets there within kGuess, or when it was last seen going there: at its
// speed it would have been well inside within kHeading. It stays there until it is seen elsewhere, the guess leaves within kGuess
// by more than its own slide, or `lost` seconds are over. A weapon moves on a squeeze alone, never because a hand or a controller went away.
//
// AT THE HIPS are the magazines (reload/ReloadFlow.h), and there the grip is the shoulder weapon's, at once, as anywhere. One
// thing holds it back: a magazine that is OUT. It is taken with thumb AND grip, and in run65 the grip came 0.24 s before the
// thumb, with it, or 0.03 s after it. So while one is out, at a hip:
//   thumb and grip, in either order within `pair`   the reload's (Output::pairs), until it opens
//   the grip alone                                  waits `pair` for the thumb, then it is the shoulder's: held, from then on;
//                                                   already open again, the game gets a press as long as it was (Output::press)
//   a hand with a magazine                          its grip does nothing there; nor does one closed right after taking it,
//                                                   anywhere. Later, away from the hips, it fires
// Behind the shoulder the thumb means nothing, and a hand that has a magazine, or had one within `after`, moves no weapon. The
// hips part runs without the holsters' file too (Config::stows). A weapon that is not in its hand takes no magazine (Reload.cpp).
//
// WHERE THE NUMBERS COME FROM. The hips are the reload's (ReloadFlow.h's list). From Genkō (endynamoo/tsushimavr, MIT, same
// owner, src/game), tuned in the headset: way 0.2, between DrawSheathe.h turnTime 0.16 and ArrowNock.h's 0.2; guard 0.3,
// SheatheGuard.h kKatanaGuardHold (1.5 was too long in a fight); slow 450, BackSlot.h (300 refused real ones). From run69's
// trace of both hands, the pilot content with it: the place, the zone, front and keep. All six reaches come at least 7 cm into
// it, and hands at rest or aiming never do; the nearest of those, elbows bent, stayed 4 cm outside. Guesses: lost, across, band,
// kGuess, kHeading, kAwayKeep, kNearAgain.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "carry/CarryConfig.h"
#include "carry/CarryTypes.h"
#include "reload/ReloadFlow.h"

namespace rv::carry {

using camwrite::V3;
using reload::hands::Mode;

inline constexpr float kGuess = 0.5f;      // s a place guessed without cameras is still about right
inline constexpr float kSlide = 50;        // cm/s that guess may slide by itself: 37 in run68
inline constexpr float kHeading = 0.25f;   // s: a hand lost on its way would have arrived within this ...
inline constexpr float kDeep = 5;          // cm: ... and so far inside; the pilot's reaches got 7 to 18 (run69)
inline constexpr float kAwayKeep = 3.0f;   // s out of play after which both weapons are back in their hands
inline constexpr float kNearAgain = 0.3f;  // s between two Near of one hand
inline constexpr float kSmooth = 0.04f;    // s: a hand's speed is taken over about this long
inline constexpr float kLongStep = 0.1f;   // s: a longer step counts as this
inline constexpr float kBreak = 0.5f;      // s: a gap in which anything may have happened
inline constexpr float kThumbGap = 0.17f;  // s a thumb that rests may read as off (ReloadConfig.h `lift`)
inline constexpr float kPressLeast = 0.1f; // s a press handed on late lasts at least: two of the game's frames at 22 a second
// `grab reach`: a grip that closed at a hip and opened at once, the hand where it was and the eyes ahead, was a shot after all.
inline constexpr float kTap = 0.3f;        // s; the shortest real grab was 0.35, and 40 cm on its way by then
inline constexpr float kTapMoves = 8;      // cm
inline constexpr float kShortOf = 6;       // cm: a grip this close to a holster was perhaps meant for it, and is explained

enum class Grip : uint8_t { Open, Pressed, Gone };  // Pressed: as the game's pad has it; Gone: no controller answers

struct HandIn {
    bool tracked = false;  // it has a place at all
    bool seen = true;      // the headset's cameras see the controller
    // From the neck: x right, y up, z ahead of the body, cm (reload::hands::BodyFrame).
    V3 body;               // held still while it is not seen (reload/HipPlace.h): for the hips
    V3 raw;                // as the runtime has it, guessed while it is not seen: for the shoulders
    Grip grip = Grip::Gone;
    bool trigger = false;  // pulled
    bool rest = false;     // the thumbrest is touched
};
struct Input {
    Mode mode = Mode::Away;
    float dt = 0;
    float pitch = 0;       // of the player's eyes, degrees: down is less than 0
    HandIn hand[kSides];
    reload::hands::ForGrips reload;  // as of the last step; off: no reloads by hand
};

// Why a grip near a holster moved no weapon, for the log.
enum class Why : uint8_t { None, CarriedIn, Short, Firing, Fast, NoArrival, Taken, NothingHere, NoThumb, Lies, Tapped };
inline const char* WhyText(Why w) {
    switch (w) {
        case Why::CarriedIn: return "it closed before the hand got there: the shoulder weapon's until it opens";
        case Why::Short: return "just short of the holster: the shoulder weapon's";
        case Why::Firing: return "that hand is firing, or just did: the shoulder weapon's";
        case Why::Fast: return "the hand swings past: the shoulder weapon's";
        case Why::NoArrival: return "the hand did not get there: the shoulder weapon's";
        case Why::Taken: return "the other weapon is in that holster: refused";
        case Why::NothingHere: return "this hand's weapon is behind the other shoulder: refused";
        case Why::Lies: return "a magazine is wanted, but this was no reach for it: the shoulder weapon's, at once";
        case Why::Tapped: return "it opened again at once where it was, the eyes ahead: a shot, not a grab; the shoulder weapon gets it now";
        case Why::NoThumb: return "a magazine is out, but no thumb came to the grip: the shoulder weapon's, that much later";
        default: return "";
    }
}

// A hand to one shoulder's holster, cm.
inline float HolsterCm(const Config& c, V3 body, int side) {
    const float x = side == 0 ? -body.x : body.x;
    return vrik::Len(V3{x - c.out, body.y - c.up, body.z + c.back});
}
// How far it is short of having it; 0 or less: it is there. What is nearer to a hip is at the hip.
inline float ShortOfCm(const Config& c, V3 body, int side) {
    const float cm = HolsterCm(c, body, side);
    return std::max({cm - c.zone, body.z - c.front, cm - reload::hands::HipDistance(c.hips, body)});
}

struct Output {
    Carry carry;                    // `tickMs` is the caller's
    bool withhold[kWeapons] = {};   // this slot's trigger does not reach the game
    bool press[kSides] = {};        // the game is to get a press of this grip: one that waited and is over
    bool behind[kSides] = {};       // the hand is behind a shoulder, so not at a hip
    Why why = Why::None;            // this step's
    uint8_t whyHand = 0;
    float speed[kSides] = {};       // cm/s
    float lost[kSides] = {};        // s since the headset saw the controller
    float grabCm[kSides] = {}, movedCm[kSides] = {};  // reload/HipReach.h
    uint32_t pairs[kSides] = {};    // counts the squeezes that were the reload's: thumb and grip at a hip for a magazine
};

class CarryFlow {
public:
    // Both weapons in their hands, every grip the player's.
    void Reset() {
        const uint32_t events = last_.events, left = pairs_[0], right = pairs_[1];
        *this = CarryFlow{};
        last_.events = events;  // the readers count on them going up
        pairs_[0] = left;
        pairs_[1] = right;
    }

    Output Step(const Input& in, const Config& c) {
        Output out;
        const float raw = std::isfinite(in.dt) && in.dt > 0 ? in.dt : 0.0f;
        const float dt = std::min(raw, kLongStep);
        if (!c.on) {
            Reset();
            return Shown(out);
        }
        reload_ = in.reload;
        pitch_ = in.pitch;
        const bool gap = in.mode != was_ || raw > kBreak;
        was_ = in.mode;
        if (gap)
            for (HandNow& h : hand_) h.Rest();
        if (in.mode == Mode::Away) {
            // A short scene keeps them where they are; for everybody else both are in the hands meanwhile.
            away_ += raw;
            if (away_ >= kAwayKeep) Reset();
            was_ = Mode::Away;
            return Shown(out);
        }
        away_ = 0;
        if (in.mode == Mode::Paused) {
            // The menu's grips and triggers are the menu's, but for one squeezed at a holster before and still down.
            for (int i = 0; i < kSides; ++i) {
                HandNow& h = hand_[i];
                if (in.hand[i].grip == Grip::Open) h.owner = Owner::Nobody;
                else if (!Ours(h.owner) && in.hand[i].grip == Grip::Pressed) h.owner = Owner::Game;
                out.carry.gripTaken[i] = Ours(h.owner);
            }
            return Placed(out);
        }
        Fly(c, dt);
        for (int i = 0; i < kSides; ++i) {
            HandNow& h = hand_[i];
            Follow(i, in.hand[i], c, dt);
            if (in.hand[i].tracked) h.went = std::max(h.went, vrik::Len(in.hand[i].body - h.from));
            h.body = in.hand[i].body;
            Squeeze(i, in.hand[i].grip, c, dt, &out);
            out.grabCm[i] = h.reach.Cm();
            out.movedCm[i] = h.reach.Moved();
            out.carry.gripTaken[i] = h.armed || h.owner == Owner::Waiting || h.owner == Owner::Pairing || Ours(h.owner);
            out.carry.reachCm[i] = in.hand[i].tracked ? h.cm : -1.0f;
            out.press[i] = h.late > 0;
            h.late = std::max(0.0f, h.late - dt);
            out.behind[i] = h.behind;
            out.speed[i] = h.speed;
            out.lost[i] = h.lost;
        }
        for (int i = 0; i < kWeapons; ++i) out.withhold[i] = c.withhold && !(weapon_[i].Held() && weapon_[i].way >= 1.0f);
        return Placed(out);
    }

private:
    enum class Owner : uint8_t {
        Nobody,   // the grip is open
        Waiting,  // squeezed just outside a holster: nobody's yet
        Pairing,  // squeezed at a hip while a magazine is out: the thumb may be coming; also when it opened again
        Holster,
        Magazine, // the reload's: it moves no weapon and fires nothing
        Game,
    };
    static bool Ours(Owner o) { return o == Owner::Holster || o == Owner::Magazine; }  // until it opens
    enum class Deal : uint8_t { None, Stow, Draw, Taken, NothingHere };

    struct HandNow {
        reload::hands::Zone hips;  // as the reload has it
        reload::hands::HipReach reach;  // ... and so this
        V3 body, from;             // its place for the hips, now and where the magazine's grip closed
        float went = 0;            // cm, the most it was from there
        bool maybe = false;        // that grip may yet turn out a shot (kTap)
        bool behind = false;       // at the holster of `side`
        bool entered = false;      // ... since this step
        float leaves = 0;          // cm short of it at which it has left again
        bool tell = false;         // the tick is still to come
        Owner owner = Owner::Nobody;
        bool armed = false;        // the grip is open and a squeeze now is ours: the readers of the pad know already
        float waited = 0;          // s, Waiting and Pairing
        float down = 0;            // Pairing: s the grip was down ...
        bool opened = false;       // ... and it has opened since
        float late = 0;            // s the game still gets the press that was over before its wait was
        float lost = 1e9f;         // s since the headset saw it
        V3 at;                     // the last place
        float cm = 1e9f;           // to the nearer holster
        float outside = 1e9f;      // cm it is short of that one's zone; under 0: in it
        int side = 0;
        V3 going;                  // cm/s
        float speed = 0, closing = 0;  // cm/s; closing: towards the zone
        float sinceTrigger = 1e9f, sinceShoulder = 1e9f, sinceNear = 1e9f;
        bool thumbKnown = false;
        float thumbOff = 1e9f;     // s since the thumbrest was last touched

        void Rest() {
            hips.Rest();
            reach.Rest();
            maybe = false;
            behind = entered = tell = false;
            armed = false;
            late = 0;
            lost = 1e9f;
            Still();
            thumbKnown = false;
            if (owner == Owner::Waiting) owner = Owner::Game;
            if (owner == Owner::Pairing) owner = Owner::Magazine;
        }
        void Still() {
            going = {};
            speed = closing = 0;
        }
        bool Thumb() const { return thumbOff <= kThumbGap; }
        bool AtHip() const { return hips.In() && !behind; }
    };

    // ---- The weapons ---------------------------------------------------------------------------------------------

    static bool MayTake(int weapon, int hand) { return weapon == hand; }  // for now each to its own arm's hand
    int InHand(int hand) const {
        for (int i = 0; i < kWeapons; ++i)
            if (weapon_[i].Held() && weapon_[i].side == hand) return i;
        return -1;
    }
    int InHolster(int side) const {
        for (int i = 0; i < kWeapons; ++i)
            if (!weapon_[i].Held() && weapon_[i].side == side) return i;
        return -1;
    }
    Deal Ask(int hand, int side, const Config& c) const {
        if (!c.stows || (!c.cross && side != hand)) return Deal::None;
        const int here = InHolster(side);
        if (InHand(hand) >= 0) return here < 0 ? Deal::Stow : Deal::Taken;
        return here >= 0 && MayTake(here, hand) ? Deal::Draw : Deal::NothingHere;
    }

    void Send(int weapon, Place place, int side, int hand, const Config& c) {
        Weapon& w = weapon_[weapon];
        const int from = w.side;
        // Turned back on its way: from where it is.
        const bool back = w.way < 1.0f && w.place != place && w.from == side;
        w.way = back ? 1.0f - w.way : 0.0f;
        w.place = place;
        w.side = static_cast<uint8_t>(side);
        w.from = static_cast<uint8_t>(from);
        mover_[weapon] = static_cast<uint8_t>(hand);
        if (c.way <= 0) Arrive(weapon);
    }
    void Arrive(int weapon) {
        Weapon& w = weapon_[weapon];
        w.way = 1.0f;
        Say(w.Held() ? Event::Drawn : Event::Stowed, weapon, w.Held() ? w.from : w.side, mover_[weapon]);
    }
    void Fly(const Config& c, float dt) {
        for (int i = 0; i < kWeapons; ++i) {
            Weapon& w = weapon_[i];
            if (w.way >= 1.0f) continue;
            w.way += c.way > 0 ? dt / c.way : 1.0f;
            if (w.way >= 1.0f) Arrive(i);
        }
    }

    // ---- Where the hands are -------------------------------------------------------------------------------------

    void Follow(int i, const HandIn& in, const Config& c, float dt) {
        HandNow& h = hand_[i];
        h.sinceTrigger = in.trigger ? 0.0f : h.sinceTrigger + dt;
        h.sinceShoulder += dt;
        h.sinceNear += dt;
        // Down as we begin: resting there.
        h.thumbOff = in.rest ? 0.0f : h.thumbKnown ? h.thumbOff + dt : 1e9f;
        h.thumbKnown = true;
        h.hips.Step(in.tracked, reload::hands::HipDistance(c.hips, in.body), in.body.z, c.hips, dt);
        h.reach.Step(in.tracked, in.body, pitch_, c.hips, dt);

        const bool was = h.behind;
        const int side = h.side;
        if (in.tracked && in.seen) {
            const V3 at = h.at;
            const float outside = h.outside;
            See(i, in.raw, c);
            if (h.lost == 0 && dt > 0) {
                const float k = 1.0f - std::exp(-dt / kSmooth);
                h.going = h.going + ((h.at - at) * (1.0f / dt) - h.going) * k;
                h.speed += (vrik::Len(h.at - at) / dt - h.speed) * k;
                h.closing += ((outside - h.outside) / dt - h.closing) * k;
            } else if (h.lost > 0) {
                h.Still();
            }
            h.lost = 0;
            Reach(&h, c);
        } else {
            if (h.lost == 0 && !h.behind && h.speed <= c.slow && Heading(h, c)) {
                h.behind = true;
                h.leaves = std::max(0.0f, h.outside) + c.keep;  // it is still short of it, and so may the guess be
            }
            h.Still();
            h.lost += dt;
            if (in.tracked && h.lost <= kGuess) {
                See(i, in.raw, c);
                Reach(&h, c, kSlide * h.lost);
            }
            if (h.lost > c.lost) h.behind = false;
        }
        if (!c.stows) h.behind = false;
        h.entered = h.behind && (!was || side != h.side);
        if (h.entered) h.tell = true;
        if (!h.behind) h.tell = false;
    }
    void See(int i, V3 body, const Config& c) {
        HandNow& h = hand_[i];
        // Its own shoulder, unless it is well across; and back again well before the middle.
        const float over = i == 0 ? body.x : -body.x;
        h.side = over > (h.side == i ? c.across : c.across / 2) ? 1 - i : i;
        h.at = body;
        h.cm = HolsterCm(c, body, h.side);
        h.outside = ShortOfCm(c, body, h.side);
    }
    // `slack`: cm its place may be wrong.
    static void Reach(HandNow* h, const Config& c, float slack = 0) {
        if (h->outside <= 0) {
            h->behind = true;
            h->leaves = c.keep;
        } else if (h->outside > h->leaves + slack) {
            h->behind = false;
        }
    }
    // Lost on its way: would it have got there, going on as it was last seen?
    static bool Heading(const HandNow& h, const Config& c) {
        for (float t = 0.05f; t <= kHeading + 0.01f; t += 0.05f)
            if (ShortOfCm(c, h.at + h.going * t, h.side) <= -kDeep) return true;
        return false;
    }
    // Only for `early`: a hand outside that may be on its way.
    static bool Around(const HandNow& h, const Config& c) { return c.early > 0 && !h.behind && h.lost <= kGuess && h.outside <= c.band; }

    // ---- The reload's part ---------------------------------------------------------------------------------------

    // A weapon's magazine is out and the hand is at a hip: thumb and grip are for the next one. Not while it fires missiles there.
    // With the grip alone (`take grip`) only for the other arm's gun: this arm's own is brought onto the magazine, and
    // reload/ReloadFlow.h keeps that grip itself. And only of a hand that reaches for it: one that lies near the hip is the
    // shoulder weapon's (reload/HipReach.h).
    bool Reaches(const Config& c) const { return reload_.gripOnly && c.hips.reaches; }
    bool Wanted(int i, const HandNow& h, const Config& c) const {
        const bool out = Reaches(c) ? reload_.wants[1 - i] : reload_.gripOnly ? reload_.out[1 - i] : reload_.out[0] || reload_.out[1];
        return reload_.on && out && (Reaches(c) ? h.reach.For() && !h.behind : h.AtHip()) && h.speed <= c.slow && h.sinceShoulder >= c.guard;
    }
    // This hand has a magazine: at a hip and behind the shoulder its grip does nothing, elsewhere only one that closes right after
    // the magazine was taken, as part of holding it. A hand that just had one moves no weapon.
    bool Holds(int i, const HandNow& h) const {
        if (!reload_.on) return false;
        if (reload_.held[i] <= 0) return h.AtHip() || h.behind || reload_.took[i] < reload_.after;
        return h.behind && reload_.held[i] < reload_.after;
    }
    void Pair(int i, const Config& c) {
        HandNow& h = hand_[i];
        h.owner = Owner::Magazine;
        ++pairs_[i];
        h.maybe = Reaches(c) && h.reach.Looks() < 0.5f;
        h.from = h.body;
        h.went = h.down = 0;
    }
    // The magazine's grip opens: the game gets the press if it was one of the shoulder weapon's, as long as it was.
    void Tapped(int i, Output* out) {
        HandNow& h = hand_[i];
        if (h.owner != Owner::Magazine || !h.maybe) return;
        h.maybe = false;
        if (h.down > kTap || h.went > kTapMoves) return;
        h.late = std::max(h.down, kPressLeast);
        h.sinceShoulder = 0;
        Note(Why::Tapped, i, out);
    }
    // A squeeze that waits for its thumb.
    void Pairing(int i, Grip grip, const Config& c, float dt, Output* out) {
        HandNow& h = hand_[i];
        h.waited += dt;
        const bool again = h.opened && grip == Grip::Pressed;  // tapped twice: that is not for a magazine
        if (grip == Grip::Open) h.opened = true;
        else h.down = h.waited;
        if (h.Thumb() && (reload_.out[0] || reload_.out[1])) {
            Pair(i, c);
        } else if (Holds(i, h)) {
            h.owner = Owner::Magazine;
        } else if (again || h.waited >= reload_.pair || !reload_.on) {
            h.owner = Owner::Game;
            h.sinceShoulder = 0;
            if (grip == Grip::Open) h.late = std::max(h.down, kPressLeast);
            Note(Why::NoThumb, i, out);
        }
    }

    // ---- The grips -----------------------------------------------------------------------------------------------

    static bool Puts(Deal d) { return d == Deal::Stow || d == Deal::Taken; }
    bool Firing(int i, const HandNow& h, Deal deal, const Config& c) const {
        // A weapon with its magazine out fires nothing, however its trigger is held.
        return Puts(deal) && (h.sinceShoulder < c.guard || (h.sinceTrigger < c.guard && !reload_.out[i]));
    }
    void Do(int i, Deal deal, int side, const Config& c, Output* out) {
        hand_[i].owner = Owner::Holster;
        switch (deal) {
            case Deal::Stow: Send(InHand(i), Place::Holster, side, i, c); break;
            case Deal::Draw: Send(InHolster(side), Place::Hand, i, i, c); break;
            default:
                Note(deal == Deal::Taken ? Why::Taken : Why::NothingHere, i, out);
                Say(Event::Refused, i, side, i);
                break;
        }
    }

    void Squeeze(int i, Grip grip, const Config& c, float dt, Output* out) {
        HandNow& h = hand_[i];
        const bool wasArmed = h.armed;
        h.armed = false;
        if (grip == Grip::Gone) {  // it reads open, but may still be down: nothing begins and nothing ends
            if (h.owner == Owner::Waiting) h.owner = Owner::Game;
            if (h.owner == Owner::Pairing) h.owner = Owner::Magazine;
            return;
        }
        if (h.owner == Owner::Pairing) {
            Pairing(i, grip, c, dt, out);  // also when it opened again: a tap is a squeeze
            if (h.owner == Owner::Pairing || grip != Grip::Open) return;
        }
        const Deal deal = Ask(i, h.side, c);
        const bool firing = Firing(i, h, deal, c);
        if (grip == Grip::Open) {
            Tapped(i, out);
            h.owner = Owner::Nobody;
            h.armed = (deal != Deal::None && !firing && (h.behind || Around(h, c))) || Wanted(i, h, c) || Holds(i, h);
            if (h.tell && h.armed && h.sinceNear >= kNearAgain) {
                h.tell = false;
                if (c.hint && (deal == Deal::Draw || deal == Deal::Stow)) {
                    h.sinceNear = 0;
                    Say(Event::Near, i, h.side, i);
                }
            }
            return;
        }
        if (h.owner == Owner::Nobody) {
            if (!wasArmed) {
                h.owner = Owner::Game;
                h.sinceShoulder = 0;
                if (deal != Deal::None && h.outside <= kShortOf) Note(h.behind && firing ? Why::Firing : Why::Short, i, out);
                else if (Reaches(c) && reload_.on && reload_.wants[1 - i] && h.AtHip() && !h.reach.For()) Note(Why::Lies, i, out);
                return;
            }
            if (Holds(i, h)) {
                h.owner = Owner::Magazine;
                return;
            }
            if (Wanted(i, h, c)) {
                if (h.Thumb()) {
                    Pair(i, c);
                } else {
                    h.owner = Owner::Pairing;
                    h.waited = h.down = 0;
                    h.opened = false;
                }
                return;
            }
            h.owner = Owner::Waiting;
            h.waited = 0;
        } else if (h.owner == Owner::Waiting) {
            h.waited += dt;
        } else {
            h.down += dt;
            if (h.owner == Owner::Game) {
                h.sinceShoulder = 0;  // it fires the shoulder weapon
                if (h.entered && deal != Deal::None) Note(Why::CarriedIn, i, out);
            }
            return;
        }
        if (!h.behind) {
            const float left = c.early - h.waited;
            if (left > 0 && h.outside <= h.closing * left) return;
            h.owner = Owner::Game;
            h.sinceShoulder = 0;
            if (c.early > 0) Note(Why::NoArrival, i, out);
            return;
        }
        // Behind the shoulder. What a hand with a weapon in it does there by accident is the game's.
        if (deal == Deal::None || firing || (Puts(deal) && h.speed > c.slow)) {
            h.owner = Owner::Game;
            h.sinceShoulder = 0;
            if (deal != Deal::None) Note(firing ? Why::Firing : Why::Fast, i, out);
            return;
        }
        Do(i, deal, h.side, c, out);
    }

    static void Note(Why w, int hand, Output* out) {
        out->why = w;
        out->whyHand = static_cast<uint8_t>(hand);
    }

    // ---- What goes out ---------------------------------------------------------------------------------------------

    struct Said {
        Event event = Event::None;
        uint8_t weapon = 0, side = 0, hand = 0;
    };
    void Say(Event e, int weapon, int side, int hand) {
        if (queued_ < kQueue) queue_[queued_++] = {e, static_cast<uint8_t>(weapon), static_cast<uint8_t>(side), static_cast<uint8_t>(hand)};
    }
    // One event a step, in the order they happened, so a reader that keeps up sees each.
    Output Shown(Output& out) {
        if (queued_ > 0) {
            last_.event = queue_[0].event;
            last_.eventWeapon = queue_[0].weapon;
            last_.eventSide = queue_[0].side;
            last_.eventHand = queue_[0].hand;
            ++last_.events;
            for (int i = 1; i < queued_; ++i) queue_[i - 1] = queue_[i];
            --queued_;
        }
        out.carry.event = last_.event;
        out.carry.eventWeapon = last_.eventWeapon;
        out.carry.eventSide = last_.eventSide;
        out.carry.eventHand = last_.eventHand;
        out.carry.events = last_.events;
        for (int i = 0; i < kSides; ++i) out.pairs[i] = pairs_[i];
        return out;
    }
    Output Placed(Output& out) {
        for (int i = 0; i < kWeapons; ++i) out.carry.weapon[i] = weapon_[i];
        return Shown(out);
    }

    static constexpr int kQueue = 8;
    Mode was_ = Mode::Away;
    float away_ = 0, pitch_ = 0;
    HandNow hand_[kSides];
    Weapon weapon_[kWeapons] = {{Place::Hand, 0, 1.0f, 0}, {Place::Hand, 1, 1.0f, 1}};
    uint8_t mover_[kWeapons] = {0, 1};
    Said queue_[kQueue];
    int queued_ = 0;
    Carry last_;  // the newest event only
    reload::hands::ForGrips reload_;
    uint32_t pairs_[kSides] = {};
};

}  // namespace rv::carry
