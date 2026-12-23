#pragma once
// Holsters behind the shoulders, the live part of the hands (docs/HOLSTERS.md): both controllers into CarryFlow.h once per camera
// write, right after the arms are solved (body/Vrik.cpp), and its answer out: the Carry for the picture, the sound, the
// shots and the blade, and the grips and triggers kept from the game (input/HolsterHold.h).
//   rubiconvr_holsters.txt   next to the game's exe, read again every 250 ms; without it no weapon is stowed
// It is called by the arms, so it needs them (rubiconvr_vrik.txt `arms on`).

#include "carry/CarryTypes.h"

namespace rv::carry {

// The newest Carry, any thread, lock-free. False when off, or when none was made for a quarter of a second (a menu, the
// garage, a scene, no arms; not while the game stands still in play): both weapons are then in their hands.
bool Latest(Carry* out);

// The arms' thread, once per camera write. Also without the holsters' file while the reloads are on: then nothing is stowed,
// and only the grips that take a magazine are kept from the game.
void AfterArms(double nowSec);

// For the reload's step, which comes after ours, on the arms' thread only. `pairs`: how many squeezes of each hand were the
// reload's, thumb and grip together at a hip while a magazine is out (carry/CarryFlow.h); never set back. `behind`: the hand
// is behind a shoulder, so at no hip.
void ForReload(uint32_t pairs[kSides], bool behind[kSides]);

// Once, at the mod's start.
void Start();

}  // namespace rv::carry
