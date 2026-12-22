// RubiconVR.exe: the Rubicon Eyes launcher (M0). One button, "Start in VR":
//   1. finds the game through Steam's libraries (Vdf.h);
//   2. refuses while Easy Anti-Cheat, the game itself, or no Steam is running (detection only:
//      it never stops, changes or blocks Easy Anti-Cheat; LaunchRules.h);
//   3. backs up the save folder (%APPDATA%\ArmoredCore6) into %LOCALAPPDATA%\RubiconVR\save-backups;
//   4. starts Game\armoredcore6.exe suspended, offline, with SteamAppId/SteamGameId in its own
//      environment (nothing is written into the game folder; no steam_appid.txt);
//   5. loads rubiconvr.asi (next to this exe) into it with LoadLibraryW on a remote thread, checks it
//      is loaded, and only then lets the game run. If loading fails the game is closed, never left
//      running without the mod;
//   6. watches the game for 15 s: the exe calls SteamAPI_RestartAppIfNecessary (docs/RE-NOTES.md),
//      so Steam may restart it through its own path (start_protected_game.exe, with Easy
//      Anti-Cheat) and the process we started exits. That is reported plainly; the launcher never
//      loads anything into another process.
// The game's code is never changed from here (it ships Arxan anti-tamper); only our DLL is loaded.
// RubiconVR.exe --dry-run does 1 and 2 and prints what it would do, starting and writing nothing;
// --start does all of it without the window (a developer's test cycle), printing each step
// but its log. The log: %LOCALAPPDATA%\RubiconVR\launcher.log.
//
// Small patterns follow Genkō: Fallen Tsushima's launcher (endynamoo/tsushimavr, MIT, same author),
// src/launcher/Launcher.cpp at commit 088f0ed6b: the Steam folder search (FindGame), the process
// snapshot (GameRunning), ExeDir/WithSlash, and its plain one-paragraph messages. Its pages are not
// ported.
#include <windows.h>
#include <commctrl.h>
#include <sal.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <cstdarg>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "common/LogFormat.h"
#include "launcher/LaunchRules.h"
#include "launcher/Vdf.h"
#include "mod_version.h"

namespace {

using namespace rv;

// --- Text and files -------------------------------------------------------------------------

std::string Utf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0,
                                      nullptr, nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Wide(const std::string& text) {
    if (text.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), n);
    return out;
}

std::wstring WithSlash(std::wstring dir) {
    if (!dir.empty() && dir.back() != L'\\' && dir.back() != L'/') dir += L'\\';
    return dir;
}

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    dir.resize(dir.find_last_of(L"\\/") + 1);
    return dir;
}

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR path = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path)) && path) out = WithSlash(path);
    CoTaskMemFree(path);
    return out;
}

bool Exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

bool IsFolder(const std::wstring& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

std::string ReadText(const std::wstring& path) {
    std::string out;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return out;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart < (16 << 20)) {
        out.resize(static_cast<size_t>(size.QuadPart));
        DWORD read = 0;
        if (!ReadFile(file, out.data(), static_cast<DWORD>(out.size()), &read, nullptr)) read = 0;
        out.resize(read);
    }
    CloseHandle(file);
    return out;
}

// --- The log: %LOCALAPPDATA%\RubiconVR\launcher.log ---------------------------------------------
// One short write per line (the launcher writes few); past 1 MB it moves to launcher.1.log.

std::wstring g_dataDir;  // %LOCALAPPDATA%\RubiconVR\ (created at start)

