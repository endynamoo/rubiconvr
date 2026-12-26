// A new player has no switch file beside the game (docs/LAUNCHER-SETTINGS.md): is the mod then what the owner tested? The files of
// run78 stand here as they lay beside the game. Without the words that only log or trace, each must be the text that ships
// (src/common/ShippedSwitches.h), word for word, and the parts' own parsers must take that text without a complaint and
// come to the same settings. Then the rules of who wins (a file, a .off name, the launcher's choices), without a disk and in a made-up
// folder with common/Switches.h.
// Run:
//   build\bin\shipped_switches_selftest.exe
//   build\bin\shipped_switches_selftest.exe --against <folder>     says how a folder's switch files differ from what ships (reads only)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string>
#include <vector>

#include "aim/AimConfig.h"
#include "aim/AimDots.h"
#include "blade/HitsConfig.h"
#include "blade/Sword.h"
#include "body/BodyLock.h"
#include "body/BoostSteer.h"
#include "body/VrikPlan.h"
#include "camwrite/CamConfig.h"
#include "camwrite/StereoConfig.h"
#include "carry/CarryConfig.h"
#include "comfort/ComfortConfig.h"
#include "common/Switches.h"
#include "launcher/GraphicsConfig.h"
#include "launcher/SettingsStart.h"
#include "pace/PaceMath.h"
#include "push/PushConfig.h"
#include "reload/AmmoConfig.h"
#include "reload/PartHold.h"
#include "reload/PartTrack.h"
#include "reload/ReloadConfig.h"
#include "reload/ReloadSoundLogic.h"
#include "reload/SoundWatch.h"
#include "reload/WellMath.h"
#include "slash/SlashConfig.h"
#include "sparks/SparkConfig.h"
#include "boom/BoomConfig.h"
#include "platform/FocusRules.h"
#include "reload/SignConfig.h"
#include "wreck/EnemyDraws.h"
#include "wreck/PieceConfig.h"
#include "spectator/SpectatorConfig.h"
#include "ui/IconFind.h"
#include "ui/IconTable.h"
#include "ui/UiPass.h"
#include "upscale/StereoUpscaleMath.h"
#include "xr/HandTrack.h"

namespace {

using namespace rv;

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

// ---- The tested set ------------------------------------------------------------------------------------------------------------------

struct Tested {
    const wchar_t* file;
    const char* text;
};
// Beside the game in run78, 2026-12-22.
constexpr Tested kTested[] = {
    {L"rubiconvr_native.txt",
     "eyes\r\nfit width\r\nfovscale 1.16\r\nnopause\r\ngamesetting QualitySetting CUSTOM\r\ngamesetting MotionBlur DISABLE\r\n"
     "gamesetting DepthOfField DISABLE\r\ngamesetting ReflectionQuality LOW\r\ngamesetting SSAO LOW\r\ngamesetting WaterSurfaceQuality LOW\r\n"
     "gamesetting Antialiasing DISABLE\r\n"},
    {L"rubiconvr_cam_head.txt", "anchor ac\nsource body\neye_forward 1.0\neye_up 0.35\n"},
    {L"rubiconvr_vrik.txt",
     "arms on\nat pose\nprobe\naim_offset -22 0 0\narm_length 1.1\narm_stretch 0.4\ntorso_limit 180\nmuzzle 3.6 0.37 0\n"},
    {L"rubiconvr_vr_ui.txt", "on\ntilt 0\n"},
    {L"rubiconvr_upscale.txt", "spatial\nsharpness 1\nedges smaa\n"},
    {L"rubiconvr_pace.txt", "on\nlog\nbuffer\nlong\n"},
    {L"rubiconvr_body_lock.txt", "on\n"},
    {L"rubiconvr_boost_steer.txt", "probe\n"},
    {L"rubiconvr_aim.txt", "aim slots\nassist 5 12\nshoulder reticle\n"},
    {L"rubiconvr_aim_dots.txt", "on\n"},
    {L"rubiconvr_reload.txt",
     "on\nsound on\nsounds watch\ngrab zone\nzone_size 30\nzone_front 20\nzone_keep 3\nreach 35\neject flick\nquick_grip off\nparts trace\n"},  // quick_grip: the owner's wish after run92
    {L"rubiconvr_holsters.txt", "on\n"},
    {L"rubiconvr_sword.txt", "hits kill\nenemies\nswing_from 55\nswing_sweep 6\nslowmo on\n"},
    {L"rubiconvr_sword_push.txt", "on\nlog\nprobe\n"},
    {L"rubiconvr_sword_slash.txt", ""},
    {L"rubiconvr_sparks.txt", ""},
    {L"rubiconvr_wreck.txt", "break\nrange 400\nstab tear\nslip 5.5\napart 1.2\nstand 0.45\nnudge 1.6\nburst 13\n"},
    {L"rubiconvr_boom.txt", ""},
    {L"rubiconvr_reload_sign.txt", ""},
    {L"rubiconvr_focus.txt", "sound on\n"},
    {L"rubiconvr_weight.txt", "light\n"},  // not in run78: the owner's choice after run89
    {L"rubiconvr_icons.txt", "on\n"},  // not run78's: from the evening of that day
    {L"rubiconvr_spectator.txt", "off\n"},  // newer than run78, and off: as it was then
    {L"rubiconvr_comfort.txt", "preset off\n"},  // the same
};

// Beside the game too, and nothing ships for them. `same`: without the file it is as with it. `ours`: it only looks and writes for us.
struct NotShipped {
    const wchar_t* file;
    const char* why;
};
constexpr NotShipped kNotShipped[] = {
    {L"rubiconvr_hands.txt", "same (checked below), and a trace for us"},
    {L"rubiconvr_facing.txt", "same: body/AcEyes.cpp's own defaults are camrot and 0"},
    {L"rubiconvr_blade.txt", "off, and the sword's text goes before it"},
    {L"rubiconvr_sword_effect.txt", "off"},
    {L"rubiconvr_director.txt", "ours: `watch` only says what it would do"},
    {L"rubiconvr_flicker.txt", "ours"},
    {L"rubiconvr_arm_trace.txt", "ours"},
    {L"rubiconvr_head_xf.txt", "ours: a probe"},
    {L"rubiconvr_energy_probe.txt", "ours"},
    {L"rubiconvr_reload_probe.txt", "ours"},
    {L"rubiconvr_bridge_status.txt", "written by the mod"},
    {L"rubiconvr_eye_snap.txt", "written by the mod"},
    {L"rubiconvr_reload_plans.txt", "written by the mod: what it learned of each weapon"},
};

// Lines for us alone: they look, log or trace, and cost time.
bool OnlyForUs(std::wstring_view file, const std::string& line) {
    const char* const any[] = {"probe", "log", "trace", "long", "enemies", "sounds watch", "parts trace"};
    for (const char* w : any)
        if (line == w) return true;
    (void)file;
    return false;
}

std::vector<std::string> Lines(std::string_view text, std::wstring_view file = {}, bool withoutOurs = false) {
    std::vector<std::string> out;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        line = switches::detail::Trim(line.substr(0, line.find('#')));
        const std::string s(line);
        if (!s.empty() && !(withoutOurs && OnlyForUs(file, s))) out.push_back(s);
    }
    return out;
}
std::string Joined(const std::vector<std::string>& v) {
    std::string s;
    for (const std::string& x : v) s += (s.empty() ? "" : " | ") + x;
    return s;
}
// boost_steer's file says only `probe`, and is on by being there: what ships must say it.
std::vector<std::string> WithoutOurs(std::wstring_view file, std::string_view text) {
    std::vector<std::string> l = Lines(text, file, true);
    if (l.empty() && !Lines(text).empty()) l.push_back("on");
    return l;
}

