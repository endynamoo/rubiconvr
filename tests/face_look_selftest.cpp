// M3, face-look (src/camwrite/FaceLook.h, docs/FACE-LOOK.md): the angles (wrap-around at +-180 degrees),
// the head's yaw and pitch from its pose, the smoothing and dead zone, the calibration, the switch file and
// the controller (engage without a jump, the stick absorbed, no loop between the view and the rig, the
// hold check, the gate). Run:
//   build\bin\face_look_selftest.exe
#include <cmath>
#include <cstdio>

#include "camwrite/CamMath.h"
#include "camwrite/FaceLook.h"

using namespace rv::facelook;
namespace st = rv::stereo;
namespace cw = rv::camwrite;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) <= eps; }
// Angles: equal up to a whole turn.
bool NearAngle(float a, float b, float eps = 1e-3f) { return std::fabs(Wrap(a - b)) <= eps; }

st::Quat AxisAngle(float x, float y, float z, float rad) {
    const float s = std::sin(rad * 0.5f);
    return {x * s, y * s, z * s, std::cos(rad * 0.5f)};
}
// An OpenXR head turned `yaw` to the RIGHT (clockwise seen from above: about +Y by -yaw), then pitched
// `pitch` up (about its own +X).
st::Pose XrHead(float yawDeg, float pitchDeg) {
    st::Pose p;
    p.q = cw::Mul(AxisAngle(0, 1, 0, -yawDeg * kDeg), AxisAngle(1, 0, 0, pitchDeg * kDeg));
    p.p = {0.1f, 1.6f, -0.2f};
    return p;
}

// A game whose rig keeps what we write (plus the stick), for the controller.
struct Sim {
    Config c;
    Controller ctl;
    Inputs in;
    Outputs o;
    float rig = 0;  // the yaw field
    Sim() {
        c.on = true;
        c.smooth = 0.1f;
        in.want = in.acEyes = in.follow = in.haveRot = in.haveCam = in.haveHead = true;
        in.dt = 1.0f / 90;
        in.refGen = 1;
    }
    // One frame: the controller sees the field, we write, then the game adds `stick` to what is there.
    void Frame(float stick = 0) {
        in.rotYaw = rig;
        o = ctl.Tick(c, in);
        if (o.writeYaw) rig = o.yaw;
        rig = Wrap(rig + stick);
    }
};
}  // namespace

