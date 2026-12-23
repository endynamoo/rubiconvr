// The tester's report: what goes into the zip (launcher/Report.h). Nothing here reaches the network, and nothing goes in but through
// Pack::Add, which cleans it first.
#include "launcher/Report.h"

#include <windows.h>

#include <shlobj.h>

#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <string>
#include <vector>

#include "common/LogFormat.h"
#include "launcher/LaunchRules.h"
#include "launcher/RunRecord.h"
#include "launcher/RunWatch.h"
#include "launcher/Scrub.h"
#include "launcher/ZipWrite.h"
#include "mod_version.h"

namespace rv::report {
namespace {

constexpr uint64_t kMega = 1u << 20;
bool g_fromWindow = true, g_asked = false;

std::string Bytes(const std::wstring& text, UINT page) {
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(page, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n > 0 ? n : 0), '\0');
    if (n > 0) WideCharToMultiByte(page, 0, text.c_str(), static_cast<int>(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}
std::string Utf8(const std::wstring& text) { return Bytes(text, CP_UTF8); }
std::wstring Wide(const std::string& text) {
    if (text.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), n);
    return out;
}

// --- Reading ------------------------------------------------------------------------------------------------------

// A text file: its first `head` bytes and its last `tail`, whole lines, with a line where some are left out. The game may be
// writing it, moving it or have it open.
bool Read(const std::wstring& path, uint64_t head, uint64_t tail, std::string* out) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    GetFileSizeEx(file, &size);
    const auto whole = static_cast<uint64_t>(size.QuadPart);
    auto part = [file](uint64_t at, uint64_t length) {
        std::string text(static_cast<size_t>(length), '\0');
        LARGE_INTEGER to{};
        to.QuadPart = static_cast<LONGLONG>(at);
        DWORD got = 0;
        if (!SetFilePointerEx(file, to, nullptr, FILE_BEGIN) || !ReadFile(file, text.data(), static_cast<DWORD>(length), &got, nullptr)) got = 0;
        text.resize(got);
        return text;
    };
    if (whole <= head + tail) {
        *out = part(0, whole);
    } else {
        std::string first = part(0, head), last = part(whole - tail, tail);
        first.resize(first.rfind('\n') == std::string::npos ? 0 : first.rfind('\n') + 1);
        last.erase(0, last.find('\n') == std::string::npos ? last.size() : last.find('\n') + 1);
        *out = first + "[report] " + std::to_string((whole - first.size() - last.size()) / 1024) + " KB are left out here\r\n" + last;
    }
    CloseHandle(file);
    return true;
}

std::vector<std::wstring> Files(const std::wstring& pattern) {
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileW(pattern.c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) return names;
    do {
        if (!(data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) names.push_back(data.cFileName);
    } while (FindNextFileW(find, &data));
    FindClose(find);
    std::sort(names.begin(), names.end());
    return names;
}

// The runs' names, newest first.
std::vector<std::wstring> Runs(const std::wstring& dataDir) {
    std::vector<std::wstring> runs;
    for (const std::wstring& f : Files(dataDir + L"runs\\*.txt")) {
        if (f.size() > 4 && launch::IsBackupName(f.substr(0, f.size() - 4))) runs.push_back(f.substr(0, f.size() - 4));
    }
    std::sort(runs.begin(), runs.end(), [](const std::wstring& a, const std::wstring& b) { return launch::BackupOlder(b, a); });
    return runs;
}

struct Run {
    std::string text;
    run::Record record;
    bool running = false, lost = false;
    bool Bad() const { return lost || record.Get("bad") == "yes"; }
    std::string Says() const { return lost ? run::Says(run::End::Lost, {}) : record.Get("says"); }
};
Run ReadRun(const std::wstring& dataDir, const std::wstring& name) {
    Run r;
    Read(dataDir + L"runs\\" + name + L".txt", kMega, 0, &r.text);
    r.record = run::Parse(r.text);
    if (r.record.Get("verdict") == run::EndName(run::End::Running)) {
        r.running = runwatch::Watched(std::strtoul(r.record.Get("process").c_str(), nullptr, 10));
        r.lost = !r.running;
    }
    return r;
}

std::string FileVersion(const std::wstring& path) {
    // By hand, from the file's own version block: version.dll is not needed for one number.
    HMODULE file = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!file) return {};
    std::string out;
    if (HRSRC found = FindResourceW(file, MAKEINTRESOURCEW(VS_VERSION_INFO), RT_VERSION)) {
        const DWORD size = SizeofResource(file, found);
        const auto* p = static_cast<const unsigned char*>(LockResource(LoadResource(file, found)));
        for (DWORD i = 0; p && i + sizeof(VS_FIXEDFILEINFO) <= size; i += 4) {
            const auto* info = reinterpret_cast<const VS_FIXEDFILEINFO*>(p + i);
            if (info->dwSignature != 0xFEEF04BD) continue;
            out = logformat::FileVersion(info->dwFileVersionMS, info->dwFileVersionLS);
            break;
        }
    }
    FreeLibrary(file);
    return out;
}

// --- What is private -------------------------------------------------------------------------------------------------

std::wstring Case(const std::wstring& text, DWORD how) {
    const int n = LCMapStringEx(LOCALE_NAME_INVARIANT, how, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr, 0);
    std::wstring out(static_cast<size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0) LCMapStringEx(LOCALE_NAME_INVARIANT, how, text.c_str(), static_cast<int>(text.size()), out.data(), n, nullptr, nullptr, 0);
    return out;
}

// How a text may stand in a log: as UTF-8 and in this PC's code page ('?' for what that lacks), and in either case. (Plain letters'
// case is the cleaner's own work.)
std::vector<std::string> Spellings(const std::wstring& text) {
    std::vector<std::string> all;
    for (const std::wstring& t : {text, Case(text, LCMAP_LOWERCASE), Case(text, LCMAP_UPPERCASE)}) {
        for (const UINT page : {static_cast<UINT>(CP_UTF8), GetACP(), GetOEMCP()}) {
            const std::string s = Bytes(t, page);
            if (!s.empty() && std::find(all.begin(), all.end(), s) == all.end()) all.push_back(s);
        }
    }
    return all;
}

std::wstring SteamText(const wchar_t* value) {
    wchar_t text[512]{};
    DWORD size = sizeof(text);
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", value, RRF_RT_REG_SZ, nullptr, text, &size) == ERROR_SUCCESS ? text : L"";
}

std::wstring Known(REFKNOWNFOLDERID id) {
    PWSTR path = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path)) && path) out = path;
    CoTaskMemFree(path);
    return out;
}

