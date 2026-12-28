#pragma once

// The guard every hook of M1 goes through: the game ships Arxan anti-tamper
// (docs/RESEARCH-AC6.md 2), so nothing inside armoredcore6.exe is hooked or patched. A target (a
// function or a vtable slot) inside the game's own image is refused and logged. Pure (no Windows
// code): hook_target_selftest.

#include <cstddef>
#include <cstdint>

namespace rv::hooktarget {

// Whether `address` lies in the image [base, base + size).
inline bool InsideImage(uintptr_t address, uintptr_t base, size_t size) {
    return base != 0 && address >= base && address - base < size;
}

// The file name of a module path (after the last slash or backslash), for the log.
inline const char* BaseName(const char* path) {
    if (!path) return "";
    const char* name = path;
    for (const char* p = path; *p; ++p) {
        if (*p == '\\' || *p == '/') name = p + 1;
    }
    return name;
}

// Whether `name` equals `want` (lower case), ignoring case.
inline bool SameName(const char* name, const char* want) {
    for (; *name && *want; ++name, ++want) {
        char c = *name;
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (c != *want) return false;
    }
    return !*name && !*want;
}

// A system DLL the hooks may touch (any case): dxgi.dll (M1: Present, ResizeBuffers), and for the
// native-stereo probe (M2 P1, render/NsProbe.cpp) and the camera write's frame timing (M2 P2,
// render/CamWrite.cpp: ExecuteCommandLists) the D3D12 runtime: d3d12.dll and D3D12Core.dll, where the
// system's runtime keeps its device, queue and command-list methods. Never the game's exe.
// `fromWindows` (platform/WindowsModule.h): the code comes out of Windows' own folder. ReShade is a dxgi.dll beside the game: its code is
// never hooked, for what lies there are its wrappers and not the runtime. D3D12Core.dll goes by its name, a game may bring its own.
inline bool AllowedModule(const char* name, bool fromWindows) {
    if (!name) return false;
    return (fromWindows && (SameName(name, "dxgi.dll") || SameName(name, "d3d12.dll"))) || SameName(name, "d3d12core.dll");
}

// The modules the RENDER SIZE hooks may touch (render/RenderSize.cpp, docs/RENDER-SIZE.md): dxgi.dll
// (the monitor's display modes and desktop rectangle) and user32.dll (GetSystemMetrics and the
// desktop window's GetWindowRect), both Windows' own DLLs like the D3D12 runtime: the code changed
// is the system's, never the game's (the Steam overlay inline-hooks user32 in every game it runs
// in). Never the game's exe, whatever this list says.
inline bool AllowedDisplayModule(const char* name, bool fromWindows) {
    if (!name || !fromWindows) return false;
    return SameName(name, "dxgi.dll") || SameName(name, "user32.dll");
}

// The module the BACKGROUND FOCUS hooks may touch (platform/BackgroundFocus.cpp,
// docs/BACKGROUND-FOCUS.md): user32.dll only (GetForegroundWindow, GetActiveWindow, GetFocus,
// GetAsyncKeyState and the cursor calls), Windows' own DLL. Never the game's exe, whatever this says.
inline bool AllowedFocusModule(const char* name) {
    if (!name) return false;
    return SameName(name, "user32.dll");
}

// The modules the EXIT hook may touch (platform/CleanExit.cpp, docs/EXIT.md): Windows' own kernel32.dll and
// kernelbase.dll (ExitProcess). Never the game's exe, whatever this says.
inline bool AllowedExitModule(const char* name) {
    if (!name) return false;
    return SameName(name, "kernel32.dll") || SameName(name, "kernelbase.dll");
}

// Whether two module names are the same, without case.
inline bool SameModule(const char* name, const char* want) {
    if (!name || !want) return false;
    for (; *name && *want; ++name, ++want) {
        char c = *name;
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        char w = *want;
        if (w >= 'A' && w <= 'Z') w = static_cast<char>(w - 'A' + 'a');
        if (c != w) return false;
    }
    return !*name && !*want;
}

// The modules the INPUT hooks may touch (input/InputHooks.cpp): the system's XInput and DirectInput
// DLLs and Steam's own (the Steam API's flat thunks in steam_api64.dll lead into steamclient64.dll,
// where ISteamInput lives). Never the game's exe (Arxan), whatever this list says.
inline constexpr const char* kInputModules[] = {
    "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll", "dinput8.dll", "steam_api64.dll", "steamclient64.dll",
};

inline bool AllowedInputModule(const char* name) {
    for (const char* m : kInputModules) {
        if (SameModule(name, m)) return true;
    }
    return false;
}

}  // namespace rv::hooktarget
