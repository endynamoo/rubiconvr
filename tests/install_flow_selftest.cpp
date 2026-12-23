// From the opened zip to Play, an update, a repair and an uninstall, pressed as a player presses them (src/launcher/
// InstallFlow.h), with files in memory and a made-up GitHub; and the System and Update pages. It counts the presses. Run:
//   build\bin\install_flow_selftest.exe
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "launcher/HomePage.h"
#include "launcher/InstallFlow.h"
#include "launcher_fakes.h"

using namespace rv;
using namespace rv::ui;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

const std::wstring kZip = L"C:\\Users\\Ana Mar\u00EDa\\Downloads\\RubiconVR-v0.1.0-rc1\\", kMod = L"C:\\Users\\Ana Mar\u00EDa\\AppData\\Local\\Programs\\RubiconVR\\";
const std::wstring kGame = L"E:\\Juegos\\steamapps\\common\\AC VI\\Game\\", kData = L"C:\\Users\\Ana Mar\u00EDa\\AppData\\Local\\RubiconVR\\";
const std::wstring kSaves = L"C:\\Users\\Ana Mar\u00EDa\\AppData\\Roaming\\ArmoredCore6\\";

struct FakeWeb : update::Http {
    std::map<std::string, std::string> pages;
    size_t asked = 0;
    bool Get(const std::string& host, const std::string& path, size_t, std::string* body, std::string* error, bool (*progress)(void*, size_t, size_t), void* context) override {
        ++asked;
        const auto it = pages.find(host + path);
        if (it == pages.end()) {
            *error = "no answer from GitHub (offline?) (error 12007)";
            return false;
        }
        *body = it->second;
        return !progress || progress(context, body->size(), body->size());
    }
    void Publish(const std::vector<std::string>& versions) {
        std::string list = "[";
        for (const std::string& v : versions) {
            const std::string zip = fakes::MakeZip(fakes::Release(v)), sha = archive::Sha256Hex(zip), name = "RubiconVR-v" + v + ".zip";
            const std::string folder = std::string(update::kDownloadHost) + update::kDownloadPath + "v" + v + "/";
            pages[folder + name] = zip;
            pages[folder + update::kSumsFile] = sha + "  " + name + "\n";
            list += (list.size() > 1 ? "," : "") + ("{\"tag_name\":\"v" + v + "\",\"draft\":false,\"body\":\"- Better\",\"assets\":[{\"name\":\"" + name + "\",\"size\":" +
                                                    std::to_string(zip.size()) + "},{\"name\":\"SHA256SUMS.txt\",\"size\":90}]}");
        }
        pages[std::string(update::kApiHost) + update::kReleasesPath] = list + "]";
    }
};

struct FakePc : Pc {
    fakes::FakeFiles files;
    FakeWeb web;
    std::string version = "0.1.0-rc1", ini;
    std::wstring game = kGame, started, link, shown;
    launch::ProcessCheck programs;
    preflight::Answer answer = preflight::Answer::Found;
    bool logStopped = false, canStart = true, left = false;
    FakePc() { programs.steamRunning = true; }
    install::Files& Files() override { return files; }
    update::Http& Web() override { return web; }
    std::string Version() override { return version; }
    std::wstring ModFolder() override { return kMod; }
    std::wstring SavesFolder() override { return kSaves; }
    std::wstring Shortcut() override { return L"C:\\Menu\\Rubicon Eyes.lnk"; }
    std::wstring Stamp() override { return L"20261224-120000"; }
    std::wstring Profile() override { return L"C:\\Users\\Ana Mar\u00EDa"; }
    void Gather(const ui::Places& at, preflight::Facts* f) override {
        f->steamFound = true;
        f->gameFound = !at.game.empty();
        f->build = preflight::kKnown;
        f->programs = programs;
        f->runtime = {L"C:\\VD\\virtualdesktop-openxr.json", true, true, L"Virtual Desktop"};
        f->drive = L"C:";
    }
    void AskHeadset(preflight::Facts* f) override { f->answer = answer, f->headset = L"Meta Quest 3", f->eyeWidth = 3072, f->eyeHeight = 3216; }
    sysinfo::Lines System() override { return {{L"Windows", L"Windows 11"}, {L"Folder", kZip}}; }
    bool MakeShortcut(const std::wstring&, const std::wstring& at) override { return link = at, true; }
    bool StartAfterThis(const std::wstring& exe) override { return canStart && files.Exists(exe) ? started = exe, true : false; }
    bool ShowSelected(const std::wstring& path) override { return shown = path, true; }
    void LeaveFolder() override { left = true; }
    void StopLog() override { logStopped = true; }
    std::string ReadIni() override { return ini; }
    bool WriteIni(const std::string& text) override { return ini = text, true; }
};