scrub::Scrubber MakeScrubber(const Folders& folders) {
    scrub::Scrubber s;
    auto folder = [&s](std::wstring path, const char* tag) {
        for (wchar_t& c : path) c = c == L'/' ? L'\\' : c;
        wchar_t shorter[MAX_PATH]{};
        const DWORD n = GetShortPathNameW(path.c_str(), shorter, MAX_PATH);
        for (const std::string& t : Spellings(path)) s.Folder(t, tag);
        if (n && n < MAX_PATH) s.Folder(Utf8(shorter), tag);
    };
    auto name = [&s](const std::wstring& text, const char* tag) {
        for (const std::string& t : Spellings(text)) s.Name(t, tag);
    };
    const std::wstring profile = Known(FOLDERID_Profile);
    folder(folders.game, "<game>");
    folder(folders.launcher, "<launcher>");
    folder(folders.data, "<data>");
    folder(SteamText(L"SteamPath"), "<steam>");
    if (const size_t apps = folders.game.find(L"\\steamapps\\"); apps != std::wstring::npos) folder(folders.game.substr(0, apps), "<steam library>");
    folder(Known(FOLDERID_Documents), "<documents>");
    folder(Known(FOLDERID_Desktop), "<desktop>");
    folder(profile, "<profile>");

    wchar_t text[512]{};
    DWORD size = 512;
    if (GetUserNameW(text, &size)) name(text, "<user>");
    if (const size_t at = profile.find_last_of(L'\\'); at != std::wstring::npos) name(profile.substr(at + 1), "<user>");
    for (const COMPUTER_NAME_FORMAT kind : {ComputerNameNetBIOS, ComputerNameDnsHostname, ComputerNameDnsDomain}) {
        size = 512;
        if (GetComputerNameExW(kind, text, &size) && size) name(text, "<pc>");
    }
    name(SteamText(L"AutoLoginUser"), "<steam name>");
    name(SteamText(L"LastGameNameUsed"), "<steam name>");
    DWORD account = 0;
    size = sizeof(account);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess", L"ActiveUser", RRF_RT_REG_DWORD, nullptr, &account, &size) == ERROR_SUCCESS && account > 9999)
        s.Name(std::to_string(account), "<steam id>");
    return s;
}

