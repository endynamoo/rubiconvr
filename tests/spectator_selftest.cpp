// The spectator view's numbers (src/spectator/SpectatorMath.h, SpectatorConfig.h, docs/VR-UI.md 8): the words of its file; what the window
// shows of an eye's view; where the ray of a pixel meets the display on its cylinder, the reticle locked to the head and the menus' screen in
// the room, at points whose place is known from the parts that put them there; a turned, tilted and moved head; which headset frame's layers
// belong to a picture; the two places; the calm camera. Run:
//   build\bin\spectator_selftest.exe
#include <cmath>
#include <cstdio>
#include <string>

#include "spectator/SpectatorConfig.h"
#include "spectator/SpectatorMath.h"
#include "spectator_reference.h"
#include "ui/HudCurve.h"
#include "xr/ScreenMath.h"

using namespace rv;
using namespace rv::spectator;

namespace {

int g_failures = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}
bool Near(double a, double b, double by) { return std::fabs(a - b) <= by; }

Quat About(Vec3 axis, float deg) {
    const float h = 0.5f * deg * kRad, n = 1 / stereo::Length(axis), s = std::sin(h) * n;
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(h)};
}
// Yaw to the left, then pitch up, then roll.
Quat Head(float yaw, float pitch, float roll = 0) { return Times(Times(About({0, 1, 0}, yaw), About({1, 0, 0}, pitch)), About({0, 0, 1}, roll)); }

// As the shader reads a Surface.
bool On(const Surface& s, float tx, float ty, float* u, float* v) {
    const float r[3] = {s.row[0][0] * tx + s.row[0][1] * ty + s.row[0][2], s.row[1][0] * tx + s.row[1][1] * ty + s.row[1][2],
                        s.row[2][0] * tx + s.row[2][1] * ty + s.row[2][2]};
    if (s.kind < 0.5f) return false;
    if (s.kind < 1.5f) {
        if (r[2] <= 1e-6f) return false;
        *u = r[0] / r[2], *v = r[1] / r[2];
        return true;
    }
    const float ox = s.row[0][3], oy = s.row[1][3], oz = s.row[2][3];
    const float a = r[0] * r[0] + r[2] * r[2], b = ox * r[0] + oz * r[2], c = ox * ox + oz * oz - s.radius2, q = b * b - a * c;
    if (a < 1e-9f || q < 0) return false;
    const float t = (std::sqrt(q) - b) / a;
    if (t <= 0) return false;
    *u = std::atan2(ox + r[0] * t, -(oz + r[2] * t)) * s.perAngle + 0.5f;
    *v = 0.5f - (oy + r[1] * t) * s.perHeight;
    return true;
}

// The tangents a camera sees a point of LOCAL at.
bool SeenAt(const Pose& camera, Vec3 p, float* tx, float* ty) {
    const Vec3 e = stereo::ToLocal(camera, p);
    if (!(e.z < 0)) return false;
    *tx = e.x / -e.z, *ty = e.y / -e.z;
    return true;
}

// A Quest 3's right eye and the game's picture for it, as run90 logged them.
const stereo::Fov kEye{-40 * kRad, 54 * kRad, 44 * kRad, -55 * kRad};
const Tangents kPicture = ui::TangentsOf(-57.93f * kRad, 57.93f * kRad, 41.93f * kRad, -41.93f * kRad);

