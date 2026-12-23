// The launcher's checks before a start (src/launcher/Preflight.h), what it tells about the PC (SystemInfo.h), and the big
// button's stages from the opened zip to Play (Setup.h). Run:
//   build\bin\preflight_selftest.exe
#include <cstdio>
#include <set>
#include <string>
#include <vector>

#include "bridge/Addresses.h"
#include "launcher/Preflight.h"
#include "launcher/Setup.h"

using namespace rv;
using namespace rv::preflight;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// A player's PC with nothing wrong.
Facts Good() {
    Facts f;
    f.version = "0.1.0-rc1";
    f.files.list = f.files.modThere = f.files.soundsListed = true;
    f.files.version = f.version;
    f.files.files = {{L"rubiconvr.asi", install::State::Whole}, {L"RubiconVR.exe", install::State::Whole}, {L"LICENSE.txt", install::State::Whole}, {L"rubiconvr_sounds.pak", install::State::Whole}};
    f.files.sounds = install::State::Whole;
    f.steamFound = f.gameFound = true;
    f.build = kKnown;
    f.programs.steamRunning = true;
    f.runtime = {L"C:\\Program Files\\Virtual Desktop Streamer\\OpenXR\\virtualdesktop-openxr.json", true, true, L"Virtual Desktop"};
    f.answer = Answer::Found;
    f.headset = L"Meta Quest 3";
    f.eyeWidth = 3072;
    f.eyeHeight = 3216;
    f.drive = L"C:";
    f.freeBytes = 100ull << 30;
    f.neededBytes = 20ull << 20;
    return f;
}

Level Of(const Facts& f, Id id) {
    const auto checks = Checks(f);
    const preflight::Check* c = Find(checks, id);
    return c ? c->level : Level::Ready;
}

// Changes one thing and says what becomes of it: the check, how bad, and the button.
template <typename F>
void One(const char* what, Id id, Level level, Mend mend, F&& change) {
    Facts f = Good();
    change(f);
    const auto checks = Checks(f);
    const preflight::Check* c = Find(checks, id);
    const bool ok = c && c->level == level && c->action == mend && Worst(checks) == level && !c->mend.empty();
    Check(ok, what);
    if (c && !ok) std::printf("      %ls: %ls\n", c->name.c_str(), c->Text().c_str());
}

