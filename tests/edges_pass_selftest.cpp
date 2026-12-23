// Smooth edges on a GPU (src/upscale/EdgesPass.h, EdgesShaders.h, third_party/smaa): SMAA run on WARP (Windows' software D3D12 device, the same
// on every PC and on GitHub's machines). Checks what the pass must keep and what it must change:
// - a flat colour, a straight upright or level edge, a line one pixel wide: every pixel as it was;
// - a slanted edge: steps between its two colours at its stairs, nearer to the picture of the true edge, nothing changed off the edge;
// - an edge of one brightness (blue on dark) is found too; a step below the threshold is left alone;
// - only a part of the image is kept: that part is what it is when the whole image is worked on, to its very border;
// - every image format the stereo path takes: the same steps, red stays red, a half-float image keeps what is past 1;
// - the light is mixed, not the code values;
// - the D3D12 debug layer (when the PC has it) reports no error.
// SKIP (exit 0) without a D3D12 WARP device. Run: build\bin\edges_pass_selftest.exe
#include "gpu_bench.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "upscale/EdgesPass.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using namespace rv::upscale;
using namespace bench;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

constexpr uint32_t W = 320, H = 200;
constexpr DXGI_FORMAT kRgba8 = DXGI_FORMAT_R8G8B8A8_UNORM, kRgb10 = DXGI_FORMAT_R10G10B10A2_UNORM, kHalf = DXGI_FORMAT_R16G16B16A16_FLOAT;

struct Rgb {
    float v[3] = {};
};
struct Picture {
    uint32_t w = 0, h = 0;
    std::vector<Rgb> px;
    const Rgb& At(uint32_t x, uint32_t y) const { return px[y * w + x]; }
};

EyePlan Part(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    EyePlan p;
    p.ok = true;
    p.imgW = W;
    p.imgH = H;
    p.srcX = x;
    p.srcY = y;
    p.srcW = w;
    p.srcH = h;
    return p;
}

struct Bench {
    Gpu gpu;
    Heap srvs;
    EdgesPass pass;

