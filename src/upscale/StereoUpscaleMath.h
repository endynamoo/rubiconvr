#pragma once

// Each eye's image upscaled on its way to the headset (docs/UPSCALE.md "In the stereo path"), the pure parts:
// the switch file rubiconvr_upscale.txt, which part of the game's image each eye keeps and the size it is
// drawn at in the headset's swapchain, and the spatial passes' constants. No Windows, D3D or OpenXR code:
// tests/stereo_upscale_math_selftest.cpp.
//
// Why a crop. The game draws one symmetric 16:9 frustum that covers both eyes (xr/EyeFrustum.h): with
// `fit cover` about 137 x 110 degrees, of which one eye sees about 94 x 99. Drawing the whole image at the
// headset's density would take about 6200 x 3500 pixels an eye, most of them never seen. So each eye keeps
// the part of the image inside its own view (widened by a margin, for the compositor's reprojection when
// the head turns), drawn at the headset's own pixels per degree there, and the layer is told exactly that
// part's angles (with the image's pose: nothing moves, the outside is just not sent).
//
// The size: the headset's pixels per tangent over the kept part (the per-eye size spans the eye's view),
// never fewer pixels than the kept part has in the game's image (EASU is an upscaler, not a downscaler),
// at most 16384 a side. Both eyes get the larger of their two sizes, so one pair of swapchains fits both.
//
// RCAS's sharpness: 0..1 as FSR's API takes it (0 none, 1 the most), turned into stops the way AMD's FSR 2
// and 3 upscalers do (FidelityFX SDK, MIT: stops = 2 - 2 x sharpness), and the constant RCAS multiplies its
// lobe by is 2^-stops (FSR 1's RCAS). 0 here skips the pass entirely.

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "upscale/UpscaleMath.h"
#include "xr/StereoMath.h"

