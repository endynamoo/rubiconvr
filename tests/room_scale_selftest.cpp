// M3 room scale (src/roomscale/RoomScale.h, StepWatch.h, RoomScaleInput.h): the settings, what is a step and what is
// not, the AC walking after one (against a simulated AC with the measured answer to the stick), the stick merge, the
// recentre and bad input. Run:
//   build\bin\room_scale_selftest.exe
//   build\bin\room_scale_selftest.exe --heads <rubiconvr_hand_trace.csv>...   plays recorded heads through it: every walk
//                                              it would have begun, and how near the other movements came
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "camwrite/CamMath.h"
#include "roomscale/RoomScale.h"
#include "roomscale/RoomScaleInput.h"
#include "roomscale/WalkGate.h"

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

// A simulated AC: how it answers the left stick on the ground, from runs 63 to 79 (docs/ROOM-SCALE.md 2). The stick reaches it
// `late` seconds late. Past the game's dead zone it walks: a first stride of 0.2 s at 5 m/s, then 130 m/s2 up to `full`; let go
// it brakes with 450 m/s2 down to a last stride (when it has one) of 0.3 s at 4 m/s. `analog`: the speed goes with the stick's
// way (not known; both must work). `boosting`: 91 m/s with 150 m/s2 up and down, no strides.
struct Ac {
    V3 pos;
    V3 vel;
    float yaw = 0.0f;
    float full = 28.7f, late = 0.04f, firstStride = 0.2f;
    bool lastStride = true, analog = false, boosting = false;
    bool stuck = false;  // a wall: it does not move
    float slideYaw = NAN;  // a wall it slides along, this way
    void Step(const float stick[2], float dt) {
        queue_.push_back({stick[0], 0, stick[1]});
        const size_t behind = static_cast<size_t>(late / dt + 0.5f);
        V3 st;
        if (queue_.size() > behind) st = queue_[queue_.size() - 1 - behind];
        const float m = std::sqrt(st.x * st.x + st.z * st.z);
        const bool on = m > 0.25f;
        const float top = (boosting ? 91.0f : full) * (analog ? std::fmin(1.0f, m) : 1.0f);
        if (on) {
            const V3 w = Right(yaw) * st.x + Forward(yaw) * st.z;
            dir_ = w * (1.0f / m);
            onFor_ += dt;
            last_ = lastStride && !boosting ? 0.3f : 0.0f;
            const float want = !boosting && onFor_ < firstStride && speed_ < 6.0f ? std::fmin(top, 5.0f) : top;
            const float up = boosting ? 150.0f : 130.0f;
            speed_ = want > speed_ ? std::fmin(want, speed_ + up * dt) : std::fmax(want, speed_ - 450.0f * dt);
        } else {
            onFor_ = 0;
            speed_ = std::fmax(0.0f, speed_ - (boosting ? 150.0f : 450.0f) * dt);
            if (last_ > 0 && speed_ < 4.0f) {
                last_ -= dt;
                speed_ = 4.0f;
            }
        }
        vel = dir_ * speed_;
        if (std::isfinite(slideYaw)) {
            const V3 f = Forward(slideYaw);
            vel = f * (vel.x * f.x + vel.z * f.z);
        }
        if (stuck) vel = {};
        pos = pos + vel * dt;
    }

private:
    std::vector<V3> queue_;
    V3 dir_{0, 0, 1};
    float speed_ = 0, onFor_ = 0, last_ = 0;
};