void Words() {
    const Config none = ParseConfig("").config;
    Check(!none.on && none.eye == 1 && none.wide && none.hud && none.menus && !none.calm && none.edges && !none.Hides(), "no words: off, and what it would be");
    const Parse p = ParseConfig("on LEFT eye\r\nhud off  # no display\r\ncalm on\nedges off\nmenus window\nfov 100 hide 0.7 0 1 0.1");
    Check(p.errors.empty() && p.config.on && p.config.eye == 0 && !p.config.wide && !p.config.hud && p.config.calm && !p.config.edges && !p.config.menus &&
              p.config.fovDeg == 100 && p.config.hide.l == 0.7f && p.config.hide.b == 0.1f && p.config.Hides(),
          "every word, on one line and on many: " + p.errors);
    Check(!ParseConfig("on\noff\n").config.on && ParseConfig("off\non\n").config.on, "the last word counts: the launcher's comes last");
    const Parse bad = ParseConfig("on wide fov 300\nhud maybe\nsideways\nhide 1 0 0.5 1");
    Check(bad.config.on && bad.config.hud && bad.config.fovDeg == 0 && !bad.config.Hides() && bad.errors.find("fov") != std::string::npos &&
              bad.errors.find("hud") != std::string::npos && bad.errors.find("sideways") != std::string::npos && bad.errors.find("hide") != std::string::npos,
          "what it does not know is said, and the rest holds: " + bad.errors);
}

void WhatIsShown() {
    const Tangents seen = Seen(kEye, kPicture);
    Check(Near(seen.l, -1.0, 1e-3) && Near(seen.r, kPicture.r, 1e-6) && Near(seen.t, kPicture.t, 1e-6) && Near(seen.b, kPicture.b, 1e-6),
          "what surely is in the right eye's picture: from 45 degrees left to its right end (the log: covering -45.0/57.9/41.9/-41.9)");
    const Tangents wide = WideView(seen, 2560, 1440);
    Check(Near(wide.r, 1.0, 1e-3) && Near(wide.l, -wide.r, 1e-6) && Near(wide.t, 0.5625, 1e-3) && Near(wide.b, -wide.t, 1e-6),
          "wide: 90.0 x 58.7 degrees, straight ahead in the middle");
    const Window o = Fit(wide, 2560, 1440);
    Check(o.x0 == 0 && o.y0 == 0 && o.x1 == 2560 && o.y1 == 1440 && Near(o.left + 1280 * o.step, 0, 1e-5) && Near(o.top - 720 * o.step, 0, 1e-5),
          "... and the window is full");
    const Tangents asked = WideView(kPicture, 2560, 1440, 110), most = WideView(kPicture, 2560, 1440, 130);
    Check(Near(asked.r, std::tan(55 * kRad), 1e-4) && most.r <= kPicture.r + 1e-5 && most.t <= kPicture.t + 1e-5 && most.r > 1.59f, "fov 110 is that; fov 130 ends with the picture");
    const Tangents left = WideView(Seen({-54 * kRad, 40 * kRad, 44 * kRad, -55 * kRad}, kPicture), 2560, 1440);
    Check(Near(left.r, wide.r, 1e-5), "the left eye: the same");
    const Tangents before = WideView(Seen(kEye, {}), 2560, 1440);
    Check(Near(before.r, wide.r, 1e-3), "in the menus before the first mission: the same, so nothing jumps");
    const Tangents eye = EyeView(kEye, kPicture);
    const Window e = Fit(eye, 2560, 1440);
    Check(Near(eye.l, std::tan(-40 * kRad), 1e-5) && Near(eye.r, std::tan(54 * kRad), 1e-5) && Near(eye.t, kPicture.t, 1e-6), "eye: all it sees, but the rows its picture has not");
    Check(e.y0 == 0 && e.y1 == 1440 && e.x0 > 380 && e.x0 < 400 && Near(e.x0, 2560 - e.x1, 1), "... in the middle, " + std::to_string(int(e.x0)) + " black columns on each side");
    const Tangents tall = WideView(seen, 1000, 1000);
    Check(Near(tall.t, kPicture.t, 1e-5) && Near(tall.r, tall.t, 1e-6), "a square window: its height decides");
}