namespace rv::upscale {

// Next to the game's exe.
inline constexpr const wchar_t* kUpscaleFile = L"rubiconvr_upscale.txt";

enum class EyeMode : uint32_t {
    Off = 0,      // the game's image as it is (the default: nothing changes)
    Spatial = 1,  // EASU + RCAS (FSR 1's algorithm), our own shaders
    Fsr = 2,      // the FidelityFX API DLL's upscaler (FSR 3.1, FSR 4 on an RX 9000): each frame a fresh history, or `temporal on`
    Dlss = 3,     // NVIDIA's DLSS, one feature per eye (docs/DLSS.md): with the add-on, on an RTX card
};

inline const char* EyeModeName(EyeMode m) {
    switch (m) {
        case EyeMode::Off: return "off";
        case EyeMode::Spatial: return "spatial";
        case EyeMode::Fsr: return "fsr";
        case EyeMode::Dlss: return "dlss";
    }
    return "?";
}

// What draws, from what was asked for and what can: `dlss` and `fsr` fall back to `spatial`, that to off (the game's
// image as it is). Neither falls back to the other: each is a choice for one maker's cards.
struct EyeCan {
    bool spatial = false, fsr = false, dlss = false;
};
inline EyeMode EffectiveMode(EyeMode wish, const EyeCan& can) {
    if ((wish == EyeMode::Fsr && can.fsr) || (wish == EyeMode::Dlss && can.dlss) || wish == EyeMode::Off) return wish;
    return can.spatial ? EyeMode::Spatial : EyeMode::Off;
}

// DLSS's modes (upscale/DlssMath.h): how much larger the output is than the render.
enum class DlssMode : uint32_t { Auto = 0, Dlaa, Quality, Balanced, Performance };
inline const char* DlssModeName(DlssMode m) {
    switch (m) {
        case DlssMode::Auto: return "auto";
        case DlssMode::Dlaa: return "dlaa";
        case DlssMode::Quality: return "quality";
        case DlssMode::Balanced: return "balanced";
        case DlssMode::Performance: return "performance";
    }
    return "?";
}
// FSR's modes: the same, by AMD's ratios (upscale/FitMath.h).
enum class FsrMode : uint32_t { Auto = 0, Native, Quality, Balanced, Performance };
inline const char* FsrModeName(FsrMode m) {
    switch (m) {
        case FsrMode::Auto: return "auto";
        case FsrMode::Native: return "native";
        case FsrMode::Quality: return "quality";
        case FsrMode::Balanced: return "balanced";
        case FsrMode::Performance: return "performance";
    }
    return "?";
}
// The modes as the launcher writes them on its buttons, for the one line it shows afterwards.
inline const char* DlssModeTitle(DlssMode m) {
    switch (m) {
        case DlssMode::Dlaa: return "DLAA";
        case DlssMode::Auto:
        case DlssMode::Quality: return "Quality";
        case DlssMode::Balanced: return "Balanced";
        case DlssMode::Performance: return "Performance";
    }
    return "?";
}
inline const char* FsrModeTitle(FsrMode m) {
    switch (m) {
        case FsrMode::Native: return "Native";
        case FsrMode::Auto:
        case FsrMode::Quality: return "Quality";
        case FsrMode::Balanced: return "Balanced";
        case FsrMode::Performance: return "Performance";
    }
    return "?";
}
// DLSS's models by letter (NVSDK_NGX_DLSS_Hint_Render_Preset). The others are deprecated or reserved.
inline constexpr uint32_t kDlssPresetDefault = 0, kDlssPresetJ = 10, kDlssPresetK = 11, kDlssPresetL = 12, kDlssPresetM = 13;
inline const char* DlssPresetName(uint32_t p) {
    switch (p) {
        case kDlssPresetDefault: return "default";
        case kDlssPresetJ: return "J";
        case kDlssPresetK: return "K";
        case kDlssPresetL: return "L";
        case kDlssPresetM: return "M";
    }
    return "?";
}

inline constexpr uint32_t kOutMinSide = 64;
inline constexpr uint32_t kOutMaxSide = 16384;
inline constexpr float kMarginMaxDeg = 30.0f;
inline constexpr float kDefaultSharpness = 0.5f;
inline constexpr float kDefaultMarginDeg = 5.0f;
inline constexpr float kDefaultFarM = 100.0f;

// `edges`: each eye's edges smoothed before anything else (docs/UPSCALE.md "Smooth edges"; upscale/EdgesPass.h).
enum class Edges : uint32_t {
    Off = 0,
    Smaa = 1,
};
inline constexpr float kDefaultEdgeStep = 0.05f;  // `edges smaa`: the smallest step between two pixels that counts as an edge

// Whether `fsr` and `dlss` bring `jitter on` with them as well. Not yet: it was given up in run92 by a fault that is mended,
// and has not flown since (docs/EYE-TEMPORAL.md "The jitter"). Without it a history is still worth most of what it can be.
inline constexpr bool kJitterByItself = false;

struct EyeOutSettings {
    EyeMode mode = EyeMode::Off;
    float sharpness = kDefaultSharpness;  // 0..1; 0: no sharpening pass
    float historySharpness = -1;          // ... for a picture with its own history; below 0: kHistoryShare of the above
    uint32_t outW = 0, outH = 0;          // the size the eye's whole view is drawn at (0: the headset's)
    bool crop = true;                     // keep only what the eye sees (plus the margin)
    float marginDeg = kDefaultMarginDeg;  // around the eye's view, each side, 0..30
    std::string dll;                      // `dll <file>`: another FidelityFX-API DLL beside the mod ("": AMD's)
    Edges edges = Edges::Smaa;             // also for a file from before the word: `edges off` leaves them as they are
    float edgeStep = kDefaultEdgeStep;
    // Calmer fine lines, with `spatial` (docs/UPSCALE.md "The shimmer"); 0: off.
    float calm = 0;            // 0..1: RCAS sharpens strong edges less
    float soften = 0;          // 0..1: lines one pixel thin are softened before EASU
    float steady = 0;          // 0..0.95: the share of the eye's own last images
    float farM = kDefaultFarM;  // `steady`: the distance the camera's travel is judged at
    bool depthProbe = false;   // `depth probe`: a read-only look at the scene's depth target, logged
    FsrMode fsrMode = FsrMode::Auto;  // `fsr`: how far it stretches (auto: to the headset's own size)
    // Each eye's own history for `fsr` and `dlss` (docs/EYE-TEMPORAL.md). Both words bring it with them, unless the file says `temporal off`
    // or, for `dlss`, `dlss_single on`.
    bool temporal = false;        // each eye's depth and motion vectors, against its own last image
    bool temporalJitter = false;  // `jitter on`: a sub-pixel offset for every frame, through the camera's lens shift
    bool temporalMask = false;    // `mask on`: what the last image does not agree with is marked for the upscaler
    bool temporalProbe = false;   // `temporal probe`: a read-only look at what a frame does, logged
    // `dlss` (docs/DLSS.md).
    DlssMode dlssMode = DlssMode::Auto;     // by the size the headset asks for
    uint32_t dlssPreset = kDlssPresetK;     // the model
    bool dlssSingle = false;                // a test: DLSS on the finished image alone, without depth or motion
    bool dlssFlipX = false, dlssFlipY = false;  // the jitter told to DLSS with the other sign (nobody could try which is right)
};

// How much a picture that was put together from many is sharpened: less than one by itself. It has the fine detail already, and all of RCAS makes
// it worse than what ships (measured, docs/EYE-TEMPORAL.md section 3: error 4.3 at 1, 2.3 at 0.5, 2.2 at 0).
inline constexpr float kHistoryShare = 0.5f;
inline float HistorySharpness(const EyeOutSettings& s) { return s.historySharpness >= 0 ? s.historySharpness : s.sharpness * kHistoryShare; }

struct EyeOutParse {
    EyeOutSettings settings;
    std::vector<std::string> errors;  // "line 3: ..."
    std::vector<std::string> notes;   // what was understood
};

namespace eyeoutdetail {

inline bool Space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f'; }

inline std::vector<std::string> Words(std::string_view line) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && Space(line[i])) ++i;
        size_t j = i;
        while (j < line.size() && !Space(line[j])) ++j;
        if (j > i) out.emplace_back(line.substr(i, j - i));
        i = j;
    }
    return out;
}

