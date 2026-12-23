#pragma once

// The spectator view (docs/VR-UI.md 8): the game's window shows what the pilot sees with one eye. The headset puts the eye's picture and our
// layers together by itself; nobody can record that. Here the same is worked out for the window: for each of its pixels the ray through the
// spectator's camera, and where that ray meets each layer: the picture (by direction, as a projection layer), flat quads, cylinders seen
// from inside. In the order and the blending of the headset: base, the guns' lines, the reticle, the display; premultiplied, in linear light.
//
// Spaces are OpenXR's: LOCAL, metres, +X right, +Y up, -Z ahead. A picture's directions are tangents (left and down negative).
//
// This file turns a Scene (everything in LOCAL) into the shader's Constants (everything in the camera's own axes, a quad and the picture as a
// 3 x 3 matrix each). SpectatorShaders.h draws them; spectator_pass_selftest holds that against a slow ray tracer that knows only the Scene.
// Pure (no Windows, D3D or OpenXR code): spectator_selftest.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "aim/AimDots.h"
#include "camwrite/CamMath.h"
#include "spectator/SpectatorConfig.h"
#include "ui/HudPlace.h"
#include "ui/ReticleSplit.h"
#include "xr/StereoMath.h"
#include "xr/StereoPose.h"

namespace rv::spectator {

using stereo::Pose;
using stereo::Quat;
using stereo::Vec3;
using ui::Tangents;

inline constexpr float kRad = 0.017453292519943295f;

// ---- Turns ---------------------------------------------------------------------------------------------------

inline Quat Times(const Quat& a, const Quat& b) { return camwrite::Mul(a, b); }  // b first
inline Pose Times(const Pose& a, const Pose& b) { return {Times(a.q, b.q), stereo::ToParent(a, b.p)}; }
inline float AngleDeg(const Quat& a, const Quat& b) {
    const Quat d = Times(stereo::Conjugate(a), b);
    return 2 * std::atan2(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z), std::fabs(d.w)) / kRad;
}
inline Quat Slerp(const Quat& a, Quat b, float t) {
    float dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (dot < 0) b = {-b.x, -b.y, -b.z, -b.w}, dot = -dot;
    float wa = 1 - t, wb = t;
    if (dot < 0.9995f) {
        const float angle = std::acos(dot), s = std::sin(angle);
        wa = std::sin((1 - t) * angle) / s;
        wb = std::sin(t * angle) / s;
    }
    Quat q{a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb};
    const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return {q.x / n, q.y / n, q.z / n, q.w / n};
}
inline Pose PoseOf(const ui::LayerPose& p) { return {{p.q.x, p.q.y, p.q.z, p.q.w}, {p.px, p.py, p.pz}}; }

// ---- What the window shows ------------------------------------------------------------------------------------

// The part of an eye's picture that is surely drawn and goes to the headset (upscale/StereoUpscaleMath.h PlanEye: the eye's own view and a
// margin; beyond it, with `cut`, there is the other eye's last picture). `picture` not known: the eye's view alone.
inline constexpr float kMarginDeg = 5.0f;
inline Tangents Seen(const stereo::Fov& eye, const Tangents& picture, float marginDeg = kMarginDeg) {
    const float m = marginDeg * kRad;
    Tangents t = ui::TangentsOf(eye.angleLeft - m, eye.angleRight + m, eye.angleUp + m, eye.angleDown - m);
    if (picture.Known())
        t = {(std::max)(t.l, picture.l), (std::min)(t.r, picture.r), (std::min)(t.t, picture.t), (std::max)(t.b, picture.b)};
    return t;
}

// `wide`: the window full, straight ahead in its middle (where the reticle is), as large as fits into `within`, or `fovDeg` across if that fits.
inline Tangents WideView(const Tangents& within, uint32_t w, uint32_t h, float fovDeg = 0) {
    const float tall = w ? static_cast<float>(h) / static_cast<float>(w) : 0.5625f;
    float x = (std::min)(-within.l, within.r);
    if (fovDeg > 0) x = (std::min)(x, std::tan(0.5f * fovDeg * kRad));
    x = (std::min)(x, (std::min)(within.t, -within.b) / tall);
    return {-x, x, x * tall, -x * tall};
}