const char* TestedText(std::wstring_view file) {
    for (const Tested& t : kTested)
        if (file == t.file) return t.text;
    return nullptr;
}

void SameAsTested() {
    for (const Tested& t : kTested) {
        const char* const ships = switches::ShippedText(t.file);
        Check(ships != nullptr, Narrow(t.file) + " is on in our tests: something ships for it");
        if (!ships) continue;
        const std::string want = Joined(WithoutOurs(t.file, t.text)), is = Joined(Lines(ships));
        Check(want == is, Narrow(t.file) + ": what ships is what was tested\n       tested: " + want + "\n       ships:  " + is);
        for (const std::string& line : Lines(ships))
            Check(!OnlyForUs(t.file, line), Narrow(t.file) + ": no probe, trace or log ships (" + line + ")");
    }
    for (const switches::Shipped& s : switches::kShipped) Check(TestedText(s.file) != nullptr, Narrow(s.file) + " ships: it was tested");
    for (const NotShipped& n : kNotShipped) Check(!switches::ShippedText(n.file), Narrow(n.file) + " does not ship: " + n.why);
    // Development paths that would throw the picture over must never ship.
    for (const wchar_t* f : {L"rubiconvr_flat.txt", L"rubiconvr_stereo.txt", L"rubiconvr_stereo_test.txt", L"rubiconvr_palette.txt",
                             L"rubiconvr_ns_probe.txt", L"rubiconvr_cam_trace.txt", L"rubiconvr_render_size.txt", L"rubiconvr_input_off.txt"})
        Check(!switches::ShippedText(f), Narrow(f) + " does not ship");
}

// ---- The parts' own parsers ----------------------------------------------------------------------------------------------------------

std::string Ships(const wchar_t* file) {
    std::string text;
    Check(switches::Compose(file, {}, "", "", &text), Narrow(file) + ": there without a file");
    return text;
}
std::string All(const std::vector<std::string>& v) { return Joined(v); }