inline std::string Lower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

inline bool Number(const std::string& s, double lo, double hi, double* out) {
    if (s.empty() || s.size() > 24) return false;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (!end || *end != '\0' || !(v == v) || v < lo || v > hi) return false;
    *out = v;
    return true;
}

// "2688x2880" (or "2688X2880"): each side 64..16384.
inline bool SizeWord(const std::string& s, uint32_t* w, uint32_t* h) {
    const size_t x = Lower(s).find('x');
    if (x == std::string::npos || x == 0 || x + 1 >= s.size()) return false;
    const std::string a = s.substr(0, x), b = s.substr(x + 1);
    for (char c : a) if (c < '0' || c > '9') return false;
    for (char c : b) if (c < '0' || c > '9') return false;
    double va = 0, vb = 0;
    if (!Number(a, kOutMinSide, kOutMaxSide, &va) || !Number(b, kOutMinSide, kOutMaxSide, &vb)) return false;
    *w = static_cast<uint32_t>(va);
    *h = static_cast<uint32_t>(vb);
    return true;
}

// A plain file name beside the mod, ending in .dll: letters, digits, '_', '-' and '.', no path, no "..".
inline bool DllName(const std::string& s) {
    if (s.size() < 5 || s.size() > 64) return false;
    if (Lower(s.substr(s.size() - 4)) != ".dll") return false;
    if (s.find("..") != std::string::npos || s[0] == '.') return false;
    for (char c : s) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                        c == '-' || c == '.';
        if (!ok) return false;
    }
    return true;
}

}  // namespace eyeoutdetail

