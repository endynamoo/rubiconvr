#pragma once
// Manual reloads: what the parts hand each other (docs/RELOAD.md). The owner, 2026-12-22: "grab a magazine with the
// thumbrest of either hand even if it's occupied to reload, it should be magnetic like our animations we did for
// Genko on the bow and finishers".
//
//   WeaponAmmo   (game side)  what each arm's weapon has in its magazine; starts, holds off and ends a reload
//   ReloadFlow   (hands)      the thumbrest, the magazine in the hand, the magnet, the events
//   MagazineView (picture)    where a weapon's magazine well is; draws the magazine in both eyes
//   ReloadSound               one sound for each event
//
// One writer each, the newest value read by the others. Places are the game's world: metres, y up. Pure types only.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "camwrite/CamMath.h"

namespace rv::reload {

using camwrite::V3;

enum class Arm : int { Left = 0, Right = 1 };
inline constexpr int kArms = 2;
inline constexpr Arm Other(Arm a) { return a == Arm::Left ? Arm::Right : Arm::Left; }

// How a weapon takes ammunition: only Magazine is reloaded by hand. All others are the game's from first to last: what heats or
// recharges, a blade, a shield, and Single as well, which is empty after every shot (shotguns, bazookas, grenade launchers): a
// shell from the hip each time would be work and no fight. Their reload is never held, their trigger never kept from the game.
enum class Feed : uint8_t { Unknown, None, Magazine, Single, Heat, Melee };
inline constexpr bool ByHand(Feed f) { return f == Feed::Magazine; }

struct Ammo {
    bool ok = false;         // read this frame
    Feed feed = Feed::Unknown;
    uint32_t weapon = 0;     // the weapon's id in the game's data (what a magazine looks and sounds like)
    int inMagazine = 0, magazineSize = 0, reserve = 0;
    bool reloading = false;  // the game's own reload runs
    float left = 0, total = 0;  // its seconds
};

// The rounds a perfect reload brings over the magazine's size: `share` of it, rounded up, out of what the reserve has left
// once the magazine is full. Never from nothing, and none for a weapon that takes one shell at a time.
inline int BonusRounds(const Ammo& a, float share) {
    if (a.feed != Feed::Magazine || a.magazineSize <= 1 || !(share > 0)) return 0;
    const int most = static_cast<int>(std::ceil(static_cast<float>(a.magazineSize) * share - 0.001f));
    return std::clamp(a.reserve - std::max(0, a.magazineSize - a.inMagazine), 0, most);
}

// A place with a direction: `x`, `y`, `z` are its axes. For a well, z is the way the magazine goes IN.
struct Place {
    bool ok = false;
    V3 pos, x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};
};

enum class Stage : uint8_t {
    Idle,
    InHand,    // the magazine is in the hand
    Magnet,    // near the well: the magazine leaves the hand's line for the well's
    Seating,   // on the well's line, going in
    Parts,     // the magazine is in; the weapon's own parts are still to be shut (reload/PartTypes.h)
};

// PartUp, PartTouched, PartShut: a part of the weapon springs open, is met by a hand, locks home (Flow::part says which).
// From Perfect on: how one of them is heard and felt (ReloadFeel.h HeardAs), never Flow::event.
enum class Event : uint8_t {
    None, Grabbed, NothingLeft, OldOut, MagnetOn, MagnetOff, Seated, Dropped, DryFire, PartUp, PartTouched, PartShut,
    Perfect,      // Seated, slammed in, and the weapon is loaded with it
    Halfway,      // the magazine is in, or a part is shut, and a part is still up: not loaded yet
    HalfwaySlam,  // ... the magazine slammed in
    PerfectEnd,   // the last part struck shut after a slammed magazine
    StillOpen,    // the trigger pulled with the magazine in and a part still up
    Count
};

// What the hands decided for one frame.
struct Flow {
    Stage stage = Stage::Idle;
    Arm hand = Arm::Left;       // the hand with the magazine; the weapon is the other arm's (WeaponOf)
    bool own = false;           // the quick reload: `hand` brought its own weapon to the hip, and that is where it goes in
    Place magazine;             // where to draw it
    float pull = 0;             // 0..1: how far the hand is drawn to the well (the arm's goal, as Genko's finishers do)
    Place pullTo;               // where to
    bool withhold[kArms] = {};  // this arm's trigger does not reach the game
    uint32_t eventSeq = 0;      // counts events; `event` is the newest
    Event event = Event::None;
    // The arm whose weapon `event` is about. Usually the one across from `hand`; not when a weapon runs empty or fires
    // dry while its own hand carries the other's magazine.
    Arm eventWeapon = Arm::Right;
    bool thrown = false;        // OldOut: thrown out on purpose, with rounds in it: the game is still to take it out
    bool perfect = false;       // Seated: slammed in; the last PartShut: that, and every part struck shut in one quick go
    int part = -1;              // the plan's part the hand works; in the step of an event, the one that is about (DryFire: the
                                // part still open when the magazine is in; -1: the weapon is simply empty)
    int bonus = 0;              // ... and the rounds over the magazine's size that brings, out of the reserve
    // Seated and PartShut: how many of the weapon's parts are still to be shut after it. 0: the weapon is loaded by this
    // event, and the game is told (weaponammo::AskOf). A weapon without a plan: always 0.
    int partsLeft = 0;
    // PartShut: a hand did it, the one across from `eventWeapon`; false: it went by itself (the quick reload, `parts_wait`).
    bool byHand = false;
};

// The event that loads its weapon: the magazine in, and its last part shut (without a plan it has none).
inline constexpr bool Loads(const Flow& f) { return (f.event == Event::Seated || f.event == Event::PartShut) && f.partsLeft == 0; }

// The arm whose weapon the magazine is for.
inline constexpr Arm WeaponOf(const Flow& f) { return f.own ? f.hand : Other(f.hand); }

}  // namespace rv::reload