// `eye`: all that eye sees, without the rows its picture does not reach.
inline Tangents EyeView(const stereo::Fov& eye, const Tangents& picture) { return Seen(eye, picture, 0); }

// Where a view lies in the window: as large as fits, in the middle. The pixels outside x0 to x1, y0 to y1 stay black.
struct Window {
    float left = 0, top = 0, step = 0;  // the tangents at the window's upper left corner, and a pixel's
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};
inline Window Fit(const Tangents& v, uint32_t w, uint32_t h) {
    Window o;
    const float fw = static_cast<float>(w), fh = static_cast<float>(h);
    o.step = (std::max)((v.r - v.l) / fw, (v.t - v.b) / fh);
    o.left = 0.5f * (v.l + v.r) - 0.5f * fw * o.step;
    o.top = 0.5f * (v.t + v.b) + 0.5f * fh * o.step;
    o.x0 = std::round((v.l - o.left) / o.step);
    o.x1 = std::round((v.r - o.left) / o.step);
    o.y0 = std::round((o.top - v.t) / o.step);
    o.y1 = std::round((o.top - v.b) / o.step);
    return o;
}

// ---- The scene ------------------------------------------------------------------------------------------------

struct Shape {
    Pose pose;  // a quad's middle, seen from its +Z; a cylinder's centre, its axis +Y, its middle on -Z, seen from inside
    bool curved = false;
    float widthM = 0, heightM = 0;      // widthM: a quad's
    float radiusM = 0, angleRad = 0;    // a cylinder's
};

using aim::MarkQuad;  // of the guns: a cell of their little texture on a quad
inline constexpr int kMostMarks = 4;

enum class Base : uint32_t { Black = 0, Picture, Screen };

struct Scene {
    uint32_t w = 0, h = 0;  // the window's picture
    Tangents view;
    Pose camera;
    Base base = Base::Black;
    // Picture: imgW x imgH pixels cover `picture` from `pose`; only `cover` of it is looked at. Screen: the whole image on `screen`.
    Pose pose;
    Tangents picture, cover;
    uint32_t imgW = 0, imgH = 0;
    Shape screen;
    ui::Rect hide{};
    // The game's display: one image on two layers when `cut` (ui/ReticleSplit.h).
    bool panel = false, cut = false;
    Shape hud, reticle;
    ui::Mask mask;
    bool coverage = false;  // its alpha is the coverage, not what shines through
    int marks = 0;
    MarkQuad mark[kMostMarks];
    bool linear = false;    // the images hold linear light (half floats), not display code
};

inline Shape ShapeOf(const ui::HudPlace& h) {
    return {PoseOf(h.pose), h.curved != 0, h.widthM, h.heightM, h.radiusM, h.angleDeg * kRad};
}
// The reticle's layer, the whole image on it (ui::PlaceHead places the drawn part of it in the same plane).
inline Shape ReticleShape(const Pose& head, const ui::HeadView& at, float distanceM) {
    const ui::HeadQuad q = ui::PlaceHead(at, {0, 0, 1, 1}, 1, 1, distanceM);
    return {Times(head, Pose{{}, {q.x, q.y, q.z}}), false, q.widthM, q.heightM, 0, 0};
}

// ---- The shader's numbers -------------------------------------------------------------------------------------

struct Surface {
    // On the ray (tx, ty, 1), tangents in the camera's axes. A quad: (u w, v w, w), seen where w > 0. A cylinder: the ray in its own axes,
    // and in the fourth column where the camera stands there.
    float row[3][4] = {};
    float kind = 0, radius2 = 0, perAngle = 0, perHeight = 0;  // kind 0: none, 1: a quad, 2: a cylinder
};

