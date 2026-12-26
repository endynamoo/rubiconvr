#pragma once

// What a new player gets, without a single file (docs/LAUNCHER-SETTINGS.md). Every part of the mod reads a switch file of its own beside
// the game's exe (rubiconvr_*.txt), and most parts are off without theirs: our tests write those files by hand. Here is the text a part
// gets when its file is not there. A file that is not in this list keeps its part off, as before.
//
// Two things make the text a part reads, the last word winning in all of their parsers:
//   1. the file beside the game, whoever wrote it, wholly; else what ships (kShipped). A file renamed to rubiconvr_x.txt.off, our way of
//      switching a part off for a test, stays off: nothing ships for it then, and no choice counts.
//   2. under it, what the player chose in the launcher. That lies in launcher.ini, beside `scale`, never in a switch file: the launcher
//      never writes one (AGENTS.md). `reload.mode=off` puts the line `off` under rubiconvr_reload.txt.
// And under those, while motion controls are off (`motion.mode=off`), what the parts are then (kWithoutMotion): the player's choices stay as they
// are in launcher.ini, and count again with motion controls.
//
// Pure (no Windows code): shipped_switches_selftest sends every text through the real parsers. Reading the disk: common/Switches.h.

#include <cstdint>
#include <string>
#include <string_view>

