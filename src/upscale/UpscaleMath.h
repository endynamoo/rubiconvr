#pragma once

// FSR per eye, the pure parts (docs/UPSCALE.md; DESIGN.md 5d): the quality presets and the render size
// for an eye, the jitter sequence and its projection offset, the near/far FSR wants for reversed-Z, the
// motion-vector scale, the creation flags, each eye's reset and frame-time rules, and picking the FSR 4
// provider. No Windows, D3D or FidelityFX code: tests/upscale_math_selftest.cpp.
//
// The numbers are FSR 3.1's, from AMD's FidelityFX SDK v1.1.4 (MIT): the ratios per preset and the
// render size (ffx_fsr3upscaler.cpp ffxFsr3UpscalerGetRenderResolutionFromQualityMode: display / ratio,
// truncated), the phase count (ffxFsr3UpscalerGetJitterPhaseCount: 8 x (display / render)^2, truncated),
// the offsets (ffxFsr3UpscalerGetJitterOffset: Halton(2, 3) at (index mod count) + 1, minus 0.5), the
// projection offset (docs/techniques/super-resolution-upscaler.md "Camera jitter": 2 x / width,
// -2 y / height) and the near/far for inverted, infinite depth (the SDK's fsrapi sample: near FLT_MAX,
// far the near plane; the upscaler's debug checks warn otherwise). Written here from those facts.
//
// The reset and frame-time rules port Genkō: Fallen Tsushima's FSR per eye (endynamoo/tsushimavr, MIT,
// same author), src/render/Upscale.h EyeRouter at test/beta 088f0ed6b, headset-verified there with
// native stereo and FSR 4 (v0.3.3): a fresh history at an eye's first dispatch, after a cut, after more
// than 250 ms without one, or when its motion vectors did not point at its own last image; a frame time
// under 1 ms (or not a number) replaced by the time since that eye's last dispatch, 1..100 ms.
//
// Matrices follow src/xr/StereoMath.h: m[row][col], column vectors (clip = M * view).

#include <cfloat>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace rv::upscale {

inline constexpr int kEyes = 2;

// The FidelityFX values (FfxApiUpscaleQualityMode), so a preset is passed to the API as it is.
enum class Preset : uint32_t {
    NativeAA = 0,
    Quality = 1,
    Balanced = 2,
    Performance = 3,
    UltraPerformance = 4,
};

inline float Ratio(Preset p) {
    switch (p) {
        case Preset::NativeAA: return 1.0f;
        case Preset::Quality: return 1.5f;
        case Preset::Balanced: return 1.7f;
        case Preset::Performance: return 2.0f;
        case Preset::UltraPerformance: return 3.0f;
    }
    return 1.0f;
}

inline const char* PresetName(Preset p) {
    switch (p) {
        case Preset::NativeAA: return "native AA";
        case Preset::Quality: return "Quality";
        case Preset::Balanced: return "Balanced";
        case Preset::Performance: return "Performance";
        case Preset::UltraPerformance: return "Ultra Performance";
    }
    return "?";
}

// One word, as a settings file would say it ("native", "quality", "balanced", "performance", "ultra").
inline bool ParsePreset(std::string_view word, Preset& out) {
    auto is = [&](std::string_view w) {
        if (word.size() != w.size()) return false;
        for (size_t i = 0; i < w.size(); ++i) {
            char c = word[i];
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            if (c != w[i]) return false;
        }
        return true;
    };
    if (is("native") || is("nativeaa")) out = Preset::NativeAA;
    else if (is("quality")) out = Preset::Quality;
    else if (is("balanced")) out = Preset::Balanced;
    else if (is("performance")) out = Preset::Performance;
    else if (is("ultra")) out = Preset::UltraPerformance;
    else return false;
    return true;
}

struct Size {
    uint32_t w = 0;
    uint32_t h = 0;
};
inline bool operator==(Size a, Size b) { return a.w == b.w && a.h == b.h; }

// The largest texture side D3D12 allows; FSR's contexts are made within it.
inline constexpr uint32_t kMaxSide = 16384;
// The least render side worth upscaling from (a smaller one is a setup error, not a picture).
inline constexpr uint32_t kMinSide = 64;

inline bool UsableEye(Size eye) {
    return eye.w >= kMinSide && eye.h >= kMinSide && eye.w <= kMaxSide && eye.h <= kMaxSide;
}

// The render size for an eye at a preset: FSR's own (display / ratio, truncated). Quest 3 at Virtual
// Desktop Ultra, 2688 x 2880 at Quality: 1792 x 1920 (Genkō's log, 2026-12-15).
inline Size RenderSize(Size eye, Preset p) {
    const float r = Ratio(p);
    return {static_cast<uint32_t>(static_cast<float>(eye.w) / r), static_cast<uint32_t>(static_cast<float>(eye.h) / r)};
}

// --- Jitter ------------------------------------------------------------------------------------

