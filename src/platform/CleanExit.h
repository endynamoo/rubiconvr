#pragma once

// The mod's exit (docs/EXIT.md): the threads stop and the headset's session ends BEFORE the game's process is
// torn down. A hook on kernel32's ExitProcess (Windows' own DLL, never the game's exe) holds the game's last
// call until they have, at most 3 s; the window's messages (platform/BackgroundFocus.cpp) begin it earlier. The
// phases and the waits are pure: common/Exiting.h.

#include <cstdint>

#include "common/Exiting.h"

namespace rv::cleanexit {

// From the loader's thread, once the VR screen has started (flat, nothing is hooked). False: no hook; the
// window's end is then where the threads are waited for.
bool Start(const exiting::WaitLimits& limits = {});

// From the game's window procedure, before the game sees the message.
void OnClose();       // WM_CLOSE
void OnWindowGone();  // WM_DESTROY

// Sleeps `ms`, less when the mod is leaving. For a thread whose pause is longer than its loop's exit may take.
void Pause(uint32_t ms);

}  // namespace rv::cleanexit
