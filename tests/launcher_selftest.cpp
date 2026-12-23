// The launcher's pure logic: Steam's library files (src/launcher/Vdf.h) and the start rules,
// environment block and save backups (src/launcher/LaunchRules.h), the game's resolution from the
// headset's (GameResolution.h), launcher.ini (Ini.h) and GraphicsConfig.xml (GraphicsConfig.h). Run:
//   build\bin\launcher_selftest.exe
#include <cstdio>
#include <string>
#include <vector>

#include "launcher/GameResolution.h"
#include "launcher/GraphicsConfig.h"
#include "launcher/Ini.h"
#include "launcher/LaunchRules.h"
#include "launcher/Vdf.h"

using namespace rv;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// The shape of this PC's libraryfolders.vdf (2026-12-21), with a second library added.
const char kLibraries[] =
    "\xEF\xBB\xBF\"libraryfolders\"\n{\n"
    "\t\"0\"\n\t{\n\t\t\"path\"\t\t\"C:\\\\Program Files (x86)\\\\Steam\"\n\t\t\"label\"\t\t\"\"\n"
    "\t\t\"apps\"\n\t\t{\n\t\t\t\"12150\"\t\t\"1668252304\"\n\t\t}\n\t}\n"
    "\t\"1\"\n\t{\n\t\t\"path\"\t\t\"D:\\\\SteamLibrary\"\n\t\t\"apps\"\n\t\t{\n"
    "\t\t\t\"1888160\"\t\t\"64970880671\"\n\t\t}\n\t}\n}\n";

const char kOldLibraries[] =
    "\"LibraryFolders\"\n{\n\t\"TimeNextStatsReport\"\t\t\"1600000000\"\n"
    "\t\"ContentStatsID\"\t\t\"-123\"\n\t\"1\"\t\t\"E:\\\\Games\\\\Steam\"\n}\n";

const char kManifest[] =
    "\"AppState\"\n{\n\t\"appid\"\t\t\"1888160\"\n\t\"name\"\t\t\"ARMORED CORE\\u2122 VI FIRES OF RUBICON\\u2122\"\n"
    "\t\"installdir\"\t\t\"ARMORED CORE VI FIRES OF RUBICON\"\n\t\"UserConfig\"\n\t{\n"
    "\t\t\"language\"\t\t\"english\"\n\t}\n}\n";
// The game's GraphicsConfig.xml as on this PC (2026-12-21), as text: the test encodes it as UTF-16 LE.
const wchar_t kGraphics[] =
    L"<?xml version=\"1.0\" encoding=\"UTF-16\" ?>\r\n<config>\r\n<ScreenMode>WINDOW</ScreenMode>\r\n"
    L"<FpsType>Type3</FpsType>\r\n<VSync>OFF</VSync>\r\n"
    L"<Resolution-WindowScreenWidth>1280</Resolution-WindowScreenWidth>\r\n"
    L"<Resolution-WindowScreenHeight>720</Resolution-WindowScreenHeight>\r\n"
    L"<Resolution-FullScreenWidth>1280</Resolution-FullScreenWidth>\r\n"
    L"<Resolution-FullScreenHeight>720</Resolution-FullScreenHeight>\r\n"
    L"<Resolution-BorderlessScreenWidth>1280</Resolution-BorderlessScreenWidth>\r\n"
    L"<Resolution-BorderlessScreenHeight>720</Resolution-BorderlessScreenHeight>\r\n"
    L"<Auto-detectBestRenderingSettings>OFF</Auto-detectBestRenderingSettings>\r\n"
    L"<QualitySetting>LOW</QualitySetting>\r\n<TextureQuality>LOW</TextureQuality>\r\n"
    L"<Antialiasing>HIGH</Antialiasing>\r\n<RaytracingQuality>DISABLE</RaytracingQuality>\r\n</config>\r\n";

std::string Utf16Bytes(std::wstring_view text, bool bom) {
    std::string out = bom ? std::string("\xFF\xFE", 2) : std::string();
    for (wchar_t c : text) {
        out += static_cast<char>(c & 0xFF);
        out += static_cast<char>((c >> 8) & 0xFF);
    }
    return out;
}