struct Constants {  // as the shader's cbuffer has them, in rows of four
    float out[4] = {};      // Window's left, top, step; the base
    float rect[4] = {};     // Window's x0 y0 x1 y1
    float pic[3][4] = {};   // the ray to the texture's pixels (times w)
    float cover[4] = {};    // what of it is looked at: left top right bottom, its pixels
    float last[4] = {};     // its last pixel x, y; its pixels one of the window's is wide; linear light
    Surface screen, hud, reticle, mark[kMostMarks];
    float cell[kMostMarks][4] = {};  // left, top of the mark's cell and its size, in the texture's 0 to 1
    float flags[4] = {};    // the display is there, cut, how many marks, its alpha is what shines through
    ui::Rect region, messages, hints, hide;
    float at[4] = {};       // the mask's reticle under lock: u, v, radius; aspect
    float soft[4] = {};     // the mask's
};
static_assert(sizeof(Surface) == 64 && sizeof(Constants) % 16 == 0 && sizeof(Constants) <= 1024);

namespace detail {
struct Mat3 {
    Vec3 x, y, z;  // columns: where the axes go
};
inline Mat3 Axes(const Quat& q) { return {stereo::Rotate(q, {1, 0, 0}), stereo::Rotate(q, {0, 1, 0}), stereo::Rotate(q, {0, 0, 1})}; }
inline float Dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
}  // namespace detail

inline Surface MakeSurface(const Shape& s, const Pose& camera) {
    Surface o;
    if (s.curved) {
        if (!(s.radiusM > 0) || !(s.angleRad > 0) || !(s.heightM > 0)) return o;
        const Quat turn = Times(stereo::Conjugate(s.pose.q), camera.q);
        const detail::Mat3 m = detail::Axes(turn);
        const Vec3 from = stereo::ToLocal(s.pose, camera.p);
        const float rows[3][4] = {{m.x.x, m.y.x, -m.z.x, from.x}, {m.x.y, m.y.y, -m.z.y, from.y}, {m.x.z, m.y.z, -m.z.z, from.z}};
        std::copy(&rows[0][0], &rows[0][0] + 12, &o.row[0][0]);
        o.kind = 2;
        o.radius2 = s.radiusM * s.radiusM;
        o.perAngle = 1 / s.angleRad;
        o.perHeight = 1 / s.heightM;
        return o;
    }
    if (!(s.widthM > 0) || !(s.heightM > 0)) return o;
    const detail::Mat3 m = detail::Axes(Times(stereo::Conjugate(camera.q), s.pose.q));
    const Vec3 p = stereo::ToLocal(camera, s.pose.p);
    const float k = detail::Dot(p, m.z);
    if (!(k < 0)) return o;  // seen from behind, or edge on
    // The ray d meets the plane at t = k / d.z' (z' = d along the quad's +Z). u - 1/2 = (t d - p) . x / width; times -z' everything is linear in d.
    const float px = detail::Dot(p, m.x), py = detail::Dot(p, m.y);
    const Vec3 u{(-k * m.x.x + px * m.z.x) / s.widthM - 0.5f * m.z.x, (-k * m.x.y + px * m.z.y) / s.widthM - 0.5f * m.z.y,
                 (-k * m.x.z + px * m.z.z) / s.widthM - 0.5f * m.z.z};
    const Vec3 v{(k * m.y.x - py * m.z.x) / s.heightM - 0.5f * m.z.x, (k * m.y.y - py * m.z.y) / s.heightM - 0.5f * m.z.y,
                 (k * m.y.z - py * m.z.z) / s.heightM - 0.5f * m.z.z};
    const float size = 1 / std::fabs(k);  // the numbers about 1, whatever the distance
    const float rows[3][4] = {{u.x * size, u.y * size, -u.z * size, 0}, {v.x * size, v.y * size, -v.z * size, 0}, {-m.z.x * size, -m.z.y * size, m.z.z * size, 0}};
    std::copy(&rows[0][0], &rows[0][0] + 12, &o.row[0][0]);
    o.kind = 1;
    return o;
}