void TheDisplay() {
    // As xr/XrUi.cpp places it: a cylinder about the follow's turning point, 60 degrees at 1.4 m, tilted 8 down, the follow turned 20 left.
    ui::HudPlace h;
    h.shown = h.curved = 1;
    h.pose = ui::CylinderPose(0.1f, 0.05f, -0.2f, 20 * kRad, 8);
    h.radiusM = 1.4f, h.angleDeg = 60;
    h.heightM = 1.4f * 60 * kRad * 9 / 16;
    const Pose heads[] = {{Head(20, -8), {0.1f, 0.05f, -0.2f}}, {{}, {0, 0, 0}}, {Head(35, 6, 4), {0.13f, 0.02f, -0.23f}}, {Head(0, -20, -12), {0.3f, 0.2f, 0.1f}}};
    double worst = 0;
    int points = 0;
    for (const bool flat : {false, true}) {
        ui::HudPlace at = h;
        if (flat) {
            at.curved = 0;
            at.pose = ui::QuadPose(0.1f, 0.05f, -0.2f, 20 * kRad, 8, 1.4f);
            at.widthM = 1.616f, at.heightM = 0.909f;
        }
        for (const Pose& head : heads) {
            const Surface s = MakeSurface(ShapeOf(at), head);
            for (const float u : {0.0f, 0.25f, 0.5f, 0.9f, 1.0f})
                for (const float v : {0.0f, 0.5f, 0.77f, 1.0f}) {
                    const ui::Vec3 p = ui::HudPoint(at, u, v);  // the part that places the display says where that point is
                    float tx, ty, gu = -1, gv = -1;
                    if (!SeenAt(head, {p.x, p.y, p.z}, &tx, &ty)) continue;
                    ++points;
                    if (!On(s, tx, ty, &gu, &gv)) worst = 9;
                    worst = std::fmax(worst, std::fmax(std::fabs(gu - u), std::fabs(gv - v)));
                }
        }
    }
    Check(points > 120 && worst < 2e-5, "the display's middle, corners and points between, bent and flat, from " + std::to_string(points) + " looks: worst " + std::to_string(worst));
    float u = 0, v = 0;
    const Surface s = MakeSurface(ShapeOf(h), heads[0]);
    Check(On(s, 0, 0, &u, &v) && Near(u, 0.5, 1e-5) && Near(v, 0.5, 1e-5), "looked at straight on: its middle is in the middle of the view");
    Check(On(s, std::tan(30 * kRad), 0, &u, &v) && Near(u, 1, 1e-5), "its right edge 30 degrees to the right");
    Check(On(MakeSurface(ShapeOf(h), {Head(200, 0), {0.1f, 0.05f, -0.2f}}), 0, 0, &u, &v) && (u < 0 || u > 1), "from behind: nothing of it");
    // Outside the cylinder it is still the far wall that is seen: its inner side.
    const Surface out = MakeSurface(ShapeOf(h), {Head(20, -8), stereo::ToParent(PoseOf(h.pose), {0, 0, 3})});
    Check(On(out, 0, 0, &u, &v) && Near(u, 0.5, 1e-4) && Near(v, 0.5, 1e-4), "from outside, through the open back: the far wall");
}

