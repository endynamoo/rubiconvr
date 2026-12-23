// FSR per eye, the pure parts (src/upscale/UpscaleMath.h). Run:
//   build\bin\upscale_math_selftest.exe
// The expected numbers are AMD's (FidelityFX SDK v1.1.4, MIT: the docs' sequence lengths per preset, the
// SDK's ratios and Halton offsets) and Genkō's log (2688 x 2880 at Quality: 1792 x 1920).
#include <cmath>
#include <cstdio>
#include <set>
#include <utility>

#include "upscale/UpscaleMath.h"
#include "xr/StereoMath.h"

using namespace rv::upscale;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float eps) { return std::fabs(a - b) <= eps; }

// clip = M * (x, y, z, 1), then NDC.
void Project(const float m[4][4], float x, float y, float z, float& nx, float& ny) {
    const float cx = m[0][0] * x + m[0][1] * y + m[0][2] * z + m[0][3];
    const float cy = m[1][0] * x + m[1][1] * y + m[1][2] * z + m[1][3];
    const float cw = m[3][0] * x + m[3][1] * y + m[3][2] * z + m[3][3];
    nx = cx / cw;
    ny = cy / cw;
}
}  // namespace

int main() {
    // --- Presets and render sizes ---
    const Size q3{2688, 2880};
    Check(RenderSize(q3, Preset::Quality) == Size{1792, 1920}, "Quest 3 eye at Quality: 1792 x 1920 (Genkō's log)");
    Check(RenderSize(q3, Preset::NativeAA) == q3, "native AA: the eye size");
    Check(RenderSize(q3, Preset::Balanced) == Size{1581, 1694}, "Balanced 1.7x: 1581 x 1694 (truncated, as FSR)");
    Check(RenderSize(q3, Preset::Performance) == Size{1344, 1440}, "Performance: half each side");
    Check(RenderSize(q3, Preset::UltraPerformance) == Size{896, 960}, "Ultra Performance: a third");
    Check(Ratio(Preset::Quality) == 1.5f && Ratio(Preset::Balanced) == 1.7f, "the SDK's ratios");
    Check(static_cast<uint32_t>(Preset::Quality) == 1 && static_cast<uint32_t>(Preset::UltraPerformance) == 4,
          "presets carry the FidelityFX quality-mode numbers");
    Preset p = Preset::NativeAA;
    Check(ParsePreset("Quality", p) && p == Preset::Quality, "parse: Quality");
    Check(ParsePreset("ultra", p) && p == Preset::UltraPerformance, "parse: ultra");
    Check(ParsePreset("native", p) && p == Preset::NativeAA, "parse: native");
    Check(!ParsePreset("best", p), "parse: an unknown word is refused");
    Check(UsableEye(q3) && !UsableEye({0, 2880}) && !UsableEye({20000, 2880}) && !UsableEye({32, 32}),
          "eye sizes: 64..16384 per side");

    // --- Jitter ---
    Check(JitterPhaseCount(1792, 2688) == 18, "Quality: 18 phases (AMD's table)");
    Check(JitterPhaseCount(1581, 2688) == 23, "Balanced: 23 phases (AMD's table)");
    Check(JitterPhaseCount(1344, 2688) == 32, "Performance: 32 phases (AMD's table)");
    Check(JitterPhaseCount(2688, 2688) == 8, "native AA: 8 phases");
    Check(JitterPhaseCount(0, 2688) == 1, "no render width: 1 phase, no division by zero");
    Check(Near(Halton(1, 2), 0.5f, 1e-6f) && Near(Halton(2, 2), 0.25f, 1e-6f) && Near(Halton(3, 2), 0.75f, 1e-6f),
          "Halton base 2: 1/2, 1/4, 3/4");
    Check(Near(Halton(1, 3), 1.0f / 3.0f, 1e-6f) && Near(Halton(2, 3), 2.0f / 3.0f, 1e-6f) &&
              Near(Halton(3, 3), 1.0f / 9.0f, 1e-6f),
          "Halton base 3: 1/3, 2/3, 1/9");
    const Jitter j0 = JitterOffset(0, 18);
    Check(Near(j0.x, 0.0f, 1e-6f) && Near(j0.y, 1.0f / 3.0f - 0.5f, 1e-6f), "frame 0: Halton index 1 minus 0.5");
    bool inRange = true, neverZero = true;
    std::set<std::pair<int, int>> distinct;
    float sumX = 0, sumY = 0;
    for (int i = 0; i < 18; ++i) {
        const Jitter j = JitterOffset(i, 18);
        inRange = inRange && j.x >= -0.5f && j.x < 0.5f && j.y >= -0.5f && j.y < 0.5f;
        neverZero = neverZero && !(j.x == 0.0f && j.y == 0.0f);
        distinct.insert({static_cast<int>(std::lround(j.x * 1e5f)), static_cast<int>(std::lround(j.y * 1e5f))});
        sumX += j.x;
        sumY += j.y;
    }
    Check(inRange, "every offset within half a pixel");
    Check(neverZero, "never the zero vector (AMD's rule for a sequence)");
    Check(distinct.size() == 18, "18 distinct offsets in a Quality sequence");
    Check(std::fabs(sumX / 18) < 0.1f && std::fabs(sumY / 18) < 0.1f, "the sequence is centred (mean under 0.1 px)");
    const Jitter wrapA = JitterOffset(5, 18), wrapB = JitterOffset(23, 18);
    Check(wrapA.x == wrapB.x && wrapA.y == wrapB.y, "the sequence wraps by its phase count");
    const Jitter neg = JitterOffset(-4, 18);
    Check(neg.x == j0.x && neg.y == j0.y, "a negative index is frame 0");

    // --- The projection offset ---
    const NdcOffset o = ProjectionJitter({0.25f, -0.125f}, {1792, 1920});
    Check(Near(o.x, 2.0f * 0.25f / 1792.0f, 1e-9f) && Near(o.y, -2.0f * -0.125f / 1920.0f, 1e-9f),
          "NDC offset: 2x/width, -2y/height (AMD's camera-jitter formula)");
    Check(ProjectionJitter({0.3f, 0.3f}, {0, 0}).x == 0.0f, "no render size: no offset");

    // On the eye's reversed-Z off-axis projection (StereoMath), the image moves by exactly the offset
    // at every depth, and depth is unchanged.
    const rv::stereo::Fov fov{-0.942f, 0.698f, 0.768f, -0.960f};
    rv::stereo::Mat4 proj = rv::stereo::ProjectionReversedZ(fov, 0.1f);
    rv::stereo::Mat4 jittered = proj;
    ApplyJitter(jittered.m, o);
    bool shifted = true;
    const float pts[3][3] = {{0.3f, -0.2f, -0.5f}, {-4.0f, 2.0f, -30.0f}, {100.0f, 50.0f, -2000.0f}};
    for (const auto& pt : pts) {
        float ax, ay, bx, by;
        Project(proj.m, pt[0], pt[1], pt[2], ax, ay);
        Project(jittered.m, pt[0], pt[1], pt[2], bx, by);
        shifted = shifted && Near(bx - ax, o.x, 1e-6f) && Near(by - ay, o.y, 1e-6f);
    }
    Check(shifted, "the jittered projection moves every depth by the NDC offset");
    Check(jittered.m[2][2] == proj.m[2][2] && jittered.m[2][3] == proj.m[2][3] && jittered.m[3][2] == proj.m[3][2],
          "depth rows untouched (reversed-Z kept)");

    // --- Near/far, vectors, flags ---
    const Planes ri = DispatchPlanes(0.1f, 0.0f, true, true);
    Check(ri.cameraNear == FLT_MAX && Near(ri.cameraFar, 0.1f, 1e-9f), "reversed, infinite: near FLT_MAX, far 0.1 (the SDK sample)");
    const Planes rf = DispatchPlanes(0.1f, 5000.0f, true, false);
    Check(rf.cameraNear == 5000.0f && rf.cameraFar == 0.1f, "reversed, finite: near > far (AMD's debug check)");
    const Planes ff = DispatchPlanes(0.1f, 5000.0f, false, false);
    Check(ff.cameraNear == 0.1f && ff.cameraFar == 5000.0f, "forward Z: as they are");
    Check(DispatchPlanes(0.1f, 0.0f, false, true).cameraFar == FLT_MAX, "forward, infinite: far FLT_MAX");

    const Size r{1792, 1920};
    MvScale s = MotionVectorScale(r, MvSpace::Uv, false);
    Check(s.x == 1792.0f && s.y == 1920.0f, "UV vectors (previous minus current): the render size (the SDK sample)");
    s = MotionVectorScale(r, MvSpace::Uv, true);
    Check(s.x == -1792.0f && s.y == -1920.0f, "UV, current minus previous: minus the render size (Genkō's game)");
    s = MotionVectorScale(r, MvSpace::Ndc, false);
    Check(s.x == 896.0f && s.y == -960.0f, "NDC vectors: half the size, y flipped");
    s = MotionVectorScale(r, MvSpace::Pixels, false);
    Check(s.x == 1.0f && s.y == 1.0f, "pixel vectors: 1");

    InputShape shape;
    Check(CreateFlags(shape) == (kFlagHdr | kFlagDepthInverted | kFlagDepthInfinite | kFlagAutoExposure),
          "AC6's default shape: HDR, inverted, infinite, auto exposure");
    shape.debugChecking = true;
    shape.mvJitterIncluded = true;
    Check((CreateFlags(shape) & (kFlagDebugChecking | kFlagMvJitterCancel)) == (kFlagDebugChecking | kFlagMvJitterCancel),
          "debug checking and jitter cancellation by their bits");
    Check(kFlagDepthInverted == 8 && kFlagDepthInfinite == 16 && kFlagDebugChecking == 128,
          "the bits match ffx_upscale.h (FFX_UPSCALE_ENABLE_*)");
    InputShape finished;  // the stereo path's: the game's finished frame
    finished.hdr = false;
    finished.autoExposure = false;
    finished.nonLinear = true;
    Check(CreateFlags(finished) == (kFlagDepthInverted | kFlagDepthInfinite | kFlagNonLinear) && kFlagNonLinear == 256,
          "a finished frame: non-linear colour (FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE, 1 << 8), no HDR or exposure");
    Check(kDispatchNonLinearSrgb == 2 && kDispatchNonLinearPq == 4,
          "the dispatch's colour flags match ffx_upscale.h (FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB / _PQ)");

    // --- Reset and frame time per eye ---
    EyeClock c;
    EyeFrameIn in;
    in.nowMs = 1000;
    EyeFrame f = c.Next(in);
    Check(f.reset && f.why == kResetFirst, "first dispatch: reset (first)");
    Check(f.frameByUs && Near(f.frameMs, kFirstFrameMs, 1e-6f), "first dispatch without the game's time: 11.1 ms");
    in.nowMs = 1011;
    f = c.Next(in);
    Check(!f.reset && f.why == kResetNone, "the next one 11 ms later: no reset");
    Check(f.frameByUs && Near(f.frameMs, 11.0f, 1e-6f), "frame time from our clock: 11 ms");
    in.nowMs = 1022;
    in.gameFrameMs = 11.4f;
    f = c.Next(in);
    Check(!f.frameByUs && Near(f.frameMs, 11.4f, 1e-6f), "the game's usable frame time is kept");
    in.gameFrameMs = 0.1f;  // Genkō: the second render's frozen clock
    in.nowMs = 1033;
    f = c.Next(in);
    Check(f.frameByUs && Near(f.frameMs, 11.0f, 1e-6f), "a frozen clock (0.1 ms): ours instead");
    in.gameFrameMs = NAN;
    in.nowMs = 1033;
    f = c.Next(in);
    Check(f.frameByUs && Near(f.frameMs, kLeastFrameMs, 1e-6f), "not a number, same ms: 1 ms (the least)");
    in.gameFrameMs = 0.0f;
    in.nowMs = 1033 + 200;
    f = c.Next(in);
    Check(!f.reset && Near(f.frameMs, kMostFrameMs, 1e-6f), "200 ms later: no reset, frame time capped at 100 ms");
    in.nowMs += 251;
    f = c.Next(in);
    Check(f.reset && (f.why & kResetStale) && Near(f.frameMs, kFirstFrameMs, 1e-6f), "over 250 ms: stale, reset, 11.1 ms");
    in.nowMs += 11;
    in.gameReset = true;
    f = c.Next(in);
    Check(f.reset && f.why == kResetGame, "the game's cut: reset (game)");
    in.gameReset = false;
    in.ownPrevious = false;
    in.nowMs += 11;
    f = c.Next(in);
    Check(f.reset && f.why == kResetNotOwn, "vectors to the other eye's image: reset");
    in.ownPrevious = true;
    in.movedM = 30.0f;
    in.nowMs += 11;
    f = c.Next(in);
    Check(f.reset && f.why == kResetJump, "a 30 m jump: reset (a cut, not boosting)");
    in.movedM = 1.3f;
    in.turnedDeg = 9.0f;
    in.nowMs += 11;
    f = c.Next(in);
    Check(!f.reset, "assault boost (1.3 m) with a fast head turn (9 deg): no reset");
    in.turnedDeg = 75.0f;
    in.nowMs += 11;
    f = c.Next(in);
    Check(f.reset && f.why == kResetJump, "a 75 deg snap: reset");
    in.turnedDeg = 0.0f;
    c.Fresh();
    in.nowMs += 11;
    f = c.Next(in);
    Check(f.reset && (f.why & kResetFirst), "after Fresh (context made again): reset");

    // Two eyes, each its own clock: a skipped right eye does not reset the left.
    EyeClock eyes[kEyes];
    EyeFrameIn e;
    uint64_t resets[2] = {};
    for (int t = 0; t < 900; ++t) {
        e.nowMs = 5000 + static_cast<uint64_t>(t) * 11;
        for (int eye = 0; eye < kEyes; ++eye) {
            if (eye == 1 && t % 50 == 7) continue;  // a skipped second render now and then
            if (eyes[eye].Next(e).reset) ++resets[eye];
        }
    }
    Check(resets[0] == 1 && resets[1] == 1, "10 s of pairs with skipped right renders: one reset per eye (its first)");

    // --- Providers ---
    const char* names[] = {"3.1.4", "4.1.2", "4.0.2b"};
    Check(PickFsr4(names, 3) == 1, "FSR 4 picked among 3.1.4 and 4.1.2");
    const char* old[] = {"3.1.4", "40.0"};
    Check(PickFsr4(old, 2) == -1, "no 4.x: none ('40.0' is not FSR 4)");
    Check(PickFsr4(nullptr, 3) == -1, "no list: none");

    std::printf("%s (%d failure(s))\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures ? 1 : 0;
}
