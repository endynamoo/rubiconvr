#pragma once
// The one place where the parts of the blade read their file (docs/GAME-SWORD.md): rubiconvr_sword.txt when it is there
// and not `off`, on top of the sword's preset (blade/Sword.h), else rubiconvr_blade.txt.
#include <windows.h>

#include <string>

#include "blade/Sword.h"

namespace rv::blade {

inline constexpr const wchar_t* kBladeFile = L"rubiconvr_blade.txt";

namespace detail {
inline bool ReadWhole(const std::wstring& path, std::string* out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char buf[8192];
    DWORD got = 0;
    const BOOL ok = ReadFile(f, buf, sizeof(buf), &got, nullptr);
    CloseHandle(f);
    if (!ok) return false;
    out->assign(buf, got);
    return true;
}
}  // namespace detail

// `dir`: the exe's folder with its last slash. False: neither file is there.
inline bool ReadBladeText(const std::wstring& dir, std::string* out) {
    std::string mine, blade;
    const bool haveSword = detail::ReadWhole(dir + sword::kFile, &mine);
    const bool haveBlade = detail::ReadWhole(dir + kBladeFile, &blade);
    return sword::Effective(haveSword, mine, haveBlade, blade, out);
}
// Which one a text of ReadBladeText came from, for the log.
inline const wchar_t* BladeFileName(const std::string& text) { return sword::LinesBefore(text) ? sword::kFile : kBladeFile; }

}  // namespace rv::blade
