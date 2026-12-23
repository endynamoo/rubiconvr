#pragma once

// What Windows says about this PC and the game, for Preflight.h and for a report. Everything here only reads: the registry,
// files' first bytes and names, the list of running programs. Nothing is started or written, nothing leaves the PC, and no
// serial number, address, account or computer name is asked for.

#include <string>
#include <vector>

#include "launcher/Install.h"
#include "launcher/Preflight.h"
#include "launcher/SystemInfo.h"

namespace rv::sysinfo {

// Windows, processor, memory, graphics cards, the headset's program, programs that draw over games: a name and a line each.
Lines Collect();

// "C:\Users\name", for WithoutName().
std::wstring ProfileFolder();

std::vector<std::wstring> Programs();  // the running programs' file names

}  // namespace rv::sysinfo

namespace rv::preflight {

struct Places {
    std::wstring launcher;  // this launcher's folder
    std::wstring game;      // the folder of the game's exe; empty: not found
    std::wstring data;      // %LOCALAPPDATA%\RubiconVR\ .
    std::wstring saves;     // %APPDATA%\ArmoredCore6\ .
};

Runtime FindRuntime();
std::optional<Build> ReadGameBuild(const std::wstring& exe);

// Every fact but the mod's files (Verify, slower) and the headset's answer (seconds): well under a tenth of a second.
void Gather(install::Files& files, const Places& at, Facts* f);

// Only what may change from one moment to the next: which programs run.
void GatherPrograms(Facts* f);

}  // namespace rv::preflight