namespace rv::switches {

struct Shipped {
    const wchar_t* file;
    const char* text;  // "" is a file that is there and empty: some parts want only that
};

// What our tests ran with up to run79, without the words that only log or trace. Smoothing is on again and the hip spots are small, as the
// owner chose after run79 (smoothing off: "too jagged"; the small spots: grabbing and shoulder fire both good).
inline constexpr Shipped kShipped[] = {
    // Both eyes out of one frame. The `gamesetting` lines are the launcher's (launcher/SettingsStart.h). DISABLE, not OFF: the game knows
    // no OFF and went back to HIGH after every run up to 77; run78 kept DISABLE and LOW. Antialiasing: ours, `edges smaa` below, instead of
    // the game's, whose history the two eyes share.
    {L"rubiconvr_native.txt",
     "eyes\nfit width\nfovscale 1.16\nnopause\ngamesetting QualitySetting CUSTOM\ngamesetting MotionBlur DISABLE\n"
     "gamesetting DepthOfField DISABLE\ngamesetting ReflectionQuality LOW\ngamesetting SSAO LOW\ngamesetting WaterSurfaceQuality LOW\n"
     "gamesetting Antialiasing DISABLE\n"},
    {L"rubiconvr_cam_head.txt", "anchor ac\nsource body\neye_forward 1.0\neye_up 0.35\n"},
    {L"rubiconvr_vrik.txt",
     "arms on\nat pose\naim_offset -22 0 0\narm_length 1.1\narm_stretch 0.4\ntorso_limit 180\nmuzzle 3.6 0.37 0\n"},
    {L"rubiconvr_vr_ui.txt", "on\ntilt 0\n"},
    // The launcher's Upscaling puts `fsr` or `dlss` under it.
    {L"rubiconvr_upscale.txt", "spatial\nsharpness 1\nedges smaa\n"},
    {L"rubiconvr_pace.txt", "on\nbuffer\n"},
    {L"rubiconvr_body_lock.txt", "on\n"},
    {L"rubiconvr_boost_steer.txt", "on\n"},
    {L"rubiconvr_aim.txt", "aim slots\nassist 5 12\nshoulder reticle\n"},
    {L"rubiconvr_aim_dots.txt", "on\n"},
    {L"rubiconvr_reload.txt", "on\nsound on\ngrab zone\nzone_size 30\nzone_front 20\nzone_keep 3\nreach 35\neject flick\nquick_grip off\n"},
    {L"rubiconvr_holsters.txt", "on\n"},
    // `hits on` would leave an enemy its last point, as every run up to 79 did.
    {L"rubiconvr_sword.txt", "hits kill\nswing_from 55\nswing_sweep 6\nslowmo on\n"},
    {L"rubiconvr_sword_push.txt", "on\n"},
    {L"rubiconvr_sword_slash.txt", ""},
    {L"rubiconvr_sparks.txt", ""},  // seen in run97
    {L"rubiconvr_wreck.txt", "break\nrange 400\nstab tear\nslip 5.5\napart 1.2\nstand 0.45\nnudge 1.6\nburst 13\n"},  // run101: a cut, a burst and a stab
    {L"rubiconvr_boom.txt", ""},
    {L"rubiconvr_reload_sign.txt", ""},  // run101
    {L"rubiconvr_focus.txt", "sound on\n"},
    // Steady hands and the weapons' weight (docs/WEAPON-WEIGHT.md): the owner felt off, light and heavy in run89 and chose light.
    {L"rubiconvr_weight.txt", "light\n"},
    // The controllers' buttons where the game shows an Xbox pad's. Later than the rest: made after run83.
    {L"rubiconvr_icons.txt", "on\n"},
    // The window as the pilot sees it, for recordings and streams: off, the launcher's Spectator switches it on.
    {L"rubiconvr_spectator.txt", "off\n"},
    // Comfort (docs/COMFORT.md): nothing of it, the launcher's Comfort page asks for what a pilot wants.
    {L"rubiconvr_comfort.txt", "preset off\n"},
};

// Without motion controls (docs/HYBRID.md): the arms are the game's, every weapon shoots where the player looks, reloads, the sword and the button
// pictures are the game's own, and its camera goes up and down with the head all the time, so that its arms point there too.
inline constexpr Shipped kWithoutMotion[] = {
    {L"rubiconvr_vrik.txt", "arms off\n"},     {L"rubiconvr_aim.txt", "arms reticle\n"}, {L"rubiconvr_aim_dots.txt", "off\n"},
    {L"rubiconvr_reload.txt", "off\n"},        {L"rubiconvr_holsters.txt", "off\n"},     {L"rubiconvr_sword.txt", "off\n"},
    {L"rubiconvr_weight.txt", "off\n"},        {L"rubiconvr_icons.txt", "off\n"},        {L"rubiconvr_boost_steer.txt", "always on\n"},
};

// Null: nothing ships for it.
inline const char* ShippedText(std::wstring_view file) {
    for (const Shipped& s : kShipped)
        if (file == s.file) return s.text;
    return nullptr;
}

// "rubiconvr_reload.txt" is "reload" in launcher.ini. "" for any other name.
inline std::string ShortName(std::wstring_view file) {
    constexpr std::wstring_view kBefore = L"rubiconvr_", kAfter = L".txt";
    if (file.size() <= kBefore.size() + kAfter.size() || file.substr(0, kBefore.size()) != kBefore ||
        file.substr(file.size() - kAfter.size()) != kAfter)
        return {};
    std::string s;
    for (const wchar_t c : file.substr(kBefore.size(), file.size() - kBefore.size() - kAfter.size())) {
        if (c > 0x7E) return {};
        s += static_cast<char>(c);
    }
    return s;
}

namespace detail {
inline std::string_view Trim(std::string_view s) {
    const size_t from = s.find_first_not_of(" \t\r");
    return from == std::string_view::npos ? std::string_view{} : s.substr(from, s.find_last_not_of(" \t\r") - from + 1);
}
inline char Low(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
}  // namespace detail

// launcher.ini's values of the keys "reload.<anything>" (`name`: "reload"), in their order, each a line. "" when there are none.
inline std::string ValuesOf(std::string_view ini, const std::string& name) {
    const std::string before = name + ".";
    std::string out;
    if (before.size() < 2) return out;
    if (ini.substr(0, 3) == "\xEF\xBB\xBF") ini.remove_prefix(3);
    while (!ini.empty()) {
        const size_t end = ini.find('\n');
        const std::string_view line = detail::Trim(ini.substr(0, end));
        ini.remove_prefix(end == std::string_view::npos ? ini.size() : end + 1);
        const size_t eq = line.find('=');
        if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[' || eq == std::string_view::npos) continue;
        const std::string_view key = detail::Trim(line.substr(0, eq)), value = detail::Trim(line.substr(eq + 1));
        if (key.size() <= before.size() || value.empty()) continue;
        bool ours = true;
        for (size_t i = 0; i < before.size() && ours; ++i) ours = detail::Low(key[i]) == before[i];
        if (ours) out.append(value).append("\n");
    }
    return out;
}

// ... for one switch file.
inline std::string ChosenFor(std::string_view ini, std::wstring_view file) { return ValuesOf(ini, ShortName(file)); }

// What the player plays with: launcher.ini says so, and nothing else can (there is no switch file for it). `motion.mode=off` is without motion controls,
// and `motion.with` says with what instead: `gamepad` (also when it is not there), `sticks` or `keyboard`.
inline constexpr const char* kMotionKey = "motion.mode";
inline constexpr const char* kWithKey = "motion.with";
enum class With { Motion, Gamepad, Sticks, Keyboard };
inline constexpr const char* kWithWords[] = {"motion", "gamepad", "sticks", "keyboard"};
inline With PlaysWith(std::string_view ini) {
    const std::string said = ValuesOf(ini, "motion");
    bool off = false;
    With with = With::Gamepad;
    for (size_t at = 0; at < said.size();) {
        const size_t end = said.find('\n', at);
        std::string word = said.substr(at, end - at);
        for (char& c : word) c = detail::Low(c);
        if (word == "on" || word == "off") off = word == "off";
        for (const With w : {With::Gamepad, With::Sticks, With::Keyboard})
            if (word == kWithWords[static_cast<int>(w)]) with = w;
        at = end + 1;
    }
    return off ? with : With::Motion;
}
inline bool MotionOff(std::string_view ini) { return PlaysWith(ini) != With::Motion; }

// What that says for one switch file; "" when it leaves it alone, and with motion controls. With the mouse the game turns the AC by itself, so the
// view has to go along with every turn, not only with a stick's.
inline std::string_view WithoutMotion(std::string_view ini, std::wstring_view file) {
    if (file == L"rubiconvr_body_lock.txt") return PlaysWith(ini) == With::Keyboard ? "follow all\n" : "";
    for (const Shipped& s : kWithoutMotion)
        if (file == s.file) return MotionOff(ini) ? s.text : "";
    return "";
}

// All that goes under a switch file.
inline std::string ChoicesFor(std::string_view ini, std::wstring_view file) { return ChosenFor(ini, file).append(WithoutMotion(ini, file)); }

// What was found on the disk for one switch file.
struct Found {
    bool file = false;  // rubiconvr_x.txt is there
    bool off = false;   // it is not, but rubiconvr_x.txt.off is
};

// The text a part reads. False: its switch is not there, and it is off. `fileText`: what the file says, when it is there.
inline bool Compose(std::wstring_view name, const Found& found, std::string_view fileText, std::string_view ini, std::string* out) {
    out->clear();
    if (found.file) {
        // Without the mark some editors begin a file with: not every part's parser knows it, and its first word would be lost to those.
        out->assign(fileText.substr(0, 3) == "\xEF\xBB\xBF" ? fileText.substr(3) : fileText);
    } else {
        const char* const ships = found.off ? nullptr : ShippedText(name);
        if (!ships) return false;
        *out = ships;
    }
    const std::string choices = ChoicesFor(ini, name);
    if (choices.empty()) return true;
    if (!out->empty() && out->back() != '\n') *out += '\n';
    *out += choices;
    return true;
}

// Different for different choices, 0 for none: some parts look at the file's time only, and must see a new choice too.
inline uint32_t Stamp(std::string_view choices) {
    if (choices.empty()) return 0;
    uint32_t h = 2166136261u;
    for (const char c : choices) h = (h ^ static_cast<unsigned char>(c)) * 16777619u;
    return h ? h : 1;
}

}  // namespace rv::switches
