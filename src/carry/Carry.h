#pragma once
// Holsters at the hips, the live part of the hands (docs/HOLSTERS.md): both controllers into CarryFlow.h once per camera
// write, right after the arms are solved (body/Vrik.cpp), and its answer out: the Carry for the picture, the sound, the
// shots and the blade, and the grips and triggers kept from the game (input/HolsterHold.h).
//   rubiconvr_holsters.txt   next to the game's exe, read again every 250 ms; without it nothing here runs
// It is called by the arms, so it needs them (rubiconvr_vrik.txt `arms on`).

#include "carry/CarryTypes.h"

namespace rv::carry {

// The newest Carry, any thread, lock-free. False when off, or when none was made for a quarter of a second (a menu, the
// garage, a scene, no arms; not while the game stands still in play): both weapons are then in their hands.
bool Latest(Carry* out);

// The arms' thread, once per camera write.
void AfterArms(double nowSec);

// Once, at the mod's start.
void Start();

}  // namespace rv::carry
