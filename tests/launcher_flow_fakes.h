#pragma once

// A made-up PC, GitHub and window around the installer's flow (src/launcher/InstallFlow.h) and Home: for install_flow_selftest and
// addon_selftest. Files are in memory (launcher_fakes.h), work runs when the test says so, and nothing real is asked.

#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "launcher/HomePage.h"
#include "launcher/InstallFlow.h"
#include "launcher_fakes.h"

namespace rv::flowfakes {

using namespace rv::ui;

const std::wstring kZip = L"C:\\Users\\Ana Mar\u00EDa\\Downloads\\RubiconVR-v0.1.0-rc1\\", kMod = L"C:\\Users\\Ana Mar\u00EDa\\AppData\\Local\\Programs\\RubiconVR\\";
const std::wstring kGame = L"E:\\Juegos\\steamapps\\common\\AC VI\\Game\\", kData = L"C:\\Users\\Ana Mar\u00EDa\\AppData\\Local\\RubiconVR\\";
const std::wstring kSaves = L"C:\\Users\\Ana Mar\u00EDa\\AppData\\Roaming\\ArmoredCore6\\";

struct FakeWeb : update::Http {
    std::map<std::string, std::string> pages;
    size_t asked = 0;
    std::vector<std::string> paths;                         // every one that was asked for
    std::function<void(const std::string& path)> during;    // while a file is on its way
    bool Get(const std::string& host, const std::string& path, size_t limit, std::string* body, std::string* error, bool (*progress)(void*, size_t, size_t), void* context) override {
        ++asked;
        paths.push_back(host + path);
        const auto it = pages.find(host + path);
        if (it == pages.end()) {
            *error = "no answer from GitHub (offline?) (error 12007)";
            return false;
        }
        if (it->second.size() > limit) {
            *error = "the answer is larger than allowed";
            return false;
        }
        if (progress && !progress(context, it->second.size() / 2, it->second.size())) {
            *error = "stopped";
            return false;
        }
        if (during) during(path);
        if (progress && !progress(context, it->second.size(), it->second.size())) {
            *error = "stopped";
            return false;
        }
        *body = it->second;
        return true;
    }
    // The add-on's zip as the release has it. `files`: other ones, for a bad zip.
    static std::vector<std::pair<std::string, std::string>> DlssFiles(const std::string& version) {
        return {{"rubiconvr_dlss.dll", "our part " + version}, {"nvngx_dlss.dll", "NVIDIA's part"}, {"DLSS-README.txt", "read me"},
                {"licences\\NVIDIA-DLSS-SDK.txt", "NVIDIA's licence"}, {"licences\\NVIDIA-DLSS-third-party.txt", "the notices"}};
    }
    static std::string Folder(const std::string& version) { return std::string(update::kDownloadHost) + update::kDownloadPath + "v" + version + "/"; }
    // The `dlss` ones have the add-on too.
    void Publish(const std::vector<std::string>& versions, const std::vector<std::string>& dlss = {}) {
        std::string list = "[";
        for (const std::string& v : versions) {
            const std::string zip = fakes::MakeZip(fakes::Release(v)), sha = archive::Sha256Hex(zip), name = "RubiconVR-v" + v + ".zip";
            const std::string folder = std::string(update::kDownloadHost) + update::kDownloadPath + "v" + v + "/";
            pages[folder + name] = zip;
            pages[folder + update::kSumsFile] = sha + "  " + name + "\n";
            std::string more;
            if (std::find(dlss.begin(), dlss.end(), v) != dlss.end()) {
                const std::string addon = fakes::MakeZip(DlssFiles(v)), its = "RubiconVR-v" + v + "-DLSS.zip";
                pages[folder + its] = addon;
                pages[folder + update::kSumsFile] += archive::Sha256Hex(addon) + "  " + its + "\n";
                more = ",{\"name\":\"" + its + "\",\"size\":" + std::to_string(addon.size()) + "}";
            }
            list += (list.size() > 1 ? "," : "") + ("{\"tag_name\":\"v" + v + "\",\"draft\":false,\"body\":\"- Better\",\"assets\":[{\"name\":\"" + name + "\",\"size\":" +
                                                    std::to_string(zip.size()) + "}" + more + ",{\"name\":\"SHA256SUMS.txt\",\"size\":90}]}");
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
    std::vector<card::Card> cards = {{card::kNvidia, L"NVIDIA GeForce RTX 3090", 24ull << 30}};
    std::wstring terms = L"NVIDIA's terms.";
    std::string modLog;  // rubiconvr.log
    uint64_t freeBytes = ~0ull;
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
        f->freeBytes = freeBytes;
    }
    std::vector<card::Card> Cards() override { return cards; }
    std::wstring DlssTerms() override { return terms; }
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
    int presses = 0, plays = 0, scaled = 0;
    static HomePage::Parts Parts(Player* p) {
        HomePage::Parts parts;
        parts.stand = [p](Host&) { return p->installer.Now(); };
        parts.look = [p](Host&) { p->installer.Look(); };
        parts.start = [p](const std::function<void(const std::wstring&)>&) { return ++p->plays, HomePage::Start{true, L""}; };
        parts.version = L"x";
        parts.front.desk.read = [p](settings::Parts* files, std::string* ini) { *files = {}, *ini = p->pc.ini; };
        parts.front.desk.change = [p](const std::function<std::string(std::string)>& f) { return p->pc.ini = f(p->pc.ini), true; };
        parts.front.desk.log = [p](const std::wstring&) { return p->pc.modLog; };
        parts.front.upscalers = p->installer.Upscalers();
        parts.front.scaled = [p](int percent) { p->scaled = percent; };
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

inline void PutRelease(fakes::FakeFiles& fs, const std::wstring& dir, const std::string& version) {
    for (const auto& [name, data] : fakes::Release(version)) fs.Put(dir + install::WidenAscii(name), data);
}

}  // namespace rv::flowfakes
