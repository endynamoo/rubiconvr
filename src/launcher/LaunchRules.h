#pragma once

// The launcher's decisions, with no Windows code so tests/launcher_selftest.cpp covers them:
// which running programs make it refuse to start (Easy Anti-Cheat, the game itself, no Steam),
// the game's environment block (the app id instead of a steam_appid.txt in the game folder), and
// the save backups' folder names and pruning. Written for Rubicon Eyes (docs/DESIGN.md section 3,
// docs/RESEARCH-AC6.md section 8).

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cwctype>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rv::launch {

constexpr wchar_t kAppId[] = L"1888160";
constexpr wchar_t kGameExe[] = L"armoredcore6.exe";
constexpr wchar_t kEacStarter[] = L"start_protected_game.exe";  // what Steam's Play runs
constexpr wchar_t kEacPrefix[] = L"easyanticheat";               // EasyAntiCheat.exe, _EOS.exe ...
constexpr wchar_t kSteamExe[] = L"steam.exe";
constexpr wchar_t kModFile[] = L"rubiconvr.asi";
// Save backups kept besides the very first one (which is never pruned: the saves from before
// Rubicon Eyes ever started).
constexpr size_t kBackupsKept = 10;

inline wchar_t Lower(wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); }

inline bool IEquals(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (Lower(a[i]) != Lower(b[i])) return false;
    }
    return true;
}

inline bool IStartsWith(std::wstring_view text, std::wstring_view prefix) {
    return text.size() >= prefix.size() && IEquals(text.substr(0, prefix.size()), prefix);
}

// --- Running programs ------------------------------------------------------------------------

inline bool IsEacProcess(std::wstring_view exeName) {
    return IEquals(exeName, kEacStarter) || IStartsWith(exeName, kEacPrefix);
}

struct ProcessCheck {
    std::vector<std::wstring> eac;  // the Easy Anti-Cheat programs running, by name, once each
    bool gameRunning = false;
    bool steamRunning = false;
};

// From the running programs' file names (Toolhelp's szExeFile).
inline ProcessCheck CheckProcesses(const std::vector<std::wstring>& exeNames) {
    ProcessCheck check;
    for (const std::wstring& name : exeNames) {
        if (IsEacProcess(name)) {
            bool seen = false;
            for (const std::wstring& have : check.eac) seen = seen || IEquals(have, name);
            if (!seen) check.eac.push_back(name);
        }
        check.gameRunning = check.gameRunning || IEquals(name, kGameExe);
        check.steamRunning = check.steamRunning || IEquals(name, kSteamExe);
    }
    return check;
}

// Why the launcher must not start the game now, for the player (empty: it may). Easy Anti-Cheat
// first: the mod never runs beside it and never touches it, it only waits for it to be gone.
inline std::wstring Refusal(const ProcessCheck& check) {
    if (!check.eac.empty()) {
        std::wstring names;
        for (const std::wstring& n : check.eac) names += (names.empty() ? L"" : L", ") + n;
        return L"Easy Anti-Cheat is running (" + names +
               L"). Rubicon Eyes plays offline only, without it, and never touches it. Close the game, "
               L"wait for Easy Anti-Cheat to exit, then press Play again. Steam's Play button "
               L"still starts the normal game with Easy Anti-Cheat.";
    }
    if (check.gameRunning) {
        return L"Armored Core VI is already running. Close it first, then press Play again.";
    }
    if (!check.steamRunning) {
        return L"Steam is not running. Start Steam and sign in, then press Play again (the game "
               L"needs Steam, even offline).";
    }
    return {};
}

// The same question again just before our own game, made and still asleep, may run: that one is ours, and only Easy Anti-Cheat counts.
inline std::wstring RefusalToWake(ProcessCheck check) {
    check.gameRunning = false;
    check.steamRunning = true;
    return Refusal(check);
}

// --- The game's environment -----------------------------------------------------------------

// An entry's name: up to the first '=' after the first character ("=C:=C:\x" is named "=C:").
inline std::wstring_view EnvName(std::wstring_view entry) {
    const size_t eq = entry.find(L'=', 1);
    return eq == std::wstring_view::npos ? entry : entry.substr(0, eq);
}

// The entries of a Windows environment block ("A=1\0B=2\0\0").
inline std::vector<std::wstring> SplitEnvironmentBlock(const wchar_t* block) {
    std::vector<std::wstring> out;
    if (!block) return out;
    while (*block) {
        std::wstring entry = block;
        block += entry.size() + 1;
        out.push_back(std::move(entry));
    }
    return out;
}