// --- The zip ---------------------------------------------------------------------------------------------------------

struct Pack {
    zipwrite::Zip zip;
    const scrub::Scrubber& scrub;
    std::vector<Item> items;
    // The only way in.
    void Add(const std::string& name, const wchar_t* what, const std::string& text) {
        const std::string clean = scrub.Clean(text);
        zip.Add(name, clean);
        items.push_back({Wide(name), what, clean.size()});
    }
};

// "process 69700" near the top of a log of the mod: which run it is of.
std::string LogProcess(const std::string& log) {
    const std::string_view top = std::string_view(log).substr(0, 8192);
    const size_t line = top.find("loader: host ");
    const size_t at = line == std::string_view::npos ? line : top.find("process ", line);
    if (at == std::string_view::npos) return {};
    size_t end = at + 8;
    while (end < top.size() && scrub::Digit(top[end])) ++end;
    return std::string(top.substr(at + 8, end - at - 8));
}

// The rest of the line behind `mark`, from its last place in the text.
std::string LineOf(const std::string& text, const std::string& mark) {
    const size_t at = text.rfind(mark);
    if (at == std::string::npos) return {};
    const size_t end = text.find_first_of("\r\n", at);
    return text.substr(at + mark.size(), end == std::string::npos ? end : end - at - mark.size());
}

// What a folder is like, without its name: a path with other letters is a reason of its own for trouble.
std::string FolderIsLike(const std::wstring& path) {
    if (path.empty()) return "not found";
    const bool plain = std::all_of(path.begin(), path.end(), [](wchar_t c) { return c < 0x80; });
    return std::to_string(path.size()) + " letters" + (path.find(L' ') != std::wstring::npos ? ", with spaces" : "") + (plain ? "" : ", with letters outside A to Z") +
           (path.size() > 1 && path[1] == L':' ? std::string(", on ") + static_cast<char>(towupper(path[0])) + ":" : ", not on a drive");
}

std::string WindowsVersion() {
    auto text = [](const wchar_t* value) {
        wchar_t t[128]{};
        DWORD size = sizeof(t);
        return RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", value, RRF_RT_REG_SZ, nullptr, t, &size) == ERROR_SUCCESS ? Utf8(t) : std::string();
    };
    DWORD ubr = 0, size = sizeof(ubr);
    RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"UBR", RRF_RT_REG_DWORD, nullptr, &ubr, &size);
    return "build " + text(L"CurrentBuildNumber") + "." + std::to_string(ubr) + " " + text(L"DisplayVersion");
}

}  // namespace

const wchar_t* FormAddress(bool crashed) {
    return crashed ? L"https://github.com/endynamoo/rubiconvr/issues/new?template=crash.yml"
                   : L"https://github.com/endynamoo/rubiconvr/issues/new?template=no-crash.yml";
}

LastRun ReadLastRun(const std::wstring& dataDir) {
    LastRun last;
    const std::vector<std::wstring> runs = Runs(dataDir);
    if (runs.empty()) return last;
    const Run r = ReadRun(dataDir, runs.front());
    if (r.record.values.empty()) return last;
    last.any = true;
    last.running = r.running;
    last.bad = !r.running && r.Bad();
    last.says = Wide(r.Says());
    last.when = Wide(r.record.Get("started"));
    const std::vector<std::wstring> reports = Files(dataDir + L"reports\\rubicon-report-*.zip");
    // Both names hold their time, so they compare as text: a report made after the run began.
    last.reported = !reports.empty() && reports.back().size() > 30 && reports.back().substr(15, 15) > runs.front().substr(0, 15);
    return last;
}

