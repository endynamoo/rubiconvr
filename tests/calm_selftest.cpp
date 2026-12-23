// Calmer fine lines, the pure parts (src/upscale/CalmMath.h): the camera from the frame's tag, when a history starts
// again, where a pixel was in the last image (turning, travel, the right eye, a kept part that moves by a pixel), the
// thin-line filter, and then the whole pass run in C++ on a made-up scene: a dark floor with a grid of thin blue lines
// (the test arena's), drawn with one sample a pixel as the game draws it, against the same scene with 16 samples.
// - flicker: how much a pixel's error against the 16-sample picture changes from one image to the next;
// - ghosting: what a bright box moving by itself leaves behind it.
// Both are printed for each setting. Run: build\bin\calm_selftest.exe
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "upscale/CalmMath.h"

using namespace rv::upscale;
using namespace rv::upscale::calm;
using rv::stereo::Fov;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(double a, double b, double eps) { return std::fabs(a - b) <= eps; }
constexpr double kDeg = 3.14159265358979 / 180.0;

// A CSCamera world matrix: turned right by `yaw`, up by `pitch`, rolled, at (x, y, z). Rows right, up, forward, position.
struct World {
    float m[16] = {};
};
World At(double yaw, double pitch, double roll, double x, double y, double z) {
    const double cy = std::cos(yaw * kDeg), sy = std::sin(yaw * kDeg), cp = std::cos(pitch * kDeg), sp = std::sin(pitch * kDeg);
    const double cr = std::cos(roll * kDeg), sr = std::sin(roll * kDeg);
    const double f[3] = {sy * cp, sp, cy * cp}, r0[3] = {cy, 0, -sy}, u0[3] = {-sy * sp, cp, -cy * sp};
    World w;
    for (int i = 0; i < 3; ++i) {
        w.m[i] = static_cast<float>(r0[i] * cr + u0[i] * sr);
        w.m[4 + i] = static_cast<float>(u0[i] * cr - r0[i] * sr);
        w.m[8 + i] = static_cast<float>(f[i]);
    }
    w.m[12] = static_cast<float>(x);
    w.m[13] = static_cast<float>(y);
    w.m[14] = static_cast<float>(z);
    w.m[15] = 1;
    return w;
}

constexpr int kW = 320, kH = 200;
Fov Lens() {
    const float h = static_cast<float>(std::atan(1.0)), v = static_cast<float>(std::atan(static_cast<double>(kH) / kW));
    return {-h, h, v, -v};
}
EyePlan Kept(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    EyePlan p;
    p.ok = true;
    p.imgW = kW;
    p.imgH = kH;
    p.srcX = x;
    p.srcY = y;
    p.srcW = w;
    p.srcH = h;
    return p;
}
Shot ShotAt(const World& w, const EyePlan& p, uint64_t ms) { return ShotOf(w.m, Lens(), p, 28, ms); }

// A point of the world in a shot's kept part, in its pixels; false: behind it.
bool Project(const Shot& s, const double p[3], double at[2]) {
    const double d[3] = {p[0] - s.cam.p[0], p[1] - s.cam.p[1], p[2] - s.cam.p[2]};
    const double z = Dot(d, s.cam.f);
    if (!(z > 0)) return false;
    const Tan4 t = TanOf(s.image);
    at[0] = (Dot(d, s.cam.r) / z - t.l) / (t.r - t.l) * s.imgW - s.srcX;
    at[1] = (t.u - Dot(d, s.cam.u) / z) / (t.u - t.d) * s.imgH - s.srcY;
    return true;
}
void Point(const Shot& s, double across, double up, double depth, double out[3]) {
    for (int i = 0; i < 3; ++i) out[i] = s.cam.p[i] + depth * (across * s.cam.r[i] + up * s.cam.u[i] + s.cam.f[i]);
}

// --- The scene ----------------------------------------------------------------------------------------------

