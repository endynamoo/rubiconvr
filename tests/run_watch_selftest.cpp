// The watcher and the report, end to end, on a small program of our own (never the game). This exe is all three: the
// test, the "game" (--child <how>) and, as RubiconVR.exe is, the watcher (--watch). The child holds the mod's real
// breadcrumb (platform/CrumbLive.cpp's Attach) and then closes in order, quits, crashes, freezes, or is ended from outside.
// Everything is written below one new folder in %TEMP%, with a space and letters outside A to Z in its name. Run:
//   build\bin\run_watch_selftest.exe
// With `--report <data folder> <game folder> <launcher folder>` (each ends in a backslash) it makes one report of real logs.
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "common/Crumb.h"
#include "director/Director.h"
#include "launcher/Report.h"
#include "launcher/RunRecord.h"
#include "launcher/RunWatch.h"
#include "platform/CrumbLive.h"
#include "render/PresentHook.h"
#include "zip_read.h"

// What CrumbLive.cpp needs of the mod.
namespace rv {
void Log(const char* format, ...) {
    char text[1024];
    va_list args;
    va_start(args, format);
    const int n = std::vsnprintf(text, sizeof(text) - 1, format, args);
    va_end(args);
    if (n <= 0) return;
    text[n] = '\n';
    crumb::Line(text, static_cast<size_t>(n) + 1);
}
void LogFlush() {}
}  // namespace rv
namespace rv::presenthook {
ID3D12Device* Device() { return nullptr; }
HWND Window() { return nullptr; }
}  // namespace rv::presenthook

using namespace rv;

namespace {
int g_failures = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

std::wstring Self() {
    std::wstring exe(32768, L'\0');
    exe.resize(GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size())));
    return exe;
}

void Frames(int count) {
    for (int i = 0; i < count; ++i) {
        crumb::FrameNow();
        Sleep(10);
    }
}

#pragma warning(push)
#pragma warning(disable : 4702)
int Child(const std::wstring& how) {
    // Windows' own entry is wanted for one of them; the others crash without a word.
    SetErrorMode(how == L"crash-entry" ? 0 : SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);  // a shell may hand its own down
    if (how == L"no-mod") return 0;
    crumb::Attach();
    Log("loader: hello from the child");
    if (how == L"no-picture") {
        crumb::ExitCalled(0);
        ExitProcess(0);
    }
    crumb::Headset(1, GetTickCount64());
    crumb::HeadsetState(5);
    const bool menu = how == L"quit-menu";
    crumb::Scene(static_cast<uint32_t>(menu ? director::State::Briefing : director::State::Play));
    for (int i = 0; i < 40; ++i) crumb::HeadsetFrame(how != L"black");
    Frames(60);
    Log("child: the last words");
    crumb::At(crumb::Place::RightEye);
    if (how == L"close" || how == L"crash-closing" || how == L"cut-closing") {
        crumb::CloseAsked();
        crumb::WindowGone();
        if (how == L"close") Sleep(2500);  // as the game: long without a picture on its way out
        if (how == L"cut-closing") TerminateProcess(GetCurrentProcess(), 1);
    }
    if (how == L"crash" || how == L"crash-entry") *reinterpret_cast<volatile int*>(8) = 1;
    if (how == L"abort") __fastfail(FAST_FAIL_FATAL_APP_EXIT);
    if (how == L"hang" || how == L"kill") Sleep(how == L"hang" ? INFINITE : 60000);
    crumb::ExitCalled(0);
    if (how == L"crash-closing") *reinterpret_cast<volatile int*>(8) = 1;
    crumb::Detached();
    ExitProcess(0);
}
#pragma warning(pop)

