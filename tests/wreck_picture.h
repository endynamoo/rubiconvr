#pragma once

// A small painter without a graphics card, to LOOK at a broken mech (docs/WRECK.md): triangles with a depth, a sun, their shadows on a
// flat ground, glowing cut faces, and contact sheets as PNG. Used by the wreck self-tests with --png <folder>.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "nstereo/PngWrite.h"
#include "wreck/WreckMath.h"
#include "wreck/WreckTypes.h"

namespace rv::wrecktest {

using namespace rv::wreck;

struct View {
    V3 eye{11, 5, 13}, look{0, 3.6f, 0};
    float fov = 42;  // degrees, up and down
};

class Picture {
public:
    int w, h;
    Picture(int wide, int high) : w(wide), h(high), z_(static_cast<size_t>(wide) * high, 1e9f), c_(static_cast<size_t>(wide) * high) {}

    void Begin(const View& v) {
        v_ = v;
        ahead_ = Unit(v.look - v.eye);
        right_ = Unit(Cross(ahead_, {0, 1, 0}));
        up_ = Cross(right_, ahead_);
        k_ = 0.5f * static_cast<float>(h) / std::tan(v.fov * 0.5f * 0.017453293f);
        std::fill(z_.begin(), z_.end(), 1e9f);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const V3 d = Unit(ahead_ * k_ + right_ * (static_cast<float>(x) + 0.5f - w * 0.5f) + up_ * (h * 0.5f - 0.5f - static_cast<float>(y)));
                V3 c = Mix({0.50f, 0.56f, 0.62f}, {0.30f, 0.38f, 0.50f}, std::clamp(d.y * 2, 0.0f, 1.0f));
                if (d.y < -1e-4f) {
                    const float t = -v.eye.y / d.y;
                    const V3 p = v.eye + d * t;
                    // A square every two metres.
                    const auto line = [&](float q) { return std::fabs(q / 2 - std::round(q / 2)) * 2 < 0.02f + t * 0.0012f; };
                    c = line(p.x) || line(p.z) ? V3{0.30f, 0.29f, 0.27f} : V3{0.40f, 0.385f, 0.36f};
                    c = Mix(c, {0.50f, 0.56f, 0.62f}, std::clamp((t - 25) / 90, 0.0f, 1.0f));
                    z_[static_cast<size_t>(y) * w + x] = t * Dot(d, ahead_);
                }
                c_[static_cast<size_t>(y) * w + x] = c;
            }
    }
    // Where the sun is blocked: once for every triangle, before any is painted.
    void Shadow(V3 a, V3 b, V3 c) {
        const auto down = [](V3 p) { return V3{p.x - kSun.x / kSun.y * p.y, 0.004f, p.z - kSun.z / kSun.y * p.y}; };
        if (a.y < 0 && b.y < 0 && c.y < 0) return;
        Paint(down(a), down(b), down(c), {}, 0, true);
    }
    void Triangle(V3 a, V3 b, V3 c, V3 colour, float glow = 0) { Paint(a, b, c, colour, glow, false); }

    std::vector<uint8_t> Bytes() const {
        std::vector<uint8_t> o(static_cast<size_t>(w) * h * 4, 255);
        for (size_t i = 0; i < c_.size(); ++i) {
            const float v[3] = {c_[i].x, c_[i].y, c_[i].z};
            for (int k = 0; k < 3; ++k) o[i * 4 + k] = static_cast<uint8_t>(std::clamp(std::pow(std::max(v[k], 0.0f), 0.8f), 0.0f, 1.0f) * 255);
        }
        return o;
    }

private:
    static constexpr V3 kSun{0.45f, 0.80f, 0.40f};
    void Paint(V3 a, V3 b, V3 c, V3 colour, float glow, bool shadow) {
        const V3 p[3] = {a - v_.eye, b - v_.eye, c - v_.eye};
        float x[3], y[3], z[3];
        for (int i = 0; i < 3; ++i) {
            z[i] = Dot(p[i], ahead_);
            if (!(z[i] > 0.1f)) return;
            x[i] = w * 0.5f + Dot(p[i], right_) * k_ / z[i];
            y[i] = h * 0.5f - Dot(p[i], up_) * k_ / z[i];
        }
        const float area = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
        if (std::fabs(area) < 1e-9f) return;
        V3 n = Unit(Cross(b - a, c - a));
        if (Dot(n, a - v_.eye) > 0) n = -n;
        const float light = 0.35f + 0.75f * std::max(0.0f, Dot(n, Unit(kSun))) + 0.12f * std::max(0.0f, n.y);
        V3 paint = Mix(colour * light, {1.6f, 0.62f + 0.5f * glow, 0.18f * glow}, std::clamp(glow, 0.0f, 1.0f));
        const int x0 = std::max(0, static_cast<int>(std::min({x[0], x[1], x[2]}))), x1 = std::min(w - 1, static_cast<int>(std::max({x[0], x[1], x[2]})) + 1);
        const int y0 = std::max(0, static_cast<int>(std::min({y[0], y[1], y[2]}))), y1 = std::min(h - 1, static_cast<int>(std::max({y[0], y[1], y[2]})) + 1);
        for (int j = y0; j <= y1; ++j)
            for (int i = x0; i <= x1; ++i) {
                const float px = static_cast<float>(i) + 0.5f, py = static_cast<float>(j) + 0.5f;
                const float s = ((x[1] - px) * (y[2] - py) - (y[1] - py) * (x[2] - px)) / area, t = ((x[2] - px) * (y[0] - py) - (y[2] - py) * (x[0] - px)) / area,
                            u = 1 - s - t;
                if (s < 0 || t < 0 || u < 0) continue;
                const float d = 1 / (s / z[0] + t / z[1] + u / z[2]);
                const size_t at = static_cast<size_t>(j) * w + i;
                if (shadow) {
                    if (d < z_[at] - 0.03f || d > z_[at] + 0.05f || z_[at] > 1e8f) continue;
                    c_[at] = {0.19f, 0.19f, 0.20f};
                    continue;
                }
                if (d >= z_[at]) continue;
                z_[at] = d;
                c_[at] = paint;
            }
    }
    View v_;
    V3 ahead_, right_, up_;
    float k_ = 1;
    std::vector<float> z_;
    std::vector<V3> c_;
};