// The launcher's environment with `set` replacing (or adding) its variables, ignoring the names'
// case, as a block for CreateProcessW with CREATE_UNICODE_ENVIRONMENT: entries sorted by name
// without case, as Windows keeps them, each ended by a NUL, and one more NUL at the end.
inline std::wstring BuildEnvironmentBlock(const std::vector<std::wstring>& current,
                                          const std::vector<std::pair<std::wstring, std::wstring>>& set) {
    std::vector<std::wstring> entries;
    for (const std::wstring& entry : current) {
        if (entry.empty()) continue;
        bool replaced = false;
        for (const auto& [name, value] : set) replaced = replaced || IEquals(EnvName(entry), name);
        if (!replaced) entries.push_back(entry);
    }
    for (const auto& [name, value] : set) entries.push_back(name + L"=" + value);
    std::stable_sort(entries.begin(), entries.end(), [](const std::wstring& a, const std::wstring& b) {
        const std::wstring_view x = EnvName(a), y = EnvName(b);
        for (size_t i = 0; i < x.size() && i < y.size(); ++i) {
            const wchar_t p = static_cast<wchar_t>(std::towupper(x[i]));
            const wchar_t q = static_cast<wchar_t>(std::towupper(y[i]));
            if (p != q) return p < q;
        }
        return x.size() < y.size();
    });
    std::wstring block;
    for (const std::wstring& entry : entries) {
        block += entry;
        block += L'\0';
    }
    if (entries.empty()) block += L'\0';  // an empty block is two NULs
    block += L'\0';
    return block;
}

// The variables the game gets: Steamworks reads the app id from them when the game is not started
// by Steam's Play (research section 8.1), so nothing is written into the game folder.
inline std::vector<std::pair<std::wstring, std::wstring>> GameVariables() {
    return {{L"SteamAppId", kAppId}, {L"SteamGameId", kAppId}};
}

// --- Save backups ---------------------------------------------------------------------------

// "yyyyMMdd-HHmmss".
inline std::wstring BackupName(unsigned year, unsigned month, unsigned day, unsigned hour, unsigned minute,
                               unsigned second) {
    wchar_t text[32];
    std::swprintf(text, 32, L"%04u%02u%02u-%02u%02u%02u", year % 10000, month % 100, day % 100, hour % 100,
                  minute % 100, second % 100);
    return text;
}

// A backup folder's name: "yyyyMMdd-HHmmss", or with "-<n>" for a second one in the same second.
inline bool IsBackupName(std::wstring_view name) {
    if (name.size() < 15) return false;
    for (size_t i = 0; i < 15; ++i) {
        const bool digit = name[i] >= L'0' && name[i] <= L'9';
        if (i == 8 ? name[i] != L'-' : !digit) return false;
    }
    if (name.size() == 15) return true;
    if (name.size() < 17 || name.size() > 20 || name[15] != L'-') return false;
    for (size_t i = 16; i < name.size(); ++i) {
        if (name[i] < L'0' || name[i] > L'9') return false;
    }
    return true;
}

// Orders backups oldest first: by stamp, then by the "-<n>" number (so "-10" after "-9").
inline bool BackupOlder(const std::wstring& a, const std::wstring& b) {
    const std::wstring_view x(a), y(b);
    if (x.substr(0, 15) != y.substr(0, 15)) return x.substr(0, 15) < y.substr(0, 15);
    auto number = [](std::wstring_view n) { return n.size() > 16 ? std::stoul(std::wstring(n.substr(16))) : 1ul; };
    return number(x) < number(y);
}

// `base` if no folder has that name yet, else base-2, base-3 ...
inline std::wstring UniqueBackupName(const std::wstring& base, const std::vector<std::wstring>& existing) {
    auto taken = [&existing](const std::wstring& n) {
        for (const std::wstring& e : existing) {
            if (IEquals(e, n)) return true;
        }
        return false;
    };
    if (!taken(base)) return base;
    for (unsigned i = 2; i < 1000; ++i) {
        const std::wstring name = base + L"-" + std::to_wstring(i);
        if (!taken(name)) return name;
    }
    return base + L"-1000";
}

// Of the folders in the backups folder, those to delete: every backup but the oldest (the saves
// from before the first VR start) and the newest `keep`. Other names are never returned.
inline std::vector<std::wstring> BackupsToPrune(const std::vector<std::wstring>& folders, size_t keep) {
    std::vector<std::wstring> backups;
    for (const std::wstring& f : folders) {
        if (IsBackupName(f)) backups.push_back(f);
    }
    std::sort(backups.begin(), backups.end(), BackupOlder);
    if (backups.size() <= keep + 1) return {};
    return std::vector<std::wstring>(backups.begin() + 1, backups.end() - static_cast<std::ptrdiff_t>(keep));
}

}  // namespace rv::launch