void Parsers() {
    {
        const wchar_t* f = L"rubiconvr_native.txt";
        const camwrite::StereoParse p = camwrite::ParseStereoConfig(Ships(f)), t = camwrite::ParseStereoConfig(TestedText(f));
        Check(p.errors.empty(), "native: understood: " + All(p.errors));
        Check(p.config.eyes && p.config.replay && p.config.fitWidth && p.config.noPause && p.config.fovScale == 1.16f && p.config.guard,
              "native: true stereo, both eyes of one frame");
        Check(p.notes == t.notes, "native: the same as tested");
        Check(!p.config.guardLog && !p.config.snap && !p.config.listTable && !p.config.verifyFast && !p.config.slowScan, "native: no tool of ours");
        Check(p.config.gameSettings.size() == 7, "native: seven settings of the game's");
        for (const auto& [name, value] : p.config.gameSettings) Check(value != "OFF", "native: " + name + ": the game does not know OFF");
    }
    {
        const wchar_t* f = L"rubiconvr_cam_head.txt";
        const camwrite::ParseResult p = camwrite::ParseCamConfig(Ships(f), true), t = camwrite::ParseCamConfig(TestedText(f), true);
        Check(p.errors.empty() && p.config.anchorAc && p.config.eyeForward == 1.0f && p.notes == t.notes && !p.config.pathCsv,
              "cam_head: the camera in the AC's head: " + All(p.errors));
    }
    {
        const vrik::ConfigParse p = vrik::ParseConfig(Ships(L"rubiconvr_vrik.txt")), t = vrik::ParseConfig(TestedText(L"rubiconvr_vrik.txt"));
        Check(p.errors.empty() && p.config.arms && !p.config.probe && !p.config.test, "vrik: the arms, no probe: " + p.errors);
        Check(t.config.arms && t.config.probe, "vrik: tested with the probe");
        // The notes begin with what is on ("probe + arms on"): from there on they must be the same.
        const size_t a = p.notes.find("arms on"), b = t.notes.find("arms on");
        Check(a != std::string::npos && b != std::string::npos && p.notes.substr(a) == t.notes.substr(b), "vrik: the same as tested\n  " + p.notes + "\n  " + t.notes);
    }
    {
        const ui::Config p = ui::ParseConfig(Ships(L"rubiconvr_vr_ui.txt"), true), t = ui::ParseConfig(TestedText(L"rubiconvr_vr_ui.txt"), true);
        Check(p.mode == ui::Mode::On && t.mode == ui::Mode::On && p.alpha == t.alpha && p.tiltSet && p.tiltDeg == 0 && p.reticle == t.reticle && !p.dump,
              "vr_ui: the HUD on its own layer");
    }
    {
        const upscale::EyeOutParse p = upscale::ParseEyeOut(Ships(L"rubiconvr_upscale.txt"));
        Check(p.errors.empty() && p.settings.mode == upscale::EyeMode::Spatial && p.settings.sharpness == 1.0f &&
                  p.settings.edges == upscale::Edges::Smaa && !p.settings.depthProbe,
              "upscale: spatial, smooth edges, sharpest: " + All(p.errors));
    }
    {
        const pace::Settings p = pace::Parse(true, Ships(L"rubiconvr_pace.txt")), t = pace::Parse(true, TestedText(L"rubiconvr_pace.txt"));
        Check(p.on && p.buffer && p.ahead == t.ahead && p.leadNs == t.leadNs, "pace: on, with the buffer, as tested");
        Check(!p.log && p.longMs == pace::Settings{}.longMs, "pace: no line a second, no long frames' report");
        Check(!pace::Parse(false, "").buffer, "pace: without what ships the buffer would be missing");
    }
    {
        const bodylock::ConfigParse p = bodylock::ParseConfig(Ships(L"rubiconvr_body_lock.txt"));
        Check(p.errors.empty() && p.config.on && p.config.threshold == 15 && p.config.moveHead, "body_lock: on: " + p.errors);
    }
    {
        const booststeer::ConfigParse p = booststeer::ParseConfig(Ships(L"rubiconvr_boost_steer.txt")),
                                      t = booststeer::ParseConfig(TestedText(L"rubiconvr_boost_steer.txt"));
        Check(p.errors.empty() && p.config.on && t.config.on && !p.config.probe && p.config.gain == t.config.gain, "boost_steer: on, no probe");
    }
    {
        const shots::ConfigParse p = shots::ParseConfig(Ships(L"rubiconvr_aim.txt")), t = shots::ParseConfig(TestedText(L"rubiconvr_aim.txt"));
        Check(p.errors.empty() && p.config.slot[0] && p.config.slot[1] && p.config.slot[2] && p.config.slot[3] && !p.config.probe, "aim: all four, no probe");
        Check(std::equal(std::begin(p.config.slot), std::end(p.config.slot), t.config.slot), "aim: the slots as tested");
        Check(p.config.Assists() && p.config.assist.fullDeg == 5 && p.config.assist.noneDeg == 12 && !p.config.assist.lead, "aim: the help with aiming, as tested");
    }
    {
        const aim::DotParse p = aim::ParseDots(Ships(L"rubiconvr_aim_dots.txt"));
        Check(p.errors.empty() && p.config.on && !p.config.dot && p.config.lineM == 8, "aim_dots: the line from the muzzle");
    }
    {
        const std::string mine = Ships(L"rubiconvr_reload.txt"), theirs = TestedText(L"rubiconvr_reload.txt");
        const reload::hands::ConfigParse p = reload::hands::ParseConfig(mine), t = reload::hands::ParseConfig(theirs);
        Check(p.errors.empty() && p.others.empty() && p.config.on && p.config.flick > 0 && p.notes == t.notes, "reload: the hands, as tested: " + p.errors + p.others);
        const weaponammo::ConfigParse a = weaponammo::ParseConfig(mine), b = weaponammo::ParseConfig(theirs);
        Check(a.errors.empty() && a.config.Holds() && a.notes == b.notes, "reload: the game's own waits, as tested");
        const reload::parthold::ConfigParse h = reload::parthold::ParseConfig(mine), g = reload::parthold::ParseConfig(theirs);
        Check(h.config.on && g.config.on && h.notes == g.notes && h.errors.empty(), "reload: the weapon's parts, as tested");
        const reload::PictureParse m = reload::ParsePicture(mine);
        Check(!m.config.off && !m.config.show && m.config.test <= 0 && m.errors.empty(), "reload: the magazines are drawn: " + All(m.errors));
        const reload::watch::Words w = reload::watch::ParseWords(mine);
        Check(!w.off && !w.trace, "reload: the parts are watched, not traced");
        const reload::gamesound::Words s = reload::gamesound::ParseWords(mine);
        Check(!s.watch && !s.all && s.error.empty(), "reload: the game's sounds are not logged");
        const reload::SoundWord v = reload::ParseSoundWord(mine);
        Check(v.seen && !v.made && v.volume == sound::kPackVolume && v.error.empty(), "reload: the recorded sounds");
    }
    {
        const icons::Settings p = icons::ParseSettings(Ships(L"rubiconvr_icons.txt")), t = icons::ParseSettings(icons::kPlaces);
        Check(p.unknown.empty() && p.on && !p.probe && !p.dump && p.side == icons::Side::Auto, "icons: on, no probe");
        Check(p.atlases.empty() && t.unknown.empty() && t.atlases.size() == 1 && t.atlases[0].places.size() == 58, "icons: the places are the table's own");
    }
    {
        const spectator::Parse p = spectator::ParseConfig(Ships(L"rubiconvr_spectator.txt"));
        Check(p.errors.empty() && !p.config.on, "spectator: the window is the game's own until somebody asks");
    }
    {
        const comfort::ConfigParse p = comfort::ParseConfig(Ships(L"rubiconvr_comfort.txt"));
        Check(p.errors.empty() && !comfort::Asks(p.config), "comfort: the view is as it was until somebody asks");
    }
    {
        const carry::ConfigParse p = carry::ParseConfig(Ships(L"rubiconvr_holsters.txt"));
        Check(p.errors.empty() && p.others.empty() && p.config.on && !p.config.sim, "holsters: on");
    }
    {
        std::string text, other;
        Check(blade::sword::Effective(true, Ships(L"rubiconvr_sword.txt"), false, "", &text) &&
                  blade::sword::Effective(true, TestedText(L"rubiconvr_sword.txt"), true, "off\nhits off\nenemies\n", &other),
              "sword: it is the sword, with the blade's file and without");
        Check(blade::sword::ParseWords(text).errors.empty() && blade::sword::ParseWords(text).config.on, "sword: the sword");
        const blade::hits::ConfigParse p = blade::hits::ParseConfig(text), t = blade::hits::ParseConfig(other);
        Check(p.config.mode == blade::hits::Mode::Kill && t.config.mode == blade::hits::Mode::Kill && !p.config.enemies, "sword: hits as tested, enemies not logged");
        Check(p.config.slash == t.config.slash && p.config.damage == t.config.damage && p.config.again == t.config.again, "sword: the same damage");
    }
    {
        const swordpush::ConfigParse p = swordpush::ParseConfig(Ships(L"rubiconvr_sword_push.txt"));
        Check(p.errors.empty() && p.config.on && !p.config.probe, "sword_push: on, no probe: " + p.errors);
    }
    {
        const slash::ConfigParse p = slash::ParseConfig(Ships(L"rubiconvr_sword_slash.txt"));
        Check(p.errors.empty() && p.config.on, "sword_slash: on with an empty text");
    }
    {
        const sparks::ConfigParse p = sparks::ParseConfig(Ships(L"rubiconvr_sparks.txt"));
        Check(p.errors.empty() && p.config.on, "sparks: on with an empty text");
    }
    {
        const wreck::PieceParse p = wreck::ParsePieces(Ships(L"rubiconvr_wreck.txt"));
        const wreck::draws::Words w = wreck::draws::ParseWords(Ships(L"rubiconvr_wreck.txt"));
        Check(p.errors.empty() && w.unknown.empty() && w.breaks && w.pieces && !w.probe && !w.copy && p.config.stab == wreck::StabDoes::Tear, "wreck: enemies come apart, no probe: " + p.errors + w.unknown);
    }
    {
        const boom::ConfigParse p = boom::ParseConfig(Ships(L"rubiconvr_boom.txt"));
        Check(p.errors.empty() && p.config.on && !p.config.deaths && p.config.test == boom::Test::No, "boom: on, and it waits for the breaking bodies to call");
    }
    {
        const reload::sign::ConfigParse p = reload::sign::ParseConfig(Ships(L"rubiconvr_reload_sign.txt"));
        Check(p.errors.empty() && p.config.test == reload::sign::Picture::None, "reload_sign: on with an empty text");
    }
    {
        const focus::ParseResult p = focus::Parse(Ships(L"rubiconvr_focus.txt"));
        Check(p.errors.empty() && p.config.on && p.config.sound, "focus: on, and the sound stays");
    }
    {
        std::string errors;
        const auto none = rv::stereo::ParseHandTrack("", &errors), tested = rv::stereo::ParseHandTrack("hold off\n", &errors);
        Check(errors.empty() && none.lead == tested.lead && none.leadMs == tested.leadMs && none.lateMs == tested.lateMs && none.brake == tested.brake &&
                  none.hold == tested.hold && none.trace == tested.trace && none.grace == tested.grace && none.back == tested.back, "hands: no file is what was tested");
    }
}