std::wstring Replaced(std::wstring text, std::wstring_view from, std::wstring_view to) {
    for (size_t at = text.find(from); at != std::wstring::npos; at = text.find(from, at + to.size())) {
        text.replace(at, from.size(), to);
    }
    return text;
}
}  // namespace

int main() {
    // --- The parser
    {
        auto root = vdf::Parse("// a comment\n\"a\" { \"b\" \"x\\\"y\" \"c\" { } } \"d\" \"e\" [$WIN32]\n");
        Check(root.has_value(), "parses comments, escapes, an empty object and a condition");
        const vdf::Node* a = root ? root->Child("A") : nullptr;
        Check(a && a->object && a->children.size() == 2, "an object's pairs, a key found without case");
        Check(a && a->Child("b") && a->Child("b")->value == "x\"y", "an escaped quote in a value");
        Check(root && root->Child("d") && root->Child("d")->value == "e", "a pair after an object");
        Check(!vdf::Parse("\"a\" { \"b\" \"c\"").has_value(), "a missing '}' is malformed");
        Check(!vdf::Parse("\"a\" \"b").has_value(), "a missing closing quote is malformed");
        Check(!vdf::Parse("\"a\" }").has_value(), "a stray '}' is malformed");
        Check(!vdf::Parse("\"a\"").has_value(), "a key without a value is malformed");
        Check(vdf::Parse("").has_value() && vdf::Parse("")->children.empty(), "an empty file: nothing");
    }

    // --- Libraries
    {
        auto libs = steam::LibraryFolders(kLibraries, "1888160", "c:/program files (x86)/steam");
        Check(libs.size() == 2, "two libraries; Steam's own folder not twice (case, slashes)");
        Check(libs.size() == 2 && libs[0] == "D:\\SteamLibrary\\", "the library listing the app comes first");
        Check(libs.size() == 2 && libs[1] == "C:\\Program Files (x86)\\Steam\\", "then the others, normalized");

        libs = steam::LibraryFolders(kOldLibraries, "1888160", "C:\\Steam");
        Check(libs.size() == 2 && libs[0] == "E:\\Games\\Steam\\" && libs[1] == "C:\\Steam\\",
              "the old format: numbered paths, the stats keys skipped, Steam's folder last");

        libs = steam::LibraryFolders("not { a vdf", "1888160", "C:\\Steam");
        Check(libs.size() == 1 && libs[0] == "C:\\Steam\\", "a malformed file: Steam's own folder alone");
        libs = steam::LibraryFolders("", "1888160", "");
        Check(libs.empty(), "nothing at all: no folders");
    }

    // --- The app's folder
    {
        Check(steam::ManifestInstallDir(kManifest) == "ARMORED CORE VI FIRES OF RUBICON", "installdir");
        Check(steam::ManifestInstallDir("\"AppState\" { \"installdir\" \"..\\\\Windows\" }").empty(),
              "an installdir leaving steamapps\\common is refused");
        Check(steam::ManifestInstallDir("\"AppState\" { \"installdir\" \"a/b\" }").empty(), "a slash is refused");
        Check(steam::ManifestInstallDir("\"AppState\" { \"name\" \"x\" }").empty(), "no installdir: empty");
        Check(steam::ManifestInstallDir("\"AppState\" { \"installdir\" { } }").empty(), "an object: empty");
    }

    // --- Running programs
    {
        using launch::CheckProcesses;
        using launch::Refusal;
        auto check = CheckProcesses({L"System", L"steam.exe", L"explorer.exe"});
        Check(check.steamRunning && !check.gameRunning && check.eac.empty() && Refusal(check).empty(),
              "Steam alone: may start");
        check = CheckProcesses({L"steam.exe", L"start_protected_game.exe"});
        Check(check.eac.size() == 1 && !Refusal(check).empty(), "EAC's starter: refused");
        check = CheckProcesses({L"Steam.exe", L"EasyAntiCheat_EOS.exe", L"easyanticheat_eos.exe",
                                L"EasyAntiCheat.exe"});
        Check(check.eac.size() == 2, "every EasyAntiCheat* program, any case, each once");
        Check(Refusal(check).find(L"EasyAntiCheat_EOS.exe, EasyAntiCheat.exe") != std::wstring::npos,
              "the refusal names them");
        check = CheckProcesses({L"steam.exe", L"ARMOREDCORE6.EXE"});
        Check(check.gameRunning && Refusal(check).find(L"already running") != std::wstring::npos,
              "the game already running: refused");
        check = CheckProcesses({L"explorer.exe"});
        Check(Refusal(check).find(L"Steam is not running") != std::wstring::npos, "no Steam: refused");
        check = CheckProcesses({L"armoredcore6.exe", L"EasyAntiCheat_EOS.exe"});
        Check(Refusal(check).find(L"Easy Anti-Cheat") == 0, "EAC is named before anything else");
        Check(launch::RefusalToWake(check).find(L"Easy Anti-Cheat") == 0, "EAC came up while our game was being made: it is not woken");
        check = CheckProcesses({L"armoredcore6.exe", L"steam.exe"});
        Check(launch::RefusalToWake(check).empty(), "our own sleeping game alone: it may wake");
        Check(!launch::IsEacProcess(L"easy.exe") && !launch::IsEacProcess(L"protected_game.exe"),
              "other names are not EAC");
    }

    // --- The environment block
    {
        const std::wstring parent = std::wstring(L"=C:=C:\\x") + L'\0' + L"Path=C:\\Windows" + L'\0' +
                                    L"STEAMAPPID=480" + L'\0' + L"alpha=1" + L'\0' + L'\0';
        const auto entries = launch::SplitEnvironmentBlock(parent.c_str());
        Check(entries.size() == 4 && entries[0] == L"=C:=C:\\x", "a block's entries, the drive entry kept");
        const std::wstring block = launch::BuildEnvironmentBlock(entries, launch::GameVariables());
        const std::wstring expected = std::wstring(L"=C:=C:\\x") + L'\0' + L"alpha=1" + L'\0' +
                                      L"Path=C:\\Windows" + L'\0' + L"SteamAppId=1888160" + L'\0' +
                                      L"SteamGameId=1888160" + L'\0' + L'\0';
        Check(block == expected, "the app id replaces any (any case), sorted by name, double NUL at the end");
        Check(launch::SplitEnvironmentBlock(block.c_str()).size() == 5, "the block reads back");
        const std::wstring empty = launch::BuildEnvironmentBlock({}, {});
        Check(empty.size() == 2 && empty[0] == L'\0' && empty[1] == L'\0', "an empty block: two NULs");
        Check(launch::EnvName(L"A=b=c") == L"A" && launch::EnvName(L"=D:=D:\\") == L"=D:", "names");
    }

    // --- Backups
    {
        Check(launch::BackupName(2026, 12, 21, 9, 5, 7) == L"20261221-090507", "a backup's name");
        Check(launch::IsBackupName(L"20261221-090507") && launch::IsBackupName(L"20261221-090507-2"),
              "backup names, with a same-second number");
        Check(!launch::IsBackupName(L"20261221_090507") && !launch::IsBackupName(L"notes") &&
                  !launch::IsBackupName(L"20261221-090507-") && !launch::IsBackupName(L"20261221-090507x"),
              "other names are not backups");
        Check(launch::UniqueBackupName(L"20261221-090507", {L"20261221-090506"}) == L"20261221-090507",
              "a free name stays");
        Check(launch::UniqueBackupName(L"20261221-090507", {L"20261221-090507", L"20261221-090507-2"}) ==
                  L"20261221-090507-3",
              "a taken name gets the next number");

        std::vector<std::wstring> folders = {L"keep-me.txt"};
        for (unsigned i = 0; i < 14; ++i) folders.push_back(launch::BackupName(2026, 12, 1 + i, 10, 0, 0));
        folders.push_back(L"20261214-100000-2");
        folders.push_back(L"20261214-100000-10");
        const auto prune = launch::BackupsToPrune(folders, 10);
        // 16 backups: the oldest and the newest 10 stay, 5 go (12-02 ... 12-06).
        Check(prune.size() == 5, "16 backups, keep 10 + the first: 5 pruned");
        Check(prune.size() == 5 && prune.front() == L"20261202-100000" && prune.back() == L"20261206-100000",
              "the first backup survives; the next-oldest go");
        bool other = false;
        for (const auto& p : prune) other = other || p == L"keep-me.txt";
        Check(!other, "other files are never pruned");
        Check(launch::BackupOlder(L"20261214-100000-9", L"20261214-100000-10"), "-9 before -10");
        Check(launch::BackupsToPrune({L"20261201-000000"}, 10).empty(), "one backup: none pruned");
        std::vector<std::wstring> eleven;
        for (unsigned i = 0; i < 11; ++i) eleven.push_back(launch::BackupName(2026, 12, 1 + i, 0, 0, 0));
        Check(launch::BackupsToPrune(eleven, 10).empty(), "the first + 10: none pruned");
    }

    // --- The percentage and the game's resolution
    {
        using res::ChooseGameResolution;
        using res::RenderMode;
        Check(res::ClampScale(100) == 100 && res::ClampScale(10) == 50 && res::ClampScale(500) == 200,
              "the percentage stays within 50..200");
        Check(res::ClampScale(94) == 90 && res::ClampScale(95) == 100 && res::ClampScale(-5) == 50,
              "the percentage goes to the nearest step of 10");
        Check(res::StepScale(100, 1) == 110 && res::StepScale(100, -1) == 90 && res::StepScale(200, 1) == 200 &&
                  res::StepScale(50, -1) == 50,
              "+10% / -10% stop at the ends");
        auto is = [](res::Size s, int w, int h) { return s.width == w && s.height == h; };
        Check(is(ChooseGameResolution(2688, 2880, 100, RenderMode::FlatScreen), 2688, 1512),
              "Quest 3 at 100%: 2688 x 1512 (16:9)");
        Check(is(ChooseGameResolution(2688, 2880, 90, RenderMode::FlatScreen), 2416, 1360),
              "Quest 3 at 90%: 2416 x 1360");
        Check(is(ChooseGameResolution(2688, 2880, 110, RenderMode::FlatScreen), 2960, 1664),
              "Quest 3 at 110%: 2960 x 1664");
        Check(is(ChooseGameResolution(2688, 2880, 100, RenderMode::PerEye), 2688, 2880) &&
                  is(ChooseGameResolution(2688, 2880, 110, RenderMode::PerEye), 2960, 3168),
              "per eye (M2): the eye's own shape x percent");
        bool all8 = true, all169 = true;
        for (int eye = 1000; eye <= 5000; eye += 37) {
            for (int p = 50; p <= 200; p += 10) {
                const res::Size s = ChooseGameResolution(eye, eye, p, RenderMode::FlatScreen);
                all8 = all8 && s.width % 8 == 0 && s.height % 8 == 0;
                const double aspect = static_cast<double>(s.width) / s.height;
                all169 = all169 && aspect > 16.0 / 9.0 * 0.99 && aspect < 16.0 / 9.0 * 1.01;
            }
        }
        Check(all8, "every size is a multiple of 8");
        Check(all169, "every flat-screen size is 16:9 within 1%");
        Check(is(ChooseGameResolution(800, 900, 50, RenderMode::FlatScreen), 640, 360), "at least 640 wide");
        Check(ChooseGameResolution(20000, 20000, 200, RenderMode::FlatScreen).width == 16384,
              "at most 16384 wide");
        const res::Size big = ChooseGameResolution(10000, 12000, 200, RenderMode::PerEye);
        Check(big.height == 16384 && big.width == 13656, "per eye at the limit keeps the eye's shape");
        Check(!ChooseGameResolution(0, 2880, 100, RenderMode::FlatScreen).Valid(), "no headset: no size");
        Check(res::ResolutionLine(2688, 2880, 100, RenderMode::FlatScreen) ==
                  L"Resolution 2688 x 2880 \u00D7 100% = 2688 x 1512 (16:9 for the flat screen)",
              "the window's line");
        // The render size switch's default: 16:9 at the eye's height.
        Check(is(ChooseGameResolution(2688, 2880, 100, RenderMode::FullHeight), 5120, 2880),
              "full height: 2688 x 2880 at 100% is 5120 x 2880");
        Check(is(ChooseGameResolution(2688, 2880, 70, RenderMode::FullHeight), 3584, 2016),
              "full height: 70% is 3584 x 2016");
        Check(is(ChooseGameResolution(1832, 1920, 100, RenderMode::FullHeight), 3416, 1920),
              "full height: a Quest 2's 1832 x 1920 is 3416 x 1920 (multiples of 8)");
        const res::Size tall = ChooseGameResolution(12000, 12000, 200, RenderMode::FullHeight);
        Check(tall.width <= 16384 && tall.width >= 16376 && tall.height == 9216, "full height: at most 16384 wide");
        Check(!ChooseGameResolution(2688, 0, 100, RenderMode::FullHeight).Valid(), "full height: no headset, no size");
    }

    // --- launcher.ini
    {
        Check(ini::GetInt("", "scale", 100) == 100, "an empty file: the default");
        Check(ini::GetInt("; c\r\n[launcher]\r\n Scale = 120 \r\n", "scale", 100) == 120,
              "a value, the key without case, spaces and a section ignored");
        Check(ini::GetInt("scale=abc\n", "scale", 100) == 100 && ini::GetInt("scale=\n", "scale", 100) == 100 &&
                  ini::GetInt("scale=99999999999\n", "scale", 100) == 100,
              "a bad number: the default");
        Check(ini::GetInt("\xEF\xBB\xBFscale=70\n", "scale", 100) == 70, "a UTF-8 BOM is skipped");
        Check(ini::GetInt("scale=70\nscale=80\n", "scale", 100) == 80, "the last value wins");
        Check(ini::Set("", "scale", "110") == "scale=110\r\n", "a new file");
        Check(ini::Set("; mine\r\nscale=100\r\nother=1\r\n", "scale", "90") == "; mine\r\nscale=90\r\nother=1\r\n",
              "a value replaced in place, every other line kept");
        Check(ini::Set("a=1\nSCALE=1\nscale=2\n", "scale", "60") == "a=1\nscale=60\n",
              "a repeated key: one line left, LF kept");
        Check(ini::Set("a=1", "scale", "60") == "a=1\r\nscale=60\r\n", "added after a last line without an end");
        Check(ini::GetInt(ini::Set("x=1\n", "scale", "130"), "scale", 100) == 130, "reads back");
    }

    // --- GraphicsConfig.xml
    {
        const std::string original = Utf16Bytes(kGraphics, false);
        gfx::Edit edit = gfx::SetResolution(original, {2688, 1512});
        Check(edit.ok && edit.changed, "the game's file (UTF-16 LE, no BOM): changed");
        const std::wstring expected = Replaced(Replaced(kGraphics, L">1280<", L">2688<"), L">720<", L">1512<");
        Check(edit.bytes == Utf16Bytes(expected, false), "only the six values changed, byte for byte, no BOM added");
        Check(edit.quality == L"LOW" && edit.screenModeWas == L"WINDOW" && edit.screenMode == L"WINDOW" &&
                  edit.oldSize == L"1280 x 720",
              "the quality, the mode kept, the old size");
        Check(gfx::Decode(edit.bytes).text.find(L"\r\n<Antialiasing>HIGH</Antialiasing>\r\n") != std::wstring::npos,
              "CRLF and the other elements kept");

        const std::string withBom = Utf16Bytes(kGraphics, true);
        edit = gfx::SetResolution(withBom, {2688, 1512});
        Check(edit.ok && edit.bytes == Utf16Bytes(expected, true), "UTF-16 LE with a BOM: the BOM kept");

        edit = gfx::SetResolution(original, {1280, 720});
        Check(edit.ok && !edit.changed && edit.bytes == original, "the same size: nothing changes");

        const std::wstring full = Replaced(kGraphics, L">WINDOW<", L">FULLSCREEN<");
        edit = gfx::SetResolution(Utf16Bytes(full, false), {2688, 1512});
        Check(edit.ok && edit.screenModeWas == L"FULLSCREEN" && edit.screenMode == L"WINDOW" &&
                  gfx::ElementValue(gfx::Decode(edit.bytes).text, L"ScreenMode") == L"WINDOW",
              "FULLSCREEN becomes WINDOW");
        const std::wstring borderless = Replaced(kGraphics, L">WINDOW<", L">BORDERLESS<");
        edit = gfx::SetResolution(Utf16Bytes(borderless, false), {2688, 1512});
        Check(edit.ok && edit.screenMode == L"BORDERLESS", "BORDERLESS stays");

        std::string narrow;
        for (wchar_t c : std::wstring_view(kGraphics)) narrow += static_cast<char>(c);
        edit = gfx::SetResolution(narrow, {2688, 1512});
        Check(edit.ok && gfx::Decode(edit.bytes).encoding == gfx::Encoding::Bytes &&
                  edit.bytes.size() == narrow.size() + 3,  // "720" -> "1512" three times
              "an 8-bit file stays 8-bit");

        const std::wstring missing = Replaced(kGraphics, L"<Resolution-FullScreenHeight>720</Resolution-FullScreenHeight>\r\n", L"");
        edit = gfx::SetResolution(Utf16Bytes(missing, false), {2688, 1512});
        Check(!edit.ok && edit.missing.size() == 1 && edit.missing[0] == L"Resolution-FullScreenHeight",
              "a missing element: refused, named");
        const std::wstring twice = std::wstring(kGraphics) + L"<Resolution-WindowScreenWidth>1</Resolution-WindowScreenWidth>";
        Check(!gfx::SetResolution(Utf16Bytes(twice, false), {2688, 1512}).ok, "an element twice: refused");
        Check(!gfx::SetResolution("hello", {2688, 1512}).ok, "not the game's file: refused");
        Check(!gfx::SetResolution(original + "x", {2688, 1512}).ok, "an odd byte count: refused");
        Check(!gfx::SetResolution(original, {}).ok, "no size: refused");
        Check(!gfx::ElementValue(L"<a x=\"1\">2</a>", L"a").has_value(), "an element with attributes: not ours");
        Check(gfx::Encode(gfx::Decode(original)) == original && gfx::Encode(gfx::Decode(withBom)) == withBom,
              "decode + encode gives the same bytes");

        // M2 P3's gamesetting lines (TAA and motion blur off for alternate-eye rendering).
        gfx::ValuesEdit v = gfx::SetValues(original, {{L"Antialiasing", L"OFF"}, {L"NoSuchThing", L"1"}});
        Check(v.ok && v.changed && v.set.size() == 1 && v.set[0] == L"Antialiasing HIGH -> OFF" &&
                  v.missing.size() == 1 && v.missing[0] == L"NoSuchThing",
              "gamesetting: one element set (named old -> new), a missing one listed");
        Check(v.bytes == Utf16Bytes(Replaced(kGraphics, L"<Antialiasing>HIGH<", L"<Antialiasing>OFF<"), false),
              "gamesetting: only that value changed, byte for byte");
        v = gfx::SetValues(original, {{L"Antialiasing", L"HIGH"}});
        Check(v.ok && !v.changed && v.set.empty() && v.bytes == original, "gamesetting: the same value changes nothing");
        Check(!gfx::SetValues("hello", {{L"Antialiasing", L"OFF"}}).ok, "gamesetting: not the game's file, refused");
    }

    std::printf("launcher_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
