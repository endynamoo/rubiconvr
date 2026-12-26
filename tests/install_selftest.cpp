// Installing, checking, repairing, updating and removing the mod's files (src/launcher/Install.h, InstallFiles.h, Archive.h),
// with files kept in memory. The table of our names is compared with every rubiconvr_* name written in src, and the sounds'
// hash with the release check's. Run from anywhere in the repository:
//   build\bin\install_selftest.exe
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <set>
#include <string>
#include <vector>

#include "launcher/Install.h"
#include "launcher_fakes.h"

using namespace rv;
using namespace rv::install;
using rv::fakes::FakeFiles;
using rv::fakes::TextLog;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

const std::wstring kMod = L"C:\\Users\\J\u00FCrgen W\\AppData\\Local\\Programs\\RubiconVR\\";
const std::wstring kZipDir = L"C:\\Users\\J\u00FCrgen W\\Downloads\\RubiconVR v0.1.0\\";
const std::wstring kGame = L"D:\\Spiele \u0438\u0433\u0440\u044B\\steamapps\\common\\AC VI\\Game\\";
const std::wstring kData = L"C:\\Users\\J\u00FCrgen W\\AppData\\Local\\RubiconVR\\";
const std::wstring kSaves = L"C:\\Users\\J\u00FCrgen W\\AppData\\Roaming\\ArmoredCore6\\";
const std::wstring kLink = L"C:\\Users\\J\u00FCrgen W\\Start Menu\\Coral Eyes.lnk";
const std::wstring kStamp = L"20261224-120000";

void PutRelease(FakeFiles& fs, const std::wstring& dir, const std::vector<std::pair<std::string, std::string>>& files) {
    for (const auto& [name, data] : files) fs.Put(dir + WidenAscii(name), data);
}

Package Open(const std::vector<std::pair<std::string, std::string>>& files, const std::string& version) {
    const std::string zip = fakes::MakeZip(files);
    return OpenPackage(zip, archive::Sha256Hex(zip), version);
}

