// Stands in for RubiconVR.exe where install_disk_selftest needs a launcher that really runs: it sleeps, or starts itself
// again as an install does, or is the one that was started so and says when. Built twice, so an update has two versions.
#include <windows.h>

#include <fstream>
#include <string>

#include "launcher/InstallWin.h"

extern const char kStandInVersion[];
const char kStandInVersion[] = RV_STAND_IN;

int wmain(int argc, wchar_t** argv) {
    const std::wstring word = argc > 1 ? argv[1] : L"";
    wchar_t me[2048]{};
    GetModuleFileNameW(nullptr, me, 2048);
    if (word == L"--sleep") {
        Sleep(60000);
        return 0;
    }
    if (word == L"--starter") {
        rv::install::StartAfterThis(me);
        Sleep(700);
        return 0;
    }
    if (rv::install::WaitForOld()) std::ofstream(rv::install::ParentOf(me) + L"after.txt") << GetTickCount64();
    return kStandInVersion[0] ? 0 : 1;
}
