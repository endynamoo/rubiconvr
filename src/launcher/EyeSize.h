#pragma once

// How large the picture of each eye is: Resolution and Scale, the two settings of it, and the one place that writes them, so that they
// cannot say different things. Resolution is the size at 100 %: Auto is what the headset's software asks for, the others are the pixels a
// headset's screen has for one eye. Scale is a percentage of it. Their product, to multiples of 8, is what the player reads.
//
// In launcher.ini:
//   resolution=quest3               not there: Auto
//   scale=90                        the start and the mod take it too (GameResolution.h, xr/StereoMath.h)
//   upscale.out=out 1856x1984       only with a resolution other than Auto: the product, as a line for the mod (`out`, docs/UPSCALE.md).
//                                   With Auto the mod reckons it from what the headset asks for and `scale`.
// Neither touches the frame rate, and nothing here changes while you play.
// Pure: no Windows code (launcher_settings_selftest).

#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>

#include "launcher/GameResolution.h"
#include "launcher/Ini.h"

namespace rv::eyesize {

struct Preset {
    const char* word;      // in launcher.ini
    const wchar_t* name;
    int width, height;     // for one eye; 0: what the headset asks for
};
inline constexpr Preset kPresets[] = {
    {"auto", L"Auto", 0, 0},           {"quest3", L"Quest 3", 2064, 2208},  {"quest3s", L"Quest 3S", 1832, 1920}, {"quest2", L"Quest 2", 1832, 1920},
    {"index", L"Index", 1440, 1600},   {"frame", L"Frame", 2160, 2160},     {"pico4", L"Pico 4", 2160, 2160},
};
inline constexpr const char *kResolutionKey = "resolution", *kScaleKey = "scale", *kOutKey = "upscale.out";

struct Choice {
    int preset = 0;     // in kPresets; 0: Auto
    int percent = 100;
};

inline Choice From(std::string_view ini) {
    Choice c;
    const std::string word = ini::Get(ini, kResolutionKey).value_or("");
    for (int i = 0; i < static_cast<int>(std::size(kPresets)); ++i)
        if (ini::KeyEquals(word, kPresets[i].word)) c.preset = i;
    c.percent = res::ClampScale(ini::GetInt(ini, kScaleKey, res::kScaleDefault));
    return c;
}

// The size at 100 %. `asked`: what the headset's software asks for; not Valid() while it is not known.
inline res::Size Base(const Choice& c, res::Size asked) {
    const Preset& p = kPresets[std::clamp(c.preset, 0, static_cast<int>(std::size(kPresets)) - 1)];
    return p.width ? res::Size{p.width, p.height} : asked;
}
inline res::Size PerEye(const Choice& c, res::Size asked) {
    const res::Size base = Base(c, asked);
    return res::ChooseGameResolution(base.width, base.height, c.percent, res::RenderMode::PerEye);
}

// launcher.ini with this choice: all three lines at once.
inline std::string Write(std::string ini, const Choice& c) {
    ini = c.preset ? ini::Set(ini, kResolutionKey, kPresets[c.preset].word) : ini::Unset(ini, kResolutionKey);
    ini = res::ClampScale(c.percent) == res::kScaleDefault ? ini::Unset(ini, kScaleKey) : ini::Set(ini, kScaleKey, std::to_string(res::ClampScale(c.percent)));
    const res::Size out = PerEye(c, {});
    return c.preset ? ini::Set(ini, kOutKey, "out " + std::to_string(out.width) + "x" + std::to_string(out.height)) : ini::Unset(ini, kOutKey);
}

inline std::wstring Text(res::Size s) { return std::to_wstring(s.width) + L" x " + std::to_wstring(s.height); }

}  // namespace rv::eyesize
