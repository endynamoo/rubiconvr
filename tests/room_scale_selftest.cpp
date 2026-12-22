// M3 room scale (src/roomscale/RoomScale.h, RoomScaleInput.h): the settings, the bubble, the follow
// against a simulated AC, the stick merge, the recentre and bad input. Run:
//   build\bin\room_scale_selftest.exe
#include <cmath>
#include <cstdio>
#include <string>

#include "roomscale/RoomScale.h"
#include "roomscale/RoomScaleInput.h"

using namespace rv::roomscale;
using rv::stereo::Quat;

namespace {
int g_failures = 0;
int g_checks = 0;
void Check(bool ok, const char* what) {
    ++g_checks;
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float eps) { return std::fabs(a - b) <= eps; }

// A yaw about +Y in the game's handedness (positive turns right: +Z toward +X).
Quat Yaw(float a) { return {0.0f, std::sin(a * 0.5f), 0.0f, std::cos(a * 0.5f)}; }
// A pitch about +X (positive looks down: +Z toward -Y).
Quat Pitch(float a) { return {std::sin(a * 0.5f), 0.0f, 0.0f, std::cos(a * 0.5f)}; }
Quat Mul(Quat a, Quat b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

// The head whose neck pivot is at `neck`, turned by `q`.
V3 HeadAt(V3 neck, Quat q) {
    const rv::stereo::Vec3 l = rv::stereo::Rotate(q, {0.0f, kNeckUp, kNeckForward});
    return neck + V3{l.x, l.y, l.z};
}

// A simulated AC: the stick (in its frame, yaw `yaw`) asks for a speed up to `most` m/s, reached with a
// first-order lag of `tau` s (its momentum). Its eyes are the frame.
struct Ac {
    V3 pos;
    V3 vel;
    float yaw = 0.0f;
    float most = 6.0f;
    float tau = 0.15f;
    bool stuck = false;  // a wall: it does not move
    void Step(const float stick[2], float dt) {
        const V3 want = (Right(yaw) * stick[0] + Forward(yaw) * stick[1]) * most;
        const float k = 1.0f - std::exp(-dt / tau);
        vel = vel + (want - vel) * k;
        if (stuck) vel = {};
        pos = pos + vel * dt;
    }
};

struct Sim {
    RoomScale room;
    Settings s;
    Ac ac;
    Output o;
    float t = 0.0f;
    float share = 1.0f;
    float lastPush = 0.0f;
    float mostPushStep = 0.0f;  // the largest change of the push in one step
    void Step(V3 neck, Quat q, float dt = 1.0f / 90.0f) {
        Input in;
        in.headValid = true;
        in.headQ = q;
        in.headPos = HeadAt(neck, q);
        in.acValid = true;
        in.acPos = ac.pos;
        in.frameYaw = ac.yaw;
        in.followShare = share;
        in.dt = dt;
        o = room.Step(in, s);
        const float push = std::sqrt(o.stick[0] * o.stick[0] + o.stick[1] * o.stick[1]);
        const float change = std::fabs(push - lastPush);
        if (change > mostPushStep) mostPushStep = change;
        lastPush = push;
        float st[2] = {o.stick[0] * share, o.stick[1] * share};
        ac.Step(st, dt);
        t += dt;
    }
    // Walk the neck from `from` to `to` at 1 m/s (a real step: a jump would be a recentre).
    void Walk(V3 from, V3 to, Quat q = {}) {
        const int n = static_cast<int>(Len(to - from) * 90.0f) + 1;
        for (int i = 1; i <= n; ++i) Step(from + (to - from) * (static_cast<float>(i) / n), q);
    }
    // Where the view is in the world: the AC's eyes plus the view offset in its frame.
    V3 ViewWorld() const { return ac.pos + FromFrame(o.view, ac.yaw); }
};

void TestParse() {
    ParseResult p = Parse("");
    Check(p.settings.on && p.errors.empty() && p.settings.scale == 1.0f && p.settings.follow && !p.settings.seated,
          "parse: an empty file is on, with the defaults (scale 1, follow on, standing)");
    p = Parse("scale 2\r\nbubble 0.4 # wider\nfollow off\nstick 0.7\nbrake 0.5\nheight -0.1\nhold 0.5\nstop 0.1\n");
    Check(p.errors.empty() && p.settings.scale == 2.0f && Near(p.settings.bubble, 0.4f, 1e-6f) && !p.settings.follow &&
              Near(p.settings.stick, 0.7f, 1e-6f) && Near(p.settings.brake, 0.5f, 1e-6f) &&
              Near(p.settings.height, -0.1f, 1e-6f) && Near(p.settings.hold, 0.5f, 1e-6f) &&
              Near(p.settings.stop, 0.1f, 1e-6f),
          "parse: every word, CRLF and comments");
    p = Parse("seated\n");
    Check(p.settings.seated && !p.settings.follow, "parse: seated turns the follow off");
    p = Parse("seated\nfollow on\n");
    Check(p.settings.seated && p.settings.follow, "parse: seated, then follow on, follows");
    p = Parse("follow on\nseated\n");
    Check(p.settings.seated && p.settings.follow, "parse: follow on said first is kept by seated");
    p = Parse("reach 0.5\n");
    Check(p.errors.empty() && p.settings.reach[kForward] == 0.5f && p.settings.reach[kDown] == 0.5f,
          "parse: reach with one number sets all five");
    p = Parse("reach 1 0.5 0.8 0.3 0.9\n");
    Check(p.errors.empty() && p.settings.reach[kForward] == 1.0f && p.settings.reach[kBack] == 0.5f &&
              p.settings.reach[kSide] == 0.8f && p.settings.reach[kUp] == 0.3f && p.settings.reach[kDown] == 0.9f,
          "parse: reach with five numbers");
    p = Parse("scale nan\nscale inf\nbubble -1\nstick 2\nreach 1 2\nfollow maybe\nwings 2\nseated 1\n");
    Check(p.errors.size() == 8 && p.settings.scale == 1.0f && p.settings.bubble == 0.30f && p.settings.stick == 0.5f,
          "parse: NaN, inf, out of range, wrong counts and unknown words are errors and keep the defaults");
    // The head file's words (camwrite/CamConfig.h passes `roomscale_<word>` here without its prefix).
    p = Parse("scale auto\nradius 0.9\n");
    Check(p.errors.empty() && p.settings.scaleAuto && p.settings.reach[kForward] == 0.9f &&
              Near(p.settings.reach[kBack], 0.6f, 1e-6f) && Near(p.settings.reach[kUp], 0.6f, 1e-6f) &&
              p.settings.reach[kSide] == 0.9f && p.settings.reach[kDown] == 0.9f,
          "parse: scale auto; radius 0.9 sets the reach in the default's shape (back and up two thirds)");
    p = Parse("scale 2\nradius 0.9\nreach 1 0.5 0.8 0.3 0.9\n");
    Check(p.errors.empty() && !p.settings.scaleAuto && p.settings.reach[kBack] == 0.5f,
          "parse: a number turns auto off; reach after radius wins (the last word)");
    Check(Parse("").settings.scaleAuto && Parse("").settings.reach[kForward] == kDefaultRadius,
          "parse: the defaults are scale auto and the 0.6 m radius");
    p = Parse("radius 0.01\nradius 6\nscale autos\n");
    Check(p.errors.size() == 3 && p.settings.reach[kForward] == 0.6f && p.settings.scaleAuto,
          "parse: radius out of 0.05..5 and a misspelt auto refused");
    {
        Settings w;
        bool followSaid = false;
        std::string note, error;
        const bool known = ParseWord({"wings", "2"}, "roomscale_", w, followSaid, &note, &error);
        Check(!known && note.empty() && error.empty(), "ParseWord: an unknown word is not taken (the caller says so)");
        ParseWord({"bubble", "9"}, "roomscale_", w, followSaid, &note, &error);
        Check(error == "roomscale_bubble needs metres, 0.05..2" && w.bubble == 0.30f,
              "ParseWord: the prefix in the error, the setting kept");
        ParseWord({"follow", "off"}, "roomscale_", w, followSaid, &note, &error);
        ParseWord({"standing"}, "", w, followSaid, &note, &error);
        Check(!w.follow && followSaid, "ParseWord: an explicit follow off survives standing");
    }
    Check(ResolveScale(Settings{}, 1.5f) == 1.5f && ResolveScale(Parse("scale 3\n").settings, 1.5f) == 3.0f,
          "the scale in use: auto follows the eyes, a number is kept");
    Settings s;
    s.scale = 3.0f;
    Check(Near(EffectiveBubble(s), 0.8f * 0.4f / 3.0f, 1e-6f),
          "the bubble never outgrows the reach (scale 3: 80 % of the 0.4 m back reach / 3)");
    Check(EffectiveStop(s) <= 0.5f * EffectiveBubble(s) + 1e-6f, "the stop stays inside half the bubble");
}

void TestMath() {
    const float a = 0.7f;
    const V3 w{0.3f, 0.2f, -1.1f};
    const V3 back = FromFrame(ToFrame(w, a), a);
    Check(Near(back.x, w.x, 1e-5f) && Near(back.y, w.y, 1e-5f) && Near(back.z, w.z, 1e-5f),
          "frame: to the frame and back is the same vector");
    const V3 f = ToFrame(Forward(a), a);
    Check(Near(f.z, 1.0f, 1e-5f) && Near(f.x, 0.0f, 1e-5f), "frame: its forward is +z");
    Check(Near(YawFromForward(1.0f, 0.0f), 1.5707963f, 1e-5f) && std::isnan(YawFromForward(0.0f, 0.0f)),
          "yaw from a forward: +X is a quarter turn right; straight up has none");
    const float reach[5] = {0.6f, 0.4f, 0.6f, 0.4f, 0.6f};
    Check(Near(ReachNorm({0, 0, 0.6f}, reach), 1.0f, 1e-6f) && Near(ReachNorm({0, 0, -0.4f}, reach), 1.0f, 1e-6f) &&
              Near(ReachNorm({0.6f, 0, 0}, reach), 1.0f, 1e-6f) && Near(ReachNorm({0, -0.6f, 0}, reach), 1.0f, 1e-6f),
          "reach: each half axis by its side");
    const V3 in = SoftReach({0, 0, 0.3f}, reach, kCushion);
    Check(Near(in.z, 0.3f, 1e-6f), "soft reach: untouched well inside");
    float lastZ = 0.0f, lastSlope = 1.0f;
    bool monotone = true, below = true, smooth = true;
    for (int i = 1; i <= 300; ++i) {
        const float z = 0.004f * static_cast<float>(i);
        const float out = SoftReach({0, 0, z}, reach, kCushion).z;
        const float slope = (out - lastZ) / 0.004f;
        if (out < lastZ) monotone = false;
        if (out >= 0.6f) below = false;
        if (slope > lastSlope + 0.02f) smooth = false;
        lastZ = out;
        lastSlope = slope;
    }
    Check(monotone && below && smooth, "soft reach: never past the edge, never backwards, its speed never steps up");
}

void TestBubble() {
    Sim sim;
    const Quat level{};
    for (int i = 0; i < 90; ++i) sim.Step({0, 0, 0}, level);
    Check(sim.o.valid && Len(sim.o.view) < 1e-5f, "recentred at the start: the view is at the AC's eyes");
    // Lean 25 cm forward over half a second, hold 3 s.
    for (int i = 0; i < 45; ++i) sim.Step({0, -0.03f * i / 45.0f, 0.25f * i / 45.0f}, level);
    bool still = true;
    for (int i = 0; i < 270; ++i) {
        sim.Step({0, -0.03f, 0.25f}, level);
        if (sim.o.following || sim.o.stick[0] != 0.0f || sim.o.stick[1] != 0.0f) still = false;
    }
    Check(still && sim.room.starts() == 0, "a 25 cm lean, held 3 s: no follow, no stick");
    Check(Near(sim.o.view.z, 0.25f, 1e-3f) && Near(sim.o.view.y, -0.03f, 1e-3f),
          "the lean moves the view 1:1 (scale 1) inside the AC's head");
    Check(Len(sim.ac.pos) < 1e-6f, "the AC did not move");
    // A quick look 40 cm out (under the hold) and back: no follow.
    for (int i = 0; i < 15; ++i) sim.Step({0.4f, 0, 0}, level);
    for (int i = 0; i < 90; ++i) sim.Step({0, 0, 0}, level);
    Check(sim.room.starts() == 0, "40 cm out for 0.17 s (under the 0.25 s hold): no follow");
}

void TestTurning() {
    Sim sim;
    for (int i = 0; i < 10; ++i) sim.Step({0, 0, 0}, {});
    // Turn in place, a full turn over 4 s, nodding, with the real pivot 3 cm off the model's.
    bool still = true;
    float most = 0.0f;
    for (int i = 0; i <= 360; ++i) {
        const float a = 6.2831853f * static_cast<float>(i) / 360.0f;
        const Quat q = Mul(Yaw(a), Pitch(0.4f * std::sin(a * 3.0f)));
        const V3 pivotError = FromFrame({0.0f, 0.0f, 0.03f}, a);
        sim.Step(pivotError, q);
        if (sim.o.following || sim.o.stick[0] != 0.0f || sim.o.stick[1] != 0.0f) still = false;
        if (Level(sim.o.room) > most) most = Level(sim.o.room);
    }
    Check(still && sim.room.starts() == 0, "turning in place (a full turn, nodding): no follow");
    Check(most < 0.05f, "turning in place: the neck stays within 5 cm of the origin");
    // The eye swings about the neck: half a turn puts it 2 x 10.5 cm behind.
    sim.Step({0, 0, 0}, Yaw(3.1415927f));
    Check(Near(sim.o.view.z, -2.0f * kNeckForward, 1e-3f), "turned round, the eye is 21 cm behind (the neck model)");
    // The AC turning in place under a still head.
    Sim turn;
    for (int i = 0; i < 10; ++i) turn.Step({0, 0, 0}, {});
    bool calm = true;
    for (int i = 0; i < 360; ++i) {
        turn.ac.yaw = 6.2831853f * static_cast<float>(i) / 360.0f;
        turn.Step({0.1f, 0, 0.1f}, {});
        if (turn.o.following) calm = false;
    }
    Check(calm && turn.room.starts() == 0 && Len(turn.ac.pos) < 1e-6f, "the AC turning in place: no follow");
}

// Walk `to` metres forward at 1 m/s, then stand 6 s, against the simulated AC.
struct FollowRun {
    float started = -1.0f, settled = -1.0f, acWalked = 0.0f, mostAhead = 0.0f, mostViewJump = 0.0f, dropped = 0.0f;
    int starts = 0;
};
FollowRun RunFollow(Sim& sim, float to) {
    FollowRun r;
    for (int i = 0; i < 10; ++i) sim.Step({0, 0, 0}, {});
    const V3 start = sim.ac.pos;
    V3 lastView = sim.ViewWorld();
    const int walk = static_cast<int>(to * 90.0f);
    for (int i = 0; i <= walk + 6 * 90; ++i) {
        const float z = i < walk ? to * static_cast<float>(i) / static_cast<float>(walk) : to;
        sim.Step({0, 0, z}, {});
        if (sim.o.following && r.started < 0) r.started = sim.t;
        const float ahead = (sim.ac.pos - start).z - (to - sim.room.droppedTotal());
        if (ahead > r.mostAhead) r.mostAhead = ahead;
        const V3 view = sim.ViewWorld();
        if (Len(view - lastView) > r.mostViewJump) r.mostViewJump = Len(view - lastView);
        lastView = view;
        if (r.settled < 0 && r.started > 0 && !sim.o.following && Len(sim.ac.vel) < 0.01f) r.settled = sim.t;
    }
    r.acWalked = (sim.ac.pos - start).z;
    r.dropped = sim.room.droppedTotal();
    r.starts = sim.room.starts();
    std::printf("      follow %.2f m: started %.2f s, settled %.2f s, the AC walked %.3f m (%.3f dropped at the reach), "
                "ahead at most %.3f m, view step %.3f m, push step %.3f, starts %d\n",
                to, r.started, r.settled, r.acWalked, r.dropped, r.mostAhead, r.mostViewJump, sim.mostPushStep,
                r.starts);
    return r;
}

void TestFollow() {
    // Inside the reach (0.55 m, past the 0.3 m bubble): the AC walks the whole way.
    Sim sim;
    const FollowRun r = RunFollow(sim, 0.55f);
    Check(r.started > 0.0f, "walking 0.55 m out: the AC follows");
    Check(r.dropped < 1e-4f, "inside the reach nothing is dropped");
    Check(sim.mostPushStep <= kFall / 90.0f + 1e-4f, "the push ramps (never steps more than the fall rate allows)");
    Check(Near(r.acWalked, 0.55f, 0.07f), "the AC ends under you (within 7 cm of 0.55 m)");
    Check(r.mostAhead < 0.06f, "no overshoot: the AC never gets more than 6 cm past you");
    Check(r.settled > 0.0f && r.settled < 3.5f, "the follow ends and the AC stands within 3.5 s of the first step");
    Check(!sim.o.following && sim.o.stick[0] == 0.0f && sim.o.stick[1] == 0.0f, "the stick is back at rest");
    Check(r.starts == 1, "no oscillation: one follow");
    Check(r.mostViewJump < 0.03f, "the view in the world never jumps (the origin slides with the AC)");
    Check(Near(sim.room.OriginDrift(), r.acWalked, 0.01f), "origin drift = how far the AC walked (no drift of its own)");
    const int starts = sim.room.starts();
    const V3 at = sim.ac.pos;
    for (int i = 0; i < 5 * 90; ++i) sim.Step({0, 0, 0.55f}, {});
    Check(sim.room.starts() == starts && Len(sim.ac.pos - at) < 0.005f, "standing afterwards: no re-trigger, no creep");

    // Past the reach (1.2 m): the view stops at the reach while the AC catches up; what was dropped is not
    // walked, so the AC ends under the view, never past you.
    Sim far;
    const FollowRun f = RunFollow(far, 1.2f);
    const float left = Level(far.o.room);
    Check(f.dropped > 0.0f && Near(f.acWalked + f.dropped + left, 1.2f, 0.02f),
          "1.2 m out: walked + dropped at the reach + what is left = 1.2 m");
    Check(f.mostAhead < 0.06f && f.acWalked < 1.2f, "1.2 m out: never past you");
    Check(f.mostViewJump < 0.03f, "1.2 m out: the view never jumps");
    Check(f.starts <= 2, "1.2 m out: at most one top-up");
    Check(left < EffectiveStop(far.s) + 0.03f, "1.2 m out: the neck ends at the AC's centre");
    Check(Near(far.room.OriginDrift(), 1.2f - left, 0.02f), "1.2 m out: the origin moved as far as you walked");

    // A faster, heavier AC (12 m/s, 0.3 s of momentum): the default brake lets it coast past you, but by less
    // than the bubble (no follow back); "brake 0.45" (about its coast) holds it.
    Sim heavy;
    heavy.ac.most = 12.0f;
    heavy.ac.tau = 0.3f;
    const FollowRun h = RunFollow(heavy, 0.55f);
    Sim tuned;
    tuned.ac.most = 12.0f;
    tuned.ac.tau = 0.3f;
    tuned.s.brake = 0.45f;
    const FollowRun t = RunFollow(tuned, 0.55f);
    Check(h.mostAhead < EffectiveBubble(heavy.s), "a heavy AC, default brake: past you by less than the bubble");
    Check(t.mostAhead < 0.06f && Near(t.acWalked, 0.55f, 0.08f), "a heavy AC with brake 0.45: no overshoot");
    Check(h.starts == 1 && t.starts <= 2, "a heavy AC: no oscillation");

    // The stick's frame a quarter turn from the view's: the push turns with it.
    Sim frames;
    for (int i = 0; i < 10; ++i) frames.Step({0, 0, 0}, {});
    for (int i = 0; i < 120; ++i) {
        Input in;
        in.headValid = true;
        in.headPos = HeadAt({0, 0, 0.6f * std::fmin(1.0f, i / 60.0f)}, {});
        in.acValid = true;
        in.frameYaw = 0.0f;
        in.stickYaw = 1.5707963f;  // the stick's forward is the frame's right
        in.dt = 1.0f / 90.0f;
        frames.o = frames.room.Step(in, frames.s);
    }
    Check(frames.o.stick[0] < -0.05f && Near(frames.o.stick[1], 0.0f, 1e-3f),
          "the push is given in the stick's frame (forward in the view = left on a stick turned a quarter right)");
}

void TestPlayerStick() {
    StickMerge m;
    float x = 0, y = 0;
    m.Merge(0.0f, 0.0f, 0.0f, 0.5f, 0.011f, &x, &y);
    float rx = 0, ry = 0;
    ToRawStick(0.0f, 0.5f, &rx, &ry);
    Check(Near(x, 0.0f, 1e-6f) && Near(y, ry, 1e-6f) && m.share() == 1.0f,
          "player at rest: the follow is the stick (raw: past PadMap's dead zone)");
    Check(Near(ry, rv::padmap::kStickDeadzone + 0.5f * (rv::padmap::kStickOuter - rv::padmap::kStickDeadzone), 1e-6f),
          "the follow's 0.5 is 0.5 after PadMap's dead zone");
    m.Merge(1.0f, 0.0f, 0.0f, 0.5f, 0.011f, &x, &y);
    Check(m.share() == 0.0f && x == 1.0f && y == 0.0f, "the player's full stick wins at once (the follow's share 0)");
    m.Merge(0.2f, 0.0f, 0.0f, 0.5f, 0.011f, &x, &y);
    Check(m.share() < 0.05f, "the share does not jump back while the stick comes home");
    float t = 0.0f;
    float lastShare = 0.0f;
    bool rising = true;
    while (m.share() < 1.0f && t < 2.0f) {
        m.Merge(0.0f, 0.0f, 0.0f, 0.5f, 0.011f, &x, &y);
        if (m.share() < lastShare) rising = false;
        lastShare = m.share();
        t += 0.011f;
    }
    Check(rising && Near(t, kReturn, 0.03f), "let go: the follow fades back in over 0.4 s");
    m.Merge(0.0f, 0.0f, 0.0f, 0.0f, 0.011f, &x, &y);
    Check(x == 0.0f && y == 0.0f, "no follow: the stick is the player's, untouched");
    m.Merge(0.05f, -0.03f, 0.0f, 0.0f, 0.011f, &x, &y);
    Check(x == 0.05f && y == -0.03f, "no follow: even the player's dead-zone drift passes through exactly");
    m.Merge(0.0f, 0.9f, 0.0f, 1.0f, 0.011f, &x, &y);
    Check(std::sqrt(x * x + y * y) <= 1.0f + 1e-6f, "the sum is never longer than 1");
    m.Merge(NAN, 0.0f, NAN, 0.5f, NAN, &x, &y);
    Check(std::isfinite(x) && std::isfinite(y), "NaN in: finite out");

    // In the room: while the player's stick drives the AC (share 0), the origin does not slide, so the
    // player's own walk carries the view as usual.
    Sim sim;
    for (int i = 0; i < 10; ++i) sim.Step({0, 0, 0}, {});
    sim.Walk({0, 0, 0}, {0, 0, 0.5f});
    sim.share = 0.0f;
    const float before = sim.room.slidTotal();
    for (int i = 0; i < 90; ++i) {
        sim.ac.pos = sim.ac.pos + V3{0, 0, 0.02f};  // the player's stick walks it forward
        sim.Step({0, 0, 0.5f}, {});
    }
    Check(Near(sim.room.slidTotal(), before, 1e-6f), "the player's stick moves the AC: the origin does not slide");
}

void TestRecentre() {
    Sim sim;
    for (int i = 0; i < 10; ++i) sim.Step({0, 0, 0}, {});
    sim.s.follow = false;
    sim.Walk({0, 0, 0}, {0.2f, -0.1f, 0.3f}, Yaw(0.5f));
    Check(Len(sim.o.view) > 0.3f, "offset before the recentre");
    sim.room.Recentre();
    sim.Step({0.2f, -0.1f, 0.3f}, Yaw(0.5f));
    Check(sim.o.recentred && Len(sim.o.view) < 1e-5f, "recentre: the view snaps back to the AC's eyes");
    Check(sim.room.recentres() == 2, "recentres counted (start + 1)");
    Input in;
    in.headValid = true;
    in.headPos = HeadAt({0.2f, -0.1f, 0.3f}, Yaw(0.5f));
    in.headQ = Yaw(0.5f);
    in.acValid = true;
    in.dt = 0.011f;
    in.recentre = true;
    sim.o = sim.room.Step(in, sim.s);
    Check(sim.o.recentred && Len(sim.o.view) < 1e-5f, "recentre: the event in the input does it too");
    // A jump of the tracking (the runtime's recentre) is a recentre.
    for (int i = 0; i < 10; ++i) sim.Step({0.2f, -0.1f, 0.3f}, Yaw(0.5f));
    sim.Step({1.5f, 0.0f, -1.0f}, {});
    Check(sim.o.recentred && Len(sim.o.view) < 1e-5f, "a 1.8 m jump in one frame is a recentre, not a step");
}

void TestReachAndWall() {
    // Follow off (seated): step 1.5 m forward; the view stops at the reach and stepping back moves it at once.
    Sim sim;
    sim.s = Parse("seated\n").settings;
    for (int i = 0; i < 10; ++i) sim.Step({0, 0, 0}, {});
    for (int i = 0; i <= 90; ++i) sim.Step({0, 0, 1.5f * i / 90.0f}, {});
    Check(sim.o.view.z < 0.6f && sim.o.view.z > 0.5f, "seated, 1.5 m forward: the view held inside the 0.6 m reach");
    Check(sim.room.starts() == 0 && Len(sim.ac.pos) < 1e-6f, "seated: the AC never follows");
    const float held = sim.o.view.z;
    sim.Walk({0, 0, 1.5f}, {0, 0, 1.3f});
    Check(Near(held - sim.o.view.z, 0.2f, 0.05f), "stepping back 20 cm moves the view back at once");
    // Down: a deep crouch is held at the down reach.
    sim.Walk({0, 0, 1.3f}, {0, -1.0f, 1.3f});
    Check(sim.o.view.y > -0.6f, "a 1 m crouch: the view held over the 0.6 m down reach");
    // Up: standing up again comes back at once (nothing stuck under).
    sim.Walk({0, -1.0f, 1.3f}, {0, -0.8f, 1.3f});
    Check(sim.o.view.y > -0.45f, "rising 20 cm: the view rises at once, nothing stuck under");
    sim.Walk({0, -0.8f, 1.3f}, {0, 0, 1.3f});
    Check(sim.o.view.y > -0.05f, "standing up again: the view comes straight back up");

    // A wall: the AC cannot move. The follow pushes, notices no progress, lets go, and waits.
    Sim wall;
    wall.ac.stuck = true;
    for (int i = 0; i < 10; ++i) wall.Step({0, 0, 0}, {});
    wall.Walk({0, 0, 0}, {0, 0, 0.6f});
    for (int i = 0; i < 2 * 90; ++i) wall.Step({0, 0, 0.6f}, {});
    Check(wall.room.blocks() == 1 && !wall.o.following && wall.o.blocked, "a wall: the follow gives up");
    for (int i = 0; i < 60; ++i) wall.Step({0, 0, 0.6f}, {});
    Check(wall.o.stick[1] == 0.0f, "held at the wall: no push");
    wall.Walk({0, 0, 0.6f}, {0, 0, 0.45f});
    Check(!wall.o.blocked, "stepping back from the wall lets it go");
    // Back out toward it: it pushes again after the hold, then gives up again.
    wall.Walk({0, 0, 0.45f}, {0, 0, 0.6f});
    for (int i = 0; i < 3 * 90; ++i) wall.Step({0, 0, 0.6f}, {});
    Check(wall.room.blocks() == 2, "into the wall again: tried, then held again");
}

void TestBadInput() {
    RoomScale room;
    Settings s;
    Input in;
    in.headValid = true;
    in.headQ = {};
    in.acValid = true;
    in.dt = 0.011f;
    Output o = room.Step(in, s);
    Check(o.valid, "a good first pose");
    in.headPos = {NAN, 0, 0};
    o = room.Step(in, s);
    Check(!o.valid && o.stick[0] == 0.0f && o.stick[1] == 0.0f && !o.following, "a NaN head: nothing placed, no push");
    in.headPos = {};
    in.headQ = {0, 0, 0, 0};
    o = room.Step(in, s);
    Check(!o.valid, "a zero quaternion: refused");
    in.headQ = {0, 0, 0, 1};
    in.headValid = false;
    o = room.Step(in, s);
    Check(!o.valid, "no head: nothing placed");
    in.headValid = true;
    in.acPos = {NAN, 0, 0};
    in.headPos = {0, 0, 0.5f};
    for (int i = 0; i < 200; ++i) o = room.Step(in, s);
    Check(o.valid && !o.following && o.stick[1] == 0.0f, "a NaN AC: the view still placed, never a follow");
    in.acPos = {};
    in.frameYaw = NAN;
    o = room.Step(in, s);
    Check(o.valid && !o.following, "a NaN frame yaw: no follow");
    in.frameYaw = 0;
    in.dt = NAN;
    o = room.Step(in, s);
    Check(o.valid && Finite(o.view), "a NaN dt: finite output");
    in.dt = 1e9f;
    o = room.Step(in, s);
    Check(o.valid && Finite(o.view), "a huge dt (a load): finite output");
    in.acPos = {1e4f, 0, 0};
    in.dt = 0.011f;
    o = room.Step(in, s);
    o = room.Step(in, s);
    Check(o.valid && Level(o.room) <= 0.6f, "the AC teleporting 10 km: not taken as a walk");
    Settings zero = s;
    zero.scale = 0.0f;
    o = room.Step(in, zero);
    Check(o.valid && Finite(o.view), "scale 0 (never parsed, but): finite output");
}

}  // namespace

int main() {
    TestParse();
    TestMath();
    TestBubble();
    TestTurning();
    TestFollow();
    TestPlayerStick();
    TestRecentre();
    TestReachAndWall();
    TestBadInput();
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