struct Image {
    std::vector<Rgb> px = std::vector<Rgb>(kW * kH);
    std::vector<float> count = std::vector<float>(kW * kH, 1.0f);
    const Rgb& At(int x, int y) const { return px[std::clamp(y, 0, kH - 1) * kW + std::clamp(x, 0, kW - 1)]; }
    Rgb Linear(float x, float y) const {
        const float fx = std::floor(x - 0.5f), fy = std::floor(y - 0.5f), a = x - 0.5f - fx, b = y - 0.5f - fy;
        const int ix = static_cast<int>(fx), iy = static_cast<int>(fy);
        Rgb o;
        for (int k = 0; k < 3; ++k)
            o.v[k] = (At(ix, iy).v[k] * (1 - a) + At(ix + 1, iy).v[k] * a) * (1 - b) +
                     (At(ix, iy + 1).v[k] * (1 - a) + At(ix + 1, iy + 1).v[k] * a) * b;
        return o;
    }
};

struct Box {
    bool on = false;
    double x = 0, y = 90, w = 24, h = 24;  // pixels
    bool Has(double px, double py) const { return on && px >= x && px < x + w && py >= y && py < y + h; }
};

// `side`: samples a pixel each way (1: as the game draws).
Image Draw(const Shot& s, const Box& box, int side) {
    const Tan4 t = TanOf(s.image);
    Image out;
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            float sum[3] = {};
            for (int j = 0; j < side; ++j)
                for (int i = 0; i < side; ++i) {
                    const double px = x + (i + 0.5) / side, py = y + (j + 0.5) / side;
                    float c[3] = {0.02f, 0.02f, 0.05f};
                    if (box.Has(px, py)) {
                        c[0] = 0.9f, c[1] = 0.6f, c[2] = 0.2f;
                    } else {
                        const double a = t.l + px * (t.r - t.l) / kW, b = t.u - py * (t.u - t.d) / kH;
                        double d[3];
                        for (int k = 0; k < 3; ++k) d[k] = a * s.cam.r[k] + b * s.cam.u[k] + s.cam.f[k];
                        if (d[1] < -0.01) {
                            const double z = s.cam.p[1] / -d[1];
                            const double gx = s.cam.p[0] + z * d[0], gz = s.cam.p[2] + z * d[2];
                            auto line = [](double v) { return v - std::floor(v / 5.0) * 5.0 < 0.12; };
                            const bool lit = line(gx) || line(gz);
                            c[0] = lit ? 0.1f : 0.05f, c[1] = lit ? 0.45f : 0.05f, c[2] = lit ? 1.0f : 0.07f;
                        }
                    }
                    for (int k = 0; k < 3; ++k) sum[k] += c[k];
                }
            for (int k = 0; k < 3; ++k) out.px[y * kW + x].v[k] = sum[k] / static_cast<float>(side * side);
        }
    return out;
}

struct Result {
    double flicker = 0;  // mean change of the error from image to image, on the floor
    double contrast = 0;  // the floor's own, against the 16-sample picture's (1: as sharp)
    double ghost = 0;    // the mean error where the box just was, over the box's contrast
    double used = 0;     // the share of the floor's pixels with more than one image in them
};

struct Setting {
    float steady = 0, soften = 0, sigma = kClipSigma;
};

