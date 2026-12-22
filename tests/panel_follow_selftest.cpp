// The lazy follow for floating panels (src/xr/PanelFollow.h). Run:
//   build\bin\panel_follow_selftest.exe
// Simulated at the headset's 90 Hz.
#include <cmath>
#include <cstdio>
#include <initializer_list>

#include "xr/PanelFollow.h"
#include "xr/ScreenMath.h"
#include "xr/StereoMath.h"

using namespace rv::panel;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float eps) { return std::fabs(a - b) <= eps; }

constexpr float kDt = 1.0f / 90.0f;

Head At(float yawDeg, float x = 0.0f, float y = 1.6f, float z = 0.0f) {
    Head h;
    h.x = x;
    h.y = y;
    h.z = z;
    h.yaw = WrapAngle(yawDeg * kDeg);
    h.yawOk = true;
    return h;
}

float PanelYawDeg(const PanelFollow& f) { return f.yaw / kDeg; }

// Runs `seconds` with the head held still; counts events and watches the motion.
struct Run {
    int starts = 0, ends = 0, placed = 0;
    bool moved = false;
    bool overshot = false;     // the panel passed the head's facing
    bool tooFast = false;      // faster than the top speed
    float startTime = -1.0f;   // s into the run the glide started
    float endTime = -1.0f;     // and ended
};
Run Hold(PanelFollow& f, const Head& h, float seconds) {
    Run r;
    const float startYaw = f.yaw, startY = f.oy;
    float lastErr = WrapAngle(f.yaw - h.yaw);
    float t = 0.0f;
    for (int i = 0; i < static_cast<int>(seconds / kDt + 0.5f); ++i) {
        const float before = f.yaw;
        const Event e = f.Update(h, kDt);
        t += kDt;
        if (e == Event::GlideStart) {
            ++r.starts;
            if (r.startTime < 0.0f) r.startTime = t;
        }
        if (e == Event::GlideEnd) {
            ++r.ends;
            if (r.endTime < 0.0f) r.endTime = t;
        }
        if (e == Event::Placed) ++r.placed;
        const float err = WrapAngle(f.yaw - h.yaw);
        if (err * lastErr < 0.0f && std::fabs(err) > 1e-6f) r.overshot = true;
        if (std::fabs(err) > 1e-6f) lastErr = err;
        if (std::fabs(WrapAngle(f.yaw - before)) / kDt > (f.s.maxSpeedDegS + 0.5f) * kDeg) r.tooFast = true;
    }
    r.moved = std::fabs(WrapAngle(f.yaw - startYaw)) > 1e-6f || std::fabs(f.oy - startY) > 1e-6f;
    return r;
}
}  // namespace

