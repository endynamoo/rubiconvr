#pragma once

// A real gamepad, or flight sticks (input/StickMap.h), for those who play without motion controls (docs/GAMEPAD.md; launcher.ini: `motion.mode=off`,
// `motion.with=gamepad`, `sticks` or `keyboard`). Keyboard and mouse the game reads by itself: nothing is read here then.
//
// The game cannot see a pad by itself here: it asks Steam Input for its controller, Steam knows of none when the launcher starts the game, and we say
// there is one, the VR controllers' (input/InputHooks.cpp). From then on it never asks XInput. So we read the pad, and xr/XrInput.cpp lays it over the
// VR pad each headset frame: every part of the mod that looks at the sticks (the auto-turn, the boost, the lock) sees the same one as the game.
//
// Only with motion controls off: some headset software shows its controllers as a gamepad too, and each press would come twice, B as X among them.
//
// A thread of its own reads it: asking for a pad that is not there takes Windows a millisecond, too long for the headset's thread or the game's.

#include "common/ShippedSwitches.h"
#include "input/PadMap.h"

namespace rv::realpad {

// Reads slot 0..3. False: no pad there.
using Reader = bool (*)(unsigned slot, padmap::XPad* out);

void Start(Reader read);
void Stop();

// What the player plays with, as of the last quarter of a second. Any thread.
switches::With Plays();
inline bool Off() { return Plays() != switches::With::Motion; }  // without motion controls
// The pad as it is now; at rest when there is none, or while motion controls are on. Any thread.
padmap::XPad Now();

}  // namespace rv::realpad
