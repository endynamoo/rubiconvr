// The curved HUD's maths (src/ui/HudCurve.h) and its switch words (src/ui/UiPass.h ParseConfig). Run:
//   build\bin\hud_curve_selftest.exe
// The Quest 3 numbers are Genkō's, as in ui_math_selftest: eye 2688 x 2880, view 0 L -0.942 R +0.698
// D -0.960 U +0.768 rad (1213 px a tangent in the middle).
#include <cmath>
#include <cstdio>

#include "ui/HudCurve.h"
#include "ui/UiPass.h"

using namespace rv;
using namespace rv::ui;
using curve::kDeg;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float eps) { return std::fabs(a - b) <= eps; }
bool NearV(const Vec3& a, const Vec3& b, float eps) {
    return Near(a.x, b.x, eps) && Near(a.y, b.y, eps) && Near(a.z, b.z, eps);
}
}  // namespace

int main() {
    const float tanL = std::tan(0.942f), tanR = std::tan(0.698f);
    const float left[4] = {-0.942f, 0.698f, 0.768f, -0.960f};
    const float right[4] = {-0.698f, 0.942f, 0.768f, -0.960f};
    const screen::HalfView q3 = screen::Narrowest(left, right);

    // ---- Rotations ----
    {
        const Vec3 ahead{0.0f, 0.0f, -1.0f};
        Check(NearV(Rotate(YawTilt(0.0f, 0.0f), ahead), ahead, 1e-6f), "no yaw, no tilt: straight ahead");
        const Vec3 t8 = Rotate(YawTilt(0.0f, 8.0f), ahead);
        Check(NearV(t8, Vec3{0.0f, -std::sin(8.0f * kDeg), -std::cos(8.0f * kDeg)}, 1e-5f), "tilt 8: 8 deg DOWN");
        const float yaw = 0.7f, t = 12.0f * kDeg;
        const Vec3 yt = Rotate(YawTilt(yaw, 12.0f), ahead);
        Check(NearV(yt, Vec3{-std::sin(yaw) * std::cos(t), -std::sin(t), -std::cos(yaw) * std::cos(t)}, 1e-5f),
              "yaw then tilt: the PanelFollow's yaw (-sin, -cos), pitched down");
        const Vec3 up = Rotate(YawTilt(yaw, 12.0f), Vec3{0.0f, 1.0f, 0.0f});
        Check(Near(up.x * yt.x + up.y * yt.y + up.z * yt.z, 0.0f, 1e-5f) && up.y > 0.9f,
              "the axis (+Y) leans back with the tilt and stays square to the forward");
        const Vec3 side = Rotate(YawTilt(yaw, 12.0f), Vec3{1.0f, 0.0f, 0.0f});
        Check(Near(side.y, 0.0f, 1e-5f), "the tilt never rolls: +X stays level");
        const Quat q = YawTilt(1.3f, -7.0f);
        Check(Near(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w, 1.0f, 1e-5f), "a unit quaternion");
        Check(Near(OffAheadDeg(Vec3{0.0f, -1.0f, -1.0f}), 45.0f, 1e-3f), "OffAheadDeg: 45 deg");
    }

    // ---- The defaults on a Quest 3 ----
    {
        const HudCylinder c = SizeCylinder(2560, 1440, q3, 2688, tanL, tanR);
        Check(Near(c.angleDeg, 60.0f, 1e-3f) && !c.asked && !c.densityLimited && !c.fovLimited,
              "16:9 UI: a 60 deg arc (edges at +-30: the comfortable turn)");
        Check(Near(c.radiusM, 1.4f, 1e-6f) && Near(c.arcM, 1.4f * 60.0f * kDeg, 1e-4f), "1.4 m round the head, 1.47 m of arc");
        Check(Near(c.heightM, c.arcM * 1440.0f / 2560.0f, 1e-4f), "height = radius x angle / aspect (the spec's)");
        Check(Near(c.aspectRatio, 2560.0f / 1440.0f, 1e-5f), "aspect from the UI image");
        Check(Near(c.heightDeg, 32.8f, 0.1f), "32.8 deg tall seen from the head");
        Check(Near(c.topDeg, 8.4f, 0.1f) && c.topDeg < 10.0f, "tilted 8: the top row 8.4 deg up (Microsoft: never above 10)");
        Check(Near(c.bottomDeg, -24.4f, 0.1f) && c.bottomDeg > -35.0f, "the bottom row 24.4 deg down (inside 0 to 35 below)");
        std::printf("      corners %.1f deg from straight ahead\n", static_cast<double>(c.cornerDeg));
        Check(c.cornerDeg > 30.0f && c.cornerDeg < 40.0f, "the bottom corners under 40 deg off straight ahead");
        Check(c.pxW == 1272 && c.pxH == 716, "its image 1272 x 716 (60 deg x 1213 px a radian, to 8)");
        Check(!c.sourceLimited, "fewer than the UI's 2560: downsampled, never magnified");
        // The same pixels a degree at the edge as in the middle (a flat quad loses them at its edges).
        const float pxPerDegCyl = static_cast<float>(c.pxW) / c.angleDeg;
        Check(Near(pxPerDegCyl, 1213.0f * kDeg, 0.3f), "21.2 px a degree everywhere: the eyes' density in the middle");
    }

    // ---- The rules ----
    {
        CurveSettings flat0;
        flat0.tiltDeg = 0.0f;
        const HudCylinder c0 = SizeCylinder(2560, 1440, q3, 2688, tanL, tanR, flat0);
        Check(Near(c0.topDeg, -c0.bottomDeg, 1e-4f), "tilt 0: centred on the horizon");

        CurveSettings asked;
        asked.angleDeg = 90.0f;
        const HudCylinder a = SizeCylinder(2560, 1440, q3, 2688, tanL, tanR, asked);
        Check(a.asked && a.fovLimited && Near(a.angleDeg, 70.0f, 0.05f),
              "asked 90: held to the view (40 deg inner half-view less 5, twice: 70)");
        const HudCylinder a2 = SizeCylinder(2560, 1440, screen::HalfView{}, 0, 0.0f, 0.0f, asked);
        Check(a2.asked && Near(a2.angleDeg, 90.0f, 1e-3f) && a2.pxW == 2560, "view unknown: as asked, the UI's own width");

        CurveSettings big;
        big.scale = 1.1f;
        const HudCylinder b = SizeCylinder(2560, 1440, q3, 2688, tanL, tanR, big);
        Check(Near(b.angleDeg, 66.0f, 1e-3f) && b.pxW > 1272, "scale 1.1: 66 deg, more pixels (same density)");
        CurveSettings small;
        small.scale = 0.5f;
        Check(Near(SizeCylinder(2560, 1440, q3, 2688, tanL, tanR, small).angleDeg, 30.0f, 1e-3f), "scale 0.5: 30 deg");
        CurveSettings tiny;
        tiny.angleDeg = 20.0f;
        tiny.scale = 0.5f;
        Check(Near(SizeCylinder(2560, 1440, q3, 2688, tanL, tanR, tiny).angleDeg, 20.0f, 1e-3f), "never under 20 deg");

        // A small UI image (1280 px) on a sharp headset (30 px a degree): 1:1 is 42.7 deg, under the comfort 60.
        const float sharp = 30.0f / kDeg;  // px a radian
        const uint32_t eyeW = static_cast<uint32_t>(sharp * (tanL + tanR) + 0.5f);
        const HudCylinder d = SizeCylinder(1280, 720, q3, eyeW, tanL, tanR);
        Check(d.densityLimited && Near(d.angleDeg, 1280.0f / 30.0f, 0.1f) && d.pxW == 1280,
              "a 1280 UI at 30 px a degree: 42.7 deg, 1:1 (never magnified)");

        const HudCylinder e = SizeCylinder(2560, 1440, screen::HalfView{}, 0, 0.0f, 0.0f);
        Check(Near(e.angleDeg, 60.0f, 1e-3f) && e.pxW == 2560 && e.pxH == 1440, "view unknown: 60 deg at the UI's size");

        const screen::HalfView narrow{std::tan(25.0f * kDeg), std::tan(40.0f * kDeg)};
        const HudCylinder n = SizeCylinder(2560, 1440, narrow, 2688, tanL, tanR);
        Check(n.fovLimited && Near(n.angleDeg, 40.0f, 0.05f), "a 25 deg half-view: 40 deg (5 inside it)");

        CurveSettings r;
        r.radiusM = 2.0f;
        const HudCylinder rr = SizeCylinder(2560, 1440, q3, 2688, tanL, tanR, r);
        Check(Near(rr.angleDeg, 60.0f, 1e-3f) && Near(rr.heightDeg, 32.8f, 0.1f) && rr.pxW == 1272,
              "radius 2 m: the same angles and pixels, only further");
    }

    // ---- Poses ----
    {
        const LayerPose c = CylinderPose(0.1f, 1.6f, -0.2f, 0.5f, 8.0f);
        Check(Near(c.px, 0.1f, 1e-6f) && Near(c.py, 1.6f, 1e-6f) && Near(c.pz, -0.2f, 1e-6f),
              "the cylinder's centre at the head's turning point");
        const Vec3 mid = Rotate(c.q, Vec3{0.0f, 0.0f, -1.4f});
        Check(Near(OffAheadDeg(Rotate(YawTilt(-0.5f, 0.0f), mid)), 8.0f, 1e-3f),
              "its middle 1.4 m along the follow's yaw, 8 deg down");
        const LayerPose q = QuadPose(0.0f, 1.6f, 0.0f, 0.0f, 0.0f, 1.4f);
        Check(Near(q.px, 0.0f, 1e-6f) && Near(q.py, 1.6f, 1e-6f) && Near(q.pz, -1.4f, 1e-6f) && Near(q.q.w, 1.0f, 1e-6f),
              "flat, tilt 0: as before (1.4 m ahead, level, facing back)");
        const LayerPose qt = QuadPose(0.0f, 1.6f, 0.0f, 0.0f, 10.0f, 1.4f);
        Check(Near(qt.py, 1.6f - 1.4f * std::sin(10.0f * kDeg), 1e-5f) && Near(qt.pz, -1.4f * std::cos(10.0f * kDeg), 1e-5f),
              "flat, tilt 10: lower, still 1.4 m away");
        const Vec3 normal = Rotate(qt.q, Vec3{0.0f, 0.0f, 1.0f});
        const Vec3 back{-qt.px, 1.6f - qt.py, -qt.pz};
        const float bl = std::sqrt(back.x * back.x + back.y * back.y + back.z * back.z);
        Check(NearV(normal, Vec3{back.x / bl, back.y / bl, back.z / bl}, 1e-5f), "and still facing the head");
    }

    // ---- The switch's words ----
    {
        const Config d = ParseConfig("on", true);
        Check(d.curve && d.radiusM == 0.0f && d.angleDeg == 0.0f && d.scale == 0.0f && !d.tiltSet,
              "`on` alone: curved, every number the default");
        const Config c = ParseConfig("on curve off radius 2 angle 70 scale 1.2 tilt 5", true);
        Check(c.mode == Mode::On && !c.curve, "`curve off` turns the curve off and does NOT switch the split off");
        Check(Near(c.radiusM, 2.0f, 1e-6f) && Near(c.angleDeg, 70.0f, 1e-6f) && Near(c.scale, 1.2f, 1e-6f) &&
                  c.tiltSet && Near(c.tiltDeg, 5.0f, 1e-6f),
              "radius, angle, scale, tilt read");
        const Config o = ParseConfig("curve on\non", true);
        Check(o.curve && o.mode == Mode::On, "`curve on` then `on`");
        const Config w = ParseConfig("curve on", true);
        Check(w.curve && w.mode == Mode::Watch, "`curve on` alone does not switch the split on");
        Check(!ParseConfig("on flat", true).curve, "`flat`: the flat quad");
        Check(ParseConfig("on curve", true).curve, "`curve` alone: on");
        const Config z = ParseConfig("on tilt 0", true);
        Check(z.tiltSet && z.tiltDeg == 0.0f, "`tilt 0`: level, asked");
        const Config neg = ParseConfig("on tilt -4", true);
        Check(neg.tiltSet && Near(neg.tiltDeg, -4.0f, 1e-6f), "`tilt -4`: up");
        const Config bad = ParseConfig("on radius 0.1 angle 300 scale 9 tilt 60 tilt abc", true);
        Check(bad.radiusM == 0.0f && bad.angleDeg == 0.0f && bad.scale == 0.0f && !bad.tiltSet,
              "out of range or not a number: ignored (defaults)");
    }

    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "passed", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