// One setting a line; '#' starts a comment. A wrong line is an error (logged) and changes nothing.
//   off | spatial | fsr | dlss   the mode (the last one wins)
//   dlaa                         `dlss` with `dlss_mode dlaa`, in one word
//   sharpness <0..1>             RCAS after the upscale (0: none)
//   history_sharpness <0..1>     ... for a picture that `fsr` or `dlss` put together with its history (default: half of `sharpness`)
//   out <w>x<h> | out headset    the size the eye's whole view is drawn at (default: the headset's)
//   crop on|off                  keep only the eye's own view of the image (default on)
//   margin <0..30>               degrees kept around the eye's view (default 5)
//   dll <file.dll>               `fsr` loads this FidelityFX-API DLL from beside the mod instead of AMD's
//   edges smaa [<0.02..0.5>]     each eye's edges smoothed before the upscale, with `spatial` and `fsr`; the number: the
//                                smallest step that counts as an edge (the default, 0.05)
//   edges off                    not
//   calm <0..1>                  RCAS sharpens strong edges (thin bright lines) less (default 0: as always)
//   soften <0..1>                lines one pixel thin are softened before the upscale (default 0: off)
//   steady <0..0.95>             each eye's image is mixed with its own last ones, turned with the camera (default 0)
//   far <10..1000>               `steady`: metres; nearer things keep no history while the camera travels (default 100)
//   depth probe                  logs what the game does with the scene's depth target (read-only)
//   temporal on | off | probe    with `fsr` or `dlss` (on by itself there): a history per eye; probe: logs what a frame does (read-only, any mode)
//   jitter on | off              with `temporal on`: the camera moved by a part of a pixel each frame
//   mask on | off                with `temporal on`: marks what has no vector that fits (FSR 4 does not use it)
//   fsr_mode auto|native|quality|balanced|performance   `fsr`: how far it stretches (default auto: to the headset's own size)
//   dlss_mode auto|dlaa|quality|balanced|performance   `dlss`: how far it stretches (default auto: what the headset asks for)
//   dlss_preset K|J|L|M|default  `dlss`: the model (default K)
//   dlss_single on|off           `dlss`: a test, on the finished image alone (default off)
//   dlss_flip none|x|y|xy        `dlss`: a test, for a picture that shakes: the jitter it is told, with the other sign (default none)
inline EyeOutParse ParseEyeOut(std::string_view text) {
    using namespace eyeoutdetail;
    EyeOutParse r;
    EyeOutSettings& s = r.settings;
    int lineNo = 0;
    bool temporalSaid = false, jitterSaid = false;
    bool dlaaWord = false;  // the mode is DLAA by the word `dlaa`, not by `dlss_mode`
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
        if (w.empty()) continue;
        auto error = [&](const std::string& what) { r.errors.push_back("line " + std::to_string(lineNo) + ": " + what); };
        const std::string key = Lower(w[0]);
        double v = 0;
        if (key == "off" || key == "spatial" || key == "fsr" || key == "dlss" || key == "dlaa") {
            if (w.size() != 1) {
                error(key + " takes nothing after it");
                continue;
            }
            s.mode = key == "off" ? EyeMode::Off
                                  : (key == "spatial" ? EyeMode::Spatial : (key == "fsr" ? EyeMode::Fsr : EyeMode::Dlss));
            if (key == "dlaa") s.dlssMode = DlssMode::Dlaa;
            if (key == "dlss" && dlaaWord) s.dlssMode = DlssMode::Auto;  // it takes back what the word before it said
            dlaaWord = key == "dlaa";
            r.notes.push_back(key);
        } else if (key == "sharpness" || key == "history_sharpness") {
            if (w.size() == 2 && Number(w[1], 0.0, 1.0, &v)) {
                (key == "sharpness" ? s.sharpness : s.historySharpness) = static_cast<float>(v);
                r.notes.push_back(key + " " + w[1]);
            } else {
                error(key + " takes a number 0..1");
            }
        } else if (key == "out") {
            uint32_t ow = 0, oh = 0;
            if (w.size() == 2 && Lower(w[1]) == "headset") {
                s.outW = s.outH = 0;
                r.notes.push_back("out headset");
            } else if (w.size() == 2 && SizeWord(w[1], &ow, &oh)) {
                s.outW = ow;
                s.outH = oh;
                r.notes.push_back("out " + w[1]);
            } else {
                error("out takes <width>x<height> (64..16384 each) or headset");
            }
        } else if (key == "crop") {
            const std::string o = w.size() == 2 ? Lower(w[1]) : std::string();
            if (o == "on" || o == "off") {
                s.crop = o == "on";
                r.notes.push_back("crop " + o);
            } else {
                error("crop takes on or off");
            }
        } else if (key == "margin") {
            if (w.size() == 2 && Number(w[1], 0.0, kMarginMaxDeg, &v)) {
                s.marginDeg = static_cast<float>(v);
                r.notes.push_back("margin " + w[1]);
            } else {
                error("margin takes degrees 0..30");
            }
        } else if (key == "edges") {
            const std::string o = w.size() >= 2 ? Lower(w[1]) : std::string();
            if (o == "off" && w.size() == 2) {
                s.edges = Edges::Off;
                r.notes.push_back("edges off");
            } else if (o == "smaa" && (w.size() == 2 || (w.size() == 3 && Number(w[2], 0.02, 0.5, &v)))) {
                s.edges = Edges::Smaa;
                s.edgeStep = w.size() == 3 ? static_cast<float>(v) : kDefaultEdgeStep;
                r.notes.push_back("edges smaa" + (w.size() == 3 ? " " + w[2] : std::string()));
            } else {
                error("edges takes off or smaa, and after smaa a number 0.02..0.5 if you like");
            }
        } else if (key == "calm" || key == "soften" || key == "steady") {
            const double most = key == "steady" ? 0.95 : 1.0;
            if (w.size() == 2 && Number(w[1], 0.0, most, &v)) {
                (key == "calm" ? s.calm : key == "soften" ? s.soften : s.steady) = static_cast<float>(v);
                r.notes.push_back(key + " " + w[1]);
            } else {
                error(key + (key == "steady" ? " takes a number 0..0.95" : " takes a number 0..1"));
            }
        } else if (key == "far") {
            if (w.size() == 2 && Number(w[1], 10.0, 1000.0, &v)) {
                s.farM = static_cast<float>(v);
                r.notes.push_back("far " + w[1]);
            } else {
                error("far takes metres 10..1000");
            }
        } else if (key == "depth") {
            if (w.size() == 2 && Lower(w[1]) == "probe") {
                s.depthProbe = true;
                r.notes.push_back("depth probe");
            } else {
                error("depth takes probe");
            }
        } else if (key == "temporal" || key == "jitter" || key == "mask") {
            const std::string o = w.size() == 2 ? Lower(w[1]) : std::string();
            if (key == "temporal" && o == "probe") {
                s.temporalProbe = true;
            } else if (o == "on" || o == "off") {
                temporalSaid = temporalSaid || key == "temporal";
                jitterSaid = jitterSaid || key == "jitter";
                (key == "temporal" ? s.temporal : key == "jitter" ? s.temporalJitter : s.temporalMask) = o == "on";
            } else {
                error(key + (key == "temporal" ? " takes on, off or probe" : " takes on or off"));
                continue;
            }
            r.notes.push_back(key + " " + o);
        } else if (key == "dll") {
            if (w.size() == 2 && DllName(w[1])) {
                s.dll = w[1];
                r.notes.push_back("dll " + w[1]);
            } else {
                error("dll takes a file name beside the mod ending in .dll (no folders)");
            }
        } else if (key == "fsr_mode") {
            const std::string o = w.size() == 2 ? Lower(w[1]) : std::string();
            bool known = false;
            for (FsrMode m : {FsrMode::Auto, FsrMode::Native, FsrMode::Quality, FsrMode::Balanced, FsrMode::Performance}) {
                if (o != FsrModeName(m)) continue;
                s.fsrMode = m;
                known = true;
            }
            if (known) r.notes.push_back("fsr_mode " + o);
            else error("fsr_mode takes auto, native, quality, balanced or performance");
        } else if (key == "dlss_mode") {
            const std::string o = w.size() == 2 ? Lower(w[1]) : std::string();
            bool known = false;
            for (DlssMode m : {DlssMode::Auto, DlssMode::Dlaa, DlssMode::Quality, DlssMode::Balanced, DlssMode::Performance}) {
                if (o != DlssModeName(m)) continue;
                s.dlssMode = m;
                known = true;
                dlaaWord = false;
            }
            if (known) r.notes.push_back("dlss_mode " + o);
            else error("dlss_mode takes auto, dlaa, quality, balanced or performance");
        } else if (key == "dlss_preset") {
            const std::string o = w.size() == 2 ? Lower(w[1]) : std::string();
            bool known = false;
            for (uint32_t p : {kDlssPresetDefault, kDlssPresetJ, kDlssPresetK, kDlssPresetL, kDlssPresetM}) {
                if (o != Lower(DlssPresetName(p))) continue;
                s.dlssPreset = p;
                known = true;
            }
            if (known) r.notes.push_back("dlss_preset " + o);
            else error("dlss_preset takes K, J, L, M or default");
        } else if (key == "dlss_flip") {
            const std::string o = w.size() == 2 ? Lower(w[1]) : std::string();
            if (o == "none" || o == "x" || o == "y" || o == "xy") {
                s.dlssFlipX = o[0] == 'x';
                s.dlssFlipY = o.back() == 'y';
                r.notes.push_back("dlss_flip " + o);
            } else {
                error("dlss_flip takes none, x, y or xy");
            }
        } else if (key == "dlss_single") {
            const std::string o = w.size() == 2 ? Lower(w[1]) : std::string();
            if (o == "on" || o == "off") {
                s.dlssSingle = o == "on";
                r.notes.push_back("dlss_single " + o);
            } else {
                error("dlss_single takes on or off");
            }
        } else {
            error("unknown word '" + w[0] + "'");
        }
    }
    // One word is enough: `fsr` and `dlss` bring each eye's own history with them.
    if (!temporalSaid) s.temporal = s.mode == EyeMode::Fsr || (s.mode == EyeMode::Dlss && !s.dlssSingle);
    if (!jitterSaid) s.temporalJitter = kJitterByItself && s.temporal;
    return r;
}

