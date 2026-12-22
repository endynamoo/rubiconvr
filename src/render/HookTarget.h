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

// A system DLL the hooks may touch (lower case compare): dxgi.dll only, in M1.
inline bool AllowedModule(const char* name) {
    if (!name) return false;
    const char* want = "dxgi.dll";
    for (; *name && *want; ++name, ++want) {
        char c = *name;
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (c != *want) return false;
    }
    return !*name && !*want;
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