// ---- Reload: Hands / Auto ---------------------------------------------------------------------------------------------------------------

// The launcher's word goes under what ships, or under a file written by hand: with `off` every part that reads the file lets the game reload.
void HandsOrAuto() {
    const wchar_t* const file = L"rubiconvr_reload.txt";
    const std::string byHand[] = {"", "on\nhold on\nparts on\n", "off\nparts trace\n", "# mine\r\nhold left\r\nparts write on"};
    for (const std::string& mine : byHand) {
        for (const bool hands : {true, false}) {
            std::string text;
            switches::Compose(file, {!mine.empty(), false}, mine, hands ? "reload.mode=on\r\n" : "reload.mode=off\r\n", &text);
            const std::string what = std::string(hands ? "Hands" : "Auto") + (mine.empty() ? " on what ships" : " on a file by hand");
            Check(reload::hands::ParseConfig(text).config.on == hands, what + ": the hands");
            Check(weaponammo::ParseConfig(text).config.Holds() == hands, what + ": the game's reload is " + (hands ? "held" : "its own"));
            Check(reload::parthold::ParseConfig(text).config.on == hands, what + ": the weapon's parts");
            Check(reload::ParsePicture(text).config.off == !hands, what + ": the magazines at the hips");
            Check(reload::watch::ParseWords(text).off == !hands, what + ": the parts' watch");
        }
    }
}