Made Make(const Folders& folders, const Lines& system) {
    Made made;
    if (folders.data.empty()) {
        made.why = L"The folder for reports was not found.";
        return made;
    }
    SYSTEMTIME now{};
    GetLocalTime(&now);
    scrub::Scrubber scrubber = MakeScrubber(folders);
    std::string gameVersion = folders.game.empty() ? "" : FileVersion(folders.game + launch::kGameExe);
    const std::string asiVersion = FileVersion(folders.launcher + launch::kModFile);
    scrubber.Keep(gameVersion);
    scrubber.Keep(asiVersion);

    Pack pack{zipwrite::Zip({now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond}), scrubber, {}};

    // The runs: the last, the one before, and the last bad one if it is older.
    const std::vector<std::wstring> names = Runs(folders.data);
    std::vector<Run> runs;
    bool haveBad = false;
    for (size_t i = 0; i < names.size() && (i < 2 || !haveBad); ++i) {
        Run r = ReadRun(folders.data, names[i]);
        const bool bad = r.Bad();
        if (i < 2 || bad) runs.push_back(std::move(r));
        haveBad = haveBad || bad;
    }
    std::string wantedLog;
    for (const Run& r : runs) {
        if (r.Bad() && wantedLog.empty()) wantedLog = r.record.Get("process");
    }

    // The mod's logs.
    struct Text {
        std::string name, text;
        const wchar_t* what;
    };
    std::vector<Text> logs;
    std::string logsAre;
    for (int i = 0; !folders.game.empty() && i <= logformat::kHistory; ++i) {
        const std::wstring path = logformat::Path(folders.game, i);
        std::string text;
        if (i >= 2) {  // an older one only if it is the bad run's
            if (wantedLog.empty() || !Read(path, 8192, 0, &text) || LogProcess(text) != wantedLog) continue;
        }
        if (!Read(path, kMega, i == 0 || i >= 2 ? 20 * kMega : 6 * kMega, &text)) continue;
        const std::string process = LogProcess(text);
        if (process == wantedLog) wantedLog.clear();
        const std::string name = Utf8(path.substr(folders.game.size()));
        logsAre += "  " + name + ": process " + (process.empty() ? "?" : process) + "\r\n";
        logs.push_back({name, std::move(text), i == 0 ? L"what the mod wrote in the last run" : L"the same, of an earlier run"});
    }

    if (gameVersion.empty() && !logs.empty()) {  // the game is not found now: the version the mod saw
        const std::string seen = LineOf(logs[0].text.substr(0, 8192), "file version ");
        gameVersion = seen.substr(0, seen.find(','));
        scrubber.Keep(gameVersion);
    }

    // How it was, in one page; the rest of the zip is where it comes from.
    std::string t = "Rubicon Eyes, a tester's report\r\n\r\n";
    auto line = [&t](const std::string& name, const std::string& value) { t += name + ": " + (value.empty() ? "unknown" : value) + "\r\n"; };
    char stamp[32];
    std::snprintf(stamp, sizeof(stamp), "%04u-%02u-%02u %02u:%02u:%02u", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
    line("made", stamp);
    line("last run", runs.empty() ? "no record" : runs[0].record.Get("started") + ": " + runs[0].Says());
    for (size_t i = 1; i < runs.size(); ++i) line("an earlier run", runs[i].record.Get("started") + ": " + runs[i].Says());
    line("launcher", std::string(RUBICONVR_VERSION) + " (" + (RUBICONVR_COMMIT[0] ? RUBICONVR_COMMIT : "unknown") + ")");
    line("mod", asiVersion);
    line("game", gameVersion);
    if (system.empty()) line("Windows", WindowsVersion());
    for (const auto& [name, value] : system) line(Utf8(name), Utf8(value));
    const std::string newest = logs.empty() ? "" : logs[0].text;
    std::string headset = LineOf(newest, "xr: runtime ");
    std::string launcherLog;
    Read(folders.data + L"launcher.log", 0, kMega, &launcherLog);
    if (headset.empty()) headset = LineOf(launcherLog, "headset: runtime ");
    line("headset", headset);
    line("the game's folder", FolderIsLike(folders.game));
    line("the launcher's folder", FolderIsLike(folders.launcher));
    t += "the mod's logs in here:\r\n" + (logsAre.empty() ? "  none\r\n" : logsAre);
    t += "\r\nTaken out: the Windows user, this PC's name, the Steam account, network and e-mail addresses, private folders.\r\n"
         "Never in it: saves, pictures, the game's memory. It was sent by nobody but you.\r\n";
    pack.Add("report.txt", L"the summary: versions, headset, how it ended", t);
    made.summary = Wide(scrubber.Clean(t));

    for (size_t i = 0; i < runs.size(); ++i) {
        pack.Add(i == 0 ? "run.txt" : "run-earlier-" + std::to_string(i) + ".txt", i == 0 ? L"how the last run ended" : L"how an earlier run ended", runs[i].text);
    }
    for (const Text& l : logs) pack.Add(l.name, l.what, l.text);
    if (!launcherLog.empty()) pack.Add("launcher.log", L"what the launcher did", launcherLog);
    std::string text;
    if (Read(folders.data + L"launcher.ini", 65536, 0, &text)) pack.Add("launcher.ini", L"your choices in the launcher", text);
    // Our switch files, by our own name only. A part switched off by hand ends in .off.
    size_t switches = 0;
    if (!folders.game.empty()) {
        for (const std::wstring& f : Files(folders.game + L"rubiconvr_*.txt*")) {
            const std::string name = Utf8(f);
            const bool ours = f.size() < 64 && std::all_of(f.begin(), f.end(), [](wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'_' || c == L'.'; }) &&
                              (name.ends_with(".txt") || name.ends_with(".txt.off"));
            if (!ours || ++switches > 80 || !Read(folders.game + f, 65536, 0, &text)) continue;
            pack.Add("switches/" + name, L"a setting of the mod", text);
        }
    }

    made.items = pack.items;
    made.folder = folders.data + L"reports\\";
    CreateDirectoryW(folders.data.c_str(), nullptr);
    CreateDirectoryW(made.folder.c_str(), nullptr);
    const std::wstring stem = L"rubicon-report-" + launch::BackupName(now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
    const std::string bytes = pack.zip.Finish();
    HANDLE file = INVALID_HANDLE_VALUE;
    for (int i = 1; i < 100 && file == INVALID_HANDLE_VALUE; ++i) {  // never over another one
        made.zip = made.folder + stem + (i > 1 ? L"-" + std::to_wstring(i) : L"") + L".zip";
        file = CreateFileW(made.zip.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_EXISTS) break;
    }
    DWORD written = 0;
    made.ok = file != INVALID_HANDLE_VALUE && WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) && written == bytes.size();
    const DWORD error = GetLastError();
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    if (!made.ok) {
        if (file != INVALID_HANDLE_VALUE) DeleteFileW(made.zip.c_str());
        made.why = L"The report could not be written to " + made.folder + L" (Windows error " + std::to_wstring(error) + L").";
    }
    return made;
}

bool StartedFromWindow() { return g_fromWindow; }
bool KnowsWords() { return g_asked; }

bool ReportWords(int argc, wchar_t** argv, int& exitCode, const std::function<void()>& gameGone) {
    g_asked = true;
    for (int i = 1; argv && i < argc; ++i) {
        if (launch::IEquals(argv[i], L"--start")) g_fromWindow = false;
        if (launch::IEquals(argv[i], L"--watch")) {
            exitCode = runwatch::Watch(argc - i - 1, argv + i + 1, gameGone);
            return true;
        }
    }
    return false;
}

}  // namespace rv::report