void Rules() {
    Check(Worst(Checks(Good())) == Level::Ready, "a PC with nothing wrong: every check is ready");
    One("the mod is missing: stop, Repair", Id::Mod, Level::Stop, Mend::Repair, [](Facts& f) { f.files.modThere = false; });
    One("a changed file: warning, Repair", Id::Mod, Level::Warn, Mend::Repair, [](Facts& f) { f.files.files[2].state = install::State::Changed; });
    One("no recorded sounds: warning, Repair", Id::Sounds, Level::Warn, Mend::Repair, [](Facts& f) { f.files.sounds = install::State::Missing; });
    One("a damaged DLSS: warning, Fetch", Id::Dlss, Level::Warn, Mend::Dlss, [](Facts& f) { f.dlss.state = addon::State::Damaged, f.dlss.bad = {L"nvngx_dlss.dll"}; });
    One("a DLSS of another version: warning, Fetch", Id::Dlss, Level::Warn, Mend::Dlss, [](Facts& f) { f.dlss.state = addon::State::Other, f.dlss.version = "0.0.9"; });
    One("no Steam: stop", Id::Steam, Level::Stop, Mend::Recheck, [](Facts& f) { f.steamFound = false; f.gameFound = false; });
    One("Steam does not run: stop", Id::Steam, Level::Stop, Mend::Recheck, [](Facts& f) { f.programs.steamRunning = false; });
    One("no game: stop, Browse", Id::Game, Level::Stop, Mend::Browse, [](Facts& f) { f.gameFound = false; });
    One("an older game: warning", Id::Version, Level::Warn, Mend::None, [](Facts& f) { f.build->versionMS = 0x00010008; });
    One("a newer game: warning, Update", Id::Version, Level::Warn, Mend::Update, [](Facts& f) { f.build->versionLS = 0x00010000; });
    One("another program of the same version: warning", Id::Version, Level::Warn, Mend::None, [](Facts& f) { f.build->timestamp ^= 1; });
    One("a version that does not read: warning", Id::Version, Level::Warn, Mend::None, [](Facts& f) { f.build.reset(); });
    One("Steam is at work on the game: stop", Id::Download, Level::Stop, Mend::Recheck, [](Facts& f) { f.steam = SteamState::Busy; });
    One("Steam wants to update it: warning", Id::Download, Level::Warn, Mend::Recheck, [](Facts& f) { f.steam = SteamState::Wants; });
    One("the anti-cheat runs: stop", Id::AntiCheat, Level::Stop, Mend::Recheck, [](Facts& f) { f.programs.eac = {L"EasyAntiCheat_EOS.exe"}; });
    One("the game runs: stop", Id::Running, Level::Stop, Mend::Recheck, [](Facts& f) { f.programs.gameRunning = true; });
    One("settings that do not read: warning", Id::Settings, Level::Warn, Mend::None, [](Facts& f) { f.settings = GameSettings::Unreadable; });
    One("no writing beside the game: warning", Id::Access, Level::Warn, Mend::Folder, [](Facts& f) { f.gameWritable = false; });
    One("another mod's loader: warning, Folder", Id::OtherMods, Level::Warn, Mend::Folder, [](Facts& f) { f.otherMods = {L"dinput8.dll"}; });
    One("no OpenXR runtime: stop", Id::OpenXr, Level::Stop, Mend::Recheck, [](Facts& f) { f.runtime = {}; });
    One("a runtime whose files are gone: stop", Id::OpenXr, Level::Stop, Mend::Recheck, [](Facts& f) { f.runtime.libraryThere = false; });
    One("no headset: warning only", Id::Headset, Level::Warn, Mend::Recheck, [](Facts& f) { f.answer = Answer::NoHeadset; });
    One("a runtime that does not answer: warning only", Id::Headset, Level::Warn, Mend::Recheck, [](Facts& f) { f.answer = Answer::Silent; });
    One("no room for the saves' backup: stop", Id::Disk, Level::Stop, Mend::Recheck, [](Facts& f) { f.freeBytes = 1 << 20; });
    One("little room: warning", Id::Disk, Level::Warn, Mend::Recheck, [](Facts& f) { f.freeBytes = 500 << 20; });
    One("another launcher is open: warning", Id::Copy, Level::Warn, Mend::Recheck, [](Facts& f) { f.anotherCopy = true; });
    One("programs that draw over games: warning", Id::Overlays, Level::Warn, Mend::None, [](Facts& f) { f.overlays = {L"MSI Afterburner"}; });
    Facts dev = Good();
    dev.files = {};
    dev.files.modThere = true;
    Check(Of(dev, Id::Mod) == Level::Ready, "a development build is ready");
    Facts fresh = Good();
    fresh.settings = GameSettings::None;
    Check(Worst(Checks(fresh)) == Level::Ready, "a game that was never started is no warning");
    Facts two = Good();
    two.programs.steamRunning = false;
    two.anotherCopy = true;
    Check(WorstFirst(Checks(two)).front().id == Id::Steam, "the worst comes first");
    std::set<std::wstring> words;
    bool one = true;
    for (Mend m : {Mend::Recheck, Mend::Repair, Mend::Update, Mend::Browse, Mend::Folder}) {
        const std::wstring w = Word(m);
        one = one && !w.empty() && w.find(L' ') == std::wstring::npos && words.insert(w).second;
    }
    Check(one, "every button is one word");
}

