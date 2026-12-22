#pragma once

// A lazy follow for anything that floats in front of the player: M1's flat screen, the stereo test
// wall, and later the theater screen, menus and cutscene screens (DESIGN.md 2). Pure (no Windows, D3D
// or OpenXR code): tests/panel_follow_selftest.cpp. docs/FLOATING-PANELS.md has the rule and why.
//
// The owner, 2026-12-21, after finding the stereo test wall behind them: "if we're not facing the
// direction of it, that it auto-rotates smoothly to us, so that if it's supposed to be in front of me,
// it just goes in front of me ... Any sort of menu that's floating out in front of us."
//
// Tuned from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author) at commit 088f0ed6b:
// docs/FLOATING-UI.md and src/xr/FloatingUi.h (Screen::Update: yaw only, upright whatever the head's
// pitch or roll; fixed in the room while the head looks around; glides back when turned well away for a
// while, or walked away 0.75 m; the place it turns about follows the head during the glide) and
// docs/VR-UI-SINGLE-QUAD.md ("Follow (keep it)": the HUD came round past 30-45 deg; 500+ glides in the
// 2026-12-15 logs without a comfort complaint). Rewritten here: a critically damped glide with a speed
// cap instead of Genkō's plain exponential, so it starts gently, never overshoots and eases out.
//
// The rule (Settings below):
// - Placed straight in front of the head (yaw only, level) the first time it is shown and on recentre:
//   a snap, no glide.
// - While the head's facing is within 30 deg of the panel, nothing moves (looking around a screen is
//   turning the head, as at a real one).
// - Past 30 deg (or walked 0.75 m from where it was placed) for 0.5 s: it glides round to straight
//   ahead, the shorter way, at most 120 deg/s, critically damped (no overshoot), and stops within 3 deg.
//   The point it turns about follows the head during the glide, so it keeps its distance.
// - Height: more than 15 cm off the head's height for 0.5 s, it eases there slowly (1 s, 25 cm/s).
// - Pinned: placed once (and again on recentre), never follows (rubiconvr_screen_fixed.txt).

#include <cmath>

namespace rv::panel {

inline constexpr float kPi = 3.14159265358979f;
inline constexpr float kDeg = kPi / 180.0f;

// Next to the game's exe: floating panels stay where they were placed (and placed again on recentre).
inline constexpr const wchar_t* kScreenFixedFile = L"rubiconvr_screen_fixed.txt";

// To (-pi, pi].
inline float WrapAngle(float a) {
    if (!(a == a)) return 0.0f;
    a = std::fmod(a + kPi, 2.0f * kPi);
    if (a <= 0.0f) a += 2.0f * kPi;
    return a - kPi;
}

// The head as the follow sees it: its place in the room (OpenXR LOCAL, metres) and its heading. A yaw
// `a` turns -Z (OpenXR's forward) into (-sin a, 0, -cos a).
struct Head {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float yaw = 0.0f;
    bool yawOk = false;  // false: looking almost straight up or down (no reliable heading)
};

// From a pose: position and orientation (OpenXR's x, y, z, w).
inline Head HeadFromPose(float px, float py, float pz, float qx, float qy, float qz, float qw) {
    Head h;
    h.x = px;
    h.y = py;
    h.z = pz;
    // -Z rotated by q: v + 2w (u x v) + 2 u x (u x v), v = (0, 0, -1), u = (qx, qy, qz).
    const float cx = -qy, cy = qx;  // u x v (cz = 0)
    const float dx = qy * 0.0f - qz * cy, dz = qx * cy - qy * cx;  // u x (u x v), x and z
    const float fx = 2.0f * (qw * cx + dx);
    const float fz = -1.0f + 2.0f * dz;
    const float len = std::sqrt(fx * fx + fz * fz);
    if (len > 0.05f && len == len) {
        h.yaw = std::atan2(-fx / len, -fz / len);
        h.yawOk = true;
    }
    return h;
}

struct Settings {
    float comfortDeg = 30.0f;      // the head may look this far off the panel's middle; nothing moves
    float holdS = 0.5f;            // and further for this long before it glides
    float maxSpeedDegS = 120.0f;   // the glide's top speed
    float stiffness = 8.0f;        // rad/s: the critically damped glide's natural frequency
    float stopDeg = 3.0f;          // the glide ends within this of straight ahead,
    float stopSpeedDegS = 6.0f;    // moving slower than this (so it eases out, never stops dead)
    float walkAwayM = 0.75f;       // walked this far from where it was placed: it follows too (Genkō)
    float moveSmoothS = 0.25f;     // the turning point's catch-up with the head during a glide
    float moveMaxSpeedMS = 1.5f;
    float heightDeadbandM = 0.15f; // the head's height may differ by this; nothing moves
    float heightSmoothS = 1.0f;    // then it eases there, slowly
    float heightMaxSpeedMS = 0.25f;
    float heightStopM = 0.01f;
};

enum class Event { None, Placed, GlideStart, GlideEnd };

// A pose in the head's space (LOCAL): position and orientation (x, y, z, w), a yaw about +Y only.
struct PanelPose {
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    float qx = 0.0f, qy = 0.0f, qz = 0.0f, qw = 1.0f;
};

struct PanelFollow {
    Settings s;
    float distanceM = 2.5f;  // the panel's middle, ahead of the turning point
    float dropM = 0.0f;      // the panel's middle this far below the eyes
    bool pinned = false;     // placed (and on recentre placed again), never follows

