#pragma once
// Holsters at the hips, the hands (docs/HOLSTERS.md "The hands"): from both controllers to one Carry (CarryTypes.h).
// A grip squeezed at a hip puts that hand's weapon there, or takes it from there. Pure: carry_flow_selftest.
//
//   Hand, way 1    -> Holster, way 0..1   a grip at a hip whose holster is free      Stowed when way is 1
//   Holster, way 1 -> Hand, way 0..1      a grip at the hip that holds this weapon   Drawn when way is 1
//   on the way     -> back                the grip once more: from where it is
//   nothing                               Refused: that holster is taken, or this hand's weapon is at the other hip
//
// WHOSE GRIP IS IT. In play a grip fires that side's shoulder weapon (input/PadMap.h), and the game reads the pad at
// moments of its own, sooner than we see a press here. So the grip is taken BEFORE it is squeezed: once a hand has COME to
// a hip with its grip open, `gripTaken` is true and a press there reaches nobody but us (input/HolsterHold.h); it is the
// holster's until it opens, wherever the hand goes. A press that was not taken beforehand is the game's until it opens, so
// no press ever does both.
//
// COMING, not being there. Hands that hold the guns rest 35 to 45 cm from the hips (run64), as near as a reach for them
// gets. What differs is the movement. A hand has come when, with its grip open, it
//   enters the zone from outside, or gets `nearer` cm closer to the hip inside it
// and that holds for `stay` seconds, begun again by each `nearer` cm more, until it is `nearer` cm further off than it got.
// An empty hand right at the hip (kAtHip, where no gun is held at rest) may wait there as long as it likes. The tick (Near) says so: tick, then the grip is the holster's; no tick, the
// shoulder's. A hand whose squeeze at the hip has just opened counts as having come. The game keeps the grip
//   of a hand that was already there, or came with the grip closed
//   within `guard` of that hand's trigger or its shoulder weapon, and when the hand swings past faster than `slow`
// `early` (off) lets a grip close too soon: just outside and coming it waits for the hand; not coming, the game gets it one
// of our steps late.
//
// TRACKING. The hips are where a headset's cameras lose the hands. A hand not tracked is where it was: for `kLostHand` its
// grip still counts there. A weapon moves on a squeeze alone, never because a hand or a controller went away.
//
// WITH THE RELOADS (reload/ReloadFlow.h), at the same hips: the thumb takes magazines, the grip moves weapons, and
// neither looks at the other. A hand may do both, in any order or at once. Only a weapon that is not in its hand takes no
// magazine (reload/Reload.cpp).
//
// WHERE THE NUMBERS COME FROM. The hip is the magazines' (ReloadFlow.h's list), its zone 45, 30 and 12 from run64. From
// Genkō (endynamoo/tsushimavr, MIT, same owner, src/game), tuned in the headset: way 0.2, between DrawSheathe.h turnTime
// 0.16 and ArrowNock.h's 0.2; guard 0.3, SheatheGuard.h kKatanaGuardHold (1.5 was too long in a fight); slow 450,
// BackSlot.h (300 refused real ones). Guesses: stay, nearer, across, band, kLostHand, kAwayKeep, kNearAgain.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "carry/CarryConfig.h"
#include "carry/CarryTypes.h"
#include "reload/ReloadFlow.h"