// ---- What the launcher sets in the game's file -----------------------------------------------------------------------------------------

void AtTheStart() {
    using settings::Values;
    const Values mine = settings::ValuesFrom("", TestedText(L"rubiconvr_native.txt"), false);
    const Values want = {{L"QualitySetting", L"CUSTOM"}, {L"MotionBlur", L"DISABLE"},       {L"DepthOfField", L"DISABLE"}, {L"ReflectionQuality", L"LOW"},
                         {L"SSAO", L"LOW"},              {L"WaterSurfaceQuality", L"LOW"}, {L"Antialiasing", L"DISABLE"}};
    Check(mine == want, "a file written by hand: its own pairs, in its order, and nothing else");
    Check(settings::ValuesFrom("gamesetting SSAO HIGH\n", "gamesetting SSAO LOW\n", false) == Values{{L"SSAO", L"HIGH"}, {L"SSAO", L"LOW"}},
          "the alternating-eye file's lines first, native stereo's after them, as before");
    Check(settings::ValuesFrom("", "", false).empty(), "no lines: nothing is set");

    // A stranger's game, on the most of everything and finding its own values: after START it is the tested file but for the size.
    std::string stranger = "<config>\r\n", run78 = stranger;
    struct Element {
        const char *name, *theirs, *ours;
    };
    const Element all[] = {{"ScreenMode", "BORDERLESS", "WINDOW"},
                           {"FpsType", "Type1", "Type3"},
                           {"VSync", "ON", "OFF"},
                           {"Resolution-WindowScreenWidth", "3840", "3840"},
                           {"Auto-detectBestRenderingSettings", "ON", "OFF"},
                           {"QualitySetting", "MAX", "CUSTOM"},
                           {"TextureQuality", "MAX", "LOW"},
                           {"Antialiasing", "HIGH", "DISABLE"},
                           {"SSAO", "MAX", "LOW"},
                           {"DepthOfField", "MAX", "DISABLE"},
                           {"MotionBlur", "HIGH", "DISABLE"},
                           {"ShadowQuality", "MAX", "LOW"},
                           {"LightingQuality", "MAX", "LOW"},
                           {"EffectsQuality", "MAX", "LOW"},
                           {"DecalQuality", "LOW", "HIGH"},
                           {"ReflectionQuality", "MAX", "LOW"},
                           {"WaterSurfaceQuality", "HIGH", "LOW"},
                           {"ShadeQuality", "HIGH", "LOW"},
                           {"VolumetricEffectQuality", "MAX", "LOW"},
                           {"RaytracingQuality", "HIGH", "DISABLE"},
                           {"GIDataQuality", "HIGH", "LOW"}};
    auto line = [](const Element& e, const char* value) { return std::string("<") + e.name + ">" + value + "</" + e.name + ">\r\n"; };
    for (const Element& e : all) stranger += line(e, e.theirs), run78 += line(e, e.ours);
    stranger += "</config>\r\n", run78 += "</config>\r\n";
    const std::string native = Ships(L"rubiconvr_native.txt");
    auto started = [&](const Values& v) {
        const gfx::ValuesEdit e = gfx::SetValues(stranger, v);
        Check(e.ok && e.missing.empty(), "START: every value has its place in the game's file");
        return e.bytes;
    };
    Check(started(settings::ValuesFrom("", native, true)) == run78, "a new player: the game's file becomes the tested one, whatever stood there");

    // The three cards.
    using settings::Preset;
    using settings::PresetFrom;
    Check(PresetFrom("scale=100\r\nQuality = Balanced\r\n") == Preset::Balanced && PresetFrom("quality=speed") == Preset::Speed &&
              PresetFrom("quality=quality") == Preset::Quality,
          "launcher.ini: the card");
    Check(PresetFrom("") == Preset::None && PresetFrom("quality=best") == Preset::None && PresetFrom("scale=100") == Preset::None, "... none, or a word we do not know");
    auto with = [&](std::initializer_list<const char*> high) {
        std::string s = "<config>\r\n";
        for (const Element& e : all) s += line(e, std::any_of(high.begin(), high.end(), [&](const char* h) { return std::string(h) == e.name; }) ? "HIGH" : e.ours);
        return s + "</config>\r\n";
    };
    const std::string cards[] = {run78, with({"TextureQuality", "ShadowQuality"}),
                                 with({"TextureQuality", "ShadowQuality", "SSAO", "ReflectionQuality", "WaterSurfaceQuality"})};
    for (int i = 0; i < 3; ++i) {
        const Preset p = static_cast<Preset>(i);
        Check(started(settings::ValuesFrom("", native, true, p)) == cards[i], std::string("the card ") + settings::kPresetWord[i] + " for a new player");
        Check(started(settings::ValuesFrom("", "eyes\ngamesetting SSAO HIGH\n", false, p)) == cards[i], "... and over a file by hand, once it was picked");
    }
}