void Reading() {
    Check(kKnown.timestamp == bridge::kKnownBuild.timestamp && kKnown.imageSize == bridge::kKnownBuild.imageSize && kKnown.versionMS == bridge::kKnownBuild.versionMS &&
              kKnown.versionLS == bridge::kKnownBuild.versionLS && VersionText(kKnown) == L"1.9.0.0",
          "the game's build is the one the mod knows");
    std::string exe(0x200, '\0');
    const auto put = [&](size_t at, uint32_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) exe[at + static_cast<size_t>(i)] = static_cast<char>(v >> 8 * i);
    };
    put(0, 0x5A4D, 2);
    put(0x3C, 0x100, 4);
    put(0x100, 0x4550, 4);
    put(0x108, kKnown.timestamp, 4);
    put(0x118, 0x20B, 2);
    put(0x118 + 56, kKnown.imageSize, 4);
    Build b;
    Check(ReadBuild(exe, &b) && b.timestamp == kKnown.timestamp && b.imageSize == kKnown.imageSize, "a program's time and size are read");
    Check(!ReadBuild(exe.substr(0, 0x120), &b) && !ReadBuild("MZ", &b) && !ReadBuild("", &b), "half a program is none");
    put(0x3C, 0xFFFFFFF0u, 4);
    Check(!ReadBuild(exe, &b), "a header that points far away is none");

    const auto manifest = [](const char* flags) { return std::string("\"AppState\"\n{\n\t\"appid\"\t\t\"1888160\"\n\t\"StateFlags\"\t\t\"") + flags + "\"\n}\n"; };
    Check(StateFromManifest(manifest("4")) == SteamState::Settled, "Steam: installed");
    Check(StateFromManifest(manifest("6")) == SteamState::Wants && StateFromManifest(manifest("1030")) == SteamState::Wants, "Steam: an update waits");
    Check(StateFromManifest(manifest("1048582")) == SteamState::Busy, "Steam: downloading");
    Check(StateFromManifest(manifest("x")) == SteamState::Settled && StateFromManifest("") == SteamState::Settled, "a manifest that does not read says nothing");

    Check(LibraryPath(L"{\"file_format_version\":\"1.0.0\",\"runtime\":{\"library_path\":\"..\\\\bin\\/win64\\\\vrclient_x64.dll\"}}") == L"..\\bin/win64\\vrclient_x64.dll",
          "a runtime's library is read");
    Check(LibraryPath(L"{}").empty() && LibraryPath(L"\"library_path\": \"open").empty(), "a runtime's json without one");
    Check(LibraryFile(L"C:\\XR\\r.json", L".\\x.dll") == L"C:\\XR\\.\\x.dll" && LibraryFile(L"C:\\XR\\r.json", L"D:\\x.dll") == L"D:\\x.dll" &&
              LibraryFile(L"C:\\XR\\r.json", L"x.dll").empty(),
          "its whole path");
    Check(RuntimeName(L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\SteamVR\\steamxr_win64.json") == L"SteamVR" &&
              RuntimeName(L"C:\\Program Files\\Oculus\\Support\\oculus-runtime\\oculus_openxr_64.json") == L"Meta Quest Link" && RuntimeName(L"C:\\x\\new.json") == L"new.json",
          "a runtime has the name a player knows");

    std::string wide;
    for (const char* c = "<config>\r\n<ScreenMode>WINDOW</ScreenMode>\r\n<Resolution-WindowScreenWidth>1280</Resolution-WindowScreenWidth>\r\n</config>"; *c; ++c) {
        wide += *c;
        wide += '\0';
    }
    Check(ReadGameSettings(wide) == GameSettings::Fine && ReadGameSettings("") == GameSettings::None && ReadGameSettings("{}") == GameSettings::Unreadable,
          "the game's settings: there, none yet, unreadable");

    Check(sysinfo::NvidiaNumber(L"32.0.15.6614") == L"566.14" && sysinfo::NvidiaNumber(L"32.0.15.660") == L"506.60" && sysinfo::NvidiaNumber(L"x").empty(), "NVIDIA's own number of a driver");
    Check(sysinfo::GpuLine({L"AMD Radeon RX 9070 XT", L"32.0.21025.1024", 17095983104ull}) == L"AMD Radeon RX 9070 XT, 16 GB, driver 32.0.21025.1024", "the graphics card's line");
    Check(sysinfo::WindowsLine(26200, L"25H2") == L"Windows 11 25H2 (build 26200)" && sysinfo::WindowsLine(19045, L"22H2") == L"Windows 10 22H2 (build 19045)", "Windows' line");
    Check(sysinfo::Overlays({L"RTSS.exe", L"rtss.exe", L"explorer.exe"}) == std::vector<std::wstring>{L"RivaTuner Statistics Server"}, "programs that draw over games");
    const std::wstring home = L"C:\\Users\\J\u00FCrgen W";
    Check(sysinfo::WithoutName(L"\"c:\\users\\J\u00FCrgen W\\x\" and C:\\Users\\J\u00FCrgen Weber\\y and C:/Users/J\u00FCrgen W", home) ==
              L"\"%USERPROFILE%\\x\" and C:\\Users\\J\u00FCrgen Weber\\y and %USERPROFILE%",
          "a report never holds the player's folder name");
    Check(LoaderName(L"DInput8.dll") && !LoaderName(L"steam_api64.dll"), "another mod's loader is known by its name");
}