    // State.
    bool placed = false;
    bool snapWanted = true;
    float yaw = 0.0f;        // the way the panel lies from the turning point
    float yawSpeed = 0.0f;   // rad/s, during a glide
    float ox = 0.0f, oy = 0.0f, oz = 0.0f;  // the turning point: the head's place when placed (eased)
    bool gliding = false;
    float away = 0.0f;       // s the head has been outside the comfort zone (or walked away)
    bool heightEasing = false;
    float heightAway = 0.0f;
    // For the log.
    int placements = 0;
    int glidesDone = 0;
    float glideS = 0.0f;         // the current or last glide's duration
    float glideFromDeg = 0.0f;   // how far off it was when the glide started
    float glideEndDeg = 0.0f;    // and when it ended

    // A new session: placed again at the next head with a heading.
    void Reset() {
        placed = false;
        snapWanted = true;
        gliding = false;
        heightEasing = false;
        away = heightAway = 0.0f;
        yawSpeed = 0.0f;
    }
    // The player recentred: placed straight in front again (a snap), pinned or not.
    void Recentre() { snapWanted = true; }

    void Snap(const Head& h) {
        placed = true;
        snapWanted = false;
        gliding = false;
        heightEasing = false;
        away = heightAway = 0.0f;
        yawSpeed = 0.0f;
        yaw = WrapAngle(h.yaw);
        ox = h.x;
        oy = h.y;
        oz = h.z;
        ++placements;
    }

    // Degrees between the head's facing and the panel's middle (0 when the head has no heading).
    float OffDeg(const Head& h) const { return h.yawOk ? std::fabs(WrapAngle(h.yaw - yaw)) / kDeg : 0.0f; }

    // Once a frame; dt in s. Returns what happened, for the log.
    Event Update(const Head& h, float dt) {
        if (!(dt == dt) || dt < 0.0f) dt = 0.0f;
        if (dt > 0.25f) dt = 0.25f;  // a hitch: no leap
        if (!placed || snapWanted) {
            if (!h.yawOk) return Event::None;
            Snap(h);
            return Event::Placed;
        }
        if (pinned) return Event::None;
        Event event = Event::None;
        const float dx = h.x - ox, dz = h.z - oz;
        const float walked = std::sqrt(dx * dx + dz * dz);
        if (!gliding) {
            const bool turned = h.yawOk && std::fabs(WrapAngle(h.yaw - yaw)) > s.comfortDeg * kDeg;
            const bool off = turned || walked > s.walkAwayM;
            away = off ? away + dt : 0.0f;
            if (off && away >= s.holdS) {
                gliding = true;
                yawSpeed = 0.0f;
                glideS = 0.0f;
                glideFromDeg = OffDeg(h);
                event = Event::GlideStart;
            }
        }
        if (gliding) {
            glideS += dt;
            if (h.yawOk) GlideYaw(h.yaw, dt);
            // The turning point follows the head, so the panel keeps its distance.
            float k = s.moveSmoothS > 0.0f ? 1.0f - std::exp(-dt / s.moveSmoothS) : 1.0f;
            float mx = dx * k, mz = dz * k;
            const float m = std::sqrt(mx * mx + mz * mz), most = s.moveMaxSpeedMS * dt;
            if (m > most && m > 0.0f) mx *= most / m, mz *= most / m;
            ox += mx;
            oz += mz;
            const float ex = h.x - ox, ez = h.z - oz;
            const bool yawDone =
                h.yawOk && OffDeg(h) <= s.stopDeg && std::fabs(yawSpeed) <= s.stopSpeedDegS * kDeg;
            if (yawDone && std::sqrt(ex * ex + ez * ez) < 0.05f) {
                gliding = false;
                away = 0.0f;
                yawSpeed = 0.0f;
                glideEndDeg = OffDeg(h);
                ++glidesDone;
                event = Event::GlideEnd;
            }
        }
        // Height, on its own and slowly.
        const float dy = h.y - oy;
        if (!heightEasing) {
            heightAway = std::fabs(dy) > s.heightDeadbandM ? heightAway + dt : 0.0f;
            if (heightAway >= s.holdS) heightEasing = true;
        }
        if (heightEasing) {
            const float k = s.heightSmoothS > 0.0f ? 1.0f - std::exp(-dt / s.heightSmoothS) : 1.0f;
            float step = dy * k;
            const float most = s.heightMaxSpeedMS * dt;
            if (step > most) step = most;
            if (step < -most) step = -most;
            oy += step;
            if (std::fabs(h.y - oy) < s.heightStopM) {
                heightEasing = false;
                heightAway = 0.0f;
            }
        }
        return event;
    }

