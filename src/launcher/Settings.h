#pragma once

// The player's settings (docs/LAUNCHER-SETTINGS.md): one list, and for each how it is read and written.
//
// The launcher writes launcher.ini only, never a rubiconvr_*.txt. A setting is a line there, `reload.mode=off`: the word the player chose
// for rubiconvr_reload.txt. The mod reads that word under the switch file somebody wrote by hand, or under what ships
// (common/ShippedSwitches.h); the last word on a thing counts, so the player's choice does. A choice that says what would be so anyway is
// not kept: when we ship something better one day, the player gets it.
//
// The readers here are small ones of our own; launcher_settings_selftest holds every value of every setting against the mod's own parsers.
// Pure: no Windows code. The disk is SettingsStart.h's, the pages are SettingsPages.cpp.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "comfort/ComfortConfig.h"
#include "common/ShippedSwitches.h"
#include "launcher/Ini.h"

namespace rv::settings {

enum class On { Graphics, Headset, Comfort, Combat, Controls };  // its page
enum class Kind { Switch, Choice, Number };              // 1 and 0; which of `words`; a whole number

// How the value stands in the file.
enum class As {
    OnOff,    // `on` or `off`, alone on its line. A choice's first word is `on`.
    Word,     // one of the setting's own words, small, alone on its line: `heavy`. `on` is the second.
    Pick,     // `buttons index`: the word, then one of the setting's own
    Whole,    // `height 175`
    Percent,  // `haptics 0.5` is 50
    Inverse,  // `scale 0.5` is 200: the eyes nearer together make the world larger
    Named,    // `edges smaa` or `edges off`: the word, then what On is called there
};

struct Place {
    const wchar_t* file = nullptr;
    const char* key = "";   // in launcher.ini after the file's short name and a dot
    const char* word = "";  // in the file
    const char* on = "";    // Named: the word after it for On
};

struct Setting {
    On page;
    Kind kind;
    const wchar_t* name;
    const wchar_t* line;               // one short sentence
    const wchar_t* words[5] = {};      // a choice's, two to five
    int least = 0, most = 1, step = 1;
    const wchar_t* unit = L"";
    As as = As::OnOff;
    bool test = false;                 // not proven in the headset yet
    Place at[3] = {};                  // one value, written to each
    int none = 1;                      // what a file means that does not say the word; -1: none of ours
    const char* in[5] = {};            // the words as the file has them, where they are not the page's in small letters
};

enum class Id {
    Upscaling, FsrMode, DlssMode, Sharpness, Edges, Spectator, World, Interface, Height, Vignette, Shape, Narrow, Blink, Frame, Crosses, Horizon, Turn, TurnSpeed, Steady, Rumble,
    Follow, Angle, Steer, Reload, Volume, Sword, Holsters, Line, Weight, Vibration,
    Controllers, Count
};

// The upscalers, as Upscaling counts them.
enum : int { kStandard, kFsr, kDlss };
// The mode an upscaler starts with: Quality, on every card. The game draws at one size whatever the mode; a mode says how far that picture is
// enlarged (docs/DLSS.md), and what a Quest 3 needs at 100 % is 1.5 times, Quality's.
inline constexpr int kFirstMode = 1;

inline constexpr Setting kSettings[] = {
    {On::Graphics, Kind::Choice, L"Upscaling", L"Who makes the game's picture as large as your headset wants it.", {L"Standard", L"FSR", L"DLSS"}, 0, 2, 1, L"", As::Word, false,
     {{L"rubiconvr_upscale.txt", "mode"}}, -1, {"spatial", "fsr", "dlss"}},
    {On::Graphics, Kind::Choice, L"Mode", L"", {L"Native", L"Quality", L"Balanced", L"Performance"}, 0, 3, 1, L"", As::Pick, true,
     {{L"rubiconvr_upscale.txt", "fsr_mode", "fsr_mode"}}, -1},
    {On::Graphics, Kind::Choice, L"Mode", L"", {L"DLAA", L"Quality", L"Balanced", L"Performance"}, 0, 3, 1, L"", As::Pick, true,
     {{L"rubiconvr_upscale.txt", "dlss_mode", "dlss_mode"}}, -1},
    {On::Graphics, Kind::Number, L"Sharpness", L"How crisp the edges are.", {}, 0, 100, 10, L" %", As::Percent, false,
     {{L"rubiconvr_upscale.txt", "sharpness", "sharpness"}}, 50},
    {On::Graphics, Kind::Switch, L"Edges", L"Smooths the small stairs along slanted edges.", {}, 0, 1, 1, L"", As::Named, false,
     {{L"rubiconvr_upscale.txt", "edges", "edges", "smaa"}}},
    {On::Graphics, Kind::Switch, L"Spectator", L"For recordings and streams: the game's window shows what you see in the headset, with the display.", {}, 0, 1, 1, L"", As::OnOff, true,
     {{L"rubiconvr_spectator.txt", "mode"}}, 0},
    {On::Headset, Kind::Number, L"World", L"How large the world around you looks. 100 is its true size.", {}, 50, 200, 10, L" %", As::Inverse, true,
     {{L"rubiconvr_native.txt", "scale", "scale"}}, 100},
    {On::Headset, Kind::Number, L"Interface", L"How large the game's display hangs in front of you.", {}, 50, 150, 10, L" %", As::Percent, true,
     {{L"rubiconvr_vr_ui.txt", "scale", "scale"}}, 100},
    {On::Headset, Kind::Number, L"Height", L"How tall you are, so that the magazines hang at your hips.", {}, 100, 230, 1, L" cm", As::Whole, false,
     {{L"rubiconvr_reload.txt", "height", "height"}}, 175},
    // Comfort (docs/COMFORT.md): the words of comfort/ComfortConfig.h. The page's three cards are sets of them (kComfortKey).
    {On::Comfort, Kind::Choice, L"Vignette", L"The edges darken while you move. It helps many pilots, not all.", {L"Off", L"Light", L"Medium", L"Strong"}, 0, 3, 1, L"", As::Pick, true,
     {{L"rubiconvr_comfort.txt", "vignette", "vignette"}}, 0},
    {On::Comfort, Kind::Choice, L"Shape", L"Where the edges close. Floor keeps the ground in sight.", {L"Round", L"Sides", L"Floor"}, 0, 2, 1, L"", As::Pick, true,
     {{L"rubiconvr_comfort.txt", "shape", "shape"}}, 0},
    {On::Comfort, Kind::Number, L"Narrow", L"Takes this much off the left and the right of your view, all the time.", {}, 0, 30, 5, L"\u00B0", As::Whole, true,
     {{L"rubiconvr_comfort.txt", "narrow", "narrow"}}, 0},
    {On::Comfort, Kind::Switch, L"Blink", L"A short dark moment when you turn in steps or boost to the side.", {}, 0, 1, 1, L"", As::Named, true,
     {{L"rubiconvr_comfort.txt", "blink", "blink", "on"}}, 0},
    {On::Comfort, Kind::Choice, L"Frame", L"Something near you that holds still. It helps some pilots, not all.", {L"None", L"Visor", L"Cockpit"}, 0, 2, 1, L"", As::Pick, true,
     {{L"rubiconvr_comfort.txt", "around", "around"}}, 0},
    {On::Comfort, Kind::Choice, L"Crosses", L"Small crosses that hang still in your room.", {L"Off", L"Moving", L"Always"}, 0, 2, 1, L"", As::Pick, true,
     {{L"rubiconvr_comfort.txt", "crosses", "crosses"}}, 0},
    {On::Comfort, Kind::Choice, L"Horizon", L"A thin level line all around you.", {L"Off", L"Moving", L"Always"}, 0, 2, 1, L"", As::Pick, true,
     {{L"rubiconvr_comfort.txt", "horizon", "horizon"}}, 0},
    {On::Comfort, Kind::Choice, L"Turn", L"The stick turns you smoothly, or in steps. Steps can help.", {L"Smooth", L"30\u00B0", L"45\u00B0", L"60\u00B0", L"90\u00B0"}, 0, 4, 1, L"", As::Pick, true,
     {{L"rubiconvr_comfort.txt", "snap", "snap"}}, 0, {"0", "30", "45", "60", "90"}},
    {On::Comfort, Kind::Number, L"Speed", L"How fast the stick turns you.", {}, 20, 200, 10, L" %", As::Percent, true,
     {{L"rubiconvr_comfort.txt", "turnspeed", "turnspeed"}}, 100},
    {On::Comfort, Kind::Switch, L"Steady", L"Takes shakes and hard landings out of your view.", {}, 0, 1, 1, L"", As::Named, true,
     {{L"rubiconvr_comfort.txt", "steady", "steady", "on"}}, 0},
    {On::Comfort, Kind::Number, L"Rumble", L"How strongly your hands feel the push of a boost.", {}, 0, 100, 10, L" %", As::Percent, true,
     {{L"rubiconvr_comfort.txt", "rumble", "rumble"}}, 0},
    {On::Comfort, Kind::Switch, L"Follow", L"Your AC turns with you when you look far enough to the side.", {}, 0, 1, 1, L"", As::OnOff, false,
     {{L"rubiconvr_body_lock.txt", "mode"}}, 0},
    {On::Comfort, Kind::Number, L"Angle", L"How far to the side you look before it does.", {}, 5, 60, 5, L"\u00B0", As::Whole, false,
     {{L"rubiconvr_body_lock.txt", "threshold", "threshold"}}, 15},
    {On::Comfort, Kind::Switch, L"Steer", L"In an assault boost you look up to climb and down to dive.", {}, 0, 1, 1, L"", As::OnOff, false,
     {{L"rubiconvr_boost_steer.txt", "mode"}}},
    {On::Combat, Kind::Choice, L"Reload", L"Hands: you put the magazine in yourself. Auto: the game reloads for you.", {L"Hands", L"Auto"}, 0, 1, 1, L"", As::OnOff,
     false, {{L"rubiconvr_reload.txt", "mode"}}, 0},
    {On::Combat, Kind::Number, L"Volume", L"How loud your hands' reload is.", {}, 0, 100, 10, L" %", As::Percent, false,
     {{L"rubiconvr_reload.txt", "sound", "sound"}}, 50},
    {On::Combat, Kind::Choice, L"Sword", L"Swing: the trigger brings it out, then you strike. Button: the trigger strikes.", {L"Swing", L"Button"}, 0, 1, 1, L"",
     As::OnOff, false, {{L"rubiconvr_sword.txt", "mode"}}, 0},
    {On::Combat, Kind::Switch, L"Holsters", L"Reach over your shoulder and squeeze the grip to stow a weapon or draw it.", {}, 0, 1, 1, L"", As::OnOff, false,
     {{L"rubiconvr_holsters.txt", "mode"}}},
    {On::Combat, Kind::Switch, L"Line", L"A short line shows where each gun points.", {}, 0, 1, 1, L"", As::OnOff, false,
     {{L"rubiconvr_aim_dots.txt", "mode"}}, 0},
    {On::Combat, Kind::Choice, L"Weight", L"Your guns turn a little after your hands, the heavier the later. Your hands get steadier too.", {L"Off", L"Light", L"Heavy"}, 0, 2, 1, L"",
     As::Word, false, {{L"rubiconvr_weight.txt", "mode"}}, 0},
    {On::Combat, Kind::Number, L"Vibration", L"How strongly reloads, holsters and the sword are felt.", {}, 0, 200, 10, L" %", As::Percent, false,
     {{L"rubiconvr_reload.txt", "haptics", "haptics"}, {L"rubiconvr_holsters.txt", "haptics", "haptics"}, {L"rubiconvr_sword.txt", "haptics", "haptics"}}, 100},
    // Only which pictures the game shows, and the words of the Controls page. The buttons themselves are OpenXR's (ui/IconFind.h `buttons`).
    {On::Controls, Kind::Choice, L"Controllers", L"Whose buttons are shown, in the game and here.", {L"Auto", L"Touch", L"Index", L"Frame"}, 0, 3, 1, L"", As::Pick, true,
     {{L"rubiconvr_icons.txt", "buttons", "buttons"}}, 0},
};
static_assert(std::size(kSettings) == static_cast<size_t>(Id::Count));

inline constexpr const Setting& Of(Id id) { return kSettings[static_cast<size_t>(id)]; }

// ---- One value and its word --------------------------------------------------------------------------------------------------------------

namespace detail {

// Each line's words, small letters, without its remark.
template <class F>
void Lines(std::string_view text, F&& f) {
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        line = line.substr(0, line.find('#'));
        std::vector<std::string> words(1);
        for (const char c : line) {
            if (c == ' ' || c == '\t' || c == '\r' || c == '=' || c == ',') {
                if (!words.back().empty()) words.emplace_back();
            } else {
                words.back() += switches::detail::Low(c);
            }
        }
        if (words.back().empty()) words.pop_back();
        if (!words.empty()) f(words);
    }
}

inline std::optional<float> NumberOf(const std::string& s) {
    char* end = nullptr;
    const float v = std::strtof(s.c_str(), &end);
    if (s.empty() || *end || !std::isfinite(v)) return std::nullopt;
    return v;
}

}  // namespace detail

