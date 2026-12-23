#pragma once

// The aim dots (docs/HAND-RAY.md 4): for each gun a short faint line out of its muzzle and, asked for, a small mark far along it,
// drawn by the headset's own compositor (xr/XrAimDots.h). Here: the switch file's words, where the two go in the
// player's space, how they fade, and their picture. Pure (no Windows, D3D or OpenXR code): hand_ray_selftest.
//
// rubiconvr_aim_dots.txt, next to the game's exe, re-read once a second. No file, or no `on`: nothing.
//   on | off
//   dot on | off             the mark (off: the gun is aimed, not a dot)
//   size 0.35                degrees across, whatever the distance
//   distance 130             metres along the ray, while nobody knows where it meets the world (aim/HandRayStore.h)
//   line 8 | off             the line, from the muzzle to this many metres past it, fainter all the way
//   bright 60                the line's strength, percent (in steps of 20)
//   late auto | 0 | 1 | 2    how many game frames after its solve an arm is drawn: the line waits for the gun, never leads it
//   run71                    as it was then: the mark on, a line of 14 m at full strength, nothing waited for
//   fade 35 60 | off         degrees between the ray and the way the head looks: full up to the first, gone from the second
//   blades on | off          an arm with an energy blade shows them too
//   plain                    as it was before: a dot of 0.5 degrees at 60 m, no line, no fading, on blades too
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
    bool dot = false;
    float sizeDeg = 0.35f;
    float distanceM = 130.0f;
    float lineM = 8.0f;        // 0: no line
    float bright = 0.6f;       // the line's
    int late = -1;             // game frames; -1: as the ray says (ViewRay::late)
    float fadeFromDeg = 35, fadeToDeg = 60;  // the second 0: no fading
    bool blades = false;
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
        else if (w[0] == "plain" && w.size() == 1) {
            c.dot = c.blades = true;
            c.sizeDeg = 0.5f;
            c.distanceM = 60;
            c.lineM = c.fadeFromDeg = c.fadeToDeg = 0;
            c.late = 0;
        } else if (w[0] == "run71" && w.size() == 1) {
            c.dot = true;
            c.lineM = 14;
            c.bright = 1;
            c.late = 0;
        } else if (w[0] == "bright") {
            float percent = 0;
            if (w.size() == 2 && number(w[1], 1.0f, 100.0f, &percent)) c.bright = percent / 100;
            else error("bright takes a percentage, 1 to 100");
        } else if (w[0] == "late") {
            if (w.size() == 2 && w[1] == "auto") c.late = -1;
            else if (w.size() == 2 && (w[1] == "0" || w[1] == "1" || w[1] == "2")) c.late = w[1][0] - '0';
            else error("late takes auto, 0, 1 or 2 game frames");
        } else if ((w[0] == "dot" || w[0] == "blades") && w.size() == 2 && (w[1] == "on" || w[1] == "off")) {
            (w[0] == "dot" ? c.dot : c.blades) = w[1] == "on";
        } else if (w[0] == "line") {
            if (w.size() == 2 && w[1] == "off") c.lineM = 0;
            else if (w.size() != 2 || !number(w[1], 1.0f, 500.0f, &c.lineM)) error("line takes off, or metres, 1 to 500");
        } else if (w[0] == "fade") {
            float a = 0, b = 0;
            if (w.size() == 2 && w[1] == "off") c.fadeFromDeg = c.fadeToDeg = 0;
            else if (w.size() == 3 && number(w[1], 0, 179, &a) && number(w[2], 1, 180, &b) && a < b) {
                c.fadeFromDeg = a;
                c.fadeToDeg = b;
            } else {
                error("fade takes off, or two angles, the first the smaller (0 to 180)");
            }
        }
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
            error("not a word of this file (on, off, dot, size, distance, line, bright, late, fade, blades, plain, run71, colour)");
        }
    }
    return r;
}

// ---- The place ------------------------------------------------------------------------------------------------------

inline constexpr int kMarkPx = 32;             // one mark's square in the texture
inline constexpr float kMarkRadiusPx = 12.0f;  // the mark's own radius in it (the rest is clear)
inline constexpr float kLinePx = 6.0f;         // the line's lit width in a square of the same size

