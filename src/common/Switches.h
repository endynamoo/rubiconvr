#pragma once

// How every part of the mod reads its switch file (docs/LAUNCHER-SETTINGS.md): the file beside the game when it is there, else what ships
// (common/ShippedSwitches.h), and the player's choices from the launcher under it. Before this each part opened its file by itself, and a
// file that was not there meant off.
//
//   There       is the switch there? (GetFileAttributesW before)
//   Read        its text; false: it is not there
//   Attributes  its time, for the parts that only look whether it changed; false: it is not there
//
// Any thread; files are only read, never written. A part asks every 250 ms or so; launcher.ini is looked at as often for all of them
// together and read when it changed.

#include <windows.h>

#include <memory>
#include <string>

#include "common/ShippedSwitches.h"

namespace rv::switches {

namespace detail {

enum class Got { Text, Absent, Busy };

// Whole, up to 256 KB. Busy: it is there, but somebody has it open just now (an editor that saves).
inline Got ReadWhole(const std::wstring& path, std::string* out) {
    for (int go = 0;; ++go) {
        HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            out->clear();
            char buf[4096];
            DWORD got = 0;
            bool ok = true;
            while (out->size() < 262144 && (ok = ReadFile(f, buf, sizeof(buf), &got, nullptr) != 0) && got > 0) out->append(buf, got);
            CloseHandle(f);
            return ok ? Got::Text : Got::Busy;
        }
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return Got::Absent;
        if (go == 1) return Got::Busy;
        Sleep(1);
    }
}

inline bool Exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

inline std::wstring NameOf(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

// %LOCALAPPDATA%\RubiconVR\launcher.ini, as xr/XrStereo.cpp reads `scale` from it.
inline const std::wstring& IniPath() {
    static const std::wstring path = [] {
        wchar_t dir[MAX_PATH]{};
        const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH);
        return n && n < MAX_PATH ? std::wstring(dir) + L"\\RubiconVR\\launcher.ini" : std::wstring();
    }();
    return path;
}

struct IniCache {
    SRWLOCK lock = SRWLOCK_INIT;
    ULONGLONG lookedAt = 0;
    bool looked = false;
    FILETIME time{};
    DWORD size = 0;
    bool young = false;  // read soon after its last write (Young)
    std::shared_ptr<const std::string> text = std::make_shared<const std::string>();
};
inline IniCache& TheIni() {
    static IniCache* const cache = new IniCache;  // never freed: threads of the mod may still read while the process ends
    return *cache;
}

// Two writes within one tick of the file system's clock (up to 16 ms; 2 s on FAT) bear the same time, and so may a file half written and the
// whole one: what was read less than 3 s from its time is read again at the next look.
inline bool Young(const FILETIME& written) {
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    const auto whole = [](const FILETIME& t) { return static_cast<long long>((static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime); };
    const long long age = whole(now) - whole(written);  // 100 ns each
    return age > -30'000'000 && age < 30'000'000;
}

// launcher.ini as it is now, at most 250 ms old. Never null.
inline std::shared_ptr<const std::string> Ini() {
    IniCache& c = TheIni();
    const ULONGLONG now = GetTickCount64();
    AcquireSRWLockShared(&c.lock);
    const bool looked = c.looked, fresh = looked && now - c.lookedAt < 250;
    std::shared_ptr<const std::string> text = c.text;
    ReleaseSRWLockShared(&c.lock);
    if (fresh || IniPath().empty()) return text;
    if (!looked) AcquireSRWLockExclusive(&c.lock);
    else if (!TryAcquireSRWLockExclusive(&c.lock)) return text;  // another thread looks just now
    WIN32_FILE_ATTRIBUTE_DATA d{};
    const bool there = GetFileAttributesExW(IniPath().c_str(), GetFileExInfoStandard, &d) != 0;
    if (!there) d = {};
    if (!c.looked || c.young || d.nFileSizeLow != c.size || CompareFileTime(&d.ftLastWriteTime, &c.time) != 0) {
        const bool young = there && Young(d.ftLastWriteTime);  // asked before it is read
        std::string read;
        const Got got = there ? ReadWhole(IniPath(), &read) : Got::Absent;
        if (got != Got::Busy) {  // else: as it was, and again at the next look
            c.time = d.ftLastWriteTime;
            c.size = d.nFileSizeLow;
            c.young = young;
            c.text = std::make_shared<const std::string>(got == Got::Text ? read : std::string());
        }
    }
    c.looked = true;
    c.lookedAt = now;
    text = c.text;
    ReleaseSRWLockExclusive(&c.lock);
    return text;
}

}  // namespace detail

// `path`: the folder of the game's exe and the switch file's name.
inline bool Read(const std::wstring& path, std::string* out) {
    out->clear();
    std::string file;
    const detail::Got got = detail::ReadWhole(path, &file);
    if (got == detail::Got::Busy) return false;
    Found found;
    found.file = got == detail::Got::Text;
    found.off = !found.file && detail::Exists(path + L".off");
    return Compose(detail::NameOf(path), found, file, *detail::Ini(), out);
}

inline bool There(const std::wstring& path) {
    return detail::Exists(path) || (ShippedText(detail::NameOf(path)) && !detail::Exists(path + L".off"));
}

// Only the time is filled in. It says whether something changed, not when: what ships has a time of its own, and the choices move it.
inline bool Attributes(const std::wstring& path, WIN32_FILE_ATTRIBUTE_DATA* d) {
    const std::wstring name = detail::NameOf(path);
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, d)) {
        if (!ShippedText(name) || detail::Exists(path + L".off")) return false;
        *d = {};
        d->ftLastWriteTime = {1, 0};
    }
    d->ftLastWriteTime.dwLowDateTime += Stamp(ChoicesFor(*detail::Ini(), name));
    return true;
}

// Which switches come from where, for the log: once, at the start.
struct State {
    std::string files, shipped, off, chosen;
};
inline State Look(const std::wstring& dir) {
    State s;
    const std::shared_ptr<const std::string> ini = detail::Ini();
    auto add = [](std::string* to, const std::string& what) { *to += (to->empty() ? "" : ", ") + what; };
    for (const Shipped& one : kShipped) {
        const std::wstring path = dir + one.file;
        const std::string name = ShortName(one.file);
        const bool file = detail::Exists(path), off = !file && detail::Exists(path + L".off");
        add(file ? &s.files : off ? &s.off : &s.shipped, name);
        std::string choices = off ? std::string() : ChoicesFor(*ini, one.file);
        if (choices.empty()) continue;
        choices.pop_back();
        for (size_t at; (at = choices.find('\n')) != std::string::npos;) choices.replace(at, 1, "; ");
        add(&s.chosen, name + " (" + choices + ")");
    }
    return s;
}

}  // namespace rv::switches