// Pictures side by side, `across` in a row.
inline bool SaveSheet(const std::string& path, const std::vector<Picture>& all, int across) {
    if (all.empty()) return false;
    const int w = all[0].w, h = all[0].h, gap = 4, rows = (static_cast<int>(all.size()) + across - 1) / across;
    const uint32_t W = static_cast<uint32_t>(across * (w + gap) + gap), H = static_cast<uint32_t>(rows * (h + gap) + gap);
    std::vector<uint8_t> px(static_cast<size_t>(W) * H * 4, 255);
    for (size_t i = 0; i < all.size(); ++i) {
        const std::vector<uint8_t> b = all[i].Bytes();
        const size_t x = static_cast<size_t>(gap + static_cast<int>(i) % across * (w + gap)), y = static_cast<size_t>(gap + static_cast<int>(i) / across * (h + gap));
        for (int j = 0; j < h; ++j)
            std::copy(b.begin() + static_cast<std::ptrdiff_t>(j) * w * 4, b.begin() + static_cast<std::ptrdiff_t>(j + 1) * w * 4,
                      px.begin() + static_cast<std::ptrdiff_t>(((y + j) * W + x) * 4));
    }
    const std::string png = rv::nstereo::EncodePng(W, H, [&](uint32_t y) { return px.data() + static_cast<size_t>(y) * W * 4; });
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") || !f) return false;
    const bool ok = std::fwrite(png.data(), 1, png.size(), f) == png.size();
    std::fclose(f);
    return ok;
}

// Every vertex of a body as posed, the cuts' new ones after a draw's own.
inline std::vector<std::vector<V3>> PosedWith(const Body& body, const Broken* broken) {
    std::vector<std::vector<V3>> at(body.parts.size());
    for (size_t d = 0; d < body.parts.size(); ++d) {
        const Part& p = body.parts[d];
        for (size_t v = 0; v < p.bind.size(); ++v) {
            V3 q;
            for (int k = 0; k < 4; ++k)
                if (p.weight[v][k] > 0 && p.joint[v][k] < p.palette.size()) q += Apply(p.palette[p.joint[v][k]], p.bind[v]) * p.weight[v][k];
            at[d].push_back(q);
        }
        if (broken)
            for (const NewVertex& n : broken->parts[d].added) at[d].push_back(Mix(at[d][n.a], at[d][n.b], n.t));
    }
    return at;
}

// The broken body with each piece where its Rigid has it. `heat`: 1 just cut, 0 cold. `tint`: each piece a colour of its own.
inline void PaintBroken(Picture* to, const Body& body, const V3* look, const Broken& broken, const std::vector<Rigid>& where, float heat, bool tint) {
    const std::vector<std::vector<V3>> at = PosedWith(body, &broken);
    auto place = [&](size_t piece, V3 p) { return piece < where.size() ? Apply(where[piece], p) : p; };
    for (int go = 0; go < 2; ++go) {
        for (size_t d = 0; d < broken.parts.size(); ++d)
            for (size_t i = 0; i < broken.parts[d].index.size(); ++i) {
                V3 c = look[d];
                if (tint) {
                    Dice dice(i * 7 + 3);
                    c = Mix(c, {dice.Between(0.15f, 0.9f), dice.Between(0.15f, 0.9f), dice.Between(0.15f, 0.9f)}, 0.6f);
                }
                const std::vector<uint32_t>& v = broken.parts[d].index[i];
                for (size_t k = 0; k + 2 < v.size(); k += 3) {
                    const V3 a = place(i, at[d][v[k]]), b = place(i, at[d][v[k + 1]]), e = place(i, at[d][v[k + 2]]);
                    if (go) to->Triangle(a, b, e, c);
                    else to->Shadow(a, b, e);
                }
            }
        if (!go) continue;
        for (const Cap& c : broken.caps)
            for (size_t k = 0; k + 2 < c.index.size(); k += 3) {
                const size_t p = static_cast<size_t>(c.piece);
                const uint32_t *v = &c.index[k];
                const float edge = c.edge.empty() ? 0 : (c.edge[v[0]] + c.edge[v[1]] + c.edge[v[2]]) / 3;
                to->Triangle(place(p, c.at[v[0]]), place(p, c.at[v[1]]), place(p, c.at[v[2]]), {0.13f, 0.12f, 0.12f},
                             std::clamp(heat * (1.15f - edge * 1.2f), 0.0f, 1.0f));
            }
    }
}

}  // namespace rv::wrecktest
