#pragma once

// Where the game's HUD stands in the player's space while it is on its own layer (xr/XrUi.h), and the place there of
// a point of the UI image: for whatever has to follow something the HUD shows (aim/ReticleRay.h: the reticle).
// Pure: reticle_ray_selftest.

#include <cmath>
#include <cstdint>

#include "ui/HudCurve.h"

namespace rv::ui {

// The layer as it was last submitted, in the headset's LOCAL space, metres.
struct HudPlace {
    uint32_t shown = 0;    // 0: the HUD is in the game's picture (or nowhere)
    uint32_t curved = 0;   // 1: a cylinder about `pose`; 0: a flat quad with its middle at `pose`
    LayerPose pose;
    float radiusM = 0, angleDeg = 0;  // the cylinder's
    float widthM = 0, heightM = 0;    // the quad's; heightM is the cylinder's as well
    uint64_t tickMs = 0;   // GetTickCount64
};

// The point at (u, v) of the UI image: fractions from its left and its top.
inline Vec3 HudPoint(const HudPlace& h, float u, float v) {
    Vec3 at;
    const float up = (0.5f - v) * h.heightM;
    if (h.curved) {
        const float a = (u - 0.5f) * h.angleDeg * curve::kDeg;  // positive to the right, seen from inside
        at = {h.radiusM * std::sin(a), up, -h.radiusM * std::cos(a)};
    } else {
        at = {(u - 0.5f) * h.widthM, up, 0.0f};
    }
    const Vec3 r = Rotate(h.pose.q, at);
    return {h.pose.px + r.x, h.pose.py + r.y, h.pose.pz + r.z};
}

}  // namespace rv::ui
