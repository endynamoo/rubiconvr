// The VR screen's size and swapchain format (src/xr/ScreenMath.h). Run:
//   build\bin\screen_math_selftest.exe
// The Quest 3 numbers are Genkō's (docs/VR-UI-SINGLE-QUAD.md, 088f0ed6b): eye 2688 x 2880, view 0
// L -0.942 R +0.698 D -0.960 U +0.768 rad; a 16:9 quad with corners at 35 deg is 62.8 deg wide.
#include <cmath>
#include <cstdio>

#include "xr/ScreenMath.h"

using namespace rv::screen;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float eps) { return std::fabs(a - b) <= eps; }
}  // namespace

int main() {
    Check(Near(WidestForCorner(35.0f, 9.0f / 16.0f), 62.8f, 0.1f), "16:9 with corners at 35 deg: 62.8 deg wide (Genkō)");
    Check(Near(WidestForCorner(35.0f, 2880.0f / 2688.0f), 51.1f, 0.1f), "the eye's 0.93:1 shape: 51.1 deg (Genkō)");

    const float left[4] = {-0.942f, 0.698f, 0.768f, -0.960f};
    const float right[4] = {-0.698f, 0.942f, 0.768f, -0.960f};
    const HalfView v = Narrowest(left, right);
    Check(Near(v.tanH, std::tan(0.698f), 1e-4f), "both eyes: the narrower inner side across");
    Check(Near(v.tanV, std::tan(0.768f), 1e-4f), "both eyes: the narrower up");

    const Quad free = Size(2560, 1440, HalfView{});
    Check(Near(free.widthDeg, 62.8f, 0.1f) && !free.fovLimited, "unknown view: the corner limit");
    Check(Near(free.widthM, 2.0f * 2.5f * std::tan(31.4f * kDeg), 0.01f), "its width in metres at 2.5 m");
    Check(Near(free.heightM, free.widthM * 9.0f / 16.0f, 1e-4f), "square pixels: height = width x 9/16");
    Check(Near(free.distanceM, 2.5f, 1e-6f), "2.5 m ahead");

    const Quad q3 = Size(2560, 1440, v);
    Check(Near(q3.widthDeg, 62.8f, 0.1f) && !q3.fovLimited, "Quest 3 (40 deg inner side): the corner limit still holds");

    const HalfView narrow{std::tan(25.0f * kDeg), std::tan(40.0f * kDeg)};
    const Quad n = Size(2560, 1440, narrow);
    Check(n.fovLimited && Near(n.widthDeg, 40.0f, 0.05f), "a 25 deg half-view: the quad 5 deg inside it (40 deg)");

    const HalfView flat{std::tan(60.0f * kDeg), std::tan(14.0f * kDeg)};
    const Quad f = Size(2560, 1440, flat);
    Check(f.fovLimited && Near(f.heightDeg, 18.0f, 0.05f), "a short view limits the height (9 deg half)");

    const HalfView tiny{std::tan(6.0f * kDeg), std::tan(6.0f * kDeg)};
    Check(Near(Size(2560, 1440, tiny).widthDeg, kLeastWidthDeg, 0.01f), "never under the least width");
    Check(Near(Size(0, 0, HalfView{}).widthDeg, 62.8f, 0.1f), "no image size yet: 16:9 assumed");

    const float ppd = EyePixelsPerDegree(2688, std::tan(0.942f), std::tan(0.698f));
    Check(Near(ppd, 2688.0f / (std::tan(0.942f) + std::tan(0.698f)) * kDeg, 1e-3f), "the eye's density from its tangents");
    Check(Near(ppd, 21.2f, 0.3f), "Quest 3: about 21 px/deg in the middle (Genkō's log)");
    const uint32_t match = MatchingGameWidth(q3, 2688, std::tan(0.942f), std::tan(0.698f));
    Check(match % 8 == 0 && match > 1000 && match < 1600, "a game width matching the headset: a multiple of 8, about 1500");
    Check(MatchingGameWidth(q3, 2688, 0.0f, 0.0f) == 0, "no view: no suggestion");

    const int64_t all[] = {kRgba16Float, kRgb10a2Unorm, kRgba8Unorm, kRgba8Srgb, kBgra8Unorm, kBgra8Srgb};
    Check(ChooseFormat(kRgba8Unorm, all, 6).format == kRgba8Srgb && !ChooseFormat(kRgba8Unorm, all, 6).washedOut,
          "AC6's R8G8B8A8_UNORM (28): the sRGB swapchain (29), same bytes");
    const int64_t unormOnly[] = {kRgba8Unorm, kBgra8Unorm};
    Check(ChooseFormat(kRgba8Unorm, unormOnly, 2).format == kRgba8Unorm && ChooseFormat(kRgba8Unorm, unormOnly, 2).washedOut,
          "no sRGB offered: UNORM, flagged washed out");
    Check(ChooseFormat(kBgra8Unorm, all, 6).format == kBgra8Srgb, "BGRA: its own sRGB");
    const int64_t bgraOnly[] = {kBgra8Srgb};
    Check(ChooseFormat(kRgba8Unorm, bgraOnly, 1).format == 0, "another family is never picked (a copy cannot convert)");
    Check(ChooseFormat(kRgba16Float, all, 6).format == kRgba16Float, "half float stays half float");
    Check(ChooseFormat(kRgb10a2Unorm, all, 6).washedOut, "10-bit: copied, flagged washed out");
    Check(ChooseFormat(26, all, 6).format == 0, "R11G11B10: none");
    Check(ChooseFormat(kRgba8Unorm, nullptr, 0).format == 0, "nothing offered: none");

    Check(!NeedNewSwapchain(2560, 1440, 28, 2560, 1440, 28), "the same image: keep the swapchain");
    Check(NeedNewSwapchain(2560, 1440, 28, 1920, 1080, 28), "a resolution change: a new swapchain");
    Check(NeedNewSwapchain(2560, 1440, 28, 2560, 1440, 24), "a format change: a new swapchain");

    // Placing the screen in front of the head (the first launch had it behind the owner).
    {
        const Placement ahead = PlaceInFront(0, 1.6f, 0, 0, 0, 0, 1, 2.5f);
        Check(ahead.ok && Near(ahead.px, 0, 1e-5f) && Near(ahead.py, 1.6f, 1e-5f) && Near(ahead.pz, -2.5f, 1e-5f),
              "facing -Z: 2.5 m ahead at eye height");
        Check(Near(ahead.qy, 0, 1e-5f) && Near(ahead.qw, 1, 1e-5f), "facing -Z: no turn");
        const float s = std::sin(kPi / 2), c = std::cos(kPi / 2);  // the head turned 180 deg about +Y
        const Placement behind = PlaceInFront(0, 1.5f, 0, 0, s, 0, c, 2.5f);
        Check(behind.ok && Near(behind.pz, 2.5f, 1e-4f) && Near(behind.px, 0, 1e-4f),
              "the head turned round (the owner at launch): the screen goes to +Z, in front of the head");
        const float s90 = std::sin(kPi / 4), c90 = std::cos(kPi / 4);  // turned 90 deg left (+Y)
        const Placement left = PlaceInFront(1, 1.7f, 2, 0, s90, 0, c90, 2.0f);
        Check(left.ok && Near(left.px, 1 - 2.0f, 1e-4f) && Near(left.pz, 2, 1e-4f), "turned left: ahead is -X");
        // the screen's own -Z must point where the head looks: (-sin a, -cos a) = forward
        const float a = 2.0f * std::atan2(left.qy, left.qw);
        Check(Near(-std::sin(a), -1.0f, 1e-4f) && Near(-std::cos(a), 0.0f, 1e-4f), "turned left: the screen faces the head");
        const float sp = std::sin(-kPi / 8), cp = std::cos(-kPi / 8);  // pitched 45 deg down
        const Placement down = PlaceInFront(0, 1.6f, 0, sp, 0, 0, cp, 2.5f);
        Check(down.ok && Near(down.pz, -2.5f, 1e-4f) && Near(down.py, 1.6f, 1e-5f) && Near(down.qx, 0, 1e-6f),
              "looking down: still level, at eye height, straight ahead");
        const float su = std::sin(kPi / 4), cu = std::cos(kPi / 4);  // pitched straight up
        Check(!PlaceInFront(0, 1.6f, 0, su, 0, 0, cu, 2.5f).ok, "looking straight up: no heading, keep the old place");
    }

    // Bent round the player: the same middle, distance and angle as the flat one.
    {
        const float s90 = std::sin(kPi / 4), c90 = std::cos(kPi / 4);
        const Placement at[2] = {PlaceInFront(0.3f, 1.6f, -0.2f, 0, 0, 0, 1, 2.0f), PlaceInFront(1, 1.7f, 2, 0, s90, 0, c90, 2.0f)};
        const float head[2][3] = {{0.3f, 1.6f, -0.2f}, {1, 1.7f, 2}};
        for (int i = 0; i < 2; ++i) {
            const Placement& p = at[i];
            const CurvedScreen c = CurveScreen(2.4f, 1.35f, 2.0f, p.px, p.py, p.pz, p.qx, p.qy, p.qz, p.qw);
            Check(c.ok && Near(c.cx, head[i][0], 1e-4f) && Near(c.cy, head[i][1], 1e-4f) && Near(c.cz, head[i][2], 1e-4f) && Near(c.radiusM, 2, 1e-6f),
                  i ? "curved, turned left: about the head as well" : "curved: its centre is the head it was placed for");
            Check(Near(c.angleRad, 2 * std::atan(0.6f), 1e-5f) && Near(c.aspect, 2.4f / 1.35f, 1e-5f), "... as wide to the eye as the flat one, the picture's shape kept");
        }
        Check(!CurveScreen(0, 1, 2, 0, 0, 0, 0, 0, 0, 1).ok, "no size yet: no curve");
    }

    std::printf("screen_math_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
