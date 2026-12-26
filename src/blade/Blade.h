#pragma once
// The energy blade in the hand, the live part (docs/BLADE.md): the weapon in the arm, its trigger and the arm as posed
// into BladeFlow.h once per camera write, right after the arms are solved (body/Vrik.cpp), and its answer out: one
// Blade for the picture, the hits, the energy and the sound, and the trigger withheld from the game (BladeInput.h).
//   rubiconvr_blade.txt   next to the game's exe, read again every 250 ms; without it nothing here runs
//   rubiconvr_sword.txt   before it: the game's own sword by its own rules (blade/Sword.h, docs/GAME-SWORD.md)
// It needs the arms (rubiconvr_vrik.txt `arms on`): the blade is in the AC's hand.

#include <cstdint>

#include "blade/BladeTypes.h"
#include "camwrite/CamMath.h"
#include "xr/HandPose.h"

namespace rv::vrik {
struct Solution;
struct SolveReport;
}  // namespace rv::vrik

namespace rv::blade {

enum class Event : uint8_t;  // BladeFlow.h: Lit, WentOut, NoPower, Swung, Hit

// The other parts, each set once, before Start (nullptr: not there). All are called on one
// thread at a time, once per camera write, nearly always the arms' thread: no waiting, no logging per call.
struct Parts {
    // The energy, at most once a camera write, only in play. `on`: the blade is lit, or is to be lit now (the first call
    // with `on` after one without is the lighting: Tuning::igniteShare). True: the energy carries it. *share: 0..1 of it
    // left, -1 not read. While the game stands still it is not called: the blade stays lit and costs nothing.
    // Without it the blade costs nothing.
    bool (*energy)(float dt, bool on, float* share) = nullptr;
    // What the energy is to cost, from the file (Tuning's drainShare, igniteShare): at each change of it, from this
    // module's own thread.
    void (*cost)(float drainShare, float igniteShare) = nullptr;
    // The hits: the Blade of this camera write, before it is published. Returns how many it has made so far (any start
    // value): what it grows by is added to Blade::hits.
    uint32_t (*hits)(const Blade& b) = nullptr;
    // The picture: the same Blade, published. A drawer that asks Latest itself needs none.
    void (*draw)(const Blade& b) = nullptr;
    // The sound: each event once, with the Blade it belongs to (WentOut: Blade::why). Also from this module's own thread
    // when the arms have stopped.
    void (*event)(Event e, const Blade& b) = nullptr;
    // Whether the arm's weapon is in the hand and has arrived (carry::Ready of the newest Carry). Without it: always.
    bool (*inHand)(int arm) = nullptr;
    // The sword's price, once at its first swing (BladeEnergy.h ChargeEnergy). Without it the sword costs nothing.
    float (*charge)(float amount, const char** why) = nullptr;
    // The blade of that arm burns in an enemy now (`rules contact`; BladeHits.h Burning): that costs more, and is felt.
    bool (*burning)(int arm) = nullptr;
};
void Use(const Parts& parts);

// The newest Blade, any thread, lock-free. False when none was made for a quarter of a second (off, no arms, a pause).
bool Latest(Blade* out);
// The numbers in force, any thread, lock-free. False: the feature is off (and *out is as it was).
bool LatestTuning(Tuning* out);

// The game's own slash with this arm's melee weapon, as if its trigger were pulled for a moment; any thread
// (BladeInput.h AskSlash says when it is refused).
bool AskSlash(int arm);

// Once, at the mod's start.
void Start();

// The arms as just solved, for AfterArms. Pointers are only good during the call.
struct ArmsNow {
    double now = 0;                              // seconds, the solve's clock
    uint64_t frame = 0;                          // the present count at the camera write
    const vrik::SolveReport* report = nullptr;
    const vrik::Solution* pose = nullptr;        // nullptr: nothing is posed this frame
    int weaponBone[kArms] = {-1, -1}, handBone[kArms] = {-1, -1}, foreBone[kArms] = {-1, -1};
    camwrite::V3 barrel[kArms], up[kArms];       // in the weapon bone's own frame, unit
    uint64_t player = 0;                         // the PlayerIns, its vtable checked this frame; 0: not read
    bool placed = false;                         // the next four are this frame's
    camwrite::V3 pos;                            // the AC's matrix: world = pos + turn * model
    stereo::Quat turn, lean;
    float yawRad = 0;                            // the view's base in the model's space
    bool flipX = false;
    uint32_t refGen = 0;                         // the head's reference: another number, another reference
    const stereo::HandsSnapshot* hands = nullptr;  // the poses the solve used; nullptr: none fresh
};
bool Wanted();                    // the file is there and says on
void AfterArms(const ArmsNow& a);  // the arms' thread, under its lock

}  // namespace rv::blade
