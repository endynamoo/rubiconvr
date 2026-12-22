#pragma once

// Native stereo's headset-side math (DESIGN.md 5b item 1; NATIVE-STEREO-RESEARCH.md P5/P7): poses,
// each eye's off-axis field of view, the eye offset from the head, a reversed-Z off-axis projection,
// the per-eye render size and the test pattern's geometry. Pure (no Windows, D3D or OpenXR code):
// tests/stereo_math_selftest.cpp.
//
// Conventions (OpenXR's): right-handed, metres, +X right, +Y up, -Z forward. A pose maps a point
// from its own space into the parent space (LOCAL): p' = q * p + t. Field of view: four angles in
// radians, angleLeft and angleDown negative for a view that sees both sides of its axis. Matrices
// are row-major with COLUMN vectors (clip = M * view): m[row][col]. A row-vector engine (DirectXMath)
// takes the transpose.
//
// The eye size follows the launcher's per-eye mode (feat/headset-resolution, src/launcher/
// GameResolution.h RenderMode::PerEye): the headset's recommended eye size times launcher.ini's
// "scale" (default 100, 50..200 in steps of 10), each side rounded to 8, the largest side at most 16384.
// The projection follows Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
// docs/NATIVE-STEREO.md B12-B (the off-axis frustum, EyeProjection), written here from the formulas.

#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>

