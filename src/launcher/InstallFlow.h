#pragma once

// The one big button, from the opened zip to Play, and the System and Update pages behind it: what is looked at, what a press
// does, in which order, and what the player reads. The PC is behind a small interface (Pc; InstallUi.cpp has the real one),
// so tests/install_flow_selftest.cpp plays all of it with files in memory and a made-up GitHub. No Windows code.

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "launcher/Ini.h"
#include "launcher/Install.h"
#include "launcher/Page.h"
#include "launcher/Preflight.h"
#include "launcher/Setup.h"
#include "launcher/SystemInfo.h"
#include "launcher/Update.h"
#include "launcher/Upscalers.h"

namespace rv::ui {

struct Pc {
    virtual ~Pc() = default;
    virtual install::Files& Files() = 0;
    virtual update::Http& Web() = 0;
    virtual std::string Version() = 0;        // this launcher's, "0.1.0-rc1"
    virtual std::wstring ModFolder() = 0;     // where the mod is installed
    virtual std::wstring SavesFolder() = 0;
    virtual std::wstring Shortcut() = 0;      // the Start menu's, a whole path
    virtual std::wstring Stamp() = 0;         // "20261224-120000"
    virtual std::wstring Profile() = 0;       // "C:\Users\name", to cut out of a report
    virtual void Gather(const Places& at, preflight::Facts* f) = 0;  // all but the mod's files and the headset's answer
    virtual void AskHeadset(preflight::Facts* f) = 0;                // may take seconds
    virtual sysinfo::Lines System() = 0;
    virtual std::vector<card::Card> Cards() = 0;
    virtual std::wstring DlssTerms() = 0;     // what the player agrees to before DLSS is fetched
    virtual bool MakeShortcut(const std::wstring& exe, const std::wstring& link) = 0;
    virtual bool StartAfterThis(const std::wstring& exe) = 0;        // the new launcher, once this one has ended
    virtual bool ShowSelected(const std::wstring& path) = 0;         // the Explorer, with this file or folder selected
    virtual void LeaveFolder() = 0;                                  // a program's current folder cannot be removed
    virtual void StopLog() = 0;
    virtual std::string ReadIni() = 0;        // launcher.ini
    virtual bool WriteIni(const std::string& text) = 0;
};

// Lines for the launcher's log, from any thread.
class HostLog final : public install::Log {
public:
    explicit HostLog(Host& host) : host_(host) {}
    void Line(const std::string& text) override { host_.Log(text); }

private:
    Host& host_;
};
struct NoLog final : install::Log {  // once the data folder is being removed
    void Line(const std::string&) override {}
};

inline std::wstring Mega(long long bytes) { return preflight::Megabytes(static_cast<uint64_t>(bytes < 0 ? 0 : bytes)); }

// UTF-8 as GitHub sends it; what is no letter becomes '?'.
inline std::wstring FromUtf8(const std::string& s) {
    std::wstring out;
    for (size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const int more = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        unsigned v = more == 0 ? c : more == 1 ? c & 0x1Fu : more == 2 ? c & 0x0Fu : c & 0x07u;
        bool ok = more >= 0 && i + static_cast<size_t>(more) < s.size();
        for (int k = 1; ok && k <= more; ++k) {
            const auto d = static_cast<unsigned char>(s[i + static_cast<size_t>(k)]);
            ok = (d & 0xC0) == 0x80;
            v = v << 6 | (d & 0x3Fu);
        }
        if (!ok) {
            out += L'?';
            ++i;
            continue;
        }
        if (v > 0xFFFF) {
            out += static_cast<wchar_t>(0xD800 + ((v - 0x10000) >> 10));
            out += static_cast<wchar_t>(0xDC00 + ((v - 0x10000) & 0x3FF));
        } else {
            out += static_cast<wchar_t>(v);
        }
        i += static_cast<size_t>(more) + 1;
    }
    return out;
}

inline std::string ToUtf8(const std::wstring& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned v = s[i];
        if (v >= 0xD800 && v < 0xDC00 && i + 1 < s.size()) v = 0x10000 + ((v - 0xD800) << 10) + (static_cast<unsigned>(s[++i]) - 0xDC00);
        const int more = v < 0x80 ? 0 : v < 0x800 ? 1 : v < 0x10000 ? 2 : 3;
        constexpr unsigned heads[] = {0, 0xC0, 0xE0, 0xF0};
        out += static_cast<char>(heads[more] | v >> (6 * more));
        for (int k = more - 1; k >= 0; --k) out += static_cast<char>(0x80 | (v >> (6 * k) & 0x3F));
    }
    return out;
}

