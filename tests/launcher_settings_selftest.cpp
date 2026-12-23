// The player's settings (src/launcher/Settings.h, docs/LAUNCHER-SETTINGS.md): every value of every one is chosen, goes through launcher.ini
// and the mod's reader, and must come out of the part's OWN parser as what the page shows: under what ships, under files written by hand,
// and under empty ones. Then launcher.ini itself: nothing of the others' is lost. Then the disk, in a made-up folder.
// Run:
//   build\bin\launcher_settings_selftest.exe
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "aim/AimDots.h"
#include "blade/BladeSource.h"
#include "blade/Sword.h"
#include "body/BodyLock.h"
#include "body/BoostSteer.h"
#include "body/WeaponWeight.h"
#include "camwrite/StereoConfig.h"
#include "carry/CarryConfig.h"
#include "carry/CarrySource.h"
#include "launcher/Settings.h"
#include "launcher/SettingsStart.h"
#include "reload/AmmoConfig.h"
#include "reload/ReloadConfig.h"
#include "reload/ReloadSoundLogic.h"
#include "spectator/SpectatorConfig.h"
#include "ui/UiPass.h"
#include "upscale/StereoUpscaleMath.h"

namespace {

using namespace rv;
using namespace rv::settings;

int g_failures = 0, g_checks = 0;
void Check(bool ok, const std::string& what) {
    ++g_checks;
    if (ok) return;
    std::printf("FAIL %s\n", what.c_str());
    ++g_failures;
}
std::string Narrow(std::wstring_view w) {
    std::string s;
    for (const wchar_t c : w) s += c < 128 ? static_cast<char>(c) : '?';
    return s;
}

int Whole(float v) { return static_cast<int>(std::lround(v)); }

// What the mod makes of the text of the setting's `place`th file: the value as the page counts it, and its complaints.
int AsTheModReads(Id id, int place, const std::string& text, std::string* errors) {
    errors->clear();
    auto lines = [&](const std::vector<std::string>& v) {
        for (const std::string& s : v) *errors += s + "; ";
    };
    switch (id) {
        case Id::Sharpness: {
            const upscale::EyeOutParse p = upscale::ParseEyeOut(text);
            lines(p.errors);
            return Whole(p.settings.sharpness * 100);
        }
        case Id::Edges: {
            const upscale::EyeOutParse p = upscale::ParseEyeOut(text);
            lines(p.errors);
            return p.settings.edges == upscale::Edges::Smaa;
        }
        case Id::Spectator: {
            const spectator::Parse p = spectator::ParseConfig(text);
            *errors = p.errors;
            return p.config.on;
        }
        case Id::World: {
            const camwrite::StereoParse p = camwrite::ParseStereoConfig(text);
            lines(p.errors);
            return Whole(100 / p.config.scale);
        }
        case Id::Interface: {
            const float scale = ui::ParseConfig(text, true).scale;  // 0: the default (xr/XrUi.cpp), 1
            return Whole((scale > 0 ? scale : 1) * 100);
        }
        case Id::Height: {
            const reload::hands::ConfigParse p = reload::hands::ParseConfig(text);
            *errors = p.errors;
            return Whole(p.config.height);
        }
        case Id::Follow:
        case Id::Angle: {
            const bodylock::ConfigParse p = bodylock::ParseConfig(text);
            *errors = p.errors;
            return id == Id::Follow ? p.config.on : Whole(p.config.threshold);
        }
        case Id::Steer: {
            const booststeer::ConfigParse p = booststeer::ParseConfig(text);
            *errors = p.errors;
            return p.config.on;
        }
        case Id::Reload: {
            const reload::hands::ConfigParse p = reload::hands::ParseConfig(text);
            *errors = p.errors;
            return !p.config.on;
        }
        case Id::Volume: {
            const reload::SoundWord w = reload::ParseSoundWord(text);
            *errors = w.error;
            return Whole(w.volume * 100);
        }
        case Id::Sword: {
            std::string all;
            return !blade::sword::Effective(true, text, false, "", &all);
        }
        case Id::Holsters: {
            const carry::ConfigParse p = carry::ParseConfig(text);
            *errors = p.errors;
            return p.config.on;
        }
        case Id::Line: {
            const aim::DotParse p = aim::ParseDots(text);
            *errors = p.errors;
            return p.config.on;
        }
        case Id::Weight: {
            const heft::ConfigParse p = heft::ParseConfig(text);
            *errors = p.errors;
            return static_cast<int>(p.config.level);
        }
        case Id::Vibration: {
            if (place == 0) return Whole(reload::hands::ParseConfig(text).config.haptics * 100);
            if (place == 1) return Whole(carry::ParseSound(text, errors).haptics * 100);
            std::string all;
            if (!blade::sword::Effective(true, text, false, "", &all)) all = text;  // no sword, nothing to feel: what it would be
            return Whole(blade::ParseSound(blade::sword::OwnText(all), errors).haptics * 100);
        }
        default: break;
    }
    return -1;
}

// Files somebody wrote by hand: each setting's word is in one of them, another way than ours.
Parts ByHand() {
    Parts p;
    auto put = [&](const wchar_t* file, const char* text) { p[file] = {{true, false}, text}; };
    put(L"rubiconvr_upscale.txt", "Spatial\r\nSHARPNESS 0.3  # softer\r\nedges SMAA 0.1\r\n");
    put(L"rubiconvr_native.txt", "eyes\nscale 2\nfit width");
    put(L"rubiconvr_vr_ui.txt", "on tilt 5 scale 0.8 distance 2");
    put(L"rubiconvr_reload.txt", "\xEF\xBB\xBFoff\r\nheight 190\r\nsound off\r\nhaptics 1.5\r\nhold 8 -3.5\r\n");
    put(L"rubiconvr_body_lock.txt", "off\nthreshold 25\n");
    put(L"rubiconvr_boost_steer.txt", "off");
    put(L"rubiconvr_aim_dots.txt", "line 14\n");
    put(L"rubiconvr_spectator.txt", "On\r\nleft eye\r\nmenus window # the whole of them\r\nhide off\r\n");
    put(L"rubiconvr_holsters.txt", "off\nhaptics 0.2");
    put(L"rubiconvr_weight.txt", "Heavy # as a bazooka\r\nsteady off\r\nlag 50\r\n");
    put(L"rubiconvr_sword.txt", "off # today\nhaptics 0\n");
    return p;
}
Parts Empties() {
    Parts p;
    for (const Setting& s : kSettings)
        for (const Place& at : s.at)
            if (at.file) p[at.file] = {{true, false}, ""};
    return p;
}

void EveryValue() {
    const struct {
        const char* name;
        Parts parts;
    } worlds[] = {{"no files", {}}, {"files by hand", ByHand()}, {"empty files", Empties()}};
    const std::string others = "; Rubicon Eyes launcher\r\nscale=120\r\nupdate_check=on\r\n";
    std::string errors;
    for (const auto& world : worlds) {
        for (size_t i = 0; i < std::size(kSettings); ++i) {
            const Setting& s = kSettings[i];
            const Id id = static_cast<Id>(i);
            const std::string name = Narrow(s.name) + ", " + world.name;
            const Shown before = Look(s, world.parts, others);
            for (int place = 0; place < 3 && s.at[place].file; ++place) {
                std::string text;
                TextOf(s.at[place], world.parts, "", &text);
                const int is = AsTheModReads(id, place, text, &errors);
                Check(ValueIn(s, s.at[place], text) == is, name + ": the page reads what the mod reads, before anything is chosen (" + std::to_string(is) + ")");
                if (place == 0) Check(before.value == is && before.byHand == !world.parts.empty() && !before.off, name + ": and shows it");
            }
            for (int v = s.least; v <= s.most; v += s.step) {
                const std::string ini = Choose(others, s, world.parts, v);
                Check(ini.compare(0, others.size(), others) == 0, name + ": the others' lines are as they were");
                Check(Look(s, world.parts, ini).value == v, name + ": " + std::to_string(v) + " is shown again");
                for (int place = 0; place < 3 && s.at[place].file; ++place) {
                    std::string text;
                    TextOf(s.at[place], world.parts, ini, &text);
                    const int is = AsTheModReads(id, place, text, &errors);
                    Check(is == v && errors.empty(), name + ": " + std::to_string(v) + " reaches the mod as " + std::to_string(is) + " " + errors);
                }
                // Back to what was: no line of ours stays behind.
                bool same = true;
                for (int place = 1; place < 3 && s.at[place].file; ++place) {
                    std::string text;
                    TextOf(s.at[place], world.parts, "", &text);
                    same &= ValueIn(s, s.at[place], text) == before.value;
                }
                if (same) Check(Choose(ini, s, world.parts, before.value) == others, name + ": chosen back: nothing of it stays");
            }
        }
    }
    // Every page's Default takes all of its own away, and nothing else.
    std::string ini = others;
    const Parts none;
    for (const Setting& s : kSettings) ini = Choose(ini, s, none, Look(s, none, "").value == s.least ? s.most : s.least);
    const std::string all = ini;
    for (const On page : {On::Headset, On::Comfort, On::Combat, On::Graphics}) ini = Defaults(ini, page);
    Check(all.size() > others.size() + 200 && ini == others, "Default on each page: launcher.ini is as before");
    for (const Setting& s : kSettings)
        if (s.page == On::Combat) Check(Look(s, none, Defaults(all, On::Combat)).value == Look(s, none, "").value, Narrow(s.name) + ": Default is as we ship it");
    Check(Look(Of(Id::Follow), none, Defaults(all, On::Combat)).value == 0, "... and another page's stays chosen");
}

void WhatShips() {
    const Parts none;
    const struct {
        Id id;
        int value;
    } ships[] = {{Id::Sharpness, 100}, {Id::Edges, 1}, {Id::Spectator, 0}, {Id::World, 100}, {Id::Interface, 100}, {Id::Height, 175}, {Id::Follow, 1}, {Id::Angle, 15}, {Id::Steer, 1},
                 {Id::Reload, 0},      {Id::Volume, 50}, {Id::Sword, 0},       {Id::Holsters, 1}, {Id::Line, 1},   {Id::Weight, 1},
                 {Id::Vibration, 100}};
    static_assert(std::size(ships) == static_cast<size_t>(Id::Count));
    for (const auto& s : ships) {
        const Shown now = Look(Of(s.id), none, "");
        Check(now.value == s.value && now.normal == s.value && !now.off && !now.byHand, Narrow(Of(s.id).name) + ": as we ship it");
    }
    for (const Setting& s : kSettings) {
        const Shown now = Look(s, none, "");
        Check(now.normal >= s.least && now.normal <= s.most && (now.normal - s.least) % s.step == 0, Narrow(s.name) + ": what ships is on its scale");
        const std::wstring_view name = s.name;
        Check(name.find(L' ') == std::wstring_view::npos, Narrow(s.name) + ": one word");
        for (const wchar_t* w : s.words)
            if (w) Check(std::wstring_view(w).find(L' ') == std::wstring_view::npos, Narrow(w) + ": one word");
        for (const Place& at : s.at)
            if (at.file) Check(switches::ShippedText(at.file) != nullptr, Narrow(at.file) + " ships: else a choice alone would do nothing");
    }
    // Auto: nothing of ours holds the game's reload.
    std::string text;
    TextOf(Of(Id::Reload).at[0], none, Choose("", Of(Id::Reload), none, 1), &text);
    Check(!weaponammo::ParseConfig(text).config.Holds() && !reload::hands::ParseConfig(text).config.on, "Auto: the game's own reload");
    // Renamed to .off by hand.
    Parts off;
    off[L"rubiconvr_reload.txt"] = {{false, true}, ""};
    off[L"rubiconvr_body_lock.txt"] = {{false, true}, ""};
    Check(Look(Of(Id::Reload), off, "reload.mode=on").off && Look(Of(Id::Reload), off, "reload.mode=on").value == 1, "reload.txt.off: Auto, and it cannot be chosen here");
    Check(Look(Of(Id::Follow), off, "").off && Look(Of(Id::Follow), off, "").value == 0, "body_lock.txt.off: off");
}

void TheIni() {
    const std::string bom = "\xEF\xBB\xBF";
    Check(Unset("a=1\r\nreload.mode=off\r\nb=2", "Reload.Mode") == "a=1\r\nb=2", "one line out, the others as they were");
    Check(Unset(bom + "x=1\nx = 2\ny=3\n", "x") == bom + "y=3\n", "twice: both go; a mark at the start stays");
    Check(Unset("#x=1\n; x=2\nxx=3\n", "x") == "#x=1\n; x=2\nxx=3\n" && Unset("", "x").empty(), "remarks and longer names are not it");
    const std::string mine = "[ours]\nscale=100\nnot a line\n\n# a remark\nquality=speed";
    const std::string with = Choose(mine, Of(Id::Reload), {}, 1);
    Check(with == mine + "\nreload.mode=off\n", "a file by hand without a last line end: ours goes on a line of its own");
    Check(ini::Get(with, "reload.mode") == std::string("off") && PresetFrom(with) == Preset::Speed, "... and both are read");
}

// The mod's own reader, off the disk: what the page wrote is what the parts get, while the game runs.
void Disk() {
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring root = std::wstring(temp) + L"rv settings \u00e9-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    const std::wstring game = root + L"\\Game\\", data = root + L"\\RubiconVR\\", ini = data + L"launcher.ini";
    if (!CreateDirectoryW(root.c_str(), nullptr) || !CreateDirectoryW(game.c_str(), nullptr) || !CreateDirectoryW(data.c_str(), nullptr)) {
        Check(false, "the made-up folder");
        return;
    }
    SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str());
    auto write = [](const std::wstring& path, const std::string& text) { std::ofstream(path, std::ios::binary | std::ios::trunc) << text; };
    Check(ReadParts(game).empty() && ReadParts(L"").empty() && ReadParts(root + L"\\none\\").empty(), "no files, no game: nothing by hand");
    write(game + L"rubiconvr_reload.txt", "on\nheight 180\n");
    write(game + L"rubiconvr_holsters.txt.off", "on\n");
    write(game + L"rubiconvr_flat.txt", "");
    const Parts parts = ReadParts(game);
    Check(parts.size() == 2 && parts.at(L"rubiconvr_reload.txt").text == "on\nheight 180\n" && parts.at(L"rubiconvr_holsters.txt").found.off, "the files the settings are about, and .off names");
    const Setting& reload = Of(Id::Reload);
    write(ini, Choose("scale=90\r\n", reload, parts, 1));
    std::string text;
    Check(switches::Read(game + L"rubiconvr_reload.txt", &text) && text == "on\nheight 180\noff\n" && reload::hands::ParseConfig(text).config.height == 180,
          "Auto chosen over a file by hand: the mod reads it, and the file's height");
    write(ini, Choose("scale=90\r\n", reload, parts, 0));
    Sleep(300);
    Check(switches::Read(game + L"rubiconvr_reload.txt", &text) && text == "on\nheight 180\n", "Hands again: the file as it is");
    // The same again with the very time of the write before, as two writes within one tick of the clock have it (GitHub's machine, 2026-12-22):
    // first longer, then as long as before.
    auto at = [&](const FILETIME& time) {
        HANDLE f = CreateFileW(ini.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        const bool ok = f != INVALID_HANDLE_VALUE && SetFileTime(f, nullptr, nullptr, &time);
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
        return ok;
    };
    FILETIME same{};
    GetSystemTimeAsFileTime(&same);
    const std::string off = Choose("scale=90\r\n", reload, parts, 1);
    bool set = at(same);
    Sleep(300);
    Check(set && switches::Read(game + L"rubiconvr_reload.txt", &text) && text == "on\nheight 180\n", "a time of its own: as it was");
    write(ini, off);
    set = at(same);
    Sleep(300);
    Check(set && switches::Read(game + L"rubiconvr_reload.txt", &text) && text == "on\nheight 180\noff\n", "another choice at the very same time: read");
    write(ini, "scale=90\r\n" + std::string(off.size() - 10, '#'));
    set = at(same);
    Sleep(300);
    Check(set && switches::Read(game + L"rubiconvr_reload.txt", &text) && text == "on\nheight 180\n", "... and as long as the one before: read too");
    write(ini, "scale=90\r\n");
    Check(SizeOf(ini) == 10 && SizeOf(root + L"\\none") == 0, "a file's size");
    for (const std::wstring& f : {game + L"rubiconvr_reload.txt", game + L"rubiconvr_holsters.txt.off", game + L"rubiconvr_flat.txt", ini}) DeleteFileW(f.c_str());
    Check(RemoveDirectoryW(game.c_str()) && RemoveDirectoryW(data.c_str()) && RemoveDirectoryW(root.c_str()), "nothing else was written");
}

}  // namespace

int main() {
    EveryValue();
    WhatShips();
    TheIni();
    Disk();
    std::printf("launcher_settings_selftest: %d checks, %d failure(s)\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