// A rectangle of the image, in its pixels.
struct Area {
    uint32_t x = 0, y = 0, w = 0, h = 0;
};

// The ray to the image's own pixels.
inline void PictureRows(const Scene& s, float rows[3][3]) {
    const detail::Mat3 m = detail::Axes(Times(stereo::Conjugate(s.pose.q), s.camera.q));
    const float qx[3] = {m.x.x, m.y.x, -m.z.x}, qy[3] = {m.x.y, m.y.y, -m.z.y}, qz[3] = {m.x.z, m.y.z, -m.z.z};
    const float kx = static_cast<float>(s.imgW) / (s.picture.r - s.picture.l), ky = static_cast<float>(s.imgH) / (s.picture.t - s.picture.b);
    for (int i = 0; i < 3; ++i) {
        const float w = -qz[i];
        rows[0][i] = (qx[i] - s.picture.l * w) * kx;
        rows[1][i] = (s.picture.t * w - qy[i]) * ky;
        rows[2][i] = w;
    }
}

// `cover` in the image's pixels.
inline void CoverPixels(const Scene& s, float out[4]) {
    const float kx = static_cast<float>(s.imgW) / (s.picture.r - s.picture.l), ky = static_cast<float>(s.imgH) / (s.picture.t - s.picture.b);
    const float w = static_cast<float>(s.imgW), h = static_cast<float>(s.imgH);
    out[0] = std::clamp((s.cover.l - s.picture.l) * kx, 0.0f, w);
    out[1] = std::clamp((s.picture.t - s.cover.t) * ky, 0.0f, h);
    out[2] = std::clamp((s.cover.r - s.picture.l) * kx, 0.0f, w);
    out[3] = std::clamp((s.picture.t - s.cover.b) * ky, 0.0f, h);
}

// The part of the image the window needs: what has to be smoothed. Empty: none of it.
inline Area Needed(const Scene& s) {
    if (s.base != Base::Picture || !s.imgW || !s.imgH || !s.picture.Known()) return {};
    float m[3][3], c[4];
    PictureRows(s, m);
    CoverPixels(s, c);
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = 0; i < 4; ++i) {
        const float x = i & 1 ? s.view.r : s.view.l, y = i & 2 ? s.view.t : s.view.b;
        const float w = m[2][0] * x + m[2][1] * y + m[2][2];
        if (!(w > 0.05f)) {  // turned far from the picture
            x0 = y0 = -1e9f, x1 = y1 = 1e9f;
            break;
        }
        const float u = (m[0][0] * x + m[0][1] * y + m[0][2]) / w, v = (m[1][0] * x + m[1][1] * y + m[1][2]) / w;
        x0 = (std::min)(x0, u), x1 = (std::max)(x1, u), y0 = (std::min)(y0, v), y1 = (std::max)(y1, v);
    }
    x0 = std::floor((std::max)(x0 - 3, c[0])), y0 = std::floor((std::max)(y0 - 3, c[1]));
    x1 = std::ceil((std::min)(x1 + 3, c[2])), y1 = std::ceil((std::min)(y1 + 3, c[3]));
    if (!(x1 > x0) || !(y1 > y0)) return {};
    return {static_cast<uint32_t>(x0), static_cast<uint32_t>(y0), static_cast<uint32_t>(x1 - x0), static_cast<uint32_t>(y1 - y0)};
}