// A setting's word as its file has it.
inline std::string SmallWord(const wchar_t* w) {
    std::string s;
    for (; w && *w; ++w) s += switches::detail::Low(static_cast<char>(*w));
    return s;
}

// The `i`th word of a choice as the file has it.
inline std::string FileWord(const Setting& s, int i) { return s.in[i] ? std::string(s.in[i]) : SmallWord(s.words[i]); }

// rubiconvr_comfort.txt has a word for many, `preset light`. Here as the single ones it stands for; the last word counts, as in the mod.
inline constexpr std::wstring_view kComfortFile = L"rubiconvr_comfort.txt";
inline bool IsComfort(const Place& at) { return at.file && at.file == kComfortFile; }
inline std::string SpellComfort(std::string_view text) {
    const comfort::Config c = comfort::ParseConfig(text).config;
    return comfort::Words(c.on ? c : comfort::Config{});
}

// What the file's text says, as the setting counts it: the last word on it. The text must be there (a part whose switch is not there is off).
inline int ValueIn(const Setting& s, const Place& at, std::string_view text) {
    int value = s.none;
    std::string spelled;
    if (IsComfort(at)) text = spelled = SpellComfort(text);
    if (s.as == As::OnOff) {
        detail::Lines(text, [&](const std::vector<std::string>& w) {
            if (w.size() != 1 || (w[0] != "on" && w[0] != "off")) return;
            const bool on = w[0] == "on";
            value = s.kind == Kind::Choice ? !on : on;
        });
        return value;
    }
    if (s.as == As::Word) {
        detail::Lines(text, [&](const std::vector<std::string>& w) {
            if (w.size() != 1) return;
            for (int i = 0; i < static_cast<int>(std::size(s.words)); ++i)
                if (s.words[i] && w[0] == FileWord(s, i)) value = i;
            if (s.none >= 0 && w[0] == "on") value = 1;
            if (s.none < 0 && w[0] == "off") value = s.none;
        });
        return value;
    }
    const std::string word = at.word;
    if (s.as == As::Pick) {
        detail::Lines(text, [&](const std::vector<std::string>& w) {
            for (int i = 0; w.size() == 2 && w[0] == word && i < static_cast<int>(std::size(s.words)); ++i)
                if (s.words[i] && w[1] == FileWord(s, i)) value = i;
        });
        return value;
    }
    if (s.as == As::Named) {
        detail::Lines(text, [&](const std::vector<std::string>& w) {
            if (w.size() > 1 && w[0] == word && (w[1] == at.on || w[1] == "off")) value = w[1] == at.on;
        });
        return value;
    }
    detail::Lines(text, [&](const std::vector<std::string>& w) {
        for (size_t i = 0; i + 1 < w.size(); ++i) {
            if (w[i] != word) continue;
            std::optional<float> v = detail::NumberOf(w[i + 1]);
            if (word == "sound" && !v) {  // reload/ReloadSoundLogic.h: `on` is sound::kPackVolume
                if (w[i + 1] == "on") v = 0.5f;
                else if (w[i + 1] == "off" || w[i + 1] == "game") v = 0.0f;
            }
            if (!v) continue;
            if (s.as == As::Inverse && *v <= 0) continue;
            const float shown = s.as == As::Percent ? *v * 100 : s.as == As::Inverse ? 100 / *v : *v;
            value = static_cast<int>(std::lround(shown));
        }
    });
    return value;
}