// `path(t)`: the camera at image t.
template <class Path>
Result Run(const Setting& set, Path&& path, bool box) {
    constexpr int kImages = 26, kFrom = 10;
    Image hist, out;
    Shot last;
    bool have = false;
    std::vector<float> was(kW * kH, 0.0f);
    double flicker = 0, n = 0, ghost = 0, gn = 0, used = 0;
    double outSum = 0, outSq = 0, refSum = 0, refSq = 0;
    for (int t = 0; t < kImages; ++t) {
        const Shot now = ShotAt(path(t), Kept(0, 0, kW, kH), 1000 + t * 14);
        Box b;
        b.on = box;
        b.x = 20 + 6.0 * t;
        const Image src = Draw(now, b, 1), ref = Draw(now, b, 4);
        const bool history = have && Judge(&last, now) == Reset::None;
        CalmConstants c = MakeCalm(now, history ? &last : nullptr, set.steady, set.soften, 100.0f, kW, kH);
        c.clipSigma = set.sigma;
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x) {
                const Pixel p = CalmPixel(
                    c, x, y, [&](int a, int d) { return src.At(a, d); }, [&](float a, float d) { return hist.Linear(a, d); },
                    [&](int a, int d) { return hist.count[d * kW + a]; });
                out.px[y * kW + x] = p.c;
                out.count[y * kW + x] = p.count;
            }
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x) {
                const float o = Luma(out.At(x, y)), r = Luma(ref.At(x, y)), e = o - r;
                const bool floor = y > kH / 2 + 8 && !box;
                if (t >= kFrom && floor) {
                    flicker += std::fabs(e - was[y * kW + x]);
                    ++n;
                    used += out.count[y * kW + x] > 1.5f ? 1 : 0;
                    outSum += o, outSq += o * o, refSum += r, refSq += r * r;
                }
                was[y * kW + x] = e;
                if (t < kFrom || !box || b.Has(x + 0.5, y + 0.5)) continue;
                bool trail = false;
                for (int k = 1; k <= 6; ++k) {
                    Box past = b;
                    past.x = b.x - 6.0 * k;
                    trail |= past.Has(x + 0.5, y + 0.5);
                }
                if (!trail) continue;
                ghost += std::fabs(e);
                ++gn;
            }
        std::swap(hist, out);
        last = now;
        have = true;
    }
    Result r;
    if (n > 0) {
        r.flicker = flicker / n;
        r.used = used / n;
        const double vo = outSq / n - outSum / n * (outSum / n), vr = refSq / n - refSum / n * (refSum / n);
        r.contrast = std::sqrt(std::max(vo, 0.0) / std::max(vr, 1e-12));
    }
    if (gn > 0) r.ghost = ghost / gn / 0.55;
    return r;
}
}  // namespace