std::string ReadAll(const std::wstring& path) {
    std::ifstream in(path.c_str(), std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
void Write(const std::wstring& path, const std::string& text) { std::ofstream(path.c_str(), std::ios::binary).write(text.data(), static_cast<std::streamsize>(text.size())); }

std::vector<std::wstring> List(const std::wstring& pattern) {
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW d{};
    HANDLE f = FindFirstFileW(pattern.c_str(), &d);
    if (f == INVALID_HANDLE_VALUE) return names;
    do names.push_back(d.cFileName);
    while (FindNextFileW(f, &d));
    FindClose(f);
    return names;
}

std::wstring g_data;
DWORD g_pid = 0;

struct Result {
    run::Record record;
    bool began = false, page = false, gone = false;
    DWORD code = 0;
};

Result Play(const wchar_t* how, bool window, DWORD endAfterMs = 0) {
    Result r;
    std::map<std::wstring, bool> before;
    for (const std::wstring& n : List(g_data + L"runs\\*.txt")) before[n] = true;
    HANDLE page = CreateEventW(nullptr, TRUE, FALSE, L"Local\\RubiconVR_test_page");
    HANDLE gone = CreateEventW(nullptr, TRUE, FALSE, L"Local\\RubiconVR_test_gone");
    ResetEvent(page), ResetEvent(gone);
    std::wstring line = L"\"" + Self() + L"\" --child " + how;
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return r;
    g_pid = pi.dwProcessId;
    runwatch::Start start;
    start.dataDir = g_data;
    start.mod = "9.9.9 (test)";
    start.fromWindow = window;
    start.log = [](const std::string& s) { std::printf("      %s\n", s.c_str()); };
    r.began = runwatch::Begin(pi.hProcess, pi.dwProcessId, start);
    ResumeThread(pi.hThread);
    if (endAfterMs && WaitForSingleObject(pi.hProcess, endAfterMs) == WAIT_TIMEOUT) TerminateProcess(pi.hProcess, 1);  // our own child
    if (WaitForSingleObject(pi.hProcess, 30000) == WAIT_TIMEOUT) TerminateProcess(pi.hProcess, 77);
    GetExitCodeProcess(pi.hProcess, &r.code);
    for (int i = 0; i < 300 && runwatch::Watched(pi.dwProcessId); ++i) Sleep(100);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    for (const std::wstring& n : List(g_data + L"runs\\*.txt")) {
        if (!before.count(n)) r.record = run::Parse(ReadAll(g_data + L"runs\\" + n));
    }
    // A bad end: the page may take its time to start, and must not be counted for the next child.
    r.page = WaitForSingleObject(page, window ? (r.record.Get("bad") == "yes" ? 20000 : 3000) : 0) == WAIT_OBJECT_0;
    r.gone = WaitForSingleObject(gone, 0) == WAIT_OBJECT_0;
    CloseHandle(page);
    CloseHandle(gone);
    std::printf("      %ls: exit code 0x%08lX, \"%s\"\n", how, r.code, r.record.Get("says").c_str());
    return r;
}

std::string Narrow(const std::wstring& t) {
    std::string out(t.size() * 4, '\0');
    out.resize(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, t.c_str(), static_cast<int>(t.size()), out.data(), static_cast<int>(out.size()), nullptr, nullptr)));
    return out;
}

void Expect(const wchar_t* how, const char* verdict, DWORD endAfterMs = 0) {
    const Result r = Play(how, false, endAfterMs);
    Check(r.began && r.gone && !r.page && r.record.Get("verdict") == verdict,
          "a child that does \"" + Narrow(how) + "\": " + verdict + ", no window opened (got " + r.record.Get("verdict") + ")");
}

