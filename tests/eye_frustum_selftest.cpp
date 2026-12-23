// M2 P3: the frustum the game draws each eye with (src/xr/EyeFrustum.h): covering both eyes' asymmetric
// views with one symmetric frustum, the FOV the layer is told, the check FOV, and the resolution an eye
// effectively gets. The numbers are run8's Quest 3 on Virtual Desktop (left eye 54 out, 40 in, 44 up,
// 55 down; 2688 x 2880 per eye) and the game's 2560 x 1440. Run: build\bin\eye_frustum_selftest.exe
#include <cmath>
#include <cstdio>

#include "xr/EyeFrustum.h"

using namespace rv::stereo;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float eps) { return std::fabs(a - b) <= eps; }
Fov Deg(float l, float r, float u, float d) { return {l * kRad, r * kRad, u * kRad, d * kRad}; }
}  // namespace

int main() {
    const Fov left = Deg(-54, 40, 44, -55), right = Deg(-40, 54, 44, -55);
    const RenderFrustum f = Covering(left, right);
    Check(f.Valid() && Near(f.tanH, std::tan(54 * kRad), 1e-5f) && Near(f.tanV, std::tan(55 * kRad), 1e-5f),
          "covering: the widest side of both eyes, each way (54 deg across, 55 deg up/down)");
    Check(Near(f.fovY, 110 * kRad, 1e-4f), "the game's vertical FOV: 110 deg (1.920 rad)");
    Check(Near(f.aspect, 0.9638f, 1e-3f), "the aspect: 0.964 (taller than wide)");
    Check(Covering(right, left).tanH == f.tanH && Covering(right, left).tanV == f.tanV,
          "both eyes get the same frustum (the lens never alternates)");

    const Fov on = ImageFov(f, true, 16.0f / 9.0f);
    Check(Covers(on, left) && Covers(on, right), "aspect written: the image covers both eyes");
    Check(Near(on.angleRight, 54 * kRad, 1e-5f) && Near(on.angleLeft, -54 * kRad, 1e-5f) &&
              Near(on.angleUp, 55 * kRad, 1e-5f) && Near(on.angleDown, -55 * kRad, 1e-5f),
          "aspect written: the layer is told +-54 x +-55 deg");
    const Fov off = ImageFov(f, false, 16.0f / 9.0f);
    Check(Near(std::tan(off.angleRight), f.tanV * 16.0f / 9.0f, 1e-4f) && Near(off.angleUp, 55 * kRad, 1e-5f),
          "aspect not written: the game's 16:9 at 110 deg vertical (68.5 deg each side)");
    Check(Covers(off, left), "16:9 still covers the eye");

    const RenderFrustum m = Covering(left, right, 5.0f);
    Check(Near(m.tanV, std::tan(60 * kRad), 1e-5f), "a 5 deg margin widens each side by 5 deg");
    const RenderFrustum wild = Covering(Deg(-89, 89, 89, -89), Deg(-89, 89, 89, -89));
    Check(wild.Valid() && Near(wild.tanV, std::tan(85 * kRad), 1e-3f), "clamped at 85 deg a side");
    Check(!Covering(Fov{}, Fov{}).Valid(), "no view: not valid");
    Check(Near(CheckFovY(f), 2.0f * std::atan(f.tanV * 1.6f), 1e-6f) && CheckFovY(f) <= 2.6f,
          "check FOV: 1.6x the tangent (2.30 rad here)");
    Check(CheckFovY(Covering(Deg(-80, 80, 80, -80), Deg(-80, 80, 80, -80))) == 2.6f, "check FOV capped at 2.6 rad");

    const Fov sym = SymmetricFov(1.0f, 2.0f);
    Check(Near(sym.angleRight, 45 * kRad, 1e-5f) && Near(sym.angleLeft, -45 * kRad, 1e-5f) &&
              Near(std::tan(sym.angleUp), 2.0f, 1e-5f),
          "symmetric FOV from tangents");
    Check(!Covers(Deg(-50, 50, 50, -50), left), "a narrower image does not cover the eye");

    // What the left eye gets from 2560 x 1440 over +-54 x +-55 deg (aspect written).
    const Coverage c = EffectiveResolution(2560, 1440, on, left, 2688, 2880);
    std::printf("      left eye: %.0f x %.0f game px over its view; %.1f / %.1f px/deg (headset %.1f / %.1f); %.0f%% of "
                "the image used\n",
                c.pxW, c.pxH, c.ppdH, c.ppdV, c.headsetPpdH, c.headsetPpdV, c.usedFraction * 100.0f);
    Check(Near(c.pxW, 2060, 3) && Near(c.pxH, 1207, 3), "the eye's view holds about 2060 x 1207 game pixels");
    Check(Near(c.ppdH, 16.2f, 0.1f) && Near(c.ppdV, 8.8f, 0.1f), "16.2 px/deg across, 8.8 up and down at the centre");
    Check(Near(c.headsetPpdH, 21.2f, 0.1f) && Near(c.headsetPpdV, 21.0f, 0.1f), "the headset itself: about 21 px/deg");
    Check(c.usedFraction > 0.67f && c.usedFraction < 0.68f, "about 67% of the game image lands in the eye's view");
    const Coverage c16 = EffectiveResolution(2560, 1440, off, left, 2688, 2880);
    Check(Near(c16.pxW, 1117, 3) && Near(c16.ppdH, c16.ppdV, 0.05f), "aspect not written: square pixels, ~1117 across");
    Check(EffectiveResolution(0, 0, Fov{}, left, 1, 1).pxW == 0, "no image: nothing");

    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "all passed", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
