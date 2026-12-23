#pragma once

// The tester's report (docs/CRASH-REPORT.md): one zip in %LOCALAPPDATA%\RubiconVR\reports, made when the player asks for it and
// sent by nobody but the player. Every text in it passes the cleaner (launcher/Scrub.h). No window code: ReportPage.cpp shows it.

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace rv::report {

struct Folders {
    std::wstring data;      // %LOCALAPPDATA%\RubiconVR\ (each ends in a backslash)
    std::wstring game;      // the folder of the game's exe; empty: not found
    std::wstring launcher;  // RubiconVR.exe's
};

struct LastRun {
    bool any = false;       // there is a record
    bool running = false;
    bool bad = false;       // it ended as it should not: worth a report
    bool reported = false;  // a report was made since
    std::wstring says;      // "The game crashed after 12 minutes."
    std::wstring when;      // "2026-12-22 18:58:17"
};
LastRun ReadLastRun(const std::wstring& dataDir);  // two small files: quick

struct Item {
    std::wstring name;  // in the zip
    std::wstring what;  // for the player: what it is
    uint64_t bytes = 0;
};
struct Made {
    bool ok = false;
    std::wstring zip, folder;  // the file, and where it lies
    std::wstring why;          // when !ok, for the player
    std::vector<Item> items;
    std::wstring summary;      // report.txt, as it is in the zip
};
using Lines = std::vector<std::pair<std::wstring, std::wstring>>;  // "Graphics card", "..." (launcher/SystemInfo.h)
// About a second: never on the window's thread. `system`: what the caller knows of the PC, for the summary.
Made Make(const Folders& folders, const Lines& system = {});

// The form in the browser. The address says nothing about the player: no version, no card, no name.
const wchar_t* FormAddress(bool crashed);

// RubiconVR.exe's own word, looked at first in wWinMain: `--watch` (launcher/RunWatch.h). True: done, end with `exitCode`.
// It also notes whether `--start` is there: then a bad end opens no window. `gameGone` runs in the watcher once the game's
// process is gone (the launcher puts the player's own graphics settings back there).
bool ReportWords(int argc, wchar_t** argv, int& exitCode, const std::function<void()>& gameGone = {});
bool StartedFromWindow();
bool KnowsWords();  // ReportWords was asked: without it a second RubiconVR.exe would open a window, not watch

}  // namespace rv::report
