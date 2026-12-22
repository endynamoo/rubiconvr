#pragma once

// Holsters behind the shoulders (docs/HOLSTERS.md): what the parts of the feature tell each other. They were at the hips until
// run68, where relaxed arms want the grip for the shoulder weapons. Plain data, no Windows or game code.
//
//   the hands   (carry/Carry.cpp)       decide where each weapon is, and publish a Carry once per camera write
//   the picture (carry/CarryPose.h)     puts the weapon's bones where Carry says, and opens the empty hand
//   the sound   (carry/CarrySound.cpp)  plays each event once
//   the blade   (blade/)                is off while its weapon is not in a hand
//
// The grip behind a shoulder stows or draws; anywhere else it fires the shoulder weapon as before. The thumbrest at a hip
// takes a magazine (reload/), and thumb and grip together do that too while a magazine is out (carry/CarryFlow.h). Without
// rubiconvr_holsters.txt no weapon is ever stowed: both are in their hands.

#include <cstdint>

namespace rv::carry {

inline constexpr int kWeapons = 2;  // the game's arm slots: 0 the left arm's weapon, 1 the right arm's
inline constexpr int kSides = 2;    // 0 left, 1 right: a hand or a shoulder

enum class Place : uint8_t { Hand, Holster };

// One weapon. It is on its way (the magnet) while `way` is under 1: from where it was to `place` and `side`.
struct Weapon {
    Place place = Place::Hand;
    uint8_t side = 0;       // which hand, or behind which shoulder; the first version keeps a weapon to its own arm's hand
    float way = 1.0f;       // 0..1, even in time: whoever draws it eases it (evenly from both ends: it may turn back)
    uint8_t from = 0;       // while `way` is under 1, the side it comes from: a hand's (to a holster) or a holster's (to a hand)
    bool Held() const { return place == Place::Hand; }
};

enum class Event : uint8_t {
    None,
    Near,     // a hand came into a holster's reach with something to do there (a tick in the hand)
    Stowed,   // a weapon is in its holster: `way` came to 1 (it began when `way` left 1)
    Drawn,    // a weapon is in the hand, the same way
    Refused,  // nothing to draw, or the holster is taken
};

// The newest state, whole, once per camera write.
struct Carry {
    uint64_t tickMs = 0;
    Weapon weapon[kWeapons] = {{Place::Hand, 0, 1.0f}, {Place::Hand, 1, 1.0f}};
    bool gripTaken[kSides] = {};  // this hand's grip belongs to a holster now: not to the shoulder weapon
    float reachCm[kSides] = {-1.0f, -1.0f};  // the hand to its nearer holster; -1: not tracked
    Event event = Event::None;    // the newest one, and which it was
    uint8_t eventWeapon = 0, eventSide = 0;  // ... weapon and holster
    uint8_t eventHand = 0;        // the hand that did it (the weapon's own arm's, for now)
    uint32_t events = 0;          // counts every event, one a write: a reader that sees it change has a new one
};

// True: the weapon can fire (it is in a hand and has arrived).
inline bool Ready(const Carry& c, int weapon) {
    return weapon >= 0 && weapon < kWeapons && c.weapon[weapon].Held() && c.weapon[weapon].way >= 1.0f;
}

}  // namespace rv::carry