// Why an install, an update or a repair did not work, for the player. The log has the whole reason.
inline std::wstring WhyNot(const std::string& error, bool cannotWrite) {
    const auto has = [&](const char* part) { return error.find(part) != std::string::npos; };
    if (cannotWrite) return L"Windows does not let Rubicon Eyes write to its folder. Is the disk full, or does a virus scanner guard it?";
    if (has("virus scanner")) return L"A virus scanner took a file of the mod away. Allow Rubicon Eyes in it, then try again.";
    if (has("in use") || has("set aside")) return L"A file of the mod is in use. Close the game, then try again.";
    if (has("disk full")) return L"A file could not be written. Is the disk full?";
    if (has("limit for questions")) return L"GitHub has had too many questions from here. Try again in an hour.";
    if (has("offline?") || has("could not reach") || has("download stopped") || has("cut short") || has("network")) return L"GitHub does not answer. Are you online?";
    if (has("HTTP")) return L"GitHub has a problem of its own. Try again later.";
    return L"It did not work, and nothing was changed. The log says why.";
}

// The same for DLSS: here a file that is not what it should be is worth a sentence of its own.
inline std::wstring WhyNoDlss(const std::string& error, bool cannotWrite) {
    const auto has = [&](const char* part) { return error.find(part) != std::string::npos; };
    if (has("SHA-256") || has("GitHub's own hash") || has(" bytes, not ") || has("larger than allowed") || has("the zip") ||
        has("a damaged zip") || has("could not unpack") || has("does not name")) {
        return L"What came from GitHub is not the file we published, so it was not used.";
    }
    return WhyNot(error, cannotWrite);
}

// launcher.ini: the terms the player has agreed to, by the first letters of their hash. Other terms are shown again.
inline constexpr const char* kTermsKey = "dlss_terms";

class Installer {
public:
    Installer(Host& host, Pc& pc) : host_(host), pc_(pc), log_(host) { bySelf_ = ini::GetInt(pc_.ReadIni(), update::kCheckKey, 0) != 0; }

    // --- For the window's thread ----------------------------------------------------------------------------

    setup::Now Known() {
        const std::lock_guard<std::mutex> lock(lock_);
        return now_;
    }

    Stand Now() {
        const setup::Now now = Known();
        const setup::Said said = setup::Decide(now);
        Stand s;
        s.findings = Lamps(now);
        if (busy_ || removed_) {
            s.stage = Stage::Installing;
            s.big.word = word_;
            s.line = Line();
            s.part = removed_ ? 0.0f : part_.load();
            return s;
        }
        constexpr Stage stages[] = {Stage::Looking, Stage::NoGame, Stage::NotInstalled, Stage::GameRunning, Stage::Wrong, Stage::UpdateThere, Stage::Ready};
        s.stage = stages[static_cast<int>(said.step)];
        s.line = failed_.empty() || said.step == setup::Step::GameRunning ? said.line : failed_;
        s.big.word = setup::Word(said.big);
        if (!said.grey) {
            switch (said.big) {
                case setup::Do::Browse: s.big.press = [this] { Browse(); }; break;
                case setup::Do::Install: s.big.press = [this] { Install(); }; break;
                case setup::Do::Repair: s.big.press = [this] { Repair(); }; break;
                case setup::Do::Recheck: s.big.press = [this] { Look(true); }; break;
                default: break;  // Play: the window starts the game
            }
        }
        if (said.update) s.second = {L"Update", [this] { Update(); }};
        if (said.repair && !said.update) s.second = {L"Repair", [this] { Repair(); }};
        return s;
    }

    // Looks at everything again. `all`: also what hardly changes (the mod's files, a headset that answered).
    void Look(bool all = false) {
        if (host_.Picture() || busy_ || removed_ || fetch_ == Fetch::Placing) return;
        if (all) failed_.clear();
        if (looking_) {
            again_ = true;
            againAll_ = againAll_ || all;
            return;
        }
        looking_ = true;
        const Places at = host_.Where();
        host_.Work([this, at, all] { LookNow(at, all); },
                   [this] {
                       looking_ = false;
                       if (again_) {
                           const bool everything = againAll_;
                           again_ = againAll_ = false;
                           Look(everything);
                       }
                       host_.Redraw();
                   });
        if (bySelf_ && !asked_) CheckForUpdate();
    }

    void Browse() {
        std::wstring dir = host_.PickFolder(L"The folder with armoredcore6.exe");
        if (dir.empty()) return;
        if (dir.back() != L'\\') dir += L'\\';
        for (const wchar_t* below : {L"", L"Game\\"}) {
            if (!pc_.Files().Exists(dir + below + launch::kGameExe)) continue;
            if (!pc_.WriteIni(ini::Set(pc_.ReadIni(), "game_dir", ToUtf8(dir + below)))) host_.Log("install: launcher.ini could not be written");
            host_.FindAgain();
            Look(true);
            return;
        }
        host_.Say(L"armoredcore6.exe is not in that folder.");
    }

    void Install() {
        if (!MayStart()) return;
        if (Known().where == setup::Where::Unpacked) {
            const std::wstring from = host_.Where().launcher;
            Begin(L"Install", L"Checking the files.");
            Put(true, [this, from](std::string* error) {
                install::Package p = install::OpenFolder(pc_.Files(), from);
                *error = p.error;
                return p;
            }, [this](const std::wstring& mod) { RetireDlss(mod); });
            return;
        }
        // Only RubiconVR.exe is here, or the unpacked files are damaged: the rest comes from GitHub, after a yes with its size.
        FromGitHub(L"Install", L"Only RubiconVR.exe is here, not the whole download.", true);
    }