// The rotation whose axes are x, y and z (unit, at right angles, z = x cross y).
inline stereo::Quat FromXyz(stereo::Vec3 x, stereo::Vec3 y, stereo::Vec3 z) {
    const float t = x.x + y.y + z.z;
    if (t > 0) {
        const float s = std::sqrt(t + 1) * 2;
        return {(y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s, 0.25f * s};
    }
    if (x.x > y.y && x.x > z.z) {
        const float s = std::sqrt(1 + x.x - y.y - z.z) * 2;
        return {0.25f * s, (y.x + x.y) / s, (z.x + x.z) / s, (y.z - z.y) / s};
    }
    if (y.y > z.z) {
        const float s = std::sqrt(1 + y.y - x.x - z.z) * 2;
        return {(y.x + x.y) / s, 0.25f * s, (z.y + y.z) / s, (z.x - x.z) / s};
    }
    const float s = std::sqrt(1 + z.z - x.x - y.y) * 2;
    return {(z.x + x.z) / s, (z.y + y.z) / s, 0.25f * s, (x.y - y.x) / s};
}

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
    d.pose.q = FromXyz(x, y, z);
    const float half = 0.5f * sizeDeg * 0.017453292519943295f;
    d.sizeM = 2 * d.distanceM * std::tan(half) * static_cast<float>(kMarkPx) / (2 * kMarkRadiusPx);
    return d;
}

// The line: a quad `widthM` wide and `lengthM` long whose +Y runs along the ray and whose flat side is turned to the head.
struct LinePlace {
    stereo::Pose pose;
    float widthM = 0, lengthM = 0;  // the player's metres; 0: not shown (the head is on the line itself)
};

inline constexpr float kLineWidthM = 0.045f;  // AC metres: the lit part; about 0.6 degrees across at the muzzle

inline LinePlace PlaceLine(const ViewRay& ray, const stereo::Pose& head, float metres, float eyeScale) {
    LinePlace l;
    const float one = 1.0f / (eyeScale > 1e-3f ? eyeScale : 1.0f);
    const stereo::Pose base{camwrite::XrYawOnly(ray.ref.q), ray.ref.p};
    const camwrite::V3 a = ray.origin * one, b = (ray.origin + ray.dir * metres) * one;
    const stereo::Vec3 from = stereo::ToParent(base, {a.x, a.y, -a.z}), to = stereo::ToParent(base, {b.x, b.y, -b.z});
    stereo::Vec3 y = stereo::Sub(to, from);
    const float length = stereo::Length(y);
    if (!(length > 1e-3f) || !std::isfinite(length)) return l;
    y = stereo::Scale(y, 1.0f / length);
    l.pose.p = stereo::Scale(stereo::Add(from, to), 0.5f);
    stereo::Vec3 x = stereo::Cross(y, stereo::Sub(head.p, l.pose.p));
    const float side = stereo::Length(x);
    if (!(side > 1e-3f)) return l;  // it is looked along: no side to show
    x = stereo::Scale(x, 1.0f / side);
    l.pose.q = FromXyz(x, y, stereo::Cross(x, y));
    l.widthM = kLineWidthM * one * static_cast<float>(kMarkPx) / kLinePx;
    l.lengthM = length;
    return l;
}

// How much of the marks is shown: a gun held where the player looks shows them in full, one that hangs down not at all.
inline float Raised(const ViewRay& ray, const stereo::Pose& head, const DotConfig& c) {
    if (!(c.fadeToDeg > 0)) return 1;
    const camwrite::V3 look = camwrite::InStartFrame(ray.ref, stereo::Rotate(head.q, {0, 0, -1}));
    const float dot = look.x * ray.dir.x + look.y * ray.dir.y + look.z * ray.dir.z;
    const float deg = std::acos(dot < -1 ? -1.0f : dot > 1 ? 1.0f : dot) * 57.29577951308232f;
    const float t = (c.fadeToDeg - deg) / (c.fadeToDeg - c.fadeFromDeg);
    return t < 0 ? 0.0f : t > 1 ? 1.0f : t;
}

// ---- All of a gun's marks -----------------------------------------------------------------------------------------------

