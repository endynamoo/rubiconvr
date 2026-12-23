// Installing, updating and removing with real files (src/launcher/InstallWin.cpp), in a made-up folder under the temp
// directory whose path has spaces and letters of three alphabets. The real game folder is never looked at. Run:
//   build\bin\install_disk_selftest.exe
// By hand only:
//   ... --pc              what the checks and the report say about this PC (reads only; the headset is not asked)
//   ... --github 0.0.1    looks for versions newer than that on GitHub (one GET), and fetches the newest into memory
//   ... --recycle         puts a running copy of this test into the Recycle Bin, as the end of an uninstall does
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <shlobj.h>
#include <shobjidl.h>

#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "launcher/InstallWin.h"
#include "launcher/SystemInfoWin.h"
#include "launcher/UpdateWin.h"
#include "launcher_fakes.h"

using namespace rv;
using namespace rv::install;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

struct PrintLog : Log {
    void Line(const std::string& text) override { std::printf("      %s\n", text.c_str()); }
};

std::wstring Me() {
    wchar_t path[2048]{};
    GetModuleFileNameW(nullptr, path, 2048);
    return path;
}

// Starts `exe` with a word; the caller ends it or waits.
PROCESS_INFORMATION Start(const std::wstring& exe, const std::wstring& word) {
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    std::wstring line = L"\"" + exe + L"\" " + word;
    CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, L"C:\\", &si, &pi);
    return pi;
}
void End(PROCESS_INFORMATION& pi) {
    TerminateProcess(pi.hProcess, 0);
    WaitForSingleObject(pi.hProcess, 5000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

// Every file under `dir`: its path -> its hash.
std::map<std::wstring, std::string> Picture(WinFiles& fs, const std::wstring& dir, const std::wstring& under = L"") {
    std::map<std::wstring, std::string> all;
    std::string data;
    for (const std::wstring& n : fs.Names(dir)) all[under + n] = fs.Read(dir + n, &data) ? archive::Sha256Hex(data) : "unreadable";
    for (const std::wstring& n : fs.Folders(dir)) {
        all[under + n + L"\\"] = "folder";
        for (auto& [k, v] : Picture(fs, dir + n + L"\\", under + n + L"\\")) all[k] = v;
    }
    return all;
}

void Put(WinFiles& fs, const std::wstring& path, const std::string& data) {
    fs.MakeDirs(ParentOf(path));
    fs.Write(path, data);
}

std::wstring LinkTarget(const std::wstring& link) {
    std::wstring target;
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return target;
    IShellLinkW* shell = nullptr;
    IPersistFile* file = nullptr;
    wchar_t path[MAX_PATH]{};
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shell))) && SUCCEEDED(shell->QueryInterface(IID_PPV_ARGS(&file))) &&
        SUCCEEDED(file->Load(link.c_str(), STGM_READ)) && SUCCEEDED(shell->GetPath(path, MAX_PATH, nullptr, SLGP_RAWPATH))) {
        target = path;
    }
    if (file) file->Release();
    if (shell) shell->Release();
    CoUninitialize();
    return target;
}