// The window: work runs when the test says so, a question waits for its answer.
struct FakeHost : Host {
    ui::Places places{kZip, kGame, kData};
    std::vector<std::pair<std::function<void()>, std::function<void()>>> work;
    std::vector<Question> asked;
    std::wstring said, kept, went, opened, copied, pick;
    std::vector<std::string> log;
    bool running = false, closed = false, picture = false;
    std::function<void()> find = [] {};
    void Redraw() override {}
    void Work(std::function<void()> job, std::function<void()> done) override { work.emplace_back(std::move(job), std::move(done)); }
    void Ask(Question q) override { asked.push_back(std::move(q)); }
    void Say(std::wstring line) override { said = std::move(line); }
    void Go(std::wstring_view page) override { went = page; }
    void Close() override { closed = true; }
    void KeepOpen(std::wstring why) override { kept = std::move(why); }
    const ui::Places& Where() const override { return places; }
    void FindAgain() override { find(); }
    bool GameRunning() override { return running; }
    bool Open(const std::wstring& what) override { return opened = what, true; }
    bool Copy(const std::wstring& text) override { return copied = text, true; }
    std::wstring PickFolder(const std::wstring&) override { return pick; }
    void Log(const std::string& line) override { log.push_back(line); }
    bool Picture() const override { return picture; }
    void Run() {
        while (!work.empty()) {
            const auto w = std::move(work.front());
            work.erase(work.begin());
            w.first();
            if (w.second) w.second();
        }
    }
};

// Home, as the window shows it.
struct Player {
    FakePc& pc;
    FakeHost host;
    Installer installer{host, pc};
    HomePage home;
    Kit kit;
    PlainCanvas canvas;
    int presses = 0, plays = 0;
    static HomePage::Parts Parts(Player* p) {
        HomePage::Parts parts;
        parts.stand = [p](Host&) { return p->installer.Now(); };
        parts.look = [p](Host&) { p->installer.Look(); };
        parts.start = [p](const std::function<void(const std::wstring&)>&) { return ++p->plays, HomePage::Start{true, L""}; };
        parts.version = L"x";
        return parts;
    }
    Player(FakePc& on, const std::wstring& from) : pc(on), home(host, Parts(this)) {
        host.places.launcher = from;
        host.places.game = pc.game;
        home.Open();
        host.Run();
    }
    bool Press(const wchar_t* word) {
        const bool found = kit.Press(canvas, {1000, 680}, word, [this](Kit& k) { home.Show(k); });
        presses += found;
        host.Run();
        return found;
    }
    // The amber word of the question.
    bool Yes(const wchar_t* word) {
        if (host.asked.empty() || host.asked.back().yes != word) return false;
        const Question q = host.asked.back();
        host.asked.pop_back();
        ++presses;
        if (q.then) q.then();
        host.Run();
        return true;
    }
    Stand Now() { return installer.Now(); }
};

void PutRelease(fakes::FakeFiles& fs, const std::wstring& dir, const std::string& version) {
    for (const auto& [name, data] : fakes::Release(version)) fs.Put(dir + install::WidenAscii(name), data);
}

