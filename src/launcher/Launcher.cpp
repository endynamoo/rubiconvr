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
//   Before 4 (headset resolution): asks the OpenXR runtime for the headset's recommended per-eye
//   size (an instance, no session), multiplies it by the player's percentage (launcher.ini "scale",
//   the window's -10% / +10%, --scale N), and writes that size into the game's GraphicsConfig.xml
//   after backing it up into %LOCALAPPDATA%\RubiconVR\graphics-backups (the very first backup is kept
//   forever; "Restore my graphics settings" and --restore-graphics put it back). No headset: the
//   game's settings stay as they are. GameResolution.h, GraphicsConfig.h and Ini.h hold the logic.
//   Then (M2 P3, a developer's test switch): `gamesetting Name VALUE` lines in Game\rubiconvr_stereo.txt
//   are written into the same file, after another backup (camwrite/StereoConfig.h; e.g. TAA off).
// RubiconVR.exe --dry-run does 1 and 2, reads the headset, and prints what it would do, starting and
// writing nothing but its log; --start does all of it without the window (a developer's test cycle),
// printing each step. The log: %LOCALAPPDATA%\RubiconVR\launcher.log.
// Other switches: --scale N (saves the percentage, 50..200 in steps of 10; with --dry-run only used
// for that run), --restore-graphics (puts the first GraphicsConfig.xml backup back).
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

#include <openxr/openxr.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "common/LogFormat.h"
#include "launcher/GameResolution.h"
#include "camwrite/StereoConfig.h"
#include "render/RenderSizeMath.h"
#include "launcher/GraphicsConfig.h"
#include "launcher/Ini.h"
#include "launcher/LaunchRules.h"
#include "launcher/Report.h"
#include "launcher/RunWatch.h"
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
    std::wstring dir(MAX_PATH, L'\0');  // longer when the folder is (the manifest says longPathAware)
    DWORD n = GetModuleFileNameW(nullptr, dir.data(), static_cast<DWORD>(dir.size()));
    while (n >= dir.size() && dir.size() < 32768) {
        dir.resize(dir.size() * 2);
        n = GetModuleFileNameW(nullptr, dir.data(), static_cast<DWORD>(dir.size()));
    }
    dir.resize(n);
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
int g_scale = 100;       // the game's resolution in percent of the headset's (launcher.ini "scale")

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
    static bool opened = false;
    if (opened) return;
    opened = true;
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

// --- Writing a file whole ---------------------------------------------------------------------

// Writes `bytes` to path.new, then moves it over `path` (never a half-written file).
bool WriteWhole(const std::wstring& path, const std::string& bytes) {
    const std::wstring temp = path + L".new";
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        Log("write: cannot create %s (error %lu)", Utf8(temp).c_str(), GetLastError());
        return false;
    }
    DWORD written = 0;
    const bool ok = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
                    written == bytes.size() && FlushFileBuffers(file);
    CloseHandle(file);
    if (!ok || !MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        Log("write: cannot write %s (error %lu)", Utf8(path).c_str(), GetLastError());
        DeleteFileW(temp.c_str());
        return false;
    }
    return true;
}

// --- launcher.ini: the percentage -----------------------------------------------------------

std::wstring IniPath() { return g_dataDir + L"launcher.ini"; }

int LoadScale() {
    const int raw = ini::GetInt(ReadText(IniPath()), "scale", res::kScaleDefault);
    return res::ClampScale(raw);
}

bool SaveScale(int percent) {
    if (g_dataDir.empty()) return false;
    percent = res::ClampScale(percent);
    std::string text = ReadText(IniPath());
    if (text.empty()) text = "; Rubicon Eyes launcher settings. scale: the game's resolution in percent of the headset's (50..200)\r\n";
    const bool ok = WriteWhole(IniPath(), ini::Set(text, "scale", std::to_string(percent)));
    Log("settings: scale %d%% %s %s", percent, ok ? "saved to" : "NOT saved to", Utf8(IniPath()).c_str());
    return ok;
}

// --- The headset: its recommended per-eye size, from the OpenXR runtime ---------------------

struct Headset {
    bool found = false;
    std::string runtime;  // "VirtualDesktopXR 1.0.10"
    std::string system;   // the runtime's name for the headset
    int eyeWidth = 0, eyeHeight = 0, maxWidth = 0, maxHeight = 0;
    std::wstring why;  // when !found, for the player
};