    void Repair() {
        if (MayStart()) FromGitHub(L"Repair", L"Only the damaged files are replaced. Your settings stay.", false);
    }

    void Update() {
        if (!MayStart() || found_.newer.empty()) return;
        const update::Release release = found_.newer.front();
        std::wstring text;
        for (const std::string& line : update::NoteLines(release.notes, 4)) text += FromUtf8(line) + L"\n";
        if (!text.empty()) text += L"\n";
        text += L"Gets " + Mega(release.size) + L" from GitHub and checks it, then replaces the mod's files and opens this window again. Your settings stay.";
        if (const addon::Seen dlss = Known().facts.dlss; dlss.state != addon::State::Absent && !(dlss.byHand && release.dlss.empty())) {
            text += release.dlss.empty() ? std::wstring(L" DLSS is not out for that version yet: it goes off until you fetch it again.")
                                         : L" DLSS comes along, " + Mega(release.dlssSize) + L" more.";
        }
        host_.Ask({L"Update to " + install::WidenAscii(update::Plain(release.tag)) + L"?", text, L"Update", L"Cancel", [this, release] { Get(L"Update", release, false); }});
    }

    // --- Newer versions ----------------------------------------------------------------------------------------

    void CheckForUpdate() {
        if (checking_ || host_.Picture() || !Updatable()) return;
        checking_ = asked_ = true;
        auto found = std::make_shared<update::Found>();
        host_.Work([this, found] { *found = update::Look(pc_.Web(), log_, pc_.Version()); },
                   [this, found] {
                       checking_ = false;
                       answered_ = found->ok;
                       if (found->ok) {
                           found_ = *found;
                           const std::lock_guard<std::mutex> lock(lock_);
                           now_.newer = found_.newer.empty() ? std::string{} : update::Plain(found_.newer.front().tag);
                       } else {
                           why_ = WhyNot(found->error, false);
                       }
                       host_.Redraw();
                   });
    }
    bool Updatable() { return Known().where != setup::Where::Development; }
    bool BySelf() const { return bySelf_; }
    void BySelf(bool on) {
        bySelf_ = on;
        if (!pc_.WriteIni(ini::Set(pc_.ReadIni(), update::kCheckKey, on ? "1" : "0"))) host_.Say(L"That could not be saved.");
        if (on && !asked_) CheckForUpdate();
    }
    bool Checking() const { return checking_; }
    bool Asked() const { return asked_; }
    bool Answered() const { return answered_; }
    const std::wstring& Why() const { return why_; }
    const update::Found& FoundNow() const { return found_; }
    bool Busy() const { return busy_ || fetch_ != Fetch::No; }

    // --- DLSS, the add-on (Addon.h) ---------------------------------------------------------------------------

    UpscalerDesk Upscalers() {
        return {[this] { return UpscalersNow(); }, [this](std::function<void()> then) { GetDlss(std::move(then)); }, [this] { StopDlss(); }, [this] { return TickDlss(); },
                [this](bool on) { held_ = on; }, [this] { return pc_.DlssTerms(); }};
    }

    UpscalerNow UpscalersNow() {
        const setup::Now now = Known();
        UpscalerNow u;
        u.looked = now.looked && now.pcLooked;
        u.installed = !now.looked || now.facts.installed;
        u.card = now.card;
        u.fsrFile = !u.looked || !u.installed || now.fsrFile;
        u.dlss = now.facts.dlss;
        u.fetch = fetch_;
        u.part = fetch_ == Fetch::Loading ? dlssPart_.load() : -1.0f;
        u.size = dlssSize_;
        u.failed = dlssFailed_;
        u.asked = {now.facts.eyeWidth, now.facts.eyeHeight};
        return u;
    }

    // From the press to the files beside the mod; `then`: they are in, turn it on. Nothing is fetched twice, and the terms are shown once.
    void GetDlss(std::function<void()> then) {
        if (host_.Picture() || busy_ || removed_ || fetch_ != Fetch::No) return;
        dlssFailed_.clear();
        if (Known().facts.dlss.state == addon::State::Whole) {
            if (then) then();
            return;
        }
        if (!Known().facts.installed) return NoDlss(L"Install the mod first; then DLSS has a folder to go into.");
        if (!Updatable()) return NoDlss(L"This is a development build: it fetches nothing. Put the add-on's files beside it by hand.");
        fetch_ = Fetch::Asking;
        host_.Redraw();
        auto found = std::make_shared<update::Found>();
        host_.Work([this, found] { *found = update::Look(pc_.Web(), log_, pc_.Version()); },
                   [this, found, then] {
                       fetch_ = Fetch::No;
                       const std::wstring version = install::WidenAscii(pc_.Version());
                       if (!found->ok) return NoDlss(WhyNoDlss(found->error, false));
                       if (!found->hasSame || found->same.dlss.empty()) return NoDlss(L"DLSS is not on GitHub for version " + version + L" yet. Try again another day.");
                       const update::Release release = found->same;
                       // Its parts lie on the disk twice for a moment: in the folder they arrive in, and those they replace.
                       const uint64_t need = 2 * static_cast<uint64_t>(std::max(0ll, release.dlssSize)) + (32ull << 20);
                       const preflight::Facts f = Known().facts;
                       if (f.freeBytes < need) return NoDlss(L"There is not enough room on " + f.drive + L": DLSS needs " + preflight::Megabytes(need) + L".");
                       const std::wstring terms = pc_.DlssTerms();
                       const std::string mark = archive::Sha256Hex(ToUtf8(terms)).substr(0, 12);
                       if (ini::Get(pc_.ReadIni(), kTermsKey) == mark) return LoadDlss(release, then);
                       host_.Ask(DlssQuestion(Mega(release.dlssSize), terms, [this, release, then, mark] {
                           if (!pc_.WriteIni(ini::Set(pc_.ReadIni(), kTermsKey, mark))) host_.Log("dlss: launcher.ini could not be written: the terms will be shown again");
                           LoadDlss(release, then);
                       }));
                       host_.Redraw();
                   });
    }