    // The panel's middle, facing back at the turning point (a quad is seen from its +Z side).
    PanelPose Pose() const {
        PanelPose p = Anchor();
        p.px = ox - std::sin(yaw) * distanceM;
        p.py = oy - dropM;
        p.pz = oz - std::cos(yaw) * distanceM;
        return p;
    }
    // The turning point, level, facing the panel: for things laid out relative to it (the test wall is
    // drawn at -distanceM along its -Z).
    PanelPose Anchor() const {
        PanelPose p;
        p.px = ox;
        p.py = oy;
        p.pz = oz;
        p.qy = std::sin(0.5f * yaw);
        p.qw = std::cos(0.5f * yaw);
        return p;
    }

private:
    // One step of a critically damped spring of the error e = yaw - target toward 0, with the speed
    // capped the SmoothDamp way (the error it sees is held to 2 x top speed / stiffness, so from rest it
    // eases up to the top speed and never past it, and eases out under it without overshoot).
    void GlideYaw(float target, float dt) {
        const float w = s.stiffness > 0.1f ? s.stiffness : 0.1f;
        const float cap = s.maxSpeedDegS * kDeg;
        const float e = WrapAngle(yaw - target);  // the shorter way round
        const float most = 2.0f * cap / w;
        const float ec = e > most ? most : (e < -most ? -most : e);
        const float ex = std::exp(-w * dt);
        const float t = (yawSpeed + w * ec) * dt;
        float v = (yawSpeed - w * t) * ex;
        float en = e + ((ec + t) * ex - ec);
        if (v > cap) v = cap;
        if (v < -cap) v = -cap;
        if (en * e < 0.0f) {  // never past straight ahead (only if the head turned back into it)
            en = 0.0f;
            v = 0.0f;
        }
        yawSpeed = v;
        yaw = WrapAngle(target + en);
    }
};

// A panel floating in front of the player: the follow plus its size. M1's screen, the stereo test
// wall; next the theater screen, menus and cutscene screens.
struct FloatingPanel {
    PanelFollow follow;
    float widthM = 0.0f, heightM = 0.0f;

    Event Update(const Head& h, float dt) { return follow.Update(h, dt); }
    PanelPose Pose() const { return follow.Pose(); }
    bool Placed() const { return follow.placed; }
};

// Log lines at most `burst` at once and one more every `everyS` after; the rest are counted and the
// count goes with the next line let through.
struct LogGate {
    float everyS = 5.0f;
    float burst = 6.0f;
    float tokens = 6.0f;
    double lastS = -1.0;
    int held = 0;

    bool Allow(double nowS) {
        if (lastS >= 0.0 && nowS > lastS) tokens += static_cast<float>((nowS - lastS) / everyS);
        if (tokens > burst) tokens = burst;
        lastS = nowS;
        if (tokens >= 1.0f) {
            tokens -= 1.0f;
            return true;
        }
        ++held;
        return false;
    }
    // The lines held back since the last one let through (and forgets them).
    int TakeHeld() {
        const int n = held;
        held = 0;
        return n;
    }
};

}  // namespace rv::panel
