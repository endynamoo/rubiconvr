#pragma once

// Which files are Coral Eyes' own (docs/INSTALL.md), so that repairing, updating and taking it off
// touch those and nothing else. Three places have files of ours:
//   1. the mod's own folder, %LOCALAPPDATA%\Programs\RubiconVR: what FILES.txt lists, each with its SHA-256
//      (tools/make_package.ps1 writes it; read here), and the two folders an update works in;
//   2. beside the game's program: the mod's settings, logs and recordings, by the names below;
//   3. %LOCALAPPDATA%\RubiconVR: the launcher's settings and log, the backups, the reports.
// No Windows code: tests/install_selftest.cpp covers it, and checks the table of names against every
// name written in src.
//
// SafeRelative, IsHex64 and the rule "a list of hashes, and nothing that is not in it" are adapted from
// Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author), src/launcher/Installer.h at commit
// b6a942f47.

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "launcher/LaunchRules.h"

namespace rv::install {

inline constexpr const wchar_t* kLauncherFile = L"RubiconVR.exe";
inline constexpr const wchar_t* kUpscalerFile = L"amd_fidelityfx_dx12.dll";
inline constexpr const wchar_t* kSoundsFile = L"rubiconvr_sounds.pak";
inline constexpr const wchar_t* kListFile = L"FILES.txt";
// The recorded sounds this launcher's version is made for: the same hash as $sounds in
// tools/check_release_files.ps1 (install_selftest compares them).
inline constexpr const char* kSoundsSha256 = "abbe9ca5de8ef94918a4036f91aed9aeb7a8bb3622433849582bbdfc43184560";

// An update's folders, inside the unpacked one. The names are ours alone.
inline constexpr const wchar_t* kStagingDir = L"rubiconvr-update\\";
inline constexpr const wchar_t* kBackupPrefix = L"rubiconvr-before-";  // + the old version + "-" + a stamp

// The DLSS add-on (Addon.h), which the player fetches after the install, so FILES.txt does not know it. These names are its only files, in the
// order they are moved in, and in the mod's folder they can be nobody else's.
inline constexpr const wchar_t* kDlssModFile = L"rubiconvr_dlss.dll";  // ours: the mod loads it, and it loads NVIDIA's
inline constexpr const wchar_t* kDlssFile = L"nvngx_dlss.dll";
inline constexpr const wchar_t* kDlssFiles[] = {kDlssFile, L"DLSS-README.txt", L"licences\\NVIDIA-DLSS-SDK.txt", L"licences\\NVIDIA-DLSS-third-party.txt", kDlssModFile};
inline constexpr const wchar_t* kDlssRecord = L"DLSS-FILES.txt";  // the launcher writes it: the version and each file's hash
// The folders it is put in with. SafeRelative refuses such names, so no download can write there.
inline constexpr const wchar_t* kDlssStaging = L"rubiconvr-update-dlss\\";
inline constexpr const wchar_t* kDlssAside = L"rubiconvr-update-dlss-old\\";

// --- Text ------------------------------------------------------------------------------------

inline std::wstring Lower(std::wstring s) {
    for (wchar_t& c : s) c = (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c - L'A' + L'a') : c;
    return s;
}

inline std::wstring WidenAscii(std::string_view s) {
    std::wstring w;
    for (char c : s) w += static_cast<unsigned char>(c) < 0x80 ? static_cast<wchar_t>(c) : L'?';
    return w;
}

// For the log only: anything outside ASCII becomes '?'.
inline std::string NarrowAscii(std::wstring_view s) {
    std::string out;
    for (wchar_t c : s) out += c < 0x80 ? static_cast<char>(c) : '?';
    return out;
}

inline bool IsHex64(std::string_view s) {
    return s.size() == 64 && std::all_of(s.begin(), s.end(), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

inline std::wstring ParentOf(const std::wstring& path) {
    const size_t slash = path.find_last_of(L'\\');
    return slash == std::wstring::npos ? std::wstring{} : path.substr(0, slash + 1);
}

inline std::wstring NameOf(const std::wstring& path) {
    const size_t slash = path.find_last_of(L'\\');
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

// --- Paths from a list or a zip ----------------------------------------------------------------

// As a relative Windows path, or empty when it could leave the folder or is not a plain name: no "..",
// no drive, no leading slash, no device name, only letters, digits, space, '.', '-', '_', at most three deep,
// and never in an update's own folders.
inline std::wstring SafeRelative(std::string_view path) {
    if (path.empty() || path.size() > 200) return {};
    std::vector<std::string> parts;
    std::string part;
    for (size_t i = 0; i <= path.size(); ++i) {
        const char c = i < path.size() ? path[i] : '/';
        if (c == '/' || c == '\\') {
            if (part.empty() || part.back() == '.' || part.back() == ' ' || part.front() == ' ') return {};
            parts.push_back(part);
            part.clear();
            continue;
        }
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                        c == '-' || c == '_' || c == ' ';
        if (!ok) return {};
        part += c;
    }
    if (parts.empty() || parts.size() > 3) return {};
    for (const std::string& p : parts) {
        std::string base = p.substr(0, p.find('.'));
        for (char& c : base) c = static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
        while (!base.empty() && base.back() == ' ') base.pop_back();
        const bool numbered = base.size() == 4 && (base.compare(0, 3, "COM") == 0 || base.compare(0, 3, "LPT") == 0) &&
                              base[3] >= '0' && base[3] <= '9';
        if (numbered || base == "CON" || base == "PRN" || base == "AUX" || base == "NUL") return {};
    }
    std::wstring out;
    for (size_t i = 0; i < parts.size(); ++i) out += (i ? L"\\" : L"") + WidenAscii(parts[i]);
    const std::wstring lower = Lower(out);
    if (lower.starts_with(L"rubiconvr-update") || lower.starts_with(kBackupPrefix)) return {};
    return out;
}

// --- FILES.txt ---------------------------------------------------------------------------------

struct ListedFile {
    std::wstring path;   // SafeRelative
    std::string sha256;  // lower case
};

struct FileList {
    bool ok = false;
    std::string version;  // "0.1.0"
    std::vector<ListedFile> files;
    std::string error;

    const ListedFile* Find(const std::wstring& path) const {
        for (const ListedFile& f : files) {
            if (Lower(f.path) == Lower(path)) return &f;
        }
        return nullptr;
    }
};

// tools/make_package.ps1's FILES.txt: "Coral Eyes <version> (...", then after an empty line each file's path at
// the start of a line and "    SHA-256   <hex>" under it (other indented lines are for people). FILES.txt itself is not in it.
inline FileList ParseFileList(std::string_view text) {
    FileList list;
    const auto fail = [&](const char* why) {
        list.ok = false;
        list.error = why;
        return list;
    };
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    if (text.size() > (1u << 20)) return fail("FILES.txt is too long");
    bool first = true, inFiles = false;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
        if (first) {
            first = false;
            // The mod was called so until v0.1.2, and the installed v0.1.0 takes no other word here: tools/make_package.ps1 goes on writing it.
            const std::string_view head = line.starts_with("Coral Eyes ") ? "Coral Eyes " : "Rubicon Eyes ";
            const size_t close = line.find(" (");
            if (!line.starts_with(head) || close == std::string_view::npos || close <= head.size()) {
                return fail("FILES.txt does not begin with the version");
            }
            const std::string_view v = line.substr(head.size(), close - head.size());
            if (v.size() > 40 || !std::all_of(v.begin(), v.end(), [](char c) {
                    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || c == '.' || c == '-';
                })) {
                return fail("FILES.txt has a version that is none");
            }
            list.version = std::string(v);
            continue;
        }
        if (line.empty()) {
            inFiles = true;
            continue;
        }
        if (!inFiles) continue;
        if (line.front() != ' ') {
            if (!list.files.empty() && list.files.back().sha256.empty()) return fail("a file in FILES.txt has no hash");
            ListedFile f;
            f.path = SafeRelative(line);
            if (f.path.empty() || Lower(f.path) == Lower(kListFile)) return fail("a path in FILES.txt is not allowed");
            if (list.Find(f.path)) return fail("a file is in FILES.txt twice");
            list.files.push_back(std::move(f));
            continue;
        }
        constexpr std::string_view hash = "    SHA-256   ";
        if (!line.starts_with(hash)) continue;
        std::string hex(line.substr(hash.size()));
        for (char& c : hex) c = static_cast<char>(c >= 'A' && c <= 'F' ? c - 'A' + 'a' : c);
        if (list.files.empty() || !list.files.back().sha256.empty() || !IsHex64(hex)) return fail("a bad hash in FILES.txt");
        list.files.back().sha256 = std::move(hex);
    }
    if (list.files.empty()) return fail("FILES.txt lists no files");
    if (list.files.back().sha256.empty()) return fail("a file in FILES.txt has no hash");
    list.ok = true;
    return list;
}

// "rubiconvr-before-0.1.0-20261224-120000": a folder an update left the old files in.
inline std::wstring BackupFolderName(const std::string& version, const std::wstring& stamp) {
    return kBackupPrefix + WidenAscii(version.empty() ? "unknown" : version) + L"-" + stamp;
}
inline bool IsBackupFolder(const std::wstring& name) {
    const std::wstring_view prefix = kBackupPrefix;
    if (name.size() < prefix.size() + 1 + 1 + 15 || !name.starts_with(prefix)) return false;
    const size_t stamp = name.size() - 15;
    return name[stamp - 1] == L'-' && launch::IsBackupName(std::wstring_view(name).substr(stamp));
}

// --- Beside the game's program -------------------------------------------------------------------

enum class Kind {
    Setting,    // what the player set, and what the mod learned about the game
    Log,        // what the mod wrote about itself
    Recording,  // measurements and pictures
};

struct ModFile {
    const wchar_t* name;
    Kind kind;
};

// Every name the mod or the launcher reads or writes there. A name that is no longer used stays in the list: an older
// version may have left it.
inline constexpr ModFile kModFiles[] = {
    {L"rubiconvr_ac_path.csv", Kind::Recording},
    {L"rubiconvr_aim.txt", Kind::Setting},
    {L"rubiconvr_aim_dots.txt", Kind::Setting},
    {L"rubiconvr_arm_trace.csv", Kind::Recording},
    {L"rubiconvr_arm_trace.txt", Kind::Setting},
    {L"rubiconvr_back.png", Kind::Recording},
    {L"rubiconvr_blade.txt", Kind::Setting},
    {L"rubiconvr_body_lock.txt", Kind::Setting},
    {L"rubiconvr_body_probe.log", Kind::Log},
    {L"rubiconvr_body_probe.txt", Kind::Setting},
    {L"rubiconvr_boost_steer.txt", Kind::Setting},
    {L"rubiconvr_bridge_status.txt", Kind::Log},
    {L"rubiconvr_cam_head.txt", Kind::Setting},
    {L"rubiconvr_cam_test.txt", Kind::Setting},
    {L"rubiconvr_cam_trace.csv", Kind::Recording},
    {L"rubiconvr_cam_trace.txt", Kind::Setting},
    {L"rubiconvr_director.txt", Kind::Setting},
    {L"rubiconvr_energy_probe.txt", Kind::Setting},
    {L"rubiconvr_eye_L.png", Kind::Recording},
    {L"rubiconvr_eye_R.png", Kind::Recording},
    {L"rubiconvr_eye_snap.txt", Kind::Setting},
    {L"rubiconvr_face_look.txt", Kind::Setting},
    {L"rubiconvr_facing.txt", Kind::Setting},
    {L"rubiconvr_flat.txt", Kind::Setting},
    {L"rubiconvr_flicker.txt", Kind::Setting},
    {L"rubiconvr_focus.txt", Kind::Setting},
    {L"rubiconvr_hand_trace.csv", Kind::Recording},
    {L"rubiconvr_hands.txt", Kind::Setting},
    {L"rubiconvr_head_hide.txt", Kind::Setting},
    {L"rubiconvr_head_probe.log", Kind::Log},
    {L"rubiconvr_head_probe.txt", Kind::Setting},
    {L"rubiconvr_head_xf.log", Kind::Log},
    {L"rubiconvr_head_xf.txt", Kind::Setting},
    {L"rubiconvr_holsters.txt", Kind::Setting},
    {L"rubiconvr_hud.png", Kind::Recording},
    {L"rubiconvr_hud_alpha.png", Kind::Recording},
    {L"rubiconvr_hud_head.png", Kind::Recording},
    {L"rubiconvr_icons.txt", Kind::Setting},
    {L"rubiconvr_input_off.txt", Kind::Setting},
    {L"rubiconvr_input_probe.txt", Kind::Setting},
    {L"rubiconvr_input_steam.txt", Kind::Setting},
    {L"rubiconvr_input_xinput.txt", Kind::Setting},
    {L"rubiconvr_native.txt", Kind::Setting},
    {L"rubiconvr_ns_burst.txt", Kind::Setting},
    {L"rubiconvr_ns_probe.log", Kind::Log},
    {L"rubiconvr_ns_probe.txt", Kind::Setting},
    {L"rubiconvr_pace.txt", Kind::Setting},
    {L"rubiconvr_palette.txt", Kind::Setting},
    {L"rubiconvr_palettes.txt", Kind::Setting},
    {L"rubiconvr_place_camrig.log", Kind::Log},
    {L"rubiconvr_place_camrig.txt", Kind::Setting},
    {L"rubiconvr_place_havok.log", Kind::Log},
    {L"rubiconvr_place_havok.txt", Kind::Setting},
    {L"rubiconvr_reload.txt", Kind::Setting},
    {L"rubiconvr_reload_parts.csv", Kind::Recording},
    {L"rubiconvr_reload_parts_before.csv", Kind::Recording},
    {L"rubiconvr_reload_plans.old.txt", Kind::Setting},
    {L"rubiconvr_reload_plans.txt", Kind::Setting},
    {L"rubiconvr_reload_probe.txt", Kind::Setting},
    {L"rubiconvr_reload_sign.txt", Kind::Setting},
    {L"rubiconvr_render_size.txt", Kind::Setting},
    {L"rubiconvr_roomscale.txt", Kind::Setting},
    {L"rubiconvr_screen_fixed.txt", Kind::Setting},
    {L"rubiconvr_screen_test.txt", Kind::Setting},
    {L"rubiconvr_sounds.csv", Kind::Recording},
    {L"rubiconvr_sounds_before.csv", Kind::Recording},
    {L"rubiconvr_spectator.txt", Kind::Setting},
    {L"rubiconvr_stereo.txt", Kind::Setting},
    {L"rubiconvr_stereo_test.txt", Kind::Setting},
    {L"rubiconvr_sword.txt", Kind::Setting},
    {L"rubiconvr_sword_effect.txt", Kind::Setting},
    {L"rubiconvr_sword_push.txt", Kind::Setting},
    {L"rubiconvr_sword_slash.txt", Kind::Setting},
    {L"rubiconvr_sparks.txt", Kind::Setting},
    {L"rubiconvr_boom.txt", Kind::Setting},
    {L"rubiconvr_wreck.txt", Kind::Setting},
    {L"rubiconvr_comfort.txt", Kind::Setting},
    {L"rubiconvr_upscale.txt", Kind::Setting},
    {L"rubiconvr_vr_ui.txt", Kind::Setting},
    {L"rubiconvr_vrik.txt", Kind::Setting},
    {L"rubiconvr_weight.txt", Kind::Setting},
};

// The flicker meter's pictures have a folder of their own.
inline constexpr const wchar_t* kFlickerFolder = L"rubiconvr_flicker\\";

inline bool AllDigits(std::wstring_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
}

// "184512-233_f48213_left_dark.png" (flicker/FlickerMath.h PictureName).
inline bool IsFlickerPicture(const std::wstring& fileName) {
    const std::wstring_view n = fileName;
    return n.size() > 16 && AllDigits(n.substr(0, 6)) && n[6] == L'-' && AllDigits(n.substr(7, 3)) &&
           n.substr(10, 2) == L"_f" && n.ends_with(L".png");
}

// The kind of a file beside the game's program, or nothing when it is not one of ours. Also ours: the log and its
// earlier ones (rubiconvr.log, rubiconvr.1.log ...), and a setting switched off or half written ("....txt.off", "....txt.new").
inline std::optional<Kind> ModFileKind(const std::wstring& fileName) {
    std::wstring name = Lower(fileName);
    if (name == L"rubiconvr.log") return Kind::Log;
    constexpr std::wstring_view logHead = L"rubiconvr.", logTail = L".log";
    if (name.size() > logHead.size() + logTail.size() && name.starts_with(logHead) && name.ends_with(logTail)) {
        const std::wstring_view n = std::wstring_view(name).substr(logHead.size(), name.size() - logHead.size() - logTail.size());
        return n.size() <= 3 && AllDigits(n) ? std::optional(Kind::Log) : std::nullopt;
    }
    if (name.ends_with(L".txt.off") || name.ends_with(L".txt.new")) name.resize(name.size() - 4);
    for (const ModFile& f : kModFiles) {
        if (Lower(f.name) == name) return f.kind;
    }
    return std::nullopt;
}

// A setting that somebody wrote by hand: the launcher writes none beside the game, the mod only what it learned (reload
// plans, bone palettes).
inline bool HandWritten(const std::wstring& fileName) {
    const std::wstring name = Lower(fileName);
    return ModFileKind(name) == Kind::Setting && !name.starts_with(L"rubiconvr_reload_plans.") && !name.starts_with(L"rubiconvr_palettes.");
}

// --- %LOCALAPPDATA%\RubiconVR ---------------------------------------------------------------------

// What the launcher changed in the game's graphics settings and has not given back yet (GraphicsSession.h kLedgerFile).
inline constexpr const wchar_t* kLedger = L"graphics-ledger.txt";
// How the last runs ended ("20261224-120000.txt", also ".txt.new"), and the reports a tester made ("rubicon-report-<stamp>.zip").
inline constexpr const wchar_t* kRuns = L"runs\\";
inline constexpr const wchar_t* kReports = L"reports\\";
inline bool IsRunFile(const std::wstring& fileName) {
    std::wstring name = Lower(fileName);
    if (name.ends_with(L".new")) name.resize(name.size() - 4);
    return name.ends_with(L".txt") && launch::IsBackupName(std::wstring_view(name).substr(0, name.size() - 4));
}
inline bool IsReportFile(const std::wstring& fileName) {
    const std::wstring name = Lower(fileName);
    constexpr std::wstring_view head = L"rubicon-report-";
    return name.size() > head.size() + 4 && name.starts_with(head) && name.ends_with(L".zip") &&
           launch::IsBackupName(std::wstring_view(name).substr(head.size(), name.size() - head.size() - 4));
}

enum class DataKind { Setting, Log };

inline std::optional<DataKind> DataFileKind(const std::wstring& fileName) {
    const std::wstring name = Lower(fileName);
    if (name == L"launcher.ini" || name == L"launcher.ini.new" || name == kLedger || name == std::wstring(kLedger) + L".new") return DataKind::Setting;
    if (name == L"launcher.log" || name == L"launcher.1.log") return DataKind::Log;
    return std::nullopt;
}
inline constexpr const wchar_t* kGraphicsBackups = L"graphics-backups\\";
inline constexpr const wchar_t* kSaveBackups = L"save-backups\\";
// What NVIDIA's NGX keeps for itself, with a build that has DLSS in it (docs/DLSS.md). Whatever its files are called.
inline constexpr const wchar_t* kNgx = L"ngx\\";

}  // namespace rv::install