struct Sim {
    RoomScale room;
    Settings s;
    Ac ac;
    Output o;
    float t = 0.0f;
    float share = 1.0f;
    bool mayWalk = true;
    float mostView = 0.0f;  // the largest step of the view against the AC
    float dt = 1.0f / 90.0f;
    void Step(V3 neck, Quat q) {
        Input in;
        in.headValid = true;
        in.headQ = q;
        in.headPos = HeadAt(neck, q);
        in.acValid = true;
        in.acPos = ac.pos;
        in.frameYaw = ac.yaw;
        in.followShare = share;
        in.mayWalk = mayWalk;
        in.dt = dt;
        const V3 before = o.view;
        const bool was = o.valid;
        o = room.Step(in, s);
        if (was && !o.recentred) mostView = std::fmax(mostView, Len(o.view - before));
        const float st[2] = {o.stick[0] * share, o.stick[1] * share};
        ac.Step(st, dt);
        t += dt;
    }
    void Stand(V3 neck, float seconds, Quat q = {}) {
        for (float a = 0; a < seconds; a += dt) Step(neck, q);
    }
    // The neck from `from` to `to` in `seconds`, starting and ending at rest (the smoothest way there), `dip` m lower midway.
    void Move(V3 from, V3 to, float seconds, float dip = 0.0f, Quat q = {}) {
        const int n = static_cast<int>(seconds / dt + 0.5f);
        for (int i = 1; i <= n; ++i) {
            const float x = static_cast<float>(i) / static_cast<float>(n);
            const float e = x * x * x * (10 - 15 * x + 6 * x * x);
            Step(from + (to - from) * e + V3{0, -dip * 4 * x * (1 - x), 0}, q);
        }
    }
    // A lean of `out` metres along `way` (unit): the neck on its circle about the hips.
    void Lean(V3 at, V3 way, float from, float to, float seconds) {
        const int n = static_cast<int>(seconds / dt + 0.5f);
        for (int i = 1; i <= n; ++i) {
            const float x = static_cast<float>(i) / static_cast<float>(n);
            const float d = from + (to - from) * x * x * (3 - 2 * x);
            Step(at + way * d - V3{0, LeanDrop(d), 0}, {});
        }
    }
    // Where the view is in the world: the AC's eyes plus the view offset in its frame.
    V3 ViewWorld() const { return ac.pos + FromFrame(o.view, ac.yaw); }
};

