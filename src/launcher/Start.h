#pragma once

// What the launcher's pages need of Launcher.cpp: finding the game and the headset, the resolution's percentage, the
// game's graphics settings put back, and the start itself. The code is Launcher.cpp's, as `--start` runs it.

#include <sal.h>

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "launcher/GameResolution.h"

namespace rv::start {

// --- Text and files ---
std::string Utf8(const std::wstring& text);
std::wstring Wide(const std::string& text);
bool Exists(const std::wstring& path);
std::string ReadText(const std::wstring& path);                             // empty when missing or over 16 MB
bool WriteWhole(const std::wstring& path, const std::string& bytes);        // never a half-written file
void Log(_Printf_format_string_ const char* fmt, ...);                                             // %LOCALAPPDATA%\RubiconVR\launcher.log
void StopLog();                                                             // after an uninstall: nothing writes it again

std::wstring ExeDir();   // the launcher's own folder, with its backslash
std::wstring DataDir();  // %LOCALAPPDATA%\RubiconVR\ (empty when Windows does not tell)

// --- The game and what runs ---
struct Game {
    std::wstring dir;  // ...\Game\ (ends in a slash); empty when not found
    std::wstring exe;  // dir + armoredcore6.exe
    size_t librariesSearched = 0;
};
Game FindGame();  // Steam's libraries; else launcher.ini's game_dir, the folder the player chose
std::vector<std::wstring> RunningPrograms();
bool GameRunning();

// --- The headset ---
struct Headset {
    bool found = false;
    std::string runtime;  // "VirtualDesktopXR 1.0.10"
    std::string system;   // the runtime's name for the headset
    int eyeWidth = 0, eyeHeight = 0, maxWidth = 0, maxHeight = 0;
    std::wstring why;  // when !found, for the player
};
Headset ProbeHeadset(unsigned long seconds);  // waits up to `seconds`: never on the window's thread
std::wstring HeadsetLine(const Headset& h, int percent);
void ReadRenderSizeSwitch(const std::wstring& gameDir);  // which mode HeadsetLine and the start reckon with

// --- The resolution's percentage (launcher.ini "scale") and the game's graphics settings ---
extern std::atomic<int> g_scale;  // read from launcher.ini at the start of the program
bool SaveScale(int percent);      // writes it there; does not set g_scale
std::vector<std::wstring> GraphicsBackups();  // oldest first; the first is from before Rubicon Eyes
std::wstring RestoreGraphics();   // puts that first one back; the sentence for the player

void PutBackGraphics();           // the player's own values back after the game; nothing while it runs or when nothing is ours

// --- The start ---
// Said when the game has never run on this PC, so has no settings file to write to.
inline constexpr wchar_t kFirstTime[] =
    L"The first time, the game picks its own resolution. From the next start on, it is set for your headset.";
struct Outcome {
    bool started = false;  // the game runs with the mod (a dry run: would)
    std::wstring message;  // for the player
};
using Status = std::function<void(const std::wstring&)>;
Outcome StartInVr(bool dryRun, const Status& status);  // about 20 s: never on the window's thread

}  // namespace rv::start
