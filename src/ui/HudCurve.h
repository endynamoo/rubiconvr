#pragma once

// The curved HUD (docs/VR-UI.md 3b): the game's HUD on ONE cylinder layer (XR_KHR_composition_layer_cylinder)
// centred on the head, instead of one flat quad. Pure (no Windows, D3D or OpenXR code):
// tests/hud_curve_selftest.cpp.
//
// The owner, 2026-12-22: "Can we get an agent to work on the UI and curve it out so it's comfortable to look at."
//
// Why a cylinder: on a flat quad the edges are further away than the middle and seen at a slant (the HUD's
// outer gauges, where AC6 keeps its weapons and ammo, are both smaller and further than its middle); on a
// cylinder round the head every column is the same distance away and faces the eye, so looking left or right
// across the HUD is only turning the eyes, at the same focus. Still ONE layer a frame (AGENTS.md: fewer layers,
// a faster xrEndFrame; the curved PART quads Genkō retired were several layers).
//
// The defaults and why (sources in docs/VR-UI.md 3b):
// - Central angle: the smaller of (a) 60 deg, its edges 30 deg either side, the comfortable horizontal turn
//   (Chu, Samsung SDC 2014, via Alger 2015: 30 deg comfortable, 55 deg most), the same width as the flat quad's
//   tested 60 deg (Genkō), and (b) the game's UI at 1:1 with the eyes' pixels (never magnified). On a Quest 3
//   (21.2 px a degree in the middle) (b) is 121 deg for a 2560-wide UI, so (a) decides.
// - Its image: angle x the eyes' pixels a radian in the middle (a cylinder has the same pixels a degree across
//   its whole width), never more than the game's UI: 60 deg -> 1272 x 716 on a Quest 3.
// - Radius 1.4 m: the flat quad's distance (Genkō), inside Microsoft's 1.25 to 5 m comfort zone and near the
//   1.25 to 2.5 m focal distance of immersive headsets (Microsoft, "Comfort").
// - Tilt 8 deg down: Microsoft ("Comfort", gaze direction): the resting gaze is 10 to 20 deg below the
//   horizon, avoid gaze more than 10 deg above it, the optimal region is 0 to 35 deg below. With 8 deg the
//   top row is at +8.4 deg (under 10) and the bottom at -24.4 deg (inside 35), the middle at the resting gaze's
//   upper edge. The pitch is about the head (the cylinder's centre), so the HUD still faces the eye.
// - The follow stays the FloatingPanel's (xr/PanelFollow.h): body-locked with a threshold, as Microsoft's
//   "Heads-up displays" section recommends (never 1:1 with the head).

#include <cmath>
#include <cstdint>

#include "xr/ScreenMath.h"

namespace rv::ui {

namespace curve {
inline constexpr float kPi = 3.14159265358979f;
inline constexpr float kDeg = kPi / 180.0f;
}  // namespace curve

struct CurveSettings {
    float radiusM = 1.4f;        // the cylinder's radius: the HUD's distance from the head
    float angleDeg = 0.0f;       // asked central angle; 0: the smaller of comfortDeg and 1:1 with the eyes' pixels
    float comfortDeg = 60.0f;    // edges at +-30 deg: Chu's comfortable horizontal turn
    float scale = 1.0f;          // the whole HUD bigger or smaller (after the rules above, before the view limit)
    float tiltDeg = 8.0f;        // pitched down about the head (positive: down)
    float fovMarginDeg = 5.0f;   // never closer than this to the edge of either eye's view (as the flat quad)
    float leastDeg = 20.0f;
    float mostDeg = 180.0f;      // XR_KHR_composition_layer_cylinder: centralAngle in [0, 2 pi)
    uint32_t leastPx = 256;      // the swapchain's narrowest
};

struct HudCylinder {
    float angleDeg = 0.0f;       // central angle
    float heightDeg = 0.0f;      // top to bottom, seen from the centre (before the tilt)
    float radiusM = 0.0f;
    float arcM = 0.0f;           // the arc's length (radius x angle)
    float heightM = 0.0f;        // (radius x angle) / aspectRatio, as the spec defines it
    float aspectRatio = 0.0f;    // width / height of the visible section (the UI image's)
    float tiltDeg = 0.0f;
    float topDeg = 0.0f;         // the top row's middle above the horizon (negative: below), with the tilt
    float bottomDeg = 0.0f;      // the bottom row's middle
    float cornerDeg = 0.0f;      // the furthest corner from straight ahead on the horizon, with the tilt
    uint32_t pxW = 0, pxH = 0;   // the swapchain
    bool asked = false;          // `angle` from the switch file
    bool densityLimited = false; // 1:1 with the eyes' pixels was narrower than the comfort angle
    bool fovLimited = false;     // narrowed to the headset's view
    bool sourceLimited = false;  // the eyes would want more pixels than the game's UI has
};

// A unit vector, and a rotation (x, y, z, w).
struct Vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};
struct Quat {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
};

