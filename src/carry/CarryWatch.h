#pragma once
// What there is to hear of the holsters (docs/HOLSTERS.md "Sound and feel"): the newest Carry in, once a turn of the
// player's thread; out, each event once. Pure: carry_sound_selftest.
//
// The clunk belongs to the weapon's arrival: a weapon that starts on its way (its place changed, `way` under 1) is heard
// leaving, and Stowed or Drawn, which come as `way` reaches 1, are heard at once. An event that is early all the same
// waits for the weapon (0.7 s at most). Without any way, a draw is one whole sound.
//   Near      Near, at most twice a second for a holster
//   Stowed    [Pull] Seat
//   Drawn     Release [Arrive]
//   Refused   Refused
#include <cstdint>

#include "carry/CarrySynth.h"
#include "carry/CarryTypes.h"

namespace rv::carry {

inline constexpr uint64_t kStaleMs = 250, kForgetMs = 1000;

// Fields the hands' part adds to the contract (feat/holster-hands): without them the side stands for them.
template <class C>
uint8_t EventHand(const C& c) {
    if constexpr (requires { c.eventHand; }) return c.eventHand & 1;
    else return c.eventSide & 1;
}
template <class W>
uint8_t Leaves(const W& w) {  // a weapon on its way to a hand: the holster it leaves
    if constexpr (requires { w.from; }) return w.from & 1;
    else return w.side & 1;
}

struct Heard {
    struct One {
        synth::Cue cue = synth::Cue::Count;
        uint8_t side = 0;
        bool holster = true;  // behind the shoulder, else at the hand
        uint8_t weapon = 0;
        uint8_t hand = 0;     // the hand that does it, or that the weapon flies to
    };
    static constexpr int kMost = 6;
    One one[kMost];
    int count = 0;
    bool felt = false;       // `event` is new: the hand feels it (carry/CarryFeel.h) ...
    Event event = Event::None;
    uint8_t hand = 0;        // ... this hand
    bool endPull = false;    // the magnet's sound ends: arrived, or turned back
    void Say(synth::Cue c, uint8_t side, bool holster, uint8_t weapon, uint8_t hand) {
        if (count < kMost) one[count++] = {c, side, holster, weapon, hand};
    }
    int Count(synth::Cue c) const {
        int n = 0;
        for (int i = 0; i < count; ++i) n += one[i].cue == c;
        return n;
    }
};

class CarryWatch {
public:
    Heard Step(const Carry* c, uint64_t now, bool playing) {
        Heard h;
        const bool fresh = c && playing && (now <= c->tickMs || now - c->tickMs <= kStaleMs);
        if (!playing) known_ = false;
        if (!fresh) return h;
        if (!known_ || now - seenAt_ > kForgetMs) {
            last_ = *c;
            for (Move& m : move_) m = Move{};
            known_ = true;
        }
        seenAt_ = now;

        for (uint8_t i = 0; i < kWeapons; ++i) {
            const Weapon& w = c->weapon[i];
            Move& m = move_[i];
            if (w.place != last_.weapon[i].place) {
                if (m.waits == Event::Stowed || m.pulls) h.endPull = true;  // turned back on its way
                m = Move{};
                if (w.way < 1.0f) {
                    m.heardAt = now;
                    m.pulls = w.place == Place::Holster;
                    if (m.pulls) h.Say(synth::Cue::Pull, w.side & 1, true, i, Leaves(w));
                    else h.Say(synth::Cue::Release, Leaves(w), true, i, w.side & 1);
                }
            }
        }
        if (c->events != last_.events && c->event != Event::None) {
            const uint8_t side = c->eventSide & 1, hand = EventHand(*c), i = c->eventWeapon < kWeapons ? c->eventWeapon : 0;
            Move& m = move_[i];
            const bool moves = c->weapon[i].way < 1.0f;
            const bool heard = m.heardAt && now - m.heardAt < 1200;  // it was heard leaving
            bool feel = true;
            switch (c->event) {
                case Event::Near:
                    feel = now - nearAt_[side] >= 500 || !nearAt_[side];
                    if (feel) {
                        h.Say(synth::Cue::Near, side, true, i, hand);
                        nearAt_[side] = now;
                    }
                    break;
                case Event::Refused: h.Say(synth::Cue::Refused, side, true, i, hand); break;
                case Event::Stowed:
                case Event::Drawn:
                    if (moves) {
                        m.waits = c->event;
                        m.since = now;
                        m.side = side;
                        m.hand = hand;
                        feel = false;  // with the clunk
                    } else {
                        Arrived(&h, &m, c->event, side, hand, i, heard);
                    }
                    break;
                default: feel = false; break;
            }
            if (feel) {
                h.felt = true;
                h.event = c->event;
                h.hand = hand;
            }
        }
        for (uint8_t i = 0; i < kWeapons; ++i) {
            Move& m = move_[i];
            if (m.waits == Event::None || (c->weapon[i].way < 1.0f && now - m.since < 700)) continue;
            const Event e = m.waits;
            h.felt = true;
            h.event = e;
            h.hand = m.hand;
            Arrived(&h, &m, e, m.side, m.hand, i, m.heardAt != 0);
        }
        last_ = *c;
        return h;
    }

    // Something may still come of what was seen.
    bool Waiting() const { return move_[0].waits != Event::None || move_[1].waits != Event::None; }

private:
    struct Move {
        Event waits = Event::None;  // the event whose sound comes when the weapon does
        uint64_t since = 0, heardAt = 0;
        uint8_t side = 0, hand = 0;
        bool pulls = false;         // the magnet's sound runs
    };
    static void Arrived(Heard* h, Move* m, Event e, uint8_t side, uint8_t hand, uint8_t weapon, bool heard) {
        if (e == Event::Stowed) {
            h->endPull = h->endPull || m->pulls;
            h->Say(synth::Cue::Seat, side, true, weapon, hand);
        } else {
            h->Say(heard ? synth::Cue::Arrive : synth::Cue::Release, heard ? hand : side, !heard, weapon, hand);
        }
        *m = Move{};
    }
    Carry last_;
    Move move_[kWeapons];
    bool known_ = false;
    uint64_t seenAt_ = 0, nearAt_[kSides] = {};
};

}  // namespace rv::carry
