#pragma once

// M2 step P3: the stereo switch file, rubiconvr_stereo.txt next to the game's exe, parsed. Its presence
// turns the first real stereo image on (alternate-eye rendering, xr/AerTag.h; the game's camera written
// per eye by render/CamWrite.cpp; the images shown on the projection layer by xr/XrStereo.cpp). Pure:
// tests/stereo_config_selftest.cpp. One setting per line, '#' starts a comment, any order; an empty
// file is all defaults:
//   lag 2            Presents between a frame's camera write and the Present that shows it (0..4)
//   check on         the right eye is drawn with a wider FOV but shown as the normal one: it looks
//                    smaller in the RIGHT eye if the lag is right, in the LEFT if it is one off
//   aspect on        write the aspect fields too (on: the image covers the eyes' own width; off: the
//                    game keeps its window's 16:9 and the layer is told so)
//   scale 1          the head's movement in metres times this, in game units
//   position on      whether the head's movement moves the camera (off: rotation and eyes only)
//   ipd 1            the eyes' separation times this (0 = both eyes at the head's centre: flat 3D)
//   fovscale 1       the written FOV's tangent times this (0.5..2), for tuning; the layer follows
//   margin 0         degrees added on every side of the covering frustum (0..10)
//   owncores off     the watcher may spin on any processor (on: only where no thread of the game's is tied to, OwnCores.h)
//   rest off         the watcher spins all the time (on: it rests after each game write, CamTiming.h WriteRest)
//   window 0         the watcher: as rubiconvr_cam_test.txt's (0 spins; N sleeps until N ms before)
//   gamesetting Antialiasing DISABLE
//                    for the LAUNCHER: written into the game's GraphicsConfig.xml before the start
//                    (backed up first); the mod ignores it. Any element of that file, one per line.
//                    A quality is LOW, HIGH or DISABLE; OFF is not a word the game knows there: it takes HIGH.

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rv::camwrite {

inline constexpr const wchar_t* kStereoFile = L"rubiconvr_stereo.txt";
// Native stereo (both eyes from one game frame, docs/NATIVE-STEREO-RESEARCH.md 8g): the same words, plus
//   replay           step 2: every frame's command lists run a second time at Present, unchanged
//   eyes             step 3: the game draws the left eye, the replay the right (implies replay)
//   patchpos off     do not move bare camera positions in the constants (only the matrices)
//   unbound          also patch camera values no list of the right eye binds (as before 8u; to compare)
// and the live bisect kit (docs/NATIVE-STEREO-RESEARCH.md 8p, 8q, 8s): nopatch, noprevvp, vpfrom, vp,
// noskipshadow, snap, zeroshift, nopause, lists, skiplists; and the scan's (8t): slowscan, verifyfast.
//   guard off        the camera guard off (docs/CAMERA-GUARD.md; on by default); `guard log` logs each frame;
//                    `guard drop` keeps back a frame of another camera of ours too (else it is shown with that one's pose);
//                    `guard count` judges as before 2026-12-23 (the larger count of values wins), to compare
// Slow stretches (docs/DROPOUTS.md), each to compare with how it was:
//   loadrule old     any frame over 150 ms is a load: 120 frames without the right eye (new: LoadWatch.h)
//   stallwatch off   the game waiting for a held signal is only seen after 100 ms (on: StallWatch.h)
//   slotmap old      the game's descriptors noted in one map behind one lock (new: SlotTable.h, docs/PERF-MISSION.md)
//   pairhold 2000    in play, the last pair stays up this many ms without a new one; off: 300 ms, as in a menu
// For the graphics card (docs/GPU-COST.md), each off by default:
//   gputime          once a second: how long each of the right eye's lists took on the graphics card
//   hudonce on       the HUD's own lists are not run again for the right eye (it is drawn once, on its own panel)
//   cut on           the columns (and rows) of the image an eye never sees are not drawn; `cut N`: with a border of N pixels
// Our own part of the frame made short (docs/NATIVE-STEREO-SPEED.md), each on by default; off: as it was, to compare:
//   fastpatch off    the right eye's values written and put back one place at a time
inline constexpr const wchar_t* kNativeFile = L"rubiconvr_native.txt";

inline constexpr int kDefaultCutBorder = 48;  // `cut on`: pixels drawn around the part an eye keeps

struct StereoConfig {
    int lag = 2;
    bool check = false;
    bool aspect = true;
    float scale = 1.0f;
    bool position = true;
    float ipd = 1.0f;
    float fovScale = 1.0f;
    float marginDeg = 0.0f;
    float windowMs = 0.0f;
    bool rest = true;
    bool ownCores = true;
    std::vector<std::pair<std::string, std::string>> gameSettings;  // the launcher's
    // rubiconvr_native.txt
    bool replay = false;
    bool eyes = false;
    bool patchPos = true;
    // The bisect kit (live): kinds not patched (bit = nstereo::PatchKind; ~0u = all), replay the shadow lists
    // too, and write one frame's two eye images to PNG files.
    uint32_t noPatch = 0;
    bool noSkipShadow = false;
    bool snap = false;
    // Finer: view-projections of PREVIOUS frames' cameras left alone (the motion vectors' and reprojections'),
    // and view-projections patched only in ranges of these origins (bits as nstereo::RangeKind; 0: all).
    bool noPrevVp = false;
    uint32_t vpFrom = 0;
    // Run41's kit. `zeroshift`: the right eye is patched with an eye distance of 0, so its picture must equal the
    // left's pixel for pixel (if not: state or feedback, not matrices). `nopause`: the slow-frame back-off never
    // pauses the patching (a paused patch made run41's comparisons unpatched pictures). `skiplists A B`: the
    // frame's lists A..B (as `lists` numbers them) are left out of the right eye's replay. `lists`: the frame's
    // lists logged once, each with its passes and bindings.
    bool zeroShift = false;
    bool noPause = false;
    int skipFirst = -1, skipLast = -1;
    bool listTable = false;
    // `unbound`: the right eye's values also go into places none of its lists bind (the frame's other constant
    // buffers and the learned pages), as before 2026-12-22's second day; off: only what its lists bind.
    bool unbound = false;
    // The scan for the right eye's constants (nstereo/EyeScan.h). `slowscan`: without the prefilter, as it was
    // before (the reference; about 30 ms a frame). `verifyfast`: every 16th frame both scans run over the same
    // bytes and their plans are compared (logged; they must be the same, bit for bit).
    bool slowScan = false;
    bool scanAlone = false;  // `scanalone`: without its helper threads
    bool verifyFast = false;
    // `fastpatch`: the writes for the right eye, and their undoing, with streaming reads (nstereo/PatchApply.h).
    bool fastPatch = true;
    // The camera guard (nstereo/CamGuard.h, docs/CAMERA-GUARD.md), on by default: a frame the constants show was
    // drawn with the game's own camera is kept from the headset. `guard off` lets every frame through (the
    // verdicts are still counted); `guard log` also logs each such frame.
    bool guard = true;
    bool guardLog = false;
    bool guardByCount = false;  // `guard count`: the verdict as before 2026-12-23, the good frames it mistakes with it
    bool guardLabels = true;  // a frame of another camera of ours is shown with that one's pose (`guard drop`: kept back, as before)
    // Slow stretches (docs/DROPOUTS.md): the load rule (nstereo/LoadWatch.h), the game's waits for a held signal
    // (nstereo/StallWatch.h), and how long the last pair stays up in play (xr/PairHold.h; 0: off).
    bool loadRuleOld = false;
    bool stallWatch = true;
    int pairHoldMs = 2000;
    // Less for the graphics card (docs/GPU-COST.md). cutBorder: pixels drawn around the part an eye keeps; -1: everything.
    int cutBorder = -1;
    bool gpuTime = false;
    bool hudOnce = false;
    bool slotMapOld = false;  // how the game's descriptors are noted (nstereo/SlotTable.h)
    // Which view-projections the right eye patches: 0 all, 1 only those bound by lists that draw the scene
    // (a pass with the screen-sized depth target), 2 none.
    int vpMode = 0;
    // The frustum: false `cover` (the eyes' full height; 16:9 makes it wider than needed), true `width` (the
    // eyes' width; the top and bottom edges of the view are cut, more pixels per degree).
    bool fitWidth = false;
};

struct StereoParse {
    StereoConfig config;
    std::vector<std::string> errors;  // "line 3: ..."
    std::vector<std::string> notes;   // what was understood
};

namespace stereodetail {

inline std::vector<std::string> Words(std::string_view line) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
        size_t j = i;
        while (j < line.size() && !std::isspace(static_cast<unsigned char>(line[j]))) ++j;
        if (j > i) out.emplace_back(line.substr(i, j - i));
        i = j;
    }
    return out;
}

