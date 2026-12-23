#pragma once

// The game's render size from the headset's, with no Windows code so tests/launcher_selftest.cpp
// covers it: the player's percentage (launcher.ini "scale", default 100, steps of 10, 50..200) and
// the size the launcher writes into the game's GraphicsConfig.xml. The owner, 2026-12-21: "the
// launcher finds the resolution of the headset, and then we put the game up to the scale of that
// headset by a percentage ... 10% up, 10% down."
//
// M1 (the flat screen) shows one 16:9 image, so the game gets a 16:9 size whose width is the
// headset's per-eye width times the percentage. M2 (native stereo, docs/DESIGN.md 5b) renders per
// eye: RenderMode::PerEye gives the per-eye size times the percentage instead. With
// rubiconvr_render_size.txt (docs/RENDER-SIZE.md: the mod lets the game go above the monitor's
// size) RenderMode::FullHeight gives 16:9 at the eye's HEIGHT times the percentage (2688 x 2880 at
// 100%: 5120 x 2880), so the 16:9 image has the headset's vertical pixel count.

#include <cstdio>
#include <string>

namespace rv::res {

constexpr int kScaleDefault = 100;
constexpr int kScaleMin = 50;
constexpr int kScaleMax = 200;
constexpr int kScaleStep = 10;
// Below this the game's text is unreadable; above it no runtime offers a swapchain (OpenXR's
// "most" on a Quest 3 / Virtual Desktop is 16384).
constexpr int kMinWidth = 640;
constexpr int kMaxSide = 16384;

// Any number to the nearest step of 10 within 50..200.
inline int ClampScale(int percent) {
    if (percent < kScaleMin) return kScaleMin;
    if (percent > kScaleMax) return kScaleMax;
    return (percent + kScaleStep / 2) / kScaleStep * kScaleStep;
}

// The "-10%" / "+10%" buttons: steps = -1 or +1.
inline int StepScale(int percent, int steps) { return ClampScale(ClampScale(percent) + steps * kScaleStep); }

enum class RenderMode {
    FlatScreen,  // M1: one 16:9 image on the VR screen
    PerEye,      // M2: the game renders each eye at the headset's per-eye size
    FullHeight,  // 16:9 at the eye's height (render size switch: above the monitor's size)
};

struct Size {
    int width = 0;
    int height = 0;
    bool Valid() const { return width > 0 && height > 0; }
};

// To the nearest multiple of 8 (halves up), at least 8.
inline int RoundTo8(double value) {
    const int n = static_cast<int>(value / 8.0 + 0.5) * 8;
    return n < 8 ? 8 : n;
}

// The size the game renders at. Invalid ({0, 0}) when the headset's size is unknown.
// FlatScreen: width = eye width x percent, height = width x 9/16, each to a multiple of 8 (16:9
// within 1%, a third of that above 2000 wide; the game's own list is 16:9 and an arbitrary window
// size is untested).
// PerEye: both sides x percent, to multiples of 8.
// FullHeight: height = eye height x percent, width = height x 16/9, each to a multiple of 8; both
// shrunk together when the width passes the largest side.
inline Size ChooseGameResolution(int eyeWidth, int eyeHeight, int percent, RenderMode mode) {
    if (eyeWidth <= 0 || eyeHeight <= 0) return {};
    const double scale = ClampScale(percent) / 100.0;
    Size out;
    if (mode == RenderMode::FlatScreen) {
        double width = eyeWidth * scale;
        if (width < kMinWidth) width = kMinWidth;
        if (width > kMaxSide) width = kMaxSide;
        out.width = RoundTo8(width);
        out.height = RoundTo8(out.width * 9.0 / 16.0);
    } else if (mode == RenderMode::FullHeight) {
        double height = eyeHeight * scale;
        if (height < kMinWidth * 9.0 / 16.0) height = kMinWidth * 9.0 / 16.0;
        if (height * 16.0 / 9.0 > kMaxSide) height = kMaxSide * 9.0 / 16.0;
        out.height = RoundTo8(height);
        out.width = RoundTo8(out.height * 16.0 / 9.0);
        if (out.width > kMaxSide) out.width = kMaxSide;
    } else {
        double width = eyeWidth * scale, height = eyeHeight * scale;
        // Keep the eye's shape when a side hits a limit.
        const double big = width > height ? width : height;
        if (big > kMaxSide) width *= kMaxSide / big, height *= kMaxSide / big;
        out.width = RoundTo8(width);
        out.height = RoundTo8(height);
    }
    return out;
}

// For the window and the dry run: "Resolution 2688 x 2880 × 100% = 2688 x 1512 (16:9 for the
// flat screen)".
inline std::wstring ResolutionLine(int eyeWidth, int eyeHeight, int percent, RenderMode mode) {
    const Size game = ChooseGameResolution(eyeWidth, eyeHeight, percent, mode);
    wchar_t text[160];
    std::swprintf(text, 160, L"Resolution %d x %d \u00D7 %d%% = %d x %d (%ls)", eyeWidth, eyeHeight,
                  ClampScale(percent), game.width, game.height,
                  mode == RenderMode::FlatScreen   ? L"16:9 for the flat screen"
                  : mode == RenderMode::FullHeight ? L"16:9 at the eye's height, above the monitor's size"
                                                   : L"per eye");
    return text;
}

}  // namespace rv::res