// ---- Who wins --------------------------------------------------------------------------------------------------------------------------

void Rules() {
    using switches::ChoicesFor;
    using switches::Compose;
    using switches::ShortName;
    const wchar_t* const reload = L"rubiconvr_reload.txt";
    Check(ShortName(reload) == "reload" && ShortName(L"rubiconvr_sword_push.txt") == "sword_push", "the short names");
    Check(ShortName(L"rubiconvr_.txt").empty() && ShortName(L"other.txt").empty() && ShortName(L"rubiconvr_reload.txt.off").empty(), "no other name has one");

    const char* const ini = "; Coral Eyes launcher\r\nscale=120\r\nreload.mode = off\r\nReload.haptics=haptics 0.5\r\nreloader.x=no\r\n"
                            "holsters.on=on\r\nreload.=none\r\nreload.empty=\r\n#reload.no=no\r\n";
    Check(ChoicesFor(ini, reload) == "off\nhaptics 0.5\n", "the choices for one file, each a line: " + ChoicesFor(ini, reload));
    Check(ChoicesFor(ini, L"rubiconvr_holsters.txt") == "on\n", "another file's are its own");
    Check(ChoicesFor(ini, L"rubiconvr_sword.txt").empty() && ChoicesFor("", reload).empty() && ChoicesFor(ini, L"launcher.ini").empty(), "none");
    Check(ChoicesFor("\xEF\xBB\xBFreload.mode=off", reload) == "off\n", "a mark at the start, no end of line");

    std::string text;
    Check(Compose(reload, {true, false}, "on\nzone_size 50", "", &text) && text == "on\nzone_size 50", "a file: wholly itself");
    Check(Compose(reload, {true, false}, "", "", &text) && text.empty(), "an empty file is a file: nothing ships into it");
    Check(Compose(reload, {true, false}, "\xEF\xBB\xBFoff\r\n", "", &text) && text == "off\r\n" && !rv::reload::hands::ParseConfig(text).config.on,
          "a file with an editor's mark at its start: its first word counts for every part");
    Check(Compose(reload, {true, false}, "on\nzone_size 50", ini, &text) && text == "on\nzone_size 50\noff\nhaptics 0.5\n",
          "a file and choices: the choices under it, on lines of their own");
    Check(!Compose(reload, {false, true}, "", ini, &text) && text.empty(), "renamed to .off: off, whatever was chosen");
    Check(Compose(reload, {}, "", ini, &text) && text == std::string(switches::ShippedText(reload)) + "off\nhaptics 0.5\n", "no file: what ships, then the choices");
    Check(!Compose(L"rubiconvr_flat.txt", {}, "", "flat.on=on\n", &text) && text.empty(), "nothing ships: a choice alone switches nothing on");
    // Without motion controls: each part as its own parser understands it, over what ships and over the player's own choices.
    using switches::MotionOff;
    Check(!MotionOff("") && !MotionOff("motion.mode=on\n") && MotionOff("scale=100\r\nMotion.Mode = OFF\r\n") && !MotionOff("motion.mode=off\nmotion.mode=on\n") &&
              !MotionOff("#motion.mode=off\n") && !MotionOff("reload.mode=off\n") && !MotionOff("motion.mode=perhaps\n"),
          "motion.mode=off, and nothing else, is without motion controls");
    using switches::With;
    Check(switches::PlaysWith("") == With::Motion && switches::PlaysWith("motion.with=sticks\n") == With::Motion && switches::PlaysWith("motion.mode=off\n") == With::Gamepad &&
              switches::PlaysWith("motion.mode=off\nmotion.with=Sticks\n") == With::Sticks && switches::PlaysWith("motion.with=keyboard\nmotion.mode=off\n") == With::Keyboard &&
              switches::PlaysWith("motion.mode=off\nmotion.with=wheel\n") == With::Gamepad,
          "... with a gamepad, sticks or the keyboard");
    Check(bodylock::ParseConfig(std::string(switches::ShippedText(L"rubiconvr_body_lock.txt")) + ChoicesFor("motion.mode=off\nmotion.with=keyboard\n", L"rubiconvr_body_lock.txt")).config.followAll &&
              ChoicesFor("motion.mode=off\nmotion.with=sticks\n", L"rubiconvr_body_lock.txt").empty(),
          "with the mouse the view goes along with every turn; with sticks it is as with a gamepad");
    const std::string mine = "reload.mode=on\nreload.hold=hold on\nsword.mode=on\nholsters.mode=on\naim_dots.mode=on\nweight.mode=heavy\nboost_steer.gain=gain 1\n", pad = mine + "motion.mode=off\n";
    const auto now = [&](const wchar_t* file, const std::string& choices, const char* byHand = nullptr) {
        std::string t;
        Check(Compose(file, {byHand != nullptr, false}, byHand ? byHand : "", choices, &t), Narrow(file) + " is there");
        return t;
    };
    for (const char* byHand : {static_cast<const char*>(nullptr), "on\nhold on\nbonus 5\n"}) {
        const std::string with = now(reload, mine, byHand), without = now(reload, pad, byHand);
        Check(weaponammo::ParseConfig(with).config.Holds() && rv::reload::hands::ParseConfig(with).config.on, "motion controls: the reload is the hands'");
        Check(!weaponammo::ParseConfig(without).config.Holds() && !rv::reload::hands::ParseConfig(without).config.on && weaponammo::ParseConfig(without).errors.empty(),
              "without: NOTHING of ours holds a reload, whatever was chosen or written by hand");
    }
    {
        const vrik::ConfigParse v = vrik::ParseConfig(now(L"rubiconvr_vrik.txt", pad));
        Check(!v.config.arms && v.errors.empty(), "... the arms are the game's");
        const shots::ConfigParse a = shots::ParseConfig(now(L"rubiconvr_aim.txt", pad)), b = shots::ParseConfig(now(L"rubiconvr_aim.txt", mine));
        Check(a.config.ArmsLook() && a.config.Shoulders() && a.config.Assists(0) && a.config.Assists(3) && a.errors.empty() && !b.config.ArmsLook(), "... all four weapons shoot where the player looks, with the help");
        const booststeer::ConfigParse s = booststeer::ParseConfig(now(L"rubiconvr_boost_steer.txt", pad));
        Check(s.config.on && s.config.always && s.config.gain == 1 && s.errors.empty(), "... the game's camera goes up and down with the head");
        Check(!booststeer::ParseConfig(now(L"rubiconvr_boost_steer.txt", pad + "boost_steer.mode=off\n")).config.on, "... unless Steer is off");
        Check(!carry::ParseConfig(now(L"rubiconvr_holsters.txt", pad)).config.on && !blade::sword::ParseWords(now(L"rubiconvr_sword.txt", pad)).config.on &&
                  !icons::ParseSettings(now(L"rubiconvr_icons.txt", pad)).on,
              "... no holsters, the game's own sword, the game's own button pictures");
    }
    for (const switches::Shipped& w : switches::kWithoutMotion) {
        Check(switches::ShippedText(w.file) != nullptr, Narrow(w.file) + " ships: else there is nothing to change");
        Check(!Compose(w.file, {false, true}, "", pad, &text), "... and renamed to .off it stays off");
        Check(ChoicesFor(mine, w.file) == switches::ChosenFor(mine, w.file) && ChoicesFor(pad, w.file) == switches::ChosenFor(mine, w.file) + w.text, "... under the player's own, which come back");
        Check(switches::Stamp(ChoicesFor(mine, w.file)) != switches::Stamp(ChoicesFor(pad, w.file)), "... and the part sees the change while the game runs");
    }
    Check(ChoicesFor(pad, L"rubiconvr_native.txt").empty() && ChoicesFor(pad, L"rubiconvr_body_lock.txt").empty(), "the picture and the turning are left alone");
    Check(switches::Stamp("") == 0 && switches::Stamp("off\n") != 0 && switches::Stamp("off\n") != switches::Stamp("on\n"), "the stamps differ");
}

