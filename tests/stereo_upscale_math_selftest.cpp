// Each eye's image upscaled on its way to the headset, the pure parts (src/upscale/StereoUpscaleMath.h): the
// switch file, the part of the game's image each eye keeps and the size it is drawn at, both eyes at one
// size, the held size, RCAS's sharpness, the passes' constants and the formats. Run:
//   build\bin\stereo_upscale_math_selftest.exe
// The headset numbers are the Quest 3 on Virtual Desktop (NATIVE-STEREO-RESEARCH run8: the left eye 54 deg
// out, 40 in, 44 up, 55 down; 2688 x 2880 an eye); the images the game's own (2560 x 1440, and 3840 x 2160
// with the render-size switch) with `fit cover` and `fit width` (xr/EyeFrustum.h, render/CamWrite.cpp).
#include <cmath>
#include <cstdio>

#include "upscale/CalmMath.h"
#include "upscale/EdgesMath.h"
#include "upscale/StereoUpscaleMath.h"
#include "xr/EyeFrustum.h"

using namespace rv::upscale;
using rv::stereo::Fov;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(double a, double b, double eps) { return std::fabs(a - b) <= eps; }
constexpr float kDeg = 3.14159265358979f / 180.0f;

Fov Deg(float l, float r, float u, float d) { return {l * kDeg, r * kDeg, u * kDeg, d * kDeg}; }


// The symmetric frustum the game draws for both eyes (CamWrite PrepareStereo): `cover` the eyes' height at
// 16:9, or `width`: the eyes' width at 16:9.
Fov GameImage(const Fov& l, const Fov& r, bool fitWidth) {
    rv::stereo::RenderFrustum f = rv::stereo::Covering(l, r, 0.0f);
    if (fitWidth) f.tanV = f.tanH / (16.0f / 9.0f);
    return rv::stereo::ImageFov(f, false, 16.0f / 9.0f);
}
}  // namespace

