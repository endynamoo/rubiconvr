#pragma once

// Adapted from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
// src/common/Log.h at commit 088f0ed6b.

#include <sal.h>
#include <windows.h>

namespace rv {

// Opens rubiconvr.log next to the game's executable (the earlier ones rotated to .1 ... .10).
void LogInit();
void LogClose();
// The format is checked against its arguments by /analyze (tools/check_formats.ps1): in Genkō a %s
// given a number crashed the game.
void Log(_Printf_format_string_ const char* fmt, ...);
void LogFlush();
// GetTickCount64 of the newest Log line (0: none yet), for the start-up watch (StartupWatch.h).
unsigned long long LogLastTick();
// For a crash or hang report: appends lines (each ending in "\n") through a handle of its own,
// without the log's lock or the C runtime's, which a stopped thread may hold.
void LogRaw(const char* text, size_t length);

}  // namespace rv