namespace rv::carry {

using camwrite::V3;
using reload::hands::Mode;

inline constexpr float kLostHand = 1.0f;   // s a hand that is not tracked still counts as where it was
inline constexpr float kAwayKeep = 3.0f;   // s out of play after which both weapons are back in their hands
inline constexpr float kAtHip = 26;        // cm: the magazines' zone
inline constexpr float kNearAgain = 0.3f;  // s between two Near of one hand
inline constexpr float kSmooth = 0.04f;    // s: a hand's speed is taken over about this long
inline constexpr float kLongStep = 0.1f;   // s: a longer step counts as this
inline constexpr float kBreak = 0.5f;      // s: a gap in which anything may have happened

enum class Grip : uint8_t { Open, Pressed, Gone };  // Pressed: as the game's pad has it; Gone: no controller answers

struct HandIn {
    bool tracked = false;
    V3 body;               // from the neck: x right, y up, z ahead of the body, cm (reload::hands::BodyFrame)
    Grip grip = Grip::Gone;
    bool trigger = false;  // pulled
};
struct Input {
    Mode mode = Mode::Away;
    float dt = 0;
    HandIn hand[kSides];
};

// Why a grip near a hip moved no weapon, for the log.
enum class Why : uint8_t { None, CarriedIn, Stayed, Firing, Fast, NoArrival, Taken, NothingHere };
inline const char* WhyText(Why w) {
    switch (w) {
        case Why::CarriedIn: return "it came down elsewhere: the shoulder weapon's until it opens";
        case Why::Stayed: return "the hand did not just come here with an open grip: the shoulder weapon's (nearer, or away and back)";
        case Why::Firing: return "that hand is firing, or just did: the shoulder weapon's";
        case Why::Fast: return "the hand swings past: the shoulder weapon's";
        case Why::NoArrival: return "outside the hip's reach: the shoulder weapon's";
        case Why::Taken: return "the other weapon is in that holster: refused";
        case Why::NothingHere: return "this hand's weapon is at the other hip: refused";
        default: return "";
    }
}

// A hand to one hip, cm.
inline float HipCm(const Config& c, V3 body, int hip) {
    // Past the body's middle the hip is that much further off, not nearer again.
    const float x = hip == 0 ? -body.x : body.x;
    const V3 d{x - c.place.hipOut, body.y + reload::hands::HipDown(c.place), body.z + c.place.hipBack};
    return vrik::Len(d);
}

struct Output {
    Carry carry;                    // `tickMs` is the caller's
    bool withhold[kWeapons] = {};   // this slot's trigger does not reach the game
    Why why = Why::None;            // this step's
    uint8_t whyHand = 0;
    float speed[kSides] = {};       // cm/s
};

class CarryFlow {
public:
    // Both weapons in their hands, every grip the player's.
    void Reset() {
        const uint32_t events = last_.events;
        *this = CarryFlow{};
        last_.events = events;  // the readers count on it going up
    }

    Output Step(const Input& in, const Config& c) {
        Output out;
        const float raw = std::isfinite(in.dt) && in.dt > 0 ? in.dt : 0.0f;
        const float dt = std::min(raw, kLongStep);
        if (!c.on) {
            Reset();
            return Shown(out);
        }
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
            // The menu's grips and triggers are the menu's, but for one squeezed at a hip before and still down.
            for (int i = 0; i < kSides; ++i) {
                HandNow& h = hand_[i];
                if (in.hand[i].grip == Grip::Open) h.owner = Owner::Nobody;
                else if (h.owner != Owner::Holster && in.hand[i].grip == Grip::Pressed) h.owner = Owner::Game;
                out.carry.gripTaken[i] = h.owner == Owner::Holster;
            }
            return Placed(out);
        }
        Fly(c, dt);
        for (int i = 0; i < kSides; ++i) {
            Follow(i, in.hand[i], c, dt);
            Squeeze(i, in.hand[i].grip, c, dt, &out);
            const HandNow& h = hand_[i];
            out.carry.gripTaken[i] = h.armed || h.owner == Owner::Waiting || h.owner == Owner::Holster;
            out.carry.reachCm[i] = in.hand[i].tracked ? h.cm : -1.0f;
            out.speed[i] = h.speed;
        }
        for (int i = 0; i < kWeapons; ++i) out.withhold[i] = c.withhold && !(weapon_[i].Held() && weapon_[i].way >= 1.0f);
        return Placed(out);
    }

private:
    enum class Owner : uint8_t {
        Nobody,   // the grip is open
        Waiting,  // squeezed just outside a hip: nobody's yet
        Holster,
        Game,
    };
    enum class Deal : uint8_t { None, Stow, Draw, Taken, NothingHere };

    struct HandNow {
        reload::hands::Zone zone;
        bool came = false;      // ... with an open grip, and has not left since
        float since = 0;        // s since it came, or came nearer
        float mark = -1;        // cm it has to be `nearer` than, to have come again; under 0: none yet
        float low = 0;          // cm it got to since it came
        bool tell = false;      // the tick is still to come
        bool shut = false, carried = false, tellCarried = false;  // the grip is closed; the hand came with it so
        Owner owner = Owner::Nobody;
        bool armed = false;     // the grip is open and a squeeze now is ours: the readers of the pad know already
        float waited = 0;
        float lost = 1e9f;      // s since it was tracked
        V3 at;                  // the last place
        float cm = 1e9f;        // to the nearer hip
        float outside = 1e9f;   // cm it is short of that hip's zone; under 0: in it
        int hip = 0;
        float speed = 0, closing = 0;  // cm/s; closing: towards the zone
        float sinceTrigger = 1e9f, sinceNear = 1e9f;

