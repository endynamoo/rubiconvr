#pragma once

// Is everything ready for a start in VR? Facts in, a list of checks out: each one ready, a warning or a stop, one short
// sentence for the player, what mends it, and a button for it where there is one. Shown on the System page and, the
// worst first, on Home. SystemInfoWin.cpp finds the facts; no Windows code here (tests/preflight_selftest.cpp).
//
// The idea (rules apart from the finding, stops and warnings, a button beside the problem) and the reading of a runtime's
// json follow Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author), src/launcher/Preflight.h at commit
// b6a942f47.

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "launcher/Addon.h"
#include "launcher/GraphicsConfig.h"
#include "launcher/Install.h"
#include "launcher/LaunchRules.h"
#include "launcher/SystemInfo.h"
#include "launcher/Vdf.h"

namespace rv::preflight {

enum class Level { Ready, Wait, Warn, Stop };  // from good to bad

// What the button beside a check does, and the word on it.
enum class Mend { None, Recheck, Repair, Update, Browse, Folder, Dlss };
inline const wchar_t* Word(Mend a) {
    switch (a) {
        case Mend::Recheck: return L"Recheck";
        case Mend::Repair: return L"Repair";
        case Mend::Update: return L"Update";
        case Mend::Browse: return L"Browse";
        case Mend::Folder: return L"Folder";
        case Mend::Dlss: return L"Fetch";
        default: return L"";
    }
}

enum class Id { Mod, Sounds, Dlss, Steam, Game, Version, Download, AntiCheat, Running, Settings, Access, OtherMods, OpenXr, Headset, Disk, Copy, Overlays };

struct Check {
    Id id;
    Level level;
    std::wstring name;
    std::wstring line;  // what is so
    std::wstring mend;  // what mends it; empty when ready
    Mend action = Mend::None;
    std::wstring Text() const { return mend.empty() ? line : line + L" " + mend; }
};

// --- The game's build -------------------------------------------------------------------------------

// The build the mod knows: the same numbers as src/bridge/Addresses.h (preflight_selftest compares them).
struct Build {
    uint32_t timestamp = 0, imageSize = 0, versionMS = 0, versionLS = 0;
};
inline constexpr Build kKnown = {0x6822405Fu, 0x6C2FC00u, 0x00010009u, 0x00000000u};

inline std::wstring VersionText(const Build& b) {
    return std::to_wstring(b.versionMS >> 16) + L"." + std::to_wstring(b.versionMS & 0xFFFF) + L"." +
           std::to_wstring(b.versionLS >> 16) + L"." + std::to_wstring(b.versionLS & 0xFFFF);
}

// The time and the image's size out of the first bytes of a program's file. False when it is no 64-bit program.
inline bool ReadBuild(std::string_view head, Build* b) {
    const auto u16 = [&](size_t at) {
        return static_cast<uint32_t>(static_cast<uint8_t>(head[at])) | static_cast<uint32_t>(static_cast<uint8_t>(head[at + 1])) << 8;
    };
    const auto u32 = [&](size_t at) { return u16(at) | u16(at + 2) << 16; };
    if (head.size() < 0x40 || u16(0) != 0x5A4D) return false;
    const size_t nt = u32(0x3C);
    if (nt > head.size() || head.size() - nt < 0x60 || u32(nt) != 0x4550 || u16(nt + 24) != 0x20B) return false;
    b->timestamp = u32(nt + 8);
    b->imageSize = u32(nt + 24 + 56);
    return true;
}

// Steam's appmanifest: is Steam at work on the game's files (StateFlags; the bits as in SteamKit's EAppState)?
enum class SteamState { Settled, Wants, Busy };
inline SteamState StateFromManifest(std::string_view acf) {
    const auto root = vdf::Parse(acf);
    const vdf::Node* state = root ? root->Child("AppState") : nullptr;
    const vdf::Node* flags = state ? state->Child("StateFlags") : nullptr;
    if (!flags || flags->object || flags->value.empty() || flags->value.size() > 9) return SteamState::Settled;
    unsigned n = 0;
    for (char c : flags->value) {
        if (c < '0' || c > '9') return SteamState::Settled;
        n = n * 10 + static_cast<unsigned>(c - '0');
    }
    constexpr unsigned running = 0x100, uninstalling = 0x800, reconfiguring = 0x10000, validating = 0x20000, adding = 0x40000,
                       preallocating = 0x80000, downloading = 0x100000, staging = 0x200000, committing = 0x400000;
    if (n & (running | uninstalling | reconfiguring | validating | adding | preallocating | downloading | staging | committing)) return SteamState::Busy;
    constexpr unsigned wanted = 0x2, installed = 0x4, missing = 0x20, corrupt = 0x80, paused = 0x200, started = 0x400;
    return !(n & installed) || (n & (wanted | missing | corrupt | paused | started)) ? SteamState::Wants : SteamState::Settled;
}

// --- The headset's software --------------------------------------------------------------------------

struct Runtime {
    std::wstring json;       // the runtime Windows has set (or XR_RUNTIME_JSON); empty: none
    bool jsonThere = false;
    bool libraryThere = false;
    std::wstring name;       // "Virtual Desktop"
    bool Whole() const { return !json.empty() && jsonThere && libraryThere; }
};

// "library_path" out of a runtime's json, with \\ and \/ read.
inline std::wstring LibraryPath(const std::wstring& json) {
    size_t at = json.find(L"\"library_path\"");
    if (at == std::wstring::npos) return {};
    at = json.find(L':', at + 14);
    if (at == std::wstring::npos) return {};
    at = json.find(L'"', at);
    if (at == std::wstring::npos) return {};
    std::wstring value;
    for (++at; at < json.size() && json[at] != L'"'; ++at) {
        if (json[at] == L'\\' && at + 1 < json.size()) ++at;
        value += json[at];
    }
    return at < json.size() ? value : std::wstring{};
}

// Its whole path: as written, or beside the json. Empty for a bare name with no folder: Windows searches for that one.
inline std::wstring LibraryFile(const std::wstring& json, const std::wstring& library) {
    if (library.find_first_of(L"\\/") == std::wstring::npos) return {};
    if ((library.size() > 2 && library[1] == L':') || library[0] == L'\\' || library[0] == L'/') return library;
    const size_t slash = json.find_last_of(L"\\/");
    return (slash == std::wstring::npos ? std::wstring{} : json.substr(0, slash + 1)) + library;
}

// The program as a player knows it, from where the runtime lies.
inline std::wstring RuntimeName(const std::wstring& json) {
    const std::wstring p = install::Lower(json);
    const auto has = [&](const wchar_t* word) { return p.find(word) != std::wstring::npos; };
    if (p.empty()) return {};
    if (has(L"virtualdesktop") || has(L"virtual desktop")) return L"Virtual Desktop";
    if (has(L"steamvr") || has(L"steamxr")) return L"SteamVR";
    if (has(L"oculus") || has(L"meta quest") || has(L"meta horizon")) return L"Meta Quest Link";
    if (has(L"mixedreality")) return L"Windows Mixed Reality";
    if (has(L"pimax")) return L"Pimax";
    if (has(L"varjo")) return L"Varjo";
    if (has(L"pico")) return L"PICO Connect";
    if (has(L"vive")) return L"VIVE";
    return install::NameOf(json);
}

enum class Answer { Waiting, Silent, NoRuntime, NoHeadset, Found };

// --- The game's settings -------------------------------------------------------------------------------

// GraphicsConfig.xml, which the game writes itself. Every start in VR sets what VR needs in it (V-Sync and the frame rate
// limit too) and gives it back afterwards, so all that matters here is that it is there and reads.
enum class GameSettings { None, Unreadable, Fine };
inline GameSettings ReadGameSettings(std::string_view bytes) {
    if (bytes.empty()) return GameSettings::None;
    const gfx::XmlText x = gfx::Decode(bytes);
    const bool reads = !x.oddByte && x.text.find(L"<config>") != std::wstring::npos && gfx::ElementValue(x.text, L"ScreenMode") &&
                       gfx::ElementValue(x.text, L"Resolution-WindowScreenWidth");
    return reads ? GameSettings::Fine : GameSettings::Unreadable;
}

// --- Another mod's loader beside the game ------------------------------------------------------------------

inline bool LoaderName(const std::wstring& file) {
    const std::wstring n = install::Lower(file);
    for (const wchar_t* l : {L"dinput8.dll", L"dxgi.dll", L"d3d12.dll", L"d3d11.dll", L"winmm.dll", L"version.dll", L"winhttp.dll", L"xinput1_3.dll",
                             L"xinput1_4.dll", L"xinput9_1_0.dll", L"lazyloader.dll"}) {
        if (n == l) return true;
    }
    return false;
}

// --- The facts and the checks ---------------------------------------------------------------------------------

struct Facts {
    // Our files.
    std::string version;        // this launcher's
    install::Report files;      // in this launcher's folder
    bool installed = true;      // this launcher is the installed one (or a development build): false before Install
    addon::Seen dlss;           // the add-on that DLSS needs, if the player has fetched it
    // The game.
    bool steamFound = false, gameFound = false;
    std::optional<Build> build;
    SteamState steam = SteamState::Settled;
    launch::ProcessCheck programs;
    std::vector<std::wstring> otherMods;
    bool gameWritable = true;   // the mod may put its logs beside the game
    GameSettings settings = GameSettings::Fine;
    // The headset.
    Runtime runtime;
    Answer answer = Answer::Waiting;
    std::wstring headset;       // "Meta Quest 3"
    int eyeWidth = 0, eyeHeight = 0;
    // The PC.
    bool anotherCopy = false;
    std::wstring drive;         // "C:": where the backups go
    uint64_t freeBytes = ~0ull, neededBytes = 0;
    std::vector<std::wstring> overlays;
};

inline std::wstring Megabytes(uint64_t bytes) { return std::to_wstring((bytes + (1u << 20) - 1) >> 20) + L" MB"; }

inline std::wstring Join(const std::vector<std::wstring>& names, size_t most) {
    std::wstring out;
    for (size_t i = 0; i < names.size() && i < most; ++i) out += (i ? L", " : L"") + names[i];
    if (names.size() > most) out += L" and " + std::to_wstring(names.size() - most) + L" more";
    return out;
}

inline std::vector<Check> Checks(const Facts& f) {
    std::vector<Check> out;
    const auto add = [&](Id id, Level level, const wchar_t* name, std::wstring line, std::wstring mend = {}, Mend action = Mend::None) {
        out.push_back({id, level, name, std::move(line), std::move(mend), action});
    };

    // Our files. The sounds have a line of their own.
    std::vector<std::wstring> bad = f.files.Bad();
    std::erase_if(bad, [](const std::wstring& p) { return install::Lower(p) == install::kSoundsFile; });
    const std::wstring version = L"Version " + install::WidenAscii(f.version);
    if (!f.installed) {
        add(Id::Mod, Level::Wait, L"Mod", version + L", not installed yet.");
    } else if (!f.files.modThere) {
        add(Id::Mod, Level::Stop, L"Mod", L"rubiconvr.asi is missing; a virus scanner may have taken it.", L"Repair brings it back.", Mend::Repair);
    } else if (!f.files.listError.empty()) {
        add(Id::Mod, Level::Warn, L"Mod", version + L". Its list of files does not read.", L"Repair puts back what was released.", Mend::Repair);
    } else if (!f.files.list) {
        add(Id::Mod, Level::Ready, L"Mod", version + L", a development build.");
    } else if (!bad.empty()) {
        add(Id::Mod, Level::Warn, L"Mod", version + L". Missing or changed: " + Join(bad, 2) + L".", L"Repair puts back what was released.", Mend::Repair);
    } else {
        add(Id::Mod, Level::Ready, L"Mod", version + L", every file whole.");
    }
    if (f.installed) {
        const bool listed = f.files.soundsListed;
        if (f.files.sounds == install::State::Whole) {
            add(Id::Sounds, Level::Ready, L"Sounds", L"The recorded sounds are there.");
        } else if (f.files.sounds == install::State::Changed) {
            add(Id::Sounds, Level::Warn, L"Sounds", L"The recorded sounds are not this version's.",
                listed ? L"Repair brings the right ones." : L"Parts of the reload may be silent.", listed ? Mend::Repair : Mend::None);
        } else {
            add(Id::Sounds, Level::Warn, L"Sounds", L"No recorded sounds: parts of the reload are silent.",
                listed ? L"Repair brings them back." : L"This download came without them.", listed ? Mend::Repair : Mend::None);
        }
        switch (f.dlss.state) {  // it is not there for most, and that is no fault
            case addon::State::Absent: break;
            case addon::State::Whole:
                add(Id::Dlss, Level::Ready, L"DLSS", f.dlss.byHand ? std::wstring(L"Its files are there, put in by hand.") : L"Version " + install::WidenAscii(f.dlss.version) + L", every file whole.");
                break;
            case addon::State::Damaged:
                add(Id::Dlss, Level::Warn, L"DLSS", L"Missing or changed: " + Join(f.dlss.bad, 2) + L".", L"Fetch gets it from GitHub again.", Mend::Dlss);
                break;
            case addon::State::Other:
                add(Id::Dlss, Level::Warn, L"DLSS", L"Its files are for version " + install::WidenAscii(f.dlss.version) + L".", L"Fetch gets the ones for this version.", Mend::Dlss);
                break;
        }
    }

    // Steam and the game.
    if (!f.steamFound && !f.gameFound) {
        add(Id::Steam, Level::Stop, L"Steam", L"Steam was not found on this PC.", L"Install it and the game, then look again.", Mend::Recheck);
    } else if (!f.programs.steamRunning) {
        add(Id::Steam, Level::Stop, L"Steam", L"Steam is not running.", L"Start it and sign in; the game needs it, even offline.", Mend::Recheck);
    } else {
        add(Id::Steam, Level::Ready, L"Steam", L"Running.");
    }
    if (!f.gameFound) {
        add(Id::Game, Level::Stop, L"Game", L"Armored Core VI was not found in your Steam libraries.", L"Choose the folder it is in, or install it with Steam.",
            Mend::Browse);
    } else {
        add(Id::Game, Level::Ready, L"Game", L"Found.");
        if (!f.build) {
            add(Id::Version, Level::Warn, L"Version", L"The game's version does not read.", L"Let Steam verify the game's files.");
        } else {
            const Build& b = *f.build;
            const bool same = b.versionMS == kKnown.versionMS && b.versionLS == kKnown.versionLS;
            const bool older = b.versionMS != kKnown.versionMS ? b.versionMS < kKnown.versionMS : b.versionLS < kKnown.versionLS;
            const std::wstring now = VersionText(b), known = VersionText(kKnown);
            if (same && b.timestamp == kKnown.timestamp && b.imageSize == kKnown.imageSize) {
                add(Id::Version, Level::Ready, L"Version", now + L", the one Rubicon Eyes knows.");
            } else if (same) {
                add(Id::Version, Level::Warn, L"Version", now + L", but its program is not the one Rubicon Eyes knows. Much of VR stays off.",
                    L"Let Steam verify the game's files.");
            } else if (older) {
                add(Id::Version, Level::Warn, L"Version", L"The game is " + now + L"; Rubicon Eyes knows " + known + L". Much of VR stays off.",
                    L"Update the game in Steam.");
            } else {
                add(Id::Version, Level::Warn, L"Version", L"The game is " + now + L", newer than the " + known + L" Rubicon Eyes knows. Much of VR stays off.",
                    L"Look for a newer Rubicon Eyes.", Mend::Update);
            }
        }
        if (f.steam == SteamState::Busy) {
            add(Id::Download, Level::Stop, L"Download", L"Steam is at work on the game's files.", L"Let it finish, then look again.", Mend::Recheck);
        } else if (f.steam == SteamState::Wants) {
            add(Id::Download, Level::Warn, L"Download", L"Steam wants to update or repair the game.", L"Let it do that first.", Mend::Recheck);
        }
    }
    if (!f.programs.eac.empty()) {
        add(Id::AntiCheat, Level::Stop, L"Anti-cheat", L"Easy Anti-Cheat is running, and VR plays offline without it.",
            L"Close the game and wait until it is gone.", Mend::Recheck);
    } else {
        add(Id::AntiCheat, Level::Ready, L"Anti-cheat", L"Not running. VR plays offline, without it, and never touches it.");
    }
    if (f.programs.gameRunning) add(Id::Running, Level::Stop, L"Running", L"The game is already running.", L"Close it first.", Mend::Recheck);
    if (f.gameFound) {
        if (f.settings == GameSettings::None) {
            add(Id::Settings, Level::Ready, L"Settings", L"The first time, the game picks its own resolution; from the next start on, it is set for your headset.");
        } else if (f.settings == GameSettings::Unreadable) {
            add(Id::Settings, Level::Warn, L"Settings", L"The game's graphics settings do not read.", L"Change one in the game's options, then close the game.");
        } else {
            add(Id::Settings, Level::Ready, L"Settings", L"The game's own come back after you play.");
        }
        if (!f.gameWritable) {
            add(Id::Access, Level::Warn, L"Access", L"You may not write in the game's folder, so the mod keeps no log there and forgets what it learned.",
                L"Allow writing there, or move the game to another Steam library.", Mend::Folder);
        }
        if (!f.otherMods.empty()) {
            add(Id::OtherMods, Level::Warn, L"Mods", L"Another mod's " + Join(f.otherMods, 2) + L" is in the game's folder.",
                L"If the game does not start, move it out.", Mend::Folder);
        }
    }

    // The headset.
    const std::wstring& who = f.runtime.name;
    if (f.runtime.json.empty()) {
        add(Id::OpenXr, Level::Stop, L"OpenXR", L"No headset program is set in Windows.", L"Open your headset's PC program and make it the OpenXR runtime.",
            Mend::Recheck);
    } else if (!f.runtime.Whole()) {
        add(Id::OpenXr, Level::Stop, L"OpenXR", who + L" is set, but its files are gone.", L"Install it again, or make another program the OpenXR runtime.",
            Mend::Recheck);
    } else {
        add(Id::OpenXr, Level::Ready, L"OpenXR", who + L".");
        switch (f.answer) {
            case Answer::Waiting: add(Id::Headset, Level::Wait, L"Headset", L"Asking " + who + L"..."); break;
            case Answer::Silent: add(Id::Headset, Level::Warn, L"Headset", who + L" does not answer.", L"Start it, then look again.", Mend::Recheck); break;
            case Answer::NoRuntime:
                add(Id::Headset, Level::Warn, L"Headset", who + L" could not be started.", L"Open it yourself, then look again.", Mend::Recheck);
                break;
            case Answer::NoHeadset:
                add(Id::Headset, Level::Warn, L"Headset", L"Not connected.", L"Connect it through " + who + L", then look again.", Mend::Recheck);
                break;
            case Answer::Found:
                add(Id::Headset, Level::Ready, L"Headset", (f.headset.empty() ? std::wstring(L"Connected") : f.headset) + L", " + std::to_wstring(f.eyeWidth) +
                                                               L" x " + std::to_wstring(f.eyeHeight) + L" for each eye.");
                break;
        }
    }

    // The PC.
    if (f.freeBytes < f.neededBytes) {
        add(Id::Disk, Level::Stop, L"Disk", L"Only " + Megabytes(f.freeBytes) + L" free on " + f.drive + L".",
            L"Your saves are backed up before each start: make room for " + Megabytes(f.neededBytes) + L".", Mend::Recheck);
    } else if (f.freeBytes < (1ull << 30)) {
        add(Id::Disk, Level::Warn, L"Disk", L"Only " + Megabytes(f.freeBytes) + L" free on " + f.drive + L".", L"Make some room soon.", Mend::Recheck);
    } else {
        add(Id::Disk, Level::Ready, L"Disk", L"Room enough.");
    }
    if (f.anotherCopy) add(Id::Copy, Level::Warn, L"Launcher", L"Another Rubicon Eyes window is open.", L"Close one of them.", Mend::Recheck);
    if (!f.overlays.empty()) {
        const bool one = f.overlays.size() == 1;
        add(Id::Overlays, Level::Warn, L"Overlays", Join(f.overlays, 2) + (one ? L" draws" : L" draw") + L" over games.",
            std::wstring(L"If the game closes at the start, close ") + (one ? L"it." : L"them."));
    }
    return out;
}

// The same, worst first (otherwise in the list's order).
inline std::vector<Check> WorstFirst(std::vector<Check> checks) {
    std::stable_sort(checks.begin(), checks.end(), [](const Check& a, const Check& b) { return a.level > b.level; });
    return checks;
}

inline Level Worst(const std::vector<Check>& checks) {
    Level worst = Level::Ready;
    for (const Check& c : checks) worst = std::max(worst, c.level);
    return worst;
}

inline const Check* Find(const std::vector<Check>& checks, Id id) {
    for (const Check& c : checks) {
        if (c.id == id) return &c;
    }
    return nullptr;
}

}  // namespace rv::preflight