namespace rv::stereo {

struct Vec3 {
    float x = 0, y = 0, z = 0;
};
struct Quat {
    float x = 0, y = 0, z = 0, w = 1;
};
struct Pose {
    Quat q;
    Vec3 p;
};
// Radians, as XrFovf.
struct Fov {
    float angleLeft = 0, angleRight = 0, angleUp = 0, angleDown = 0;
};
// One eye's view: where it is in LOCAL and what it sees.
struct EyeView {
    Pose pose;
    Fov fov;
};

inline Vec3 Add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 Sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 Scale(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline Vec3 Cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float Length(Vec3 a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }
inline Quat Conjugate(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }

// v' = q v q*: v + 2w (u x v) + 2 u x (u x v), u = q's vector part.
inline Vec3 Rotate(Quat q, Vec3 v) {
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 c = Cross(u, v);
    const Vec3 d = Cross(u, c);
    return Add(v, Add(Scale(c, 2.0f * q.w), Scale(d, 2.0f)));
}

// A point of the pose's own space into the parent's, and back.
inline Vec3 ToParent(const Pose& pose, Vec3 v) { return Add(Rotate(pose.q, v), pose.p); }
inline Vec3 ToLocal(const Pose& pose, Vec3 v) { return Rotate(Conjugate(pose.q), Sub(v, pose.p)); }

// ---- The eyes and the head -------------------------------------------------------------------

// The eye's position in the head's own space (the head's x is right): the offset the game's camera
// adds to its head position for this eye (M2/M3).
inline Vec3 EyeOffsetInHead(const Pose& head, const Pose& eye) { return ToLocal(head, eye.p); }

// The distance between the eyes (the runtime's own IPD), from the two located views.
inline float Ipd(const Pose& left, const Pose& right) { return Length(Sub(right.p, left.p)); }

// The head between the eyes, when VIEW space could not be located: the eyes' midpoint and the left
// eye's orientation (both eyes look the same way on every current headset; canted displays keep
// their own pose per eye anyway).
inline Pose MidPose(const Pose& left, const Pose& right) {
    return {left.q, Scale(Add(left.p, right.p), 0.5f)};
}

// ---- Matrices --------------------------------------------------------------------------------

struct Mat4 {
    float m[4][4] = {};
};

inline Mat4 Identity() {
    Mat4 r;
    for (int i = 0; i < 4; ++i) r.m[i][i] = 1.0f;
    return r;
}

inline Vec3 TransformPoint(const Mat4& a, Vec3 v, float* wOut = nullptr) {
    const float x = a.m[0][0] * v.x + a.m[0][1] * v.y + a.m[0][2] * v.z + a.m[0][3];
    const float y = a.m[1][0] * v.x + a.m[1][1] * v.y + a.m[1][2] * v.z + a.m[1][3];
    const float z = a.m[2][0] * v.x + a.m[2][1] * v.y + a.m[2][2] * v.z + a.m[2][3];
    const float w = a.m[3][0] * v.x + a.m[3][1] * v.y + a.m[3][2] * v.z + a.m[3][3];
    if (wOut) *wOut = w;
    return {x, y, z};
}

// The pose as a matrix (its space into the parent's) and the view matrix (the parent's into the eye's
// own: the inverse).
inline Mat4 PoseMatrix(const Pose& pose) {
    const Vec3 ex = Rotate(pose.q, {1, 0, 0}), ey = Rotate(pose.q, {0, 1, 0}), ez = Rotate(pose.q, {0, 0, 1});
    Mat4 r = Identity();
    r.m[0][0] = ex.x; r.m[1][0] = ex.y; r.m[2][0] = ex.z;
    r.m[0][1] = ey.x; r.m[1][1] = ey.y; r.m[2][1] = ey.z;
    r.m[0][2] = ez.x; r.m[1][2] = ez.y; r.m[2][2] = ez.z;
    r.m[0][3] = pose.p.x; r.m[1][3] = pose.p.y; r.m[2][3] = pose.p.z;
    return r;
}

inline Mat4 ViewMatrix(const Pose& pose) {
    const Vec3 ex = Rotate(pose.q, {1, 0, 0}), ey = Rotate(pose.q, {0, 1, 0}), ez = Rotate(pose.q, {0, 0, 1});
    Mat4 r = Identity();
    r.m[0][0] = ex.x; r.m[0][1] = ex.y; r.m[0][2] = ex.z;
    r.m[1][0] = ey.x; r.m[1][1] = ey.y; r.m[1][2] = ey.z;
    r.m[2][0] = ez.x; r.m[2][1] = ez.y; r.m[2][2] = ez.z;
    r.m[0][3] = -(ex.x * pose.p.x + ex.y * pose.p.y + ex.z * pose.p.z);
    r.m[1][3] = -(ey.x * pose.p.x + ey.y * pose.p.y + ey.z * pose.p.z);
    r.m[2][3] = -(ez.x * pose.p.x + ez.y * pose.p.y + ez.z * pose.p.z);
    return r;
}

// The eye's off-axis projection with REVERSED Z (D3D clip z in 0..1: the near plane at 1, the far
// plane, or infinity, at 0). With l, r, u, d the tangents of angleLeft, angleRight, angleUp, angleDown
// (l and d negative) and the view space's -Z forward (w = -z):
//
//   | 2/(r-l)   0         (r+l)/(r-l)   0 |
//   | 0         2/(u-d)   (u+d)/(u-d)   0 |
//   | 0         0         A             B |     finite far f: A = n/(f-n), B = n f/(f-n)
//   | 0         0         -1            0 |     infinite (far <= 0): A = 0, B = n
//
// so x/w = (2 x/(-z) - (r+l)) / (r-l): -1 on the left edge, +1 on the right; y likewise (+1 at the
// top); z/w = 1 at z = -n and n/(-z) toward 0 for an infinite far plane.
inline Mat4 ProjectionReversedZ(const Fov& fov, float nearM, float farM = 0.0f) {
    const float l = std::tan(fov.angleLeft), r = std::tan(fov.angleRight);
    const float u = std::tan(fov.angleUp), d = std::tan(fov.angleDown);
    Mat4 m;
    m.m[0][0] = 2.0f / (r - l);
    m.m[0][2] = (r + l) / (r - l);
    m.m[1][1] = 2.0f / (u - d);
    m.m[1][2] = (u + d) / (u - d);
    if (farM > nearM) {
        m.m[2][2] = nearM / (farM - nearM);
        m.m[2][3] = nearM * farM / (farM - nearM);
    } else {
        m.m[2][2] = 0.0f;
        m.m[2][3] = nearM;
    }
    m.m[3][2] = -1.0f;
    return m;
}

// ---- The eye's pixels ------------------------------------------------------------------------

struct Pixel {
    float u = 0, v = 0;     // from the image's top-left, in pixels
    float pxPerM = 0;       // how many pixels one metre at that depth covers (sideways)
    bool inFront = false;   // false: behind the eye (not drawn)
};

// A point in LOCAL to the eye's image (width x height pixels) seen with `view`.
inline Pixel ProjectToPixel(const EyeView& view, Vec3 world, uint32_t width, uint32_t height) {
    Pixel px;
    const Vec3 e = ToLocal(view.pose, world);
    if (!(e.z < -1e-4f)) return px;
    const float l = std::tan(view.fov.angleLeft), r = std::tan(view.fov.angleRight);
    const float u = std::tan(view.fov.angleUp), d = std::tan(view.fov.angleDown);
    const float tx = e.x / -e.z, ty = e.y / -e.z;
    px.u = (tx - l) / (r - l) * static_cast<float>(width);
    px.v = (u - ty) / (u - d) * static_cast<float>(height);
    px.pxPerM = static_cast<float>(width) / ((r - l) * -e.z);
    px.inFront = true;
    return px;
}

// A level pose at the head between two eyes, turned only by the head's heading (yaw), for things
// placed "in front of the player" (the test pattern). False when looking almost straight up or down.
inline bool LevelAnchor(const Pose& left, const Pose& right, Pose* out) {
    const Pose mid = MidPose(left, right);
    const Vec3 f = Rotate(mid.q, {0, 0, -1});
    const float len = std::sqrt(f.x * f.x + f.z * f.z);
    if (!(len > 0.05f)) return false;
    const float a = std::atan2(-f.x / len, -f.z / len);  // a yaw a turns -Z into (-sin a, 0, -cos a)
    out->q = {0, std::sin(a * 0.5f), 0, std::cos(a * 0.5f)};
    out->p = mid.p;
    return true;
}

// ---- The eye's size (launcher.ini "scale") ---------------------------------------------------

inline constexpr int kScaleDefault = 100;
inline constexpr int kScaleMin = 50;
inline constexpr int kScaleMax = 200;
inline constexpr int kScaleStep = 10;
inline constexpr int kMaxSide = 16384;

inline int ClampScale(int percent) {
    if (percent < kScaleMin) return kScaleMin;
    if (percent > kScaleMax) return kScaleMax;
    return (percent + kScaleStep / 2) / kScaleStep * kScaleStep;
}

// "scale=N" from launcher.ini's text (";" and "#" start comments; the first scale= line counts;
// spaces around the key and value allowed). Missing or not a number: the default.
inline int ScaleFromIni(std::string_view text) {
    while (!text.empty()) {
        const size_t eol = text.find('\n');
        std::string_view line = text.substr(0, eol);
        text = eol == std::string_view::npos ? std::string_view{} : text.substr(eol + 1);
        auto trim = [](std::string_view s) {
            while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
            while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
            return s;
        };
        line = trim(line);
        if (line.empty() || line.front() == ';' || line.front() == '#') continue;
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos || trim(line.substr(0, eq)) != "scale") continue;
        const std::string_view value = trim(line.substr(eq + 1));
        if (value.empty() || value.size() > 6) return kScaleDefault;
        int n = 0;
        for (char c : value) {
            if (c < '0' || c > '9') return kScaleDefault;
            n = n * 10 + (c - '0');
        }
        return ClampScale(n);
    }
    return kScaleDefault;
}

struct EyeSize {
    uint32_t width = 0, height = 0;
};

inline uint32_t RoundTo8(double v) { return static_cast<uint32_t>(v / 8.0 + 0.5) * 8u; }

// The launcher's per-eye rule: the recommended size times the percentage, each side to a multiple
// of 8, the larger side at most 16384 (the eye's shape kept).
inline EyeSize PerEyeSize(uint32_t recommendedW, uint32_t recommendedH, int percent) {
    if (!recommendedW || !recommendedH) return {};
    const double s = ClampScale(percent) / 100.0;
    double w = recommendedW * s, h = recommendedH * s;
    const double big = w > h ? w : h;
    if (big > kMaxSide) w *= kMaxSide / big, h *= kMaxSide / big;
    return {RoundTo8(w), RoundTo8(h)};
}

// ---- The test pattern (rubiconvr_stereo_test.txt) --------------------------------------------
// Drawn with clears only (no shader): rectangles of one colour each.
//
// - A wall of dots 2 m ahead of `anchor` (a level pose in LOCAL: the head's place and heading when
//   the pattern started, then lazily following it as M1's screen does, xr/PanelFollow.h, since LOCAL's own origin may face behind the player), facing it: 21 x 21 dots 0.2 m apart (4 x 4 m), each
//   4 cm wide, white; the middle one and the four corners bigger and yellow. Placed in the world and
//   drawn with each eye's own pose and FOV, so with both eyes open the dots fuse into ONE wall at 2 m
//   that stays put when the head turns. Doubled dots: the pose or the FOV an eye got is wrong.
// - Each eye's own marker, fixed in its image: the LEFT eye a red "L" in its upper left, the RIGHT
//   eye a blue square in its upper right. Closing one eye leaves that eye's marker only.

struct Rect {
    int32_t left = 0, top = 0, right = 0, bottom = 0;
};

enum class PatternColour { Dot, BigDot, Marker };

struct PatternRect {
    Rect r;
    PatternColour colour = PatternColour::Dot;
};

inline constexpr float kWallDistanceM = 2.0f;
inline constexpr int kWallDots = 21;
inline constexpr float kWallSpacingM = 0.2f;
inline constexpr float kDotM = 0.04f;
inline constexpr float kBigDotM = 0.1f;

// A square of `sizeM` at `world`, clipped to the image; false when it is behind the eye or outside.
inline bool DotRect(const EyeView& view, Vec3 world, float sizeM, uint32_t width, uint32_t height, Rect* out) {
    const Pixel p = ProjectToPixel(view, world, width, height);
    if (!p.inFront) return false;
    float half = 0.5f * sizeM * p.pxPerM;
    if (half < 1.0f) half = 1.0f;
    const float l = p.u - half, t = p.v - half, r = p.u + half, b = p.v + half;
    if (r <= 0.0f || b <= 0.0f || l >= static_cast<float>(width) || t >= static_cast<float>(height)) return false;
    auto clampTo = [](float v, uint32_t most) {
        if (v < 0.0f) return 0;
        if (v > static_cast<float>(most)) return static_cast<int32_t>(most);
        return static_cast<int32_t>(v);
    };
    out->left = clampTo(l, width);
    out->top = clampTo(t, height);
    out->right = clampTo(r, width);
    out->bottom = clampTo(b, height);
    return out->right > out->left && out->bottom > out->top;
}

// The pattern's rectangles for eye 0 (left) or 1 (right), drawn over the background in order.
inline std::vector<PatternRect> TestPattern(const EyeView& view, int eye, uint32_t width, uint32_t height,
                                            const Pose& anchor = {}) {
    std::vector<PatternRect> out;
    out.reserve(kWallDots * kWallDots + 2);
    const int half = kWallDots / 2;
    for (int row = -half; row <= half; ++row) {
        for (int col = -half; col <= half; ++col) {
            const bool big = (row == 0 && col == 0) || ((row == -half || row == half) && (col == -half || col == half));
            const Vec3 w = ToParent(anchor, {col * kWallSpacingM, row * kWallSpacingM, -kWallDistanceM});
            PatternRect pr;
            pr.colour = big ? PatternColour::BigDot : PatternColour::Dot;
            if (DotRect(view, w, big ? kBigDotM : kDotM, width, height, &pr.r)) out.push_back(pr);
        }
    }
    // The eye's marker, in image space, about a twelfth of the image from the top and side.
    const int32_t W = static_cast<int32_t>(width), H = static_cast<int32_t>(height);
    const int32_t s = (W < H ? W : H) / 12, bar = s / 4 > 1 ? s / 4 : 1;
    const int32_t top = H / 5;
    if (eye == 0) {
        const int32_t left = W / 5;
        out.push_back({{left, top, left + bar, top + s}, PatternColour::Marker});           // L's upright
        out.push_back({{left, top + s - bar, left + s * 2 / 3, top + s}, PatternColour::Marker});  // L's foot
    } else {
        const int32_t right = W - W / 5;
        out.push_back({{right - s, top, right, top + s}, PatternColour::Marker});
    }
    return out;
}

}  // namespace rv::stereo