// The line for the file.
inline std::string LineFor(const Setting& s, const Place& at, int value) {
    if (s.as == As::OnOff) return (s.kind == Kind::Choice ? value == 0 : value != 0) ? "on" : "off";
    if (s.as == As::Named) return std::string(at.word) + " " + (value ? at.on : "off");
    if (s.as == As::Word) return FileWord(s, value);
    if (s.as == As::Pick) return std::string(at.word) + " " + FileWord(s, value);
    char text[48];
    if (s.as == As::Whole) std::snprintf(text, sizeof(text), "%s %d", at.word, value);
    else std::snprintf(text, sizeof(text), "%s %.4g", at.word, s.as == As::Percent ? value / 100.0 : 100.0 / value);
    return text;
}

inline std::string KeyOf(const Place& at) { return switches::ShortName(at.file) + "." + at.key; }

// ---- What is so now ----------------------------------------------------------------------------------------------------------------------

// The switch files beside the game, as they were found; one that is not in here is not there, and what ships counts.
struct Part {
    switches::Found found;
    std::string text;
};
using Parts = std::map<std::wstring, Part>;

struct Shown {
    int value = 0;
    int normal = 0;       // as we ship it
    bool off = false;     // its file was renamed to .off by hand: nothing chosen here comes through
    bool byHand = false;  // there is a file beside the game
    bool idle = false;    // its part rests while the player has motion controls off; `value` is what it is then
};