void Log(_Printf_format_string_ const char* fmt, ...) {
    char line[2048];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    SYSTEMTIME now{};
    GetLocalTime(&now);
    char stamped[2200];
    const size_t n = logformat::Stamp(stamped, sizeof(stamped), now.wHour, now.wMinute, now.wSecond,
                                      now.wMilliseconds, line);
    OutputDebugStringA(stamped);
    if (g_dataDir.empty()) return;
    const std::wstring path = g_dataDir + L"launcher.log";
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) && info.nFileSizeLow > (1u << 20)) {
        MoveFileExW(path.c_str(), (g_dataDir + L"launcher.1.log").c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(file, stamped, static_cast<DWORD>(n), &written, nullptr);
    CloseHandle(file);
}

// --- Output for --dry-run (a windows program: the parent's pipe, else its console) ---------------

HANDLE g_out = nullptr;

void Print(const std::wstring& text) {
    Log("dry-run: %s", Utf8(text).c_str());
    if (!g_out) return;
    const std::string line = Utf8(text) + "\r\n";
    DWORD written = 0;
    WriteFile(g_out, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
}

void OpenOutput() {
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (g_out && g_out != INVALID_HANDLE_VALUE) return;
    g_out = nullptr;
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        g_out = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (g_out == INVALID_HANDLE_VALUE) g_out = nullptr;
    }
}

// --- Finding the game ---------------------------------------------------------------------

struct Game {
    std::wstring dir;  // ...\Game\ (ends in a slash); empty when not found
    std::wstring exe;  // dir + armoredcore6.exe
    size_t librariesSearched = 0;
};

Game FindGame() {
    Game game;
    wchar_t steamPath[MAX_PATH]{};
    DWORD size = sizeof(steamPath);
    const LSTATUS read = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ,
                                      nullptr, steamPath, &size);
    if (read != ERROR_SUCCESS || !steamPath[0]) {
        Log("find: no SteamPath under HKCU\\Software\\Valve\\Steam (error %ld)", static_cast<long>(read));
        return game;
    }
    const std::string rootDir = steam::NormalizeFolder(Utf8(steamPath));
    const std::string vdf = ReadText(Wide(rootDir) + L"steamapps\\libraryfolders.vdf");
    Log("find: Steam at %s, libraryfolders.vdf %zu bytes", rootDir.c_str(), vdf.size());
    const std::string appId = Utf8(launch::kAppId);
    for (const std::string& library : steam::LibraryFolders(vdf, appId, rootDir)) {
        ++game.librariesSearched;
        const std::wstring lib = Wide(library);
        const std::string manifest = ReadText(lib + L"steamapps\\appmanifest_" + launch::kAppId + L".acf");
        const std::string installDir = steam::ManifestInstallDir(manifest);
        if (installDir.empty()) continue;
        const std::wstring dir = lib + L"steamapps\\common\\" + Wide(installDir) + L"\\Game\\";
        Log("find: library %s has app %s in \"%s\"", library.c_str(), appId.c_str(), installDir.c_str());
        if (Exists(dir + launch::kGameExe)) {
            game.dir = dir;
            game.exe = dir + launch::kGameExe;
            return game;
        }
        Log("find: but %s is missing", Utf8(dir + launch::kGameExe).c_str());
    }
    return game;
}

// --- Running programs ---------------------------------------------------------------------

std::vector<std::wstring> RunningPrograms() {
    std::vector<std::wstring> names;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return names;
    PROCESSENTRY32W entry{sizeof(entry)};
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
        names.push_back(entry.szExeFile);
    }
    CloseHandle(snapshot);
    return names;
}

// --- Save backups -------------------------------------------------------------------------

