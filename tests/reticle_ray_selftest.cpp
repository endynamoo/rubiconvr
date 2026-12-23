// The shoulders' line of sight through the reticle (src/aim/ReticleRay.h, src/ui/HudPlace.h, docs/SHOULDER-AIM.md), against
// the camera maths the eyes are really written with (src/camwrite/CamMath.h). Run:
//   build\bin\reticle_ray_selftest.exe
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <limits>

#include "aim/ReticleRay.h"
#include "camwrite/CamMath.h"
#include "ui/HudCurve.h"
#include "ui/HudPlace.h"
#include "xr/EyeFrustum.h"
#include "xr/StereoMath.h"

using namespace rv;
using namespace rv::shots;

namespace {

int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

// Turned `yaw` left (OpenXR: about +Y), then `pitch` up, degrees.
stereo::Quat Look(float yaw, float pitch) {
    const float y = yaw / kDegPerRad / 2, p = pitch / kDegPerRad / 2;
    return camwrite::Mul({0, std::sin(y), 0, std::cos(y)}, {std::sin(p), 0, 0, std::cos(p)});
}

// A player: the head in LOCAL and the game's camera under it, made into the drawn eyes as CamWrite.cpp makes them.
constexpr float kIpd = 0.06f;
struct Player {
    stereo::Pose head;
    DrawnEyes eyes;
};
Player Stand(stereo::Vec3 at, float yaw, float pitch, float baseYawDeg) {
    Player p;
    p.head = {Look(yaw, pitch), at};
    const stereo::Pose start{{}, {0, 1.6f, 0}};
    camwrite::CamPose game;
    game.pos = {100, 12, -50};
    game = camwrite::YawWorld(game, baseYawDeg / kDegPerRad);
    p.eyes.left.pose = {p.head.q, stereo::ToParent(p.head, {-kIpd / 2, 0, 0})};
    p.eyes.left.fov = stereo::SymmetricFov(0.898f * 16 / 9, 0.898f);
    p.eyes.shift = kIpd;
    p.eyes.world = camwrite::ToMatrix(camwrite::HeadCamera(game, camwrite::HeadFromXr(start, p.eyes.left.pose), 1.0f), {});
    return p;
}

// Where a world point is in an eye's image (0 the left, 1 the right): fractions from the left and the top.
bool InImage(const DrawnEyes& e, int eye, V3 world, float* u, float* v) {
    const camwrite::CamPose c = camwrite::FromMatrix(e.world);
    const V3 d = world - (c.pos + c.right * (eye ? e.shift : 0.0f));
    const float z = Dot(d, c.fwd);
    if (!(z > 0.1f)) return false;
    const float tanH = std::tan(e.left.fov.angleRight), tanV = std::tan(e.left.fov.angleUp);
    *u = 0.5f + 0.5f * Dot(d, c.right) / z / tanH;
    *v = 0.5f - 0.5f * Dot(d, c.up) / z / tanV;
    return true;
}

void PictureTests() {
    bool seen = true, level = true;
    for (float yaw : {0.0f, -10.0f, 40.0f, 130.0f})
        for (float pitch : {-35.0f, 0.0f, 25.0f}) {
            const Player p = Stand({0.2f, 1.7f, -0.1f}, yaw, pitch, 30);
            SightRay r;
            float u = 0, v = 0;
            seen &= PictureRay(p.eyes, kReticleU, kReticleV, &r) && Near(Len(r.dir), 1);
            for (int eye : {0, 1}) seen &= InImage(p.eyes, eye, r.origin + r.dir * 1000.0f, &u, &v) && Near(u, kReticleU, 1e-4f) && Near(v, kReticleV, 1e-4f);
            // The head's yaw is to the left, the game's to the right.
            if (pitch == 0) level &= Near(std::remainder(YawDeg(r.dir) - (30 - yaw), 360.0f), 0, 0.01f);
        }
    Check(seen, "picture: what the ray meets far away stands under the reticle in both eyes, wherever the head looks");
    Check(level, "picture: its heading is the head's");
    const Player p = Stand({0, 1.6f, 0}, 0, 0, 0);
    SightRay r;
    Check(PictureRay(p.eyes, kReticleU, kReticleV, &r) && Near(PitchDeg(r.dir), 2.16f, 0.03f), "picture: the reticle is 2.2 deg above straight ahead");
    Check(Near(r.origin.x, 100) && Near(r.origin.y, 12) && Near(r.origin.z, -50), "picture: from between the eyes");
    DrawnEyes e = p.eyes;
    e.world = {};
    Check(!PictureRay(e, 0.5f, 0.5f, &r), "picture: no camera of ours, no ray");
    e = p.eyes;
    e.left.fov = {};
    Check(!PictureRay(e, 0.5f, 0.5f, &r), "picture: no view, no ray");
}

ui::HudPlace Cylinder(stereo::Vec3 at, float yawLeftDeg, float tiltDeg) {
    ui::HudPlace h;
    h.shown = h.curved = 1;
    h.pose = ui::CylinderPose(at.x, at.y, at.z, yawLeftDeg / kDegPerRad, tiltDeg);
    h.radiusM = 1.4f;
    h.angleDeg = 60;
    h.heightM = 0.825f;
    return h;
}

void PanelTests() {
    const stereo::Vec3 at{0.2f, 1.7f, -0.1f};
    ui::HudPlace h = Cylinder(at, 0, 0);
    const ui::Vec3 rightEdge = ui::HudPoint(h, 1, 0.5f), top = ui::HudPoint(h, 0.5f, 0);
    Check(rightEdge.x > at.x + 0.6f && Near(top.y, at.y + 0.4125f) && Near(top.z, at.z - 1.4f), "panel: the image's right is right, its top is up");
    ui::HudPlace q = h;
    q.curved = 0;
    q.pose = ui::QuadPose(at.x, at.y, at.z, 0, 0, 1.4f);
    q.widthM = 1.6f;
    const ui::Vec3 corner = ui::HudPoint(q, 1, 1);
    Check(Near(corner.x, at.x + 0.8f) && Near(corner.y, at.y - 0.4125f) && Near(corner.z, at.z - 1.4f), "panel: the flat quad's corner");

    // The HUD stays while the head turns: the ray stays on the HUD, not on the head.
    bool stays = true;
    for (float yaw : {0.0f, 25.0f, -25.0f}) {
        const Player p = Stand(at, yaw, -5, 30);
        SightRay r;
        stays &= PanelRay(p.eyes, p.head.p, h, 0.5f, 0.5f, &r) && Near(YawDeg(r.dir), 30, 0.02f) && Near(PitchDeg(r.dir), 0, 0.02f);
    }
    Check(stays, "panel: the head turns, the HUD does not: the ray still goes through the HUD's middle");
    const Player p = Stand(at, 12, 7, -70);
    SightRay r;
    Check(PanelRay(p.eyes, at, Cylinder(at, 12, 8), 0.5f, 0.5f, &r) && Near(PitchDeg(r.dir), -8, 0.02f) && Near(YawDeg(r.dir), -82, 0.02f),
          "panel: tilted 8 deg down, turned with the player");

    // From a head that moved aside: the drawn point of the panel, seen from there, and the ray agree.
    const Player m = Stand({0.5f, 1.5f, 0.2f}, -20, 10, 30);
    h = Cylinder(at, 15, 8);
    const ui::Vec3 d = ui::HudPoint(h, 0.3f, kReticleV);
    const stereo::Vec3 local = stereo::ToLocal(m.head, {d.x, d.y, d.z});
    const camwrite::CamPose c = camwrite::FromMatrix(m.eyes.world);
    const V3 dir = c.right * local.x + c.up * local.y - c.fwd * local.z;
    Check(PanelRay(m.eyes, m.head.p, h, 0.3f, kReticleV, &r) && AngleDeg(r.dir, dir) < 0.02f, "panel: from where the head is now");
    h.shown = 0;
    Check(!PanelRay(m.eyes, m.head.p, h, 0.5f, 0.5f, &r), "panel: not shown, no ray");
    h = Cylinder(at, 0, 0);
    Check(!PanelRay(m.eyes, {at.x, at.y, at.z - 1.4f}, h, 0.5f, 0.5f, &r), "panel: the head in it, no ray");
}

// The reticle on the head's own layer (ui/ReticleSplit.h).
void HeadTests() {
    ui::HudPlace h = Cylinder({0.2f, 1.7f, -0.1f}, 0, 0);
    h.headLocked = 1;
    h.reticle = {ui::TangentsOf(-std::atan(1.597f), std::atan(1.597f), std::atan(0.898f), -std::atan(0.898f)), 1.0f};
    const auto look = [&](const stereo::Quat& q) { h.head = {q.x, q.y, q.z, q.w}; };
    // The headset shows the frame with the head where the picture was drawn from: the layer lies on the picture.
    bool same = true;
    for (float yaw : {0.0f, -10.0f, 40.0f, 130.0f})
        for (float pitch : {-35.0f, 0.0f, 25.0f})
            for (float u : {0.1f, kReticleU, 0.8f}) {
                const Player p = Stand({0.2f, 1.7f, -0.1f}, yaw, pitch, 30);
                look(p.head.q);
                SightRay a, b;
                same &= PictureRay(p.eyes, u, kReticleV, &a) && PanelRay(p.eyes, p.head.p, h, u, kReticleV, &b) && AngleDeg(a.dir, b.dir) < 0.05f && Near(Len(a.origin - b.origin), 0);
            }
    Check(same, "head: the head as drawn: the picture's own ray, across the image");
    // The head has turned on since the picture: the reticle, and the shot, are where the head points now.
    const Player drawn = Stand({0, 1.6f, 0}, 0, 0, 30), now = Stand({0, 1.6f, 0}, -6, 0, 30);
    look(now.head.q);
    SightRay r, fresh;
    Check(PanelRay(drawn.eyes, now.head.p, h, kReticleU, kReticleV, &r) && PictureRay(now.eyes, kReticleU, kReticleV, &fresh) &&
              AngleDeg(r.dir, fresh.dir) < 0.05f && Near(YawDeg(r.dir), 36, 0.05f),
          "head: the head turned 6 deg since the picture was drawn: the ray is with the head, not with the picture");
    h.reticle.scale = 0.5f;
    SightRay small;
    Check(PanelRay(drawn.eyes, now.head.p, h, kReticleU, kReticleV, &small) && AngleDeg(r.dir, small.dir) < 0.01f, "head: reticle_scale does not move the aim");
    h.shown = 0;
    Check(!PanelRay(drawn.eyes, now.head.p, h, kReticleU, kReticleV, &r), "head: not shown, no ray");
}

// How far a shot from `muzzle` to `point` passes the line of sight, `at` metres along it.
float Miss(const SightRay& r, V3 muzzle, V3 point, float at) {
    const V3 d = point - muzzle;
    const float t = (at - Dot(muzzle - r.origin, r.dir)) / Dot(d, r.dir);
    return Len(muzzle + d * t - (r.origin + r.dir * at));
}

void AimTests() {
    const SightRay r{{0, 8, 0}, {0, 0, 1}};
    const V3 muzzle{3, 9, 1}, front{0, 0, 1};
    const float offset = Len(V3{3, 1, 0});
    const ReticleSettings s;
    ReticleAim a;
    Check(AimAtReticle(r, muzzle, front, 0, s, &a) && Near(a.point.z, 150) && !a.limited, "aim: nothing measured: the file's distance");
    bool within = Miss(r, muzzle, a.point, 150) < 0.01f;
    for (float d : {20.0f, 60.0f, 150.0f, 290.0f}) within &= Miss(r, muzzle, a.point, d) <= offset;
    Check(within, "aim: never further off the reticle's line than the muzzle is, up to twice the distance");
    Check(AimAtReticle(r, muzzle, front, 40, s, &a) && Miss(r, muzzle, a.point, 40) < 0.01f, "aim: a measured distance: exactly there");
    Check(AimAtReticle(r, muzzle, front, 3, s, &a) && Near(a.point.z, kNearestM), "aim: never nearer than 15 m");
    Check(AimAtReticle(r, muzzle, front, NAN, s, &a) && Near(a.point.z, 150), "aim: not a number: not measured");

    // The limit: a cone about the AC's front.
    const V3 origin{0, 8, 0}, gun{0, 8, 0};
    auto toward = [&](float yaw, float pitch) {
        const float y = yaw / kDegPerRad, p = pitch / kDegPerRad;
        return SightRay{origin, {std::sin(y) * std::cos(p), std::sin(p), std::cos(y) * std::cos(p)}};
    };
    Check(AimAtReticle(toward(40, -20), gun, front, 0, s, &a) && !a.limited && Near(YawDeg(a.point - gun), 40, 0.01f), "limit: 40 deg aside: as asked");
    Check(AimAtReticle(toward(100, 0), gun, front, 0, s, &a) && a.limited && Near(a.offFrontDeg, 100, 0.01f) && Near(YawDeg(a.point - gun), 60, 0.01f) &&
              Near(PitchDeg(a.point - gun), 0, 0.01f),
          "limit: 100 deg aside: 60, on that side");
    Check(AimAtReticle(toward(-80, 30), gun, front, 0, s, &a) && a.limited && Near(AngleDeg(a.point - gun, front), 60, 0.01f) && YawDeg(a.point - gun) < 0 &&
              PitchDeg(a.point - gun) > 0,
          "limit: up to the left: on the way there");
    Check(!AimAtReticle(toward(180, 0), gun, front, 0, s, &a), "limit: straight behind: no way there");
    Check(!AimAtReticle(r, {NAN, 0, 0}, front, 0, s, &a) && !AimAtReticle({{0, 0, 0}, {0, 0, 0}}, muzzle, front, 0, s, &a) &&
              !AimAtReticle(r, muzzle, {}, 0, s, &a),
          "aim: no muzzle, no direction or no front: none");
}

}  // namespace

int main() {
    PictureTests();
    PanelTests();
    HeadTests();
    AimTests();
    std::printf("%s: %d failure(s)\n", g_failures ? "FAILED" : "passed", g_failures);
    return g_failures ? 1 : 0;
}
