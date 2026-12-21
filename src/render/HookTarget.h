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

}  // namespace rv::hooktarget