// FSR's sequence length for a render width and display width: 8 x (display / render)^2, truncated
// (Quality 18, Balanced 23, Performance 32, native AA 8). At least 1.
inline int32_t JitterPhaseCount(uint32_t renderW, uint32_t displayW) {
    if (renderW == 0 || displayW == 0) return 1;
    const float ratio = static_cast<float>(displayW) / static_cast<float>(renderW);
    const int32_t n = static_cast<int32_t>(8.0f * ratio * ratio);
    return n < 1 ? 1 : n;
}

inline float Halton(int32_t index, int32_t base) {
    float f = 1.0f, result = 0.0f;
    for (int32_t i = index; i > 0; i /= base) {
        f /= static_cast<float>(base);
        result += f * static_cast<float>(i % base);
    }
    return result;
}

// In render pixels, each in [-0.5, 0.5).
struct Jitter {
    float x = 0.0f;
    float y = 0.0f;
};

// The offset for a frame index (any non-negative count; it wraps by the phase count). Never (0, 0):
// the sequence starts at Halton index 1.
inline Jitter JitterOffset(int64_t index, int32_t phaseCount) {
    if (phaseCount < 1) phaseCount = 1;
    if (index < 0) index = 0;
    const int32_t i = static_cast<int32_t>(index % phaseCount) + 1;
    return {Halton(i, 2) - 0.5f, Halton(i, 3) - 0.5f};
}

// The jitter as a translation in NDC, for the eye's projection: x right, y up (pixels count down).
struct NdcOffset {
    float x = 0.0f;
    float y = 0.0f;
};
inline NdcOffset ProjectionJitter(Jitter j, Size render) {
    if (render.w == 0 || render.h == 0) return {};
    return {2.0f * j.x / static_cast<float>(render.w), -2.0f * j.y / static_cast<float>(render.h)};
}

// Adds the offset to a projection (column vectors, clip = M * view): clip.x += o.x * clip.w, so the
// whole image moves by o in NDC at every depth. For an off-axis projection (row 3 = 0 0 -1 0) that is
// m[0][2] -= o.x, m[1][2] -= o.y.
inline void ApplyJitter(float m[4][4], NdcOffset o) {
    for (int c = 0; c < 4; ++c) {
        m[0][c] += o.x * m[3][c];
        m[1][c] += o.y * m[3][c];
    }
}

// --- What the dispatch is told ---------------------------------------------------------------

// The near and far FSR wants. Reversed-Z with an infinite far (the eye's projection, near 0.1 m): near
// FLT_MAX, far the near plane, as the SDK's sample sends it. Otherwise the planes as they are.
struct Planes {
    float cameraNear = 0.0f;
    float cameraFar = 0.0f;
};
inline Planes DispatchPlanes(float nearM, float farM, bool reversed, bool infinite) {
    if (reversed && infinite) return {FLT_MAX, nearM};
    if (reversed) return {farM, nearM};
    if (infinite) return {nearM, FLT_MAX};
    return {nearM, farM};
}

// Where the game's motion vectors live, and which way they point. FSR wants render pixels, from the
// current pixel to where it was in the last frame (previous minus current).
enum class MvSpace : uint32_t {
    Pixels = 0,  // render pixels, y down
    Uv = 1,      // 0..1 across the image, y down
    Ndc = 2,     // -1..1 across the image, y up
};
struct MvScale {
    float x = 0.0f;
    float y = 0.0f;
};
inline MvScale MotionVectorScale(Size render, MvSpace space, bool currentMinusPrevious) {
    float x = 1.0f, y = 1.0f;
    if (space == MvSpace::Uv) {
        x = static_cast<float>(render.w);
        y = static_cast<float>(render.h);
    } else if (space == MvSpace::Ndc) {
        x = 0.5f * static_cast<float>(render.w);
        y = -0.5f * static_cast<float>(render.h);
    }
    if (currentMinusPrevious) {
        x = -x;
        y = -y;
    }
    return {x, y};
}

// The creation flags (FfxApiCreateContextUpscaleFlags), by name.
inline constexpr uint32_t kFlagHdr = 1u << 0;
inline constexpr uint32_t kFlagDisplayMotionVectors = 1u << 1;
inline constexpr uint32_t kFlagMvJitterCancel = 1u << 2;
inline constexpr uint32_t kFlagDepthInverted = 1u << 3;
inline constexpr uint32_t kFlagDepthInfinite = 1u << 4;
inline constexpr uint32_t kFlagAutoExposure = 1u << 5;
inline constexpr uint32_t kFlagDynamicResolution = 1u << 6;
inline constexpr uint32_t kFlagDebugChecking = 1u << 7;
inline constexpr uint32_t kFlagNonLinear = 1u << 8;  // FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE (SDK 1.1.4)

// The dispatch flags (FfxApiDispatchFsrUpscaleFlags): the colour is perceptual sRGB or PQ.
inline constexpr uint32_t kDispatchNonLinearSrgb = 1u << 1;
inline constexpr uint32_t kDispatchNonLinearPq = 1u << 2;

