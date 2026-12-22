// M3, the AC's eyes: the eye anchor (src/body/AcEyes.h) and the head on top of it (camwrite/CamMath.h
// HeadCamera): the eye in front of and above the anchor bone along the facing, the facing from the
// game camera's yaw or the AC body's, the head's room-scale movement and rotation from there, nothing
// smoothed; the in-play gate (the camera follows the AC), its hysteresis, the garage's FOV and the
// pilot's rigs. Run:
//   build\bin\ac_eyes_selftest.exe
#include <cmath>
#include <cstdio>

#include "body/AcEyes.h"

using namespace rv::acEyes;
using rv::camwrite::CamPose;
using rv::camwrite::HeadCamera;
using rv::camwrite::HeadDelta;
using rv::camwrite::Len;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(V3 a, V3 b, float eps = 1e-4f) { return Len(a - b) < eps; }

// A game camera at `pos` looking along yaw `yawDeg` (0 = +Z, 90 = +X), pitched down `pitchDeg`.
CamPose GameCam(V3 pos, float yawDeg, float pitchDeg) {
    const float y = yawDeg * 0.017453292f, p = pitchDeg * 0.017453292f;
    CamPose c;
    c.fwd = {std::sin(y) * std::cos(p), -std::sin(p), std::cos(y) * std::cos(p)};
    c.right = {std::cos(y), 0, -std::sin(y)};
    c.up = rv::camwrite::Cross(c.fwd, c.right);
    c.pos = pos;
    return c;
}
}  // namespace