void TestParse() {
    ParseResult p = Parse("");
    Check(p.settings.on && p.errors.empty() && p.settings.scale == 1.0f && p.settings.follow && !p.settings.seated,
          "parse: an empty file is on, with the defaults (scale 1, follow on, standing)");
    p = Parse("scale 2\r\nbubble 0.4 # wider\nfollow off\nstick 0.7\nbrake 0.5\nheight -0.1\nhold 0.5\nstop 0.1\nstep 5\nground off\n");
    Check(p.errors.empty() && p.settings.scale == 2.0f && Near(p.settings.bubble, 0.4f, 1e-6f) && !p.settings.follow &&
              Near(p.settings.stick, 0.7f, 1e-6f) && Near(p.settings.brake, 0.5f, 1e-6f) &&
              Near(p.settings.height, -0.1f, 1e-6f) && Near(p.settings.hold, 0.5f, 1e-6f) &&
              Near(p.settings.stop, 0.1f, 1e-6f) && p.settings.step == 5.0f && !p.settings.ground,
          "parse: every word, CRLF and comments");
    Check(Parse("").settings.step == 8.19f && Parse("step 0.5\n").errors.size() == 1 && Parse("step 21\n").errors.size() == 1,
          "parse: the AC's step is 8.19 times yours unless said; 1..20");
    Check(StepRatio(Parse("step 1\n").settings) == 1.0f && StepRatio(Parse("step 1\nscale 3\n").settings) == 3.0f &&
              StepRatio(Parse("scale 3\n").settings) == 8.19f,
          "the AC's metres for yours: `step`, and never less than the view's scale");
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
    Check(p.errors.size() == 8 && p.settings.scale == 1.0f && p.settings.bubble == 0.30f && p.settings.stick == 1.0f,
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
    s.stop = 0.5f;
    Check(EffectiveStop(s) <= 0.5f * s.bubble + 1e-6f, "the stop stays inside half the bubble");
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

// What is no step: nothing of it may move the AC.
void TestNoStep() {
    Sim sim;
    sim.Stand({0, 0, 0}, 1.0f);
    Check(sim.o.valid && Len(sim.o.view) < 1e-5f, "recentred at the start: the view is at the AC's eyes");
    sim.Lean({0, 0, 0}, {0, 0, 1}, 0, 0.25f, 0.5f);
    Check(Near(sim.o.view.z, 0.25f, 1e-3f) && Near(sim.o.view.y, -LeanDrop(0.25f), 1e-3f), "the lean moves the view 1:1 (scale 1) inside the AC's head");
    sim.Stand({0, -LeanDrop(0.25f), 0.25f}, 3.0f);
    sim.Lean({0, 0, 0}, {0, 0, 1}, 0.25f, 0, 0.5f);
    sim.Stand({0, 0, 0}, 1.0f);
    Check(sim.room.starts() == 0, "a 25 cm lean, held 3 s, and back: no step");
    // Deeper than the bubble, every way, quick and slow, held and not.
    for (int way = 0; way < 8; ++way) {
        const V3 w = Forward(way * 0.785398f);
        for (const float out : {0.2f, 0.26f, 0.32f, 0.38f, 0.45f}) {
            for (const float seconds : {0.35f, 0.6f, 1.2f}) {
                sim.Lean({0, 0, 0}, w, 0, out, seconds);
                sim.Stand(w * out - V3{0, LeanDrop(out), 0}, way & 1 ? 1.5f : 0.1f);
                sim.Lean({0, 0, 0}, w, out, 0, seconds);
                sim.Stand({0, 0, 0}, 0.8f);
            }
        }
    }
    Check(sim.room.starts() == 0, "leans of 20 to 45 cm, eight ways, quick and slow, held and not, there and back: no step");
    // Weight from one foot to the other, 20 cm, again and again; a crouch; getting up from a chair and sitting down again.
    for (int i = 0; i < 10; ++i) {
        sim.Move({0, 0, 0}, {0.2f, 0, 0}, 0.4f, 0.01f);
        sim.Move({0.2f, 0, 0}, {0, 0, 0}, 0.4f, 0.01f);
    }
    sim.Move({0, 0, 0}, {0.05f, -0.5f, 0.35f}, 0.6f);
    sim.Move({0.05f, -0.5f, 0.35f}, {0, 0, 0}, 0.6f);
    sim.Stand({0, 0, 0}, 1.0f);
    sim.Move({0, 0, 0}, {0.1f, 0.7f, 0.4f}, 1.0f);
    sim.Stand({0.1f, 0.7f, 0.4f}, 1.0f);
    sim.Move({0.1f, 0.7f, 0.4f}, {0, 0, 0}, 1.0f);
    sim.Stand({0, 0, 0}, 1.0f);
    Check(sim.room.starts() == 0, "swaying 20 cm from foot to foot, a deep crouch, getting up from a chair and sitting down: no step");
    // A dodge from the hips, 15 cm and back in a third of a second.
    for (int i = 0; i < 6; ++i) {
        sim.Move({0, 0, 0}, {i & 1 ? 0.15f : -0.15f, 0, 0}, 0.17f, 0.0f);
        sim.Move({i & 1 ? 0.15f : -0.15f, 0, 0}, {0, 0, 0}, 0.17f, 0.0f);
        sim.Stand({0, 0, 0}, 0.3f);
    }
    Check(sim.room.starts() == 0, "a quick dodge of 15 cm and back: no step");
    // The headset's pose stands still for a moment and catches up in one frame, then a slow sway the same way (run 69).
    sim.Stand({0, 0, 0}, 1.0f);
    sim.Step({0, 0, 0.17f}, {});
    sim.Move({0, 0, 0.17f}, {0, 0, 0.33f}, 0.6f);
    sim.Stand({0, 0, 0.33f}, 1.0f);
    sim.Step({0, 0, 0.12f}, {});
    sim.Stand({0, 0, 0.12f}, 1.0f);
    sim.Move({0, 0, 0.12f}, {0, 0, 0}, 1.0f);
    sim.Stand({0, 0, 0}, 1.0f);
    Check(sim.room.starts() == 0 && sim.room.recentres() == 1, "the pose leaping 17 and 21 cm in a frame, and a 16 cm sway after it: no step");
    // Shuffling half a metre in ten seconds, then a small sway from there: it never adds up.
    sim.Move({0, 0, 0}, {0.5f, 0, 0}, 10.0f);
    sim.Move({0.5f, 0, 0}, {0.65f, 0, 0}, 0.3f);
    sim.Stand({0.65f, 0, 0}, 1.0f);
    Check(sim.room.starts() == 0 && sim.ac.pos.x == 0.0f && sim.ac.pos.z == 0.0f, "drifting 50 cm in 10 s, then 15 cm quickly: no step; the AC never moved");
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

// One step of the player's: `level` metres along `way` in `seconds`, 3 cm lower midway, then standing 3 s.
struct StepRun {
    float began = -1, walked = 0, aside = 0, over = -1, view = 0, mostView = 0;
    int starts = 0;
    Walk walk;
};
StepRun RunStep(Sim& sim, V3 way, float level, float seconds) {
    StepRun r;
    sim.Stand({0, 0, 0}, 1.0f);
    const V3 at = sim.ac.pos;
    const float t0 = sim.t;
    sim.mostView = 0;
    auto look = [&] {
        if (sim.o.started && r.began < 0) r.began = sim.t - t0;
        if (sim.o.ended) r.over = sim.t - t0;
    };
    const int n = static_cast<int>(seconds / sim.dt + 0.5f);
    for (int i = 1; i <= n; ++i) {
        const float x = static_cast<float>(i) / static_cast<float>(n);
        const float e = x * x * x * (10 - 15 * x + 6 * x * x);
        sim.Step(way * (level * e) - V3{0, 0.03f * 4 * x * (1 - x), 0}, {});
        look();
    }
    for (float a = 0; a < 3; a += sim.dt) {
        sim.Step(way * level, {});
        look();
    }
    const V3 went = sim.ac.pos - at;
    const V3 w = FromFrame(way, sim.ac.yaw);
    r.walked = went.x * w.x + went.z * w.z;
    r.aside = Len(went - w * r.walked);
    r.view = Level(sim.o.room);
    r.mostView = sim.mostView;
    r.starts = sim.room.starts();
    r.walk = sim.room.walk();
    return r;
}
void Say(const char* what, float level, const StepRun& r) {
    std::printf("      %s: a step of %.2f m: the AC went %.1f m (%.1f asked), began %.2f s after you did, %.2f s in all (%s); %.0f m/s at most, stick "
                "%.2f at most; %d start(s); the view ends %.2f m off its eyes, %.1f cm a frame at most\n",
                what, level, r.walked, 8.19f * level, r.began, r.over - r.began, EndText(r.walk.end), r.walk.fastest, r.walk.stick, r.starts, r.view,
                r.mostView * 100);
}

void TestStep() {
    struct Kind {
        const char* name;
        bool analog, boosting, lastStride;
        float full, late, firstStride, least, most;  // of the way asked
    };
    const Kind kinds[] = {
        {"walking, one speed", false, false, true, 28.7f, 0.04f, 0.2f, 0.8f, 1.75f},
        {"walking, no strides", false, false, false, 28.7f, 0.04f, 0.0f, 0.8f, 1.75f},
        {"walking, late", false, false, true, 28.7f, 0.08f, 0.3f, 0.8f, 2.1f},
        {"walking, speed by the stick", true, false, true, 28.7f, 0.04f, 0.2f, 0.8f, 1.6f},
        {"walking and firing", false, false, true, 14.0f, 0.04f, 0.2f, 0.8f, 1.6f},
        {"the boost on", false, true, false, 28.7f, 0.04f, 0.0f, 0.8f, 3.2f},
    };
    for (const Kind& k : kinds) {
        for (const float level : {0.4f, 0.5f, 0.7f, 0.9f}) {
            for (int way = 0; way < 4; ++way) {
                Sim sim;
                sim.ac.analog = k.analog;
                sim.ac.boosting = k.boosting;
                sim.ac.lastStride = k.lastStride;
                sim.ac.full = k.full;
                sim.ac.late = k.late;
                sim.ac.firstStride = k.firstStride;
                sim.ac.yaw = 0.9f;
                const StepRun r = RunStep(sim, Forward(way * 1.5707963f), level, 0.35f + 0.5f * level);
                if (way == 0) Say(k.name, level, r);
                const float asked = 8.19f * level;
                char what[200];
                std::snprintf(what, sizeof(what), "%s, %.1f m, %d deg: one step of the AC's, your way, %.1f to %.1f times what was asked", k.name, level,
                              way * 90, k.least, k.most);
                Check(r.starts == 1 && r.walked >= k.least * asked && r.walked <= k.most * asked && r.aside < 0.05f, what);
                std::snprintf(what, sizeof(what), "%s, %.1f m, %d deg: the view is back at its eyes, the stick at rest", k.name, level, way * 90);
                Check(r.view <= kCloseEnough && sim.o.stick[0] == 0.0f && sim.o.stick[1] == 0.0f && !sim.o.following, what);
                std::snprintf(what, sizeof(what), "%s, %.1f m, %d deg: it begins while you still step", k.name, level, way * 90);
                Check(r.began > 0 && r.began <= 0.35f + 0.5f * level, what);
            }
        }
    }

    // Walking on across the room, 2 m at 1 m/s: the AC keeps up, never the other way.
    Sim on;
    on.Stand({0, 0, 0}, 1.0f);
    float mostBehind = 0;
    bool back = false;
    V3 last = on.ac.pos;
    for (int i = 1; i <= 180; ++i) {
        const float x = 2.0f * static_cast<float>(i) / 180.0f;
        on.Step({0, 0.015f * std::sin(x * 9), x}, {});
        mostBehind = std::fmax(mostBehind, 8.19f * x - on.ac.pos.z);
        if (on.ac.pos.z < last.z - 1e-4f) back = true;
        last = on.ac.pos;
    }
    on.Stand({0, 0, 2.0f}, 3.0f);
    std::printf("      walking 2 m at 1 m/s: the AC went %.1f m (%.1f asked) in %d walk(s), %.1f m behind at most\n", on.ac.pos.z, 2 * 8.19f,
                on.room.starts(), mostBehind);
    Check(!back && on.ac.pos.z > 0.8f * 2 * 8.19f && on.ac.pos.z < 1.7f * 2 * 8.19f, "walking 2 m: the AC walks about as far for its size, and never back");
    Check(mostBehind < 5.0f, "walking 2 m: it is never more than 5 m behind (60 cm of yours)");

    // A step out and back: the AC goes out and comes back about as far.
    Sim out;
    out.Stand({0, 0, 0}, 1.0f);
    out.Move({0, 0, 0}, {0.5f, 0, 0}, 0.6f, 0.03f);
    out.Stand({0.5f, 0, 0}, 1.0f);
    out.Move({0.5f, 0, 0}, {0, 0, 0}, 0.6f, 0.03f);
    out.Stand({0, 0, 0}, 2.0f);
    std::printf("      out half a metre and back: the AC ends %.1f m from where it stood, %d walks\n", Level(out.ac.pos), out.room.starts());
    Check(out.room.starts() == 2 && Level(out.ac.pos) < 2.5f, "out half a metre and back: two walks, the AC about where it was");
    const int starts = out.room.starts();
    const V3 at = out.ac.pos;
    out.Stand({0, 0, 0}, 5.0f);
    Check(out.room.starts() == starts && Len(out.ac.pos - at) < 0.005f, "standing afterwards: no new walk, no creep");

    // `step 1`: only as far as you went, as well as a walker of 29 m/s can.
    Sim one;
    one.s.step = 1.0f;
    one.ac.analog = true;
    const StepRun r1 = RunStep(one, {0, 0, 1}, 0.5f, 0.6f);
    Say("step 1, speed by the stick", 0.5f, r1);
    Check(r1.starts == 1 && r1.walked > 0.4f && r1.walked < 2.6f, "step 1: a short walk");

    // The same step at the headset's rates: the same walk.
    for (const float hz : {72.0f, 120.0f}) {
        Sim rate;
        rate.dt = 1.0f / hz;
        const StepRun r = RunStep(rate, {0, 0, 1}, 0.5f, 0.6f);
        Check(r.starts == 1 && r.walked > 0.8f * 8.19f * 0.5f && r.walked < 1.75f * 8.19f * 0.5f, hz < 100 ? "at 72 Hz: the same" : "at 120 Hz: the same");
    }

    // The stick's frame a quarter turn from the view's: the push turns with it.
    RoomScale room;
    Settings s;
    Output o;
    float most = 0, mostY = 0;
    for (int i = 0; i < 160; ++i) {
        Input in;
        in.headValid = true;
        in.headPos = HeadAt({0, 0, 0.6f * std::fmin(1.0f, std::fmax(0.0f, (i - 80) / 54.0f))}, {});
        in.acValid = true;
        in.frameYaw = 0.0f;
        in.stickYaw = 1.5707963f;  // the stick's forward is the frame's right
        in.dt = 1.0f / 90.0f;
        o = room.Step(in, s);
        most = std::fmin(most, o.stick[0]);
        mostY = std::fmax(mostY, std::fabs(o.stick[1]));
    }
    Check(most < -0.4f && mostY < 1e-3f, "the push is given in the stick's frame (forward in the view = left on a stick turned a quarter right)");
}

// What ends a walk, and what lets none begin.
void TestStops() {
    auto step = [](Sim& sim) {
        sim.Stand({0, 0, 0}, 1.0f);
        sim.Move({0, 0, 0}, {0, 0, 0.6f}, 0.6f, 0.03f);
    };
    // A wall: pushed 0.7 s in vain, and not again until the next step.
    Sim wall;
    wall.ac.stuck = true;
    step(wall);
    wall.Stand({0, 0, 0.6f}, 1.5f);
    Check(wall.room.walls() == 1 && !wall.o.following && wall.room.walk().end == End::Wall && wall.room.walk().seconds < 1.2f, "a wall: given up within 1.2 s");
    bool pushed = false;
    for (int i = 0; i < 900; ++i) {
        wall.Step({0, 0, 0.6f}, {});
        if (wall.o.stick[1] != 0.0f) pushed = true;
    }
    Check(!pushed && wall.room.starts() == 1, "standing at the wall 10 s: no push at all");
    Check(wall.o.view.z > 0.4f && wall.o.view.z < 0.61f, "at the wall the view stays where you are, inside the reach");
    wall.ac.stuck = false;
    wall.Move({0, 0, 0.6f}, {0, 0, 0}, 0.6f, 0.03f);
    wall.Stand({0, 0, 0}, 2.0f);
    Check(wall.ac.pos.z < -3.5f && Level(wall.o.room) < 0.11f, "stepping back from the wall: the AC steps back, the view is at its eyes again");
    // Along a wall.
    Sim slide;
    slide.ac.slideYaw = 1.4f;  // 80 degrees off your way
    step(slide);
    slide.Stand({0, 0, 0.6f}, 3.0f);
    Check(slide.room.walk().end == End::Astray && Len(slide.ac.pos) < 6.0f, "a wall it slides along: given up after a few metres");

    // Your own stick: at once, and what was left is not walked later.
    Sim stick;
    step(stick);
    Check(stick.o.following, "(a walk under way)");
    stick.share = 0.0f;
    stick.Step({0, 0, 0.6f}, {});
    Check(!stick.o.following && stick.o.stick[1] == 0.0f && stick.room.walk().end == End::Stick, "your own stick ends the walk at once");
    stick.share = 1.0f;
    stick.Stand({0, 0, 0.6f}, 3.0f);
    Check(stick.room.starts() == 1, "let go again: it does not walk on");
    Sim driven;
    driven.share = 0.0f;
    step(driven);
    driven.share = 1.0f;
    driven.Stand({0, 0, 0.6f}, 2.0f);
    Check(driven.room.starts() == 0, "a step while your stick moves the AC: none of the AC's, nor afterwards");
    const float slid = driven.room.slidTotal();
    for (int i = 0; i < 90; ++i) {
        driven.ac.pos = driven.ac.pos + V3{0, 0, 0.3f};
        driven.Step({0, 0, 0.6f}, {});
    }
    Check(driven.room.slidTotal() == slid && driven.room.starts() == 0, "the AC moving by itself: the view rides along, its place inside unchanged");

    // Not to walk (the air, an animation, a menu): no walk, and none for it later; one under way ends at once.
    Sim air;
    air.mayWalk = false;
    step(air);
    air.mayWalk = true;
    air.Stand({0, 0, 0.6f}, 2.0f);
    Check(air.room.starts() == 0 && Len(air.ac.pos) == 0.0f, "a step in the air or in an animation: no walk, nor after it");
    air.Move({0, 0, 0.6f}, {0, 0, 0}, 0.6f, 0.03f);
    Check(air.o.following || air.room.starts() == 1, "(the next one on the ground walks)");
    Sim edge;
    step(edge);
    edge.mayWalk = false;
    edge.Step({0, 0, 0.6f}, {});
    Check(edge.o.stick[1] == 0.0f && !edge.o.following && edge.room.walk().end == End::NotNow, "off an edge while walking: the push is gone in that frame");

    // Recentred in the middle of it.
    Sim centre;
    step(centre);
    centre.room.Recentre();
    centre.Step({0, 0, 0.6f}, {});
    Check(centre.o.recentred && centre.o.ended && !centre.o.following && Len(centre.o.view) < 1e-5f, "a recentre ends the walk, the view at the AC's eyes");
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

}

void TestRecentre() {
    Sim sim;
    sim.Stand({0, 0, 0}, 0.1f);
    sim.s.follow = false;
    sim.Move({0, 0, 0}, {0.2f, -0.1f, 0.3f}, 0.5f, 0, Yaw(0.5f));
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

void TestReach() {
    // Follow off (seated): step 1.5 m forward; the view stops at the reach and stepping back moves it at once.
    Sim sim;
    sim.s = Parse("seated\n").settings;
    for (int i = 0; i < 10; ++i) sim.Step({0, 0, 0}, {});
    for (int i = 0; i <= 90; ++i) sim.Step({0, 0, 1.5f * i / 90.0f}, {});
    Check(sim.o.view.z < 0.6f && sim.o.view.z > 0.5f, "seated, 1.5 m forward: the view held inside the 0.6 m reach");
    Check(sim.room.starts() == 0 && Len(sim.ac.pos) < 1e-6f, "seated: the AC never follows");
    const float held = sim.o.view.z;
    sim.Move({0, 0, 1.5f}, {0, 0, 1.3f}, 1.0f);
    Check(Near(held - sim.o.view.z, 0.2f, 0.05f), "stepping back 20 cm moves the view back at once");
    // Down: a deep crouch is held at the down reach.
    sim.Move({0, 0, 1.3f}, {0, -1.0f, 1.3f}, 1.0f);
    Check(sim.o.view.y > -0.6f, "a 1 m crouch: the view held over the 0.6 m down reach");
    // Up: standing up again comes back at once (nothing stuck under).
    sim.Move({0, -1.0f, 1.3f}, {0, -0.8f, 1.3f}, 1.0f);
    Check(sim.o.view.y > -0.45f, "rising 20 cm: the view rises at once, nothing stuck under");
    sim.Move({0, -0.8f, 1.3f}, {0, 0, 1.3f}, 1.0f);
    Check(sim.o.view.y > -0.05f, "standing up again: the view comes straight back up");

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

void TestWalkGate() {
    Ground g;
    g.tickMs = 1000;
    g.read = 1;
    auto may = [&](bool walking = false, uint64_t now = 1010) { return MayWalk(true, false, true, true, g, now, walking); };
    Check(may() == WalkNo::None, "in play, on the ground: a step may move the AC");
    Check(MayWalk(false, false, true, true, g, 1010, false) == WalkNo::NotInPlay && MayWalk(false, false, false, true, g, 1010, false) == WalkNo::NotInPlay,
          "the garage, a menu, a scene: never, whatever `ground` says");
    Check(MayWalk(true, true, false, true, g, 1010, false) == WalkNo::Still, "the game standing still: never");
    Check(MayWalk(true, false, true, false, g, 1010, false) == WalkNo::NotRead && may(false, 1251) == WalkNo::NotRead, "not read, or read 250 ms ago: no");
    g.airTime = 0.08f;
    Check(may() == WalkNo::Air && may(true) == WalkNo::None, "80 ms off the ground: no walk begins, one under way goes on (a bump)");
    g.airTime = 0.13f;
    Check(may(true) == WalkNo::Air, "130 ms off the ground: over the edge, the walk ends");
    g.airTime = NAN;
    Check(may() == WalkNo::NotRead, "no number: no");
    g.airTime = 0;
    g.noFall = 1;
    Check(may(true) == WalkNo::Flying, "an assault boost: no");
    g.noFall = 0;
    g.set = 1;
    Check(may(true) == WalkNo::Animation, "an animation: no");
    Check(MayWalk(true, false, false, true, g, 1010, false) == WalkNo::None, "`roomscale_ground off`: the ground is not asked");
    g.set = 0;
    g.read = 0;
    Check(may() == WalkNo::NotRead, "a read that failed: no");
}

// ---- Recorded heads (not in the repo) ------------------------------------------------------------------------------------

struct Pose {
    double t = 0;
    int64_t tick = 0;
    rv::stereo::Pose head;
};
std::vector<Pose> ReadHeads(const char* file, int64_t* tickAt, char clock[16]) {
    std::vector<Pose> out;
    std::ifstream in(file);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        if (line[0] == '#') {
            long long tick = 0;
            if (sscanf_s(line.c_str(), "# tick %lld = %15s", &tick, clock, 16u) == 2) *tickAt = tick;
            continue;
        }
        long long tick = 0, ns = 0;
        Pose p;
        if (sscanf_s(line.c_str(), "%lld,%lld,%f,%f,%f,%f,%f,%f,%f", &tick, &ns, &p.head.p.x, &p.head.p.y, &p.head.p.z, &p.head.q.x, &p.head.q.y,
                        &p.head.q.z, &p.head.q.w) != 9)
            continue;
        if (p.head.p.x == 0 && p.head.p.y == 0 && p.head.p.z == 0) continue;  // no head yet
        p.tick = tick;
        p.t = static_cast<double>(ns) * 1e-9;
        out.push_back(p);
    }
    return out;
}

// The seconds of the day in which the player was in play, from the run's rubiconvr.log beside the trace: the camera at the AC's
// eyes, the game not standing still. Empty without a log.
std::vector<char> ReadPlay(std::string file) {
    std::vector<char> play;
    file = file.substr(0, file.find_last_of("/\\") + 1) + "rubiconvr.log";
    std::ifstream in(file);
    std::string line;
    while (std::getline(in, line)) {
        int h = 0, m = 0, sec = 0;
        if (line.size() < 20 || sscanf_s(line.c_str(), "[%d:%d:%d", &h, &m, &sec) != 3) continue;
        if (play.empty()) play.assign(86400, 1);  // 1: not known, 2: in play, 0: not
        char& at = play[static_cast<size_t>((h * 3600 + m * 60 + sec) % 86400)];
        if (line.find("the AC eyes' gate OFF") != std::string::npos || line.find("; state still") != std::string::npos ||
            line.find("; state waiting") != std::string::npos)
            at = 0;
        else if (at == 1 && line.find("the AC eyes' gate on") != std::string::npos) at = 2;
    }
    return play;
}

int PlayHeads(int argc, char** argv) {
    for (const float bubble : {0.30f, 0.15f, 0.20f, 0.25f, 0.35f}) {
        const bool tell = bubble == 0.30f;
        int walks = 0, inPlay = 0;
        double seconds = 0, played = 0;
        for (int a = 2; a < argc; ++a) {
            int64_t tickAt = 0;
            char clock[16] = "";
            const std::vector<Pose> heads = ReadHeads(argv[a], &tickAt, clock);
            const std::vector<char> play = ReadPlay(argv[a]);
            if (heads.size() < 2) {
                std::printf("%s: no heads\n", argv[a]);
                continue;
            }
            int h = 0, m = 0, sec = 0, ms = 0;
            sscanf_s(clock, "%d:%d:%d.%d", &h, &m, &sec, &ms);
            Sim sim;  // everywhere, in the menus too: more than the game would let it
            sim.s.bubble = bubble;
            const rv::stereo::Pose ref = heads[0].head;
            double last = heads[0].t, playing = 0;
            int near[4] = {};  // seconds in play whose longest movement was no step, but over 15, 20, 25, 30 cm
            double second = last;
            for (const Pose& p : heads) {
                const float dt = static_cast<float>(p.t - last);
                last = p.t;
                if (dt <= 0) continue;
                seconds += dt;
                const double after = static_cast<double>(p.tick - tickAt) / 1000.0;
                // The log says it once a second: a second beside one in play counts as play too.
                const auto at = static_cast<size_t>(std::floor(h * 3600 + m * 60 + sec + ms * 0.001 + after));
                const bool on = !play.empty() && (play[at % 86400] == 2 || play[(at + 1) % 86400] == 2 || play[(at + 86399) % 86400] == 2);
                if (on) playing += dt;
                const rv::camwrite::HeadDelta d = rv::camwrite::HeadFromXr(ref, p.head);
                Input in;
                in.headValid = true;
                in.headPos = {d.pos.x, d.pos.y, d.pos.z};
                in.headQ = d.q;
                in.acValid = true;
                in.acPos = sim.ac.pos;
                in.dt = dt;
                sim.o = sim.room.Step(in, sim.s);
                sim.ac.Step(sim.o.stick, dt < 0.05f ? dt : 0.05f);
                const Walk& w = sim.room.walk();
                if (sim.o.started) {
                    ++walks;
                    inPlay += on;
                    std::printf("  bubble %.2f, %s, %.1f s after %s%s: a step: %.2f m to %+.0f deg, %+.2f m up, %.2f m/s\n", bubble, argv[a], after, clock,
                                on ? ", IN PLAY" : "", w.level, w.wayDeg, w.rose, w.peak);
                }
                if (sim.o.ended && tell)
                    std::printf("      over after %.2f s (%s): you %.2f m, the AC %.1f m\n", w.seconds, EndText(w.end), w.walked, w.ac);
                if (p.t - second > 1) {
                    second = p.t;
                    float rose = 0;
                    StepNo no = StepNo::None;
                    const float most = sim.room.watch().TakeMost(&rose, &no);
                    if (on && no != StepNo::None)
                        for (int i = 0; i < 4; ++i) near[i] += most >= 0.15f + 0.05f * i;
                    if (tell && on && most >= 0.20f && no != StepNo::None)
                        std::printf("      in play, %.1f s after: %.2f m, %+.2f m up: %s\n", after, most, rose, StepNoText(no));
                }
            }
            played += playing;
            if (tell)
                std::printf("%s: %.0f s, %.0f in play, %d walk(s); seconds in play with a movement over 15, 20, 25, 30 cm that was none: %d %d %d %d\n",
                            argv[a], heads.back().t - heads[0].t, playing, sim.room.starts(), near[0], near[1], near[2], near[3]);
        }
        std::printf("bubble %.2f: %d walk(s) in %.0f minutes of heads, %d of them in the %.0f minutes of play\n", bubble, walks, seconds / 60, inPlay,
                    played / 60);
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 2 && !std::strcmp(argv[1], "--heads")) return PlayHeads(argc, argv);
    TestParse();
    TestMath();
    TestNoStep();
    TestTurning();
    TestStep();
    TestStops();
    TestWalkGate();
    TestPlayerStick();
    TestRecentre();
    TestReach();
    TestBadInput();
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
