#pragma once

// What START sets in the game's own GraphicsConfig.xml (docs/LAUNCHER-SETTINGS.md), as pairs for gfx::SetValues (GraphicsConfig.h):
//     const auto values = rv::settings::StartValues(gameDir);
// The `gamesetting` lines of the mod's switches are the launcher's: a new player has no switch file, so what ships counts
// (common/ShippedSwitches.h). The game's file is not ours: the caller backs it up first.
//
// The pure part is tested by shipped_switches_selftest.

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "camwrite/StereoConfig.h"
#include "common/Switches.h"

namespace rv::settings {

using Values = std::vector<std::pair<std::wstring, std::wstring>>;

// Goes with what ships, never with a switch file written by hand. Type3 is the only frame rate type that was seen to run at 120.
inline constexpr std::pair<const wchar_t*, const wchar_t*> kAlways[] = {{L"VSync", L"OFF"}, {L"FpsType", L"Type3"}};

// `ships`: there is no rubiconvr_native.txt beside the game, and none that was renamed to .off, so `native` is what ships. Otherwise the
// two files' own lines and nothing else, in their order: our test runs write them.
inline Values ValuesFrom(std::string_view stereo, std::string_view native, bool ships) {
    Values out;
    if (ships)
        for (const auto& [name, value] : kAlways) out.emplace_back(name, value);
    const camwrite::StereoParse parse = camwrite::ParseStereoConfig(std::string(stereo) + "\n" + std::string(native));
    for (const auto& [name, value] : parse.config.gameSettings)  // letters and digits only: ParseStereoConfig sees to that
        out.emplace_back(std::wstring(name.begin(), name.end()), std::wstring(value.begin(), value.end()));
    return out;
}

inline Values StartValues(const std::wstring& gameDir) {
    std::string stereo, native;
    const std::wstring path = gameDir + camwrite::kNativeFile;
    switches::Read(gameDir + camwrite::kStereoFile, &stereo);
    const bool there = switches::Read(path, &native);
    return ValuesFrom(stereo, native, there && !switches::detail::Exists(path));
}

}  // namespace rv::settings
