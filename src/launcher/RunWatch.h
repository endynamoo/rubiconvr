#pragma once

// The watcher (docs/CRASH-REPORT.md): a second RubiconVR.exe (`--watch`) beside the running game, which sees from outside
// how the game ends: its exit code, how long it ran, whether pictures still came, the mod's last steps (common/Crumb.h) and
// Windows' own crash entry. It reads; it never stops, changes or looks into the game. It ends with the game.
//
// A process of its own, because the launcher's window may be closed while the game runs and `--start` returns after 15 s.

#include <windows.h>

#include <functional>
#include <string>

namespace rv::runwatch {

struct Start {
    std::wstring dataDir;      // %LOCALAPPDATA%\RubiconVR\ (ends in a backslash)
    std::wstring launcherExe;  // whom to start as the watcher; empty: this program
    std::string mod;           // "0.1.0 (abc1234)"
    bool fromWindow = false;   // after a bad end the launcher opens on its Report page
    std::function<void(const std::string&)> log;
};

// After the game's process is made (suspended), before the mod is loaded into it. Makes the memory the mod writes its steps
// into, starts the watcher and waits until it is there (3 s at most). Whatever fails, the start goes on: only the log says so.
// The watcher inherits no handle and works from System32, so it holds neither a pipe of ours nor our folder.
bool Begin(HANDLE game, DWORD pid, const Start& start);

// `--watch <pid> <created> <run> <window|start> <data folder> <mod>`: the watcher itself. Returns when the game is gone;
// `gameGone` runs then, whether or not the record could be kept.
int Watch(int argc, wchar_t** argv, const std::function<void()>& gameGone = {});

// Whether a watcher is alive for this game.
bool Watched(DWORD pid);

}  // namespace rv::runwatch