    void StopDlss() {
        dlssFailed_.clear();
        if (fetch_ == Fetch::Loading) dlssStop_ = true;
        if (fetch_ == Fetch::Waiting) fetch_ = Fetch::No, dlss_.reset(), dlssThen_ = nullptr;
        host_.Redraw();
    }

    // The game was running when the files were ready: is it still?
    bool TickDlss() {
        if (fetch_ == Fetch::Waiting && ++dlssTicks_ % 20 == 0) PutDlss();
        return fetch_ != Fetch::No;
    }

    // --- Taking it off --------------------------------------------------------------------------------------------

    void Uninstall(install::Keep keep) {
        if (!MayStart()) return;
        const Places& where = host_.Where();
        const install::Places at = {where.launcher, where.game, where.data, pc_.SavesFolder(), pc_.Shortcut()};
        auto plan = std::make_shared<install::Removal>();
        host_.Work([this, at, keep, plan] { *plan = install::PlanRemoval(pc_.Files(), at, keep); },
                   [this, at, plan] {
                       host_.Ask({L"Uninstall Rubicon Eyes?", install::RemovalLine(*plan), L"Uninstall", L"Cancel", [this, at, plan] { RemoveNow(at, plan); }});
                       host_.Redraw();
                   });
    }

    // --- The report -------------------------------------------------------------------------------------------------

    std::wstring ReportText() {
        const setup::Now now = Known();
        sysinfo::Lines lines;
        lines.emplace_back(L"Rubicon Eyes", install::WidenAscii(pc_.Version()));
        {
            const std::lock_guard<std::mutex> lock(lock_);
            lines.insert(lines.end(), system_.begin(), system_.end());
        }
        for (const preflight::Check& c : preflight::Checks(now.facts)) {
            constexpr const wchar_t* words[] = {L"ok", L"waiting", L"note", L"STOP"};
            lines.emplace_back(c.name + L" (" + words[static_cast<int>(c.level)] + L")", c.Text());
        }
        return sysinfo::Report(lines, pc_.Profile());
    }

    // --- Lamps -------------------------------------------------------------------------------------------------------

    static Level Lamp(preflight::Level l) {
        return l == preflight::Level::Ready ? Level::Good : l == preflight::Level::Wait ? Level::Wait : l == preflight::Level::Warn ? Level::Note : Level::Bad;
    }

    // Home's four lamps: a word or two each. The System page has the sentences.
    static std::vector<Finding> Lamps(const setup::Now& now) {
        using preflight::Id;
        const preflight::Facts& f = now.facts;
        if (!now.looked) return {{Level::Wait, L"Game", L"Looking"}, {Level::Wait, L"Version", L"Looking"}, {Level::Wait, L"Headset", L"Looking"}, {Level::Wait, L"Mod", L"Looking"}};
        const std::vector<preflight::Check> checks = preflight::Checks(f);
        const auto level = [&](Id id) {
            const preflight::Check* c = preflight::Find(checks, id);
            return c ? Lamp(c->level) : Level::Wait;
        };
        const bool whole = f.runtime.Whole();
        const size_t bad = f.files.Bad().size();
        std::vector<Finding> out;
        out.push_back({level(Id::Game), L"Game", f.gameFound ? L"Found" : L"Not found"});
        out.push_back({level(Id::Version), L"Version", f.build ? preflight::VersionText(*f.build) : f.gameFound ? L"Unknown" : L"No game yet"});
        out.push_back({whole ? level(Id::Headset) : Level::Bad, L"Headset",
                       !whole                                         ? L"No program for it"
                       : f.answer == preflight::Answer::Waiting       ? L"Looking"
                       : f.answer != preflight::Answer::Found         ? L"No answer yet"
                       : f.headset.empty()                            ? L"Connected"
                                                                      : f.headset});
        out.push_back({level(Id::Mod), L"Mod",
                       !f.installed ? L"Not installed yet" : bad ? install::Count(bad, L"file damaged", L"files damaged") : install::WidenAscii(f.version)});
        for (Finding& l : out) l.stops = l.level == Level::Bad;
        return out;
    }

private:
    // --- On a thread of its own ---------------------------------------------------------------------------------------