std::string XrVersion(XrVersion v) {
    return std::to_string(XR_VERSION_MAJOR(v)) + "." + std::to_string(XR_VERSION_MINOR(v)) + "." +
           std::to_string(XR_VERSION_PATCH(v));
}

// An instance with no extensions and no session: enough for the system and its view sizes.
Headset ReadHeadset() {
    Headset h;
    XrInstanceCreateInfo createInfo{XR_TYPE_INSTANCE_CREATE_INFO};
    std::snprintf(createInfo.applicationInfo.applicationName, XR_MAX_APPLICATION_NAME_SIZE, "Rubicon Eyes launcher");
    std::snprintf(createInfo.applicationInfo.engineName, XR_MAX_ENGINE_NAME_SIZE, "RubiconVR");
    createInfo.applicationInfo.applicationVersion = 1;
    createInfo.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    XrInstance instance = XR_NULL_HANDLE;
    XrResult r = xrCreateInstance(&createInfo, &instance);
    if (XR_FAILED(r)) {
        Log("headset: xrCreateInstance failed (%d): no OpenXR runtime?", static_cast<int>(r));
        h.why = L"No OpenXR runtime answered (set one active: SteamVR, Virtual Desktop, Meta Quest Link ...).";
        return h;
    }
    XrInstanceProperties props{XR_TYPE_INSTANCE_PROPERTIES};
    if (XR_SUCCEEDED(xrGetInstanceProperties(instance, &props))) {
        h.runtime = std::string(props.runtimeName) + " " + XrVersion(props.runtimeVersion);
    }
    XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO};
    systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId system = XR_NULL_SYSTEM_ID;
    r = xrGetSystem(instance, &systemInfo, &system);
    if (XR_FAILED(r)) {
        Log("headset: runtime %s, xrGetSystem failed (%d): no headset connected", h.runtime.c_str(),
            static_cast<int>(r));
        h.why = L"The OpenXR runtime (" + Wide(h.runtime) + L") sees no headset. Connect it and try again.";
        xrDestroyInstance(instance);
        return h;
    }
    XrSystemProperties sysProps{XR_TYPE_SYSTEM_PROPERTIES};
    if (XR_SUCCEEDED(xrGetSystemProperties(instance, system, &sysProps))) h.system = sysProps.systemName;
    uint32_t count = 0;
    r = xrEnumerateViewConfigurationViews(instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &count,
                                          nullptr);
    std::vector<XrViewConfigurationView> views(count, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
    if (XR_SUCCEEDED(r) && count > 0) {
        r = xrEnumerateViewConfigurationViews(instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, count,
                                              &count, views.data());
    }
    xrDestroyInstance(instance);
    if (XR_FAILED(r) || count == 0 || views[0].recommendedImageRectWidth == 0) {
        Log("headset: runtime %s, system \"%s\": no stereo views (%d, %u views)", h.runtime.c_str(), h.system.c_str(),
            static_cast<int>(r), count);
        h.why = L"The headset reported no stereo view size.";
        return h;
    }
    h.found = true;
    h.eyeWidth = static_cast<int>(views[0].recommendedImageRectWidth);
    h.eyeHeight = static_cast<int>(views[0].recommendedImageRectHeight);
    h.maxWidth = static_cast<int>(views[0].maxImageRectWidth);
    h.maxHeight = static_cast<int>(views[0].maxImageRectHeight);
    Log("headset: runtime %s, system \"%s\", recommended eye %dx%d (most %dx%d)", h.runtime.c_str(), h.system.c_str(),
        h.eyeWidth, h.eyeHeight, h.maxWidth, h.maxHeight);
    return h;
}

// ReadHeadset on its own thread, waited for up to `seconds`: a runtime that hangs (SteamVR starting
// up) never hangs the launcher.
Headset ProbeHeadset(DWORD seconds) {
    auto result = std::make_shared<Headset>();
    auto* arg = new std::shared_ptr<Headset>(result);
    HANDLE thread = CreateThread(
        nullptr, 0,
        [](void* p) -> DWORD {
            std::unique_ptr<std::shared_ptr<Headset>> held(static_cast<std::shared_ptr<Headset>*>(p));
            **held = ReadHeadset();
            return 0;
        },
        arg, 0, nullptr);
    if (!thread) {
        delete arg;
        Headset h;
        h.why = L"Could not ask the OpenXR runtime (no thread).";
        return h;
    }
    const bool done = WaitForSingleObject(thread, seconds * 1000) == WAIT_OBJECT_0;
    CloseHandle(thread);
    if (!done) {
        Log("headset: the OpenXR runtime did not answer within %lu s", seconds);
        Headset h;
        h.why = L"The OpenXR runtime did not answer within " + std::to_wstring(seconds) + L" seconds.";
        return h;
    }
    return *result;
}

