// The VR UI's quad sizing and colour maths (src/ui/UiMath.h). Run:
//   build\bin\ui_math_selftest.exe
// The Quest 3 numbers are Genkō's (docs/VR-UI-SINGLE-QUAD.md section 0): eye 2688 x 2880, view 0
// L -0.942 R +0.698 D -0.960 U +0.768 rad (1213 px a tangent), a 16:9 quad with 35 deg corners at most 62.8 deg.
#include <cmath>
#include <cstdio>

#include "ui/UiMath.h"

using namespace rv;
using namespace rv::ui;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float eps) { return std::fabs(a - b) <= eps; }
}  // namespace

int main() {
    const float tanL = std::tan(0.942f), tanR = std::tan(0.698f);
    const float left[4] = {-0.942f, 0.698f, 0.768f, -0.960f};
    const float right[4] = {-0.698f, 0.942f, 0.768f, -0.960f};
    const screen::HalfView q3 = screen::Narrowest(left, right);

    // ---- Sizing ----
    {
        Check(Near(EyePixelsPerTangent(2688, tanL, tanR), 1213.0f, 2.0f), "Quest 3: 1213 eye pixels a tangent (Genkō)");
        const HudQuad q = SizeHud(2560, 1440, q3, 2688, tanL, tanR);
        Check(Near(q.widthDeg, 60.0f, 0.01f) && !q.cornerLimited && !q.fovLimited, "16:9 UI: 60 deg wide (Genkō's size)");
        Check(Near(q.heightDeg, 36.0f, 0.1f), "and 36 deg tall (square pixels)");
        Check(q.cornerDeg <= 35.0f && Near(q.cornerDeg, 33.5f, 0.1f), "its corners 33.5 deg out (within 35)");
        Check(Near(q.widthM, 2.0f * 1.4f * std::tan(30.0f * kDeg), 1e-3f) && Near(q.widthM, 1.617f, 0.002f),
              "1.62 m wide at 1.4 m");
        Check(Near(q.heightM, q.widthM * 9.0f / 16.0f, 1e-4f), "0.91 m tall");
        Check(q.pxW == 1400 && Near(static_cast<float>(q.pxH), 1400.0f * 9.0f / 16.0f, 1.0f),
              "the swapchain at the eyes' density: 1400 x 788 (2 tan 30 x 1213, to 8)");
        Check(!q.sourceLimited, "fewer than the UI's 2560: the game's UI is downsampled, never magnified");

        const HudQuad wide = SizeHud(2560, 1440, q3, 2688, tanL, tanR, HudSettings{80.0f});
        Check(wide.cornerLimited && Near(wide.widthDeg, 62.8f, 0.1f), "asked 80 deg: held to 62.8 (35 deg corners)");

        const HudQuad tall = SizeHud(2688, 2880, q3, 2688, tanL, tanR);
        Check(tall.cornerLimited && Near(tall.widthDeg, 51.1f, 0.1f), "an eye-shaped UI (0.93:1): 51.1 deg (Genkō)");

        const screen::HalfView narrow{std::tan(25.0f * kDeg), std::tan(40.0f * kDeg)};
        const HudQuad n = SizeHud(2560, 1440, narrow, 2688, tanL, tanR);
        Check(n.fovLimited && Near(n.widthDeg, 40.0f, 0.05f), "a 25 deg half-view: 5 deg inside it (40 deg)");

        const HudQuad dense = SizeHud(1280, 720, q3, 4000, 1.0f, 1.0f);
        Check(dense.sourceLimited && dense.pxW == 1280, "a dense headset and a small UI: never more than the UI's width");

        const HudQuad unknown = SizeHud(2560, 1440, screen::HalfView{}, 0, 0.0f, 0.0f);
        Check(Near(unknown.widthDeg, 60.0f, 0.01f) && unknown.pxW == 2560, "headset not known yet: the UI's own size");

        const HudQuad far = SizeHud(2560, 1440, q3, 2688, tanL, tanR, HudSettings{60.0f, 2.0f});
        Check(Near(far.widthDeg, 60.0f, 0.01f) && Near(far.widthM / q.widthM, 2.0f / 1.4f, 1e-3f) && far.pxW == q.pxW,
              "further away: the same angle and pixels, a bigger quad");
        Check(SizeHud(0, 0, q3, 2688, tanL, tanR).pxW == 1400, "no UI size yet: 16:9 assumed");
    }

    // ---- The colour maths ----
    {
        Check(Near(SrgbToLinear(0.5f), 0.214f, 0.001f) && Near(LinearToSrgb(SrgbToLinear(0.73f)), 0.73f, 1e-5f),
              "sRGB decode and encode");
        const Px empty{0, 0, 0, 1};  // the game's clear: nothing drawn, the scene shows through
        const Px e = ToLayer(empty, AlphaMode::Transmittance);
        Check(e.r == 0 && e.g == 0 && e.b == 0 && e.a == 0, "the cleared UI target is a fully transparent layer");
        const Px opaque{0.8f, 0.4f, 0.2f, 0.0f};  // T = 0: an opaque panel
        const Px o = ToLayer(opaque, AlphaMode::Transmittance);
        Check(Near(o.a, 1.0f, 1e-6f) && Near(o.r, SrgbToLinear(0.8f), 1e-6f) && Near(o.b, SrgbToLinear(0.2f), 1e-6f),
              "an opaque panel: its colour decoded, alpha 1");
        // Half-covered white text, premultiplied in display code: (0.5, 0.5, 0.5, T 0.5).
        const Px h = ToLayer(Px{0.5f, 0.5f, 0.5f, 0.5f}, AlphaMode::Transmittance);
        Check(Near(h.r, SrgbToLinear(0.5f), 1e-6f) && Near(h.a, SrgbToLinear(0.5f), 1e-5f),
              "half-covered white: lin(0.5) of light, the same of alpha (a white scene shows 1 - lin(0.5))");
        const Px hc = ToLayer(Px{0.5f, 0.5f, 0.5f, 0.5f}, AlphaMode::Coverage);
        Check(Near(hc.a, h.a, 1e-6f) && Near(hc.r, h.r, 1e-6f), "coverage mode: the same texel when alpha = cov");
        Check(ToLayer(Px{0.2f, 0.2f, 0.2f, 1.0f}, AlphaMode::Coverage).a == 1.0f &&
                  ToLayer(Px{0, 0, 0, 1.0f}, AlphaMode::Transmittance).a == 0.0f,
              "the two modes read alpha 1 the opposite ways");
        const Px dark = ToLayer(Px{0.0f, 0.0f, 0.0f, 0.5f}, AlphaMode::Transmittance);  // a half-dark veil
        Check(dark.r == 0.0f && Near(dark.a, 1.0f - SrgbToLinear(0.5f), 1e-5f),
              "a half-black veil: no light, alpha 1 - lin(0.5) (a white scene shows as display 0.5)");
        const Px odd = ToLayer(Px{0.9f, 0.9f, 0.9f, 0.5f}, AlphaMode::Transmittance);  // brighter than its coverage
        Check(odd.a >= 0.0f && odd.a <= 1.0f && odd.r <= 1.0f, "an additive-bright texel: still a valid layer texel");
        Check(ToLayer(Px{0.001f, 0, 0, 0.999f}, AlphaMode::Transmittance).a == 0.0f, "under half an 8-bit step: empty");

        // The layer over the scene against the game's own composite, decoded to linear for comparison.
        const Px scenes[] = {{0, 0, 0, 1}, {1, 1, 1, 1}, {0.3f, 0.6f, 0.9f, 1}, {0.5f, 0.5f, 0.5f, 1}, {0.2f, 0.2f, 0.2f, 1}};
        const Px uis[] = {{0, 0, 0, 1},       {0.8f, 0.4f, 0.2f, 0}, {0.5f, 0.5f, 0.5f, 0.5f}, {0.1f, 0.05f, 0.0f, 0.75f},
                          {0, 0, 0, 0.5f},    {0.25f, 0.25f, 0.25f, 0.75f}, {0.2f, 0.6f, 0.7f, 0.3f}};
        float worstOpaque = 0.0f, worstEdge = 0.0f, worstEnds = 0.0f;
        for (const Px& s : scenes) {
            const Px sl{SrgbToLinear(s.r), SrgbToLinear(s.g), SrgbToLinear(s.b), 1};
            for (const Px& u : uis) {
                const Px game = GameComposite(u, s, AlphaMode::Transmittance);
                const Px ours = LayerOver(ToLayer(u, AlphaMode::Transmittance), sl);
                const float d = std::fabs(LinearToSrgb(ours.r) - game.r) + std::fabs(LinearToSrgb(ours.g) - game.g) +
                                std::fabs(LinearToSrgb(ours.b) - game.b);
                const float cov = Coverage(u, AlphaMode::Transmittance);
                if (cov == 0.0f || cov == 1.0f) worstOpaque = std::fmax(worstOpaque, d);
                else worstEdge = std::fmax(worstEdge, d);
                const bool grey = u.r == u.g && u.g == u.b;
                const bool end = s.r == s.g && s.g == s.b && (s.r == 0.0f || s.r == 1.0f);
                if (grey && end) worstEnds = std::fmax(worstEnds, d);
            }
        }
        Check(worstOpaque < 1e-4f, "empty and opaque UI: the headset shows exactly the game's composite");
        Check(worstEnds < 1e-4f, "grey UI at any coverage over a black or a white scene: exact");
        std::printf("      (soft edges over any scene: at most %.3f off in display code, summed over R, G and B)\n",
                    worstEdge);
        Check(worstEdge < 0.3f, "soft edges over mid scenes: within 0.1 a channel of the game's own blend");
    }

    std::printf("ui_math_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