void TheReticle() {
    // The game's cross is 2.2 degrees over straight ahead; it is with the head whatever the head does.
    const ui::HeadView at{kPicture, 1.0f};
    double worst = 0;
    for (const Quat& q : {Head(0, 0), Head(70, -30), Head(-20, 15, 25)}) {
        const Pose head{q, {1, 2, 3}};
        const Surface s = MakeSurface(ReticleShape(head, at, 60), head);
        for (const float u : {0.0f, ui::kReticleRestU, 1.0f})
            for (const float v : {0.0f, ui::kReticleRestV, 1.0f}) {
                float gu = -1, gv = -1;
                if (!On(s, at.X(u), at.Y(v), &gu, &gv)) worst = 9;
                worst = std::fmax(worst, std::fmax(std::fabs(gu - u), std::fabs(gv - v)));
            }
    }
    Check(worst < 1e-5, "the reticle's layer: each point where the game drew it, for any head: worst " + std::to_string(worst));
    Check(Near(std::atan(at.Y(ui::kReticleRestV)) / kRad, 2.2, 0.05), "... the cross 2.2 degrees over the view's axis");
    // The eye is 30 mm beside the head: at 60 m that is less than a tenth of a pixel of the window.
    const Pose head{Head(10, 5), {}}, eye{head.q, stereo::Rotate(head.q, {0.0301f, 0, 0})};
    float u = 0, v = 0;
    On(MakeSurface(ReticleShape(head, at, 60), eye), at.X(0.5f), at.Y(0.479f), &u, &v);
    Check(std::fabs(u - 0.5f) * 2560 < 0.5f, "seen by the eye beside it: " + std::to_string((u - 0.5f) * 2560) + " of the image's pixels aside");
    // The part the headset gets (ui::PlaceHead with the drawn rectangle) lies in the same plane at the same place.
    const ui::HeadQuad part = ui::PlaceHead(at, {150, 0, 2272, 1126}, 2560, 1440, 60);
    const Shape whole = ReticleShape({}, at, 60);
    const float left = whole.pose.p.x + (150.0f / 2560 - 0.5f) * whole.widthM, right = whole.pose.p.x + (2422.0f / 2560 - 0.5f) * whole.widthM;
    Check(Near(part.x - 0.5f * part.widthM, left, 1e-3) && Near(part.x + 0.5f * part.widthM, right, 1e-3) && part.z == whole.pose.p.z, "... as the headset's own piece of it");
}

void TheRoom() {
    // The menus' screen as xr/XrScreen.cpp places and bends it, fixed in the room 2.5 m ahead, turned 30 degrees.
    const screen::Placement p = screen::PlaceInFront(0.2f, 0.1f, 0.3f, 0, std::sin(15 * kRad), 0, std::cos(15 * kRad), 2.5f);
    const screen::CurvedScreen bent = screen::CurveScreen(3.05f, 1.72f, 2.5f, p.px, p.py, p.pz, p.qx, p.qy, p.qz, p.qw);
    Shape s;
    s.pose = {{p.qx, p.qy, p.qz, p.qw}, {bent.cx, bent.cy, bent.cz}};
    s.curved = true;
    s.radiusM = bent.radiusM, s.angleRad = bent.angleRad, s.heightM = bent.radiusM * bent.angleRad / bent.aspect;
    float u = 0, v = 0;
    const Pose first{Head(30, 0), {0.2f, 0.1f, 0.3f}};
    Check(On(MakeSurface(s, first), 0, 0, &u, &v) && Near(u, 0.5, 1e-4) && Near(v, 0.5, 1e-4), "the menus' screen, looked at where it was placed: its middle");
    Check(On(MakeSurface(s, first), std::tan(31.38f * kRad), 0, &u, &v) && Near(u, 1, 2e-3), "... its right edge 31.4 degrees to the right, as the flat one's");
    // The head turned 20 degrees to the left: the screen's middle is 20 degrees to the right.
    Check(On(MakeSurface(s, {Head(50, 0), first.p}), std::tan(20 * kRad), 0, &u, &v) && Near(u, 0.5, 1e-4) && Near(v, 0.5, 1e-4), "the head turns: the screen stays in the room");
    // Leaning 1 m closer: twice as near is not twice as wide on a cylinder, but the slow tracer knows.
    const Pose close{first.q, stereo::ToParent(first, {0.3f, -0.1f, -1})};
    double worst = 0;
    for (float tx = -0.8f; tx <= 0.8f; tx += 0.1f)
        for (float ty = -0.5f; ty <= 0.5f; ty += 0.1f) {
            const slow::Uv want = slow::Meet(s, slow::Of(close.p), slow::Turn(close.q, {tx, ty, -1}));
            if (On(MakeSurface(s, close), tx, ty, &u, &v)) worst = std::fmax(worst, std::fmax(std::fabs(want.u - u), std::fabs(want.v - v)));
            else worst = 9;
        }
    Check(worst < 2e-5, "leaning in and aside: as the slow ray tracer has it: worst " + std::to_string(worst));
}