// One of them: a cell of the texture below, on a quad.
struct MarkQuad {
    int cell = 0, level = 0;  // its column (0, 1 the hands' marks, 2, 3 their lines) and its row (LevelFor)
    stereo::Pose pose;        // LOCAL
    float widthM = 0, heightM = 0;
};

inline int LevelFor(float share);

// The line and the mark of `hand`'s ray, as they belong on the picture seen from `head`: 0 to 2 of them, the line first. `metres`: how far along
// the ray the mark is.
inline int PlaceMarks(int hand, const ViewRay& ray, const stereo::Pose& head, const DotConfig& c, float metres, float eyeScale, MarkQuad out[2]) {
    int n = 0;
    const float raised = Raised(ray, head, c);  // 0: the gun hangs down, or points far off to the side
    const int lineLevel = LevelFor(raised * c.bright), dotLevel = LevelFor(raised);
    if (c.lineM > 0 && lineLevel >= 0) {
        const LinePlace l = PlaceLine(ray, head, c.lineM, eyeScale);
        if (l.lengthM > 0 && std::isfinite(l.widthM)) out[n++] = {2 + hand, lineLevel, l.pose, l.widthM, l.lengthM};
    }
    if (c.dot && dotLevel >= 0) {
        const DotPlace d = PlaceDot(ray, head, metres, eyeScale, c.sizeDeg);
        if (d.sizeM > 0 && std::isfinite(d.sizeM)) out[n++] = {hand, dotLevel, d.pose, d.sizeM, d.sizeM};
    }
    return n;
}

// ---- The picture --------------------------------------------------------------------------------------------------------

// One texture for all of it, drawn once: a row for each strength (a quad layer has none of its own), in each row the left
// hand's mark, the right hand's, and their two lines.
inline constexpr int kLevels = 5;
inline constexpr int kAtlasW = 4 * kMarkPx, kAtlasH = kLevels * kMarkPx;

inline float LevelShare(int level) { return static_cast<float>(kLevels - level) / kLevels; }
// The row for a strength of 0..1; -1: too faint to show.
inline int LevelFor(float share) {
    if (!(share > 0.5f / kLevels)) return -1;
    const int level = kLevels - static_cast<int>(share * kLevels + 0.5f);
    return level < 0 ? 0 : level > kLevels - 1 ? kLevels - 1 : level;
}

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

// One texel of a hand's line: the muzzle at the bottom, the far end at the top; brightest a little past the muzzle, then
// fainter all the way, and never more than kLineShare, so that it is seen beside the gun and not instead of it.
inline constexpr float kLineShare = 0.5f;
inline Texel LineTexel(int x, int y, uint32_t rgb) {
    const float across = std::fabs(static_cast<float>(x) + 0.5f - 0.5f * static_cast<float>(kMarkPx));
    const float side = 1 - across / (0.5f * kLinePx + 0.5f);
    const float along = (static_cast<float>(kMarkPx - 1 - y)) / static_cast<float>(kMarkPx - 1);  // 0 at the muzzle, 1 far
    const float in = along * 10 < 1 ? along * 10 : 1.0f, out = (1 - along) * (1 - along);
    const float lit = side <= 0 ? 0.0f : kLineShare * (side * 1.6f < 1 ? side * 1.6f : 1.0f) * in * out;
    Texel t;
    t.r = FromSrgb(static_cast<float>((rgb >> 16) & 255) / 255.0f) * lit;
    t.g = FromSrgb(static_cast<float>((rgb >> 8) & 255) / 255.0f) * lit;
    t.b = FromSrgb(static_cast<float>(rgb & 255) / 255.0f) * lit;
    t.a = lit;
    return t;
}

// The texture's texel.
inline Texel AtlasTexel(int x, int y, const uint32_t rgb[2]) {
    const int cell = x / kMarkPx, level = y / kMarkPx, u = x % kMarkPx, v = y % kMarkPx;
    Texel t = cell < 2 ? MarkTexel(cell, u, v, rgb[cell]) : LineTexel(u, v, rgb[cell - 2]);
    const float share = LevelShare(level);
    return {t.r * share, t.g * share, t.b * share, t.a * share};
}

}  // namespace rv::aim