// The mode the game renders in: M1's flat screen (16:9 at the eye's width, within the monitor's
// size), unless rubiconvr_render_size.txt is next to the game: then the mod lifts the monitor cap
// (docs/RENDER-SIZE.md) and its "aspect" picks the size (16:9 at the eye's height by default).
res::RenderMode g_renderMode = res::RenderMode::FlatScreen;
bool g_renderSizeOn = false;
rendersize::Config g_renderSize;

// Reads the render size switch next to the game (once per start).
void ReadRenderSizeSwitch(const std::wstring& gameDir) {
    const std::wstring path = gameDir + rendersize::kSwitchFile;
    g_renderSizeOn = Exists(path);
    g_renderSize = {};
    g_renderMode = res::RenderMode::FlatScreen;
    if (!g_renderSizeOn) {
        Log("render size: off (no %s next to the game): the game stays within the monitor's size",
            Utf8(rendersize::kSwitchFile).c_str());
        return;
    }
    const rendersize::ParseResult parsed = rendersize::Parse(ReadText(path));
    for (const std::string& e : parsed.errors) Log("render size: %s (ignored)", e.c_str());
    g_renderSize = parsed.config;
    g_renderMode = g_renderSize.aspect == rendersize::Aspect::Eye     ? res::RenderMode::PerEye
                   : g_renderSize.aspect == rendersize::Aspect::Width ? res::RenderMode::FlatScreen
                                                                      : res::RenderMode::FullHeight;
    std::string notes;
    for (const std::string& n : parsed.notes) notes += (notes.empty() ? "" : ", ") + n;
    Log("render size: ON (%s): %s", Utf8(path).c_str(), notes.empty() ? "defaults (aspect 16:9 at the eye's height)" : notes.c_str());
}

std::wstring HeadsetLine(const Headset& h, int percent) {
    if (!h.found) return h.why + L" The game's resolution stays as it is.";
    return L"Headset: " + Wide(h.system) + L" (" + Wide(h.runtime) + L"), " +
           res::ResolutionLine(h.eyeWidth, h.eyeHeight, percent, g_renderMode);
}

// --- The game's GraphicsConfig.xml ----------------------------------------------------------

std::wstring GraphicsFile() { return SaveFolder() + L"GraphicsConfig.xml"; }
std::wstring GraphicsBackupsFolder() { return g_dataDir + L"graphics-backups\\"; }

std::vector<std::wstring> GraphicsBackups() {
    std::vector<std::wstring> backups;
    for (const std::wstring& f : FolderNames(GraphicsBackupsFolder())) {
        if (launch::IsBackupName(f) && Exists(GraphicsBackupsFolder() + f + L"\\GraphicsConfig.xml")) {
            backups.push_back(f);
        }
    }
    std::sort(backups.begin(), backups.end(), launch::BackupOlder);
    return backups;
}

bool GameRunning() { return launch::CheckProcesses(RunningPrograms()).gameRunning; }

bool BackupGraphics();