void ThePicture() {
    Scene s;
    s.w = 2560, s.h = 1440;
    s.base = Base::Picture;
    s.picture = kPicture;
    s.cover = Seen(kEye, kPicture);
    s.imgW = 2560, s.imgH = 1440;
    s.view = WideView(s.cover, s.w, s.h);
    s.pose = s.camera = {Head(33, -7, 2), {1, 1, 1}};
    float m[3][3];
    PictureRows(s, m);
    const auto px = [&](float tx, float ty, float* x, float* y) {
        const float w = m[2][0] * tx + m[2][1] * ty + m[2][2];
        *x = (m[0][0] * tx + m[0][1] * ty + m[0][2]) / w, *y = (m[1][0] * tx + m[1][1] * ty + m[1][2]) / w;
        return w > 0;
    };
    float x, y;
    Check(px(0, 0, &x, &y) && Near(x, 1280, 0.01) && Near(y, 720, 0.01) && px(kPicture.r, kPicture.b, &x, &y) && Near(x, 2560, 0.02) && Near(y, 1440, 0.02),
          "the picture under the camera it was drawn with: pixel for pixel");
    const Area a = Needed(s);
    Check(a.x >= 470 && a.x <= 480 && a.w >= 1600 && a.w <= 1612 && a.h > 900 && a.h < 912, "wide needs " + std::to_string(a.w) + " x " + std::to_string(a.h) + " of its pixels at (" +
                                                                                               std::to_string(a.x) + ", " + std::to_string(a.y) + ")");
    s.camera.q = Times(s.pose.q, Head(-10, 0));  // 10 degrees to the right of it
    PictureRows(s, m);
    Check(px(0, 0, &x, &y) && Near(x, 1280 + std::tan(10 * kRad) / kPicture.r * 1280, 0.02) && Near(y, 720, 0.02), "a camera turned 10 degrees right looks at the picture 10 degrees right");
    s.camera.q = Times(s.pose.q, Head(180, 0));
    PictureRows(s, m);
    Check(!px(0, 0, &x, &y) && Needed(s).w > 0, "turned round: nothing of it is in the middle, and no number breaks");
}

void WhoseLayers() {
    static History h;
    Layers l, got;
    Check(!h.Newest(&got) && !h.Of(3, &got), "nothing submitted yet");
    for (uint64_t f = 100; f < 120; ++f) {
        l.head.frameId = f;
        l.place.pose.px = static_cast<float>(f);
        h.Write(l);
    }
    Check(h.Of(115, &got) && got.place.pose.px == 115 && h.Newest(&got) && got.head.frameId == 119, "a picture's layers are those of the headset frame it was drawn for");
    Check(h.Of(50, &got) && got.head.frameId == 119, "one too old: the newest");

    TwoPlaces p;
    p.Took(p.Free());
    Check(p.Shown() == -1, "taken: not shown yet");
    const int first = p.Taken();
    p.Next(true);
    Check(p.Shown() == first && p.Free() != first, "the next Present shows it, and the other place is free");
    p.Took(p.Free());
    p.Next(false);
    Check(p.Shown() == first && p.Free() != first, "one the camera guard kept back: the one before stays, its place is free again");
    p.Next(true);
    Check(p.Shown() == first, "none taken: the same again");
    bool never = true;
    for (int i = 0; i < 50; ++i) {
        never &= p.Free() != p.Shown();
        p.Took(p.Free());
        p.Next(i % 7 != 3);
    }
    Check(never, "never written into the one that is shown");
}