// `held`: the part of the image the texture holds, its first pixel at the texture's own (the whole image: 0, 0, imgW, imgH).
inline Constants MakeConstants(const Scene& s, const Area& held) {
    Constants c;
    const Window o = Fit(s.view, s.w, s.h);
    c.out[0] = o.left, c.out[1] = o.top, c.out[2] = o.step;
    c.rect[0] = o.x0, c.rect[1] = o.y0, c.rect[2] = o.x1, c.rect[3] = o.y1;
    Base base = s.base;
    if (base == Base::Picture && (!s.picture.Known() || !s.imgW || !s.imgH || !held.w || !held.h)) base = Base::Black;
    c.out[3] = static_cast<float>(base);
    if (base == Base::Picture) {
        float m[3][3];
        PictureRows(s, m);
        const float dx = static_cast<float>(held.x), dy = static_cast<float>(held.y);
        for (int i = 0; i < 3; ++i) {
            c.pic[0][i] = m[0][i] - dx * m[2][i];
            c.pic[1][i] = m[1][i] - dy * m[2][i];
            c.pic[2][i] = m[2][i];
        }
        CoverPixels(s, c.cover);
        c.cover[0] -= dx, c.cover[2] -= dx, c.cover[1] -= dy, c.cover[3] -= dy;
        c.last[0] = static_cast<float>(held.w) - 1, c.last[1] = static_cast<float>(held.h) - 1;
        c.last[2] = o.step * static_cast<float>(s.imgW) / (s.picture.r - s.picture.l);
    }
    if (base == Base::Screen) c.screen = MakeSurface(s.screen, s.camera);
    c.last[3] = s.linear ? 1.0f : 0.0f;
    if (s.panel) {
        c.hud = MakeSurface(s.hud, s.camera);
        if (s.cut) c.reticle = MakeSurface(s.reticle, s.camera);
    }
    const int marks = std::clamp(s.marks, 0, kMostMarks);
    for (int i = 0; i < marks; ++i) {
        c.mark[i] = MakeSurface({s.mark[i].pose, false, s.mark[i].widthM, s.mark[i].heightM, 0, 0}, s.camera);
        const float cw = static_cast<float>(aim::kMarkPx) / aim::kAtlasW, ch = static_cast<float>(aim::kMarkPx) / aim::kAtlasH;
        c.cell[i][0] = static_cast<float>(s.mark[i].cell) * cw, c.cell[i][1] = static_cast<float>(s.mark[i].level) * ch;
        c.cell[i][2] = cw, c.cell[i][3] = ch;
    }
    c.flags[0] = s.panel ? 1.0f : 0.0f;
    c.flags[1] = s.panel && s.cut ? 1.0f : 0.0f;
    c.flags[2] = static_cast<float>(marks);
    c.flags[3] = s.coverage ? 0.0f : 1.0f;
    c.region = s.mask.region, c.messages = s.mask.messages, c.hints = s.mask.hints, c.hide = s.hide;
    c.at[0] = s.mask.u, c.at[1] = s.mask.v, c.at[2] = s.mask.radius, c.at[3] = s.mask.aspect;
    c.soft[0] = s.mask.soft;
    return c;
}

// ---- `calm`: the spectator's camera evens out the head's small movements -------------------------------------------

inline constexpr float kCalmRoomDeg = 2.5f;  // how far it may be from the head's own; the view is that much narrower

// The view with room to move in.
inline Tangents Narrowed(const Tangents& v, float deg) {
    const float half = std::atan(v.r) - deg * kRad;
    const float k = half > 0.1f ? std::tan(half) / v.r : 1.0f;
    return {v.l * k, v.r * k, v.t * k, v.b * k};
}

class Calm {
public:
    void Forget() { have_ = false; }
    // The head (or its eye) turned as `q`, `dt` seconds after the last one. Slow while it is near, quick when it falls behind.
    Quat Step(const Quat& q, float dt) {
        if (!have_ || !(dt > 0) || dt > 0.25f || AngleDeg(at_, q) > 20) {
            have_ = true;
            return at_ = q;
        }
        const float off = AngleDeg(at_, q);
        const float tau = 0.30f / (1 + off * off);  // seconds
        at_ = Slerp(at_, q, 1 - std::exp(-dt / tau));
        const float left = AngleDeg(at_, q);
        if (left > kCalmRoomDeg) at_ = Slerp(q, at_, kCalmRoomDeg / left);
        return at_;
    }
    Quat Last(const Quat& q) const { return have_ ? at_ : q; }

private:
    bool have_ = false;
    Quat at_;
};

