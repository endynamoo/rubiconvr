#pragma once

// NVIDIA DLSS per eye, the pure parts (docs/DLSS.md): the modes, which one fits and the size each eye is drawn at, the
// model preset, the creation flags, what a frame's inputs must be, and why DLSS is not available on a PC. No Windows, D3D
// or NVIDIA code, and no NVIDIA header: tests/dlss_math_selftest.cpp runs in every build.
//
// The numbers are NVIDIA's, from the DLSS Programming Guide 310.6.0 (sections named below) and the headers of the DLSS SDK
// v310.9.16; written here from those facts. The add-on compares every one with the headers while it compiles
// (upscale/DlssNgx.cpp).

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

#include "upscale/FitMath.h"
#include "upscale/StereoUpscaleMath.h"
#include "upscale/UpscaleMath.h"

namespace rv::upscale::dlss {

// --- Modes ---------------------------------------------------------------------------------------------

// NVSDK_NGX_PerfQuality_Value.
inline constexpr uint32_t kNgxPerformance = 0;
inline constexpr uint32_t kNgxBalanced = 1;
inline constexpr uint32_t kNgxQuality = 2;
inline constexpr uint32_t kNgxDlaa = 5;

inline uint32_t NgxQuality(DlssMode m) {
    switch (m) {
        case DlssMode::Auto:
        case DlssMode::Quality: return kNgxQuality;
        case DlssMode::Dlaa: return kNgxDlaa;
        case DlssMode::Balanced: return kNgxBalanced;
        case DlssMode::Performance: return kNgxPerformance;
    }
    return kNgxQuality;
}

// Output pixels per render pixel, each side (guide 3.7.1's table: Balanced is 1.724, not FSR's 1.7).
inline double Stretch(DlssMode m) {
    switch (m) {
        case DlssMode::Dlaa: return 1.0;
        case DlssMode::Auto:
        case DlssMode::Quality: return 1.5;
        case DlssMode::Balanced: return 1.724;
        case DlssMode::Performance: return 2.0;
    }
    return 1.5;
}

// Jitter phases for a mode's full stretch: 8 x stretch^2 (guide 3.7.1: 8, 18, 24, 32). At least 16 are wanted, 32 or
// more preferred (2.2), so never fewer than 16. For the part that puts the jitter into each eye's projection.
inline int32_t Phases(double stretch) {
    const int32_t n = static_cast<int32_t>(std::ceil(8.0 * stretch * stretch - 0.25));
    return n < 16 ? 16 : n;
}

// `auto`: the gentlest mode that covers the stretch the headset asks for. More than Performance's 2x: still Performance,
// and the eye is drawn smaller (Fit). Ultra Performance (3x) is never chosen: it is for 8K screens.
inline DlssMode PickMode(DlssMode wish, double stretch) {
    if (wish != DlssMode::Auto) return wish;
    constexpr double kSlack = 1.02;  // so near a mode's stretch it is that mode, and Fit draws the eye a hair smaller
    for (DlssMode m : {DlssMode::Dlaa, DlssMode::Quality, DlssMode::Balanced}) {
        if (stretch <= Stretch(m) * kSlack) return m;
    }
    return DlssMode::Performance;
}

// Both eyes' plans made fit for DLSS (upscale/FitMath.h). Returns the mode, Auto when the plans are not usable (nothing changed).
inline DlssMode Fit(DlssMode wish, uint32_t haveW, uint32_t haveH, EyePlan p[2]) {
    const double most = WantedStretch(p);
    if (!(most > 0)) return DlssMode::Auto;
    const DlssMode mode = PickMode(wish, most);
    FitStretch(Stretch(mode), haveW, haveH, p);
    return mode;
}

// What NGX says about one mode at one output size (NGX_DLSS_GET_OPTIMAL_SETTINGS; guide 3.2.2, 5.2.8). `best` all zero:
// the mode is not offered. least and most are inclusive; a render size outside them makes every evaluate fail.
struct Range {
    uint32_t result = 0;
    Size best, least, most;
};
inline bool Offered(const Range& r) { return r.best.w != 0 && r.best.h != 0; }
inline bool Within(const Range& r, Size render) {
    return Offered(r) && render.w >= r.least.w && render.h >= r.least.h && render.w <= r.most.w && render.h <= r.most.h;
}

// The order the modes are tried in when the wished one does not take the size: the nearest stretch first.
inline void TryOrder(DlssMode first, DlssMode out[4]) {
    static constexpr DlssMode kAll[4] = {DlssMode::Dlaa, DlssMode::Quality, DlssMode::Balanced, DlssMode::Performance};
    if (first == DlssMode::Auto) first = DlssMode::Quality;
    bool used[4] = {};
    for (int n = 0; n < 4; ++n) {
        int best = -1;
        double bestFar = 0;
        for (int i = 0; i < 4; ++i) {
            if (used[i]) continue;
            const double away = std::fabs(Stretch(kAll[i]) - Stretch(first));
            if (best < 0 || away < bestFar) {
                best = i;
                bestFar = away;
            }
        }
        used[best] = true;
        out[n] = kAll[best];
    }
}

inline constexpr uint32_t kLeastOutW = 64, kLeastOutH = 32;  // guide 5.3 "Limitation"

// --- The creation flags (NVSDK_NGX_DLSS_Feature_Flags; guide 5.3) -----------------------------------------

inline constexpr uint32_t kNgxIsHdr = 1u << 0;
inline constexpr uint32_t kNgxMvLowRes = 1u << 1;
inline constexpr uint32_t kNgxMvJittered = 1u << 2;
inline constexpr uint32_t kNgxDepthInverted = 1u << 3;
inline constexpr uint32_t kNgxAutoExposure = 1u << 6;

// The vectors are always at the render size, so MVLowRes always.
inline uint32_t FeatureFlags(const InputShape& s) {
    uint32_t f = kNgxMvLowRes;
    if (s.hdr) f |= kNgxIsHdr;
    if (s.mvJitterIncluded) f |= kNgxMvJittered;
    if (s.reversedZ) f |= kNgxDepthInverted;
    if (s.autoExposure) f |= kNgxAutoExposure;
    return f;
}

// Colour without the HDR flag must be perceptual (sRGB-like), never linear (guide 3.1.2).
inline bool ShapeAllowed(const InputShape& s) { return s.hdr || s.nonLinear; }

// --- One frame's inputs ------------------------------------------------------------------------------------

// EyeInputs' states, by their FidelityFX values (upscale/EyeUpscaler.h). DLSS wants its inputs in
// NON_PIXEL_SHADER_RESOURCE and its output in UNORDERED_ACCESS, and leaves them so (guide 3.4).
inline constexpr uint32_t kStateComputeRead = 1u << 2;
inline constexpr uint32_t kStateUnorderedAccess = 1u << 1;

enum class BadInput : uint32_t { None = 0, Texture, State, Size, Jitter, Vectors, Exposure };
inline const char* BadInputText(BadInput b) {
    switch (b) {
        case BadInput::None: return "";
        case BadInput::Texture: return "the command list, colour, depth, motion vectors or output is missing";
        case BadInput::State: return "the inputs must be in NON_PIXEL_SHADER_RESOURCE and the output in UNORDERED_ACCESS";
        case BadInput::Size: return "the render size is outside what this mode takes, or not of the output's shape";
        case BadInput::Jitter: return "the jitter is not within half a render pixel";
        case BadInput::Vectors: return "the motion vectors' scale is not a number";
        case BadInput::Exposure: return "no exposure texture, and the features were made without auto exposure";
    }
    return "?";
}

struct InputLook {
    bool list = false, color = false, depth = false, motion = false, output = false, exposure = false;
    uint32_t inputState = kStateComputeRead, outputState = kStateUnorderedAccess;
    Size render, out;
    Jitter jitter;
    MvScale mvScale;
    bool autoExposure = true;
};
inline BadInput LookAtInputs(const InputLook& in, const Range& range) {
    if (!in.list || !in.color || !in.depth || !in.motion || !in.output) return BadInput::Texture;
    if (in.inputState != kStateComputeRead || in.outputState != kStateUnorderedAccess) return BadInput::State;
    if (!Within(range, in.render) || !SameAspect(in.render, in.out)) return BadInput::Size;
    auto half = [](float v) { return std::isfinite(v) && v >= -0.5f && v <= 0.5f; };  // guide 3.7
    if (!half(in.jitter.x) || !half(in.jitter.y)) return BadInput::Jitter;
    if (!std::isfinite(in.mvScale.x) || !std::isfinite(in.mvScale.y)) return BadInput::Vectors;
    if (!in.autoExposure && !in.exposure) return BadInput::Exposure;
    return BadInput::None;
}

// --- NGX's answers -------------------------------------------------------------------------------------------

inline constexpr uint32_t kNgxSuccess = 1;
inline constexpr uint32_t kNgxFail = 0xBAD00000u;
inline constexpr uint32_t kNgxNotSupported = kNgxFail | 1;
inline constexpr uint32_t kNgxPlatformError = kNgxFail | 2;
inline constexpr uint32_t kNgxInvalidParameter = kNgxFail | 5;
inline constexpr uint32_t kNgxNotInitialized = kNgxFail | 7;
inline constexpr uint32_t kNgxMissingInput = kNgxFail | 10;
inline constexpr uint32_t kNgxUnableToInitializeFeature = kNgxFail | 11;
inline constexpr uint32_t kNgxOutOfDate = kNgxFail | 12;
inline constexpr uint32_t kNgxOutOfGpuMemory = kNgxFail | 13;
inline constexpr uint32_t kNgxUnableToWrite = kNgxFail | 15;
inline constexpr uint32_t kNgxDenied = kNgxFail | 17;
inline constexpr uint32_t kNgxThrew = 0xBADFFFFFu;  // ours: the call into the add-on threw or crashed (upscale/DlssLoad.h)

inline bool Failed(uint32_t result) { return result != kNgxSuccess; }

inline const char* ResultName(uint32_t r) {
    switch (r) {
        case kNgxSuccess: return "success";
        case kNgxFail: return "failed";
        case kNgxNotSupported: return "feature not supported";
        case kNgxPlatformError: return "platform error";
        case kNgxInvalidParameter: return "invalid parameter";
        case kNgxNotInitialized: return "not initialised";
        case kNgxMissingInput: return "missing input";
        case kNgxUnableToInitializeFeature: return "unable to initialise the feature";
        case kNgxOutOfDate: return "out of date";
        case kNgxOutOfGpuMemory: return "out of GPU memory";
        case kNgxUnableToWrite: return "unable to write to its folder";
        case kNgxDenied: return "denied";
        case kNgxThrew: return "it crashed inside";
    }
    return "another code";
}

// NVSDK_NGX_Feature_Support_Result, bits.
inline constexpr uint32_t kSupportCheckNotPresent = 1;
inline constexpr uint32_t kSupportDriver = 2;
inline constexpr uint32_t kSupportAdapter = 4;
inline constexpr uint32_t kSupportSystem = 8;
inline constexpr uint32_t kSupportNotImplemented = 16;

// --- Is it available, and if not, why ------------------------------------------------------------------------

inline constexpr uint32_t kVendorNvidia = 0x10DE;

enum class Why : uint32_t {
    Ready = 0,
    NotStarted,    // `dlss` was not in the file at the start, or there is no headset session
    AddonMissing,  // rubiconvr_dlss.dll is not beside the mod
    AddonBad,      // it is, and is of another version, not the right file, or did not load
    NoAdapter,     // the headset device's graphics card could not be found
    NotNvidia,
    FileMissing,   // nvngx_dlss.dll is not beside the mod
    FileNotTheirs, // it is there without NVIDIA's valid signature
    NoFolder,      // no folder NGX may write to
    CardOld,       // an NVIDIA card without DLSS (not RTX)
    DriverOld,
    SystemOld,     // Windows
    FileNotFound,  // NGX itself did not find or load the DLL
    Denied,
    Refused,       // anything else NGX said no with
};

// Everything asked so far. Filled step by step; Judge says no at the first thing that is known to be wrong.
struct Facts {
    bool adapter = false;
    uint32_t vendor = 0;
    bool addon = false, addonGood = false;  // our own part, with NVIDIA's library in it (upscale/DlssLoad.h)
    std::string addonWhy;
    bool file = false, fileTheirs = false;
    bool folder = false;
    // NVSDK_NGX_D3D12_GetFeatureRequirements, asked before NGX is started.
    bool asked = false;
    uint32_t askResult = kNgxSuccess;
    uint32_t support = 0;
    std::string leastSystem;  // "10.0.10240"
    // NVSDK_NGX_D3D12_Init_with_ProjectID.
    bool inited = false;
    uint32_t initResult = kNgxSuccess;
    // The capability parameters (guide 5.2.6).
    bool caps = false;
    uint32_t capsResult = kNgxSuccess;
    bool needsDriver = false;
    uint32_t driverMajor = 0, driverMinor = 0;
    bool available = false;
    uint32_t featureResult = kNgxSuccess;
};

// One of NGX's codes as a reason.
inline Why WhyOf(uint32_t result) {
    switch (result) {
        case kNgxOutOfDate: return Why::DriverOld;
        case kNgxDenied: return Why::Denied;
        case kNgxNotSupported: return Why::CardOld;
        case kNgxUnableToInitializeFeature: return Why::FileNotFound;
        case kNgxUnableToWrite: return Why::NoFolder;
        default: return Why::Refused;
    }
}

inline Why Judge(const Facts& f) {
    if (!f.adapter) return Why::NoAdapter;
    if (f.vendor != kVendorNvidia) return Why::NotNvidia;
    if (!f.addon) return Why::AddonMissing;
    if (!f.addonGood) return Why::AddonBad;
    if (!f.file) return Why::FileMissing;
    if (!f.fileTheirs) return Why::FileNotTheirs;
    if (!f.folder) return Why::NoFolder;
    if (f.asked && !Failed(f.askResult)) {
        // An answer NGX could not give ("check not present") is no refusal: the start below says it then.
        if (f.support & kSupportAdapter) return Why::CardOld;
        if (f.support & kSupportDriver) return Why::DriverOld;
        if (f.support & kSupportSystem) return Why::SystemOld;
        if (f.support & kSupportNotImplemented) return Why::Refused;
    }
    if (f.inited && Failed(f.initResult)) return WhyOf(f.initResult);
    if (f.caps) {
        if (Failed(f.capsResult)) return WhyOf(f.capsResult);
        if (f.needsDriver) return Why::DriverOld;
        if (!f.available) return Failed(f.featureResult) ? WhyOf(f.featureResult) : Why::CardOld;
        if (Failed(f.featureResult)) return WhyOf(f.featureResult);
    }
    return f.inited && f.caps ? Why::Ready : Why::NotStarted;
}

// For the log: the reason in words, with what NGX said where that helps.
inline std::string WhyText(Why why, const Facts& f) {
    char b[256];
    auto code = [&](const char* what) {
        uint32_t r = kNgxSuccess;
        const char* at = "";
        if (f.caps && !Failed(f.capsResult) && Failed(f.featureResult)) r = f.featureResult, at = "the feature";
        else if (f.caps && Failed(f.capsResult)) r = f.capsResult, at = "its capabilities";
        else if (f.inited && Failed(f.initResult)) r = f.initResult, at = "its start";
        if (r == kNgxSuccess) snprintf(b, sizeof(b), "%s", what);
        else snprintf(b, sizeof(b), "%s (NGX at %s: 0x%08X, %s)", what, at, r, ResultName(r));
        return std::string(b);
    };
    switch (why) {
        case Why::Ready: return "available";
        case Why::NotStarted: return "not started: `dlss` must be in rubiconvr_upscale.txt when the game starts";
        case Why::AddonMissing: return "the DLSS add-on is not installed (rubiconvr_dlss.dll is not beside rubiconvr.asi)";
        case Why::AddonBad: return f.addonWhy.empty() ? "the DLSS add-on could not be used" : f.addonWhy;
        case Why::NoAdapter: return "the headset's graphics card could not be found";
        case Why::NotNvidia:
            snprintf(b, sizeof(b), "the graphics card is not NVIDIA's (vendor 0x%04X)", f.vendor);
            return b;
        case Why::FileMissing: return "nvngx_dlss.dll is not beside rubiconvr.asi";
        case Why::FileNotTheirs: return "nvngx_dlss.dll beside rubiconvr.asi has no valid signature of NVIDIA: not used";
        case Why::NoFolder: return code("there is no folder NGX can write to (%LOCALAPPDATA%\\RubiconVR\\ngx)");
        case Why::CardOld: return code("this NVIDIA card cannot do DLSS (it needs an RTX card)");
        case Why::DriverOld:
            if (f.needsDriver && f.driverMajor) {
                snprintf(b, sizeof(b), "NVIDIA's driver is too old: DLSS needs %u.%02u or newer", f.driverMajor, f.driverMinor);
                return b;
            }
            return code("NVIDIA's driver is too old: DLSS needs 512.15 or newer");
        case Why::SystemOld:
            snprintf(b, sizeof(b), "this Windows is too old for DLSS%s%s", f.leastSystem.empty() ? "" : ": it needs ",
                     f.leastSystem.c_str());
            return b;
        case Why::FileNotFound: return code("NGX did not find or could not load nvngx_dlss.dll");
        case Why::Denied: return code("NVIDIA's driver denied DLSS to this program");
        case Why::Refused: return code("NGX refused");
    }
    return "?";
}

}  // namespace rv::upscale::dlss