// Backs up GraphicsConfig.xml, then writes `size` into it. `dryRun`: says what it would do. Returns
// a line for the player; never stops the start (the game then keeps its own settings).
std::wstring ApplyGameResolution(res::Size size, bool dryRun) {
    const std::wstring path = GraphicsFile();
    const std::string bytes = ReadText(path);
    if (bytes.empty()) {
        Log("graphics: %s not there yet (a first start): the game picks its own resolution", Utf8(path).c_str());
        return L"The game has no graphics settings yet (a first start): its own resolution this time.";
    }
    const gfx::Edit edit = gfx::SetResolution(bytes, size);
    Log("graphics: %s: ScreenMode %s, window %s, QualitySetting %s (left as it is)", Utf8(path).c_str(),
        Utf8(edit.screenModeWas).c_str(), Utf8(edit.oldSize).c_str(),
        edit.quality.empty() ? "(none)" : Utf8(edit.quality).c_str());
    const std::wstring sizeText = std::to_wstring(size.width) + L" x " + std::to_wstring(size.height);
    if (!edit.ok) {
        Log("graphics: not changed: %s", Utf8(edit.why).c_str());
        return L"The game's graphics settings were not changed (" + edit.why + L").";
    }
    if (edit.screenMode != edit.screenModeWas) {
        Log("graphics: ScreenMode %s -> %s", Utf8(edit.screenModeWas).c_str(), Utf8(edit.screenMode).c_str());
    }
    const int monitorWidth = GetSystemMetrics(SM_CXSCREEN), monitorHeight = GetSystemMetrics(SM_CYSCREEN);
    std::wstring note;
    if (g_renderSizeOn && (size.width > monitorWidth || size.height > monitorHeight)) {
        note = L" Larger than your monitor (" + std::to_wstring(monitorWidth) + L" x " + std::to_wstring(monitorHeight) +
               L"): the mod tells the game the monitor takes it (render size switch).";
        Log("graphics: %dx%d is larger than the main monitor (%dx%d); the render size switch lifts the game's cap",
            size.width, size.height, monitorWidth, monitorHeight);
    } else if (size.width > monitorWidth || size.height > monitorHeight) {
        note = L" Larger than your monitor (" + std::to_wstring(monitorWidth) + L" x " + std::to_wstring(monitorHeight) +
               L"): the game may shrink its window.";
        Log("graphics: %dx%d is larger than the main monitor (%dx%d); the game may shrink its window", size.width,
            size.height, monitorWidth, monitorHeight);
    }
    if (!edit.changed) {
        Log("graphics: already %dx%d: nothing to write", size.width, size.height);
        return L"The game's resolution is already " + sizeText + L".";
    }
    if (dryRun) {
        return L"Would back up " + path + L" to " + GraphicsBackupsFolder() + L"<time>\\ and set the game's window, " +
               L"borderless and full-screen resolution from " + edit.oldSize + L" to " + sizeText +
               (edit.screenMode != edit.screenModeWas ? L", ScreenMode " + edit.screenModeWas + L" -> WINDOW" : L"") +
               L" (QualitySetting " + edit.quality + L" left as it is)." + note;
    }
    if (g_dataDir.empty() || GameRunning()) {
        Log("graphics: not written (%s)", g_dataDir.empty() ? "no data folder" : "the game is running");
        return L"The game's graphics settings were not changed (the game is running or no data folder).";
    }
    if (!BackupGraphics()) return L"The game's graphics settings could not be backed up, so they were not changed.";
    if (!WriteWhole(path, edit.bytes)) {
        return L"The game's graphics settings could not be written (see the log); they are as they were.";
    }
    Log("graphics: wrote %dx%d (window, borderless, full screen), %zu -> %zu bytes", size.width, size.height,
        bytes.size(), edit.bytes.size());
    return L"The game's resolution: " + edit.oldSize + L" -> " + sizeText + L" (your old settings are backed up)." + note;
}