int main() {
    Anchor a;
    a.bone = {100, 12, -30};
    const EyeOptions centred;
    Check(centred.forward == 0.0f && centred.up == 0.0f && !centred.bodyFacing, "defaults: on the bone (0 forward, 0 up), the camera's yaw");
    // The rest of the test moves the eye off the bone (the first build's defaults), so the offsets are covered.
    EyeOptions defaults = centred;
    defaults.forward = 0.8f;
    defaults.up = 0.6f;

    // The chase camera 15 m behind, looking along +X and 20 deg down.
    const CamPose game = GameCam({85, 18, -30}, 90, 20);
    bool usedBody = true;
    CamPose e = EyeBase(game, a, defaults, &usedBody);
    Check(!usedBody && Near(e.fwd, {1, 0, 0}) && Near(e.up, {0, 1, 0}) && Near(e.right, {0, 0, -1}),
          "facing the camera's yaw, upright (the camera's pitch dropped)");
    Check(Near(e.pos, {100.8f, 12.6f, -30}), "the eye: the bone + 0.6 m up + 0.8 m along the facing");
    Check(Near(rv::camwrite::Cross(e.right, e.up), e.fwd), "the eye's frame: right x up = forward (the game's handedness)");

    // The body's yaw, when asked for and known.
    a.hasBodyFwd = true;
    a.bodyFwd = {0, 0.2f, 1};  // tilted: only its yaw counts
    EyeOptions body = defaults;
    body.bodyFacing = true;
    e = EyeBase(game, a, body, &usedBody);
    Check(usedBody && Near(e.fwd, {0, 0, 1}) && Near(e.pos, {100, 12.6f, -29.2f}), "facing body: the body's yaw, on the floor");
    a.hasBodyFwd = false;
    e = EyeBase(game, a, body, &usedBody);
    Check(!usedBody && Near(e.fwd, {1, 0, 0}), "facing body, the body's yaw not known: the camera's");
    a.hasBodyFwd = true;
    a.bodyFwd = {0, 1, 0};
    e = EyeBase(game, a, body, &usedBody);
    Check(!usedBody && Near(e.fwd, {1, 0, 0}), "facing body, the body pointing straight up: the camera's");
    a.hasBodyFwd = false;

    // The camera straight down: its up gives the yaw.
    CamPose down;
    down.fwd = {0, -1, 0};
    down.up = {0, 0, 1};
    down.right = {1, 0, 0};
    e = EyeBase(down, a, defaults);
    Check(Near(e.fwd, {0, 0, 1}), "the camera looking straight down: facing where its up points");
    CamPose broken;
    broken.fwd = {0, -1, 0};
    broken.up = {0, -1, 0};
    e = EyeBase(broken, a, defaults);
    Check(Near(e.fwd, {0, 0, 1}), "no yaw anywhere: +Z, no NaN");

    // Custom offsets: behind and below works too (a bone above the eyes).
    EyeOptions o = defaults;
    o.forward = -0.5f;
    o.up = -1;
    e = EyeBase(game, a, o);
    Check(Near(e.pos, {99.5f, 11, -30}), "eye_forward -0.5, eye_up -1");

    // The head on top: room scale from the eye, in the facing's frame, real metres at scale 1.
    e = EyeBase(game, a, defaults);
    HeadDelta head;
    head.pos = {0.1f, -0.05f, 0.2f};  // 10 cm right, 5 down, 20 forward of where the head began
    CamPose v = HeadCamera(e, head, 1.0f);
    Check(Near(v.pos, e.pos + V3{0.2f, -0.05f, -0.1f}), "head movement: forward is +X here, right is -Z, at 1:1");
    Check(Near(v.fwd, e.fwd), "no head rotation: looking along the facing");
    v = HeadCamera(e, head, 2.0f);
    Check(Near(v.pos, e.pos + V3{0.4f, -0.1f, -0.2f}), "scale 2 doubles the movement");
    // A head turned 90 deg to the right (game handedness: about +Y, z toward x).
    const float s45 = std::sqrt(0.5f);
    head = {};
    head.q = {0, s45, 0, s45};
    v = HeadCamera(e, head, 1.0f);
    Check(Near(v.fwd, {0, 0, -1}) && Near(v.pos, e.pos), "the head turned right: looking along the facing's right, from the eye");

    // Nothing smoothed: the next frame's bone is the next frame's eye.
    Anchor b = a;
    b.bone = a.bone + V3{3, 0, 0};
    const CamPose e1 = EyeBase(game, a, defaults), e2 = EyeBase(game, b, defaults);
    Check(Near(e2.pos - e1.pos, {3, 0, 0}), "the bone moves 3 m: the eye moves 3 m in the same frame (no lag)");

    // In play: the game camera within 100 m of the AC, whichever way it faces (run27: the facing test
    // flipped the gate whenever the AC turned).
    Anchor at;
    at.acPos = {0, 0, -16};
    CamPose chase = GameCam({0, 6, -26}, 0, 15);
    Check(InPlay(chase, at), "in play: the chase camera 10 m off");
    chase.pos = at.acPos + V3{0, 0, 29.9f};
    Check(InPlay(chase, at), "the camera facing away from the AC (it swung round): still in play");
    chase.pos = at.acPos + V3{0, 0, 150};
    Check(!InPlay(chase, at), "a scene's camera 150 m away: not in play");

    // Facing auto (the default): the AC's yaw when known, else the camera's; `facing camera` always the camera's.
    Anchor turned = a;
    turned.hasBodyFwd = true;
    turned.bodyFwd = {0, 0, -1};
    e = EyeBase(game, turned, defaults, &usedBody);
    Check(defaults.autoFacing && usedBody && Near(e.fwd, {0, 0, -1}), "facing auto: the AC's yaw when it is known");
    EyeOptions camOnly = defaults;
    camOnly.autoFacing = false;
    e = EyeBase(game, turned, camOnly, &usedBody);
    Check(!usedBody && Near(e.fwd, {1, 0, 0}), "facing camera: the camera's yaw even when the AC's is known");

    // The gate's hysteresis (22d8e1f flipped every 0.3 s in the garage): on after 1 s of passing, off
    // after 0.5 s of failing; a flicker of the input changes nothing.
    Hysteresis h;
    bool flips = false, out = false;
    for (uint64_t t = 0; t < 3000; t += 100) {
        const bool o = h.Update((t / 300) % 2 == 0, t);  // passing and failing every 0.3 s
        flips |= o != out;
        out = o;
    }
    Check(!flips && !out, "input flipping every 0.3 s: stays off");
    h.Reset();
    Check(!h.Update(true, 0) && !h.Update(true, 900) && h.Update(true, 1000), "on after 1 s of passing");
    Check(h.Update(false, 1100) && h.Update(false, 1500) && !h.Update(false, 1600), "off after 0.5 s of failing");
    Check(!h.Update(true, 1700) && !h.Update(false, 1800) && !h.Update(true, 1900) && !h.Update(true, 2800) &&
              h.Update(true, 2900),
          "a failing look restarts the wait");
    Check(GarageFov(0.48869f) && !GarageFov(0.7854f) && !GarageFov(0.75049f), "the garage's FOV: 0.48869, not a mission's or the title's");
    Check(BaseCharacterRig("c0001") && BaseCharacterRig("c0000") && !BaseCharacterRig("c0300") && !BaseCharacterRig("Master") &&
              !BaseCharacterRig(nullptr),
          "c0000 and c0001 are the pilot's rigs, not the AC's");

    // The move arm (run30: a garage screen with FOV 0.73837 let the head take the garage's camera).
    MoveArm arm;
    bool garageArmed = false;
    for (int i = 0; i < 600; ++i) garageArmed |= arm.Update({0.12f, 4.76f, 1.15f + 0.001f * (i % 3)});  // the garage's AC, still
    Check(!garageArmed, "the garage's AC never moves: never armed");
    Check(!arm.Update({500, 40, -300}) && !arm.Update({500.5f, 40, -300}), "a load's jump (over 20 m in one step) restarts, never arms");
    Check(!arm.Update({502, 40, -300}) && arm.Update({503.1f, 40, -300}), "armed after 3 m of real moving (a boost)");
    Check(arm.Update({503.1f, 40, -300}), "stays armed while standing");
    Check(!arm.Update({900, 40, -300}), "a teleport disarms until it moves again");
    arm.Reset();
    Check(!arm.armed && !arm.Update({503.1f, 40, -300}), "Reset (no anchor, the garage's FOV) disarms");

    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "PASSED", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