void All(const std::wstring& root) {
    WinFiles fs;
    PrintLog log;
    const std::wstring player = root + L"J\u00FCrgen \u0412\u043B\u0430\u0434 \u6B66\\";
    const std::wstring zip = player + L"Downloads\\RubiconVR v0.1.0 (1)\\", mod = player + L"Local\\Programs\\RubiconVR\\", data = player + L"Local\\RubiconVR\\";
    const std::wstring saves = player + L"Roaming\\ArmoredCore6\\", game = root + L"Spiele D\\steamapps\\common\\AC VI\\Game\\";
    std::string self;
    Check(fs.Read(Me(), &self) && self.size() > 10000, "this test's own program is read, to stand for RubiconVR.exe");
    const auto release = [&](const std::string& version, std::vector<std::pair<std::string, std::string>> more) {
        std::vector<std::pair<std::string, std::string>> files = {
            {"licences\\OpenXR-loader.txt", "a licence"}, {"rubiconvr.asi", "the mod " + version + std::string(3 << 20, 'm')}, {"RubiconVR.exe", self + version}};
        for (auto& m : more) files.push_back(std::move(m));
        files.push_back({"FILES.txt", fakes::ListText(version, files)});
        return files;
    };
    const auto rc1 = release("0.1.0-rc1", {{"rubiconvr_sounds.pak", "sounds"}}), rc2 = release("0.1.0-rc2", {{"rubiconvr_sounds.pak", "sounds"}});

    // The player's PC before.
    Put(fs, game + L"armoredcore6.exe", "the game");
    Put(fs, game + L"dinput8.dll", "another mod");
    Put(fs, game + L"sd\\bank.bnk", "the game's sounds");
    Put(fs, saves + L"76561190000000000\\AC60000.sl2", "the save");
    Put(fs, saves + L"GraphicsConfig.xml", "<config>\r\n<ScreenMode>FULLSCREEN</ScreenMode>\r\n<VSync>ON</VSync>\r\n</config>\r\n");
    const auto gameBefore = Picture(fs, game), savesBefore = Picture(fs, saves);

    // The zip is unpacked, Install is pressed.
    for (const auto& [name, bytes] : rc1) Put(fs, zip + WidenAscii(name), bytes);
    const Package package = OpenFolder(fs, zip);
    Check(package.ok, "the unpacked folder is whole");
    const Placed first = Place(fs, log, package, mod, L"20261224-120000", true);
    Check(first.ok && Verify(fs, mod).Bad().empty() && Verify(fs, mod).version == "0.1.0-rc1", "installed, whole");
    Check(Picture(fs, mod) == Picture(fs, zip), "the installed folder holds the zip's files and nothing else");
    Check(Picture(fs, game) == gameBefore, "nothing in the game's folder has changed");
    const std::wstring link = player + L"Rubicon Eyes.lnk";
    Check(MakeShortcut(mod + kLauncherFile, link) && launch::IEquals(LinkTarget(link), mod + kLauncherFile), "the shortcut points at the installed launcher");

    // An update while the launcher itself runs.
    PROCESS_INFORMATION running = Start(mod + kLauncherFile, L"--sleep");
    Check(running.hProcess != nullptr, "the installed launcher runs");
    const std::string bytes = fakes::MakeZip(rc2);
    const Placed update = Place(fs, log, OpenPackage(bytes, archive::Sha256Hex(bytes), "0.1.0-rc2"), mod, L"20261224-130000");
    Check(update.ok && update.launcherReplaced && Verify(fs, mod).version == "0.1.0-rc2" && Verify(fs, mod).Bad().empty(), "rc1 becomes rc2 while its launcher runs");
    Check(update.written == 3, "only the three files that differ were written");
    End(running);

    // A file somebody holds open: nothing changes.
    HANDLE held = CreateFileW((mod + L"rubiconvr.asi").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    const auto before = Picture(fs, mod);
    const std::string back = fakes::MakeZip(rc1);
    Check(!Place(fs, log, OpenPackage(back, archive::Sha256Hex(back), "0.1.0-rc1"), mod, L"20261224-140000").ok && Picture(fs, mod) == before,
          "a file in use: the install fails and every file is as it was");
    CloseHandle(held);

    // The new launcher waits for the old one.
    {
        PROCESS_INFORMATION old = Start(mod + kLauncherFile, L"--starter");
        WaitForSingleObject(old.hProcess, 15000);
        const ULONGLONG ended = GetTickCount64();
        CloseHandle(old.hThread);
        CloseHandle(old.hProcess);
        std::string said;
        for (int i = 0; i < 100 && !fs.Read(mod + L"after.txt", &said); ++i) Sleep(100);
        Check(!said.empty() && std::stoull(said) + 50 >= ended, "a launcher started by the old one waits until that has ended");
        fs.Remove(mod + L"after.txt");
        Sleep(300);
    }

    // The mod was played, then Uninstall.
    for (const wchar_t* n : {L"rubiconvr.log", L"rubiconvr_bridge_status.txt", L"rubiconvr_reload_plans.txt"}) Put(fs, game + n, "ours");
    Put(fs, game + L"rubiconvr_flicker\\184512-233_f48213_left_dark.png", "ours");
    Put(fs, data + L"launcher.ini", "scale=100");
    Put(fs, data + L"launcher.log", "log");
    Put(fs, data + L"runs\\20261224-120000.txt", "x");
    Put(fs, data + kLedger, gfx::LedgerText({{L"ScreenMode", L"FULLSCREEN", L"WINDOW"}, {L"VSync", L"ON", L"OFF"}}));
    Put(fs, data + L"save-backups\\20261224-120000\\AC60000.sl2", "the save");
    fs.Remove(saves + L"GraphicsConfig.xml");
    Put(fs, saves + L"GraphicsConfig.xml", "<config>\r\n<ScreenMode>WINDOW</ScreenMode>\r\n<VSync>OFF</VSync>\r\n</config>\r\n");
    SetFileAttributesW((game + L"rubiconvr.log").c_str(), FILE_ATTRIBUTE_READONLY);
    // A link in a folder of ours leads to the player's pictures.
    Put(fs, player + L"Pictures\\me.jpg", "a picture");
    Put(fs, mod + L"rubiconvr-update\\half.bin", "x");
    const std::wstring junction = L"cmd /c mklink /J \"" + mod + L"rubiconvr-update\\link\" \"" + player + L"Pictures\" >nul";
    const bool linked = _wsystem(junction.c_str()) == 0;
    Check(linked, "a link is laid in a folder of ours");
    running = Start(mod + kLauncherFile, L"--sleep");
    const install::Places at{mod, game, data, saves, link};
    const Removal plan = PlanRemoval(fs, at, {});
    const Removed gone = Remove(fs, log, plan, at);
    Check(gone.ok && gone.graphicsBack && gone.folderIsOurs, "Uninstall worked, with the launcher still running");
    Check(Picture(fs, game) == gameBefore, "the game's folder is exactly as it was before the mod");
    Check(Picture(fs, saves) == savesBefore, "so are the saves and the game's settings");
    Check(fs.Exists(player + L"Pictures\\me.jpg"), "what a link pointed to is untouched");
    Check(!fs.Exists(link) && Picture(fs, mod).size() == 1, "in the mod's folder only the running launcher is left, and the shortcut is gone");
    const auto left = Picture(fs, data);
    Check(left.size() == 3 && left.count(L"save-backups\\20261224-120000\\AC60000.sl2"), "of the data only the saves' backup stays");
    End(running);
}

int Pc() {
    for (const auto& [name, text] : sysinfo::Collect()) std::printf("%ls: %ls\n", name.c_str(), text.c_str());
    return 0;
}

int GitHub(const std::string& version) {
    PrintLog log;
    update::WinHttp http;
    const update::Found f = update::Look(http, log, version);
    for (const update::Release& r : f.newer) {
        std::printf("%s, %lld bytes\n", r.tag.c_str(), r.size);
        for (const std::string& l : update::NoteLines(r.notes, 12)) std::printf("  %s\n", l.c_str());
    }
    if (!f.newer.empty()) std::printf("fetched whole: %s\n", update::Fetch(http, log, f.newer.front()).ok ? "yes" : "no");
    return f.ok ? 0 : 1;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const std::wstring word = argc > 1 ? argv[1] : L"";
    if (word == L"--sleep") {
        Sleep(60000);
        return 0;
    }
    if (word == L"--starter") {
        StartAfterThis(Me());
        Sleep(700);
        return 0;
    }
    if (word == L"--after") {
        WinFiles fs;
        if (WaitForOld()) fs.Write(ParentOf(Me()) + L"after.txt", std::to_string(GetTickCount64()));
        return 0;
    }
    if (word == L"--pc") return Pc();
    if (word == L"--github") return GitHub(argc > 2 ? NarrowAscii(argv[2]) : "0.0.1");

    WinFiles fs;
    wchar_t temp[MAX_PATH + 1]{};
    GetTempPathW(MAX_PATH + 1, temp);
    const std::wstring root = std::wstring(temp) + L"rubiconvr-selftest-" + std::to_wstring(GetCurrentProcessId()) + L"\\";
    if (fs.Exists(root)) {
        std::printf("FAIL: %ls is there already\n", root.c_str());
        return 1;
    }
    if (word == L"--recycle") {
        fs.MakeDirs(root);
        const std::wstring copy = root + L"rubiconvr-selftest.exe";
        CopyFileW(Me().c_str(), copy.c_str(), TRUE);
        PROCESS_INFORMATION running = Start(copy, L"--sleep");
        Sleep(500);
        Check(PutAway(copy), "a running program goes into the Recycle Bin");
        Check(!fs.Exists(copy) && WaitForSingleObject(running.hProcess, 0) == WAIT_TIMEOUT, "it still runs, and its folder is empty");
        End(running);
    } else {
        All(root);
    }
    Check(fs.RemoveTree(root), "the made-up folder is taken away again");
    std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures;
}
