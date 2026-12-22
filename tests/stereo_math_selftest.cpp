// Native stereo's headset-side math (src/xr/StereoMath.h). Run: build\bin\stereo_math_selftest.exe
// The Quest 3 view is Genkō's (docs/VR-UI-SINGLE-QUAD.md, 088f0ed6b): eye 2688 x 2880, view 0
// L -0.942 R +0.698 U +0.768 D -0.960 rad.
#include <cmath>
#include <cstdio>
#include <string_view>

#include "xr/StereoMath.h"

using namespace rv::stereo;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float eps) { return std::fabs(a - b) <= eps; }
bool NearV(Vec3 a, Vec3 b, float eps) { return Near(a.x, b.x, eps) && Near(a.y, b.y, eps) && Near(a.z, b.z, eps); }
constexpr float kPi = 3.14159265358979f;
Quat Yaw(float a) { return {0, std::sin(a / 2), 0, std::cos(a / 2)}; }
// x/w, y/w, z/w of a view-space point.
Vec3 Ndc(const Mat4& m, Vec3 v) {
    float w = 0;
    const Vec3 c = TransformPoint(m, v, &w);
    return {c.x / w, c.y / w, c.z / w};
}
}  // namespace

int main() {
    // ---- Poses
    Check(NearV(Rotate(Yaw(kPi / 2), {0, 0, -1}), {-1, 0, 0}, 1e-6f), "yaw 90 deg left: forward (-Z) becomes -X");
    Check(NearV(Rotate(Yaw(kPi / 2), {1, 0, 0}), {0, 0, -1}, 1e-6f), "yaw 90 deg left: right (+X) becomes -Z");
    const Pose head{Yaw(kPi / 2), {1, 1.6f, 2}};
    Check(NearV(ToLocal(head, ToParent(head, {0.3f, -0.2f, 0.7f})), {0.3f, -0.2f, 0.7f}, 1e-5f), "ToLocal undoes ToParent");

    // Eyes 64 mm apart along the turned head's right (world -Z).
    const Pose le{head.q, {1, 1.6f, 2 + 0.032f}}, re{head.q, {1, 1.6f, 2 - 0.032f}};
    Check(NearV(EyeOffsetInHead(head, le), {-0.032f, 0, 0}, 1e-5f), "left eye 32 mm to the head's left");
    Check(NearV(EyeOffsetInHead(head, re), {0.032f, 0, 0}, 1e-5f), "right eye 32 mm to the head's right");
    Check(Near(Ipd(le, re), 0.064f, 1e-5f), "IPD 64 mm");
    const Pose mid = MidPose(le, re);
    Check(NearV(mid.p, head.p, 1e-5f), "the eyes' midpoint is the head");

    // ---- View and pose matrices
    {
        const Pose p{{0.1f, 0.3f, -0.2f, 0.927362f}, {0.5f, 1.7f, -3}};
        const Mat4 v = ViewMatrix(p), m = PoseMatrix(p);
        const Vec3 a{0.4f, -1, 2};
        Check(NearV(TransformPoint(v, TransformPoint(m, a)), a, 1e-4f), "view = the pose's inverse");
        Check(NearV(TransformPoint(v, a), ToLocal(p, a), 1e-4f), "view matrix = ToLocal");
    }

    // ---- Reversed-Z projection
    {
        const Fov sym{-kPi / 4, kPi / 4, kPi / 4, -kPi / 4};
        const Mat4 inf = ProjectionReversedZ(sym, 0.1f);
        Check(Near(inf.m[0][0], 1, 1e-6f) && Near(inf.m[1][1], 1, 1e-6f) && Near(inf.m[0][2], 0, 1e-6f) &&
                  Near(inf.m[1][2], 0, 1e-6f),
              "90 deg symmetric: x and y scale 1, no shift");
        Check(Near(inf.m[2][2], 0, 0) && Near(inf.m[2][3], 0.1f, 1e-7f) && Near(inf.m[3][2], -1, 0) && Near(inf.m[3][3], 0, 0),
              "infinite: A = 0, B = near, w = -z");
        Check(Near(Ndc(inf, {0, 0, -0.1f}).z, 1, 1e-6f), "infinite: the near plane at depth 1");
        Check(Near(Ndc(inf, {0, 0, -100}).z, 0.001f, 1e-6f), "infinite: 100 m at depth n/d = 0.001");
        Check(Near(Ndc(inf, {1, 0, -1}).x, 1, 1e-6f) && Near(Ndc(inf, {0, -1, -1}).y, -1, 1e-6f), "45 deg edges at +-1");

        const Mat4 fin = ProjectionReversedZ(sym, 0.1f, 100);
        Check(Near(fin.m[2][2], 0.1f / 99.9f, 1e-7f) && Near(fin.m[2][3], 10.0f / 99.9f, 1e-6f), "finite: A = n/(f-n), B = nf/(f-n)");
        Check(Near(Ndc(fin, {0, 0, -0.1f}).z, 1, 1e-5f) && Near(Ndc(fin, {0, 0, -100}).z, 0, 1e-5f), "finite: near 1, far 0");
        Check(Ndc(fin, {0, 0, -1}).z > Ndc(fin, {0, 0, -10}).z, "reversed: nearer is larger");

        const Fov q3{-0.942f, 0.698f, 0.768f, -0.960f};
        const Mat4 off = ProjectionReversedZ(q3, 0.05f);
        const float l = std::tan(-0.942f), r = std::tan(0.698f), u = std::tan(0.768f), d = std::tan(-0.960f);
        Check(Near(off.m[0][0], 2 / (r - l), 1e-6f) && Near(off.m[0][2], -0.2420f, 1e-3f), "Quest 3 left eye: x scale, shift -0.2420");
        Check(Near(off.m[1][2], (u + d) / (u - d), 1e-6f) && Near(off.m[1][2], -0.1935f, 1e-3f), "Quest 3 left eye: y shift -0.1935");
        const Vec3 tr = Ndc(off, {r * 3, u * 3, -3}), bl = Ndc(off, {l * 2, d * 2, -2});
        Check(Near(tr.x, 1, 1e-5f) && Near(tr.y, 1, 1e-5f), "off-axis: the top-right edge at (1, 1)");
        Check(Near(bl.x, -1, 1e-5f) && Near(bl.y, -1, 1e-5f), "off-axis: the bottom-left edge at (-1, -1)");
    }

    // ---- Pixels
    {
        const EyeView eye{{}, {-kPi / 4, kPi / 4, kPi / 4, -kPi / 4}};
        const Pixel c = ProjectToPixel(eye, {0, 0, -2}, 1000, 800);
        Check(c.inFront && Near(c.u, 500, 1e-3f) && Near(c.v, 400, 1e-3f), "ahead: the image's middle");
        Check(Near(c.pxPerM, 250, 1e-3f), "1 m at 2 m covers 250 of 1000 px over 90 deg");
        const Pixel tl = ProjectToPixel(eye, {-2, 2, -2}, 1000, 800);
        Check(Near(tl.u, 0, 1e-3f) && Near(tl.v, 0, 1e-3f), "the top-left edge at pixel (0, 0)");
        Check(!ProjectToPixel(eye, {0, 0, 2}, 1000, 800).inFront, "behind: not drawn");
        const EyeView q3{{}, {-0.942f, 0.698f, 0.768f, -0.960f}};
        Check(Near(ProjectToPixel(q3, {0, 0, -1}, 2688, 2880).u, 1669.0f, 1.0f), "Quest 3 left eye: ahead is right of centre (1669)");
    }

    // ---- Eye size
    {
        Check(ScaleFromIni("; Rubicon Eyes launcher\nscale=120\n") == 120, "ini: scale=120");
        Check(ScaleFromIni("  # c\r\nother=5\r\n scale = 70 \r\n") == 70, "ini: spaces, CRLF, other keys");
        Check(ScaleFromIni("scale=85") == 90, "ini: 85 to the nearest 10");
        Check(ScaleFromIni("scale=300") == 200 && ScaleFromIni("scale=10") == 50, "ini: clamped to 50..200");
        Check(ScaleFromIni("scale=abc") == 100 && ScaleFromIni("") == 100 && ScaleFromIni(";scale=150") == 100,
              "ini: bad, empty or commented: 100");
        Check(ScaleFromIni("scaled=150\nscale=60") == 60, "ini: only the key scale");
        const EyeSize s100 = PerEyeSize(2688, 2880, 100), s50 = PerEyeSize(2688, 2880, 50);
        const EyeSize s130 = PerEyeSize(2688, 2880, 125), s200 = PerEyeSize(2688, 2880, 200);
        Check(s100.width == 2688 && s100.height == 2880, "100%: Quest 3 2688 x 2880");
        Check(s50.width == 1344 && s50.height == 1440, "50%: 1344 x 1440");
        Check(s130.width == 3496 && s130.height == 3744, "125% is 130%: 3496 x 3744 (multiples of 8)");
        Check(s200.width == 5376 && s200.height == 5760, "200%: 5376 x 5760");
        const EyeSize big = PerEyeSize(9000, 12000, 200);
        Check(big.height == 16384 && big.width == 12288, "capped at 16384, the shape kept");
        Check(PerEyeSize(0, 2880, 100).width == 0, "no headset size: none");
    }

    // ---- Test pattern
    {
        const Fov sym{-kPi / 4, kPi / 4, kPi / 4, -kPi / 4};
        const EyeView left{{{}, {-0.032f, 0, 0}}, sym}, right{{{}, {0.032f, 0, 0}}, sym};
        const auto pl = TestPattern(left, 0, 1000, 1000), pr = TestPattern(right, 1, 1000, 1000);
        auto centreDot = [](const std::vector<PatternRect>& v, float* u) {
            for (const PatternRect& p : v) {
                if (p.colour == PatternColour::BigDot && p.r.left < 600 && p.r.right > 400 && p.r.top < 600 && p.r.bottom > 400) {
                    *u = 0.5f * (p.r.left + p.r.right);
                    return true;
                }
            }
            return false;
        };
        float ul = 0, ur = 0;
        Check(centreDot(pl, &ul) && centreDot(pr, &ur), "both eyes see the wall's middle dot");
        Check(Near(ul, 508, 1.5f) && Near(ur, 492, 1.5f), "the middle dot 8 px right in the left eye, left in the right (parallax at 2 m)");
        int ml = 0, mr = 0;
        bool inside = true;
        for (const auto& p : pl) {
            ml += p.colour == PatternColour::Marker;
            inside &= p.r.left >= 0 && p.r.top >= 0 && p.r.right <= 1000 && p.r.bottom <= 1000 && p.r.right > p.r.left;
        }
        for (const auto& p : pr) mr += p.colour == PatternColour::Marker;
        Check(ml == 2 && mr == 1, "the left eye's L (two bars), the right eye's square");
        Check(inside, "every rectangle inside the image");
        Check(pl.size() > 100, "most of the wall in a 90 deg view");
        const EyeView back{{Yaw(kPi), {}}, sym};
        Check(TestPattern(back, 0, 1000, 1000).size() == 2, "facing away: the marker only");
        // Anchored behind LOCAL's origin, facing +Z: the eye facing that way sees the wall again.
        Pose anchor;
        Check(LevelAnchor({Yaw(kPi), {-0.032f, 1.6f, 0}}, {Yaw(kPi), {0.032f, 1.6f, 0}}, &anchor), "a level anchor from the eyes");
        Check(NearV(Rotate(anchor.q, {0, 0, -1}), {0, 0, 1}, 1e-5f) && Near(anchor.p.y, 1.6f, 1e-6f), "the anchor faces where the head faces, at its height");
        const EyeView backAt{{Yaw(kPi), {0, 1.6f, 0}}, sym};
        Check(TestPattern(backAt, 0, 1000, 1000, anchor).size() > 100, "the wall placed in front of the head, wherever LOCAL faces");
        const Quat pitch{std::sin(kPi / 8), 0, 0, std::cos(kPi / 8)};  // 45 deg up: still a heading
        Check(LevelAnchor({pitch, {}}, {pitch, {}}, &anchor) && Near(anchor.q.x, 0, 0) && Near(anchor.q.w, 1, 1e-6f),
              "a tilted head gives a level anchor");
        const Quat up{std::sin(kPi / 4), 0, 0, std::cos(kPi / 4)};
        Check(!LevelAnchor({up, {}}, {up, {}}, &anchor), "looking straight up: no anchor yet");
    }

    std::printf("stereo_math_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