// --- Which part of the image, at what size -------------------------------------------------------

// A field of view as tangents at distance 1: l < r, d < u (left and down are usually negative).
struct Tan4 {
    double l = 0, r = 0, u = 0, d = 0;
};

inline Tan4 TanOf(const stereo::Fov& f) {
    return {std::tan(static_cast<double>(f.angleLeft)), std::tan(static_cast<double>(f.angleRight)),
            std::tan(static_cast<double>(f.angleUp)), std::tan(static_cast<double>(f.angleDown))};
}

inline bool ValidTan(const Tan4& t) {
    return std::isfinite(t.l) && std::isfinite(t.r) && std::isfinite(t.u) && std::isfinite(t.d) && t.r > t.l &&
           t.u > t.d;
}

inline bool ValidFov(const stereo::Fov& f) {
    constexpr float kLimit = 1.5533f;  // 89 degrees
    auto ok = [&](float a) { return std::isfinite(a) && a > -kLimit && a < kLimit; };
    return ok(f.angleLeft) && ok(f.angleRight) && ok(f.angleUp) && ok(f.angleDown) && f.angleRight > f.angleLeft &&
           f.angleUp > f.angleDown;
}

// The eye's view widened by `marginDeg` on each side (each angle at most 85 degrees from straight ahead).
inline Tan4 Widened(const stereo::Fov& eye, float marginDeg) {
    const float m = marginDeg * 3.14159265358979f / 180.0f;
    const float lim = 85.0f * 3.14159265358979f / 180.0f;
    stereo::Fov w;
    w.angleLeft = std::fmax(eye.angleLeft - m, -lim);
    w.angleRight = std::fmin(eye.angleRight + m, lim);
    w.angleUp = std::fmin(eye.angleUp + m, lim);
    w.angleDown = std::fmax(eye.angleDown - m, -lim);
    return TanOf(w);
}