void Easy() {
    FakePc pc;
    PutRelease(pc.files, kZip, "0.1.0-rc1");
    pc.files.Put(kGame + L"armoredcore6.exe", "the game");
    int presses = 0;
    {
        Player zip(pc, kZip);
        Check(zip.Now().stage == Stage::NotInstalled && zip.Now().big.word == L"Install", "the opened zip shows Install");
        zip.Press(L"Install");
        Check(zip.host.closed && pc.started == kMod + L"RubiconVR.exe" && !pc.link.empty(), "one press: installed, a shortcut, the installed launcher opens");
        Check(zip.host.asked.empty() && zip.host.kept.empty(), "no question on the way");
        Check(pc.web.asked == 0, "and nothing was asked of the network");
        presses = zip.presses;
    }
    Check(install::Verify(pc.files, kMod).Bad().empty() && install::Verify(pc.files, kMod).list, "the installed files are whole");
    Check(pc.files.Names(kGame).size() == 1, "nothing was put into the game's folder");
    {
        Player home(pc, kMod);
        Check(home.Now().stage == Stage::Ready && home.Now().big.word == L"Play" && !home.Now().big.press, "the same button now says Play");
        home.Press(L"Play");
        Check(home.plays == 1, "and it starts the game");
        presses += home.presses;
    }
    Check(presses == 2, "two presses in our window, from the opened zip to the game");
    std::printf("      presses in the launcher from the opened zip to the game: %d\n", presses);
}

void Alone() {
    FakePc pc;
    pc.files.Put(kZip + L"RubiconVR.exe", "alone");
    Player p(pc, kZip);
    Check(p.Now().big.word == L"Install" && p.Now().line.find(L"GitHub") != std::wstring::npos, "RubiconVR.exe alone: the sentence names GitHub before the press");
    p.Press(L"Install");
    Check(p.Now().line.find(L"Are you online?") != std::wstring::npos && !pc.files.Exists(kMod), "offline: one sentence, nothing changed, Install again");
    pc.web.Publish({"0.1.0-rc2"});
    p.Press(L"Install");
    Check(p.Now().line.find(L"is not on GitHub") != std::wstring::npos, "its version is not on GitHub: said");
    pc.web.Publish({"0.1.0-rc2", "0.1.0-rc1"});
    p.Press(L"Install");
    Check(!pc.files.Exists(kMod) && p.host.asked.size() == 1 && p.host.asked[0].text.find(L" MB from GitHub") != std::wstring::npos, "the size is asked about before the download");
    p.Yes(L"Install");
    Check(p.host.closed && install::Verify(pc.files, kMod).version == "0.1.0-rc1" && install::Verify(pc.files, kMod).Bad().empty(), "after the yes: the same version, whole");
}

void NoGame() {
    FakePc pc;
    pc.game.clear();
    PutRelease(pc.files, kZip, "0.1.0-rc1");
    Player p(pc, kZip);
    Check(p.Now().stage == Stage::NoGame && p.Now().big.word == L"Browse", "no game found: Browse");
    p.host.pick = L"E:\\Juegos";
    p.Press(L"Browse");
    Check(pc.ini.empty() && p.host.said.find(L"is not in that folder") != std::wstring::npos, "a wrong folder is said to be wrong");
    pc.files.Put(kGame + L"armoredcore6.exe", "the game");
    p.host.pick = L"E:\\Juegos\\steamapps\\common\\AC VI";
    p.host.find = [&] { p.host.places.game = kGame; };
    p.Press(L"Browse");
    Check(pc.ini == "game_dir=" + ToUtf8(kGame) + "\n" || pc.ini.find("game_dir") == 0, "the folder above the right one will do, and it is remembered");
    Check(p.Now().big.word == L"Install", "and the button says Install");
}