    // The add-on's files, all read, and the PC's cards: after the first look is shown, so that Play need not wait for it.
    void LookAtUpscalers(setup::Now* now, const std::wstring& dir) {
        now->facts.dlss = now->facts.installed ? addon::Look(pc_.Files(), dir, pc_.Version()) : addon::Seen{};
        now->fsrFile = pc_.Files().Exists(dir + install::kUpscalerFile);
        if (!now->pcLooked) now->card = card::Pick(pc_.Cards());
        now->pcLooked = true;
    }

    void LookNow(const Places& at, bool all) {
        const int turn = dlssTurn_;
        setup::Now now = Known();
        preflight::Facts& f = now.facts;
        const bool files = all || !now.looked;
        f.version = pc_.Version();
        if (files) {
            f.files = install::Verify(pc_.Files(), at.launcher);
            const std::wstring mod = pc_.ModFolder();
            now.where = setup::WhereAmI(!mod.empty() && install::Lower(at.launcher) == install::Lower(mod), f.files);
            f.installed = now.where == setup::Where::Installed || now.where == setup::Where::Development;
            if (now.where == setup::Where::Installed && !f.files.list && f.files.listError.empty()) f.files.listError = "FILES.txt is missing";
            now.installedVersion.clear();
            if (!f.installed && pc_.Files().Exists(mod + install::kLauncherFile)) now.installedVersion = install::Verify(pc_.Files(), mod).version;
        }
        pc_.Gather(at, &f);
        if (!f.runtime.Whole()) f.answer = preflight::Answer::Waiting;
        now.looked = true;
        Store(now, turn);
        host_.Redraw();
        if (files) {
            LookAtUpscalers(&now, at.launcher);
            Store(now, turn);
            host_.Redraw();
            const sysinfo::Lines system = pc_.System();
            const std::lock_guard<std::mutex> lock(lock_);
            system_ = system;
        }
        if (!f.programs.gameRunning && f.runtime.Whole() && (all || f.answer != preflight::Answer::Found)) {
            pc_.AskHeadset(&f);
            Store(now, turn);
            host_.Redraw();
        }
    }

    // --- Getting and putting ----------------------------------------------------------------------------------------------

    // The same version's zip again. `wanted`: what the player is told before the yes.
    void FromGitHub(const wchar_t* word, std::wstring wanted, bool shortcut) {
        Begin(word, L"Asking GitHub for version " + install::WidenAscii(pc_.Version()) + L".");
        auto found = std::make_shared<update::Found>();
        host_.Work([this, found] { *found = update::Look(pc_.Web(), log_, pc_.Version()); },
                   [this, found, word, wanted, shortcut] {
                       End();
                       if (!found->ok) {
                           failed_ = WhyNot(found->error, false) + L" Or unpack the whole zip and start RubiconVR.exe there.";
                       } else if (!found->hasSame) {
                           failed_ = L"Version " + install::WidenAscii(pc_.Version()) + L" is not on GitHub. Unpack the whole zip and start RubiconVR.exe there.";
                       } else {
                           const update::Release release = found->same;
                           host_.Ask({std::wstring(word) + L" from GitHub?", wanted + L" Gets " + Mega(release.size) + L" from GitHub and checks it first.", word, L"Cancel",
                                      [this, release, word, shortcut] { Get(word, release, shortcut); }});
                       }
                       host_.Redraw();
                   });
    }

    void Get(const wchar_t* word, const update::Release& release, bool shortcut) {
        if (!MayStart()) return;
        Begin(word, L"Getting " + Mega(release.size) + L" from GitHub.");
        part_ = 0.0f;
        const auto progress = [](void* self, size_t done, size_t total) {
            static_cast<Installer*>(self)->Progress(done, total);
            return true;
        };
        // An add-on that is there belongs to the version it was fetched for: the new version's comes along, both of them whole before
        // a file is changed. One that cannot be had does not hold up the mod, but the old one goes off with the old version.
        const addon::Seen dlss = Known().facts.dlss;
        const bool same = update::Plain(release.tag) == (dlss.byHand ? pc_.Version() : dlss.version);
        const bool along = dlss.state != addon::State::Absent && (!same || dlss.state != addon::State::Whole);
        auto addon = std::make_shared<addon::Package>();
        Put(
            shortcut,
            [this, release, along, addon, progress](std::string* error) {
                update::Download d = update::Fetch(pc_.Web(), log_, release, progress, this);
                *error = d.error;
                if (d.ok && along && !release.dlss.empty()) {
                    SetLine(L"Getting " + Mega(release.dlssSize) + L" for DLSS.");
                    part_ = 0.0f;
                    *addon = addon::Fetch(pc_.Web(), log_, release, progress, this);
                }
                return std::move(d.package);
            },
            [this, addon](const std::wstring& mod) {
                if (addon->ok) addon::Place(pc_.Files(), log_, *addon, mod);
                RetireDlss(mod);
            });
    }

    // --- DLSS ----------------------------------------------------------------------------------------------------------------

