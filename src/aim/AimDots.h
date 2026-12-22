#pragma once

// The aim dots (docs/HAND-RAY.md 4): a small mark for each hand where its gun points, drawn by the headset's own
// compositor (xr/XrAimDots.h). Here: the switch file's words, where a mark goes in the player's space, and its
// picture. Pure (no Windows, D3D or OpenXR code): hand_ray_selftest.
//
// rubiconvr_aim_dots.txt, next to the game's exe, re-read once a second. No file, or no `on`: nothing.
//   on | off
//   size 0.5                 degrees across, whatever the distance
//   distance 60              metres along the ray, while nobody knows where it meets the world (aim/HandRayStore.h)
//   colour RRGGBB [RRGGBB]   the left's ring and the right's dot (one: both)

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "aim/HandRayStore.h"
#include "camwrite/CamMath.h"
#include "xr/StereoMath.h"

namespace rv::aim {

inline constexpr const wchar_t* kDotsFile = L"rubiconvr_aim_dots.txt";

struct DotConfig {
    bool on = false;
    float sizeDeg = 0.5f;
    float distanceM = 60.0f;
    uint32_t colour[2] = {0x7FE3FF, 0xFFC27A};  // sRGB: a pale blue, a pale orange
    bool operator==(const DotConfig&) const = default;
};

struct DotParse {
    DotConfig config;
    std::string errors;
};

inline DotParse ParseDots(std::string_view text) {
    DotParse r;
    int lineNo = 0;
    auto error = [&](const char* what) {
        r.errors += (r.errors.empty() ? "" : "; ") + ("line " + std::to_string(lineNo) + ": " + what);
    };
    auto number = [](const std::string& s, float lo, float hi, float* out) {
        char* end = nullptr;
        const float v = std::strtof(s.c_str(), &end);
        if (s.empty() || *end || !(v >= lo) || !(v <= hi)) return false;
        *out = v;
        return true;
    };
    auto colour = [](const std::string& s, uint32_t* out) {
        if (s.size() != 6 || s.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return false;
        *out = static_cast<uint32_t>(std::strtoul(s.c_str(), nullptr, 16));
        return true;
    };
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(start, end - start);
        start = end + 1;
        ++lineNo;
        line = line.substr(0, line.find('#'));
        std::vector<std::string> w;
        for (size_t i = 0; i < line.size();) {
            const size_t a = line.find_first_not_of(" \t\r=,", i);
            if (a == std::string_view::npos) break;
            size_t b = line.find_first_of(" \t\r=,", a);
            if (b == std::string_view::npos) b = line.size();
            w.emplace_back(line.substr(a, b - a));
            i = b;
        }
        if (w.empty()) continue;
        DotConfig& c = r.config;
        if (w[0] == "on" && w.size() == 1) c.on = true;
        else if (w[0] == "off" && w.size() == 1) c.on = false;
        else if (w[0] == "size") {
            if (w.size() != 2 || !number(w[1], 0.05f, 10.0f, &c.sizeDeg)) error("size takes degrees, 0.05 to 10");
        } else if (w[0] == "distance") {
            if (w.size() != 2 || !number(w[1], 1.0f, 5000.0f, &c.distanceM)) error("distance takes metres, 1 to 5000");
        } else if (w[0] == "colour" || w[0] == "color") {
            uint32_t v[2] = {};
            if ((w.size() == 2 && colour(w[1], &v[0]) && colour(w[1], &v[1])) || (w.size() == 3 && colour(w[1], &v[0]) && colour(w[2], &v[1]))) {
                c.colour[0] = v[0];
                c.colour[1] = v[1];
            } else {
                error("colour takes one or two colours as RRGGBB");
            }
        } else {
            error("not a word of this file (on, off, size, distance, colour)");
        }
    }
    return r;
}

// ---- The place ------------------------------------------------------------------------------------------------------

inline constexpr int kMarkPx = 32;             // one mark's square in the texture
inline constexpr float kMarkRadiusPx = 12.0f;  // the mark's own radius in it (the rest is clear)

struct DotPlace {
    stereo::Pose pose;   // OpenXR LOCAL; the quad's +Z faces the head
    float sizeM = 0;     // the quad's width and height (the mark is kMarkRadiusPx * 2 / kMarkPx of it)
    float distanceM = 0; // from the head, the player's metres
};

// The point `metres` along the ray, in the player's own space: the ray is in the view base's frame from the AC's eyes
// (AC metres), the eyes sit at the head's reference, and `eyeScale` AC metres of view are one of the player's. So each
// eye sees the mark where the game draws that point of the world for it, whatever the head has done since.
inline DotPlace PlaceDot(const ViewRay& ray, const stereo::Pose& head, float metres, float eyeScale, float sizeDeg) {
    DotPlace d;
    const camwrite::V3 at = (ray.origin + ray.dir * metres) * (1.0f / (eyeScale > 1e-3f ? eyeScale : 1.0f));
    d.pose.p = stereo::ToParent({camwrite::XrYawOnly(ray.ref.q), ray.ref.p}, {at.x, at.y, -at.z});
    stereo::Vec3 z = stereo::Sub(head.p, d.pose.p);
    d.distanceM = stereo::Length(z);
    if (!(d.distanceM > 1e-3f)) return d;
    z = stereo::Scale(z, 1.0f / d.distanceM);
    // Upright; straight above or below the head: the head's own up.
    stereo::Vec3 x = stereo::Cross({0, 1, 0}, z);
    if (stereo::Length(x) < 1e-3f) x = stereo::Cross(stereo::Rotate(head.q, {0, 1, 0}), z);
    if (stereo::Length(x) < 1e-6f) x = {1, 0, 0};
    x = stereo::Scale(x, 1.0f / stereo::Length(x));
    const stereo::Vec3 y = stereo::Cross(z, x);
    const stereo::Quat upright = [&] {
        // The rotation whose axes are x, y, z.
        const float t = x.x + y.y + z.z;
        stereo::Quat q;
        if (t > 0) {
            const float s = std::sqrt(t + 1) * 2;
            q = {(y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s, 0.25f * s};
        } else if (x.x > y.y && x.x > z.z) {
            const float s = std::sqrt(1 + x.x - y.y - z.z) * 2;
            q = {0.25f * s, (y.x + x.y) / s, (z.x + x.z) / s, (y.z - z.y) / s};
        } else if (y.y > z.z) {
            const float s = std::sqrt(1 + y.y - x.x - z.z) * 2;
            q = {(y.x + x.y) / s, 0.25f * s, (z.y + y.z) / s, (z.x - x.z) / s};
        } else {
            const float s = std::sqrt(1 + z.z - x.x - y.y) * 2;
            q = {(z.x + x.z) / s, (z.y + y.z) / s, 0.25f * s, (x.y - y.x) / s};
        }
        return q;
    }();
    d.pose.q = upright;
    const float half = 0.5f * sizeDeg * 0.017453292519943295f;
    d.sizeM = 2 * d.distanceM * std::tan(half) * static_cast<float>(kMarkPx) / (2 * kMarkRadiusPx);
    return d;
}

// ---- The picture --------------------------------------------------------------------------------------------------------

struct Texel {
    float r = 0, g = 0, b = 0, a = 0;  // linear light, premultiplied
};

inline float FromSrgb(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
inline float ToSrgb(float v) { return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f; }

// One texel of a hand's mark: the left a ring, the right a filled dot, both with a dark edge so that they show against
// a bright sky and a dark floor alike.
inline Texel MarkTexel(int hand, int x, int y, uint32_t rgb) {
    const float c = 0.5f * static_cast<float>(kMarkPx);
    const float dx = static_cast<float>(x) + 0.5f - c, dy = static_cast<float>(y) + 0.5f - c;
    const float d = std::sqrt(dx * dx + dy * dy);
    auto inside = [d](float radius) {  // one texel of softness
        const float t = radius + 0.5f - d;
        return t < 0 ? 0.0f : t > 1 ? 1.0f : t;
    };
    const float dark = (hand == 0 ? inside(kMarkRadiusPx) - inside(5.0f) : inside(kMarkRadiusPx)) * 0.55f;
    const float lit = (hand == 0 ? inside(10.5f) - inside(6.5f) : inside(8.5f)) * 0.95f;
    Texel t;
    t.r = FromSrgb(static_cast<float>((rgb >> 16) & 255) / 255.0f) * lit;
    t.g = FromSrgb(static_cast<float>((rgb >> 8) & 255) / 255.0f) * lit;
    t.b = FromSrgb(static_cast<float>(rgb & 255) / 255.0f) * lit;
    t.a = lit + dark * (1 - lit);
    return t;
}

}  // namespace rv::aim