int main() {
    // --- The camera ---
    Check(CameraOf(At(30, -10, 5, 1, 2, 3).m).ok, "a turned, tilted and rolled camera is one");
    {
        World w = At(0, 0, 0, 0, 0, 0);
        w.m[0] = 1.2f;
        Check(!CameraOf(w.m).ok, "an axis that is not of length one: not a camera");
        w = At(0, 0, 0, 0, 0, 0);
        w.m[12] = NAN;
        Check(!CameraOf(w.m).ok, "a position that is not a number: not a camera");
        const float none[16] = {};
        Check(!CameraOf(none).ok, "all zero (no camera handed over): not a camera");
    }

    // --- When the history starts again ---
    const EyePlan whole = Kept(0, 0, kW, kH);
    {
        const Shot a = ShotAt(At(0, 0, 0, 0, 8, 0), whole, 1000), b = ShotAt(At(1, 0, 0, 0, 8, 1), whole, 1014);
        Check(Judge(nullptr, a) == Reset::First, "no last image: first");
        Check(Judge(&a, b) == Reset::None, "a turn of a degree and a metre: the history holds");
        Shot x = b;
        x.cam.ok = false;
        Check(Judge(&a, x) == Reset::NoCamera && Judge(&x, b) == Reset::NoCamera, "no camera, now or then");
        x = b;
        x.imgW = 640;
        Check(Judge(&a, x) == Reset::Changed, "another image size");
        x = b;
        x.format = 24;
        Check(Judge(&a, x) == Reset::Changed, "another format");
        x = b;
        x.ms = a.ms + kGapMs + 1;
        Check(Judge(&a, x) == Reset::Gap, "no image for longer than the gap");
        Check(Judge(&a, ShotAt(At(0, 0, 0, 0, 8, 30), whole, 1014)) == Reset::Jump, "30 m away: a cut");
        Check(Judge(&a, ShotAt(At(90, 0, 0, 0, 8, 0), whole, 1014)) == Reset::Jump, "a quarter turn: a cut");
        Check(Near(TurnDeg(a, ShotAt(At(3, 4, 0, 0, 8, 0), whole, 1)), 5.0, 0.01), "3 across and 4 up is a turn of 5 degrees");
        x = b;
        x.srcX = 1;
        x.srcW = kW - 1;
        Check(Judge(&a, x) == Reset::None, "a kept part that moved by a pixel is no reason");
    }

    // --- Where a pixel was ---
    {
        double worst = 0, worstShift = 0, least = 1e9;
        const Shot a = ShotAt(At(20, -6, 2, 100, 8, -40), Kept(31, 22, 200, 140), 1000);
        const Shot turned = ShotAt(At(21.5, -5, 3, 100, 8, -40), Kept(30, 23, 201, 139), 1014);
        const Shot moved = ShotAt(At(20.4, -6.1, 2, 100.6, 8.1, -39.2), Kept(32, 22, 200, 140), 1014);
        const CalmConstants ct = MakeCalm(turned, &a, 0.9f, 0, 100, 256, 192), cm = MakeCalm(moved, &a, 0.9f, 0, 100, 256, 192);
        const Tan4 lens = TanOf(Lens());
        for (int y = 5; y < 135; y += 13)
            for (int x = 5; x < 195; x += 17) {
                auto world = [&](const Shot& s, double depth, double p[3]) {
                    Point(s, lens.l + (x + 0.5 + s.srcX) * (lens.r - lens.l) / kW, lens.u - (y + 0.5 + s.srcY) * (lens.u - lens.d) / kH,
                          depth, p);
                };
                double p[3], want[2];
                float at[2], off = 0;
                world(turned, 7.0, p);  // near: a turn needs no depth
                if (Project(a, p, want) && Before(ct, x + 0.5f, y + 0.5f, at, &off)) {
                    worst = std::max({worst, std::fabs(at[0] - want[0]), std::fabs(at[1] - want[1])});
                    worst = std::max(worst, static_cast<double>(off));
                } else {
                    worst = 1e9;
                }
                world(moved, 100.0, p);
                if (Project(a, p, want) && Before(cm, x + 0.5f, y + 0.5f, at, &off)) {
                    const double real = std::hypot(at[0] - want[0], at[1] - want[1]);
                    worstShift = std::max(worstShift, std::fabs(real - off));
                    least = std::min(least, real);
                } else {
                    worstShift = 1e9;
                }
            }
        std::printf("      a turn: at most %.4f pixels off; the travel's shift at 100 m: at most %.4f pixels off\n", worst, worstShift);
        Check(worst < 0.01, "a turn: every pixel of the kept part is found where it was, at any distance, corners moved");
        Check(worstShift < 0.05, "travel: the shift worked out for `far` is what a thing there really had");
        // Straight ahead: nothing shifts in the middle, more to the sides.
        const Shot s0 = ShotAt(At(0, 0, 0, 0, 8, 0), whole, 1), s1 = ShotAt(At(0, 0, 0, 0, 8, 2), whole, 15);
        const CalmConstants ahead = MakeCalm(s1, &s0, 0.9f, 0, 100, kW, kH);
        float at[2], mid = 9, side = 0;
        Before(ahead, kW / 2.0f, kH / 2.0f, at, &mid);
        Before(ahead, kW - 5.0f, kH / 2.0f, at, &side);
        Check(mid < 0.01f && side > 2.0f, "boosting ahead: no shift in the middle of the view, more to its side");
        const Shot s2 = ShotAt(At(0, 0, 0, 1, 8, 0), whole, 15);
        const CalmConstants aside = MakeCalm(s2, &s0, 0.9f, 0, 100, kW, kH);
        Before(aside, kW / 2.0f, kH / 2.0f, at, &mid);
        Check(Near(mid, 1.6, 0.01), "a metre sideways: 1.6 pixels at 100 m, everywhere");
    }
    Check(MakeCalm(ShotAt(At(0, 0, 0, 0, 8, 0), whole, 1), nullptr, 0.9f, 0.5f, 100, kW, kH).flags == 0,
          "no last image: no history in the constants");

    // --- The thin-line filter ---
    {
        Rgb n[9];
        for (Rgb& p : n) p.v[0] = p.v[1] = p.v[2] = 0.3f;
        Check(Near(Soften(n, 1).v[1], 0.3, 1e-6), "a flat colour stays");
        for (int i = 0; i < 9; ++i) n[i].v[0] = n[i].v[1] = n[i].v[2] = i % 3 == 0 ? 0.0f : 1.0f;
        Check(Near(Soften(n, 1).v[1], 1.0, 1e-6), "an edge between two areas stays");
        for (int i = 0; i < 9; ++i) n[i].v[0] = n[i].v[1] = n[i].v[2] = i % 3 == 1 ? 1.0f : 0.0f;
        Check(Near(Soften(n, 1).v[1], 0.5, 1e-6) && Near(Soften(n, 0.5f).v[1], 0.75, 1e-6), "a line one pixel thin: half as bright at 1");
        n[4].v[0] = n[4].v[1] = n[4].v[2] = 0.0f;
        for (int i = 0; i < 9; ++i) n[i].v[0] = n[i].v[1] = n[i].v[2] = i / 3 == 1 && i != 4 ? 1.0f : 0.0f;
        Check(Soften(n, 1).v[1] > 0.2f, "a gap of a pixel in a thin line is partly filled");
    }

    // --- The scene of thin lines ---
    auto turning = [](int t) { return At(0.09 * t + 0.05 * std::sin(t * 1.3), -4 + 0.06 * std::sin(t * 0.9), 0.1 * std::sin(t * 0.5), 0, 8, 0); };
    auto ahead = [](int t) { return At(0.04 * std::sin(t * 1.3), -4, 0, 0, 8, 1.0 * t); };
    auto aside = [](int t) { return At(0.04 * std::sin(t * 1.3), -4, 0, 1.0 * t, 8, 0); };
    auto still = [](int) { return At(0, -4, 0, 0, 8, 0); };
    const Setting off{}, soften{0, 0.7f}, steady{0.85f, 0}, both{0.85f, 0.5f};
    auto show = [](const char* name, const Result& r, const Result& base) {
        std::printf("      %-24s flicker %.4f (%.0f%% of today's), contrast %.2f of the 16-sample picture's, history on %.0f%%\n", name,
                    r.flicker, base.flicker > 0 ? 100.0 * r.flicker / base.flicker : 0.0, r.contrast, r.used * 100);
    };
    std::printf("      turning about a third of a pixel an image:\n");
    const Result t0 = Run(off, turning, false), t1 = Run(soften, turning, false), t2 = Run(steady, turning, false),
                 t3 = Run(both, turning, false);
    show("today", t0, t0);
    show("soften 0.7", t1, t0);
    show("steady 0.85", t2, t0);
    show("steady 0.85, soften 0.5", t3, t0);
    for (const float sigma : {1.0f, 1.5f, 3.0f}) {
        const Result r = Run({0.85f, 0, sigma}, turning, false);
        char name[48];
        std::snprintf(name, sizeof(name), "steady 0.85, clamp %.1f", sigma);
        show(name, r, t0);
    }
    Check(t0.flicker > 0.005, "today: the thin lines flicker as the view turns");
    Check(t1.flicker < t0.flicker * 0.9, "soften: at least a tenth less flicker");
    Check(t2.flicker < t0.flicker * 0.7, "steady: at least 30% less flicker while turning");
    Check(t2.used > 0.95, "steady: nearly every pixel keeps a history while turning");
    std::printf("      boosting ahead, a metre an image:\n");
    const Result a0 = Run(off, ahead, false), a1 = Run(steady, ahead, false);
    show("today", a0, a0);
    show("steady 0.85", a1, a0);
    Check(a1.flicker <= a0.flicker * 1.02, "boosting ahead: no worse than today");
    std::printf("      boosting sideways, a metre an image:\n");
    const Result s0 = Run(off, aside, false), s1 = Run(steady, aside, false);
    show("today", s0, s0);
    show("steady 0.85", s1, s0);
    Check(s1.flicker <= s0.flicker * 1.02, "boosting sideways: no worse than today");
    std::printf("      a bright box moving by itself, six pixels an image, the camera still:\n");
    const Result g0 = Run(off, still, true), g1 = Run(steady, still, true);
    std::printf("      what stays behind it: today %.3f of its contrast, steady 0.85 %.3f\n", g0.ghost, g1.ghost);
    Check(g1.ghost < g0.ghost + 0.06, "steady: the box leaves less than 6% of its contrast behind it");

    std::printf("%s (%d failure(s))\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures ? 1 : 0;
}