struct EyePlan {
    bool ok = false;
    bool cropped = false;                          // only part of the image is kept
    uint32_t imgW = 0, imgH = 0;                   // the game's image
    uint32_t srcX = 0, srcY = 0, srcW = 0, srcH = 0;  // the part kept, in its pixels
    uint32_t outW = 0, outH = 0;                   // drawn at this size in the headset's swapchain
    stereo::Fov fov;                               // what the kept part covers (submitted with the image's pose)
};

// `image`: what the game's imgW x imgH image covers; `eye`: the headset's own view for this eye, drawn by
// the runtime at eyeW x eyeH (the per-eye size); `s`: crop, margin and the `out` size. `sideLimit`: radians to either side of straight ahead
// past which the picture is black anyway (StereoUpscale.h SetSideLimit; 0: none): cropped there, without a margin.
inline EyePlan PlanEye(uint32_t imgW, uint32_t imgH, const stereo::Fov& image, const stereo::Fov& eye, uint32_t eyeW,
                       uint32_t eyeH, const EyeOutSettings& s, float sideLimit = 0) {
    EyePlan p;
    if (!imgW || !imgH || imgW > kOutMaxSide || imgH > kOutMaxSide) return p;
    if (!ValidFov(image) || !ValidFov(eye)) return p;
    const Tan4 I = TanOf(image), E = TanOf(eye);
    if (!ValidTan(I) || !ValidTan(E)) return p;
    const uint32_t fullW = s.outW ? s.outW : eyeW, fullH = s.outH ? s.outH : eyeH;
    if (!fullW || !fullH) return p;
    // The headset's pixels per tangent across and up-down (its swapchain spans the eye's view).
    const double hx = fullW / (E.r - E.l), hy = fullH / (E.u - E.d);
    Tan4 C = I;
    if (s.crop) {
        const Tan4 W = Widened(eye, s.marginDeg);
        const Tan4 X{std::fmax(I.l, W.l), std::fmin(I.r, W.r), std::fmin(I.u, W.u), std::fmax(I.d, W.d)};
        if (ValidTan(X)) C = X;  // no overlap at all: the whole image (logged by the caller as not cropped)
        if (sideLimit > 0.2f && sideLimit < 1.4f) {
            const double most = std::tan(static_cast<double>(sideLimit));
            const Tan4 N{std::fmax(C.l, -most), std::fmin(C.r, most), C.u, C.d};
            if (ValidTan(N)) C = N;
        }
    }
    // The kept part in the image's pixels (y down), widened to whole pixels; the tolerance keeps a
    // float's last bit from adding a pixel.
    const double sx = imgW / (I.r - I.l), sy = imgH / (I.u - I.d);
    constexpr double kSnap = 1e-3;
    auto clampTo = [](double v, uint32_t hi) { return v < 0 ? 0.0 : (v > hi ? static_cast<double>(hi) : v); };
    const double x0 = clampTo(std::floor((C.l - I.l) * sx + kSnap), imgW);
    const double x1 = clampTo(std::ceil((C.r - I.l) * sx - kSnap), imgW);
    const double y0 = clampTo(std::floor((I.u - C.u) * sy + kSnap), imgH);
    const double y1 = clampTo(std::ceil((I.u - C.d) * sy - kSnap), imgH);
    if (!(x1 > x0) || !(y1 > y0)) return p;
    p.imgW = imgW;
    p.imgH = imgH;
    p.srcX = static_cast<uint32_t>(x0);
    p.srcY = static_cast<uint32_t>(y0);
    p.srcW = static_cast<uint32_t>(x1 - x0);
    p.srcH = static_cast<uint32_t>(y1 - y0);
    p.cropped = p.srcW < imgW || p.srcH < imgH;
    // The angles of exactly those pixels.
    const double l = I.l + x0 / sx, r = I.l + x1 / sx, u = I.u - y0 / sy, d = I.u - y1 / sy;
    p.fov.angleLeft = static_cast<float>(std::atan(l));
    p.fov.angleRight = static_cast<float>(std::atan(r));
    p.fov.angleUp = static_cast<float>(std::atan(u));
    p.fov.angleDown = static_cast<float>(std::atan(d));
    // At the headset's density, never fewer pixels than the source part has, at most 16384 a side.
    auto side = [](double want, uint32_t src) {
        double v = std::floor(want + 0.5);
        if (v < src) v = src;
        if (v < 1) v = 1;
        if (v > kOutMaxSide) v = kOutMaxSide;
        return static_cast<uint32_t>(v);
    };
    p.outW = side((r - l) * hx, p.srcW);
    p.outH = side((u - d) * hy, p.srcH);
    p.ok = true;
    return p;
}