inline Vec3 Rotate(const Quat& q, const Vec3& v) {
    // v + 2w (u x v) + 2 u x (u x v)
    const Vec3 c{q.y * v.z - q.z * v.y, q.z * v.x - q.x * v.z, q.x * v.y - q.y * v.x};
    const Vec3 d{q.y * c.z - q.z * c.y, q.z * c.x - q.x * c.z, q.x * c.y - q.y * c.x};
    return {v.x + 2.0f * (q.w * c.x + d.x), v.y + 2.0f * (q.w * c.y + d.y), v.z + 2.0f * (q.w * c.z + d.z)};
}

// Turned `yaw` about +Y (as xr/PanelFollow.h: -Z goes to (-sin yaw, 0, -cos yaw)), then pitched `tiltDeg` DOWN
// about the turned X: -Z goes to (-sin yaw cos t, -sin t, -cos yaw cos t). The quaternion is yaw * pitch.
inline Quat YawTilt(float yawRad, float tiltDeg) {
    const float a = -tiltDeg * curve::kDeg;  // a turn about +X by a takes -Z to (0, sin a, -cos a): down is a < 0
    const float sy = std::sin(0.5f * yawRad), cy = std::cos(0.5f * yawRad);
    const float sx = std::sin(0.5f * a), cx = std::cos(0.5f * a);
    return {cy * sx, cx * sy, -sy * sx, cy * cx};
}

// The angle between direction v (any length) and straight ahead on the horizon (-Z), in degrees.
inline float OffAheadDeg(const Vec3& v) {
    const float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (!(len > 0.0f)) return 0.0f;
    float c = -v.z / len;
    c = c > 1.0f ? 1.0f : (c < -1.0f ? -1.0f : c);
    return std::acos(c) / curve::kDeg;
}

