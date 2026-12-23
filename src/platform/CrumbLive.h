#pragma once

// The breadcrumb at work in the mod (common/Crumb.h, docs/CRASH-REPORT.md).

#include <cstdint>

namespace rv::crumb {

// The launcher's shared memory for this process ("Local\RubiconVR_crumb_<pid>"), if it made one. Right after LogInit, before any
// other thread logs. Without it the mod writes into memory of its own.
void Attach();

// A frame begins, now (the game's Present).
void FrameNow();

// A thread that looks twice a second: the game's window, a refused close, and, when no frame came for 2 s, where the
// frame stands and whether the graphics card gave up (one line in the log each time). Reads only.
void StartWatch();

}  // namespace rv::crumb
