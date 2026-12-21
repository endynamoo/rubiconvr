// The launcher's pure logic: Steam's library files (src/launcher/Vdf.h) and the start rules,
// environment block and save backups (src/launcher/LaunchRules.h). Run:
//   build\bin\launcher_selftest.exe
#include <cstdio>
#include <string>
#include <vector>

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

    std::printf("launcher_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