    // After the mod's own files were changed: an add-on of another version than the one that is there now does not stay with it.
    void RetireDlss(const std::wstring& mod) {
        std::string list;
        if (!pc_.Files().Exists(mod + install::kDlssRecord) || !pc_.Files().Read(mod + install::kListFile, &list)) return;
        const install::FileList now = install::ParseFileList(list);
        if (now.ok && addon::Look(pc_.Files(), mod, now.version).state == addon::State::Other) addon::Remove(pc_.Files(), log_, mod);
    }

    void NoDlss(std::wstring why) {
        host_.Log("dlss: not fetched: " + ToUtf8(why));
        dlssFailed_ = std::move(why);
        fetch_ = Fetch::No;
        dlss_.reset(), dlssThen_ = nullptr;
        host_.Redraw();
    }

    void LoadDlss(const update::Release& release, std::function<void()> then) {
        if (busy_ || removed_ || fetch_ != Fetch::No) return;
        fetch_ = Fetch::Loading;
        dlssPart_ = 0.0f, dlssSize_ = release.dlssSize, dlssStop_ = false, dlssThen_ = std::move(then);
        host_.Redraw();
        auto got = std::make_shared<addon::Package>();
        host_.Work(
            [this, release, got] {
                *got = addon::Fetch(pc_.Web(), log_, release,
                                    [](void* self, size_t done, size_t total) {
                                        auto* i = static_cast<Installer*>(self);
                                        const float part = total ? static_cast<float>(done) / static_cast<float>(total) : -1.0f;
                                        if (part < 0 || part - i->dlssPart_.load() >= 0.01f || done == total) i->dlssPart_ = part, i->host_.Redraw();
                                        return !i->dlssStop_.load();
                                    },
                                    this);
            },
            [this, got] {
                if (dlssStop_) {
                    NoDlss({});
                    host_.Say(L"Stopped. Nothing was changed.");
                } else if (!got->ok) {
                    NoDlss(WhyNoDlss(got->error, false));
                } else {
                    dlss_ = got;
                    PutDlss();
                }
            });
    }

    void PutDlss() {
        if (busy_ || held_ || host_.GameRunning()) {  // the game has the old files open, and must not begin with half of the new ones
            fetch_ = Fetch::Waiting;
            host_.Redraw();
            return;
        }
        fetch_ = Fetch::Placing;
        ++dlssTurn_;
        host_.KeepOpen(L"DLSS is being put in. One moment, please.");
        host_.Redraw();
        const std::wstring dir = host_.Where().launcher;
        auto placed = std::make_shared<addon::Placed>();
        auto now = std::make_shared<setup::Now>(Known());
        host_.Work(
            [this, dir, placed, now] {
                *placed = addon::Place(pc_.Files(), log_, *dlss_, dir);
                LookAtUpscalers(now.get(), dir);
            },
            [this, placed, now] {
                host_.KeepOpen({});
                {
                    const std::lock_guard<std::mutex> lock(lock_);
                    now_.facts.dlss = now->facts.dlss;
                    ++dlssTurn_;
                }
                if (!placed->ok) return NoDlss(WhyNoDlss(placed->error, placed->cannotWrite));
                fetch_ = Fetch::No;
                dlss_.reset();
                const std::function<void()> then = std::move(dlssThen_);
                dlssThen_ = nullptr;
                if (then) then();
                host_.Redraw();
            });
    }

    void Progress(size_t done, size_t total) {
        const float part = total ? static_cast<float>(done) / static_cast<float>(total) : -1.0f;
        if (part < 0 || (part - part_.load() < 0.01f && done != total)) return;
        part_ = part;
        host_.Redraw();
    }

    // The package, wherever it comes from, into the mod's folder; then the launcher that lies there takes over.
    // `after`: once they are in, on the same thread, with that folder.
    template <typename Source>
    void Put(bool shortcut, Source source, std::function<void(const std::wstring&)> after = {}) {
        const std::wstring mod = pc_.ModFolder();
        auto placed = std::make_shared<install::Placed>();
        host_.Work(
            [this, source, placed, mod, after] {
                std::string error;
                const install::Package package = source(&error);
                if (!package.ok) {
                    placed->error = error;
                    return;
                }
                SetLine(L"Putting the files in.");
                part_ = -1.0f;
                host_.Redraw();
                // Into the mod's own folder: also when its list of files is what is broken.
                *placed = install::Place(pc_.Files(), log_, package, mod, pc_.Stamp(), true);
                if (placed->ok && after) after(mod);
            },
            [this, placed, mod, shortcut] {
                End();
                const std::wstring exe = mod + install::kLauncherFile;
                const bool here = install::Lower(host_.Where().launcher) == install::Lower(mod);
                if (!placed->ok) {
                    host_.Log("install: not done: " + placed->error);
                    failed_ = WhyNot(placed->error, placed->cannotWrite);
                    Look();
                } else {
                    if (shortcut && !pc_.MakeShortcut(exe, pc_.Shortcut())) host_.Log("install: the Start menu's shortcut could not be made");
                    if (here && !placed->launcherReplaced) {  // this launcher is still the right one
                        host_.Say(shortcut ? L"Installed." : L"Repaired.");
                        Look(true);
                    } else if (pc_.StartAfterThis(exe)) {
                        host_.Close();
                    } else {
                        host_.Log("install: the installed launcher could not be started");
                        failed_ = L"It is installed. Close this window and start Rubicon Eyes from the Start menu.";
                    }
                }
                host_.Redraw();
            });
    }