inline bool TextOf(const Place& at, const Parts& parts, std::string_view ini, std::string* text) {
    const auto it = parts.find(at.file);
    const Part none;
    const Part& p = it == parts.end() ? none : it->second;
    return switches::Compose(at.file, p.found, p.text, ini, text);
}

inline Shown Look(const Setting& s, const Parts& parts, std::string_view ini) {
    Shown r;
    const Place& at = s.at[0];
    r.normal = ValueIn(s, at, switches::ShippedText(at.file));
    std::string text;
    r.off = !TextOf(at, parts, ini, &text);
    // Its switch is not there: a feature that is off. A choice's second word is the game's own way.
    r.value = !r.off ? ValueIn(s, at, text) : s.none < 0 ? s.none : s.as == As::Word ? 0 : s.as == As::OnOff ? (s.kind == Kind::Choice ? 1 : 0) : r.normal;
    const auto it = parts.find(at.file);
    r.byHand = it != parts.end() && it->second.found.file;
    r.idle = switches::WithoutMotion(ini, at.file) == "off\n";
    return r;
}

// The Graphics page's three cards, launcher.ini's `quality`. Speed is what was tested; the others are guesses until they are measured
// (docs/GPU-COST.md): textures and shadows are not paid once for each eye, the last three are.
enum class Preset : int { None = -1, Speed, Balanced, Quality };
inline constexpr const char* kPresetKey = "quality";
inline constexpr const char* kPresetWord[] = {"speed", "balanced", "quality"};