void CalmHead() {
    Calm c;
    float shaken = 0, seen = 0, worst = 0;
    Quat last = c.Step({}, 0), lastHead;
    for (int i = 1; i < 720; ++i) {  // ten seconds of a head held still: half a degree, 3 and 7 a second
        const float t = i / 72.0f;
        const Quat q = Head(0.35f * std::sin(t * 19) + 0.2f * std::sin(t * 44), 0.3f * std::cos(t * 23));
        const Quat s = c.Step(q, 1 / 72.0f);
        if (i > 72) shaken += AngleDeg(lastHead, q), seen += AngleDeg(last, s);
        worst = std::fmax(worst, AngleDeg(s, q));
        last = s, lastHead = q;
    }
    Check(seen < 0.35f * shaken && worst < 1, "a head held still: " + std::to_string(int(100 * seen / shaken)) + " % of its trembling is left, never more than " + std::to_string(worst) + " degrees off");
    worst = 0;
    Quat q;
    for (int i = 1; i <= 144; ++i) {  // turning 100 degrees a second for two seconds
        q = Head(100 * i / 72.0f, 0);
        worst = std::fmax(worst, AngleDeg(c.Step(q, 1 / 72.0f), q));
    }
    Check(worst <= kCalmRoomDeg + 0.01f, "a quick turn: it keeps up, " + std::to_string(worst) + " degrees behind at most");
    for (int i = 0; i < 72; ++i) last = c.Step(q, 1 / 72.0f);
    Check(AngleDeg(last, q) < 0.15f, "and it comes to rest where the head looks");
    Check(AngleDeg(c.Step(Head(120, 40), 1 / 72.0f), Head(120, 40)) < 0.01f, "a jump (recentred): at once");

    const Tangents cover = Seen(kEye, kPicture), wide = WideView(cover, 2560, 1440), room = Narrowed(wide, kCalmRoomDeg);
    Check(Near(std::atan(room.r) / kRad, 42.5, 0.05) && Near(room.t / room.r, 0.5625, 1e-4), "calm: 85 degrees across instead of 90, the same shape");
    const Quat pose = Head(12, -5);
    Check(Inside(room, Times(pose, Head(2.4f, 0)), pose, cover) && !Inside(room, Times(pose, Head(6, 0)), pose, cover), "room for its lag");
    const Quat held = KeptInside(room, Times(pose, Head(6, 0)), pose, cover);
    Check(Inside(room, held, pose, cover) && AngleDeg(held, pose) > 2.3f && AngleDeg(held, pose) < 3.5f, "further than that: held at the picture's edge, no black");
}