    void RemoveNow(const install::Places& at, const std::shared_ptr<install::Removal>& plan) {
        if (!MayStart()) return;
        Begin(L"Uninstall", L"Taking Rubicon Eyes off this PC.");
        host_.Log("remove: " + std::to_string(plan->files.size()) + " file(s) and " + std::to_string(plan->trees.size()) + " folder(s) to go; this log may be one of them");
        pc_.StopLog();
        auto done = std::make_shared<install::Removed>();
        host_.Work(
            [this, at, plan, done] {
                NoLog silent;
                pc_.LeaveFolder();
                *done = install::Remove(pc_.Files(), silent, *plan, at);
            },
            [this, at, plan, done] {
                End();
                removed_ = true;
                const std::wstring text = install::RemovedLine(*done, *plan);
                SetLine(text);
                // This launcher itself is what is left: nobody but the player can delete it.
                const std::wstring left = plan->launcher.empty() ? std::wstring{} : done->folderIsOurs ? at.mod : plan->launcher;
                host_.Ask({done->ok ? L"Uninstalled" : L"Almost uninstalled", text, L"Close", L"", [this, left, at] {
                               if (!left.empty() && !pc_.ShowSelected(left)) host_.Open(at.mod);
                               host_.Close();
                           }});
                host_.Redraw();
            });
    }

    // --- Small things ---------------------------------------------------------------------------------------------------------

    bool MayStart() {
        if (busy_ || removed_) return false;
        if (fetch_ != Fetch::No) {
            host_.Say(L"DLSS is still on its way. Wait for it, or press Stop on Home.");
            return false;
        }
        failed_.clear();
        if (host_.GameRunning()) {
            host_.Say(L"The game is running. Close it first.");
            Look();
            return false;
        }
        return true;
    }
    void Begin(const wchar_t* word, std::wstring line) {
        busy_ = true;
        word_ = word;
        part_ = -1.0f;
        SetLine(std::move(line));
        host_.KeepOpen(L"Still at work on the files. One moment, please.");
        host_.Redraw();
    }
    void End() {
        busy_ = false;
        host_.KeepOpen({});
    }
    void SetLine(std::wstring line) {
        const std::lock_guard<std::mutex> lock(lock_);
        line_ = std::move(line);
    }
    std::wstring Line() {
        const std::lock_guard<std::mutex> lock(lock_);
        return line_;
    }
    // What a look found. A newer version is the window's thread's to know, and an add-on put in since the look began is newer than the look.
    void Store(const setup::Now& now, int turn) {
        const std::lock_guard<std::mutex> lock(lock_);
        const std::string newer = now_.newer;
        const addon::Seen dlss = now_.facts.dlss;
        now_ = now;
        now_.newer = newer;
        if (turn != dlssTurn_) now_.facts.dlss = dlss;
    }

    // DLSS. The window's thread's, but the three the download's thread shares.
    Fetch fetch_ = Fetch::No;
    bool held_ = false;
    int dlssTicks_ = 0;
    long long dlssSize_ = 0;
    std::wstring dlssFailed_;
    std::shared_ptr<addon::Package> dlss_;   // checked, not in yet
    std::function<void()> dlssThen_;
    std::atomic<float> dlssPart_{0.0f};
    std::atomic<bool> dlssStop_{false};
    std::atomic<int> dlssTurn_{0};           // counts each time the files were changed

    Host& host_;
    Pc& pc_;
    HostLog log_;
    std::mutex lock_;        // now_, system_, line_
    setup::Now now_;
    sysinfo::Lines system_;
    std::wstring line_;
    std::atomic<float> part_{-1.0f};
    // The window's thread alone:
    bool looking_ = false, again_ = false, againAll_ = false, busy_ = false, removed_ = false;
    bool bySelf_ = false, asked_ = false, checking_ = false, answered_ = false;
    std::wstring word_, failed_, why_;
    update::Found found_;
};

// --- The pages -----------------------------------------------------------------------------------------------------------------

// Every check with its sentence and its button; the report; taking the mod off.
class SystemPage : public Page {
public:
    SystemPage(Host& host, Installer& installer) : host_(host), installer_(installer) {}
    const wchar_t* Name() const override { return L"System"; }
    void Open() override { installer_.Look(); }

