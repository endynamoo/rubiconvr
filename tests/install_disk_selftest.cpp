// Installing, updating and removing with real files (src/launcher/InstallWin.cpp), in a made-up folder beside
// this test whose path has spaces and letters of three alphabets. install_stand_in_1.exe and _2.exe are its RubiconVR.exe. The real game folder is never looked at. Run:
//   build\bin\install_disk_selftest.exe
// By hand only:
//   ... --pc              what the checks and the report say about this PC (reads only; the headset is not asked)
//   ... --github 0.0.1    looks for versions newer than that on GitHub (one GET), and fetches the newest into memory
//   ... --packages A B    installs the package in folder A, updates it to the one in B (each make_package.ps1's -Out)
//   ... --https           fetches a small public file with a known hash from GitHub into memory (says nothing of this project)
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

#include "launcher/Addon.h"
#include "launcher/CardWin.h"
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
    std::string programs[2];
    Check(fs.Read(ParentOf(Me()) + L"install_stand_in_1.exe", &programs[0]) && fs.Read(ParentOf(Me()) + L"install_stand_in_2.exe", &programs[1]) && programs[0] != programs[1],
          "two programs to stand for RubiconVR.exe");
    const auto release = [&](const std::string& version, std::vector<std::pair<std::string, std::string>> more) {
        std::vector<std::pair<std::string, std::string>> files = {
            {"licences\\OpenXR-loader.txt", "a licence"}, {"rubiconvr.asi", "the mod " + version + std::string(3 << 20, 'm')}, {"RubiconVR.exe", programs[version == "0.1.0-rc2"]}};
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

    // One file damaged, one gone: Repair writes these two and no other.
    {
        const auto whole = Picture(fs, mod);
        Put(fs, mod + L"licences\\OpenXR-loader.txt", "damaged");
        fs.Remove(mod + L"rubiconvr.asi");
        Check(Verify(fs, mod).Bad().size() == 2, "a damaged and a missing file are found");
        const Placed repair = Place(fs, log, OpenPackage(bytes, archive::Sha256Hex(bytes), "0.1.0-rc2"), mod, L"20261224-150000", true);
        Check(repair.ok && repair.written == 2 && !repair.launcherReplaced && Verify(fs, mod).Bad().empty(), "Repair puts back these two and no other");
        auto now = Picture(fs, mod);
        std::erase_if(now, [](const auto& f) { return f.first.starts_with(L"rubiconvr-before-"); });
        auto then = whole;
        std::erase_if(then, [](const auto& f) { return f.first.starts_with(L"rubiconvr-before-"); });
        Check(now == then, "and the folder is as it was before the damage");
    }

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

// The project's own packages (tools/make_package.ps1), each a folder with the zip, SHA256SUMS.txt and `files`: the first is
// installed from its unpacked files, the next ones update it from their zips, in a made-up folder.
void Packages(const std::wstring& root, const std::vector<std::wstring>& folders) {
    WinFiles fs;
    PrintLog log;
    const std::wstring mod = root + L"Programme \u6B66\\RubiconVR\\";
    int second = 10;
    for (const std::wstring& given : folders) {
        const std::wstring out = given + L"\\";
        const std::wstring stamp = L"20261224-1200" + std::to_wstring(second++);
        const Package loose = OpenFolder(fs, out + L"files\\");
        Check(loose.ok, ("the unpacked files are a whole package: " + loose.list.version + loose.error).c_str());
        const std::string version = loose.list.version, name = "RubiconVR-v" + version + ".zip";
        std::string zip, sums;
        Check(fs.Read(out + WidenAscii(name), &zip) && fs.Read(out + L"SHA256SUMS.txt", &sums), "the zip and its hash are read");
        const Package packed = OpenPackage(zip, update::SumOf(sums, name), version);
        Check(packed.ok && packed.bytes == loose.bytes, ("the zip is checked and holds the same files" + (packed.ok ? std::string() : ": " + packed.error)).c_str());
        const bool first = second == 11;
        const Placed p = Place(fs, log, first ? loose : packed, mod, stamp, first);
        const Report now = Verify(fs, mod);
        Check(p.ok && now.version == version && now.Bad().empty(), ("installed, whole: " + version).c_str());
    }
}

int Pc() {
    for (const auto& [name, text] : sysinfo::Collect()) std::printf("%ls: %ls\n", name.c_str(), text.c_str());
    const std::vector<card::Card> cards = card::Cards();
    for (const card::Card& c : cards) std::printf("DXGI: %ls, vendor 0x%04X, %llu MB%s\n", c.name.c_str(), c.vendor, static_cast<unsigned long long>(c.memory >> 20), c.software ? ", software" : "");
    const card::Card one = card::Pick(cards);
    constexpr const char* dlss[] = {"yes", "no", "the mod decides"};
    std::printf("For the upscalers: %ls. DLSS: %s. FSR: %ls\n", one.name.c_str(), dlss[static_cast<int>(card::DlssOn(one))], card::FsrLine(one).c_str());
    return 0;
}

// The DLSS add-on (src/launcher/Addon.h) with real files, one of them as large as NVIDIA's.
void Dlss(const std::wstring& root) {
    WinFiles fs;
    PrintLog log;
    const std::wstring mod = root + L"DLSS \u6B66\\RubiconVR\\";
    const std::string version = "0.1.0-rc1";
    for (const auto& [name, data] : fakes::Release(version)) Put(fs, mod + WidenAscii(name), data);
    const auto before = Picture(fs, mod);
    std::string large(59000000, '\0');
    uint32_t seed = 7;
    for (char& c : large) seed = seed * 1664525u + 1013904223u, c = static_cast<char>(seed >> 24);
    const auto files = [&](const std::string& ours) {
        return std::vector<std::pair<std::string, std::string>>{{"nvngx_dlss.dll", large}, {"rubiconvr_dlss.dll", ours}, {"DLSS-README.txt", "read me"},
                                                                {"licences\\NVIDIA-DLSS-SDK.txt", "a licence"}, {"licences\\NVIDIA-DLSS-third-party.txt", "notices"}};
    };
    const std::string one = fakes::MakeZip(files("one")), two = fakes::MakeZip(files("two"));
    const ULONGLONG start = GetTickCount64();
    const addon::Package first = addon::Open(one, archive::Sha256Hex(one), version), second = addon::Open(two, archive::Sha256Hex(two), "0.1.0-rc2");
    const ULONGLONG opened = GetTickCount64();
    Check(first.ok && second.ok, "an add-on of 59 MB passes the limits");
    Check(addon::Place(fs, log, first, mod).ok, "it goes in");
    const ULONGLONG placed = GetTickCount64();
    Check(addon::Look(fs, mod, version).state == addon::State::Whole, "and is whole on the disk");
    std::printf("      twice opened in %llu ms, put in in %llu ms, looked through in %llu ms\n", opened - start, placed - opened, GetTickCount64() - placed);
    const auto was = Picture(fs, mod);
    Check(was.size() == before.size() + 6, "six files more, no folder left over");
    // As the game has it open.
    HANDLE held = CreateFileW((mod + kDlssFile).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    const addon::Placed busy = addon::Place(fs, log, second, mod);
    Check(held != INVALID_HANDLE_VALUE && !busy.ok && busy.error.find("in use") != std::string::npos, "with a file in use it does not go in");
    CloseHandle(held);
    Check(Picture(fs, mod) == was, "... and all is as it was");
    Check(addon::Place(fs, log, second, mod).ok && addon::Look(fs, mod, "0.1.0-rc2").state == addon::State::Whole && addon::Look(fs, mod, version).state == addon::State::Other, "let go of: the other version takes its place");
    Check(addon::Remove(fs, log, mod) && Picture(fs, mod) == before, "off again: only its own files went");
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
    if (!f.newer.empty() && f.newer.front().dlss.empty()) std::printf("no DLSS add-on on it\n");
    if (!f.newer.empty() && !f.newer.front().dlss.empty()) std::printf("its DLSS add-on, fetched whole: %s\n", addon::Fetch(http, log, f.newer.front()).ok ? "yes" : "no");
    return f.ok ? 0 : 1;
}

// The network code on the real network, with somebody else's public release and a plain name: https, a redirect to GitHub's
// download server, the progress, the limit, and the refusal of any other server.
void Https() {
    update::WinHttp http(L"https-selftest");
    std::string body, error;
    size_t steps = 0;
    const std::string path = "/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz";
    const bool ok = http.Get("github.com", path, 8u << 20, &body, &error, [](void* n, size_t, size_t) { return ++*static_cast<size_t*>(n), true; }, &steps);
    std::printf("      %zu bytes in %zu steps %s\n", body.size(), steps, error.c_str());
    Check(ok && steps > 1 && archive::Sha256Hex(body) == "9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23", "a file comes whole through a redirect");
    Check(!http.Get("github.com", path, 100000, &body, &error) && body.empty() && error.find("larger") != std::string::npos, "a file over the limit is not taken");
    Check(!http.Get("github.com", "/madler/zlib/archive/refs/tags/v1.3.1.zip", 8u << 20, &body, &error) && error.find("not GitHub") != std::string::npos,
          "a redirect to a server that is not on the list is not followed");
    Check(!http.Get("example.com", "/", 1000, &body, &error), "nor is any other server asked");
    Check(!http.Get("github.com", "/madler/zlib/releases/download/v0/none.zip", 1000, &body, &error) && error.find("404") != std::string::npos, "a missing file is said to be missing");
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const std::wstring word = argc > 1 ? argv[1] : L"";
    if (word == L"--pc") return Pc();
    if (word == L"--https") return Https(), g_failures;
    if (word == L"--github") return GitHub(argc > 2 ? NarrowAscii(argv[2]) : "0.0.1");

    WinFiles fs;
    const std::wstring root = ParentOf(Me()) + L"install test " + std::to_wstring(GetCurrentProcessId()) + L"\\";
    if (fs.Exists(root)) {
        std::printf("FAIL: %ls is there already\n", root.c_str());
        return 1;
    }
    if (word == L"--packages") {
        std::vector<std::wstring> folders;
        for (int i = 2; i < argc; ++i) folders.emplace_back(argv[i]);
        Packages(root, folders);
    } else {
        All(root);
        Dlss(root);
    }
    Check(fs.RemoveTree(root), "the made-up folder is taken away again");
    std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures;
}