// A Present in play, in a pause and in a menu, from what is known then to the scene.
void APresent() {
    Config c;
    c.on = true;
    Taken t;
    t.eye = t.now = true;
    t.w = 2560, t.h = 1440;
    const Pose head{Head(15, 3), {0.2f, 0, 0.1f}};
    t.layers.eyes = 1;
    t.layers.head.head = head;
    t.layers.head.displayTime = 1'000'000'000;
    for (int e = 0; e < 2; ++e) t.layers.head.eye[e] = {Times(head, Pose{{}, {e ? 0.03f : -0.03f, 0, 0}}), e ? kEye : stereo::Fov{-54 * kRad, 40 * kRad, 44 * kRad, -55 * kRad}};
    t.drawn = {t.layers.head.eye[1].pose, stereo::Fov{-57.93f * kRad, 57.93f * kRad, 41.93f * kRad, -41.93f * kRad}};
    t.layers.hud = t.layers.cut = 1;
    t.layers.place.curved = 1, t.layers.place.radiusM = 1.4f, t.layers.place.angleDeg = 60, t.layers.place.heightM = 0.82f;
    t.hud = true, t.hudW = 2560, t.hudH = 1440, t.hudView = kPicture;
    t.lock = {true, 0.7f, 0.4f};
    t.marks = 2;
    Kept kept;
    const Scene play = SceneFor(c, t, 2560, 1440, &kept);
    Check(play.base == Base::Picture && play.panel && play.cut && play.marks == 2 && play.mask.u == 0.7f && AngleDeg(play.camera.q, head.q) < 1e-2f && Near(play.view.r, 1, 1e-3) &&
              Near(play.reticle.pose.p.z, stereo::ToParent(head, {0, 0, -60}).z, 1),
          "in play: the picture from its own camera, the display, the reticle with the head, the guns' lines");
    c.hud = false;
    const Scene bare = SceneFor(c, t, 2560, 1440, &kept);
    Check(!bare.panel && !bare.marks && bare.base == Base::Picture, "hud off: the picture alone");
    c.hud = true;
    // The pause menu: the last picture stands, the head has turned, the display is whole on its panel.
    Taken pause = t;
    pause.now = false;
    pause.layers.cut = 0;
    pause.layers.head.eye[1].pose.q = Times(head.q, Head(20, 0));
    const Scene still = SceneFor(c, pause, 2560, 1440, &kept);
    Check(still.panel && !still.cut && !still.marks && Near(AngleDeg(still.camera.q, still.pose.q), 20, 0.01), "a pause: the head looks away from the standing picture, no lines");
    // A menu: as wide as play was, on its screen; the display is in the image.
    Taken menu = t;
    menu.eye = false;
    menu.layers.eyes = menu.layers.hud = 0;
    menu.layers.screen.curved = true;
    menu.layers.screen.radiusM = 2.5f;
    c.hide = {0, 0, 0.2f, 0.1f};
    const Scene m = SceneFor(c, menu, 2560, 1440, &kept);
    Check(m.base == Base::Screen && !m.panel && m.screen.radiusM == 2.5f && Near(m.view.r, play.view.r, 1e-5) && m.hide.r == 0.2f && AngleDeg(m.camera.q, head.q) < 1e-2f, "a menu: its screen, seen as wide as play");
    // Back in play, and the last image of the menu is still the newest: it stays on the screen where that was.
    menu.layers.eyes = 1, menu.layers.screen = {};
    Check(SceneFor(c, menu, 2560, 1440, &kept).screen.radiusM == 2.5f, "between a menu and play: no jump to nowhere");
    c.wide = false;
    Check(Near(SceneFor(c, t, 2560, 1440, &kept).view.l, std::tan(-40 * kRad), 1e-5), "eye: all it sees");
    c.wide = true, c.fovDeg = 110;
    const Scene asked = SceneFor(c, t, 2560, 1440, &kept);
    Check(Near(asked.view.r, std::tan(55 * kRad), 1e-4) && asked.cover.l == kept.picture.l, "fov 110");
    Kept fresh;
    Check(Near(SceneFor(c, menu, 2560, 1440, &fresh).view.r, std::tan(55 * kRad), 1e-4), "... also in the menus before the first picture");
    // Calm: narrower, behind the head by a little, never over the picture's edge; the same moment twice does not move it.
    c.fovDeg = 0, c.calm = true;
    Kept k;
    SceneFor(c, t, 2560, 1440, &k);
    t.drawn.pose.q = Times(t.drawn.pose.q, Head(1, 0.5f));
    t.layers.head.displayTime += 13'888'889;
    const Scene calm = SceneFor(c, t, 2560, 1440, &k), again = SceneFor(c, t, 2560, 1440, &k);
    const float behind = AngleDeg(calm.camera.q, calm.pose.q);
    Check(calm.view.r < 0.95f && behind > 0.7f && behind < 1.2f && Inside(calm.view, calm.camera.q, calm.pose.q, calm.cover) && AngleDeg(again.camera.q, calm.camera.q) < 0.02f,
          "calm: the head jerked 1.1 degrees, the window is still " + std::to_string(behind) + " behind, and shows no edge");
}

}  // namespace

int main() {
    Words();
    WhatIsShown();
    TheDisplay();
    TheReticle();
    TheRoom();
    ThePicture();
    WhoseLayers();
    CalmHead();
    APresent();
    std::printf("spectator_selftest: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
