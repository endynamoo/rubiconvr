#pragma once

// Where the player stands between the opened zip and the game in VR, as one big button and one sentence: Browse, Install,
// Repair, Recheck or Play (docs/INSTALL.md). Facts in (Preflight.h), the decision out; InstallUi.cpp shows it. No Windows
// code here (tests/preflight_selftest.cpp).
//
// RubiconVR.exe can lie in three places:
//   - the mod's own folder, %LOCALAPPDATA%\Programs\RubiconVR: installed;
//   - a folder with the mod but no FILES.txt: a development build, which starts from where it is;
//   - anywhere else, unpacked or alone: Install puts everything into the mod's own folder.

#include <algorithm>
#include <string>

#include "launcher/Card.h"
#include "launcher/Install.h"
#include "launcher/Preflight.h"
#include "launcher/Update.h"

namespace rv::setup {

enum class Where { Installed, Development, Unpacked, Alone };

// `here`: the launcher's folder as Verify() saw it.
inline Where WhereAmI(bool inModFolder, const install::Report& here) {
    const bool list = here.list || !here.listError.empty();
    if (inModFolder && (list || here.modThere)) return Where::Installed;  // else only the launcher is left there, after an uninstall
    if (!list) return here.modThere ? Where::Development : Where::Alone;
    const bool whole = here.list && here.Bad().empty();
    return whole ? Where::Unpacked : Where::Alone;  // damaged: as good as alone, Install gets a fresh one
}

// The files without which there is no VR.
inline bool Needed(const std::wstring& path) {
    const std::wstring p = install::Lower(path);
    return p.ends_with(L".asi") || p.ends_with(L".dll") || p.ends_with(L".exe");
}
inline bool NeededWhole(const install::Report& r) {
    const std::vector<std::wstring> bad = r.Bad();
    return r.list && r.modThere && std::none_of(bad.begin(), bad.end(), Needed);
}

// May the launcher that was opened simply start the installed one? When that one is whole and not older.
inline bool HandOver(Where where, const std::string& version, const install::Report& installed) {
    if (where == Where::Installed || where == Where::Development || !NeededWhole(installed)) return false;
    const update::Version have = update::ParseVersion(installed.version), mine = update::ParseVersion(version);
    return have.ok && mine.ok && update::Compare(have, mine) >= 0;
}

enum class Step { Looking, NoGame, NotInstalled, GameRunning, Wrong, UpdateThere, Ready };
enum class Do { None, Browse, Install, Repair, Recheck, Play };

struct Now {
    bool looked = false;            // the first look is done
    Where where = Where::Installed;
    std::string installedVersion;   // in the mod's own folder, when this launcher is another one; empty: none
    preflight::Facts facts;
    std::string newer;              // a newer version is out; empty: none known
    // For the upscalers (Upscalers.h); `facts.dlss` belongs to them too.
    bool pcLooked = false;
    card::Card card;
    bool fsrFile = false;           // amd_fidelityfx_dx12.dll is beside the mod
};

struct Said {
    Step step = Step::Looking;
    std::wstring line;
    Do big = Do::Play;
    bool grey = false;              // the big button cannot be pressed now
    bool update = false;            // a small Update beside the sentence
    bool repair = false;            // a small Repair beside it
};

inline Said Decide(const Now& now) {
    using preflight::Id;
    using preflight::Level;
    Said s;
    const auto say = [&](Step step, std::wstring line, Do big, bool grey = false) {
        s.step = step;
        s.line = std::move(line);
        s.big = big;
        s.grey = grey;
        return s;
    };
    const preflight::Facts& f = now.facts;
    if (!now.looked) return say(Step::Looking, L"Looking for the game.", Do::Play, true);
    const bool here = now.where == Where::Installed || now.where == Where::Development;
    if (f.programs.gameRunning) return say(Step::GameRunning, L"The game is running.", here ? Do::Play : Do::Install, true);
    if (!f.gameFound) return say(Step::NoGame, L"Armored Core VI was not found. Choose the folder it is in.", Do::Browse);
    if (!here) {
        const std::wstring version = install::WidenAscii(f.version);
        if (now.where == Where::Alone) return say(Step::NotInstalled, L"Gets the rest of version " + version + L" from GitHub, then installs it.", Do::Install);
        if (!now.installedVersion.empty() && now.installedVersion != f.version) {
            return say(Step::NotInstalled, L"Version " + version + L" takes the place of " + install::WidenAscii(now.installedVersion) + L". Your settings stay.", Do::Install);
        }
        return say(Step::NotInstalled, L"Version " + version + L". No file of the game is changed.", Do::Install);
    }
    // Installed. A needed file that is broken first: with it, nothing else matters.
    const std::vector<preflight::Check> checks = preflight::WorstFirst(preflight::Checks(f));
    const preflight::Check* mod = preflight::Find(checks, Id::Mod);
    const std::vector<std::wstring> bad = f.files.Bad();
    if (mod && mod->action == preflight::Mend::Repair) {
        if (mod->level == Level::Stop || std::any_of(bad.begin(), bad.end(), Needed)) return say(Step::Wrong, mod->Text(), Do::Repair);
        s.repair = true;
    }
    if (const preflight::Check* sounds = preflight::Find(checks, Id::Sounds)) s.repair = s.repair || sounds->action == preflight::Mend::Repair;
    if (!checks.empty() && checks.front().level == Level::Stop) return say(Step::Wrong, checks.front().Text(), Do::Recheck);
    if (!now.newer.empty()) {
        s.update = true;
        s.repair = false;
        return say(Step::UpdateThere, L"Version " + install::WidenAscii(now.newer) + L" is out.", Do::Play);
    }
    if (s.repair) return say(Step::Ready, L"Ready, but a file of the mod is damaged.", Do::Play);
    // What a player should read before Play, the most important first.
    for (Id id : {Id::Version, Id::Download}) {
        const preflight::Check* c = preflight::Find(checks, id);
        if (c && c->level == Level::Warn) return say(Step::Ready, c->Text(), Do::Play);
    }
    if (const preflight::Check* c = preflight::Find(checks, Id::Headset); c && c->level == Level::Warn) {
        return say(Step::Ready, L"No headset answers yet. Connect it, then play.", Do::Play);
    }
    if (const preflight::Check* c = preflight::Find(checks, Id::Settings); c && c->level == Level::Warn) return say(Step::Ready, c->Text(), Do::Play);
    return say(Step::Ready, L"Ready.", Do::Play);
}

inline const wchar_t* Word(Do d) {
    switch (d) {
        case Do::Browse: return L"Browse";
        case Do::Install: return L"Install";
        case Do::Repair: return L"Repair";
        case Do::Recheck: return L"Recheck";
        default: return L"Play";
    }
}

}  // namespace rv::setup