        void Rest() {
            zone.Rest();
            Gone();
            mark = -1;
            shut = false;
            armed = false;
            lost = 1e9f;
            speed = closing = 0;
            if (owner == Owner::Waiting) owner = Owner::Game;
        }
        void Come(bool again) {
            tell = tell || !again;
            came = true;
            since = 0;
            mark = low = cm;
        }
        void Gone() { came = tell = false; }
    };

    // ---- The weapons ---------------------------------------------------------------------------------------------

    static bool MayTake(int weapon, int hand) { return weapon == hand; }  // for now each to its own arm's hand
    int InHand(int hand) const {
        for (int i = 0; i < kWeapons; ++i)
            if (weapon_[i].Held() && weapon_[i].side == hand) return i;
        return -1;
    }
    int InHolster(int hip) const {
        for (int i = 0; i < kWeapons; ++i)
            if (!weapon_[i].Held() && weapon_[i].side == hip) return i;
        return -1;
    }
    Deal Ask(int hand, int hip, const Config& c) const {
        if (!c.cross && hip != hand) return Deal::None;
        const int here = InHolster(hip);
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

    // ---- The hands -----------------------------------------------------------------------------------------------

    void Follow(int i, const HandIn& in, const Config& c, float dt) {
        HandNow& h = hand_[i];
        h.sinceTrigger = in.trigger ? 0.0f : h.sinceTrigger + dt;
        h.sinceNear += dt;
        if (in.tracked) {
            // Its own hip, unless it is well across; and back again well before the middle.
            const float over = i == 0 ? in.body.x : -in.body.x;
            const int hip = over > (h.hip == i ? c.across : c.across / 2) ? 1 - i : i;
            const float cm = HipCm(c, in.body, hip);
            const float outside = std::max(cm - c.place.zone, in.body.z - c.place.front);
            if (h.lost == 0 && dt > 0) {
                const float k = 1.0f - std::exp(-dt / kSmooth);
                h.speed += (vrik::Len(in.body - h.at) / dt - h.speed) * k;
                h.closing += ((h.outside - outside) / dt - h.closing) * k;
            } else if (h.lost > 0) {
                h.speed = h.closing = 0;
            }
            h.lost = 0;
            h.at = in.body;
            h.cm = cm;
            h.outside = outside;
            if (hip != h.hip) {  // it has to come to each hip; half of `nearer` is done, for it is almost there
                h.Gone();
                h.mark = cm + c.nearer / 2;
            }
            h.hip = hip;
        } else {
            h.lost += dt;
            h.speed = h.closing = 0;
        }
        h.zone.Step(in.tracked, h.cm, h.at.z, c.place, dt);
        Come(&h, in, Ask(i, h.hip, c), c, dt);
    }

    // Has the hand come to the hip, or is it only there?
    static void Come(HandNow* now, const HandIn& in, Deal deal, const Config& c, float dt) {
        HandNow& h = *now;
        h.since += dt;
        if (!h.zone.In()) h.Gone();
        if (!in.tracked) return;
        if (h.came) {
            h.low = std::min(h.low, h.cm);
            if (h.cm > h.low + c.nearer) {
                h.Gone();
                h.mark = h.cm;
            }
        }
        const bool open = in.grip == Grip::Open;
        if (h.mark < 0 || open == h.shut) h.mark = h.cm;  // what it did with a closed grip is not coming
        h.shut = !open;
        if (open) h.carried = false;
        const bool comes = h.zone.Came() || (h.zone.In() && h.outside <= 0 && h.cm <= h.mark - c.nearer);
        if (comes && open) h.Come(Fresh(h, deal, c));
        else if (comes && !h.carried && h.owner == Owner::Game) h.carried = h.tellCarried = true;
        if (comes) h.mark = h.cm;
        else if (!open || !Fresh(h, deal, c)) h.mark = std::max(h.mark, h.cm);
    }
    static bool Fresh(const HandNow& h, Deal deal, const Config& c) {
        return h.came && (h.since <= c.stay || (!Puts(deal) && h.cm <= kAtHip));
    }
    static bool Puts(Deal d) { return d == Deal::Stow || d == Deal::Taken; }

    bool Here(const HandNow& h) const { return h.zone.In() && h.lost <= kLostHand; }
    // Only for `early`: a hand outside that may be on its way.
    static bool Around(const HandNow& h, const Config& c) {
        return c.early > 0 && !h.zone.In() && h.lost <= kLostHand && h.outside <= c.band;
    }

    void Squeeze(int i, Grip grip, const Config& c, float dt, Output* out) {
        HandNow& h = hand_[i];
        const bool wasArmed = h.armed;
        h.armed = false;
        const Deal deal = Ask(i, h.hip, c);
        if (grip == Grip::Gone) {  // it reads open, but may still be down: nothing begins and nothing ends
            if (h.owner == Owner::Waiting) h.owner = Owner::Game;
            return;
        }
        const bool firing = Puts(deal) && h.sinceTrigger < c.guard;
        if (grip == Grip::Open) {
            if (h.owner == Owner::Holster && Here(h) && h.outside <= 0) h.Come(true);  // what it did there, it may undo
            h.owner = Owner::Nobody;
            const bool here = Here(h) && Fresh(h, deal, c);
            h.armed = deal != Deal::None && !firing && (here || Around(h, c));
            if (h.tell && here && h.armed && h.sinceNear >= kNearAgain) {
                h.tell = false;
                if (c.hint && (deal == Deal::Draw || deal == Deal::Stow)) {
                    h.sinceNear = 0;
                    Say(Event::Near, i, h.hip, i);
                }
            }
            return;
        }
        if (h.owner == Owner::Nobody) {
            if (!wasArmed) {
                h.owner = Owner::Game;
                h.sinceTrigger = 0;
                if (Here(h) && deal != Deal::None) Note(firing ? Why::Firing : Why::Stayed, i, out);
                return;
            }
            h.owner = Owner::Waiting;
            h.waited = 0;
        } else if (h.owner == Owner::Waiting) {
            h.waited += dt;
        } else {
            if (h.owner == Owner::Game) {
                h.sinceTrigger = 0;  // it fires the shoulder weapon
                if (h.tellCarried) Note(Why::CarriedIn, i, out);
                h.tellCarried = false;
            }
            return;
        }
        if (!Here(h)) {
            const float left = c.early - h.waited;
            if (left > 0 && h.outside <= h.closing * left) return;
            h.owner = Owner::Game;
            Note(Why::NoArrival, i, out);
            return;
        }
        // At the hip. What a hand with a weapon in it does there by accident is the game's.
        if (deal == Deal::None || firing || (Puts(deal) && h.speed > c.slow)) {
            h.owner = Owner::Game;
            if (deal != Deal::None) Note(firing ? Why::Firing : Why::Fast, i, out);
            return;
        }
        h.owner = Owner::Holster;
        switch (deal) {
            case Deal::Stow: Send(InHand(i), Place::Holster, h.hip, i, c); break;
            case Deal::Draw: Send(InHolster(h.hip), Place::Hand, i, i, c); break;
            default:
                Note(deal == Deal::Taken ? Why::Taken : Why::NothingHere, i, out);
                Say(Event::Refused, i, h.hip, i);
                break;
        }
    }

    static void Note(Why w, int hand, Output* out) {
        out->why = w;
        out->whyHand = static_cast<uint8_t>(hand);
    }

    // ---- What goes out ---------------------------------------------------------------------------------------------

    struct Said {
        Event event = Event::None;
        uint8_t weapon = 0, hip = 0, hand = 0;
    };
    void Say(Event e, int weapon, int hip, int hand) {
        if (queued_ < kQueue) queue_[queued_++] = {e, static_cast<uint8_t>(weapon), static_cast<uint8_t>(hip), static_cast<uint8_t>(hand)};
    }
    // One event a step, in the order they happened, so a reader that keeps up sees each.
    Output Shown(Output& out) {
        if (queued_ > 0) {
            last_.event = queue_[0].event;
            last_.eventWeapon = queue_[0].weapon;
            last_.eventSide = queue_[0].hip;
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
        return out;
    }
    Output Placed(Output& out) {
        for (int i = 0; i < kWeapons; ++i) out.carry.weapon[i] = weapon_[i];
        return Shown(out);
    }

    static constexpr int kQueue = 8;
    Mode was_ = Mode::Away;
    float away_ = 0;
    HandNow hand_[kSides];
    Weapon weapon_[kWeapons] = {{Place::Hand, 0, 1.0f, 0}, {Place::Hand, 1, 1.0f, 1}};
    uint8_t mover_[kWeapons] = {0, 1};
    Said queue_[kQueue];
    int queued_ = 0;
    Carry last_;  // the newest event only
};

}  // namespace rv::carry