struct InputShape {
    bool hdr = true;              // AC6's colour before tone mapping (to confirm live)
    bool reversedZ = true;        // AC6's depth: reversed-Z (NATIVE-STEREO-RESEARCH 1, clear 0)
    bool infiniteFar = true;      // our eye projection (StereoMath ProjectionReversedZ, far 0)
    bool mvJitterIncluded = false;  // the game's vectors carry the jitter (FSR cancels it)
    bool autoExposure = true;     // no exposure texture from the game yet
    bool dynamicResolution = false;
    bool debugChecking = false;   // AMD's API checks, messages to the log (tests, never shipped on)
    bool nonLinear = false;       // the colour is perceptual (a finished, tone-mapped image: the stereo path's)
};
inline uint32_t CreateFlags(const InputShape& s) {
    uint32_t f = 0;
    if (s.hdr) f |= kFlagHdr;
    if (s.mvJitterIncluded) f |= kFlagMvJitterCancel;
    if (s.reversedZ) f |= kFlagDepthInverted;
    if (s.infiniteFar) f |= kFlagDepthInfinite;
    if (s.autoExposure) f |= kFlagAutoExposure;
    if (s.dynamicResolution) f |= kFlagDynamicResolution;
    if (s.debugChecking) f |= kFlagDebugChecking;
    if (s.nonLinear) f |= kFlagNonLinear;
    return f;
}

// --- Reset and frame time per eye (Genkō's EyeRouter rules) ------------------------------------

inline constexpr uint64_t kStaleMs = 250;      // no dispatch for this long: the eye's history is stale
inline constexpr float kFirstFrameMs = 11.1f;  // an eye's first dispatch: one 90 Hz frame
inline constexpr float kLeastFrameMs = 1.0f;
inline constexpr float kMostFrameMs = 100.0f;
// A jump of the eye's camera between two of its dispatches that is a cut, not motion: assault boost is
// about 1.2 m a frame at 90 Hz, a fast head turn under 10 degrees.
inline constexpr float kJumpM = 25.0f;
inline constexpr float kJumpDeg = 60.0f;

struct EyeFrameIn {
    bool gameReset = false;  // the game asked for a fresh history (its TAA's first-frame path, a cut)
    bool ownPrevious = true; // the eye's motion vectors point at its own last image
    float gameFrameMs = 0.0f;  // the frame time the game's own pass used (0: unknown)
    float movedM = 0.0f;     // how far the eye's camera moved since its last dispatch
    float turnedDeg = 0.0f;  // how far it turned
    uint64_t nowMs = 0;
};

enum ResetWhy : uint32_t {
    kResetNone = 0,
    kResetGame = 1u << 0,
    kResetFirst = 1u << 1,
    kResetStale = 1u << 2,
    kResetNotOwn = 1u << 3,
    kResetJump = 1u << 4,
};

struct EyeFrame {
    bool reset = false;
    uint32_t why = kResetNone;
    float frameMs = kFirstFrameMs;
    bool frameByUs = false;  // the game's frame time was unusable: ours instead
};

// One eye's clock: call Next once per dispatch of that eye. Fresh() after its context is made again.
struct EyeClock {
    uint64_t lastMs = 0;
    bool fresh = true;

    void Fresh() {
        fresh = true;
        lastMs = 0;
    }

    EyeFrame Next(const EyeFrameIn& in) {
        EyeFrame r;
        const bool stale = lastMs != 0 && in.nowMs - lastMs > kStaleMs;
        if (in.gameReset) r.why |= kResetGame;
        if (fresh) r.why |= kResetFirst;
        if (stale) r.why |= kResetStale;
        if (!in.ownPrevious) r.why |= kResetNotOwn;
        if (in.movedM > kJumpM || in.turnedDeg > kJumpDeg) r.why |= kResetJump;
        r.reset = r.why != kResetNone;
        const bool frameOk = std::isfinite(in.gameFrameMs) && in.gameFrameMs >= kLeastFrameMs && in.gameFrameMs <= 1000.0f;
        if (frameOk) {
            r.frameMs = in.gameFrameMs;
        } else {
            r.frameByUs = true;
            if (lastMs != 0 && !stale && in.nowMs >= lastMs) {
                float ms = static_cast<float>(in.nowMs - lastMs);
                r.frameMs = ms < kLeastFrameMs ? kLeastFrameMs : (ms > kMostFrameMs ? kMostFrameMs : ms);
            } else {
                r.frameMs = kFirstFrameMs;
            }
        }
        fresh = false;
        lastMs = in.nowMs;
        return r;
    }
};

// --- Providers -------------------------------------------------------------------------------

// The FSR 4 provider among the DLL's (names "4.x.y"; Genkō: "4.1.2" from AMD's driver on an RX 9000),
// or -1 for none: the DLL's default then. Port of Genkō's FrameGenPolicy.h PickFsr4 (088f0ed6b).
inline int PickFsr4(const char* const* names, uint64_t count) {
    if (!names) return -1;
    for (uint64_t i = 0; i < count; ++i) {
        if (names[i] && names[i][0] == '4' && (names[i][1] == '.' || names[i][1] == 0)) return static_cast<int>(i);
    }
    return -1;
}

}  // namespace rv::upscale