void Updating() {
    FakePc pc;
    PutRelease(pc.files, kMod, "0.1.0-rc1");
    pc.web.Publish({"0.1.0-rc1", "0.1.0-rc2"});
    {
        Player quiet(pc, kMod);
        Check(pc.web.asked == 0 && quiet.Now().stage == Stage::Ready, "without the player's wish GitHub is never asked");
        quiet.installer.CheckForUpdate();
        quiet.host.Run();
        Check(quiet.Now().stage == Stage::UpdateThere && quiet.Now().big.word == L"Play" && !quiet.Now().big.press, "a newer version is out: the big button is still Play");
        quiet.installer.BySelf(true);
    }
    Check(pc.ini.find("update_check") != std::string::npos, "the wish to look by itself is kept");
    pc.web.asked = 0;
    Player p(pc, kMod);
    Check(pc.web.asked == 1 && p.Now().stage == Stage::UpdateThere, "with it, it looks when it opens");
    p.host.running = true;
    p.Press(L"Update");
    Check(p.host.asked.empty() && p.host.said.find(L"Close it first") != std::wstring::npos, "never while the game runs");
    p.host.running = false;
    p.Press(L"Update");
    Check(p.host.asked.size() == 1 && p.host.asked[0].text.find(L"- Better") == 0 && install::Verify(pc.files, kMod).version == "0.1.0-rc1", "Update says what is new and asks");
    p.Yes(L"Update");
    Check(p.host.closed && pc.started == kMod + L"RubiconVR.exe" && install::Verify(pc.files, kMod).version == "0.1.0-rc2", "yes: rc2 is in, and the new launcher opens");
    pc.version = "0.1.0-rc2";
    Player next(pc, kMod);
    Check(next.Now().stage == Stage::Ready && next.Now().big.word == L"Play", "which says Play");
}

void Repairing() {
    FakePc pc;
    PutRelease(pc.files, kMod, "0.1.0-rc1");
    pc.files.files.erase(fakes::FakeFiles::Key(kMod + L"rubiconvr.asi"));
    pc.web.Publish({"0.1.0-rc1", "0.1.0-rc2"});
    Player p(pc, kMod);
    Check(p.Now().stage == Stage::Wrong && p.Now().big.word == L"Repair", "the mod was taken away: Repair");
    p.Press(L"Repair");
    p.Yes(L"Repair");
    Check(!p.host.closed && p.Now().big.word == L"Play" && install::Verify(pc.files, kMod).version == "0.1.0-rc1" && install::Verify(pc.files, kMod).Bad().empty(),
          "it gets the same version, not the newest, and says Play");
    pc.files.files.erase(fakes::FakeFiles::Key(kMod + L"FILES.txt"));
    p.installer.Look(true);
    p.host.Run();
    Check(p.Now().second.word == L"Repair" || p.Now().big.word == L"Repair", "a lost list of files can be repaired too");
}

void Sentences() {
    FakePc pc;
    PutRelease(pc.files, kMod, "0.1.0-rc1");
    pc.programs.steamRunning = false;
    Player p(pc, kMod);
    Check(p.Now().line == L"Steam is not running. Start it and sign in; the game needs it, even offline." && p.Now().big.word == L"Recheck", "Steam does not run: what is wrong and what to do");
    pc.programs.steamRunning = true;
    pc.answer = preflight::Answer::NoHeadset;
    p.Press(L"Recheck");
    Check(p.Now().big.word == L"Play" && p.Now().line == L"No headset answers yet. Connect it, then play.", "no headset: Play works, with a word about it");
    pc.programs.gameRunning = true;
    p.installer.Look();
    p.host.Run();
    Check(p.Now().stage == Stage::GameRunning, "the game runs: said");
    const std::wstring report = p.installer.ReportText();
    Check(report.find(L"Ana") == std::wstring::npos && report.find(L"%USERPROFILE%") != std::wstring::npos && report.find(L"Running (STOP)") != std::wstring::npos,
          "the report has the checks and not the player's name");
    // No right to write.
    FakePc closed;
    PutRelease(closed.files, kZip, "0.1.0-rc1");
    closed.files.unwritable.insert(install::Lower(kMod));
    Player q(closed, kZip);
    q.Press(L"Install");
    Check(!q.host.closed && q.Now().line.find(L"does not let Rubicon Eyes write") != std::wstring::npos && q.Now().big.word == L"Install", "no right to write there: said, and Install stays");
    // A development build is ready where it lies.
    FakePc dev;
    dev.files.Put(L"C:\\dev\\bin\\RubiconVR.exe", "x");
    dev.files.Put(L"C:\\dev\\bin\\rubiconvr.asi", "x");
    Player d(dev, L"C:\\dev\\bin\\");
    Check(d.Now().big.word == L"Play" && !d.Now().big.press && !d.installer.Updatable(), "a development build: Play at once, no update");
}

