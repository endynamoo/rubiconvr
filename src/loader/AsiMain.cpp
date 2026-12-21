// Adapted from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
// src/loader/AsiMain.cpp at commit 088f0ed6b. M0: the log and the start-up watch only; no hooks.
#include <windows.h>

#include <string>
#include <vector>

#include "common/Log.h"
#include "common/LogFormat.h"
#include "mod_version.h"
#include "platform/StartupWatch.h"

namespace {

// The game's executable: its file name (UTF-8) and its file version ("?" when it has none).
void LogHost() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    const wchar_t* name = path;
    for (const wchar_t* p = path; *p; ++p) {
        if (*p == L'\\' || *p == L'/') name = p + 1;
    }
    char narrow[MAX_PATH * 4]{};
    WideCharToMultiByte(CP_UTF8, 0, name, -1, narrow, sizeof(narrow), nullptr, nullptr);

    std::string version = "?";
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path, &ignored);
    if (size) {
        std::vector<unsigned char> block(size);
        VS_FIXEDFILEINFO* info = nullptr;
        UINT infoSize = 0;
        if (GetFileVersionInfoW(path, 0, size, block.data()) &&
            VerQueryValueW(block.data(), L"\\", reinterpret_cast<void**>(&info), &infoSize) && info &&
            infoSize >= sizeof(VS_FIXEDFILEINFO)) {
            version = rv::logformat::FileVersion(info->dwFileVersionMS, info->dwFileVersionLS);
        }
    }
    rv::Log("loader: host %s, file version %s, process %lu", narrow, version.c_str(), GetCurrentProcessId());
}

DWORD WINAPI MainThread(LPVOID) {
    rv::LogInit();
    rv::Log("loader: rubiconvr.asi attached, version %s, commit %s", RUBICONVR_VERSION,
            RUBICONVR_COMMIT[0] ? RUBICONVR_COMMIT : "unknown");
    LogHost();
    // A start that goes quiet before the headset shows the game: one report of the threads, the
    // loader lock and the hooks' freezes. Read only; before any hook. Nothing calls MarkShown yet
    // (M0), so one report after 10 quiet seconds is expected until the watch gives up.
    rv::startupwatch::Start();
    rv::Log("loader: M0 skeleton, nothing else to start");
    return 0;
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    switch (reason) {
        case DLL_PROCESS_ATTACH:
            DisableThreadLibraryCalls(module);
            if (HANDLE thread = CreateThread(nullptr, 0, MainThread, nullptr, 0, nullptr)) {
                CloseHandle(thread);
            }
            break;
        case DLL_PROCESS_DETACH:
            rv::LogClose();
            break;
        default:
            break;
    }
    return TRUE;
}
