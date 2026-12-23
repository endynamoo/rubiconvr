#pragma once

// The spectator view worked out the slow way, for its two self-tests: each pixel's ray is followed through the room, in LOCAL and in double
// precision, straight from the Scene. It shares nothing with spectator/SpectatorMath.h's matrices or the shader but the Scene itself, where
// the window's pixels are (Fit, tested by known numbers), and the display's own rules (ui/UiMath.h ToLayer, ui/ReticleSplit.h HeadShare).

#include <cmath>
#include <cstdint>
#include <vector>

#include "aim/AimDots.h"
#include "spectator/SpectatorMath.h"
#include "ui/UiMath.h"

namespace slow {

using namespace rv;
using namespace rv::spectator;

struct D3 {
    double x = 0, y = 0, z = 0;
};
inline D3 operator+(D3 a, D3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline D3 operator-(D3 a, D3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline D3 operator*(D3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
inline double Dot(D3 a, D3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline D3 Cross(D3 a, D3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline D3 Of(Vec3 v) { return {v.x, v.y, v.z}; }
inline D3 Turn(Quat q, D3 v) {
    const double n = 1.0 / std::sqrt(double(q.x) * q.x + double(q.y) * q.y + double(q.z) * q.z + double(q.w) * q.w);
    const D3 u{q.x * n, q.y * n, q.z * n};
    const D3 c = Cross(u, v), d = Cross(u, c);
    return v + c * (2 * q.w * n) + d * 2;
}
inline D3 TurnBack(Quat q, D3 v) { return Turn(stereo::Conjugate(q), v); }

struct Uv {
    bool hit = false;
    double u = 0, v = 0;
};

// Where the ray from `o` along `d` (LOCAL) meets a layer.
inline Uv Meet(const Shape& s, D3 o, D3 d) {
    Uv r;
    const D3 lo = TurnBack(s.pose.q, o - Of(s.pose.p)), ld = TurnBack(s.pose.q, d);  // in the layer's own axes
    if (!s.curved) {
        if (!(lo.z > 0) || !(ld.z < 0)) return r;  // a quad is seen from its +Z side
        const double t = -lo.z / ld.z;
        r.u = (lo.x + ld.x * t) / s.widthM + 0.5;
        r.v = 0.5 - (lo.y + ld.y * t) / s.heightM;
    } else {
        // The far crossing of the round wall, by bisection of the distance from the axis: no formula of the shader's.
        const double flat = std::hypot(ld.x, ld.z);
        if (!(flat > 1e-12)) return r;
        const double nearest = -(lo.x * ld.x + lo.z * ld.z) / (flat * flat);
        const auto off = [&](double t) { return std::hypot(lo.x + ld.x * t, lo.z + ld.z * t) - s.radiusM; };
        if (off(nearest) > 0) return r;  // passes it by
        double a = nearest, b = nearest + 3 * (s.radiusM + 1) / flat;
        for (int i = 0; i < 80; ++i) (off(0.5 * (a + b)) > 0 ? b : a) = 0.5 * (a + b);
        if (!(a > 0)) return r;
        const D3 at = lo + ld * a;
        r.u = std::atan2(at.x, -at.z) / s.angleRad + 0.5;
        r.v = 0.5 - at.y / s.heightM;
    }
    r.hit = r.u >= 0 && r.u <= 1 && r.v >= 0 && r.v <= 1;
    return r;
}

// A picture in memory, four numbers a pixel, as stored.
struct Image {
    uint32_t w = 0, h = 0;
    std::vector<float> px;  // rgba
    const float* At(int64_t x, int64_t y) const {
        x = x < 0 ? 0 : x >= int64_t(w) ? int64_t(w) - 1 : x;
        y = y < 0 ? 0 : y >= int64_t(h) ? int64_t(h) - 1 : y;
        return &px[(size_t(y) * w + size_t(x)) * 4];
    }
    // Bilinear, as a sampler with clamped edges.
    void Tap(double u, double v, double out[4], bool srgb = false) const {
        const double x = u * w - 0.5, y = v * h - 0.5, fx = x - std::floor(x), fy = y - std::floor(y);
        for (int i = 0; i < 4; ++i) out[i] = 0;
        for (int j = 0; j < 2; ++j)
            for (int k = 0; k < 2; ++k) {
                const float* p = At(int64_t(std::floor(x)) + k, int64_t(std::floor(y)) + j);
                for (int i = 0; i < 4; ++i)
                    out[i] += (k ? fx : 1 - fx) * (j ? fy : 1 - fy) * (srgb && i < 3 ? ui::SrgbToLinear(p[i]) : p[i]);
            }
    }
};

struct Images {
    const Image* base = nullptr;
    const Image* hud = nullptr;
    const Image* atlas = nullptr;  // as stored: encoded light
};

inline double Cubic(double x) {  // Catmull-Rom
    x = std::fabs(x);
    return x < 1 ? 1.5 * x * x * x - 2.5 * x * x + 1 : x < 2 ? -0.5 * x * x * x + 2.5 * x * x - 4 * x + 2 : 0;
}

inline D3 RayThrough(const Scene& s, double px, double py) {
    const Window o = Fit(s.view, s.w, s.h);
    return Turn(s.camera.q, {o.left + px * o.step, o.top - py * o.step, -1});
}

inline void Over(double c[3], const double layer[4]) {
    for (int i = 0; i < 3; ++i) c[i] = layer[i] + c[i] * (1 - layer[3]);
}

// The display's image on one layer. part: 0 all of it, 1 the reticle's share, 2 the rest.
inline void Display(const Scene& s, const Image& hud, const Shape& on, int part, double x, double y, double c[3]) {
    const D3 o = Of(s.camera.p);
    const Uv mid = Meet(on, o, RayThrough(s, x, y));
    if (!mid.hit && (mid.u < -0.02 || mid.u > 1.02 || mid.v < -0.02 || mid.v > 1.02 || (mid.u == 0 && mid.v == 0))) return;
    const double head = ui::HeadShare(s.mask, float(mid.u), float(mid.v)), share = part == 0 ? 1 : part == 1 ? head : 1 - head;
    double sum[4] = {};
    for (int i = 0; i < 4; ++i) {
        const Uv p = Meet(on, o, RayThrough(s, x + (i & 1 ? 0.25 : -0.25), y + (i & 2 ? 0.25 : -0.25)));
        double t[4] = {0, 0, 0, s.coverage ? 0.0 : 1.0};
        if (p.hit) hud.Tap(p.u, p.v, t);
        for (int k = 0; k < 4; ++k) sum[k] += 0.25 * t[k];
    }
    const ui::Px l = ui::ToLayer({float(sum[0]), float(sum[1]), float(sum[2]), float(sum[3])},
                                 s.coverage ? ui::AlphaMode::Coverage : ui::AlphaMode::Transmittance);
    const double layer[4] = {l.r * share, l.g * share, l.b * share, l.a * share};
    Over(c, layer);
}

// The window's pixel (x, y), as stored: 0 to 1.
inline void Pixel(const Scene& s, const Images& in, uint32_t px, uint32_t py, float out[3]) {
    const double x = px + 0.5, y = py + 0.5;
    out[0] = out[1] = out[2] = 0;
    const Window o = Fit(s.view, s.w, s.h);
    if (x < o.x0 || x > o.x1 || y < o.y0 || y > o.y1) return;
    const auto light = [&](double v) { return s.linear ? (v < 0 ? 0.0 : v) : double(ui::SrgbToLinear(float(v))); };
    double c[3] = {};
    const D3 from = Of(s.camera.p);
    if (s.base == Base::Screen && in.base) {
        for (int i = 0; i < 4; ++i) {
            const Uv p = Meet(s.screen, from, RayThrough(s, x + (i & 1 ? 0.25 : -0.25), y + (i & 2 ? 0.25 : -0.25)));
            if (!p.hit || (p.u >= s.hide.l && p.u < s.hide.r && p.v >= s.hide.t && p.v < s.hide.b)) continue;
            double t[4];
            in.base->Tap(p.u, p.v, t);
            for (int k = 0; k < 3; ++k) c[k] += 0.25 * light(t[k]);
        }
    } else if (s.base == Base::Picture && in.base) {
        const D3 d = TurnBack(s.pose.q, RayThrough(s, x, y));  // by its direction: a projection layer has no distance
        if (d.z < 0) {
            const double tx = d.x / -d.z, ty = d.y / -d.z;
            const double u = (tx - s.picture.l) / (double(s.picture.r) - s.picture.l) * s.imgW - 0.5, v = (s.picture.t - ty) / (double(s.picture.t) - s.picture.b) * s.imgH - 0.5;
            // Its edge is as soft as a pixel of the window.
            const double kx = s.imgW / (double(s.picture.r) - s.picture.l), one = o.step * kx;
            const double l = (std::fmax(s.cover.l, s.picture.l) - s.picture.l) * kx, r = (std::fmin(s.cover.r, s.picture.r) - s.picture.l) * kx;
            const double t = (s.picture.t - std::fmin(s.cover.t, s.picture.t)) * kx, b = (s.picture.t - std::fmax(s.cover.b, s.picture.b)) * kx;
            double there = std::fmin(std::fmin(u + 0.5 - l, r - u - 0.5), std::fmin(v + 0.5 - t, b - v - 0.5)) / one + 0.5;
            there = there < 0 ? 0 : there > 1 ? 1 : there;
            double sum[3] = {};
            for (int j = -1; j <= 2 && there > 0; ++j)
                for (int k = -1; k <= 2; ++k) {
                    const double a = std::floor(u) + k, e = std::floor(v) + j, w = Cubic(u - a) * Cubic(v - e);
                    const float* p = in.base->At(int64_t(a), int64_t(e));
                    for (int i = 0; i < 3; ++i) sum[i] += w * p[i];
                }
            for (int i = 0; i < 3; ++i) c[i] = there * light(sum[i]);
        }
    }
    for (int m = 0; m < s.marks && in.atlas; ++m) {
        double t[4] = {};
        for (int j = 0; j < 4; ++j)
            for (int k = 0; k < 4; ++k) {
                const Uv p = Meet({s.mark[m].pose, false, s.mark[m].widthM, s.mark[m].heightM, 0, 0}, from,
                                  RayThrough(s, x + (k - 1.5) * 0.25, y + (j - 1.5) * 0.25));
                if (!p.hit) continue;
                double a[4];
                in.atlas->Tap((s.mark[m].cell + p.u) * aim::kMarkPx / aim::kAtlasW, (s.mark[m].level + p.v) * aim::kMarkPx / aim::kAtlasH, a, true);
                for (int i = 0; i < 4; ++i) t[i] += a[i] / 16;
            }
        Over(c, t);
    }
    if (s.panel && in.hud) {
        if (s.cut) Display(s, *in.hud, s.reticle, 1, x, y, c);
        Display(s, *in.hud, s.hud, s.cut ? 2 : 0, x, y, c);
    }
    for (int i = 0; i < 3; ++i) out[i] = s.linear ? float(c[i]) : ui::LinearToSrgb(float(c[i]));
}

}  // namespace slow