void Stages() {
    using namespace rv::setup;
    Now now;
    Check(Decide(now).step == Step::Looking && Decide(now).grey, "before the first look: Play, grey");
    now.looked = true;
    now.where = Where::Unpacked;
    now.facts = Good();
    now.facts.installed = false;
    now.facts.files = {};
    Check(Decide(now).step == Step::NotInstalled && Decide(now).big == Do::Install && !Decide(now).grey, "the opened zip: Install");
    now.facts.programs.steamRunning = false;
    now.facts.answer = Answer::NoHeadset;
    now.facts.runtime = {};
    Check(Decide(now).big == Do::Install, "neither Steam nor a headset is needed to install");
    now.facts.gameFound = false;
    Check(Decide(now).step == Step::NoGame && Decide(now).big == Do::Browse, "no game: Browse first");
    now.facts = Good();
    now.installedVersion = "0.1.0-rc0";
    Check(Decide(now).line.find(L"takes the place of 0.1.0-rc0") != std::wstring::npos, "over an older one: that is said");
    now.where = Where::Alone;
    Check(Decide(now).line.find(L"GitHub") != std::wstring::npos, "RubiconVR.exe alone: says that it gets the rest from GitHub");
    now.facts.programs.gameRunning = true;
    Check(Decide(now).step == Step::GameRunning && Decide(now).grey, "while the game runs nothing is installed");

    now = {};
    now.looked = true;
    now.facts = Good();
    Check(Decide(now).step == Step::Ready && Decide(now).big == Do::Play && Decide(now).line == L"Ready.", "installed, nothing wrong: Play");
    now.facts.answer = Answer::NoHeadset;
    Check(Decide(now).step == Step::Ready && Decide(now).big == Do::Play && Decide(now).line.find(L"Connect it") != std::wstring::npos, "no headset yet: Play, and a word about it");
    now.facts = Good();
    now.newer = "0.1.0-rc2";
    Check(Decide(now).step == Step::UpdateThere && Decide(now).big == Do::Play && Decide(now).update, "a newer version: still Play, and a small Update");
    now.newer.clear();
    now.facts.files.files[0].state = install::State::Changed;
    Check(Decide(now).step == Step::Wrong && Decide(now).big == Do::Repair, "the mod is damaged: Repair");
    now.facts = Good();
    now.facts.files.files[2].state = install::State::Changed;
    Check(Decide(now).step == Step::Ready && Decide(now).big == Do::Play && Decide(now).repair, "a text is damaged: Play, and a small Repair");
    now.facts = Good();
    now.facts.programs.steamRunning = false;
    Check(Decide(now).step == Step::Wrong && Decide(now).big == Do::Recheck && Decide(now).line.find(L"Steam is not running.") == 0, "Steam does not run: one sentence, Recheck");
    now.facts.programs.gameRunning = true;
    Check(Decide(now).step == Step::GameRunning && Decide(now).grey, "the game runs: grey");

    install::Report none, dev, zip, broken, unread;
    dev.modThere = true;
    zip = Good().files;
    broken = zip;
    broken.files[0].state = install::State::Missing;
    unread.listError = "x";
    unread.modThere = true;
    Check(WhereAmI(true, none) == Where::Alone && WhereAmI(true, zip) == Where::Installed && WhereAmI(true, unread) == Where::Installed && WhereAmI(false, dev) == Where::Development && WhereAmI(false, zip) == Where::Unpacked && WhereAmI(false, none) == Where::Alone &&
              WhereAmI(false, broken) == Where::Alone && WhereAmI(false, unread) == Where::Alone,
          "where the launcher lies: installed, a development build, an unpacked zip, alone");
    Check(setup::HandOver(Where::Unpacked, "0.1.0-rc1", zip) && setup::HandOver(Where::Alone, "0.1.0-rc0", zip), "the installed one, the same or newer, takes over");
    Check(!setup::HandOver(Where::Unpacked, "0.1.0-rc2", zip), "a newer zip does not hand over: it installs");
    Check(!setup::HandOver(Where::Unpacked, "0.1.0-rc1", broken) && !setup::HandOver(Where::Unpacked, "0.1.0-rc1", none), "a damaged or missing one never takes over");
    Check(!setup::HandOver(Where::Development, "0.0.1", zip) && !setup::HandOver(Where::Installed, "0.1.0-rc1", zip), "a development build and the installed one stay themselves");
}

}  // namespace

int main() {
    Rules();
    Reading();
    Stages();
    std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures;
}