inline Preset PresetFrom(std::string_view ini) {
    const std::string word = ini::Get(ini, kPresetKey).value_or("");
    for (size_t i = 0; i < std::size(kPresetWord); ++i)
        if (ini::KeyEquals(word, kPresetWord[i])) return static_cast<Preset>(i);
    return Preset::None;
}

// ---- launcher.ini ------------------------------------------------------------------------------------------------------------------------

using ini::Unset;

// launcher.ini once the player chose `value`.
inline std::string Choose(std::string ini, const Setting& s, const Parts& parts, int value) {
    for (const Place& at : s.at) {
        if (!at.file) continue;
        std::string without;
        // Without this choice. Of the others in the same file only a preset says anything about it.
        const bool there = TextOf(at, parts, IsComfort(at) ? Unset(ini, KeyOf(at)) : std::string(), &without);
        if (there && ValueIn(s, at, without) == value) ini = Unset(ini, KeyOf(at));
        else ini = ini::Set(ini, KeyOf(at), LineFor(s, at, value));
    }
    return ini;
}

// ... and once they picked an upscaler: with a mode of its own, so that the page and the mod mean the same one. The other's mode stays for another
// day if the player chose it, and goes if it is only the one it began with.
inline std::string Upscale(std::string ini, const Parts& parts, int to) {
    ini = Choose(std::move(ini), Of(Id::Upscaling), parts, to);
    for (const int which : {kFsr, kDlss}) {
        const Setting& mode = Of(which == kFsr ? Id::FsrMode : Id::DlssMode);
        if (which != to && Look(mode, parts, ini).value == kFirstMode) ini = Unset(ini, KeyOf(mode.at[0]));
        if (which == to && Look(mode, parts, ini).value < 0) ini = Choose(std::move(ini), mode, parts, kFirstMode);
    }
    return ini;
}

inline constexpr const char* kComfortKey = "comfort.preset";
inline constexpr const char* kComfortCard[] = {"off", "light", "strong"};

// ... and once they pressed Default on a page.
inline std::string Defaults(std::string ini, On page) {
    for (const Setting& s : kSettings) {
        if (s.page != page) continue;
        for (const Place& at : s.at)
            if (at.file) ini = Unset(ini, KeyOf(at));
    }
    return page == On::Comfort ? Unset(ini, kComfortKey) : ini;
}

// The Comfort page's three cards: 0 Off, 1 Light, 2 Strong (comfort::Preset); -1: a mix of the pilot's own. The page shows a card as lit when everything
// under it is as the card has it, whoever wrote it.
inline int ComfortCard(const Parts& parts, std::string_view ini) {
    std::string text;
    if (!TextOf(Of(Id::Vignette).at[0], parts, ini, &text)) return 0;
    const std::string now = SpellComfort(text);
    for (int i = 0; i < 3; ++i)
        if (now == comfort::Words(comfort::Preset(i))) return i;
    return -1;
}
// ... and one of them picked: one line, before any single choice that comes after it.
inline std::string PickComfort(std::string ini, const Parts& parts, int card) {
    for (const Setting& s : kSettings)
        if (IsComfort(s.at[0])) ini = Unset(ini, KeyOf(s.at[0]));
    ini = Unset(ini, kComfortKey);
    return ComfortCard(parts, ini) == card ? ini : ini::Set(ini, kComfortKey, std::string("preset ") + kComfortCard[card]);
}

}  // namespace rv::settings