// ---- On the disk -----------------------------------------------------------------------------------------------------------------------

void WriteText(const std::wstring& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f << text;
}

void Disk() {
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    // A folder with a space and other letters in its name, as a stranger's may be.
    const std::wstring root = std::wstring(temp) + L"rv switches \u00e4\u6f22-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    const std::wstring game = root + L"\\Game\\", data = root + L"\\RubiconVR\\", ini = data + L"launcher.ini";
    const std::wstring reload = game + L"rubiconvr_reload.txt", native = game + L"rubiconvr_native.txt", flat = game + L"rubiconvr_flat.txt";
    if (!CreateDirectoryW(root.c_str(), nullptr) || !CreateDirectoryW(game.c_str(), nullptr) || !CreateDirectoryW(data.c_str(), nullptr)) {
        Check(false, "the made-up folder");
        return;
    }
    SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str());  // before the first look at launcher.ini
    const std::string ships = switches::ShippedText(L"rubiconvr_reload.txt");
    std::string text;
    WIN32_FILE_ATTRIBUTE_DATA a{}, b{};

    Check(switches::Read(reload, &text) && text == ships && switches::There(reload), "an empty folder: what ships");
    Check(!switches::Read(flat, &text) && !switches::There(flat) && !switches::Attributes(flat, &a), "... and a part that does not ship is off");
    Check(switches::Attributes(reload, &a), "what ships has a time");
    for (const switches::Shipped& s : switches::kShipped)
        Check(switches::There(game + s.file) && switches::Read(game + s.file, &text) && text == s.text, Narrow(s.file) + ": on in an empty folder");
    const switches::State bare = switches::Look(game);
    Check(bare.files.empty() && bare.off.empty() && bare.chosen.empty() && bare.shipped.find("native, cam_head, vrik") == 0, "the log's line: all as shipped");
    Check(settings::StartValues(game) == settings::ValuesFrom("", switches::ShippedText(L"rubiconvr_native.txt"), true), "START, an empty folder: the tested values");

    WriteText(reload, "on\nzone_size 50\n");
    Check(switches::Read(reload, &text) && text == "on\nzone_size 50\n", "a file by hand: wholly itself");
    Check(switches::Attributes(reload, &b) && CompareFileTime(&a.ftLastWriteTime, &b.ftLastWriteTime) != 0, "... and its time is another");
    MoveFileW(reload.c_str(), (reload + L".off").c_str());
    Check(!switches::Read(reload, &text) && !switches::There(reload) && !switches::Attributes(reload, &b), "renamed to .off: off");
    WriteText(reload, "hold off\n");
    Check(switches::Read(reload, &text) && text == "hold off\n", "both there: the file counts");
    DeleteFileW(reload.c_str());
    DeleteFileW((reload + L".off").c_str());

    WriteText(ini, "scale=100\r\nreload.mode=off\r\n");
    Sleep(300);  // it is looked at four times a second
    Check(switches::Read(reload, &text) && text == ships + "off\n", "a choice in launcher.ini comes through while the game runs");
    Check(switches::Attributes(reload, &b) && CompareFileTime(&a.ftLastWriteTime, &b.ftLastWriteTime) != 0, "... and moves the time");
    Check(switches::Look(game).chosen == "reload (off)", "... and the log's line says it");
    Check(!reload::hands::ParseConfig(text).config.on, "... and the part understands it");
    DeleteFileW(ini.c_str());
    Sleep(300);
    Check(switches::Read(reload, &text) && text == ships, "launcher.ini gone: what ships again");
    Check(switches::Attributes(reload, &b) && CompareFileTime(&a.ftLastWriteTime, &b.ftLastWriteTime) == 0, "... and the first time again");

    {
        WriteText(native, "eyes\ngamesetting SSAO LOW\n");
        Check(settings::StartValues(game) == settings::Values{{L"SSAO", L"LOW"}}, "START, a file by hand: its own pairs only");
        HANDLE mine = CreateFileW(native.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);  // an editor that shares nothing
        Check(mine != INVALID_HANDLE_VALUE && !switches::Read(native, &text) && switches::There(native), "somebody has it open: not what ships instead");
        CloseHandle(mine);
        DeleteFileW(native.c_str());
        WriteText(native + L".off", "eyes\n");
        Check(settings::StartValues(game).empty(), "START, native renamed to .off: nothing is set");
        WriteText(ini, "quality=quality\r\n");
        Check(settings::StartValues(game).empty(), "... whatever card was picked");
        DeleteFileW((native + L".off").c_str());
        Check(settings::StartValues(game) == settings::ValuesFrom("", switches::ShippedText(L"rubiconvr_native.txt"), true, settings::Preset::Quality),
              "START, a card picked this very moment: it counts");
        DeleteFileW(ini.c_str());
        DeleteFileW((native + L".off").c_str());
    }
    const std::string big(20000, '#');
    WriteText(reload, big + "\non\n");
    Check(switches::Read(reload, &text) && text.size() == big.size() + 4, "a long file, whole");
    DeleteFileW(reload.c_str());
    Check(RemoveDirectoryW(game.c_str()) && RemoveDirectoryW(data.c_str()) && RemoveDirectoryW(root.c_str()), "nothing was left behind by the reader");
}