// Both eyes at one size (the larger of each side): one pair of swapchains fits both. False when either
// plan failed.
inline bool UnifyOut(EyePlan p[2]) {
    if (!p[0].ok || !p[1].ok) return false;
    const uint32_t w = p[0].outW > p[1].outW ? p[0].outW : p[1].outW;
    const uint32_t h = p[0].outH > p[1].outH ? p[0].outH : p[1].outH;
    p[0].outW = p[1].outW = w;
    p[0].outH = p[1].outH = h;
    return true;
}

// The output size held steady: a new size within 1% (at least 8 pixels) of the one the swapchains have
// keeps theirs, so a last-bit wobble in a field of view never makes the swapchains again (a hitch). The
// kept part (srcX..) and its angles still follow every frame; only the drawn size is held.
inline bool CloseSize(uint32_t have, uint32_t want) {
    if (!have) return false;
    const uint32_t diff = have > want ? have - want : want - have;
    const uint32_t tol = have / 100 > 8 ? have / 100 : 8;
    return diff <= tol;
}
// Never held below either eye's kept part (no downscale; FSR refuses a render larger than its output).
inline void HoldOut(uint32_t haveW, uint32_t haveH, EyePlan p[2]) {
    if (!CloseSize(haveW, p[0].outW) || !CloseSize(haveH, p[0].outH)) return;
    for (int e = 0; e < 2; ++e) {
        if (haveW < p[e].srcW || haveH < p[e].srcH) return;
    }
    for (int e = 0; e < 2; ++e) {
        p[e].outW = haveW;
        p[e].outH = haveH;
    }
}

// The upscale factor each side (out / kept part).
inline double ScaleX(const EyePlan& p) { return p.srcW ? static_cast<double>(p.outW) / p.srcW : 0.0; }
inline double ScaleY(const EyePlan& p) { return p.srcH ? static_cast<double>(p.outH) / p.srcH : 0.0; }

// --- The spatial passes' constants (src/upscale/SpatialShaders.h, cbuffer Spatial) ----------------------

inline constexpr float kRcasLimit = 0.25f - 1.0f / 16.0f;  // FSR 1's FSR_RCAS_LIMIT

inline float RcasStops(float sharpness) {
    if (!(sharpness > 0.0f)) return 2.0f;
    if (sharpness > 1.0f) sharpness = 1.0f;
    return 2.0f - 2.0f * sharpness;
}
// The constant RCAS multiplies its lobe by: 2^-stops; 0 (no pass) at sharpness 0.
inline float RcasSharp(float sharpness) {
    if (!(sharpness > 0.0f)) return 0.0f;
    return std::exp2(-RcasStops(sharpness));
}

inline constexpr uint32_t kPassSrgbOut = 1u << 0;  // the target is an _SRGB view: the shader decodes first

// Eleven 32-bit root constants, in the order of the shaders' cbuffer.
struct SpatialConstants {
    float srcScale[2] = {1, 1};   // source pixels per output pixel
    float srcOrigin[2] = {0, 0};  // the kept part's corner in the source
    int32_t srcMax[2] = {0, 0};   // the source's last pixel (taps clamp to it)
    int32_t outMax[2] = {0, 0};   // the output's last pixel (RCAS and the copy clamp to it)
    float sharp = 0;              // RcasSharp
    uint32_t flags = 0;           // kPass*
    float calm = 0;               // RCAS: how much less a strong edge is sharpened (0: as AMD's)
};
static_assert(sizeof(SpatialConstants) == 44, "eleven root constants");
inline constexpr uint32_t kSpatialConstantCount = sizeof(SpatialConstants) / 4;