// Whether every corner of `view` from a camera turned `camera` is inside `cover` of the picture turned `pose`.
inline bool Inside(const Tangents& view, const Quat& camera, const Quat& pose, const Tangents& cover) {
    const Quat turn = Times(stereo::Conjugate(pose), camera);
    for (int i = 0; i < 4; ++i) {
        const Vec3 d = stereo::Rotate(turn, {i & 1 ? view.r : view.l, i & 2 ? view.t : view.b, -1});
        if (!(d.z < 0)) return false;
        const float x = d.x / -d.z, y = d.y / -d.z;
        constexpr float kSlack = 1e-4f;
        if (x < cover.l - kSlack || x > cover.r + kSlack || y > cover.t + kSlack || y < cover.b - kSlack) return false;
    }
    return true;
}
// The turn nearest to `camera` that shows no edge of the picture.
inline Quat KeptInside(const Tangents& view, const Quat& camera, const Quat& pose, const Tangents& cover) {
    if (Inside(view, camera, pose, cover)) return camera;
    float good = 0, bad = 1;
    for (int i = 0; i < 8; ++i) {
        const float t = 0.5f * (good + bad);
        (Inside(view, Slerp(pose, camera, t), pose, cover) ? good : bad) = t;
    }
    return Slerp(pose, camera, good);
}

// ---- One headset frame's layers ------------------------------------------------------------------------------------

// What the XR thread submitted, for the Present thread. Written in every headset frame that shows something.
struct Layers {
    uint64_t tickMs = 0;
    stereo::HeadSnapshot head;  // LOCAL, for the moment it is shown
    uint32_t eyes = 0;          // the base is the eyes' pictures; 0: the screen of menus and scenes
    Shape screen;
    uint32_t hud = 0;           // the display is on a layer of its own
    ui::HudPlace place;
    uint32_t cut = 0;           // ... and the reticle on another
    ui::ReticleConfig reticle;
    uint32_t marks = 0;         // the guns' marks may show
    aim::DotConfig dots;
};

// The last ones, by their headset frame: a picture is drawn from the head of one headset frame, and the layers of that very frame belong to it.
class History {
public:
    static constexpr uint64_t kKept = 32;  // a game at 30 a second under a headset at 120, three game frames back
    void Write(const Layers& l) {  // one thread
        box_[l.head.frameId % kKept].Write(l);
        newest_.store(l.head.frameId + 1, std::memory_order_release);
    }
    bool Newest(Layers* out) const {
        for (int tries = 0; tries < 4; ++tries) {
            const uint64_t n = newest_.load(std::memory_order_acquire);
            if (!n) return false;
            if (box_[(n - 1) % kKept].Read(out)) return true;
        }
        return false;
    }
    // The one of headset frame `frame`; the newest when it is not there (any more).
    bool Of(uint64_t frame, Layers* out) const { return (box_[frame % kKept].Read(out) && out->head.frameId == frame) || Newest(out); }

private:
    stereo::SeqBox<Layers> box_[kKept];
    std::atomic<uint64_t> newest_{0};  // 1 + its headset frame; 0: none
};

// Two places for a picture that is drawn into the window one Present after it was taken: by then the camera guard has said whether the headset
// shows it (render/NsReplay.h), and one it keeps back never flashes in a recording.
class TwoPlaces {
public:
    int Free() const { return shown_ == 0 ? 1 : 0; }  // to take one in
    void Took(int place) { taken_ = place; }
    // At the next Present. `good`: it may be shown; else the one before stays.
    void Next(bool good) {
        if (taken_ >= 0 && good) shown_ = taken_;
        taken_ = -1;
    }
    int Taken() const { return taken_; }
    int Shown() const { return shown_; }  // -1: none yet
    void Clear() { shown_ = taken_ = -1; }

private:
    int shown_ = -1, taken_ = -1;
};