int main() {
    // --- The switch file ---
    {
        EyeOutParse p = ParseEyeOut("");
        Check(p.settings.mode == EyeMode::Off && p.errors.empty(), "an empty file: off, no errors");
        Check(p.settings.sharpness == kDefaultSharpness && p.settings.crop && p.settings.marginDeg == kDefaultMarginDeg &&
                  p.settings.outW == 0 && p.settings.dll.empty(),
              "defaults: sharpness 0.5, crop on, margin 5, the headset's size, AMD's DLL");
        p = ParseEyeOut("spatial\n");
        Check(p.settings.mode == EyeMode::Spatial && p.errors.empty(), "spatial");
        p = ParseEyeOut("# FSR per eye\r\nfsr\r\nsharpness 0.8   # crisp\r\nout 3000x3200\r\ncrop off\r\nmargin 10\r\ndll my_ffx-4.dll\r\n");
        Check(p.settings.mode == EyeMode::Fsr && Near(p.settings.sharpness, 0.8, 1e-6) && p.settings.outW == 3000 &&
                  p.settings.outH == 3200 && !p.settings.crop && Near(p.settings.marginDeg, 10, 1e-6) &&
                  p.settings.dll == "my_ffx-4.dll" && p.errors.empty() && p.notes.size() == 6,
              "every word, CRLF lines and comments");
        Check(p.settings.edges == Edges::Smaa, "a file from before the word: the edges are smoothed");
        Check(p.settings.calm == 0 && p.settings.soften == 0 && p.settings.steady == 0 && p.settings.farM == kDefaultFarM &&
                  !p.settings.depthProbe,
              "calmer lines: off unless asked for");
        p = ParseEyeOut("spatial\ncalm 0.5\nsoften 1\nsteady 0.85\nfar 60\ndepth probe\n");
        Check(Near(p.settings.calm, 0.5, 1e-6) && Near(p.settings.soften, 1, 1e-6) && Near(p.settings.steady, 0.85, 1e-6) &&
                  Near(p.settings.farM, 60, 1e-6) && p.settings.depthProbe && p.errors.empty() && p.notes.size() == 6,
              "calm, soften, steady, far and depth probe");
        Check(!p.settings.temporal && !p.settings.temporalJitter && !p.settings.temporalMask && !p.settings.temporalProbe,
              "each eye's own history: off unless the file says so");
        p = ParseEyeOut("fsr\ntemporal on\njitter on\nmask off\ntemporal probe\n");
        Check(p.settings.temporal && p.settings.temporalJitter && !p.settings.temporalMask && p.settings.temporalProbe && p.errors.empty() &&
                  p.notes.size() == 5,
              "temporal on, jitter on, mask off, temporal probe");
        p = ParseEyeOut("spatial\nsharpness 1\nedges smaa\nfsr\nfsr_mode balanced\n");
        Check(p.errors.empty() && p.settings.mode == EyeMode::Fsr && p.settings.fsrMode == FsrMode::Balanced && p.settings.temporal &&
                  p.settings.temporalJitter == kJitterByItself,
              "what ships, with the launcher's two lines under it: `fsr` brings each eye's own history with it");
        Check(!ParseEyeOut("fsr\ntemporal off\n").settings.temporal && !ParseEyeOut("fsr\nspatial\n").settings.temporal &&
                  ParseEyeOut("fsr\n").settings.fsrMode == FsrMode::Auto && ParseEyeOut("fsr_mode dlaa\nfsr_mode\n").errors.size() == 2,
              "... unless the file says no; no mode: auto; a mode that is none is named and ignored");
        Check(HistorySharpness(ParseEyeOut("fsr\nsharpness 1\n").settings) == 0.5f && HistorySharpness(ParseEyeOut("fsr\nsharpness 0\n").settings) == 0.0f &&
                  HistorySharpness(ParseEyeOut("history_sharpness 0.9\nfsr\nsharpness 0\n").settings) == 0.9f &&
                  ParseEyeOut("history_sharpness 2\n").errors.size() == 1,
              "a picture with its history gets half the sharpening, or what the file says");
        p = ParseEyeOut("temporal\njitter probe\nmask maybe\ntemporal on on\n");
        Check(p.errors.size() == 4 && !p.settings.temporal && !p.settings.temporalProbe, "... and what is not one of them is named and ignored");
        p = ParseEyeOut("calm 2\nsoften x\nsteady 0.96\nfar 5\ndepth on\n");
        Check(p.errors.size() == 5 && p.settings.calm == 0 && p.settings.soften == 0 && p.settings.steady == 0,
              "out of range or not a number: an error each, nothing changed");
        p = ParseEyeOut("spatial\nedges smaa\n");
        Check(p.settings.edges == Edges::Smaa && p.settings.edgeStep == kDefaultEdgeStep && p.errors.empty() && p.notes.back() == "edges smaa",
              "edges smaa");
        p = ParseEyeOut("fsr\nEdges SMAA 0.1  # fewer\n");
        Check(p.settings.edges == Edges::Smaa && Near(p.settings.edgeStep, 0.1, 1e-6) && p.errors.empty() && p.notes.back() == "edges smaa 0.1",
              "edges smaa with its smallest step");
        p = ParseEyeOut("edges smaa 0.2\nedges off\n");
        Check(p.settings.edges == Edges::Off && p.errors.empty() && ParseEyeOut("edges off\nedges smaa\n").settings.edges == Edges::Smaa,
              "the last word on the edges wins, as for the launcher's choice under a file");
        p = ParseEyeOut("edges\nedges on\nedges smaa 0\nedges smaa 0.6\nedges smaa x\nedges smaa 0.1 2\nedges off 1\n");
        Check(p.errors.size() == 7 && p.settings.edges == EyeOutSettings{}.edges && p.settings.edgeStep == kDefaultEdgeStep,
              "seven wrong lines on the edges: seven errors, nothing changed");
        p = ParseEyeOut("OUT 2688X2880\nSpatial\n");
        Check(p.settings.outW == 2688 && p.settings.outH == 2880 && p.settings.mode == EyeMode::Spatial,
              "words and sizes in any case");
        p = ParseEyeOut("out 3000x3000\nout headset\n");
        Check(p.settings.outW == 0 && p.settings.outH == 0, "out headset: back to the headset's size");
        p = ParseEyeOut("spatial\nfsr\noff\n");
        Check(p.settings.mode == EyeMode::Off, "the last mode wins");
        p = ParseEyeOut("sharpness 2\nsharpness -0.1\nsharpness x\nout 10x10\nout 3000\nout 20000x100\nout 3e3x2e3\n"
                        "margin 50\ncrop maybe\nspatial please\nbogus\n");
        Check(p.errors.size() == 11 && p.settings.sharpness == kDefaultSharpness && p.settings.outW == 0 &&
                  p.settings.marginDeg == kDefaultMarginDeg && p.settings.crop && p.settings.mode == EyeMode::Off,
              "eleven wrong lines: eleven errors, the defaults kept");
        Check(!p.errors.empty() && p.errors[0].rfind("line 1:", 0) == 0 && p.errors[10].rfind("line 11:", 0) == 0,
              "errors name their line");
        p = ParseEyeOut("dll ../amd_fidelityfx_dx12.dll\ndll C:\\x.dll\ndll evil.exe\ndll .dll\ndll a/b.dll\n");
        Check(p.errors.size() == 5 && p.settings.dll.empty(), "dll: no folders, no '..', only a .dll file name");
        p = ParseEyeOut("sharpness 0\nmargin 0\n");
        Check(p.settings.sharpness == 0.0f && p.settings.marginDeg == 0.0f && p.errors.empty(), "sharpness 0, margin 0");
    }

    // --- The kept part and its size: Quest 3, the game at 2560 x 1440, fit cover ---
    const Fov eyeL = Deg(-54, 40, 44, -55), eyeR = Deg(-40, 54, 44, -55);
    const uint32_t eyeW = 2688, eyeH = 2880;
    const Fov cover = GameImage(eyeL, eyeR, false);
    Check(Near(cover.angleUp / kDeg, 55.0, 0.01) && Near(cover.angleRight / kDeg, 68.5, 0.1),
          "fit cover at 16:9: the image is 137 x 110 degrees (the owner's measure)");
    EyeOutSettings s;
    s.mode = EyeMode::Spatial;
    s.marginDeg = 0.0f;
    EyePlan p = PlanEye(2560, 1440, cover, eyeL, eyeW, eyeH, s);
    // 504 image pixels per tangent; the eye's view is 2.2155 x 2.3938 tangents: about 1117 x 1207 pixels.
    Check(p.ok && p.cropped, "cover, margin 0: a plan, cropped");
    Check(p.srcW >= 1116 && p.srcW <= 1119 && p.srcH >= 1206 && p.srcH <= 1209,
          "the left eye keeps about 1117 x 1207 of 2560 x 1440 (what it sees of the image)");
    Check(p.srcY + p.srcH == 1440, "its view reaches the image's bottom edge (both 55 deg down)");
    Check(Near(p.outW, 2688, 5) && Near(p.outH, 2880, 5), "drawn at the headset's own size, 2688 x 2880 (within the snap to whole pixels)");
    Check(ScaleX(p) > 2.3 && ScaleX(p) < 2.5 && ScaleY(p) > 2.3 && ScaleY(p) < 2.5, "about 2.4x each side");
    Check(rv::stereo::Covers(p.fov, eyeL) && Near(p.fov.angleLeft, eyeL.angleLeft, 0.003) && Near(p.fov.angleRight, eyeL.angleRight, 0.003) &&
              Near(p.fov.angleUp, eyeL.angleUp, 0.003),
          "its angles: the eye's own, widened to whole pixels (under 0.2 deg)");
    {
        // The angles are exactly those pixels': back to pixels gives the same rectangle.
        const Tan4 I = TanOf(cover), K = TanOf(p.fov);
        const double sx = 2560 / (I.r - I.l), sy = 1440 / (I.u - I.d);
        Check(Near((K.l - I.l) * sx, p.srcX, 0.01) && Near((K.r - I.l) * sx, p.srcX + p.srcW, 0.01) &&
                  Near((I.u - K.u) * sy, p.srcY, 0.01) && Near((I.u - K.d) * sy, p.srcY + p.srcH, 0.01),
              "the submitted angles map back onto the kept pixels exactly (nothing shifts or stretches)");
    }
    EyePlan q = PlanEye(2560, 1440, cover, eyeR, eyeW, eyeH, s);
    Check(q.ok && Near(q.srcW, p.srcW, 1) && Near(q.srcH, p.srcH, 0) && Near(q.srcX, 2560 - p.srcX - p.srcW, 1),
          "the right eye: the mirror image of the left's part");
    EyePlan both[2] = {p, q};
    Check(UnifyOut(both) && both[0].outW == both[1].outW && both[0].outH == both[1].outH &&
              both[0].outW == (p.outW > q.outW ? p.outW : q.outW),
          "both eyes at one size: the larger of each side");

    // With the margin (5 deg): more of the image, the bottom still at the image's edge.
    s.marginDeg = 5.0f;
    EyePlan m = PlanEye(2560, 1440, cover, eyeL, eyeW, eyeH, s);
    Check(m.ok && m.srcW > p.srcW && m.srcH > p.srcH && rv::stereo::Covers(m.fov, Deg(-59, 45, 49, -55), 0.003f),
          "margin 5: 5 deg more each side, as far as the image goes");
    Check(Near(m.fov.angleDown, cover.angleDown, 1e-4) && m.outW > eyeW && m.outH > eyeH,
          "margin 5: below, the image's own edge; the size grows with the angles at the same density");
    {
        const double hx = eyeW / (std::tan(40 * kDeg) - std::tan(-54 * kDeg));
        const double kept = std::tan(m.fov.angleRight) - std::tan(m.fov.angleLeft);
        Check(Near(m.outW, kept * hx, 1.0), "the size: the headset's pixels per tangent times the kept tangents");
    }

    // crop off: the whole image at the headset's density.
    s.crop = false;
    s.marginDeg = 0.0f;
    EyePlan w = PlanEye(2560, 1440, cover, eyeL, eyeW, eyeH, s);
    Check(w.ok && !w.cropped && w.srcX == 0 && w.srcY == 0 && w.srcW == 2560 && w.srcH == 1440 &&
              Near(w.fov.angleRight, cover.angleRight, 1e-5) && Near(w.fov.angleDown, cover.angleDown, 1e-5),
          "crop off: the whole image, its own angles");
    Check(w.outW > 6000 && w.outW < 6300 && w.outH > 3300 && w.outH < 3600,
          "crop off: about 6200 x 3450 to reach the headset's density over 137 x 110 deg");
    s.crop = true;

    // --- The edges pass's area: the kept part and a border of real pixels ---
    {
        EyePlan e;
        e.ok = true;
        e.imgW = 2560;
        e.imgH = 1440;
        e.srcX = 438;
        e.srcW = 2082;
        e.srcH = 1440;
        EdgeArea a = EdgeAreaOf(e);
        Check(a.x == 438 - kEdgeBorder && a.w == 2560 - a.x && a.y == 0 && a.h == 1440, "the edges' area: the border inside the image, none outside it");
        const EyePlan on = OnArea(e, a);
        Check(on.srcX == kEdgeBorder && on.srcY == 0 && on.srcW == 2082 && on.srcH == 1440 && on.imgW == a.w && on.imgH == 1440,
              "the kept part lies behind the border in the result");
        const SpatialConstants whole = MakeConstants(e, 1, false), part = MakeConstants(on, 1, false);
        double sx = 0, sy = 0, px = 0, py = 0;
        SourcePoint(whole, 700, 300, &sx, &sy);
        SourcePoint(part, 700, 300, &px, &py);
        Check(Near(sx - a.x, px, 1e-3) && Near(sy, py, 1e-3), "the upscale reads the same place out of it");
        const EdgesConstants k = MakeEdges(e, a, 0.05f, false, 2240, 1472);
        Check(k.corner[0] == static_cast<int32_t>(a.x) && k.corner[1] == 0 && k.last[0] == 2559 && k.last[1] == 1439 && k.metrics[2] == 2240 &&
                  Near(k.metrics[1] * 1472, 1, 1e-6) && k.flags == 0 && MakeEdges(e, a, 0.05f, true, 2240, 1472).flags == kEdgesLinear,
              "the pass's constants");
        calm::CalmConstants c;
        calm::ReadFrom(&c, on);
        Check(c.corner[0] == static_cast<int32_t>(kEdgeBorder) && c.srcMax[0] == static_cast<int32_t>(a.w) - 1 && c.srcMax[1] == 1439,
              "the calm pass reads it there too");
        e.srcX = 0;
        e.srcY = 100;
        e.srcW = 2560;
        e.srcH = 1300;
        a = EdgeAreaOf(e);
        Check(a.x == 0 && a.w == 2560 && a.y == 100 - kEdgeBorder && a.y + a.h == 1440, "a kept part as wide as the image");
    }

    // --- 4K, fit width: the image is denser than the headset: no downscale ---
    const Fov width = GameImage(eyeL, eyeR, true);
    Check(Near(width.angleRight / kDeg, 54.0, 0.01) && width.angleUp < 40 * kDeg, "fit width: 108 deg wide, the top and bottom cut");
    EyePlan f = PlanEye(3840, 2160, width, eyeL, eyeW, eyeH, s);
    Check(f.ok && f.srcX == 0 && f.srcY == 0 && f.srcH == 2160 && f.srcW > 3000 && f.srcW < 3200,
          "fit width 4K: the eye keeps the image's full height and its own width (about 3090 of 3840)");
    Check(f.outW == f.srcW && f.outH == f.srcH && ScaleX(f) == 1.0,
          "fit width 4K: denser than the headset (27 vs 21 px/deg): drawn 1:1, never scaled down");
    Check(Near(f.fov.angleUp, width.angleUp, 1e-5) && Near(f.fov.angleDown, width.angleDown, 1e-5),
          "fit width: up and down, the image's own (cut) edges");

    // --- The `out` size ---
    s.outW = 3000;
    s.outH = 3200;
    EyePlan o = PlanEye(2560, 1440, cover, eyeL, eyeW, eyeH, s);
    Check(o.ok && Near(o.outW, 3000, 5) && Near(o.outH, 3200, 5), "out 3000x3200: the eye's whole view at that size");
    s.outW = s.outH = 16384;
    s.crop = false;
    o = PlanEye(2560, 1440, cover, eyeL, eyeW, eyeH, s);
    Check(o.ok && o.outW == kOutMaxSide && o.outH <= kOutMaxSide, "never past 16384 a side");
    s.outW = s.outH = 0;
    s.crop = true;

    // --- What is refused ---
    Check(!PlanEye(0, 1440, cover, eyeL, eyeW, eyeH, s).ok, "no image width: no plan");
    Check(!PlanEye(2560, 1440, Fov{}, eyeL, eyeW, eyeH, s).ok, "no image field of view: no plan");
    Check(!PlanEye(2560, 1440, cover, Fov{}, eyeW, eyeH, s).ok, "no headset field of view (untracked): no plan");
    Check(!PlanEye(2560, 1440, cover, eyeL, 0, 0, s).ok, "no per-eye size: no plan");
    Check(!PlanEye(2560, 1440, Deg(-60, 60, 90, -50), eyeL, eyeW, eyeH, s).ok, "a 90 deg edge: no plan");
    Fov nan = cover;
    nan.angleUp = std::nanf("");
    Check(!PlanEye(2560, 1440, nan, eyeL, eyeW, eyeH, s).ok, "a NaN angle: no plan");
    EyePlan apart = PlanEye(2560, 1440, Deg(-80, -70, 10, -10), eyeL, eyeW, eyeH, s);
    Check(apart.ok && !apart.cropped && apart.srcW == 2560, "an image outside the eye's view: the whole image, not cropped");
    EyePlan fail[2] = {p, EyePlan{}};
    Check(!UnifyOut(fail), "one eye without a plan: none for the pair");

    // --- The held size ---
    Check(CloseSize(2688, 2688) && CloseSize(2688, 2696) && CloseSize(2688, 2680) && !CloseSize(2688, 2720) &&
              !CloseSize(0, 2688),
          "close: within 1% (at least 8 pixels)");
    {
        EyePlan h[2] = {p, q};
        UnifyOut(h);
        const uint32_t was = h[0].outW;
        HoldOut(was + 3, h[0].outH - 2, h);
        Check(h[0].outW == was + 3 && h[1].outW == was + 3, "a size a few pixels off: the swapchains' size is kept");
        EyePlan g[2] = {p, q};
        UnifyOut(g);
        HoldOut(g[0].outW + 200, g[0].outH, g);
        Check(g[0].outW == (p.outW > q.outW ? p.outW : q.outW), "a size far off: the new one");
        EyePlan k[2] = {f, f};
        HoldOut(f.outW - 5, f.outH, k);
        Check(k[0].outW == f.outW, "never held below the kept part's own pixels");
    }

    // --- RCAS's sharpness ---
    Check(RcasSharp(0.0f) == 0.0f && RcasSharp(-1.0f) == 0.0f, "sharpness 0: no RCAS pass");
    Check(Near(RcasSharp(1.0f), 1.0, 1e-6) && Near(RcasStops(1.0f), 0.0, 1e-6), "sharpness 1: 0 stops, the most");
    Check(Near(RcasSharp(0.5f), 0.5, 1e-6) && Near(RcasSharp(0.25f), std::exp2(-1.5), 1e-6),
          "stops = 2 - 2 x sharpness (FSR's API), constant 2^-stops");
    Check(Near(RcasSharp(7.0f), 1.0, 1e-6), "past 1: the most");
    Check(Near(kRcasLimit, 0.1875, 1e-7), "the lobe's limit, 1/4 - 1/16");

    // --- The passes' constants ---
    {
        const SpatialConstants c = MakeConstants(p, 0.5f, true);
        Check(Near(c.srcScale[0], static_cast<double>(p.srcW) / p.outW, 1e-6) &&
                  Near(c.srcScale[1], static_cast<double>(p.srcH) / p.outH, 1e-6),
              "source pixels per output pixel");
        Check(c.srcOrigin[0] == static_cast<float>(p.srcX) && c.srcOrigin[1] == static_cast<float>(p.srcY) &&
                  c.srcMax[0] == 2559 && c.srcMax[1] == 1439 && c.outMax[0] == static_cast<int32_t>(p.outW) - 1 &&
                  c.outMax[1] == static_cast<int32_t>(p.outH) - 1,
              "the kept part's corner; taps clamp to the image's and the output's last pixels");
        Check(Near(c.sharp, 0.5, 1e-6) && c.flags == kPassSrgbOut && MakeConstants(p, 0.0f, false).flags == 0 &&
                  MakeConstants(p, 0.0f, false).sharp == 0.0f,
              "sharpness and the sRGB target bit");
        double x0, y0, x1, y1;
        SourcePoint(c, 0, 0, &x0, &y0);
        SourcePoint(c, p.outW - 1, p.outH - 1, &x1, &y1);
        Check(Near((x0 + x1) / 2, p.srcX + p.srcW / 2.0 - 0.5, 1e-3) && Near((y0 + y1) / 2, p.srcY + p.srcH / 2.0 - 0.5, 1e-3),
              "the output's centre samples the kept part's centre (no half-pixel shift)");
        Check(x0 > p.srcX - 0.5 && x0 < p.srcX && x1 < p.srcX + p.srcW - 0.5 && x1 > p.srcX + p.srcW - 1.0,
              "the first and last output pixels sample inside the kept part's first and last pixels");
        const SpatialConstants one = MakeConstants(f, 0.5f, false);
        double ax, ay;
        SourcePoint(one, 17, 5, &ax, &ay);
        Check(Near(ax, 17.0, 1e-4) && Near(ay, 5.0, 1e-4), "drawn 1:1: each output pixel samples its own source pixel");
    }

    // --- `fsr` on the eye images ---
    Check(CreateFlags(FinishedFrameShape(false)) == (kFlagNonLinear | kFlagDepthInverted | kFlagDepthInfinite | kFlagAutoExposure),
          "an 8/10-bit finished frame: non-linear colour, auto exposure (FSR 4.1.2 refuses dispatches without it), no HDR");
    Check(CreateFlags(FinishedFrameShape(true)) == (kFlagHdr | kFlagDepthInverted | kFlagDepthInfinite | kFlagAutoExposure),
          "a half-float frame: HDR (linear), auto exposure");
    Check(FinishedFrameDispatchFlags(false) == kDispatchNonLinearSrgb && FinishedFrameDispatchFlags(true) == 0,
          "the dispatch says sRGB for 8/10-bit images, nothing for half floats");

    // --- Formats ---
    Check(IntermediateFormat(kFmtRgba8Unorm) == kFmtRgb10a2Unorm && IntermediateFormat(kFmtBgra8Unorm) == kFmtRgb10a2Unorm &&
              IntermediateFormat(kFmtRgb10a2Unorm) == kFmtRgb10a2Unorm && IntermediateFormat(kFmtRgba16Float) == kFmtRgba16Float,
          "between the passes: 10 bits, or half floats for a float image");
    Check(SrgbTarget(kFmtRgba8Srgb) && SrgbTarget(kFmtBgra8Srgb) && !SrgbTarget(kFmtRgba8Unorm) && !SrgbTarget(kFmtRgb10a2Unorm),
          "an _SRGB swapchain: the shaders decode before writing");
    Check(UpscalableImage(kFmtRgba8Unorm) && UpscalableImage(kFmtBgra8Unorm) && UpscalableImage(kFmtRgb10a2Unorm) &&
              UpscalableImage(kFmtRgba16Float) && !UpscalableImage(kFmtRgba8Srgb) && !UpscalableImage(0),
          "images read as stored: the four flip-model back buffer formats");

    std::printf("%s (%d failure(s))\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures ? 1 : 0;
}