    void Show(Kit& kit) override {
        kit.Title(L"System", L"What a start in VR needs, and what is so on this PC.");
        kit.Space(8);
        const setup::Now now = host_.Picture() ? Example() : installer_.Known();
        if (!now.looked) {
            kit.Say(L"Looking.");
        } else {
            for (const preflight::Check& c : preflight::WorstFirst(preflight::Checks(now.facts))) {
                if (kit.Fact(Installer::Lamp(c.level), c.name, c.Text(), preflight::Word(c.action))) Do(c.action);
            }
        }
        kit.Space(16);
        kit.Row();
        if (kit.Button(L"Recheck")) installer_.Look(true);
        if (kit.Button(L"Copy")) host_.Say(host_.Copy(installer_.ReportText()) ? L"Copied. Paste it where you ask for help." : L"It could not be copied.");
        kit.EndRow();
        kit.Space(6);
        kit.Say(L"Copy takes this list and your PC's parts as text, without your name. Nothing is sent.", look::kDim, Type::Small);

        if (!now.looked || !now.facts.installed) return;
        kit.Head(L"Uninstall", L"Takes the mod off this PC and gives the game its own graphics settings back. Your save games are not touched.");
        kit.Switch(L"Keep recordings and logs", recordings_);
        kit.Switch(L"Keep the backups of your saves", saves_);
        kit.Space(12);
        kit.Enable(!installer_.Busy());
        if (kit.Button(L"Uninstall")) installer_.Uninstall({recordings_, saves_});
        kit.Enable(true);
        kit.Space(8);
    }

    static setup::Now Example() {
        setup::Now n;
        n.looked = true;
        preflight::Facts& f = n.facts;
        f.version = "0.1.0";
        f.files.list = f.files.modThere = f.files.soundsListed = true;
        f.files.files = {{L"rubiconvr.asi", install::State::Whole}};
        f.files.sounds = install::State::Whole;
        f.steamFound = f.gameFound = true;
        f.build = preflight::kKnown;
        f.programs.steamRunning = true;
        f.runtime = {L"x", true, true, L"Virtual Desktop"};
        f.answer = preflight::Answer::NoHeadset;
        f.drive = L"C:";
        f.overlays = {L"RivaTuner Statistics Server"};
        return n;
    }

private:
    void Do(preflight::Mend m) {
        switch (m) {
            case preflight::Mend::Recheck: installer_.Look(true); break;
            case preflight::Mend::Repair: installer_.Repair(); break;
            case preflight::Mend::Update: host_.Go(L"Update"); break;
            case preflight::Mend::Browse: installer_.Browse(); break;
            case preflight::Mend::Folder: host_.Open(host_.Where().game); break;
            case preflight::Mend::Dlss:
                installer_.GetDlss([this] { host_.Say(L"DLSS is whole again."); });
                host_.Go(L"Home");  // it is seen there
                break;
            default: break;
        }
    }

    Host& host_;
    Installer& installer_;
    bool recordings_ = false, saves_ = true;
};

class UpdatePage : public Page {
public:
    UpdatePage(Host& host, Installer& installer, std::wstring version) : host_(host), installer_(installer), version_(std::move(version)) {}
    const wchar_t* Name() const override { return L"Update"; }
    bool Calls() const override { return !installer_.FoundNow().newer.empty(); }

    void Show(Kit& kit) override {
        const bool picture = host_.Picture();
        kit.Title(L"Update", L"You have version " + (picture ? std::wstring(L"0.1.0") : version_) + L".");
        kit.Space(8);
        if (!picture && !installer_.Updatable()) {
            kit.Say(L"This is a development build: it is not updated from here.");
            return;
        }
        bool bySelf = installer_.BySelf();
        if (kit.Switch(L"Look by itself", bySelf, L"Asks GitHub each time this window opens. Nothing about you or your PC is sent.")) installer_.BySelf(bySelf);
        kit.Space(14);
        update::Found found = installer_.FoundNow();
        if (picture) {
            found.newer.resize(1);
            found.newer[0].tag = "v0.1.1";
            found.newer[0].size = 38ll << 20;
            found.newer[0].notes = "- Reloads by hand are easier to catch\n- Fewer long frames in missions";
        }
        const bool there = !found.newer.empty();
        kit.Row();
        kit.Enable(!installer_.Checking() && !installer_.Busy());
        if (there && kit.Button(L"Update", ButtonKind::Main)) installer_.Update();
        if (kit.Button(L"Check")) installer_.CheckForUpdate();
        kit.Enable(true);
        if (kit.Button(L"Releases")) host_.Open(update::kReleasesPage);
        kit.EndRow();
        kit.Space(12);
        if (!there) {
            kit.Say(installer_.Checking()   ? L"Asking GitHub."
                    : !installer_.Asked()   ? L"Nobody has looked yet."
                    : installer_.Answered() ? L"This is the newest version."
                                            : installer_.Why());
            return;
        }
        for (const update::Release& r : found.newer) {
            kit.Head(L"New in " + install::WidenAscii(update::Plain(r.tag)));
            kit.Space(8);
            const std::vector<std::string> lines = update::NoteLines(r.notes, 24);
            for (const std::string& line : lines) kit.Say(FromUtf8(line)), kit.Space(4);
            if (lines.empty()) kit.Say(L"Its page on GitHub says more.");
        }
        kit.Space(8);
    }

private:
    Host& host_;
    Installer& installer_;
    std::wstring version_;
};

}  // namespace rv::ui