// M2 P3's test switch: rubiconvr_stereo.txt next to the game with `gamesetting Name VALUE` lines
// (camwrite/StereoConfig.h), e.g. Antialiasing OFF and MotionBlur OFF while the eyes alternate. Backed
// up first, like the resolution. Nothing without the file or without such lines.
std::wstring ApplyStereoGameSettings(const std::wstring& gameDir, bool dryRun) {
    // The alternating-eye file's lines, then native stereo's (rubiconvr_native.txt), both as written.
    const std::string text = ReadText(gameDir + camwrite::kStereoFile) + "\n" + ReadText(gameDir + camwrite::kNativeFile);
    if (text.size() <= 1) return L"";
    const camwrite::StereoParse parse = camwrite::ParseStereoConfig(text);
    if (parse.config.gameSettings.empty()) return L"";
    std::vector<std::pair<std::wstring, std::wstring>> values;
    std::wstring wanted;
    for (const auto& [name, value] : parse.config.gameSettings) {
        values.emplace_back(Wide(name), Wide(value));
        wanted += (wanted.empty() ? L"" : L", ") + Wide(name) + L" " + Wide(value);
    }
    const std::wstring path = GraphicsFile();
    const std::string bytes = ReadText(path);
    if (bytes.empty()) {
        Log("graphics: stereo test: %s not there: %s not set", Utf8(path).c_str(), Utf8(wanted).c_str());
        return L"Stereo test settings (" + wanted + L") not set: the game has no graphics settings yet.";
    }
    const gfx::ValuesEdit edit = gfx::SetValues(bytes, values);
    std::wstring missing;
    for (const std::wstring& m : edit.missing) missing += (missing.empty() ? L"" : L", ") + m;
    if (!missing.empty()) Log("graphics: stereo test: not in the file (skipped): %s", Utf8(missing).c_str());
    if (!edit.ok) {
        Log("graphics: stereo test: not changed: %s", Utf8(edit.why).c_str());
        return L"Stereo test settings not set (" + edit.why + L").";
    }
    std::wstring changes;
    for (const std::wstring& c : edit.set) changes += (changes.empty() ? L"" : L", ") + c;
    if (!edit.changed) {
        Log("graphics: stereo test: %s already set", Utf8(wanted).c_str());
        return L"Stereo test settings already set: " + wanted + L".";
    }
    if (dryRun) return L"Would set the stereo test settings in " + path + L": " + changes + L" (after a backup).";
    if (g_dataDir.empty() || GameRunning() || !BackupGraphics()) {
        Log("graphics: stereo test: not written (no data folder, the game running, or no backup)");
        return L"Stereo test settings not set (the game is running or no backup could be made).";
    }
    if (!WriteWhole(path, edit.bytes)) return L"Stereo test settings could not be written (see the log).";
    Log("graphics: stereo test (%ls / %ls): %s", camwrite::kStereoFile, camwrite::kNativeFile, Utf8(changes).c_str());
    return L"Stereo test settings from " + std::wstring(camwrite::kStereoFile) + L" / " + camwrite::kNativeFile + L": " + changes +
           L" (your settings are backed up; --restore-graphics puts the first backup back).";
}

// GraphicsConfig.xml into a new timestamped folder of graphics-backups (old ones pruned; the first kept).
bool BackupGraphics() {
    const std::wstring path = GraphicsFile();
    CreateDirectoryW(GraphicsBackupsFolder().c_str(), nullptr);
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const std::wstring name =
        launch::UniqueBackupName(launch::BackupName(now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond),
                                 FolderNames(GraphicsBackupsFolder()));
    const std::wstring folder = GraphicsBackupsFolder() + name + L"\\";
    if (!CreateDirectoryW(folder.c_str(), nullptr) ||
        !CopyFileW(path.c_str(), (folder + L"GraphicsConfig.xml").c_str(), TRUE)) {
        Log("graphics: cannot back up to %s (error %lu): not changed", Utf8(folder).c_str(), GetLastError());
        return false;
    }
    Log("graphics: backed up to %s", Utf8(folder).c_str());
    for (const std::wstring& old : launch::BackupsToPrune(FolderNames(GraphicsBackupsFolder()), launch::kBackupsKept)) {
        DeleteTree(GraphicsBackupsFolder() + old + L"\\");
        Log("graphics: pruned the old backup %s", Utf8(old).c_str());
    }
    return true;
}