void TheReport(const std::wstring& root) {
    const std::wstring game = root + L"Spiele\\steamapps\\common\\AC6\\Game\\", launcher = root + L"VR Mods\\";
    for (const wchar_t* d : {L"Spiele", L"Spiele\\steamapps", L"Spiele\\steamapps\\common", L"Spiele\\steamapps\\common\\AC6", L"Spiele\\steamapps\\common\\AC6\\Game", L"VR Mods"})
        CreateDirectoryW((root + d).c_str(), nullptr);
    wchar_t user[256]{}, pc[256]{}, profile[MAX_PATH]{};
    DWORD n = 256;
    GetUserNameW(user, &n);
    n = 256;
    GetComputerNameExW(ComputerNameDnsHostname, pc, &n);
    GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH);
    // Planted: this PC's own user, name and folders, and ids and addresses made up.
    const std::string planted = "find: " + Narrow(game) + "x.dll\r\nload " + Narrow(profile) + "\\Pictures\\a.png\r\nby " + Narrow(user) + " on " + Narrow(pc) +
                                "\r\nsave 76561198012345678 [U:1:52079950] from 192.168.7.31 and fe80::1c2d:3e4f mail raven@example.com\r\nload Q:\\Privatkram\\Fotos\\hook.dll\r\n";
    std::string log = "Rubicon Eyes (RubiconVR)\r\n[18:58:17.499] loader: host armoredcore6.exe, file version 1.9.0.0, process " + std::to_string(g_pid) +
                      "\r\n[18:58:17.500] bridge: game 1.9.0.0, the known build" +
                      "\r\n[18:58:18.630] xr: runtime VirtualDesktopXR 1.0.9, headset Quest 3, up to 16 layers a frame\r\n" + planted;
    Write(game + L"rubiconvr.log", log);
    Write(game + L"rubiconvr.1.log", "an older one\r\n" + planted);
    Write(game + L"rubiconvr_hud.txt", "on\r\n");
    Write(game + L"rubiconvr_aim.txt.off", planted);
    Write(game + L"rubiconvr_notes of " + user + L".txt", "not ours");
    Write(game + L"other.txt", "not ours");
    Write(g_data + L"launcher.log", planted);
    Write(g_data + L"launcher.ini", "scale=100\r\n");

    const report::LastRun before = report::ReadLastRun(g_data);
    Check(before.any && before.bad && !before.running && !before.reported && before.says.find(L"crashed") != std::wstring::npos, "the last run is read: it crashed, no report yet");
    const ULONGLONG t = GetTickCount64();
    const report::Made made = report::Make({g_data, game, launcher}, {{L"Graphics card", L"Test card, driver 32.0.15.6636"}});
    std::printf("      the report took %llu ms: %s\n", GetTickCount64() - t, Narrow(made.zip).c_str());
    Check(made.ok, "the report is made");
    const auto files = ziptest::Unzip(ReadAll(made.zip));
    Check(files.size() == made.items.size() && files.size() >= 8, "the zip holds what the player is shown: " + std::to_string(files.size()) + " files");
    std::string all;
    for (const auto& [name, text] : files) {
        std::printf("      %s, %zu bytes\n", name.c_str(), text.size());
        all += name + "\n" + text + "\n";
    }
    Check(files.count("switches/rubiconvr_hud.txt") && files.count("switches/rubiconvr_aim.txt.off") && files.count("run.txt") && files.count("rubiconvr.1.log"), "switches, runs and logs are in it");
    auto lower = [](std::string s) {
        for (char& c : s) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
        return s;
    };
    const std::string low = lower(all);
    int left = 0;
    for (const std::string& secret : {Narrow(user), Narrow(pc), std::string("76561198012345678"), std::string("52079950"), std::string("192.168.7.31"), std::string("1c2d:3e4f"), std::string("raven@"),
                                      std::string("privatkram"), std::string("fotos"), std::string("spiele"), std::string("vr mods"), std::string("not ours")}) {
        if (secret.size() >= 2 && low.find(lower(secret)) != std::string::npos) {
            ++left;
            std::printf("      still there: a planted value of %zu letters\n", secret.size());
        }
    }
    Check(files.count("rubiconvr.log") && files.at("rubiconvr.log").find("bridge: game 1.9.0.0") != std::string::npos, "the game's version is not taken for an address");
    Check(left == 0, "no planted private value is in any file or name of it");
    const std::string sum = files.count("report.txt") ? files.at("report.txt") : "";
    Check(sum.find("The game crashed") != std::string::npos && sum.find("game: 1.9.0.0") != std::string::npos && sum.find("VirtualDesktopXR 1.0.9, headset Quest 3") != std::string::npos && sum.find("Test card, driver 32.0.15.6636") != std::string::npos &&
              sum.find("with spaces, with letters outside A to Z") != std::string::npos,
          "the summary says how it ended, the headset, the card and what the folders are like");
    std::printf("%s", sum.c_str());
    Check(report::ReadLastRun(g_data).reported, "and the last run counts as reported");
    Check(!report::Make({L"", game, launcher}).ok, "no data folder: said, no crash");
    const report::Made second = report::Make({g_data, L"", launcher});
    Check(second.ok && second.zip != made.zip, "the game not found, and a second one in the same second: a report of its own");
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    int code = 0;
    if (report::ReportWords(argc, argv, code, [] {
            if (HANDLE e = OpenEventW(EVENT_MODIFY_STATE, FALSE, L"Local\\RubiconVR_test_gone")) SetEvent(e), CloseHandle(e);
        }))
        return code;
    if (argc >= 3 && std::wstring(argv[1]) == L"--child") return Child(argv[2]);
    if (argc >= 3 && std::wstring(argv[1]) == L"--page") {
        if (HANDLE e = OpenEventW(EVENT_MODIFY_STATE, FALSE, L"Local\\RubiconVR_test_page")) SetEvent(e), CloseHandle(e);
        return 0;
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc == 5 && std::wstring(argv[1]) == L"--report") {
        const ULONGLONG t = GetTickCount64();
        const report::Made made = report::Make({argv[2], argv[3], argv[4]});
        std::printf("%s in %llu ms\n", made.ok ? Narrow(made.zip).c_str() : Narrow(made.why).c_str(), GetTickCount64() - t);
        return made.ok ? 0 : 1;
    }
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring root = std::wstring(temp) + L"rv run watch J\u00f6rg \u6a5f " + std::to_wstring(GetCurrentProcessId()) + L"\\";
    if (!CreateDirectoryW(root.c_str(), nullptr)) return 1;
    g_data = root + L"data\\";
    std::printf("folder: %s\n", Narrow(root).c_str());

    Check(!report::ReadLastRun(g_data).any, "a new player: no last run, nothing asked");
    Expect(L"close", "closed");
    Expect(L"quit-menu", "closed");
    Expect(L"quit-play", "closed-itself");
    Expect(L"abort", "crashed");
    Expect(L"crash-closing", "crashed-closing");
    Expect(L"cut-closing", "stopped-closing");
    Expect(L"kill", "stopped", 1500);
    Expect(L"hang", "froze", 14000);
    Expect(L"no-picture", "no-picture");
    Expect(L"no-mod", "no-mod");
    const Result black = Play(L"black", true);
    Check(black.record.Get("headset") == "focused, 40 frames sent, 0 with a picture", "a black headset is written down: " + black.record.Get("headset"));
    const Result fine = Play(L"close", true);
    Check(fine.record.Get("verdict") == "closed" && !fine.page, "from the window, closed in order: nothing opens");
    const Result crash = Play(L"crash-entry", true);
    Check(crash.record.Get("verdict") == "crashed" && crash.page, "from the window, a crash: the launcher is opened on its Report page");
    Check(crash.record.Get("exit code") == "0xC0000005, access violation", "its exit code: " + crash.record.Get("exit code"));
    Check(crash.record.Get("last step") == crumb::PlaceName(static_cast<uint32_t>(crumb::Place::RightEye)), "where it stood: " + crash.record.Get("last step"));
    Check(crash.record.lines.find("child: the last words") != std::string::npos, "the log's last words outlive the crash");
    const std::string entry = crash.record.Get("Windows' entry");
    Check(entry.find("run_watch_selftest.exe") == 0 && entry.find("code 0xc0000005") != std::string::npos, "Windows' own entry: " + entry);
    Check(List(g_data + L"runs\\*.txt").size() == 10, "ten runs are kept, of thirteen");
    TheReport(root);

    // A watcher that went down with the PC: the record still says "running" and nobody watches.
    Write(g_data + L"runs\\29991231-235959.txt", "rubicon run 1\r\nverdict: running\r\nprocess: 4\r\nstarted: x\r\n");
    const report::LastRun lost = report::ReadLastRun(g_data);
    Check(lost.any && lost.bad && !lost.running && lost.says.find(L"broke off") != std::wstring::npos, "a record that breaks off: lost, worth a report");
    Write(g_data + L"runs\\29991231-235959.txt", "");
    Check(!report::ReadLastRun(g_data).any, "an empty record: nothing said");

    if (!g_failures) {  // the folder this run made; after a failure it stays, for a look
        std::error_code error;
        std::filesystem::remove_all(root, error);
    }
    std::printf("run_watch_selftest: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