std::vector<std::wstring> FolderNames(const std::wstring& dir) {
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileW((dir + L"*").c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) return names;
    do {
        const std::wstring name = data.cFileName;
        if (name != L"." && name != L".." && (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            names.push_back(name);
        }
    } while (FindNextFileW(find, &data));
    FindClose(find);
    return names;
}

// Copies `from` (only read) into the new folder `to`, recursively; skips links. Counts files and bytes.
bool CopyTree(const std::wstring& from, const std::wstring& to, unsigned& files, unsigned long long& bytes) {
    if (!CreateDirectoryW(to.c_str(), nullptr)) {
        Log("backup: cannot create %s (error %lu)", Utf8(to).c_str(), GetLastError());
        return false;
    }
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileW((from + L"*").c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) return true;  // empty
    bool ok = true;
    do {
        const std::wstring name = data.cFileName;
        if (name == L"." || name == L"..") continue;
        if (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
            Log("backup: skipped the link %s", Utf8(from + name).c_str());
            continue;
        }
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            ok = CopyTree(from + name + L"\\", to + name + L"\\", files, bytes) && ok;
        } else if (CopyFileW((from + name).c_str(), (to + name).c_str(), TRUE)) {
            ++files;
            bytes += (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
        } else {
            Log("backup: cannot copy %s (error %lu)", Utf8(from + name).c_str(), GetLastError());
            ok = false;
        }
    } while (FindNextFileW(find, &data));
    FindClose(find);
    return ok;
}

// Deletes one of our backup folders (only called on names IsBackupName accepted, under ours).
void DeleteTree(const std::wstring& dir) {
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileW((dir + L"*").c_str(), &data);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring name = data.cFileName;
            if (name == L"." || name == L"..") continue;
            const std::wstring path = dir + name;
            const bool folder = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            const bool link = (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
            if (folder && !link) {
                DeleteTree(path + L"\\");
            } else if (folder) {
                RemoveDirectoryW(path.c_str());  // the link only, never what it points at
            } else {
                SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(path.c_str());
            }
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
    RemoveDirectoryW(dir.c_str());
}

std::wstring SaveFolder() { return KnownFolder(FOLDERID_RoamingAppData) + L"ArmoredCore6\\"; }
std::wstring BackupsFolder() { return g_dataDir + L"save-backups\\"; }

std::wstring NewBackupName() {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    return launch::UniqueBackupName(
        launch::BackupName(now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond),
        FolderNames(BackupsFolder()));
}

// False (with `why`) when the saves exist but could not be backed up: then the game is not started.
bool BackupSaves(std::wstring& why) {
    const std::wstring source = SaveFolder();
    if (!IsFolder(source)) {
        Log("backup: no save folder at %s yet (a first start): nothing to back up", Utf8(source).c_str());
        return true;
    }
    if (g_dataDir.empty()) {
        why = L"The folder for save backups (%LOCALAPPDATA%\\RubiconVR) was not found, so the game was not "
              L"started.";
        return false;
    }
    CreateDirectoryW(BackupsFolder().c_str(), nullptr);
    const std::wstring target = BackupsFolder() + NewBackupName() + L"\\";
    unsigned files = 0;
    unsigned long long bytes = 0;
    if (!CopyTree(source, target, files, bytes)) {
        why = L"The saves could not be backed up to " + target +
              L", so the game was not started (your saves are untouched). See the launcher's log.";
        return false;
    }
    Log("backup: %u file(s), %llu bytes from %s to %s", files, bytes, Utf8(source).c_str(), Utf8(target).c_str());
    for (const std::wstring& old : launch::BackupsToPrune(FolderNames(BackupsFolder()), launch::kBackupsKept)) {
        DeleteTree(BackupsFolder() + old + L"\\");
        Log("backup: pruned the old backup %s", Utf8(old).c_str());
    }
    return true;
}

// --- Loading the mod into the suspended game ------------------------------------------------

bool RemoteModuleLoaded(DWORD pid, const wchar_t* name, std::wstring& where) {
    for (int attempt = 0; attempt < 10; ++attempt) {
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
        if (snapshot == INVALID_HANDLE_VALUE) {
            const DWORD error = GetLastError();
            if (error == ERROR_BAD_LENGTH || error == ERROR_PARTIAL_COPY) {
                Sleep(20);
                continue;
            }
            Log("inject: the game's module list is unreadable (error %lu)", error);
            return false;
        }
        MODULEENTRY32W entry{sizeof(entry)};
        bool found = false;
        for (BOOL more = Module32FirstW(snapshot, &entry); more && !found; more = Module32NextW(snapshot, &entry)) {
            if (launch::IEquals(entry.szModule, name)) {
                found = true;
                wchar_t text[32];
                swprintf_s(text, L"%p", static_cast<void*>(entry.modBaseAddr));
                where = text;
            }
        }
        CloseHandle(snapshot);
        return found;
    }
    Log("inject: the game's module list stayed unreadable");
    return false;
}

// LoadLibraryW(dll) on a thread in the game, waited for. False with `why` on any failure.
bool InjectMod(const PROCESS_INFORMATION& pi, const std::wstring& dll, std::wstring& why) {
    const size_t bytes = (dll.size() + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(pi.hProcess, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) {
        why = L"no memory in the game for the mod's path (error " + std::to_wstring(GetLastError()) + L")";
        return false;
    }
    bool ok = false;
    bool threadLeft = false;  // a thread that did not finish may still read the path
    SIZE_T written = 0;
    // kernel32 sits at the same address in every process of this boot, so our LoadLibraryW is theirs.
    auto* loadLibrary = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
    if (!WriteProcessMemory(pi.hProcess, remote, dll.c_str(), bytes, &written) || written != bytes) {
        why = L"could not write the mod's path into the game (error " + std::to_wstring(GetLastError()) + L")";
    } else if (!loadLibrary) {
        why = L"LoadLibraryW was not found";
    } else if (HANDLE thread = CreateRemoteThread(pi.hProcess, nullptr, 0, loadLibrary, remote, 0, nullptr)) {
        const DWORD wait = WaitForSingleObject(thread, 60000);
        DWORD code = 0;
        GetExitCodeThread(thread, &code);
        CloseHandle(thread);
        threadLeft = wait != WAIT_OBJECT_0;
        Log("inject: the LoadLibraryW thread %s, returned 0x%08lX (the module's low 32 bits)",
            threadLeft ? "did not finish in 60 s" : "finished", code);
        std::wstring where;
        const bool loaded = !threadLeft && RemoteModuleLoaded(pi.dwProcessId, launch::kModFile, where);
        Log("inject: %s %s in the game's modules%s%s", Utf8(launch::kModFile).c_str(), loaded ? "found" : "NOT found",
            loaded ? " at " : "", Utf8(where).c_str());
        if (threadLeft) {
            why = L"loading the mod did not finish within 60 seconds";
        } else if (!loaded) {
            why = code == 0 ? L"the game could not load rubiconvr.asi (LoadLibraryW failed in the game)"
                            : L"rubiconvr.asi is not among the game's modules after loading";
        } else {
            ok = true;
        }
    } else {
        why = L"could not start a thread in the game (error " + std::to_wstring(GetLastError()) + L")";
    }
    if (!threadLeft) VirtualFreeEx(pi.hProcess, remote, 0, MEM_RELEASE);
    return ok;
}

// --- Start in VR --------------------------------------------------------------------------

struct Outcome {
    bool started = false;  // the game runs with the mod (a dry run: would)
    std::wstring message;  // for the window
};

using Status = std::function<void(const std::wstring&)>;

// After the resume: Steam may restart the game through its own path (SteamAPI_RestartAppIfNecessary,
// docs/RE-NOTES.md), which ends our process and starts start_protected_game.exe with Easy
// Anti-Cheat. Watched for 15 s; that new process is never touched.
Outcome WatchStart(const PROCESS_INFORMATION& pi, const Game& game) {
    Outcome out;
    for (int tick = 0; tick < 30; ++tick) {
        const bool exited = WaitForSingleObject(pi.hProcess, 500) == WAIT_OBJECT_0;
        const launch::ProcessCheck now = launch::CheckProcesses(RunningPrograms());
        if (!exited && now.eac.empty()) continue;
        DWORD code = STILL_ACTIVE;
        GetExitCodeProcess(pi.hProcess, &code);
        std::wstring eac;
        for (const std::wstring& n : now.eac) eac += (eac.empty() ? L"" : L", ") + n;
        Log("watch: after %.1f s the game %s (exit code 0x%08lX); Easy Anti-Cheat: %s", (tick + 1) * 0.5,
            exited ? "exited" : "still runs", code, eac.empty() ? "not running" : Utf8(eac).c_str());
        if (!eac.empty()) {
            out.message = L"Steam restarted the game through its Easy Anti-Cheat launcher (" + eac +
                          L"): VR is not loaded. Close the game. The launcher log has the details.";
        } else {
            out.message = L"The game closed within 15 seconds (exit code " + std::to_wstring(code) +
                          L"). See the launcher's log and " + game.dir + L"rubiconvr.log.";
        }
        return out;
    }
    Log("watch: the game is running after 15 s (process %lu), no Easy Anti-Cheat", pi.dwProcessId);
    out.started = true;
    out.message = L"The game is running with Rubicon Eyes, offline. You can close this window. The mod's log: " +
                  game.dir + L"rubiconvr.log";
    return out;
}

// Everything from the search to the running game. `dryRun` prints what would happen instead.
Outcome StartInVr(bool dryRun, const Status& status) {
    Outcome out;
    Log("start: %s, RubiconVR %s (%s)", dryRun ? "dry run" : "Start in VR", RUBICONVR_VERSION,
        RUBICONVR_COMMIT[0] ? RUBICONVR_COMMIT : "unknown");
    status(L"Looking for Armored Core VI in your Steam libraries...");
    const Game game = FindGame();
    if (game.dir.empty()) {
        out.message = L"Armored Core VI was not found in your Steam libraries (Steam app 1888160). Install it "
                      L"with Steam, then try again.";
        Log("start: the game was not found in %zu librar(ies)", game.librariesSearched);
        return out;
    }
    status(L"Game: " + game.exe);
    Log("start: game %s", Utf8(game.exe).c_str());

    const std::wstring dll = ExeDir() + launch::kModFile;
    if (!Exists(dll)) {
        out.message = L"rubiconvr.asi is missing next to RubiconVR.exe (" + dll + L"). Reinstall Rubicon Eyes.";
        Log("start: %s is missing", Utf8(dll).c_str());
        return out;
    }
    status(L"Mod: " + dll);

    const std::vector<std::wstring> programs = RunningPrograms();
    const launch::ProcessCheck check = launch::CheckProcesses(programs);
    Log("start: %zu programs running; Easy Anti-Cheat %zu, game %s, Steam %s", programs.size(), check.eac.size(),
        check.gameRunning ? "running" : "not running", check.steamRunning ? "running" : "not running");
    const std::wstring refusal = launch::Refusal(check);
    if (!refusal.empty()) {
        out.message = refusal;
        Log("start: refused: %s", Utf8(refusal).c_str());
        return out;
    }

    wchar_t* parentBlock = GetEnvironmentStringsW();
    std::wstring env =
        launch::BuildEnvironmentBlock(launch::SplitEnvironmentBlock(parentBlock), launch::GameVariables());
    FreeEnvironmentStringsW(parentBlock);

    if (dryRun) {
        status(L"Easy Anti-Cheat: not running. Steam: running. The game: not running.");
        status(L"Would back up " + SaveFolder() + (IsFolder(SaveFolder()) ? L"" : L" (not there yet: nothing)") +
               L" to " + BackupsFolder() + NewBackupName() + L"\\");
        const auto names = FolderNames(BackupsFolder());
        status(L"Backups there now: " + std::to_wstring(names.size()) + L"; pruned after it: " +
               std::to_wstring(launch::BackupsToPrune(names, launch::kBackupsKept).size()) +
               L" (the first backup and the newest 10 are kept)");
        status(L"Would start (suspended): \"" + game.exe + L"\" in " + game.dir);
        status(L"With SteamAppId=1888160 and SteamGameId=1888160 in its environment (" +
               std::to_wstring(launch::SplitEnvironmentBlock(env.c_str()).size()) + L" variables)");
        status(L"Would load " + dll + L" with LoadLibraryW, check it is loaded, resume the game, watch it 15 s.");
        out.started = true;
        out.message = L"Dry run: ready to start in VR. Nothing was started or written but the launcher's log.";
        return out;
    }

    status(L"Backing up your saves...");
    std::wstring why;
    if (!BackupSaves(why)) {
        out.message = why;
        return out;
    }

    status(L"Starting the game offline (without Easy Anti-Cheat)...");
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    std::wstring commandLine = L"\"" + game.exe + L"\"";
    if (!CreateProcessW(game.exe.c_str(), commandLine.data(), nullptr, nullptr, FALSE,
                        CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT, env.data(), game.dir.c_str(), &si, &pi)) {
        const DWORD error = GetLastError();
        Log("start: CreateProcessW failed (error %lu)", error);
        out.message = L"The game could not be started (Windows error " + std::to_wstring(error) + L").";
        return out;
    }
    Log("start: game process %lu created suspended, SteamAppId/SteamGameId 1888160", pi.dwProcessId);

    status(L"Loading Rubicon Eyes into the game...");
    if (!InjectMod(pi, dll, why)) {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 10000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        Log("start: the mod did not load (%s): the game was closed before it ran", Utf8(why).c_str());
        out.message = L"Rubicon Eyes could not be loaded into the game: " + why +
                      L". The game was closed before it ran, so it never ran without the mod. See the "
                      L"launcher's log.";
        return out;
    }

    const DWORD count = ResumeThread(pi.hThread);
    Log("start: the game resumed (suspend count was %lu)", count);
    status(L"The game is starting with Rubicon Eyes...");
    out = WatchStart(pi, game);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return out;
}

// --- The window ---------------------------------------------------------------------------

constexpr UINT kStatusMessage = WM_APP + 1;  // lParam: a new std::wstring, the window deletes it
constexpr UINT kDoneMessage = WM_APP + 2;    // lParam: a new std::wstring
constexpr int kStartId = 101;
constexpr int kLogId = 102;

HWND g_window = nullptr;
HWND g_status = nullptr;
HWND g_start = nullptr;
HFONT g_font = nullptr;
std::wstring g_statusText;
bool g_busy = false;

void SetStatus(const std::wstring& text) {
    g_statusText = text;
    SetWindowTextW(g_status, g_statusText.c_str());
}

DWORD WINAPI StartThread(void*) {
    const Outcome outcome = StartInVr(false, [](const std::wstring& line) {
        PostMessageW(g_window, kStatusMessage, 0, reinterpret_cast<LPARAM>(new std::wstring(line)));
    });
    PostMessageW(g_window, kDoneMessage, 0, reinterpret_cast<LPARAM>(new std::wstring(outcome.message)));
    return 0;
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_COMMAND:
            if (LOWORD(wParam) == kStartId && !g_busy) {
                g_busy = true;
                EnableWindow(g_start, FALSE);
                SetStatus(L"Starting...");
                if (HANDLE thread = CreateThread(nullptr, 0, StartThread, nullptr, 0, nullptr)) {
                    CloseHandle(thread);
                } else {
                    g_busy = false;
                    EnableWindow(g_start, TRUE);
                    SetStatus(L"Could not start (no thread).");
                }
            } else if (LOWORD(wParam) == kLogId) {
                ShellExecuteW(hwnd, L"open", (g_dataDir + L"launcher.log").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            return 0;
        case kStatusMessage:
        case kDoneMessage: {
            std::wstring* text = reinterpret_cast<std::wstring*>(lParam);
            SetStatus(*text);
            delete text;
            if (msg == kDoneMessage) {
                g_busy = false;
                EnableWindow(g_start, TRUE);
            }
            return 0;
        }
        case WM_CTLCOLORSTATIC:
            SetBkMode(reinterpret_cast<HDC>(wParam), TRANSPARENT);
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        case WM_CLOSE:
            // Closing mid-start could leave a suspended game behind: the start finishes first.
            if (g_busy) {
                SetStatus(g_statusText + L"\n\n(Please wait: the start is still running.)");
                return 0;
            }
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

int RunWindow(HINSTANCE instance) {
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    WNDCLASSW wc{};
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    wc.lpszClassName = L"RubiconVRLauncher";
    RegisterClassW(&wc);

    const UINT dpi = GetDpiForSystem();
    auto px = [dpi](int v) { return MulDiv(v, static_cast<int>(dpi), 96); };
    NONCLIENTMETRICSW metrics{sizeof(metrics)};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi);
    g_font = CreateFontIndirectW(&metrics.lfMessageFont);

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT frame{0, 0, px(520), px(260)};
    AdjustWindowRectExForDpi(&frame, style, FALSE, 0, dpi);
    g_window = CreateWindowExW(0, wc.lpszClassName, L"Rubicon Eyes", style, CW_USEDEFAULT, CW_USEDEFAULT,
                               frame.right - frame.left, frame.bottom - frame.top, nullptr, nullptr, instance, nullptr);
    if (!g_window) return 1;
    const std::wstring intro = L"Rubicon Eyes " + Wide(RUBICONVR_VERSION) +
                               L": Armored Core VI in VR.\nVR play is offline, without Easy Anti-Cheat. Your saves "
                               L"are backed up before each start.";
    HWND label = CreateWindowExW(0, L"STATIC", intro.c_str(), WS_CHILD | WS_VISIBLE, px(16), px(14), px(488), px(44),
                                 g_window, nullptr, instance, nullptr);
    g_start = CreateWindowExW(0, L"BUTTON", L"Start in VR", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                              px(16), px(66), px(160), px(34), g_window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kStartId)), instance,
                              nullptr);
    HWND logButton = CreateWindowExW(0, L"BUTTON", L"Log", WS_CHILD | WS_VISIBLE | WS_TABSTOP, px(186), px(66), px(80),
                                     px(34), g_window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kLogId)), instance, nullptr);
    g_status = CreateWindowExW(0, L"STATIC", L"Ready.", WS_CHILD | WS_VISIBLE, px(16), px(114), px(488), px(132),
                               g_window, nullptr, instance, nullptr);
    for (HWND control : {label, g_start, logButton, g_status}) {
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
    }
    ShowWindow(g_window, SW_SHOWNORMAL);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(g_window, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    DeleteObject(g_font);
    return 0;
}

}  // namespace

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    g_dataDir = KnownFolder(FOLDERID_LocalAppData);
    if (!g_dataDir.empty()) {
        g_dataDir += L"RubiconVR\\";
        CreateDirectoryW(g_dataDir.c_str(), nullptr);
    }
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool dryRun = false;
    bool start = false;
    for (int i = 1; argv && i < argc; ++i) {
        dryRun = dryRun || launch::IEquals(argv[i], L"--dry-run");
        start = start || launch::IEquals(argv[i], L"--start");
    }
    LocalFree(argv);

    // --start (2026-12-21, the owner: "you can close the game and launch when necessary"): the same
    // Start in VR as the button, without the window, its lines printed; for a developer's test cycle.
    if (dryRun || start) {
        OpenOutput();
        const Outcome outcome = StartInVr(dryRun, [](const std::wstring& line) { Print(line); });
        Print(outcome.message);
        return outcome.started ? 0 : 2;
    }
    return RunWindow(instance);
}