void Lists() {
    Check(SafeRelative("licences/OpenXR-loader.txt") == L"licences\\OpenXR-loader.txt", "a path from a zip becomes a Windows path");
    for (const char* bad : {"../x.dll", "a/../../x", "C:\\x", "/x", "\\\\server\\x", "a//b", "con", "aux.txt", "com1.txt", "a:b", "x.", "x ", "", "a/b/c/d",
                            "rubiconvr-update/x", "rubiconvr-before-1/x", "x\ty"}) {
        Check(SafeRelative(bad).empty(), (std::string("a name that is refused: ") + bad).c_str());
    }
    const auto files = fakes::Release("0.1.0-rc1");
    const FileList list = ParseFileList(files.back().second);
    Check(list.ok && list.version == "0.1.0-rc1" && list.files.size() == 4, "FILES.txt reads, a candidate's version too");
    Check(list.Find(L"RUBICONVR.EXE") != nullptr, "a file is found whatever its letters' case");
    {
        const std::string rest = " 0.1.2 (x)\n\na.txt\n    SHA-256   " + std::string(64, 'a') + "\n";
        Check(ParseFileList("Rubicon Eyes" + rest).version == "0.1.2" && ParseFileList("Coral Eyes" + rest).version == "0.1.2" && !ParseFileList("Other Eyes" + rest).ok,
              "the list of either name is ours: the mod was called Rubicon Eyes until v0.1.2");
    }
    Check(!ParseFileList("").ok && !ParseFileList("Rubicon Eyes 0.1.0 (x)\n\n").ok, "an empty list is none");
    Check(!ParseFileList("Rubicon Eyes 0.1.0 (x)\n\na.txt\nb.txt\n    SHA-256   " + std::string(64, 'a') + "\n").ok, "a file without a hash is refused");
    Check(!ParseFileList("Rubicon Eyes 0.1.0 (x)\n\n../a.txt\n    SHA-256   " + std::string(64, 'a') + "\n").ok, "a path out of the folder is refused");
    Check(archive::Sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 of the standard's example");
    Check(archive::Crc32("123456789") == 0xCBF43926u, "CRC-32 of the standard's example");
}

void Packages() {
    const auto files = fakes::Release("0.1.0");
    const std::string zip = fakes::MakeZip(files), sha = archive::Sha256Hex(zip);
    const Package good = OpenPackage(zip, sha, "0.1.0");
    Check(good.ok && good.bytes.size() == 5, "a whole zip opens");
    Check(!OpenPackage(zip, std::string(64, '0'), "0.1.0").ok, "another hash than the release's: refused");
    Check(!OpenPackage(zip, "", "0.1.0").ok, "no hash at all: refused");
    Check(!OpenPackage(zip, sha, "0.2.0").ok, "another version than the release's: refused");
    auto wrong = files;
    wrong[2].second += "!";
    Check(!Open(wrong, "0.1.0").ok, "a file that is not as the list says: refused");
    auto extra = files;
    extra.push_back({"readme.exe", "x"});
    Check(!Open(extra, "0.1.0").ok, "a file the list does not name: refused");
    auto missing = files;
    missing.erase(missing.begin());
    Check(!Open(missing, "0.1.0").ok, "a file the list names is missing: refused");
    auto out = files;
    out.push_back({"..\\..\\x.dll", "x"});
    Check(!Open(out, "0.1.0").ok, "a name out of the folder: refused");
    Check(!OpenPackage(zip.substr(0, zip.size() / 2), archive::Sha256Hex(zip.substr(0, zip.size() / 2)), "0.1.0").ok, "half a zip: refused");

    FakeFiles fs;
    PutRelease(fs, kZipDir, files);
    fs.Put(kZipDir + L"holiday.jpg", "not ours");
    const Package folder = OpenFolder(fs, kZipDir);
    Check(folder.ok && folder.bytes.size() == 5 && !folder.bytes.count(L"holiday.jpg"), "an unpacked folder is a package, without what is not ours");
    fs.files.erase(FakeFiles::Key(kZipDir + L"rubiconvr.asi"));
    Check(!OpenFolder(fs, kZipDir).ok, "an unpacked folder without the mod is none");
    fs.files.clear();
    fs.Put(kZipDir + L"RubiconVR.exe", "alone");
    Check(OpenFolder(fs, kZipDir).error == "there is no FILES.txt", "RubiconVR.exe alone, out of the zip's window: known as such");
}

void Installing() {
    TextLog log;
    const auto one = fakes::Release("0.1.0-rc1", {{"rubiconvr_sounds.pak", "sounds"}});
    {
        FakeFiles fs;
        PutRelease(fs, kZipDir, one);
        const Placed p = Place(fs, log, OpenFolder(fs, kZipDir), kMod, kStamp, true);
        Check(p.ok && p.written == 6 && p.setAside == 0 && p.backup.empty() && p.launcherReplaced, "the first install writes every file, the sounds too");
        const Report r = Verify(fs, kMod);
        Check(r.list && r.version == "0.1.0-rc1" && r.Bad().empty() && r.modThere, "and all of it is whole afterwards");
        Check(!fs.Exists(kMod + kStagingDir), "no working folder is left");
        Check(OpenFolder(fs, kZipDir).ok, "the unpacked folder is as it was");
        Check(std::none_of(fs.touched.begin(), fs.touched.end(), [](const std::wstring& t) { return !Lower(t).starts_with(Lower(kMod)); }),
              "nothing was written outside the mod's folder");
        Check(Place(fs, log, OpenFolder(fs, kZipDir), kMod, kStamp, true).written == 0, "installing the same again writes nothing");
    }
    {
        FakeFiles fs;
        PutRelease(fs, kZipDir, one);
        Check(!Place(fs, log, OpenFolder(fs, kZipDir), kMod, kStamp).ok && !fs.Exists(kMod), "an update never makes a new folder");
        fs.unwritable.insert(Lower(kMod));
        const Placed p = Place(fs, log, OpenFolder(fs, kZipDir), kMod, kStamp, true);
        Check(!p.ok && p.cannotWrite, "a folder that cannot be written is said to be that");
    }
    {
        FakeFiles fs;
        PutRelease(fs, kZipDir, one);
        fs.eaten.insert(Lower(kMod + L"rubiconvr.asi"));
        const Placed p = Place(fs, log, OpenFolder(fs, kZipDir), kMod, kStamp, true);
        Check(!p.ok && p.error.find("virus scanner") != std::string::npos, "a virus scanner that takes the mod at once is noticed");
        Check(fs.Names(kMod).empty(), "and nothing half installed stays");
    }
    // An update from one candidate to the next.
    const auto two = fakes::Release("0.1.0-rc2", {{"new.txt", "new"}});
    const Package next = Open(two, "0.1.0-rc2");
    const auto before = [&](FakeFiles& fs) {
        PutRelease(fs, kMod, one);
        fs.Put(kMod + L"holiday.jpg", "not ours");
        fs.touched.clear();
    };
    {
        FakeFiles fs;
        before(fs);
        fs.Put(kMod + L"rubiconvr-before-0.0.9-20261201-120000\\RubiconVR.exe", "very old");
        const Placed p = Place(fs, log, next, kMod, kStamp);
        const Report r = Verify(fs, kMod);
        Check(p.ok && p.launcherReplaced && r.version == "0.1.0-rc2" && r.Bad().empty(), "rc1 becomes rc2, whole");
        Check(p.backup == kMod + L"rubiconvr-before-0.1.0-rc1-20261224-120000\\" && fs.Text(p.backup + L"rubiconvr.asi") == "the mod 0.1.0-rc1",
              "the old files lie in a dated folder");
        Check(!fs.Exists(kMod + L"rubiconvr_sounds.pak") && fs.Exists(p.backup + L"rubiconvr_sounds.pak"), "a file the new version has not goes aside");
        Check(!fs.Exists(kMod + L"rubiconvr-before-0.0.9-20261201-120000\\"), "only the newest folder of old files is kept");
        Check(fs.Text(kMod + L"holiday.jpg") == "not ours", "somebody's file in the folder is left alone");
        Check(std::find(fs.touched.begin(), fs.touched.end(), kMod + L"LICENSE.txt") == fs.touched.end(), "a file that is the same is not touched");
    }
    // Every single move may fail: all is as before. Three changed files go aside and in, one is new, one is no longer used.
    size_t rolled = 0, tries = 0;
    for (int n = 0; n < 12; ++n) {
        FakeFiles fs;
        before(fs);
        const auto was = fs.files;
        fs.movesUntilFailure = n;
        const Placed p = Place(fs, log, next, kMod, kStamp);
        if (p.ok) break;
        ++tries;
        const bool back = fs.files == was && !fs.Exists(kMod + kStagingDir);
        rolled += back ? 1 : 0;
        if (!back) std::printf("      move %d failed and not all is back: %s\n", n, p.error.c_str());
    }
    std::printf("      %zu moves can fail, %zu times all was as before\n", tries, rolled);
    Check(tries == 3 * 2 + 1 + 1 && rolled == tries, "whichever of the eight moves fails, every file is back as it was");
    {
        FakeFiles fs;
        before(fs);
        fs.locked.insert(Lower(kMod + L"rubiconvr.asi"));
        const auto was = fs.files;
        const Placed p = Place(fs, log, next, kMod, kStamp);
        Check(!p.ok && p.error.find("in use") != std::string::npos && fs.files == was, "a file in use stops the update and changes nothing");
    }
    // Repair.
    {
        FakeFiles fs;
        before(fs);
        fs.files.erase(FakeFiles::Key(kMod + L"rubiconvr.asi"));
        fs.Put(kMod + L"rubiconvr_sounds.pak", "broken");
        Report r = Verify(fs, kMod);
        Check(!r.modThere && r.Bad().size() == 2 && r.soundsListed && r.sounds == State::Changed, "a missing and a changed file are found");
        const Placed p = Place(fs, log, Open(one, "0.1.0-rc1"), kMod, kStamp);
        Check(p.ok && p.written == 2 && !p.launcherReplaced && Verify(fs, kMod).Bad().empty(), "Repair writes those two and nothing else");
    }
    {
        FakeFiles fs;
        fs.Put(kMod + L"RubiconVR.exe", "a development build");
        fs.Put(kMod + L"rubiconvr.asi", "a development build");
        const auto was = fs.files;
        Check(!Place(fs, log, next, kMod, kStamp).ok && fs.files == was, "a development build is never updated");
    }
}

const char kGraphics[] =
    "<?xml version=\"1.0\"?>\r\n<config>\r\n<ScreenMode>WINDOW</ScreenMode>\r\n<VSync>OFF</VSync>\r\n<ShadowQuality>LOW</ShadowQuality>\r\n</config>\r\n";

void PutPlayer(FakeFiles& fs) {
    PutRelease(fs, kMod, fakes::Release("0.1.0", {{"rubiconvr_sounds.pak", "sounds"}}));
    fs.Put(kMod + L"rubiconvr-before-0.0.9-20261201-120000\\RubiconVR.exe", "old");
    fs.Put(kLink, "link");
    for (const wchar_t* n : {L"armoredcore6.exe", L"dinput8.dll", L"regulation.bin", L"rubiconvr_my_notes.txt"}) fs.Put(kGame + n, "not ours");
    for (const wchar_t* n : {L"rubiconvr.log", L"rubiconvr.1.log", L"rubiconvr_bridge_status.txt", L"rubiconvr_reload_plans.txt", L"rubiconvr_holsters.txt",
                             L"rubiconvr_native.txt.off", L"rubiconvr_eye_L.png"}) {
        fs.Put(kGame + n, "ours");
    }
    fs.Put(kGame + L"rubiconvr_flicker\\184512-233_f48213_left_dark.png", "ours");
    fs.Put(kSaves + L"GraphicsConfig.xml", kGraphics);
    fs.Put(kSaves + L"76561190000000000\\AC60000.sl2", "the save");
    fs.Put(kData + kLedger, gfx::LedgerText({{L"VSync", L"ON", L"OFF"}, {L"ShadowQuality", L"HIGH", L"MEDIUM"}}));
    fs.Put(kData + L"launcher.ini", "scale=100\n");
    fs.Put(kData + L"launcher.log", "log");
    fs.Put(kData + L"runs\\20261224-120000.txt", "ended");
    fs.Put(kData + L"reports\\rubicon-report-20261224-120000-2.zip", "report");
    fs.Put(kData + L"graphics-backups\\20261221-100000\\GraphicsConfig.xml", "before");
    fs.Put(kData + L"save-backups\\20261221-100000\\76561190000000000\\AC60000.sl2", "the save");
    fs.touched.clear();
}

void Removing() {
    const Places at{kMod, kGame, kData, kSaves, kLink};
    TextLog log;
    {
        FakeFiles fs;
        PutPlayer(fs);
        const auto was = fs.files;
        const Removal plan = PlanRemoval(fs, at, {});
        Check(fs.touched.empty() && fs.files == was, "planning touches nothing");
        Check(plan.written.size() == 2, "settings written by hand are named before the yes");
        const Removed r = Remove(fs, log, plan, at);
        Check(r.ok && r.graphicsBack && r.stuck.empty() && r.folderIsOurs, "Uninstall does all of it");
        const std::string back = fs.Text(kSaves + L"GraphicsConfig.xml");
        Check(back.find("<VSync>ON</VSync>") != std::string::npos, "the game's own setting is back");
        Check(back.find("<ShadowQuality>LOW</ShadowQuality>") != std::string::npos, "a setting the player changed since stays the player's");
        std::set<std::wstring> left;
        for (const auto& f : fs.files) left.insert(f.second.first);
        const std::set<std::wstring> want = {kMod + L"RubiconVR.exe",
                                             kGame + L"armoredcore6.exe",
                                             kGame + L"dinput8.dll",
                                             kGame + L"regulation.bin",
                                             kGame + L"rubiconvr_my_notes.txt",
                                             kSaves + L"GraphicsConfig.xml",
                                             kSaves + L"76561190000000000\\AC60000.sl2",
                                             kData + L"save-backups\\20261221-100000\\76561190000000000\\AC60000.sl2"};
        Check(left == want, "what is left: the launcher that runs, the game's and other people's files, the saves and their backup");
        Check(!fs.Exists(kGame + kFlickerFolder), "our folder beside the game is gone");
        Check(std::none_of(fs.touched.begin(), fs.touched.end(), [](const std::wstring& t) { return t.find(L".sl2") != std::wstring::npos; }),
              "no save was touched");
    }
    {
        FakeFiles fs;
        PutPlayer(fs);
        const Removal plan = PlanRemoval(fs, at, {true, false});
        const Removed r = Remove(fs, log, plan, at);
        Check(r.ok && fs.Exists(kGame + L"rubiconvr.log") && fs.Exists(kData + L"runs\\20261224-120000.txt") && fs.Exists(kData + L"launcher.log") &&
                  fs.Exists(kData + L"reports\\rubicon-report-20261224-120000-2.zip"),
              "recordings, logs and reports stay when that is ticked");
        Check(!fs.Exists(kGame + L"rubiconvr_holsters.txt") && !fs.Exists(kData + L"save-backups\\20261221-100000\\"), "settings go, and save backups when wanted");
    }
    {
        FakeFiles fs;
        PutPlayer(fs);
        fs.locked.insert(Lower(kSaves + L"GraphicsConfig.xml"));
        const Removed r = Remove(fs, log, PlanRemoval(fs, at, {}), at);
        Check(!r.ok && !r.graphicsBack && fs.Exists(kData + kLedger) && fs.Exists(kData + L"graphics-backups\\20261221-100000\\GraphicsConfig.xml") &&
                  !fs.Exists(kSaves + L"GraphicsConfig.xml.new"),
              "settings that cannot be put back keep their list and backups");
    }
    {
        FakeFiles fs;
        PutPlayer(fs);
        fs.locked.insert(Lower(kGame + L"rubiconvr.log"));
        const Removal plan = PlanRemoval(fs, at, {});
        const Removed r = Remove(fs, log, plan, at);
        Check(!r.ok && r.stuck.size() == 1 && RemovedLine(r, plan).find(L"Still there: rubiconvr.log.") != std::wstring::npos, "a file in use is named");
    }
    {
        FakeFiles fs;
        PutPlayer(fs);
        fs.Put(kMod + L"holiday.jpg", "not ours");
        fs.Put(kMod + L"LICENSE.txt", "changed by somebody");
        const Removal plan = PlanRemoval(fs, at, {});
        const Removed r = Remove(fs, log, plan, at);
        Check(r.ok && !r.folderIsOurs && fs.Exists(kMod + L"holiday.jpg") && fs.Exists(kMod + L"LICENSE.txt"), "other people's files in the mod's folder stay");
    }
    {
        FakeFiles fs;
        PutPlayer(fs);
        fs.Put(kData + L"ngx\\nvngx.log", "NVIDIA's, of a build with DLSS");
        const Removed r = Remove(fs, log, PlanRemoval(fs, at, {}), at);
        Check(r.ok && !fs.Exists(kData + L"ngx\\"), "what NVIDIA's NGX kept for itself goes too");
    }
    {
        FakeFiles fs;
        PutPlayer(fs);
        Places none = at;
        none.game.clear();
        const Removal plan = PlanRemoval(fs, none, {});
        Check(plan.gameUnknown && RemovalLine(plan).find(L"was not found") != std::wstring::npos, "no game found: that is said");
    }
    {
        FakeFiles fs;
        fs.Put(kMod + L"RubiconVR.exe", "a development build");
        fs.Put(kMod + L"rubiconvr.asi", "a development build");
        fs.Put(kMod + L"src.txt", "x");
        const Removal plan = PlanRemoval(fs, {kMod, {}, {}, {}, {}}, {});
        Check(plan.files.empty() && plan.launcher.empty() && plan.trees.empty(), "a development build's folder is left alone");
    }
}

// Every rubiconvr_* file name in src must be in the table, and every name of the table in src.
void Names() {
    namespace fs = std::filesystem;
    fs::path root = fs::current_path();
    while (!fs::exists(root / "src" / "launcher" / "Install.h") && root.has_parent_path() && root != root.parent_path()) root = root.parent_path();
    const bool found = fs::exists(root / "src" / "launcher" / "Install.h");
    Check(found, "the repository is found from here");
    if (!found) return;
    std::set<std::wstring> named;
    const std::regex literal("L?\"(rubiconvr_[A-Za-z0-9_.]+\\.(txt|csv|log|png|json|bin|ini|dmp))\"");
    for (const auto& e : fs::recursive_directory_iterator(root / "src")) {
        const std::string ext = e.path().extension().string();
        if (!e.is_regular_file() || (ext != ".cpp" && ext != ".h") || e.path().filename() == "InstallFiles.h") continue;
        std::ifstream in(e.path(), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), {});
        for (std::sregex_iterator it(text.begin(), text.end(), literal), end; it != end; ++it) named.insert(WidenAscii((*it)[1].str()));
    }
    size_t unknown = 0;
    for (const std::wstring& n : named) {
        if (!ModFileKind(n)) {
            ++unknown;
            std::printf("      not in kModFiles: %s\n", NarrowAscii(n).c_str());
        }
    }
    Check(named.size() > 30, "names of files were found in src");
    Check(unknown == 0, "every file the mod names is in the table (else Uninstall would leave it)");
    std::set<std::wstring> twice;
    bool once = true;
    for (const ModFile& f : kModFiles) once = once && twice.insert(f.name).second;
    Check(once, "no name is in the table twice");
    Check(!ModFileKind(L"rubiconvr_my_notes.txt") && !ModFileKind(L"rubiconvr.asi") && !ModFileKind(L"rubiconvr.x.log") && !ModFileKind(L"armoredcore6.exe"),
          "a name that only looks like ours is not");
    Check(ModFileKind(L"RUBICONVR.3.LOG") == Kind::Log && ModFileKind(L"rubiconvr_vrik.txt.off") == Kind::Setting, "earlier logs and switched-off settings are ours");
    Check(IsBackupFolder(L"rubiconvr-before-0.1.0-rc1-20261224-120000") && !IsBackupFolder(L"rubiconvr-before-me"), "a folder of old files is known by its name");
    Check(IsRunFile(L"20261224-120000-2.txt.new") && !IsRunFile(L"notes.txt") && IsReportFile(L"rubicon-report-20261224-120000.zip") && !IsReportFile(L"rubicon-report-my.zip"),
          "runs and reports are known by their names");

    std::ifstream in(root / "tools" / "check_release_files.ps1", std::ios::binary);
    const std::string check((std::istreambuf_iterator<char>(in)), {});
    std::string upper = kSoundsSha256;
    for (char& c : upper) c = static_cast<char>(c >= 'a' && c <= 'f' ? c - 'a' + 'A' : c);
    Check(check.find("rubiconvr_sounds.pak'; Sha256 = '" + upper + "'") != std::string::npos, "the sounds' hash is the release check's");
}

}  // namespace

int main() {
    Lists();
    Packages();
    Installing();
    Removing();
    Names();
    std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures;
}
