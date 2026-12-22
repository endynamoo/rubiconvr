#pragma once

// The shoulder weapons go where the reticle is SEEN (docs/SHOULDER-AIM.md): the line from between the player's eyes
// through the game's reticle, in the game's world, and the point on it a shot is sent to. Two cases:
// - the HUD in the game's picture: the reticle stands at one place of the image in both eyes, so it is seen along
//   one direction, however far away; the camera that drew the image gives it;
// - the HUD on its own layer (rubiconvr_vr_ui.txt `on`): from between the eyes through the reticle's place there.
// Pure (no Windows, game or OpenXR code): reticle_ray_selftest.

#include <algorithm>
#include <cmath>

#include "aim/AimMath.h"
#include "camwrite/CamMath.h"
#include "ui/HudPlace.h"
#include "xr/StereoMath.h"

namespace rv::shots {

// The reticle in the game's picture, fractions from the left and the top. Measured on the eye images of run41 and run44
// (3840 x 2160: the cross's middle at 1920, 1034.5); the same in run51's video.
inline constexpr float kReticleU = 0.5f, kReticleV = 0.479f;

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

// The HUD on its layer. `head`: between the eyes now, LOCAL.
inline bool PanelRay(const DrawnEyes& e, stereo::Vec3 head, const ui::HudPlace& hud, float u, float v, SightRay* out) {
    camwrite::CamPose cam;
    if (!hud.shown || !EyesMiddle(e, &cam, &out->origin)) return false;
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

// `hitM`: how far along the line of sight it meets something (0: not known). `front`: the AC's. The weapon stands
// beside the eyes, so its shot crosses the line at that distance: at any other distance D it passes the reticle's
// line by (its own offset) x |1 - D / distance|, never more than the offset up to twice the distance.
inline bool AimAtReticle(const SightRay& ray, V3 muzzle, V3 front, float hitM, const ReticleSettings& s, ReticleAim* out) {
    V3 f, d;
    if (!Finite(ray.origin) || !Finite(muzzle) || !Unit(ray.dir, &d) || !Unit(front, &f)) return false;
    const float reach = std::isfinite(hitM) && hitM > 0 ? hitM : s.distanceM;
    ReticleAim a;
    a.point = ray.origin + d * (std::max)(reach, kNearestM);
    const V3 to = a.point - muzzle;
    V3 want;
    if (!Unit(to, &want)) return false;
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

}  // namespace rv::shots
