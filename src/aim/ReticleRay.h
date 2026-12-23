#pragma once

// The shoulder weapons go where the reticle is SEEN (docs/SHOULDER-AIM.md): the line from between the player's eyes
// through the game's reticle, in the game's world, and the point on it a shot is sent to. Three cases:
// - the HUD in the game's picture: the reticle stands at one place of the image in both eyes, so it is seen along
//   one direction, however far away; the camera that drew the image gives it;
// - the HUD on its own layer (rubiconvr_vr_ui.txt `on`) and the reticle on the head's (`reticle head`): along the head as the
//   headset shows it now, turned by the reticle's place in the image;
// - the HUD on its own layer with the reticle on it (`reticle panel`): from between the eyes through its place there.
// Pure (no Windows, game or OpenXR code): reticle_ray_selftest.

#include <algorithm>
#include <cmath>

#include "aim/AimMath.h"
#include "camwrite/CamMath.h"
#include "ui/HudPlace.h"
#include "xr/StereoMath.h"

namespace rv::shots {

// The reticle in the game's picture, fractions from the left and the top.
inline constexpr float kReticleU = ui::kReticleRestU, kReticleV = ui::kReticleRestV;

// The eyes as a picture was drawn: the camera written for the left eye (the game's world), how far the right eye is
// along its right axis, and the left eye's own view (LOCAL, with what the image covers).
struct DrawnEyes {
    camwrite::CamMatrix world;
    float shift = 0;
    stereo::EyeView left;
};

struct SightRay {
    V3 origin{}, dir{};  // between the eyes; unit
};

// A direction in the left eye's own frame (OpenXR's: x right, y up, -z ahead) into the game's world.
inline V3 EyeToWorld(const camwrite::CamPose& cam, stereo::Vec3 d) { return cam.right * d.x + cam.up * d.y + cam.fwd * -d.z; }

inline bool EyesMiddle(const DrawnEyes& e, camwrite::CamPose* cam, V3* middle) {
    if (!camwrite::IsLiveCamera(e.world) || !std::isfinite(e.shift) || std::fabs(e.shift) > 1.0f) return false;
    *cam = camwrite::FromMatrix(e.world);
    *middle = cam->pos + cam->right * (0.5f * e.shift);
    return true;
}

// The HUD in the picture.
inline bool PictureRay(const DrawnEyes& e, float u, float v, SightRay* out) {
    camwrite::CamPose cam;
    if (!EyesMiddle(e, &cam, &out->origin)) return false;
    const float l = std::tan(e.left.fov.angleLeft), r = std::tan(e.left.fov.angleRight);
    const float t = std::tan(e.left.fov.angleUp), b = std::tan(e.left.fov.angleDown);
    if (!(r - l > 0.1f) || !(t - b > 0.1f)) return false;
    return Unit(EyeToWorld(cam, {l + u * (r - l), t - v * (t - b), -1.0f}), &out->dir);
}

// The HUD on its layers. `head`: between the eyes now, LOCAL (for the reticle on the panel).
inline bool PanelRay(const DrawnEyes& e, stereo::Vec3 head, const ui::HudPlace& hud, float u, float v, SightRay* out) {
    camwrite::CamPose cam;
    if (!hud.shown || !EyesMiddle(e, &cam, &out->origin)) return false;
    if (hud.headLocked) {
        const ui::Vec3 d = ui::HeadDirection(hud, u, v);
        return Unit(EyeToWorld(cam, stereo::Rotate(stereo::Conjugate(e.left.pose.q), {d.x, d.y, d.z})), &out->dir);
    }
    const ui::Vec3 p = ui::HudPoint(hud, u, v);
    const stereo::Vec3 d = stereo::Sub({p.x, p.y, p.z}, head);
    if (!(stereo::Length(d) > 0.2f)) return false;  // the head in the panel: no direction
    return Unit(EyeToWorld(cam, stereo::Rotate(stereo::Conjugate(e.left.pose.q), d)), &out->dir);
}

// ---- The point a shot goes to ----------------------------------------------------------------------------------

struct ReticleSettings {
    float distanceM = 150;  // where the shots cross the line of sight while what it hits is not known
    float limitDeg = 60;    // the most a shoulder weapon turns off the AC's front, any way
};
inline constexpr float kNearestM = 15;  // nearer than this the muzzle's own offset would turn the shot aside

struct ReticleAim {
    V3 point{};
    float offFrontDeg = 0;  // as asked, before the limit
    bool limited = false;
};

// From the muzzle to `place`, but no further round than the limit off the AC's `front`.
inline bool AimAtPlace(V3 place, V3 muzzle, V3 front, const ReticleSettings& s, ReticleAim* out) {
    V3 f, want;
    const V3 to = place - muzzle;
    if (!Finite(place) || !Finite(muzzle) || !Unit(front, &f) || !Unit(to, &want)) return false;
    ReticleAim a;
    a.point = place;
    a.offFrontDeg = AngleDeg(f, want);
    if (a.offFrontDeg > s.limitDeg) {
        // As far as it turns, on the way there: in the plane of the front and the aim.
        V3 side;
        if (!Unit(want - f * Dot(want, f), &side)) return false;  // straight behind: no way there
        const float r = s.limitDeg / kDegPerRad;
        a.point = muzzle + (f * std::cos(r) + side * std::sin(r)) * Len(to);
        a.limited = true;
    }
    *out = a;
    return true;
}

// `hitM`: how far along the line of sight it meets something (0: not known). `front`: the AC's. The weapon stands
// beside the eyes, so its shot crosses the line at that distance: at any other distance D it passes the reticle's
// line by (its own offset) x |1 - D / distance|, never more than the offset up to twice the distance.
inline bool AimAtReticle(const SightRay& ray, V3 muzzle, V3 front, float hitM, const ReticleSettings& s, ReticleAim* out) {
    V3 d;
    if (!Finite(ray.origin) || !Unit(ray.dir, &d)) return false;
    const float reach = std::isfinite(hitM) && hitM > 0 ? hitM : s.distanceM;
    return AimAtPlace(ray.origin + d * (std::max)(reach, kNearestM), muzzle, front, s, out);
}

}  // namespace rv::shots