// ---- From what is known at a Present to the scene -----------------------------------------------------------------------

// A picture taken from the window at the Present before this one, and what belongs to it.
struct Taken {
    bool eye = false;            // an eye's; else the whole of a menu or a scene
    bool now = false;            // drawn just now; false: it stands (the pause menu), and the head looks round
    stereo::EyeView drawn;       // an eye's: the camera and the lens it was drawn with
    Layers layers;               // of its own headset frame; of the newest one when it stands
    uint32_t w = 0, h = 0;
    bool hud = false;            // with an image of the display
    uint32_t hudW = 0, hudH = 0;
    Tangents hudView;            // what the picture under the display covers (for the reticle's layer)
    ui::LockMark lock;
    bool coverage = false;
    int marks = 0;
    MarkQuad mark[kMostMarks];
    bool linear = false;
};

// Kept from Present to Present.
struct Kept {
    Tangents picture;  // the last eye's picture's: menus are shown as wide as play
    Shape screen;      // where the menus' screen last was
    Calm calm;
    int64_t at = 0;    // the display time of the last frame shown
};

inline Scene SceneFor(const Config& c, const Taken& t, uint32_t w, uint32_t h, Kept* kept) {
    Scene s;
    s.w = w, s.h = h;
    s.imgW = t.w, s.imgH = t.h;
    s.linear = t.linear;
    const Layers& l = t.layers;
    const stereo::EyeView& eye = l.head.eye[c.eye & 1];
    if (t.eye) kept->picture = ui::TangentsOf(t.drawn.fov.angleLeft, t.drawn.fov.angleRight, t.drawn.fov.angleUp, t.drawn.fov.angleDown);
    if (!l.eyes) kept->screen = l.screen;
    const Tangents& picture = kept->picture;
    const Tangents seen = Seen(eye.fov, picture);
    const bool asked = c.wide && c.fovDeg > 0;
    s.cover = asked && picture.Known() ? picture : seen;
    s.view = !c.wide ? EyeView(eye.fov, picture) : WideView(asked && !picture.Known() ? Tangents{-9, 9, 9, -9} : s.cover, w, h, c.fovDeg);
    s.camera = t.eye && t.now ? t.drawn.pose : eye.pose;
    const float dt = kept->at && l.head.displayTime > kept->at ? static_cast<float>(static_cast<double>(l.head.displayTime - kept->at) * 1e-9) : 0.0f;
    if (c.calm) {
        s.view = Narrowed(s.view, kCalmRoomDeg);
        // The same moment again (the window is quicker than the headset): the camera rests.
        const Quat turn = dt > 0 || !kept->at ? kept->calm.Step(s.camera.q, dt) : kept->calm.Last(s.camera.q);
        s.camera.q = t.eye && t.now ? KeptInside(s.view, turn, t.drawn.pose.q, s.cover) : turn;
    } else {
        kept->calm.Forget();
    }
    if (l.head.displayTime > kept->at || kept->at - l.head.displayTime > 1'000'000'000) kept->at = l.head.displayTime;
    if (t.eye) {
        s.base = Base::Picture;
        s.pose = t.drawn.pose;
        s.picture = picture;
    } else {
        s.base = Base::Screen;
        s.screen = kept->screen;
        s.hide = c.hide;
        return s;
    }
    if (!c.hud) return s;
    if (t.hud && l.hud) {
        s.panel = true;
        s.hud = ShapeOf(l.place);
        s.coverage = t.coverage;
        s.cut = l.cut && t.hudView.Known();
        if (s.cut) {
            s.reticle = ReticleShape(l.head.head, {t.hudView, l.reticle.scale}, l.reticle.distanceM);
            s.mask = ui::MakeMask(l.reticle, t.hudW, t.hudH, t.lock);
        }
    }
    if (t.now) {
        s.marks = std::clamp(t.marks, 0, kMostMarks);
        std::copy(t.mark, t.mark + s.marks, s.mark);
    }
    return s;
}

}  // namespace rv::spectator
