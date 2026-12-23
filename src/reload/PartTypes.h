#pragma once
// A weapon's own moving parts, worked by the player's hand (docs/RELOAD-PARTS.md). The owner, 2026-12-22: "make the reload
// slam the magazine in and press the expanded part on the top back down for this gun and then make a system that
// automatically builds it based off that concept."
//
// The rifle 10020100 shows the idea [seen in run68's picture, 15:15:33.9 to 15:15:35.6]: empty, its magazine falls out and
// its top cover springs up; the new magazine goes in under the barrel; the cover goes down and it fires. The game plays
// all that by itself with the weapon's own bones. Here the player does the last two, and nobody writes a table by hand:
//
//   PartWatch   (reads)   the weapon's bones through the game's own reload: which part goes where, and when
//   PartPlan    (builds)  from that the weapon's plan: the magazine's bone, then the parts to press, pull or turn, in order
//   PartHold    (writes)  keeps a part where the player has it: up until it is pressed, along the hand while it is
//   ReloadFlow  (hands)   the magazine as before, then the plan's parts one by one; loaded with the last of them
//   ReloadFeel  (senses)  the sound and the vibration of a part that springs up, is touched, and locks
//
//   PartPlain   (stands in) the same one rack for every weapon nobody has a plan of
//
// One writer each, the newest value read by the others. Without a plan at all (`slide off`) a weapon is loaded when the
// magazine is in. Pure types only.
#include <cstdint>

#include "body/BodyPose.h"
#include "reload/ReloadTypes.h"

namespace rv::reload {

// Everything here is in the WEAPON's frame: metres from its weapon bone (R_Weapon_00 / L_Weapon_00), x along the barrel,
// y up, as aim/HandRay.h and the magazine's well have it.

enum class PartKind : uint8_t {
    None,
    Press,  // slides or folds shut when pushed: a cover on top, a hatch
    Pull,   // goes out and comes back: a bolt, a charging handle. The player takes it out, it springs home
    Turn,   // swings about an axis: a drum, a lever, a break-open barrel
};

struct PartStep {
    int bone = -1;                 // in the weapon model's skeleton; -1: none (WeaponPlan::plain)
    PartKind kind = PartKind::None;
    body::Xf shut, open;           // the bone at both ends of its way
    V3 along{0, -1, 0};            // unit: the way the part goes as the player SHUTS it (Pull: as he takes it out)
    float travel = 0;              // metres from end to end
    V3 axis{0, 0, 1};              // Turn: about this, by
    float turnDeg = 0;             // ... this much from open to shut
    V3 touch;                      // where a hand meets it while it is open
    float openAt = 0, shutAt = 0;  // when the game's own reload has it open, and shut again: shares of that reload, 0 to 1
    uint64_t with = 0;             // bit b: bone b is no child of `bone` but moves as one with it (a cover's other half)
    bool tap = false;              // its way is too short for a hand to feel: the hand's arrival at `touch` shuts it
    float touchSure = 0;           // 0 to 1: how good `touch` is; without the mesh it is worked out from the bone and its way
    float startsAt = 0, closesAt = 0;  // shares too: when it begins to open (openAt: it is), and begins to shut (shutAt: it is)
    float back = 0;                // metres every shot throws it straight back along the barrel (0: it does not, or not known)
};

inline constexpr int kMostParts = 3;

struct WeaponPlan {
    bool ok = false;               // made for this very weapon; else it is reloaded as before
    uint32_t weapon = 0;           // the game's id (Ammo::weapon)
    int magazineBone = -1;         // the part that leaves and comes back (-1: not found)
    body::Xf magazineIn;           // where it sits
    V3 well;                       // where it goes in, and
    V3 into{0, 1, 0};              // ... which way: takes the well's place in reload/WellMath.h when magazineBone is known
    int parts = 0;
    PartStep part[kMostParts];     // in the order the player works them, after the magazine
    float seconds = 0;             // the game's own reload it was learned from
    uint64_t magazineWith = 0;     // bit b: bone b leaves and comes back with the magazine (its twin): one seats both
    float closesAt = 0;            // share of the reload at which the first of it all begins to close, the magazine or a part
    // A gun whose reload opens nothing: the part off the barrel's line that its shots throw straight back, its slide.
    int slideBone = -1;            // -1: none
    body::Xf slideAt;              // where it is at home
    float slideBack = 0;           // metres
    uint64_t slideWith = 0;        // as `with`
    uint64_t itsOwn = 0;           // bones the reload moves only as every shot does (a bolt that cycles): no part for the hand
    // Not learned, but said by who hands the plan out (PartSlide.h): the bones nobody works, held at home as well.
    uint64_t still = 0;
    // PartPlain.h's: nobody has learned this weapon's parts. Its one part is a made-up rack without a bone (-1): the hands have it
    // as any other, nothing is written to the game's bones, and the watch may learn from that very reload.
    bool plain = false;
};

// What the hands want of the parts now (ReloadFlow writes, PartHold reads). 1: open, 0: shut.
struct PartsWanted {
    bool hold[kArms] = {};         // false: every part is the game's
    bool magazineOut[kArms] = {};  // the weapon's own magazine is not to be seen: none is in
    float open[kArms][kMostParts] = {};
    uint32_t weapon[kArms] = {};   // ... of this weapon: a hold for another is none
    uint64_t tickMs = 0;           // older than a quarter of a second: no hold
};

}  // namespace rv::reload