// ---- A folder against what ships -------------------------------------------------------------------------------------------------------

int Against(const std::wstring& folder) {
    const std::wstring dir = folder + (folder.empty() || folder.back() == L'\\' || folder.back() == L'/' ? L"" : L"\\");
    int differ = 0;
    std::vector<std::wstring> seen;
    WIN32_FIND_DATAW d{};
    HANDLE find = FindFirstFileW((dir + L"rubiconvr_*.txt").c_str(), &d);
    if (find == INVALID_HANDLE_VALUE) {
        std::printf("no switch file in %ls\n", dir.c_str());
        return 2;
    }
    do {
        const std::wstring name = d.cFileName;
        if (switches::ShortName(name).empty()) continue;
        seen.push_back(name);
        std::ifstream f(dir + name, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        const char* const ships = switches::ShippedText(name);
        if (!ships) {
            const char* why = "NOT KNOWN HERE: does a new player need it?";
            for (const NotShipped& n : kNotShipped)
                if (name == n.file) why = n.why;
            std::printf("  not shipped  %-32s %s\n", Narrow(name).c_str(), why);
            continue;
        }
        const std::string is = Joined(WithoutOurs(name, text)), want = Joined(Lines(ships));
        if (is == want) {
            std::printf("  the same     %s\n", Narrow(name).c_str());
        } else {
            ++differ;
            std::printf("  DIFFERENT    %s\n      there: %s\n      ships: %s\n", Narrow(name).c_str(), is.c_str(), want.c_str());
        }
    } while (FindNextFileW(find, &d));
    FindClose(find);
    for (const switches::Shipped& s : switches::kShipped) {
        if (std::find(seen.begin(), seen.end(), s.file) != seen.end()) continue;
        ++differ;
        std::printf("  DIFFERENT    %s ships, and is not there\n", Narrow(s.file).c_str());
    }
    std::printf("%d different\n", differ);
    return differ ? 1 : 0;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc == 3 && std::wstring(argv[1]) == L"--against") return Against(argv[2]);
    SameAsTested();
    Parsers();
    HandsOrAuto();
    AtTheStart();
    Rules();
    Disk();
    std::printf("shipped_switches_selftest: %d checks, %d failure(s)\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
