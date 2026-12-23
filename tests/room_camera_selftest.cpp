// M3, room scale wired into the camera write (render/CamWrite.cpp RoomView, Compose, ComposeEye): the math the
// watcher runs, rebuilt from the pure parts (camwrite/CamMath.h RoomCamera and InStartFrame, roomscale/RoomScale.h,
// body/AcEyes.h EyeBase, nstereo/EyePatch.h for native stereo's right eye). Checks: at scale 1 inside the reach
// the room camera is exactly the old head camera (both eyes); the head's offset is turned into the AC's facing;
// the reach holds the view smoothly (no step larger than the head's own) and lets go at once; both eyes carry
// the same room offset, and native stereo's right eye (the left camera moved by the eye distance along its right
// axis) is exactly the right eye composed on its own, held at the reach or not; `scale auto` follows the eyes.
// Run:
//   build\bin\room_camera_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>

#include "body/AcEyes.h"
#include "body/VrikMath.h"
#include "camwrite/CamMath.h"
#include "nstereo/EyePatch.h"
#include "roomscale/RoomScale.h"

namespace st = rv::stereo;
namespace cw = rv::camwrite;
namespace rs = rv::roomscale;

namespace {
int g_failures = 0;
int g_checks = 0;
void Check(bool ok, const char* what) {
    ++g_checks;
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(cw::V3 a, cw::V3 b, float eps = 1e-4f) { return cw::Len(a - b) < eps; }
bool NearPose(const cw::CamPose& a, const cw::CamPose& b, float eps = 1e-4f) {
    return Near(a.pos, b.pos, eps) && Near(a.fwd, b.fwd, eps) && Near(a.up, b.up, eps) && Near(a.right, b.right, eps);
}
cw::V3 ToCw(rs::V3 v) { return {v.x, v.y, v.z}; }
rs::V3 ToRs(cw::V3 v) { return {v.x, v.y, v.z}; }

// OpenXR's right-handed rotation about an axis (positive about +Y turns left).
st::Quat AxisAngle(float x, float y, float z, float a) {
    const float s = std::sin(a * 0.5f);
    return {x * s, y * s, z * s, std::cos(a * 0.5f)};
}
constexpr float kDeg = 0.017453292f;
constexpr float kIpd = 0.064f;
const cw::V3 kAc{12, 0, -4};  // the AC's placement (AcBase)

// The headset as CamWrite sees it: the reference pose (g_ref) and a head now, its two eyes IPD apart along the
// head's own x axis, all in LOCAL.
struct Headset {
    st::Pose ref;
    st::Pose head;
    st::Pose eye[2];
    void Eyes() {
        for (int i = 0; i < 2; ++i) {
            eye[i].q = head.q;
            eye[i].p = st::Add(head.p, st::Rotate(head.q, {i == 0 ? -kIpd * 0.5f : kIpd * 0.5f, 0, 0}));
        }
    }
    // The head `local` metres from the reference (in the reference's own axes), turned by `turn` from it.
    void Place(st::Vec3 local, st::Quat turn) {
        head.p = st::Add(ref.p, st::Rotate(ref.q, local));
        head.q = cw::Mul(ref.q, turn);
        Eyes();
    }
};

// PrepareStereo's per-eye numbers (CamWrite.cpp): the eye's pose for the layer and its offset for room scale.
struct EyePass {
    st::Pose pose;
    st::Vec3 eyeOffset;
};
EyePass Prepare(const Headset& h, int i, float ipdScale, float scale) {
    const st::Vec3 offset = st::Scale(st::Sub(h.eye[i].p, h.head.p), ipdScale);
    const st::Vec3 moved = st::Sub(h.head.p, h.ref.p);
    EyePass e;
    e.pose.q = h.eye[i].q;
    e.pose.p = st::Add(h.ref.p, st::Scale(st::Add(moved, offset), scale));
    e.eyeOffset = st::Scale(offset, scale);
    return e;
}

// ComposeEye's two paths: without room scale (as before), and with the room's view.
cw::CamPose OldEye(const cw::CamPose& base, const Headset& h, const EyePass& e) {
    return cw::HeadCamera(base, cw::HeadFromXr(h.ref, e.pose), 1.0f);
}
cw::CamPose RoomEye(const cw::CamPose& base, const Headset& h, const EyePass& e, cw::V3 view) {
    return cw::RoomCamera(base, cw::HeadFromXr(h.ref, e.pose).q, view, cw::InStartFrame(h.ref, e.eyeOffset));
}

// Native stereo's right eye: the left eye's written camera (CSCamera rows R, U, F, P) moved by `shift` along
// its right axis, as the replay patches it (nstereo::Patch, kWorld in the CSCamera layout).
cw::CamPose ReplayRight(const cw::CamPose& left, float shift) {
    const cw::CamMatrix m = cw::ToMatrix(left, cw::CamMatrix{});
    float w[16];
    std::memcpy(w, m.f, sizeof(w));
    const rv::nstereo::EyeCamera c = rv::nstereo::MakeEyeCamera(w);
    rv::nstereo::Patch(w, rv::nstereo::kWorld, true, c, shift);
    cw::CamMatrix out;
    std::memcpy(out.f, w, sizeof(w));
    return cw::FromMatrix(out);
}

// The room, stepped as the watcher steps it (RoomView: the head delta from g_ref, the AC's position, the yaw of
// the eye base), the head walked from the reference to `local`/`turn` at about 1 m/s.
struct Room {
    rs::RoomScale room;
    rs::Settings s;
    rs::Output o;
    float eyeScale = 1.0f;
    void Step(const Headset& h, const cw::CamPose& base, cw::V3 ac) {
        const cw::HeadDelta d = cw::HeadFromXr(h.ref, h.head);
        rs::Input in;
        in.headValid = true;
        in.headPos = ToRs(d.pos);
        in.headQ = d.q;
        in.acValid = true;
        in.acPos = ToRs(ac);
        in.frameYaw = rs::YawFromForward(base.fwd.x, base.fwd.z);
        in.dt = 1.0f / 90.0f;
        rs::Settings use = s;
        use.scale = rs::ResolveScale(s, eyeScale);
        o = room.Step(in, use);
    }
};

cw::CamPose AcBase(float acYawDeg) {
    rv::acEyes::Anchor a;
    a.bone = {12, 9.61f, -4};  // the rest head's height (docs/AC-EYES.md 1); near the origin, for float precision
    a.acPos = {12, 0, -4};
    a.hasBodyFwd = true;
    a.bodyFwd = {std::sin(acYawDeg * kDeg), 0, std::cos(acYawDeg * kDeg)};
    cw::CamPose game;  // the chase camera behind: only its yaw matters when the body's is not known
    game.pos = {2, 14, -4};
    return rv::acEyes::EyeBase(game, a, rv::acEyes::EyeOptions{});
}

void TestSameAsBeforeInsideTheReach() {
    // The AC faces 35 deg right; the player started facing 40 deg left in LOCAL, then leaned 30 cm forward,
    // 12 cm right, 5 cm down while turning 25 deg right, looking 15 deg down, rolling 5 deg.
    const cw::CamPose base = AcBase(35.0f);
    Headset h;
    h.ref.q = AxisAngle(0, 1, 0, 40 * kDeg);
    h.ref.p = {1.0f, 1.6f, -2.0f};
    Room room;
    room.s = rs::Parse("seated\n").settings;
    const st::Quat turn = cw::Mul(cw::Mul(AxisAngle(0, 1, 0, -25 * kDeg), AxisAngle(1, 0, 0, -15 * kDeg)),
                                  AxisAngle(0, 0, 1, 5 * kDeg));
    const st::Vec3 lean{0.12f, -0.05f, -0.30f};
    const int n = 60;
    for (int i = 0; i <= n; ++i) {
        const float t = static_cast<float>(i) / n;
        // The turn grows with the lean (a slerp is not needed: a small turn, any path will do).
        const st::Quat q = i == n ? turn : cw::Mul(AxisAngle(0, 1, 0, -25 * kDeg * t), AxisAngle(1, 0, 0, -15 * kDeg * t));
        h.Place(st::Scale(lean, t), q);
        room.Step(h, base, kAc);
    }
    Check(room.o.valid && room.o.room.z > 0.0f, "the room has the lean");
    const cw::HeadDelta d = cw::HeadFromXr(h.ref, h.head);
    Check(Near(ToCw(room.o.view), d.pos, 1e-4f), "scale 1 inside the reach: the room's view is the head's own movement");
    for (int i = 0; i < 2; ++i) {
        const EyePass e = Prepare(h, i, 1.0f, 1.0f);
        Check(NearPose(RoomEye(base, h, e, ToCw(room.o.view)), OldEye(base, h, e)),
              i == 0 ? "scale 1 inside the reach: the left eye's camera is exactly the old one"
                     : "scale 1 inside the reach: the right eye's camera is exactly the old one");
    }
    // The head file alone (Compose): the head's centre, no eye offset.
    cw::HeadDelta hd = d;
    Check(NearPose(cw::RoomCamera(base, hd.q, ToCw(room.o.view), {}), cw::HeadCamera(base, hd, 1.0f)),
          "the head file alone (Compose): the same camera as before");
}

void TestTurnedIntoTheAcsFacing() {
    // The AC faces +X (yaw 90). The player, facing LOCAL -Z at the start, leans 20 cm forward: the view moves
    // 20 cm along +X in the world, whatever way the room faces.
    const cw::CamPose base = AcBase(90.0f);
    Headset h;
    h.ref.p = {0.3f, 1.2f, 0.4f};
    h.ref.q = AxisAngle(0, 1, 0, -70 * kDeg);  // the room turned: only the start's yaw is the reference
    Room room;
    room.s = rs::Parse("seated\n").settings;
    for (int i = 0; i <= 30; ++i) {
        h.Place({0, 0, -0.2f * i / 30.0f}, st::Quat{});
        room.Step(h, base, kAc);
    }
    const cw::CamPose c = cw::RoomCamera(base, cw::HeadFromXr(h.ref, h.head).q, ToCw(room.o.view), {});
    Check(Near(c.pos - base.pos, {0.2f, 0, 0}, 1e-4f), "a 20 cm lean forward moves the view 20 cm along the AC's facing (+X)");
    Check(Near(c.fwd, {1, 0, 0}, 1e-4f), "looking straight on: the AC's facing");
}

void TestReachHoldsSmoothly() {
    // `roomscale_radius 0.5`, seated: walk 1.5 m forward at 1 m/s, then 10 cm back.
    const cw::CamPose base = AcBase(0.0f);
    Headset h;
    h.ref.p = {0, 1.6f, 0};
    Room room;
    bool followSaid = false;
    std::string note, error;
    rs::ParseWord({"seated"}, "", room.s, followSaid, &note, &error);
    rs::ParseWord({"radius", "0.5"}, "roomscale_", room.s, followSaid, &note, &error);
    Check(error.empty() && note == "roomscale_radius 0.5 m" && room.s.reach[rs::kForward] == 0.5f &&
              std::fabs(room.s.reach[rs::kBack] - 0.5f * 2.0f / 3.0f) < 1e-6f,
          "radius 0.5: forward, side and down 0.5 m, back and up a third less");
    room.s.on = true;
    float last = 0.0f, mostStep = 0.0f, most = 0.0f;
    bool backwards = false;
    const int n = 135;  // 1.5 m at 1 m/s, 90 steps a second
    cw::CamPose c;
    for (int i = 0; i <= n; ++i) {
        h.Place({0, 0, -1.5f * i / n}, st::Quat{});
        room.Step(h, base, kAc);
        c = cw::RoomCamera(base, cw::HeadFromXr(h.ref, h.head).q, ToCw(room.o.view), {});
        const float z = c.pos.z - base.pos.z;
        if (z < last - 1e-6f) backwards = true;
        if (z - last > mostStep) mostStep = z - last;
        if (z > most) most = z;
        last = z;
    }
    Check(most < 0.5f && most > 0.45f, "1.5 m forward: the view is held inside the 0.5 m radius, close to its edge");
    Check(mostStep <= 1.5f / n + 1e-5f, "the view never moves further in a frame than the head did (no snap)");
    Check(!backwards, "the view never moves backwards while the head goes forward");
    const float held = last;
    h.Place({0, 0, -1.5f + 0.1f / 9.0f}, st::Quat{});
    room.Step(h, base, kAc);
    c = cw::RoomCamera(base, cw::HeadFromXr(h.ref, h.head).q, ToCw(room.o.view), {});
    Check(c.pos.z - base.pos.z < held - 0.002f, "the first step back (1.1 cm) moves the view back at once (slower in the soft edge)");
    for (int i = 2; i <= 9; ++i) {
        h.Place({0, 0, -1.5f + 0.1f * i / 9.0f}, st::Quat{});
        room.Step(h, base, kAc);
    }
    c = cw::RoomCamera(base, cw::HeadFromXr(h.ref, h.head).q, ToCw(room.o.view), {});
    Check(std::fabs(c.pos.z - base.pos.z - 0.4f) < 1e-3f,
          "10 cm back from the edge: the view 0.4 m out, past the soft edge (nothing stuck at the reach)");
    Check(Near(c.fwd, base.fwd) && Near(c.up, {0, 1, 0}), "held at the reach: the view still looks where the head looks");
}

void TestBothEyesShareTheRoom() {
    const cw::CamPose base = AcBase(-120.0f);
    for (int held = 0; held < 2; ++held) {
        Headset h;
        h.ref.q = AxisAngle(0, 1, 0, 15 * kDeg);
        h.ref.p = {-0.5f, 1.7f, 0.8f};
        Room room;
        room.s = rs::Parse("seated\n").settings;
        const float reachOut = held ? 2.0f : 0.25f;  // inside the reach, then far past it (held at the edge)
        const int n = static_cast<int>(reachOut * 90.0f);
        const st::Quat turn = cw::Mul(AxisAngle(0, 1, 0, 30 * kDeg), AxisAngle(1, 0, 0, 10 * kDeg));
        for (int i = 0; i <= n; ++i) {
            h.Place({0.3f * i / n, 0, -reachOut * i / n}, i == n ? turn : st::Quat{});  // the turn at the end
            room.Step(h, base, kAc);
        }
        const cw::V3 view = ToCw(room.o.view);
        const EyePass l = Prepare(h, 0, 1.0f, 1.0f), r = Prepare(h, 1, 1.0f, 1.0f);
        const cw::CamPose left = RoomEye(base, h, l, view), right = RoomEye(base, h, r, view);
        const float shift = st::Length(st::Sub(r.pose.p, l.pose.p));  // PrepareStereo's sp->shift
        const cw::CamPose replay = ReplayRight(left, shift);
        Check(NearPose(replay, right, 2e-5f), held ? "held at the reach: the replay's right eye is the right eye composed on its own"
                                                   : "inside the reach: the replay's right eye is the right eye composed on its own");
        Check(std::fabs(cw::Len(right.pos - left.pos) - kIpd) < 1e-5f,
              held ? "held at the reach: the eyes stay the IPD apart (the reach holds the head, not the eyes)"
                   : "inside the reach: the eyes are the IPD apart");
        // The eyes' midpoint is the head's centre: the eye base plus the room's view, in the AC's frame.
        cw::CamPose yaw;
        cw::YawFrame(base, &yaw);
        const cw::V3 centre = base.pos + yaw.right * view.x + yaw.up * view.y + yaw.fwd * view.z;
        Check(Near((left.pos + right.pos) * 0.5f, centre, 1e-5f),
              held ? "held at the reach: both eyes around the same room offset" : "inside the reach: both eyes around the same room offset");
        if (held) {
            Check(rs::ReachNorm(room.o.room, room.s.reach) <= 1.0f + 1e-4f,
                  "held at the reach: 2 m out, the neck stays within the reach (the eye swings about it as the head turns)");
            const cw::CamPose old = OldEye(base, h, l);
            Check(cw::Len(old.pos - base.pos) > 1.9f && cw::Len(left.pos - base.pos) < 0.8f,
                  "without room scale the eye would be 2 m out of the AC's head; with it, under 0.8 m");
        }
    }
}

void TestScaleAuto() {
    rs::Settings s;
    Check(s.scaleAuto && !s.on, "defaults: off, scale auto");
    Check(rs::ResolveScale(s, 1.0f) == 1.0f && rs::ResolveScale(s, 2.5f) == 2.5f, "auto: the eyes' scale");
    Check(rs::ResolveScale(s, 0.0f) == 0.1f && rs::ResolveScale(s, 100.0f) == 20.0f && rs::ResolveScale(s, NAN) == 1.0f,
          "auto: kept within 0.1..20 (1 when not a number)");
    bool followSaid = false;
    std::string note, error;
    rs::ParseWord({"scale", "3"}, "roomscale_", s, followSaid, &note, &error);
    Check(!s.scaleAuto && rs::ResolveScale(s, 1.0f) == 3.0f && note == "roomscale_scale 3", "a number: that number");
    rs::ParseWord({"scale", "AUTO"}, "roomscale_", s, followSaid, &note, &error);
    Check(s.scaleAuto && note == "roomscale_scale auto", "auto again (any case)");

    // The eyes at scale 2 (the stereo file's `scale 2`): a pure 15 cm lean moves both eyes 30 cm, the eye distance
    // doubles with it, and the room camera is the old camera (motion and eyes agree at any scale with auto).
    const cw::CamPose base = AcBase(10.0f);
    Headset h;
    h.ref.p = {0, 1.6f, 0};
    Room room;
    room.s = rs::Parse("seated\nscale auto\nradius 1.5\n").settings;
    room.eyeScale = 2.0f;
    for (int i = 0; i <= 30; ++i) {
        h.Place({0, 0, -0.15f * i / 30.0f}, st::Quat{});
        room.Step(h, base, kAc);
    }
    Check(std::fabs(room.o.view.z - 0.30f) < 1e-4f, "scale auto with the eyes at 2: a 15 cm lean moves the view 30 cm");
    for (int i = 0; i < 2; ++i) {
        const EyePass e = Prepare(h, i, 1.0f, 2.0f);
        Check(NearPose(RoomEye(base, h, e, ToCw(room.o.view)), OldEye(base, h, e)),
              i == 0 ? "scale auto at 2: the left eye where the old camera put it" : "scale auto at 2: the right eye too");
    }
    const EyePass l = Prepare(h, 0, 1.0f, 2.0f), r = Prepare(h, 1, 1.0f, 2.0f);
    const cw::CamPose left = RoomEye(base, h, l, ToCw(room.o.view));
    const cw::CamPose right = RoomEye(base, h, r, ToCw(room.o.view));
    Check(std::fabs(cw::Len(right.pos - left.pos) - 2.0f * kIpd) < 1e-5f, "scale 2: the eyes twice the IPD apart");
    Check(NearPose(ReplayRight(left, st::Length(st::Sub(r.pose.p, l.pose.p))), right, 2e-5f),
          "scale 2: the replay's right eye matches");
}

void TestInStartFrame() {
    st::Pose ref;
    ref.q = cw::Mul(AxisAngle(0, 1, 0, 50 * kDeg), AxisAngle(1, 0, 0, 20 * kDeg));  // pitch is not the reference
    ref.p = {3, 1, -2};
    st::Pose now = ref;
    now.p = st::Add(ref.p, {0.1f, -0.2f, 0.35f});
    const cw::HeadDelta d = cw::HeadFromXr(ref, now);
    Check(Near(cw::InStartFrame(ref, {0.1f, -0.2f, 0.35f}), d.pos, 1e-6f), "InStartFrame is HeadFromXr's position rule");
    const cw::V3 r = cw::InStartFrame(ref, st::Rotate(cw::XrYawOnly(ref.q), {0.064f, 0, 0}));
    Check(Near(r, {0.064f, 0, 0}, 1e-6f), "an offset along the start's own right is +X");
}

// The hands while the AC walks after a step: body/VrikFrame.h places them from the camera's drawn eye less the head's own
// movement, which MapHand adds again. So a hand is where it is from your head, at the AC's size, whatever the room's offset
// is: no jump when the walk begins or ends, no lag while the view comes back to the AC's eyes.
void TestHandsStayWithYou() {
    Headset h;
    h.ref.p = {0.3f, 1.6f, -0.2f};
    h.ref.q = AxisAngle(0, 1, 0, 40 * kDeg);
    cw::CamPose base = AcBase(25);
    rv::vrik::MapSettings map;
    map.scale = 8.19f;
    map.yawRad = rs::YawFromForward(base.fwd.x, base.fwd.z);
    Room room;
    cw::V3 ac = kAc, eyes = base.pos, last[2];
    const st::Vec3 fromHead[2] = {{-0.25f, -0.45f, -0.35f}, {0.2f, -0.6f, 0.1f}};  // held forward; at the hip
    float worst = 0, jump = 0, off = 0, speed = 0;
    bool walked = false;
    for (int f = 0; f < 90 * 4; ++f) {
        const float t = std::fmin(1.0f, std::fmax(0.0f, (f - 90) / 54.0f));  // stands 1 s, then 60 cm ahead in 0.6 s
        const float e = t * t * t * (10 - 15 * t + 6 * t * t);
        h.Place({0, -0.03f * 4 * t * (1 - t), -0.6f * e}, AxisAngle(0, 1, 0, 0.3f * std::sin(f * 0.05f)));
        base.pos = eyes + (ac - kAc);
        room.Step(h, base, ac);
        const cw::HeadDelta d = cw::HeadFromXr(h.ref, h.head);
        const cw::V3 centre = cw::RoomCamera(base, d.q, ToCw(room.o.view), {}).pos;
        const cw::V3 origin = centre - rv::vrik::BaseToModel(cw::InStartFrame(h.ref, st::Sub(h.head.p, h.ref.p)), map);
        for (int side = 0; side < 2; ++side) {
            const st::Pose grip{h.head.q, st::Add(h.head.p, st::Rotate(h.ref.q, fromHead[side]))};
            const cw::V3 hand = rv::vrik::MapHand(h.ref, h.head, grip, origin, side, map).grip - centre;
            const st::Vec3 at = fromHead[side];  // the reference's own axes: x right, y up, -z ahead
            const cw::V3 want = base.right * (8.19f * at.x) + cw::V3{0, 8.19f * at.y, 0} + base.fwd * (-8.19f * at.z);
            worst = std::fmax(worst, cw::Len(hand - want));
            if (f) jump = std::fmax(jump, cw::Len(hand - last[side]));
            last[side] = hand;
        }
        walked = walked || room.o.following;
        off = std::fmax(off, room.o.view.z);
        // An AC that walks where the stick says (here the frame is the stick's), 28.7 m/s with 130 m/s2.
        const bool push = room.o.stick[0] != 0 || room.o.stick[1] != 0;
        speed = push ? std::fmin(28.7f, speed + 130.0f / 90) : std::fmax(0.0f, speed - 450.0f / 90);
        ac = ac + cw::V3{base.fwd.x, 0, base.fwd.z} * (speed / 90);
    }
    Check(walked && room.room.starts() == 1 && !room.o.following && cw::Len(ac - kAc) > 3.0f && off > 0.2f, "a 60 cm step: the view leaves the AC's eyes, the AC walks after it");
    Check(std::fabs(room.o.view.z) < 0.25f, "...and the view is back at its eyes (the head's turning aside)");
    std::printf("      the hands: %.5f m off at worst, %.5f m in a frame\n", worst, jump);
    Check(worst < 2e-4f && jump < 2e-4f, "both hands stay where yours are from your head, at the AC's size, in every frame of it: no jump, no lag");
}

}  // namespace

int main() {
    TestInStartFrame();
    TestHandsStayWithYou();
    TestSameAsBeforeInsideTheReach();
    TestTurnedIntoTheAcsFacing();
    TestReachHoldsSmoothly();
    TestBothEyesShareTheRoom();
    TestScaleAuto();
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