inline SpatialConstants MakeConstants(const EyePlan& p, float sharpness, bool srgbOut, float calm = 0.0f) {
    SpatialConstants c;
    if (p.outW && p.outH) {
        c.srcScale[0] = static_cast<float>(static_cast<double>(p.srcW) / p.outW);
        c.srcScale[1] = static_cast<float>(static_cast<double>(p.srcH) / p.outH);
    }
    c.srcOrigin[0] = static_cast<float>(p.srcX);
    c.srcOrigin[1] = static_cast<float>(p.srcY);
    c.srcMax[0] = p.imgW ? static_cast<int32_t>(p.imgW) - 1 : 0;
    c.srcMax[1] = p.imgH ? static_cast<int32_t>(p.imgH) - 1 : 0;
    c.outMax[0] = p.outW ? static_cast<int32_t>(p.outW) - 1 : 0;
    c.outMax[1] = p.outH ? static_cast<int32_t>(p.outH) - 1 : 0;
    c.sharp = RcasSharp(sharpness);
    c.flags = srgbOut ? kPassSrgbOut : 0u;
    c.calm = calm;
    return c;
}

// The plan with the kept part as the whole image: EASU after the calm pass, which writes only that part.
inline EyePlan KeptAsImage(EyePlan p) {
    p.imgW = p.srcW;
    p.imgH = p.srcH;
    p.srcX = p.srcY = 0;
    return p;
}

// Where EASU samples for an output pixel's centre (ox + 0.5, oy + 0.5), in source pixels whose centres are
// whole numbers: as the shader computes it.
inline void SourcePoint(const SpatialConstants& c, double ox, double oy, double* sx, double* sy) {
    *sx = (ox + 0.5) * c.srcScale[0] + c.srcOrigin[0] - 0.5;
    *sy = (oy + 0.5) * c.srcScale[1] + c.srcOrigin[1] - 0.5;
}

// --- `fsr` on the eye images ---------------------------------------------------------------------

// What FSR is told about the eye images: the game's finished frames (non-linear 8/10-bit colour, or linear half
// floats), no depth or vectors of their own (a zeroed depth, read as reversed-Z far). Auto exposure ON: with
// neither it nor an exposure texture, FSR 4.1.2 refuses every dispatch (code 6, a parameter; found offline
// 2026-12-22 in fsr_dispatch_selftest on an RX 9070 XT), and FSR's exposure is undone at its output.
inline InputShape FinishedFrameShape(bool floatImage) {
    InputShape s;
    s.hdr = floatImage;
    s.nonLinear = !floatImage;
    s.reversedZ = true;
    s.infiniteFar = true;
    s.mvJitterIncluded = false;
    s.autoExposure = true;
    s.dynamicResolution = false;
    s.debugChecking = false;
    return s;
}

// The dispatch's colour flag: perceptual sRGB for the 8/10-bit images, none for half floats.
inline uint32_t FinishedFrameDispatchFlags(bool floatImage) { return floatImage ? 0u : kDispatchNonLinearSrgb; }

// --- Formats (DXGI numbers) -----------------------------------------------------------------------

inline constexpr int64_t kFmtRgba16Float = 10;
inline constexpr int64_t kFmtRgb10a2Unorm = 24;
inline constexpr int64_t kFmtRgba8Unorm = 28;
inline constexpr int64_t kFmtRgba8Srgb = 29;
inline constexpr int64_t kFmtBgra8Unorm = 87;
inline constexpr int64_t kFmtBgra8Srgb = 91;

// Between EASU and RCAS (and FSR's output): half floats for a float image (values past 1), else 10 bits a
// channel, more than the 8-bit images it carries.
inline int64_t IntermediateFormat(int64_t imageFormat) {
    return imageFormat == kFmtRgba16Float ? kFmtRgba16Float : kFmtRgb10a2Unorm;
}

// A target written through an _SRGB view encodes what the shader writes: the shader decodes first, so the
// bytes are the image's own (as the copy would have put them there).
inline bool SrgbTarget(int64_t format) { return format == kFmtRgba8Srgb || format == kFmtBgra8Srgb; }

// The images the passes read as they are stored (the back buffer formats a flip-model swap chain can have;
// an _SRGB image would be read decoded, so it is shown as it is instead).
inline bool UpscalableImage(int64_t format) {
    return format == kFmtRgba16Float || format == kFmtRgb10a2Unorm || format == kFmtRgba8Unorm ||
           format == kFmtBgra8Unorm;
}

}  // namespace rv::upscale