void Removing() {
    FakePc pc;
    PutRelease(pc.files, kMod, "0.1.0-rc1");
    pc.files.Put(kGame + L"armoredcore6.exe", "the game");
    pc.files.Put(kGame + L"rubiconvr.log", "ours");
    pc.files.Put(kData + L"launcher.ini", "x");
    pc.files.Put(kSaves + L"1\\AC60000.sl2", "the save");
    pc.files.Put(pc.Shortcut(), "link");
    Player p(pc, kMod);
    SystemPage page(p.host, p.installer);
    const auto press = [&](const wchar_t* word) {
        const bool found = p.kit.Press(p.canvas, {1000, 3000}, word, [&](Kit& k) { page.Show(k); });
        p.host.Run();
        return found;
    };
    Check(press(L"Uninstall") && p.host.asked.size() == 1 && pc.files.Exists(kGame + L"rubiconvr.log"), "Uninstall asks before it does anything");
    p.Yes(L"Uninstall");
    Check(pc.logStopped && pc.left, "the log is stopped first, or it would come back");
    Check(!p.host.asked.empty() && p.host.asked.back().title == L"Uninstalled" && !p.host.closed, "it says that it is done");
    p.Yes(L"Close");
    Check(p.host.closed && pc.shown == kMod, "and closes, with the mod's folder shown: the launcher itself is the player's to delete");
    Check(pc.files.files.size() == 3 && pc.files.Exists(kGame + L"armoredcore6.exe") && pc.files.Exists(kSaves + L"1\\AC60000.sl2") && pc.files.Exists(kMod + L"RubiconVR.exe") && !pc.files.Exists(kData),
          "only the game, the saves and that one file are left");
    // The player keeps that file after all, and opens it.
    pc.web.Publish({"0.1.0-rc1"});
    pc.link.clear();
    Player again(pc, kMod);
    Check(again.Now().stage == Stage::NotInstalled && again.Now().big.word == L"Install", "the file that was left says Install, not Repair");
    again.Press(L"Install");
    again.Yes(L"Install");
    Check(!again.host.closed && again.Now().big.word == L"Play" && !pc.link.empty(), "and installs again, with the shortcut");
}

void Pages() {
    FakePc pc;
    PutRelease(pc.files, kMod, "0.1.0-rc1");
    pc.web.Publish({"0.1.0-rc1", "0.1.0-rc2"});
    pc.programs.eac = {L"EasyAntiCheat_EOS.exe"};
    Player p(pc, kMod);
    p.installer.CheckForUpdate();
    p.host.Run();
    SystemPage system(p.host, p.installer);
    UpdatePage update(p.host, p.installer, L"0.1.0-rc1");
    Check(update.Calls(), "the Update page calls when a newer version is out");
    bool one = true, whole = true;
    for (const bool picture : {false, true}) {
        p.host.picture = picture;
        for (Page* page : {static_cast<Page*>(&system), static_cast<Page*>(&update)}) {
            for (const Size window : {Size{520, 480}, Size{1000, 680}, Size{2000, 1300}}) {
                Kit kit;
                kit.Run(p.canvas, window, Kit::Pass::Draw, {}, [&](Kit& k) { page->Show(k); });
                one = one && !kit.buttons().empty();
                for (const std::wstring& w : kit.buttons()) one = one && !w.empty() && w.find(L' ') == std::wstring::npos;
                whole = whole && kit.cut().empty();
            }
        }
    }
    Check(one, "one word on every button of both pages");
    Check(whole, "and nothing on them is cut off, in small and large windows");
}

}  // namespace

int main() {
    Easy();
    Alone();
    NoGame();
    Updating();
    Repairing();
    Sentences();
    Removing();
    Pages();
    std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures;
}
