#pragma once

// What START sets in the game's own GraphicsConfig.xml (docs/LAUNCHER-SETTINGS.md), as pairs for gfx::SetValues (GraphicsConfig.h):
//     const auto values = rv::settings::StartValues(gameDir);
// The `gamesetting` lines of the mod's switches are the launcher's: a new player has no switch file, so what ships counts
// (common/ShippedSwitches.h). The game's file is not ours: the caller backs it up first.
//
// ... and what the settings pages read off the disk (ReadParts).
//
// shipped_switches_selftest, launcher_settings_selftest.

#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "camwrite/StereoConfig.h"
#include "common/Switches.h"
#include "launcher/Settings.h"

namespace rv::settings {

using Values = std::vector<std::pair<std::wstring, std::wstring>>;

// The rest of the game's file as it lay under every test: the owner's game stood on LOW before we came, so our own lines never named
// these. A stranger's may stand on the most, or on finding its own values at each start. Never added to a switch file written by hand.
// Type3 is the only frame rate type that was seen to run at 120.
inline constexpr std::pair<const wchar_t*, const wchar_t*> kTestedGame[] = {
    {L"ScreenMode", L"WINDOW"},         {L"FpsType", L"Type3"},      {L"VSync", L"OFF"},           {L"Auto-detectBestRenderingSettings", L"OFF"},
    {L"TextureQuality", L"LOW"},        {L"ShadowQuality", L"LOW"},  {L"LightingQuality", L"LOW"}, {L"EffectsQuality", L"LOW"},
    {L"DecalQuality", L"HIGH"},         {L"ShadeQuality", L"LOW"},   {L"VolumetricEffectQuality", L"LOW"},
    {L"RaytracingQuality", L"DISABLE"}, {L"GIDataQuality", L"LOW"},
};

// What the cards of the Graphics page add (Settings.h Preset).
struct Higher {
    Preset from;
    const wchar_t* name;
    const wchar_t* value;
};
inline constexpr Higher kHigher[] = {{Preset::Balanced, L"TextureQuality", L"HIGH"},
                                     {Preset::Balanced, L"ShadowQuality", L"HIGH"},
                                     {Preset::Quality, L"SSAO", L"HIGH"},
                                     {Preset::Quality, L"ReflectionQuality", L"HIGH"},
                                     {Preset::Quality, L"WaterSurfaceQuality", L"HIGH"}};

namespace detail {
inline void AddLines(std::string_view text, Values* out) {
    const camwrite::StereoParse parse = camwrite::ParseStereoConfig(text);
    for (const auto& [name, value] : parse.config.gameSettings)  // letters and digits only: ParseStereoConfig sees to that
        out->emplace_back(std::wstring(name.begin(), name.end()), std::wstring(value.begin(), value.end()));
}
}  // namespace detail

// `ships`: there is no rubiconvr_native.txt beside the game, and none that was renamed to .off, so `native` is what ships. Otherwise the
// two files' own lines and nothing else, in their order: our test runs write them. A preset the player chose goes over either.
inline Values ValuesFrom(std::string_view stereo, std::string_view native, bool ships, Preset preset = Preset::None) {
    Values out;
    auto tested = [&] {
        for (const auto& [name, value] : kTestedGame) out.emplace_back(name, value);
    };
    if (ships) tested();
    detail::AddLines(std::string(stereo) + "\n" + std::string(native), &out);
    if (preset == Preset::None) return out;
    if (!ships) {
        tested();
        detail::AddLines(switches::ShippedText(camwrite::kNativeFile), &out);
    }
    for (const Higher& h : kHigher)
        if (preset >= h.from) out.emplace_back(h.name, h.value);
    return out;
}

inline Values StartValues(const std::wstring& gameDir) {
    std::string stereo, native, ini;
    const std::wstring path = gameDir + camwrite::kNativeFile;
    switches::Read(gameDir + camwrite::kStereoFile, &stereo);
    const bool byHand = switches::detail::Exists(path), there = switches::Read(path, &native);
    // With native.txt.off the mod is no VR mod: whatever was chosen, the game keeps its own.
    if (!byHand && !there) return ValuesFrom(stereo, "", false);
    // Not switches::detail::Ini(): that one may be 250 ms old, and the card may have been picked just now.
    if (switches::detail::ReadWhole(switches::detail::IniPath(), &ini) != switches::detail::Got::Text) ini.clear();
    return ValuesFrom(stereo, native, !byHand, PresetFrom(ini));
}

// The switch files beside the game that the settings are about. An empty `gameDir` (the game was not found): none.
inline Parts ReadParts(const std::wstring& gameDir) {
    Parts parts;
    if (gameDir.empty()) return parts;
    for (const Setting& s : kSettings) {
        for (const Place& at : s.at) {
            if (!at.file || parts.count(at.file)) continue;
            Part p;
            p.found.file = switches::detail::ReadWhole(gameDir + at.file, &p.text) == switches::detail::Got::Text;
            p.found.off = !p.found.file && switches::detail::Exists(gameDir + at.file + L".off");
            if (p.found.file || p.found.off) parts.emplace(at.file, std::move(p));
        }
    }
    return parts;
}

// A file's size in bytes; 0 when it is not there.
inline unsigned long long SizeOf(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d)) return 0;
    return static_cast<unsigned long long>(d.nFileSizeHigh) << 32 | d.nFileSizeLow;
}

}  // namespace rv::settings