// The cylinder for a UI image of `uiW` x `uiH` (square pixels). The view and the eye's size and tangents may be
// zero (not known yet): then the comfort angle (or the asked one) alone, and the image at the UI's own width.
inline HudCylinder SizeCylinder(uint32_t uiW, uint32_t uiH, screen::HalfView view, uint32_t eyeW, float tanL,
                                float tanR, const CurveSettings& s = CurveSettings{}) {
    using curve::kDeg;
    HudCylinder c;
    c.radiusM = s.radiusM > 0.0f ? s.radiusM : 1.4f;
    c.tiltDeg = s.tiltDeg;
    c.aspectRatio = (uiW && uiH) ? static_cast<float>(uiW) / static_cast<float>(uiH) : 16.0f / 9.0f;
    const float span = std::fabs(tanL) + std::fabs(tanR);
    const float pxPerRad = span > 0.0f && eyeW ? static_cast<float>(eyeW) / span : 0.0f;  // in the middle
    float deg;
    if (s.angleDeg > 0.0f) {
        deg = s.angleDeg;
        c.asked = true;
    } else {
        deg = s.comfortDeg;
        if (pxPerRad > 0.0f && uiW) {
            const float oneToOne = static_cast<float>(uiW) / pxPerRad / kDeg;
            if (oneToOne < deg) {
                deg = oneToOne;
                c.densityLimited = true;
            }
        }
    }
    deg *= s.scale > 0.0f ? s.scale : 1.0f;
    // The headset's view: the whole HUD visible looking straight at its middle (as the flat quad).
    if (view.tanH > 0.0f && view.tanV > 0.0f) {
        const float hLimit = std::atan(view.tanH) - s.fovMarginDeg * kDeg;
        const float vLimit = std::atan(view.tanV) - s.fovMarginDeg * kDeg;
        const float byH = hLimit > 0.0f ? 2.0f * hLimit / kDeg : 0.0f;
        // half the height seen from the centre: atan(angle / (2 aspect)) <= vLimit
        const float byV = vLimit > 0.0f ? 2.0f * c.aspectRatio * std::tan(vLimit) / kDeg : 0.0f;
        const float fov = std::fmin(byH, byV);
        if (fov < deg) {
            deg = fov;
            c.fovLimited = true;
        }
    }
    if (deg < s.leastDeg) deg = s.leastDeg;
    if (deg > s.mostDeg) deg = s.mostDeg;
    c.angleDeg = deg;
    const float rad = deg * kDeg;
    c.arcM = c.radiusM * rad;
    c.heightM = c.arcM / c.aspectRatio;
    const float halfElev = std::atan(0.5f * c.heightM / c.radiusM);
    c.heightDeg = 2.0f * halfElev / kDeg;
    c.topDeg = halfElev / kDeg - c.tiltDeg;
    c.bottomDeg = -halfElev / kDeg - c.tiltDeg;
    // The corners, pitched with the cylinder about its centre (the head).
    const Quat q = YawTilt(0.0f, c.tiltDeg);
    const float sx = c.radiusM * std::sin(0.5f * rad), sz = -c.radiusM * std::cos(0.5f * rad), hy = 0.5f * c.heightM;
    for (int i = 0; i < 4; ++i) {
        const Vec3 corner{(i & 1) ? sx : -sx, (i & 2) ? hy : -hy, sz};
        const float off = OffAheadDeg(Rotate(q, corner));
        if (off > c.cornerDeg) c.cornerDeg = off;
    }
    // The pixels: the eyes' density in the middle, the same across the whole arc.
    uint32_t w = pxPerRad > 0.0f ? static_cast<uint32_t>(rad * pxPerRad / 8.0f + 0.5f) * 8u : uiW;
    if (uiW && w > uiW) {
        w = uiW;
        c.sourceLimited = true;
    }
    if (w < s.leastPx) w = s.leastPx;
    c.pxW = w;
    c.pxH = static_cast<uint32_t>(static_cast<float>(w) / c.aspectRatio + 0.5f);
    if (c.pxH < 1) c.pxH = 1;
    return c;
}

// Where a layer goes, in the follow's space: position and rotation.
struct LayerPose {
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    Quat q;
};

// The cylinder's pose from the follow's turning point (xr/PanelFollow.h Anchor: the head's place, yaw only):
// its centre AT the turning point (the head inside it), turned to the follow's yaw and pitched down by the tilt.
// XR_KHR_composition_layer_cylinder: the pose is the centre of the cylinder, its axis the pose's +Y, the
// visible section centred on the pose's -Z [the spec's figure; checked live by the layer's log line].
inline LayerPose CylinderPose(float ox, float oy, float oz, float yawRad, float tiltDeg) {
    LayerPose p;
    p.px = ox;
    p.py = oy;
    p.pz = oz;
    p.q = YawTilt(yawRad, tiltDeg);
    return p;
}

// The flat quad's pose (the fallback): `distanceM` from the turning point along the tilted forward, facing back
// at it (a quad is seen from its +Z side).
inline LayerPose QuadPose(float ox, float oy, float oz, float yawRad, float tiltDeg, float distanceM) {
    LayerPose p;
    p.q = YawTilt(yawRad, tiltDeg);
    const Vec3 f = Rotate(p.q, Vec3{0.0f, 0.0f, -distanceM});
    p.px = ox + f.x;
    p.py = oy + f.y;
    p.pz = oz + f.z;
    return p;
}

}  // namespace rv::ui
