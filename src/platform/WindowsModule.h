#pragma once

// Whether code comes out of Windows' own folder. A mod's dxgi.dll beside the game is called like Windows' one, so for the hooks a name is
// not enough (render/HookTarget.h). And Windows' own copy by its full path: by its name alone LoadLibraryEx gives back the module of that
// name that is loaded already, which is ReShade's when it is there.

#include <windows.h>

#include <cwchar>

namespace rv::winmodule {

inline bool FromWindows(const void* address) {
    HMODULE m = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(address), &m) || !m) return false;
    wchar_t path[MAX_PATH]{}, system[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(m, path, MAX_PATH);
    const UINT s = GetSystemDirectoryW(system, MAX_PATH);
    return n > s && n < MAX_PATH && s > 0 && s < MAX_PATH && _wcsnicmp(path, system, s) == 0 && path[s] == L'\\';
}

// `name`: "dxgi.dll". nullptr: Windows has none.
inline HMODULE Load(const wchar_t* name) {
    wchar_t path[MAX_PATH]{};
    const UINT s = GetSystemDirectoryW(path, MAX_PATH);
    if (!s || s + 1 + wcslen(name) >= MAX_PATH) return nullptr;
    path[s] = L'\\';
    wcscpy_s(path + s + 1, MAX_PATH - s - 1, name);
    return LoadLibraryExW(path, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
}

}  // namespace rv::winmodule
