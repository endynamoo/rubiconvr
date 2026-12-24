#pragma once

// A real gamepad, for those who play without motion controls (docs/GAMEPAD.md; launcher.ini: `motion.mode=off`).
//
// The game cannot see one by itself here: it asks Steam Input for its controller, Steam knows of none when the launcher starts the game, and we say
// there is one, the VR controllers' (input/InputHooks.cpp). From then on it never asks XInput. So we read the pad, and xr/XrInput.cpp lays it over the
// VR pad each headset frame: every part of the mod that looks at the sticks (the auto-turn, the boost, the lock) sees the same one as the game.
//
// Only with motion controls off: some headset software shows its controllers as a gamepad too, and each press would come twice, B as X among them.
//
// A thread of its own reads it: asking for a pad that is not there takes Windows a millisecond, too long for the headset's thread or the game's.

#include "input/PadMap.h"

namespace rv::realpad {

// Reads slot 0..3. False: no pad there.
using Reader = bool (*)(unsigned slot, padmap::XPad* out);

void Start(Reader read);
void Stop();

// Motion controls are off, as of the last quarter of a second. Any thread.
bool Off();
// The pad as it is now; at rest when there is none, or while motion controls are on. Any thread.
padmap::XPad Now();

}  // namespace rv::realpad