    // The kept part after the pass, as numbers; empty: it failed.
    template <class Colour>
    Picture Smooth(DXGI_FORMAT format, const EyePlan& plan, float threshold, Colour&& colour) {
        Picture out;
        const std::vector<uint8_t> px = Paint(format, W, H, colour);
        const auto image = gpu.Texture(format, W, H, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON);
        if (!image || !gpu.Upload(image.Get(), px.data())) return out;
        const EdgeArea area = EdgeAreaOf(plan);
        const DXGI_FORMAT to = static_cast<DXGI_FORMAT>(IntermediateFormat(format));
        if (!pass.Fits(area.w, area.h, to) && !pass.Make(area.w, area.h, to)) return out;
        gpu.Begin();
        ID3D12DescriptorHeap* heaps[] = {srvs.heap.Get()};
        gpu.list->SetDescriptorHeaps(1, heaps);
        D3D12_RESOURCE_BARRIER b = Change(image.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        gpu.list->ResourceBarrier(1, &b);
        const bool drawn = pass.Record(gpu.list.Get(), image.Get(), plan, threshold, format == kHalf, srvs.Cpu(0), srvs.At(0), srvs.step);
        std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
        gpu.list->ResourceBarrier(1, &b);
        if (!gpu.Run() || !drawn) return out;
        const std::vector<uint8_t> all = gpu.Read(pass.Result(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        const uint32_t tw = static_cast<uint32_t>(pass.Result()->GetDesc().Width);
        const EyePlan on = OnArea(plan, area);
        if (all.empty()) return out;
        out.w = plan.srcW;
        out.h = plan.srcH;
        out.px.resize(static_cast<size_t>(out.w) * out.h);
        for (uint32_t y = 0; y < out.h; ++y)
            for (uint32_t x = 0; x < out.w; ++x)
                Get(to, &all[(static_cast<size_t>(y + on.srcY) * tw + x + on.srcX) * BytesOf(to)], out.px[y * out.w + x].v);
        return out;
    }
};

template <class Colour>
float Farthest(const Picture& p, const EyePlan& plan, Colour&& colour) {
    if (p.px.empty()) return 99.0f;
    float worst = 0;
    for (uint32_t y = 0; y < p.h; ++y)
        for (uint32_t x = 0; x < p.w; ++x) {
            float c[3];
            colour(static_cast<int>(x + plan.srcX), static_cast<int>(y + plan.srcY), c);
            for (int k = 0; k < 3; ++k) worst = std::max(worst, std::fabs(p.At(x, y).v[k] - c[k]));
        }
    return worst;
}

float ToLight(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
float FromLight(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1 / 2.4f) - 0.055f; }

// Everything below the line y = 60.5 + slope x is `b`, above it `a`. (At a slope of 1 it runs midway between the pixels' centres.)
struct Slant {
    float a[3], b[3];
    double slope;
    double Line(double x) const { return 60.5 + slope * x; }
    void operator()(int x, int y, float c[3]) const {
        const float* from = y + 0.5 > Line(x + 0.5) ? b : a;
        for (int k = 0; k < 3; ++k) c[k] = from[k];
    }
    // The pixel as it is with 16 x 16 samples of light.
    void True(int x, int y, float c[3]) const {
        int below = 0;
        for (int j = 0; j < 16; ++j)
            for (int i = 0; i < 16; ++i) below += y + (j + 0.5) / 16 > Line(x + (i + 0.5) / 16);
        const float t = static_cast<float>(below) / 256.0f;
        for (int k = 0; k < 3; ++k) c[k] = FromLight(ToLight(a[k]) * (1 - t) + ToLight(b[k]) * t);
    }
};

struct Slanted {
    double was = 0, now = 0;  // the mean error against the true edge, within two pixels of it
    double off = 0;           // the largest change farther away than that
    int steps = 0;            // pixels that are neither of the two colours
    bool between = true;      // none outside them
};
Slanted Measure(const Picture& p, const EyePlan& plan, const Slant& s) {
    Slanted r;
    int n = 0;
    if (p.px.empty()) return {1, 1, 1, 0, false};
    for (uint32_t y = 0; y < p.h; ++y)
        for (uint32_t x = 0; x < p.w; ++x) {
            const int ix = static_cast<int>(x + plan.srcX), iy = static_cast<int>(y + plan.srcY);
            const Rgb& c = p.At(x, y);
            float raw[3], t[3];
            s(ix, iy, raw);
            const bool atEdge = std::fabs(iy + 0.5 - s.Line(ix + 0.5)) < 2.0 + std::fabs(s.slope);
            if (!atEdge) {
                for (int k = 0; k < 3; ++k) r.off = std::max(r.off, static_cast<double>(std::fabs(c.v[k] - raw[k])));
                continue;
            }
            s.True(ix, iy, t);
            bool step = false;
            for (int k = 0; k < 3; ++k) {
                r.was += std::fabs(raw[k] - t[k]);
                r.now += std::fabs(c.v[k] - t[k]);
                const float lo = std::min(s.a[k], s.b[k]), hi = std::max(s.a[k], s.b[k]);
                if (c.v[k] < lo - 0.003f || c.v[k] > hi + 0.003f) r.between = false;
                if (c.v[k] > lo + 0.02f && c.v[k] < hi - 0.02f) step = true;
            }
            r.steps += step;
            ++n;
        }
    r.was /= std::max(n, 1) * 3;
    r.now /= std::max(n, 1) * 3;
    return r;
}
}  // namespace

int main(int argc, char** argv) {
    bool debugLayer = true;
    for (int i = 1; i < argc; ++i)
        if (std::strcmp(argv[i], "--no-debug-layer") == 0) debugLayer = false;
    Check(EdgesPass::Compile(), "SMAA and our lines round it compile with the system's d3dcompiler_47.dll");
    Bench b;
    if (!b.gpu.Open(true, debugLayer)) {
        std::printf("SKIP: no D3D12 WARP device on this PC\n");
        return g_failures ? 1 : 0;
    }
    std::printf("      WARP; D3D12 debug layer %s\n", b.gpu.debug ? "on" : "not available");
    Check(b.srvs.Make(b.gpu.device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, EdgesPass::kSrvs, true) && b.pass.Init(b.gpu.device.Get()),
          "the root signature, the pipelines, the two tables");

    const EyePlan whole = Part(0, 0, W, H);
    constexpr float kStep = 0.05f, kExact = 0.6f / 1023.0f;  // half a step of the 10-bit result
    constexpr float kExact8 = kExact + 0.5f / 255.0f;               // ... after an 8-bit image's own rounding

    // --- What must stay ---
    {
        auto flat = [](int, int, float c[3]) { c[0] = 200 / 255.f, c[1] = 100 / 255.f, c[2] = 50 / 255.f; };
        Check(Farthest(b.Smooth(kRgba8, whole, kStep, flat), whole, flat) <= kExact, "a flat colour stays");
        auto upright = [](int x, int, float c[3]) { c[0] = c[1] = c[2] = x < 131 ? 0.1f : 0.8f; };
        Check(Farthest(b.Smooth(kRgb10, whole, kStep, upright), whole, upright) <= kExact, "a straight upright edge stays");
        auto level = [](int, int y, float c[3]) { c[0] = c[1] = c[2] = y < 77 ? 0.1f : 0.8f; };
        Check(Farthest(b.Smooth(kRgb10, whole, kStep, level), whole, level) <= kExact, "a straight level edge stays");
        auto lines = [](int x, int y, float c[3]) { c[0] = c[1] = c[2] = x % 24 == 7 || y % 20 == 11 ? 0.9f : 0.05f; };
        const float moved = Farthest(b.Smooth(kRgb10, whole, kStep, lines), whole, lines);
        std::printf("      a grid of lines one pixel wide: the largest change %.3f, at their crossings\n", moved);
        auto one = [](int x, int, float c[3]) { c[0] = c[1] = c[2] = x % 24 == 7 ? 0.9f : 0.05f; };
        Check(Farthest(b.Smooth(kRgb10, whole, kStep, one), whole, one) <= kExact, "straight lines one pixel wide stay");
        auto faint = [](int x, int y, float c[3]) { c[0] = c[1] = c[2] = y > 60 + x / 5 ? 0.33f : 0.30f; };
        Check(Farthest(b.Smooth(kRgb10, whole, kStep, faint), whole, faint) <= kExact, "a slanted step of 0.03, below the threshold: no edge, it stays");
    }

    // --- What must change: slanted edges ---
    for (const double slope : {0.12, 0.31, 0.5, 0.85, 1.0}) {
        const Slant s{{0.08f, 0.08f, 0.1f}, {0.75f, 0.7f, 0.65f}, slope};
        const Slanted m = Measure(b.Smooth(kRgba8, whole, kStep, s), whole, s);
        std::printf("      an edge rising %.2f a pixel: error against the true edge %.4f -> %.4f, %d pixels between its colours, off it %.4f\n", slope,
                    m.was, m.now, m.steps, m.off);
        // At exactly 1 many edges look the same in pixels, and SMAA goes for the middle of them: not as near to this one.
        Check(m.now < m.was * (slope == 1.0 ? 0.75 : 0.5) && m.steps > 100,
              slope == 1.0 ? "its stairs get steps between, nearer to the true edge" : "its stairs get steps between, less than half as far from the true edge");
        Check(m.between && m.off <= kExact8, "nothing past its two colours, nothing changed away from it");
    }
    {
        const Slant blue{{0.05f, 0.05f, 0.07f}, {0.05f, 0.05f, 0.45f}, 0.25};
        const Slanted m = Measure(b.Smooth(kRgba8, whole, kStep, blue), whole, blue);
        Check(m.now < m.was * 0.5, "an edge in blue alone is found (its brightness hardly changes)");
        const Slant black{{0, 0, 0}, {1, 1, 1}, 1.0 / 16};
        const Picture p = b.Smooth(kRgb10, whole, kStep, black);
        // Somewhere along the long steps a pixel is half covered: half the light is 0.735, not 0.5.
        float nearest = 1;
        for (const Rgb& c : p.px) nearest = std::min(nearest, std::fabs(c.v[0] - 0.735f));
        float most = 0;
        for (const Rgb& c : p.px)
            if (c.v[0] < 0.999f) most = std::max(most, c.v[0]);
        std::printf("      black and white: the brightest step from the black side %.3f\n", most);
        Check(nearest < 0.03f, "light is mixed, not code values: half black, half white is 0.735");
    }

    // --- A part of the image: no seam ---
    {
        const Slant s{{0.08f, 0.08f, 0.1f}, {0.75f, 0.7f, 0.65f}, 0.045};  // long steps: they reach far over the border
        const EyePlan part = Part(97, 41, 150, 90);
        const Picture all = b.Smooth(kRgba8, whole, kStep, s), kept = b.Smooth(kRgba8, part, kStep, s);
        float worst = all.px.empty() || kept.px.empty() ? 99.0f : 0.0f;
        int changed = 0;
        for (uint32_t y = 0; y < kept.h; ++y)
            for (uint32_t x = 0; x < kept.w; ++x) {
                float raw[3];
                s(static_cast<int>(x + part.srcX), static_cast<int>(y + part.srcY), raw);
                for (int k = 0; k < 3; ++k) worst = std::max(worst, std::fabs(kept.At(x, y).v[k] - all.At(x + part.srcX, y + part.srcY).v[k]));
                if ((x < 3 || x + 3 >= kept.w) && std::fabs(kept.At(x, y).v[0] - raw[0]) > 0.02f) ++changed;
            }
        std::printf("      150x90 of %ux%u: the largest difference from the whole image's result %.4f; %d smoothed pixels in its outer columns\n", W, H, worst,
                    changed);
        Check(worst <= 2.1f / 1023.0f, "the kept part is what it is in the whole image, up to its border");
        const EyePlan corner = Part(0, 0, 200, H);
        const Picture c = b.Smooth(kRgba8, corner, kStep, s);
        worst = c.px.empty() ? 99.0f : 0.0f;
        for (uint32_t y = 0; y < c.h; ++y)
            for (uint32_t x = 0; x < c.w; ++x)
                for (int k = 0; k < 3; ++k) worst = std::max(worst, std::fabs(c.At(x, y).v[k] - all.At(x, y).v[k]));
        Check(worst <= 2.1f / 1023.0f, "... also where it ends with the image on three sides, as the left eye's does");
    }

    // --- Every format ---
    {
        const Slant s{{0.1f, 0.2f, 0.05f}, {0.8f, 0.3f, 0.2f}, 0.31};
        const Slanted m8 = Measure(b.Smooth(kRgba8, whole, kStep, s), whole, s);
        for (const DXGI_FORMAT f : {DXGI_FORMAT_B8G8R8A8_UNORM, kRgb10}) {
            const Slanted m = Measure(b.Smooth(f, whole, kStep, s), whole, s);
            Check(m.between && m.now < m.was * 0.5 && std::fabs(m.now - m8.now) < 0.003,
                  f == kRgb10 ? "a 10-bit image: the same steps" : "a BGRA image: the same steps, red stays red");
        }
        auto bright = [&](int x, int y, float c[3]) {
            s(x, y, c);
            for (int k = 0; k < 3; ++k) c[k] = ToLight(c[k]) * (y > 150 ? 4.0f : 1.0f);
        };
        const Picture p = b.Smooth(kHalf, whole, kStep, bright);
        const EyePlan top = Part(0, 0, W, 140);
        Picture cut;
        cut.w = W;
        cut.h = p.px.empty() ? 0 : 140;
        for (uint32_t i = 0; i < W * cut.h; ++i) {
            Rgb c = p.px[i];
            for (float& v : c.v) v = FromLight(v);
            cut.px.push_back(c);
        }
        const Slanted m = Measure(cut, top, s);
        float want[3];
        bright(300, 190, want);
        Check(m.now < m.was * 0.5 && m.off <= kExact8, "a half-float image, in light: the same");
        Check(!p.px.empty() && want[0] > 2.0f && std::fabs(p.At(300, 190).v[0] - want[0]) < 0.01f, "... and what is past 1 stays past 1");
    }
    if (b.gpu.debug) Check(b.gpu.Errors() == 0, "the debug layer found no error");
    b.pass.Release();
    std::printf("%s (%d failure(s))\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures ? 1 : 0;
}