int main() {
    // The head's heading from a pose.
    {
        const float a = 40.0f * kDeg;
        const Head h = HeadFromPose(1, 2, 3, 0.0f, std::sin(a / 2), 0.0f, std::cos(a / 2));
        Check(h.yawOk && Near(h.yaw, a, 1e-4f), "a yaw of 40 deg reads back as 40 deg");
        // Pitched down 30 deg as well: the yaw is still 40.
        const float p = -30.0f * kDeg;
        // q = yaw * pitch (about +Y, then +X).
        const float cy = std::cos(a / 2), sy = std::sin(a / 2), cp = std::cos(p / 2), sp = std::sin(p / 2);
        const Head hp = HeadFromPose(0, 0, 0, cy * sp, sy * cp, -sy * sp, cy * cp);
        Check(hp.yawOk && Near(hp.yaw, a, 1e-3f), "looking down 30 deg doesn't change the yaw");
        const float up = 89.9f * kDeg;
        const Head hu = HeadFromPose(0, 0, 0, std::sin(up / 2), 0.0f, 0.0f, std::cos(up / 2));
        Check(!hu.yawOk, "looking straight up: no heading");
    }
    Check(Near(WrapAngle(190.0f * kDeg), -170.0f * kDeg, 1e-4f) && Near(WrapAngle(-190.0f * kDeg), 170.0f * kDeg, 1e-4f),
          "angles wrap to (-180, 180]");

    // First shown: a snap straight in front, at the distance, level, facing back.
    {
        PanelFollow f;
        f.distanceM = 2.5f;
        Check(f.Update(Head{}, kDt) == Event::None && !f.placed, "no heading yet: not placed");
        const Event e = f.Update(At(90.0f, 1.0f, 1.7f, -2.0f), kDt);
        Check(e == Event::Placed && f.placed && Near(PanelYawDeg(f), 90.0f, 1e-3f), "placed at once, where the head faces");
        const PanelPose p = f.Pose();
        // Yaw 90: forward is (-1, 0, 0).
        Check(Near(p.px, 1.0f - 2.5f, 1e-4f) && Near(p.py, 1.7f, 1e-4f) && Near(p.pz, -2.0f, 1e-4f),
              "its middle 2.5 m ahead, at the eyes' height");
        Check(Near(p.qx, 0.0f, 1e-6f) && Near(p.qz, 0.0f, 1e-6f) && Near(2.0f * std::atan2(p.qy, p.qw), 90.0f * kDeg, 1e-4f),
              "level, facing back at the head");
    }

    // The snap is where M1's one-shot placement (screen::PlaceInFront) and the test wall's anchor
    // (stereo::LevelAnchor) put things before the follow: nothing jumps for the owner.
    {
        const float a = -110.0f * kDeg, p = 20.0f * kDeg;
        const float cy = std::cos(a / 2), sy = std::sin(a / 2), cp = std::cos(p / 2), sp = std::sin(p / 2);
        const float q[4] = {cy * sp, sy * cp, -sy * sp, cy * cp};
        PanelFollow f;
        f.distanceM = 2.5f;
        f.Update(HeadFromPose(0.4f, 1.55f, -0.3f, q[0], q[1], q[2], q[3]), kDt);
        const rv::screen::Placement old = rv::screen::PlaceInFront(0.4f, 1.55f, -0.3f, q[0], q[1], q[2], q[3], 2.5f);
        const PanelPose now = f.Pose();
        Check(old.ok && Near(now.px, old.px, 1e-4f) && Near(now.py, old.py, 1e-4f) && Near(now.pz, old.pz, 1e-4f) &&
                  Near(now.qy, old.qy, 1e-4f) && Near(now.qw, old.qw, 1e-4f),
              "placed where screen::PlaceInFront put M1's screen");
        rv::stereo::Pose eye{{q[0], q[1], q[2], q[3]}, {0.4f, 1.55f, -0.3f}}, anchor;
        const PanelPose an = f.Anchor();
        Check(rv::stereo::LevelAnchor(eye, eye, &anchor) && Near(an.px, anchor.p.x, 1e-5f) &&
                  Near(an.qy, anchor.q.y, 1e-4f) && Near(an.qw, anchor.q.w, 1e-4f),
              "its anchor is the test wall's old LevelAnchor");
    }

    // Inside the comfort zone nothing moves.
    {
        PanelFollow f;
        f.Update(At(0.0f), kDt);
        bool moved = false;
        for (float a : {10.0f, -20.0f, 29.0f, -29.0f}) moved |= Hold(f, At(a), 3.0f).moved;
        Check(!moved, "looking 29 deg off for 3 s each way: the panel stays");
    }

    // Outside for less than the hold: nothing.
    {
        PanelFollow f;
        f.Update(At(0.0f), kDt);
        const Run r1 = Hold(f, At(60.0f), 0.4f);
        const Run r2 = Hold(f, At(0.0f), 1.0f);
        const Run r3 = Hold(f, At(-60.0f), 0.4f);
        Check(!r1.moved && !r2.moved && !r3.moved && r1.starts + r3.starts == 0,
              "60 deg off for 0.4 s, back, then the other way 0.4 s: the panel stays");
    }

    // Then a glide: ends within the stop angle, no overshoot, never above the top speed, in a second.
    {
        PanelFollow f;
        f.Update(At(0.0f), kDt);
        const Run wait = Hold(f, At(60.0f), 0.45f);
        Check(wait.starts == 0 && !wait.moved, "60 deg off for 0.45 s: still waiting");
        const Run g = Hold(f, At(60.0f), 1.1f);
        std::printf("      60 deg: the glide started at %.2f s and took %.2f s, ending %.2f deg off\n",
                    static_cast<double>(0.45f + g.startTime), static_cast<double>(f.glideS),
                    static_cast<double>(f.glideEndDeg));
        Check(g.starts == 1 && g.startTime <= 0.07f, "at 0.5 s the glide starts");
        Check(g.ends == 1 && g.endTime - g.startTime <= 1.0f && f.OffDeg(At(60.0f)) <= f.s.stopDeg,
              "within a second it ends within 3 deg");
        Check(!g.overshot, "no overshoot");
        Check(!g.tooFast, "never above 120 deg/s");
        const Run after = Hold(f, At(60.0f), 2.0f);
        Check(!after.moved && after.starts == 0, "then it rests");
        // Eases in: the first frames of a glide are slow.
        PanelFollow f2;
        f2.Update(At(0.0f), kDt);
        float firstSpeed = -1.0f;
        for (int i = 0; i < 90 && firstSpeed < 0.0f; ++i) {
            const float y0 = f2.yaw;
            if (f2.Update(At(90.0f), kDt) == Event::GlideStart) firstSpeed = std::fabs(WrapAngle(f2.yaw - y0)) / kDt / kDeg;
        }
        for (int i = 0; i < 8; ++i) f2.Update(At(90.0f), kDt);
        const float later = std::fabs(f2.yawSpeed) / kDeg;
        std::printf("      90 deg: %.1f deg/s in the glide's first frame, %.0f deg/s 0.1 s later\n",
                    static_cast<double>(firstSpeed), static_cast<double>(later));
        Check(firstSpeed >= 0.0f && firstSpeed < 20.0f && later > firstSpeed && later < 120.0f,
              "it starts gently (under 20 deg/s in the first frame) and speeds up");
    }

    // Turning 170 deg either way brings it round the shorter way; 180 too, and it ends in front.
    for (float turn : {170.0f, -170.0f}) {
        PanelFollow f;
        f.Update(At(0.0f), kDt);
        Hold(f, At(turn), 0.5f);
        float firstStep = 0.0f;
        for (int i = 0; i < 10; ++i) {
            const float before = f.yaw;
            f.Update(At(turn), kDt);
            firstStep += WrapAngle(f.yaw - before);
        }
        const Run g = Hold(f, At(turn), 3.0f);
        char what[96];
        std::snprintf(what, sizeof what, "%+.0f deg: it turns the shorter way and ends in front, no overshoot", turn);
        Check(firstStep * turn > 0.0f && g.ends == 1 && f.OffDeg(At(turn)) <= 3.0f && !g.overshot, what);
    }
    {
        PanelFollow f;
        f.Update(At(0.0f), kDt);
        Hold(f, At(180.0f), 3.5f);
        Check(f.OffDeg(At(180.0f)) <= 3.0f && f.glidesDone == 1, "180 deg: it comes round in front");
    }

    // The head keeps turning during a glide: it follows, then settles.
    {
        PanelFollow f;
        f.Update(At(0.0f), kDt);
        Hold(f, At(45.0f), 0.6f);
        for (int i = 0; i < 45; ++i) f.Update(At(45.0f + i * 1.0f), kDt);  // 90 deg/s for 0.5 s
        const Run g = Hold(f, At(90.0f), 2.0f);
        Check(f.OffDeg(At(90.0f)) <= 3.0f && !g.tooFast, "the head turning on during the glide: it ends in front");
    }

    // Keeps its distance: walked 1 m (past 0.75 m), it follows to the head's new place.
    {
        PanelFollow f;
        f.distanceM = 2.0f;
        f.Update(At(0.0f), kDt);
        const Run r = Hold(f, At(0.0f, 1.0f), 3.0f);
        const PanelPose p = f.Pose();
        Check(r.starts == 1 && r.ends == 1 && Near(p.px, 1.0f, 0.05f) && Near(p.pz, -2.0f, 0.05f),
              "walked 1 m sideways: after 0.5 s it comes along, 2 m ahead again");
        PanelFollow g;
        g.Update(At(0.0f), kDt);
        Check(!Hold(g, At(0.0f, 0.5f), 3.0f).moved, "leaning 0.5 m: it stays");
    }

    // Recentre snaps.
    {
        PanelFollow f;
        f.Update(At(0.0f), kDt);
        f.Recentre();
        const Event e = f.Update(At(135.0f, 0.3f, 1.2f, 0.4f), kDt);
        Check(e == Event::Placed && Near(PanelYawDeg(f), 135.0f, 1e-3f) && Near(f.oy, 1.2f, 1e-5f) && f.placements == 2,
              "recentre: in front again at once, no glide");
        f.Reset();
        Check(!f.placed && f.Update(At(-20.0f), kDt) == Event::Placed, "a new session: placed again");
    }

    // Pinned never moves (but recentre still places it).
    {
        PanelFollow f;
        f.pinned = true;
        f.Update(At(0.0f), kDt);
        bool moved = false;
        int events = 0;
        for (float a : {60.0f, 180.0f, -90.0f}) {
            const Run r = Hold(f, At(a, 2.0f, 0.5f, 3.0f), 3.0f);
            moved |= r.moved;
            events += r.starts + r.ends;
        }
        Check(!moved && events == 0, "pinned: turned and walked away, it never moves");
        f.Recentre();
        Check(f.Update(At(90.0f), kDt) == Event::Placed && Near(PanelYawDeg(f), 90.0f, 1e-3f), "pinned: recentre places it");
    }

    // Height: within 15 cm nothing; further, slowly to the head's height.
    {
        PanelFollow f;
        f.Update(At(0.0f, 0.0f, 1.6f), kDt);
        Check(!Hold(f, At(0.0f, 0.0f, 1.48f), 3.0f).moved, "the head 12 cm lower: the height stays");
        Check(!Hold(f, At(0.0f, 0.0f, 1.3f), 0.4f).moved, "30 cm lower for 0.4 s: stays");
        Hold(f, At(0.0f, 0.0f, 1.3f), 0.2f);
        const float a = f.oy;
        Hold(f, At(0.0f, 0.0f, 1.3f), 0.2f);
        const float b = f.oy;
        Check(a < 1.6f && (a - b) / 0.2f <= 0.26f && b > 1.3f, "then it eases down, no faster than 25 cm/s");
        Hold(f, At(0.0f, 0.0f, 1.3f), 5.0f);
        Check(Near(f.oy, 1.3f, 0.011f) && !f.heightEasing, "and settles at the head's height");
        Check(Near(PanelYawDeg(f), 0.0f, 1e-4f), "the height alone doesn't turn it");
        f.dropM = 0.2f;
        Check(Near(f.Pose().py, f.oy - 0.2f, 1e-6f), "a drop holds its middle below the eyes");
    }

    // No heading for a while (looking up): nothing jumps.
    {
        PanelFollow f;
        f.Update(At(0.0f), kDt);
        Head up = At(0.0f);
        up.yawOk = false;
        up.yaw = 2.0f;
        Check(!Hold(f, up, 2.0f).moved, "looking straight up: it stays");
        Check(f.Update(At(0.0f), std::nanf("")) == Event::None, "a NaN dt: nothing");
    }

    // FloatingPanel carries the size and the pose.
    {
        FloatingPanel p;
        p.widthM = 3.0f;
        p.heightM = 1.7f;
        p.follow.distanceM = 2.5f;
        p.Update(At(0.0f), kDt);
        Check(p.Placed() && Near(p.Pose().pz, -2.5f, 1e-5f), "a floating panel: placed in front");
    }

    // The log gate: a burst, then one line every 5 s; the held lines are counted.
    {
        LogGate g;
        int allowed = 0;
        for (int i = 0; i < 20; ++i) allowed += g.Allow(0.1 * i) ? 1 : 0;
        Check(allowed == 6 && g.held == 14, "20 lines in 2 s: 6 logged, 14 held");
        Check(!g.Allow(3.0) && g.Allow(7.5), "then one more after 5 s");
        Check(g.TakeHeld() == 15 && g.held == 0, "the held count goes with it");
    }

    std::printf("panel_follow_selftest: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