// Puts the very first backup (the settings from before Rubicon Eyes ever changed them) back.
std::wstring RestoreGraphics() {
    const std::vector<std::wstring> backups = GraphicsBackups();
    if (backups.empty()) {
        Log("graphics: restore: no backup in %s", Utf8(GraphicsBackupsFolder()).c_str());
        return L"There is no graphics backup yet: Rubicon Eyes has not changed your graphics settings.";
    }
    if (GameRunning()) {
        Log("graphics: restore refused: the game is running");
        return L"Armored Core VI is running. Close it first, then restore your graphics settings.";
    }
    const std::wstring from = GraphicsBackupsFolder() + backups.front() + L"\\GraphicsConfig.xml";
    const std::string bytes = ReadText(from);
    if (bytes.empty() || !WriteWhole(GraphicsFile(), bytes)) {
        Log("graphics: restore from %s failed", Utf8(from).c_str());
        return L"Your graphics settings could not be restored (see the log).";
    }
    Log("graphics: restored %s from %s (%zu bytes)", Utf8(GraphicsFile()).c_str(), Utf8(from).c_str(), bytes.size());
    return L"Your graphics settings from before Rubicon Eyes (" + backups.front() + L") are back.";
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

    ReadRenderSizeSwitch(game.dir);
    status(L"Asking the headset for its resolution...");
    const Headset headset = ProbeHeadset(20);
    const int percent = g_scale;
    status(HeadsetLine(headset, percent));
    res::Size gameSize;
    if (g_renderSizeOn && g_renderSize.size.Valid()) {
        gameSize = g_renderSize.size;
        Log("start: the game's resolution %dx%d (the render size switch's size)", gameSize.width, gameSize.height);
        status(L"Render size: " + std::to_wstring(gameSize.width) + L" x " + std::to_wstring(gameSize.height) +
               L" (from " + rendersize::kSwitchFile + L")");
    } else if (headset.found) {
        gameSize = g_renderSizeOn ? rendersize::LauncherSize(g_renderSize, headset.eyeWidth, headset.eyeHeight, percent)
                                  : res::ChooseGameResolution(headset.eyeWidth, headset.eyeHeight, percent, g_renderMode);
        Log("start: scale %d%%, the game's resolution %dx%d (%s)", percent, gameSize.width, gameSize.height,
            g_renderMode == res::RenderMode::FlatScreen   ? "16:9, flat screen"
            : g_renderMode == res::RenderMode::FullHeight ? "16:9 at the eye's height, render size switch"
                                                          : "per eye, render size switch");
    } else {
        Log("start: no headset size (%s): the game's settings stay", Utf8(headset.why).c_str());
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
        if (gameSize.Valid()) status(ApplyGameResolution(gameSize, true));
        if (const std::wstring line = ApplyStereoGameSettings(game.dir, true); !line.empty()) status(line);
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
    if (gameSize.Valid()) status(ApplyGameResolution(gameSize, false));
    if (const std::wstring line = ApplyStereoGameSettings(game.dir, false); !line.empty()) status(line);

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

    // From here on a watcher outside the game sees how it ends (docs/CRASH-REPORT.md). The start never depends on it.
    if (report::KnowsWords()) {
        runwatch::Begin(pi.hProcess, pi.dwProcessId,
                        {g_dataDir, L"", std::string(RUBICONVR_VERSION) + " (" + RUBICONVR_COMMIT + ")", report::StartedFromWindow(),
                         [](const std::string& line) { Log("%s", line.c_str()); }});
    }

    status(L"Loading Rubicon Eyes into the game...");
    // The mod sets this once its early hooks are in (the render size's monitor answers); the game
    // stays suspended until then, at most kReadyWaitMs.
    constexpr DWORD kReadyWaitMs = 5000;
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, rendersize::ReadyEventName(pi.dwProcessId).c_str());
    if (!InjectMod(pi, dll, why)) {
        if (ready) CloseHandle(ready);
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

    if (ready) {
        const ULONGLONG waitStart = GetTickCount64();
        const DWORD waited = WaitForSingleObject(ready, kReadyWaitMs);
        Log("start: the mod's early hooks %s after %llu ms", waited == WAIT_OBJECT_0 ? "are in" : "did NOT report",
            static_cast<unsigned long long>(GetTickCount64() - waitStart));
        CloseHandle(ready);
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
constexpr UINT kHeadsetMessage = WM_APP + 3; // lParam: a new Headset
constexpr int kStartId = 101;
constexpr int kLogId = 102;
constexpr int kScaleDownId = 103;
constexpr int kScaleUpId = 104;
constexpr int kRestoreId = 105;

HWND g_window = nullptr;
HWND g_status = nullptr;
HWND g_start = nullptr;
HWND g_resolution = nullptr;
HFONT g_font = nullptr;
std::wstring g_statusText;
bool g_busy = false;
bool g_headsetKnown = false;
Headset g_headset;

void SetStatus(const std::wstring& text) {
    g_statusText = text;
    SetWindowTextW(g_status, g_statusText.c_str());
}

void ShowResolution() {
    const std::wstring scale = L"Scale " + std::to_wstring(g_scale) + L"%. ";
    SetWindowTextW(g_resolution, (scale + (g_headsetKnown ? HeadsetLine(g_headset, g_scale)
                                                          : std::wstring(L"Looking for the headset...")))
                                     .c_str());
}

DWORD WINAPI HeadsetThread(void*) {
    PostMessageW(g_window, kHeadsetMessage, 0, reinterpret_cast<LPARAM>(new Headset(ProbeHeadset(20))));
    return 0;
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
            } else if ((LOWORD(wParam) == kScaleDownId || LOWORD(wParam) == kScaleUpId) && !g_busy) {
                g_scale = res::StepScale(g_scale, LOWORD(wParam) == kScaleUpId ? 1 : -1);
                SaveScale(g_scale);
                ShowResolution();
            } else if (LOWORD(wParam) == kRestoreId && !g_busy) {
                SetStatus(RestoreGraphics());
            }
            return 0;
        case kHeadsetMessage: {
            std::unique_ptr<Headset> headset(reinterpret_cast<Headset*>(lParam));
            g_headset = *headset;
            g_headsetKnown = true;
            ShowResolution();
            return 0;
        }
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
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));  // Launcher.rc
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    wc.lpszClassName = L"RubiconVRLauncher";
    RegisterClassW(&wc);

    const UINT dpi = GetDpiForSystem();
    auto px = [dpi](int v) { return MulDiv(v, static_cast<int>(dpi), 96); };
    NONCLIENTMETRICSW metrics{sizeof(metrics)};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi);
    g_font = CreateFontIndirectW(&metrics.lfMessageFont);

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT frame{0, 0, px(520), px(348)};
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
    g_resolution = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE, px(16), px(112), px(488), px(42),
                                   g_window, nullptr, instance, nullptr);
    auto button = [&](const wchar_t* text, int x, int width, int id) {
        return CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP, px(x), px(158), px(width),
                               px(30), g_window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
    };
    HWND down = button(L"\u221210%", 16, 70, kScaleDownId);
    HWND up = button(L"+10%", 94, 70, kScaleUpId);
    HWND restore = button(L"Restore my graphics settings", 186, 220, kRestoreId);
    g_status = CreateWindowExW(0, L"STATIC", L"Ready.", WS_CHILD | WS_VISIBLE, px(16), px(202), px(488), px(132),
                               g_window, nullptr, instance, nullptr);
    for (HWND control : {label, g_start, logButton, g_resolution, down, up, restore, g_status}) {
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
    }
    ShowResolution();
    if (HANDLE thread = CreateThread(nullptr, 0, HeadsetThread, nullptr, 0, nullptr)) CloseHandle(thread);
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
    bool dryRun = false, start = false, restore = false, scaleGiven = false, scaleBad = false;
    int scale = 0;
    for (int i = 1; argv && i < argc; ++i) {
        if (launch::IEquals(argv[i], L"--dry-run")) {
            dryRun = true;
        } else if (launch::IEquals(argv[i], L"--start")) {
            start = true;
        } else if (launch::IEquals(argv[i], L"--restore-graphics")) {
            restore = true;
        } else if (launch::IEquals(argv[i], L"--scale")) {
            scaleGiven = true;
            wchar_t* end = nullptr;
            const long n = i + 1 < argc ? std::wcstol(argv[i + 1], &end, 10) : 0;
            scaleBad = i + 1 >= argc || !end || *end != L'\0' || end == argv[i + 1];
            scale = static_cast<int>(n < 0 ? 0 : (n > 1000 ? 1000 : n));
            ++i;
        }
    }
    LocalFree(argv);

    g_scale = LoadScale();
    if (restore) {
        OpenOutput();
        Print(RestoreGraphics());
        return 0;
    }
    if (scaleGiven) {
        OpenOutput();
        if (scaleBad) {
            Print(L"--scale needs a number: --scale 110 (percent of the headset's resolution, 50..200).");
            return 2;
        }
        g_scale = res::ClampScale(scale);
        if (g_scale != scale) Print(L"Scale " + std::to_wstring(scale) + L"% -> " + std::to_wstring(g_scale) + L"%");
        if (!dryRun) {
            const bool saved = SaveScale(g_scale);
            Print(L"Scale " + std::to_wstring(g_scale) + (saved ? L"% saved to " : L"% NOT saved to ") + IniPath());
            return saved ? 0 : 1;
        }
    }

    // --start (2026-12-21, the owner: "you can close the game and launch when necessary"): the same
    // Start in VR as the button, without the window, its lines printed; for a developer's test cycle.
    if (dryRun || start) {
        OpenOutput();
        Print(L"Scale " + std::to_wstring(g_scale) + L"% (" + (scaleGiven ? L"--scale, not saved" : L"from " + IniPath()) +
              L")");
        const Outcome outcome = StartInVr(dryRun, [](const std::wstring& line) { Print(line); });
        Print(outcome.message);
        return outcome.started ? 0 : 2;
    }
    return RunWindow(instance);
}