inline std::string Lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

inline bool Number(const std::string& s, float lo, float hi, float* out) {
    if (s.empty()) return false;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (!end || *end != '\0' || !(v == v) || v < lo || v > hi) return false;
    *out = static_cast<float>(v);
    return true;
}

inline bool OnOff(const std::vector<std::string>& w, bool* out) {
    if (w.size() == 1) {
        *out = true;  // a bare word means on
        return true;
    }
    if (w.size() != 2) return false;
    const std::string v = Lower(w[1]);
    if (v == "on") *out = true;
    else if (v == "off") *out = false;
    else return false;
    return true;
}

// An element name of GraphicsConfig.xml: letters, digits and '-' only (no markup can be injected).
inline bool ElementName(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    for (char c : s) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-') return false;
    }
    return true;
}

inline bool ElementValue(const std::string& s) {
    if (s.empty() || s.size() > 32) return false;
    for (char c : s) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '.') return false;
    }
    return true;
}

}  // namespace stereodetail

inline StereoParse ParseStereoConfig(std::string_view text) {
    using namespace stereodetail;
    StereoParse r;
    StereoConfig& c = r.config;
    int lineNo = 0;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(start, end - start);
        start = end + 1;
        ++lineNo;
        const size_t hash = line.find('#');
        if (hash != std::string_view::npos) line = line.substr(0, hash);
        const std::vector<std::string> w = Words(line);
        auto error = [&](const std::string& what) { r.errors.push_back("line " + std::to_string(lineNo) + ": " + what); };
        if (!w.empty()) {
            const std::string key = Lower(w[0]);
            float v = 0;
            if (key == "lag") {
                if (w.size() == 2 && Number(w[1], 0, 4, &v) && v == static_cast<float>(static_cast<int>(v))) {
                    c.lag = static_cast<int>(v);
                    r.notes.push_back("lag " + w[1]);
                } else {
                    error("lag takes a whole number of Presents, 0..4");
                }
            } else if (key == "check") {
                if (OnOff(w, &c.check)) r.notes.push_back(std::string("check ") + (c.check ? "on" : "off"));
                else error("check takes on or off");
            } else if (key == "replay") {
                if (OnOff(w, &c.replay)) r.notes.push_back(std::string("replay ") + (c.replay ? "on" : "off"));
                else error("replay takes on or off");
            } else if (key == "eyes") {
                if (OnOff(w, &c.eyes)) r.notes.push_back(std::string("eyes ") + (c.eyes ? "on" : "off"));
                else error("eyes takes on or off");
                if (c.eyes) c.replay = true;
            } else if (key == "nopatch") {
                // view viewproj world invvp pos view3 world3 | all (bits as nstereo::PatchKind)
                static const char* const kNames[] = {"", "view", "viewproj", "world", "invvp", "pos", "view3", "world3"};
                bool ok = w.size() >= 2;
                for (size_t i = 1; ok && i < w.size(); ++i) {
                    const std::string v = Lower(w[i]);
                    if (v == "all") {
                        c.noPatch = ~0u;
                        continue;
                    }
                    bool known = false;
                    for (uint32_t k = 1; k < 8; ++k)
                        if (v == kNames[k]) {
                            c.noPatch |= 1u << k;
                            known = true;
                        }
                    ok = known;
                }
                if (ok) r.notes.push_back("nopatch mask " + std::to_string(c.noPatch));
                else error("nopatch takes view viewproj world invvp pos view3 world3 or all");
            } else if (key == "noprevvp") {
                c.noPrevVp = true;
                r.notes.push_back("noprevvp");
            } else if (key == "vpfrom") {
                // cbv rootcbv rootsrv rootuav copy learned table (bits as nstereo::RangeKind)
                static const char* const kOrigins[] = {"cbv", "rootcbv", "rootsrv", "rootuav", "copy", "learned", "table"};
                bool ok = w.size() >= 2;
                for (size_t i = 1; ok && i < w.size(); ++i) {
                    const std::string v = Lower(w[i]);
                    bool known = false;
                    for (uint32_t k = 0; k < 7; ++k)
                        if (v == kOrigins[k]) {
                            c.vpFrom |= 1u << k;
                            known = true;
                        }
                    ok = known;
                }
                if (ok) r.notes.push_back("vpfrom mask " + std::to_string(c.vpFrom));
                else error("vpfrom takes cbv rootcbv rootsrv rootuav copy learned table");
            } else if (key == "vp") {
                const std::string v = w.size() == 2 ? Lower(w[1]) : "";
                if (v == "all" || v == "scene" || v == "none") {
                    c.vpMode = v == "all" ? 0 : (v == "scene" ? 1 : 2);
                    r.notes.push_back("vp " + v);
                } else {
                    error("vp takes all, scene or none");
                }
            } else if (key == "fit") {
                const std::string v = w.size() == 2 ? Lower(w[1]) : "";
                if (v == "cover" || v == "width") {
                    c.fitWidth = v == "width";
                    r.notes.push_back("fit " + v);
                } else {
                    error("fit takes cover or width");
                }
            } else if (key == "noskipshadow") {
                c.noSkipShadow = true;
                r.notes.push_back("noskipshadow");
            } else if (key == "zeroshift") {
                c.zeroShift = true;
                r.notes.push_back("zeroshift");
            } else if (key == "nopause") {
                c.noPause = true;
                r.notes.push_back("nopause");
            } else if (key == "scanalone") {
                c.scanAlone = true;
                r.notes.push_back("scanalone");
            } else if (key == "slowscan") {
                c.slowScan = true;
                r.notes.push_back("slowscan");
            } else if (key == "verifyfast") {
                c.verifyFast = true;
                r.notes.push_back("verifyfast");
            } else if (key == "fastpatch") {
                if (OnOff(w, &c.fastPatch)) r.notes.push_back(std::string("fastpatch ") + (c.fastPatch ? "on" : "off"));
                else error("fastpatch takes on or off");
            } else if (key == "guard") {
                if (w.size() == 2 && (w[1] == "on" || w[1] == "off" || w[1] == "log" || w[1] == "drop" || w[1] == "count")) {
                    if (w[1] == "log") c.guardLog = true;
                    else if (w[1] == "drop") c.guardLabels = false;
                    else if (w[1] == "count") c.guardByCount = true;
                    else c.guard = w[1] == "on";
                    r.notes.push_back("guard " + w[1]);
                } else {
                    error("guard takes on, off, log, drop or count");
                }
            } else if (key == "lists") {
                c.listTable = true;
                r.notes.push_back("lists");
            } else if (key == "skiplists") {
                float a = 0, b = 0;
                if ((w.size() == 2 || w.size() == 3) && Number(w[1], 0, 4095, &a) && a == std::floor(a) &&
                    (w.size() == 2 || (Number(w[2], 0, 4095, &b) && b == std::floor(b) && b >= a))) {
                    c.skipFirst = static_cast<int>(a);
                    c.skipLast = w.size() == 3 ? static_cast<int>(b) : c.skipFirst;
                    r.notes.push_back("skiplists " + std::to_string(c.skipFirst) + ".." + std::to_string(c.skipLast));
                } else {
                    error("skiplists takes one list number or a first and a last, 0..4095");
                }
            } else if (key == "unbound") {
                if (OnOff(w, &c.unbound)) r.notes.push_back(std::string("unbound ") + (c.unbound ? "on" : "off"));
                else error("unbound takes on or off");
            } else if (key == "loadrule") {
                const std::string v = w.size() == 2 ? Lower(w[1]) : "";
                if (v == "new" || v == "old") {
                    c.loadRuleOld = v == "old";
                    r.notes.push_back("loadrule " + v);
                } else {
                    error("loadrule takes new or old");
                }
            } else if (key == "slotmap") {
                const std::string v = w.size() == 2 ? Lower(w[1]) : "";
                if (v == "new" || v == "old") {
                    c.slotMapOld = v == "old";
                    r.notes.push_back("slotmap " + v);
                } else {
                    error("slotmap takes new or old");
                }
            } else if (key == "stallwatch") {
                if (OnOff(w, &c.stallWatch)) r.notes.push_back(std::string("stallwatch ") + (c.stallWatch ? "on" : "off"));
                else error("stallwatch takes on or off");
            } else if (key == "pairhold") {
                if (w.size() == 2 && Lower(w[1]) == "off") {
                    c.pairHoldMs = 0;
                    r.notes.push_back("pairhold off");
                } else if (w.size() == 2 && Number(w[1], 300, 10000, &v)) {
                    c.pairHoldMs = static_cast<int>(v);
                    r.notes.push_back("pairhold " + std::to_string(c.pairHoldMs) + " ms");
                } else {
                    error("pairhold takes milliseconds, 300..10000, or off");
                }
            } else if (key == "hudonce") {
                if (OnOff(w, &c.hudOnce)) r.notes.push_back(std::string("hudonce ") + (c.hudOnce ? "on" : "off"));
                else error("hudonce takes on or off");
            } else if (key == "gputime") {
                if (OnOff(w, &c.gpuTime)) r.notes.push_back(std::string("gputime ") + (c.gpuTime ? "on" : "off"));
                else error("gputime takes on or off");
            } else if (key == "cut") {
                bool on = false;
                if (OnOff(w, &on)) {
                    c.cutBorder = on ? kDefaultCutBorder : -1;
                    r.notes.push_back(std::string("cut ") + (on ? "on" : "off"));
                } else if (w.size() == 2 && Number(w[1], 0, 1024, &v) && v == std::floor(v)) {
                    c.cutBorder = static_cast<int>(v);
                    r.notes.push_back("cut " + std::to_string(c.cutBorder));
                } else {
                    error("cut takes on, off or a border in pixels, 0..1024");
                }
            } else if (key == "snap") {
                c.snap = true;
                r.notes.push_back("snap");
            } else if (key == "patchpos") {
                if (OnOff(w, &c.patchPos)) r.notes.push_back(std::string("patchpos ") + (c.patchPos ? "on" : "off"));
                else error("patchpos takes on or off");
            } else if (key == "aspect") {
                if (OnOff(w, &c.aspect)) r.notes.push_back(std::string("aspect ") + (c.aspect ? "on" : "off"));
                else error("aspect takes on or off");
            } else if (key == "position") {
                if (OnOff(w, &c.position)) r.notes.push_back(std::string("position ") + (c.position ? "on" : "off"));
                else error("position takes on or off");
            } else if (key == "scale") {
                if (w.size() == 2 && Number(w[1], 0, 100, &v)) {
                    c.scale = v;
                    r.notes.push_back("scale " + w[1]);
                } else {
                    error("scale needs one number, 0..100");
                }
            } else if (key == "ipd") {
                if (w.size() == 2 && Number(w[1], 0, 10, &v)) {
                    c.ipd = v;
                    r.notes.push_back("ipd x" + w[1]);
                } else {
                    error("ipd needs one number, 0..10 (times the headset's own)");
                }
            } else if (key == "fovscale") {
                if (w.size() == 2 && Number(w[1], 0.5f, 2.0f, &v)) {
                    c.fovScale = v;
                    r.notes.push_back("fovscale " + w[1]);
                } else {
                    error("fovscale needs one number, 0.5..2");
                }
            } else if (key == "margin") {
                if (w.size() == 2 && Number(w[1], 0, 10, &v)) {
                    c.marginDeg = v;
                    r.notes.push_back("margin " + w[1] + " deg");
                } else {
                    error("margin needs degrees, 0..10");
                }
            } else if (key == "rest") {
                if (OnOff(w, &c.rest)) r.notes.push_back(std::string("rest ") + (c.rest ? "on" : "off"));
                else error("rest takes on or off");
            } else if (key == "owncores") {
                if (OnOff(w, &c.ownCores)) r.notes.push_back(std::string("owncores ") + (c.ownCores ? "on" : "off"));
                else error("owncores takes on or off");
            } else if (key == "window") {
                if (w.size() == 2 && Number(w[1], 0, 50, &v)) {
                    c.windowMs = v;
                    r.notes.push_back("window " + w[1] + " ms");
                } else {
                    error("window needs milliseconds, 0..50");
                }
            } else if (key == "gamesetting") {
                if (w.size() == 3 && ElementName(w[1]) && ElementValue(w[2])) {
                    c.gameSettings.emplace_back(w[1], w[2]);
                    r.notes.push_back("gamesetting " + w[1] + " " + w[2] + " (the launcher's)");
                } else {
                    error("gamesetting takes an element name and a value (letters, digits; e.g. gamesetting "
                          "Antialiasing DISABLE)");
                }
            } else {
                error("unknown setting '" + w[0] + "'");
            }
        }
        if (end == text.size()) break;
    }
    return r;
}

}  // namespace rv::camwrite
