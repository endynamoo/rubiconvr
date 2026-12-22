#pragma once
// Manual reloads, the live part of the hands (docs/RELOAD.md "The hands"): the controllers and both weapons into
// ReloadFlow.h once per camera write, right after the arms are solved (body/Vrik.cpp), and its answer out: the Flow for
// the picture, the sound and the game side, the vibrations, the withheld trigger, the hand's pull to the well.
//   rubiconvr_reload.txt   next to the game's exe, read again every 250 ms; without it nothing here runs
// It needs the arms (rubiconvr_vrik.txt `arms on`): the magazine is in the AC's hand.

#include "reload/HipRack.h"
#include "reload/PartTypes.h"
#include "reload/ReloadTypes.h"
#include "xr/StereoPose.h"

namespace rv::vrik {
struct HandGoal;
struct SolveReport;
}  // namespace rv::vrik

namespace rv::reload {

// The AC's model in the world as the arms were placed this frame: world = pos + turn * model.
struct Carrier {
    V3 pos;
    stereo::Quat turn;
};

// The other parts, each set once at the start (before the first sortie; nullptr: not there). All are called on the
// arms' thread, once per camera write: no waiting, no logging per call.
struct Parts {
    bool (*ammo)(Arm arm, Ammo* out) = nullptr;
    // From `ac`, not from a place read at another moment: at 85 m/s a frame is 0.7 m.
    bool (*well)(Arm arm, const Carrier& ac, Place* out) = nullptr;
    // Every event once (Flow holds only the newest), with both weapons as the GAME has them (never `sim`'s made-up rounds;
    // not ok: not read).
    void (*event)(const Flow& flow, const Ammo ammo[kArms]) = nullptr;
    // Whether somebody takes a magazine out of this arm's weapon when an OldOut says so (Flow::thrown).
    bool (*ejects)(Arm arm) = nullptr;
};
void Use(const Parts& parts);

// The weapon's own parts (docs/RELOAD-PARTS.md), each set once at the start; without one of them every weapon is reloaded
// as before: loaded when its magazine is in. Called on the arms' thread, once per camera write: no lock, no waiting.
struct PartSources {
    // The weapon bone of this arm in the world, as WellOf has the well: its own axes, turned as they are (a left gun's upper
    // side is -y), which is the frame of every plan.
    bool (*gun)(Arm arm, const Carrier& ac, Place* out) = nullptr;
    // The plan of the weapon `weapon` in this arm. False: none yet.
    bool (*plan)(Arm arm, uint32_t weapon, WeaponPlan* out) = nullptr;
    // Whether this weapon's next reload is to run by itself, because its parts can be learned from no other. Any thread.
    bool (*free)(Arm arm, uint32_t weapon) = nullptr;
};
void Use(const PartSources& parts);

// ... as asked by whoever holds the game's reload: then it is not held, and no magazine is asked of the hands. Any thread.
// Never with `parts off` or `learn off`.
bool RunsFree(Arm arm, uint32_t weapon);

// What the hands want of the parts, any thread, lock-free: made once per camera write while a weapon has a plan. False when
// none was made for a quarter of a second (`parts off`, no plan, no arms, a menu that stops the camera).
bool LatestParts(PartsWanted* out);

// The newest Flow, any thread, lock-free. False when none was made for a quarter of a second (off, a menu, no arms).
bool LatestFlow(Flow* out);

// The magazines at the hips, for the picture (HipRack.h); as LatestFlow, and of the same step.
bool LatestRacks(Racks* out);

// Once, at the mod's start.
void Start();

namespace hands {
struct ForGrips;
struct Config;
// What the holsters must know of the reload before they take a grip (carry/Carry.cpp, ReloadFlow.h), as of the last step,
// and this part's words. The arms' thread only. False: the reload is off, or has not stepped for a quarter of a second.
bool Grips(ForGrips* out, Config* words);

// The arms' two calls (body/Vrik.cpp, VrikFrame.h), on their thread under their lock.
void PullGoal(int side, vrik::HandGoal* goal);              // the hand's goal, before the arm is solved for it
void AfterArms(double nowSec, const vrik::SolveReport& r);  // both arms solved
}  // namespace hands

}  // namespace rv::reload