int main() {
    // ---- Wrap-around ----
    Check(Near(Wrap(1.5f * kPi), -0.5f * kPi) && Near(Wrap(-1.5f * kPi), 0.5f * kPi), "wrap: 270 is -90, -270 is 90");
    Check(Near(Wrap(kPi), kPi) && Near(Wrap(-kPi), kPi), "wrap: +-180 is +180 (the range is (-180, 180])");
    Check(NearAngle(Wrap(7 * kPi), kPi) && Near(Wrap(6 * kPi + 0.5f), 0.5f, 1e-3f) && Near(Wrap(0.25f), 0.25f) &&
              std::fabs(Wrap(7 * kPi)) <= kPi,
          "wrap: many turns, and a small angle as it is");
    Check(Wrap(NAN) == 0 && Wrap(INFINITY) == 0, "wrap: not finite is 0");

    // ---- Yaw and pitch of a direction (the game's atan2(x, z)) ----
    Check(Near(YawOf({0, 0, 1}), 0) && Near(YawOf({1, 0, 0}), kPi / 2) && Near(YawOf({-1, 0, 0}), -kPi / 2) &&
              NearAngle(YawOf({0, 0, -1}), kPi),
          "yaw: +Z 0, +X +90, -X -90, -Z 180");
    Check(Near(YawOf({0, 1, 0}, 0.7f), 0.7f) && Near(YawOf({0, -1, 0}, -0.3f), -0.3f), "yaw: straight up or down keeps the old");
    Check(Near(PitchOf({0, 1, 1}), kPi / 4) && Near(PitchOf({1, -1, 0}), -kPi / 4), "pitch: up positive");
    const V3 d = YawDir(0.6f);
    Check(Near(YawOf(d), 0.6f) && Near(d.y, 0) && Near(cw::Len(d), 1), "yaw dir: on the floor, unit, the same yaw back");

    // ---- The head's look, as the head camera turns ----
    const st::Pose level = XrHead(0, 0);
    Look l = HeadLook(level, XrHead(30, 0));
    Check(Near(l.yaw, 30 * kDeg, 1e-3f) && Near(l.pitch, 0, 1e-3f), "head: 30 deg to the right is yaw +30 (toward +X)");
    l = HeadLook(level, XrHead(0, 20));
    Check(Near(l.yaw, 0, 1e-3f) && Near(l.pitch, 20 * kDeg, 1e-3f), "head: 20 deg up is pitch +20");
    l = HeadLook(level, XrHead(-50, -15));
    Check(Near(l.yaw, -50 * kDeg, 1e-3f) && Near(l.pitch, -15 * kDeg, 1e-3f), "head: left and down together");
    l = HeadLook(XrHead(-90, 0), XrHead(-80, 0));
    Check(Near(l.yaw, 10 * kDeg, 1e-3f), "head: relative to the reference (ref 90 left, head 80 left: +10)");
    l = HeadLook(XrHead(170, 0), XrHead(-170, 0));
    Check(Near(l.yaw, 20 * kDeg, 1e-3f), "head: across the back of the room (170 to -170 is +20)");
    l = HeadLook(XrHead(0, 0), XrHead(25, 30));
    Check(Near(l.yaw, 25 * kDeg, 1e-3f), "head: looking up does not change the yaw");
    l = HeadLook(level, XrHead(0, 90), 0.4f);
    Check(Near(l.yaw, 0.4f) && Near(l.pitch, kPi / 2, 1e-3f), "head: straight up keeps the last yaw");
    bool refOk = true;
    for (float a : {-170.0f, -90.0f, -10.0f, 0.0f, 35.0f, 120.0f, 179.0f})
        for (float b : {-150.0f, 0.0f, 60.0f, 175.0f})
            refOk &= NearAngle(HeadLook(XrHead(a, 0), XrHead(b, 0)).yaw, RefYaw(XrHead(b, 0)) - RefYaw(XrHead(a, 0)));
    Check(refOk, "head: the look's yaw is the difference of the two poses' own yaws (RefYaw), any pair");
    Check(Near(RefYaw(XrHead(30, 0)), 30 * kDeg, 1e-3f) && Near(RefYaw(XrHead(30, 40)), 30 * kDeg, 1e-3f),
          "ref yaw: a pose's own yaw, its pitch ignored");

    // ---- The head camera turns from the base face-look gives it: the world look is base + head ----
    {
        cw::CamPose game;
        game.fwd = {0.3f, -0.2f, 0.93f};  // any game camera
        game.pos = {5, 6, 7};
        bool all = true;
        for (float base : {-3.0f, -1.2f, 0.0f, 0.8f, 3.1f})
            for (float yaw : {-60.0f, 0.0f, 25.0f, 170.0f}) {
                const cw::CamPose b = WithYaw(game, base);
                all &= Near(b.pos.x, 5) && Near(cw::Len(b.right), 1) && Near(b.up.y, 1) && cw::IsRigid(cw::ToMatrix(b, cw::CamMatrix{}));
                const cw::HeadDelta h = cw::HeadFromXr(level, XrHead(yaw, 10));
                const cw::CamPose v = cw::HeadCamera(b, h, 1.0f);
                all &= NearAngle(YawOf(v.fwd), base + HeadLook(level, XrHead(yaw, 10)).yaw, 2e-3f);
                all &= Near(PitchOf(v.fwd), 10 * kDeg, 2e-3f);
            }
        Check(all, "view: HeadCamera(WithYaw(base)) looks at base + the head's yaw, with the head's pitch (no game yaw in it)");
    }

    // ---- Smoothing, the short way round ----
    Check(Near(SmoothAngle(0.2f, 1.0f, 0.01f, 0), 1.0f) && Near(SmoothAngle(0.2f, 1.0f, 0, 0.1f), 0.2f),
          "smooth: tau 0 is at once; dt 0 stays");
    Check(Near(SmoothAngle(0, 1.0f, 0.1f, 0.1f), 1.0f - std::exp(-1.0f), 1e-4f), "smooth: one time constant covers 63 %");
    {
        float a = 170 * kDeg;
        bool shortWay = true;
        for (int i = 0; i < 200; ++i) {
            a = SmoothAngle(a, -170 * kDeg, 1.0f / 90, 0.1f);
            shortWay &= std::fabs(a) >= 169.9f * kDeg;  // through 180, never through 0
        }
        Check(shortWay && NearAngle(a, -170 * kDeg, 1e-3f), "smooth: 170 to -170 goes through 180 (20 deg), not through 0");
        float b = 0;
        bool noOvershoot = true;
        for (int i = 0; i < 100; ++i) {
            b = SmoothAngle(b, 0.5f, 0.05f, 0.02f);
            noOvershoot &= b <= 0.5f + 1e-5f;
        }
        Check(noOvershoot && Near(b, 0.5f, 1e-4f), "smooth: never overshoots, even with dt over tau");
    }

    // ---- The dead zone ----
    const float z10 = 10 * kDeg;
    Check(Near(DeadZone(0, 5 * kDeg, z10), 0) && Near(DeadZone(0, 25 * kDeg, z10), 15 * kDeg) &&
              Near(DeadZone(0, -25 * kDeg, z10), -15 * kDeg),
          "dead zone: inside stays; outside moves to the edge, both sides");
    Check(NearAngle(DeadZone(175 * kDeg, -175 * kDeg, z10), 175 * kDeg) &&
              NearAngle(DeadZone(175 * kDeg, -165 * kDeg, z10), -175 * kDeg),
          "dead zone: across 180");
    Check(Near(DeadZone(0.3f, -0.4f, 0), -0.4f), "dead zone: 0 follows the look exactly");

    // ---- Calibration ----
    float off = -1;
    Check(YawOffset(0.5f, 0.5f, &off) && off == 0, "offset: the same yaw: 0");
    Check(YawOffset(Wrap(0.5f + kPi), 0.5f, &off) && Near(off, kPi), "offset: the opposite yaw: 180");
    Check(YawOffset(Wrap(3.0f + kPi + 5 * kDeg), 3.0f, &off) && Near(off, kPi), "offset: opposite within 10 deg, across the seam");
    Check(!YawOffset(0.5f + 30 * kDeg, 0.5f, &off), "offset: 30 deg off is neither: refused");
    Check(PitchSign(-0.17f, -0.17f) == 1 && PitchSign(0.17f, -0.17f) == -1 && PitchSign(0.2f, -0.17f) == -1,
          "pitch sign: the same 1, negated -1 (within 30 %)");
    Check(PitchSign(0.1f, 1 * kDeg) == 0 && PitchSign(0.5f, -0.17f) == 0 && PitchSign(0, -0.17f) == 0,
          "pitch sign: undecided under 3 deg, or sizes that disagree");

    // ---- The switch file ----
    {
        ConfigParse p = ParseConfig("");
        Check(!p.config.Any() && p.errors.empty(), "file: empty is off");
        p = ParseConfig("# a comment only\n  \n");
        Check(!p.config.Any() && p.errors.empty(), "file: comments are off");
        p = ParseConfig("probe\non   # writes\npitch on\nsmooth 0.2\ndeadzone 10\nabsorb off\npitchsign -1\npitchlimit 45\n"
                        "recenter\nfield yaw 1F4\nfield pitch 0x1f0\n");
        const Config& c = p.config;
        Check(c.probe && c.on && c.pitch && Near(c.smooth, 0.2f) && Near(c.deadZone, 10 * kDeg) && !c.absorb &&
                  c.pitchSign == -1 && Near(c.pitchLimit, 45 * kDeg) && c.recenter && c.yawField == 0x1F4 &&
                  c.pitchField == 0x1F0 && p.errors.empty(),
              "file: every word");
        const Config d;
        Check(!d.pitch && Near(d.smooth, 0.06f) && d.deadZone == 0 && d.absorb && d.pitchSign == 0 &&
                  Near(d.pitchLimit, 60 * kDeg) && d.yawField == 0x1E4 && d.pitchField == 0x1E0,
              "file: the defaults (pitch off, smooth 0.06 s, absorb on, m_camRot's fields)");
        p = ParseConfig("smooth 5\ndeadzone -1\npitch maybe\nfield yaw 1e3\nfield yaw ad0\nfield roll 1e4\nwhatever\non now\n");
        Check(p.errors.size() == 8 && !p.config.on && p.config.yawField == 0x1E4, "file: bad values are refused one by one");
        p = ParseConfig("PROBE\nOn\nPitch ON\n");
        Check(p.config.probe && p.config.on && p.config.pitch, "file: any case");
        p = ParseConfig("on\noff\n");
        Check(!p.config.on, "file: off after on");
    }

    // ---- The controller ----
    {
        Sim s;
        s.in.camYaw = 20 * kDeg;
        s.rig = 20 * kDeg;  // m_camRot.y = the camera's forward yaw
        s.in.head.yaw = 30 * kDeg;
        s.in.haveFacing = true;
        s.in.facingYaw = 20 * kDeg;
        s.Frame();
        Check(s.ctl.state() == State::Engaged && s.ctl.TakeEngaged() && !s.ctl.TakeEngaged(), "engage: in one frame, said once");
        Check(s.o.view && Near(s.o.viewYaw, 20 * kDeg) && s.o.writeYaw && s.o.yaw > 20 * kDeg && s.o.yaw < 50 * kDeg,
              "engage: the view keeps the facing it had (no jump); the rig starts toward base + head (50)");
        bool viewFixed = true;
        for (int i = 0; i < 180; ++i) {
            s.Frame();
            viewFixed &= Near(s.o.viewYaw, 20 * kDeg);
        }
        Check(NearAngle(s.rig, 50 * kDeg, 1e-3f), "follow: the rig reaches where the head looks (2 s)");
        Check(viewFixed, "no loop: the view's base never moves from our own writes");
        Second sec = s.ctl.EndSecond();
        Check(s.ctl.state() == State::Engaged && sec.reverted == 0 && std::fabs(sec.Undo()) < 1e-3f,
              "hold check: a rig that keeps our writes is never stopped");

        // The stick turns the world: +1 deg a frame for 10 frames, on top of our write.
        for (int i = 0; i < 10; ++i) s.Frame(1 * kDeg);
        s.Frame();
        Check(Near(s.o.viewYaw, 30 * kDeg, 1e-3f), "stick: the game's own turn moves the view's base (+10)");
        for (int i = 0; i < 200; ++i) s.Frame();
        Check(NearAngle(s.rig, 60 * kDeg, 1e-3f), "stick: and the AC faces base + head again (60)");
        sec = s.ctl.EndSecond();
        Check(Near(sec.gameTurn, 10 * kDeg, 1e-3f) && sec.jumps == 0, "stick: the game's own turn is counted (10 deg)");

        // Absorb off: the stick is overridden.
        s.c.absorb = false;
        for (int i = 0; i < 10; ++i) s.Frame(1 * kDeg);
        for (int i = 0; i < 200; ++i) s.Frame();
        Check(Near(s.o.viewYaw, 30 * kDeg, 1e-3f) && NearAngle(s.rig, 60 * kDeg, 1e-3f), "absorb off: the base stays, the rig comes back");
        s.c.absorb = true;

        // The head moves: the rig follows, the view base does not.
        s.in.head.yaw = -40 * kDeg;
        for (int i = 0; i < 200; ++i) s.Frame();
        Check(NearAngle(s.rig, -10 * kDeg, 1e-3f) && Near(s.o.viewYaw, 30 * kDeg, 1e-3f), "look left: the AC turns to base + head (-10)");

        // A jump (a reset behind the AC, a respawn): followed, counted.
        s.ctl.EndSecond();
        s.rig = Wrap(s.rig + 100 * kDeg);
        s.Frame();
        sec = s.ctl.EndSecond();
        Check(sec.jumps == 1 && Near(s.o.viewYaw, Wrap(130 * kDeg), 1e-3f), "jump: 100 deg in a frame moves the base with it");

        // A new reference (recenter): the view's yaw is corrected so it does not move.
        s.in.refGen = 2;
        s.in.refYaw = 40 * kDeg;
        s.Frame();
        Check(NearAngle(s.o.viewYaw, 170 * kDeg), "recenter: the base takes the reference's turn (130 + 40)");
        ViewBase vb{1, 50 * kDeg, 1, 0};
        Check(Near(ViewYawFor(vb, 1, 0), 50 * kDeg) && NearAngle(ViewYawFor(vb, 2, 30 * kDeg), 80 * kDeg),
              "recenter: a reader on a newer reference corrects the published base");
    }

    // ---- Wrap-around in the controller: the rig turns through 180, never the long way ----
    {
        Sim s;
        s.in.camYaw = s.rig = 170 * kDeg;
        s.in.haveFacing = true;
        s.in.facingYaw = 170 * kDeg;
        s.in.head.yaw = 20 * kDeg;  // base + head = 190 = -170
        bool shortWay = true;
        for (int i = 0; i < 300; ++i) {
            s.Frame();
            shortWay &= std::fabs(s.rig) >= 169.9f * kDeg;
        }
        Check(shortWay && NearAngle(s.rig, -170 * kDeg, 1e-3f), "wrap: 170 + 20 turns through 180 to -170");
    }

    // ---- The backward convention: m_camRot.y = the camera's yaw + 180 ----
    {
        Sim s;
        s.in.camYaw = 10 * kDeg;
        s.rig = Wrap(10 * kDeg + kPi);
        s.in.head.yaw = 30 * kDeg;
        s.Frame();
        Check(s.ctl.state() == State::Engaged && Near(s.ctl.offset(), kPi), "backward: offset 180");
        for (int i = 0; i < 300; ++i) s.Frame();
        Check(NearAngle(s.rig, 40 * kDeg + kPi, 1e-3f) && NearAngle(s.ctl.smoothed(), 40 * kDeg, 1e-3f),
              "backward: the AC faces 40 deg, the field holds 40 + 180");
    }

    // ---- Refused: the field is not the camera's yaw ----
    {
        Sim s;
        s.in.camYaw = 0;
        s.rig = 60 * kDeg;
        s.Frame();
        Check(s.ctl.state() == State::Refused && !s.o.writeYaw && !s.o.view && Near(s.rig, 60 * kDeg),
              "refused: 60 deg off, nothing written, the view untouched");
        s.Frame();
        Check(s.ctl.state() == State::Refused && !s.o.writeYaw, "refused: stays refused");
        s.in.acEyes = false;
        s.Frame();
        s.in.acEyes = true;
        s.rig = 0;
        s.Frame();
        Check(s.ctl.state() == State::Engaged, "refused: tried again after the AC eyes come back");
    }

    // ---- The hold check: a game that puts its own value back stops the writes ----
    {
        Sim s;
        s.in.head.yaw = 40 * kDeg;
        int reverted = 0;
        for (int i = 0; i < 90; ++i) {
            const float gameOwn = s.rig;  // the game rebuilds its own yaw every frame
            s.Frame();
            s.rig = gameOwn;
            reverted += s.o.writeYaw ? 1 : 0;
        }
        const Second sec = s.ctl.EndSecond();
        Check(sec.reverted >= kRevertTicks && sec.held == 0 && sec.Undo() > 0.9f, "hold check: every frame reverted is counted");
        Check(s.ctl.state() == State::NotHolding, "hold check: NOT HOLDING after a second of it");
        s.Frame();
        Check(!s.o.writeYaw && !s.o.view, "hold check: no writes and the view base let go");
        s.ctl.Rearm();
        s.Frame();
        Check(s.ctl.state() == State::Engaged && s.o.writeYaw, "hold check: a file edit lifts the stop");
    }
    {
        // A player who turns the stick against the head's turn: not a revert.
        Sim s;
        s.in.head.yaw = 0;
        s.Frame();
        for (int i = 0; i < 90; ++i) {
            s.in.head.yaw += 1.0f * kDeg;
            s.Frame(-3 * kDeg);
        }
        s.ctl.EndSecond();
        Check(s.ctl.state() == State::Engaged, "hold check: the stick against the head is not a revert");
    }

    // ---- The gate ----
    {
        Sim s;
        s.in.head.yaw = 30 * kDeg;
        s.Frame();
        s.Frame();
        s.in.follow = false;  // aim mode
        const float before = s.rig;
        s.Frame(5 * kDeg);
        s.Frame(5 * kDeg);
        s.Frame();
        Check(s.ctl.state() == State::Suspended && !s.o.writeYaw && s.o.view, "suspended: another mode writes nothing, keeps the view");
        Check(NearAngle(s.rig, before + 10 * kDeg) && NearAngle(s.o.viewYaw, 10 * kDeg),
              "suspended: the game's own turns still move the view's base");
        s.in.follow = true;
        s.Frame();
        Check(s.ctl.state() == State::Engaged && s.o.writeYaw, "suspended: Follow again writes again");
        s.in.acEyes = false;
        s.Frame();
        Check(s.ctl.state() == State::Off && !s.o.view && !s.o.writeYaw, "gate: AC eyes off (the garage): off, the view let go");
        s.in.acEyes = true;
        s.in.want = false;
        s.Frame();
        Check(s.ctl.state() == State::Off && !s.o.writeYaw, "gate: the bridge not allowing writes: off");
        s.in.want = true;
        s.in.haveHead = false;
        s.Frame();
        Check(s.ctl.state() == State::Waiting && !s.o.writeYaw, "gate: no head pose: waiting");
        Sim n;
        n.in.follow = false;
        n.Frame();
        Check(n.ctl.state() == State::Waiting && !n.o.view, "gate: never engages outside Follow");
    }

    // ---- The dead zone in the controller ----
    {
        Sim s;
        s.c.deadZone = 10 * kDeg;
        s.in.head.yaw = 6 * kDeg;
        for (int i = 0; i < 200; ++i) s.Frame();
        Check(Near(s.rig, 0, 1e-4f), "dead zone: a 6 deg glance leaves the AC");
        s.in.head.yaw = 25 * kDeg;
        for (int i = 0; i < 300; ++i) s.Frame();
        Check(NearAngle(s.rig, 15 * kDeg, 1e-3f), "dead zone: 25 deg turns it to the zone's edge (15)");
    }

    // ---- The pitch ----
    {
        Sim s;
        s.c.pitch = true;
        s.in.camPitch = -10 * kDeg;
        s.in.rotPitch = 10 * kDeg;  // negated convention
        s.in.head.pitch = 20 * kDeg;
        s.Frame();
        Check(s.ctl.pitchSign() == -1 && s.o.writePitch, "pitch: the sign measured at engage (-1), then written");
        for (int i = 0; i < 300; ++i) {
            s.in.rotPitch = s.o.pitch;
            s.Frame();
        }
        Check(Near(s.o.pitch, -20 * kDeg, 1e-3f), "pitch: the head's 20 deg up is written as -20 in that convention");
        s.in.head.pitch = 80 * kDeg;
        for (int i = 0; i < 300; ++i) s.Frame();
        Check(Near(s.o.pitch, -60 * kDeg, 1e-3f), "pitch: clamped to the limit (60)");
        Sim u;
        u.c.pitch = true;
        u.in.camPitch = 1 * kDeg;  // too level to tell
        u.Frame();
        Check(u.o.writeYaw && !u.o.writePitch && u.ctl.pitchSign() == 0, "pitch: not written while its sign is unknown");
        Sim f;
        f.c.pitch = true;
        f.c.pitchSign = 1;
        f.in.camPitch = 0;
        f.in.head.pitch = 10 * kDeg;
        for (int i = 0; i < 300; ++i) f.Frame();
        Check(f.o.writePitch && Near(f.o.pitch, 10 * kDeg, 1e-3f), "pitch: pitchsign 1 forces it");
        Sim o;
        o.in.head.pitch = 30 * kDeg;
        o.Frame();
        Check(!o.o.writePitch, "pitch: off by default");
    }

    // ---- A write the bridge refused ----
    {
        Sim s;
        s.in.head.yaw = 30 * kDeg;
        s.Frame();
        s.ctl.WriteFailed(0);
        s.rig = 0;
        s.Frame();
        const Second sec = s.ctl.EndSecond();
        Check(sec.reverted == 0 && sec.jumps == 0, "refused write: not counted as the game reverting");
    }

    std::printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
