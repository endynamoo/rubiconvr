// Comfort, the anchors (docs/COMFORT.md "What stands still with you"): the cockpit, the visor, the crosses and the horizon. Where they are and when
// (comfort/AnchorsShape.h, AnchorsFlow.h) without a game; then drawn on Direct3D's software device.
//   --png <folder> [--back <folder>]  pictures as the two eyes see them; <back> may hold hall.rgba and city.rgba, 2560x1440, from a recording of ours
//   --gpu                             times it on this PC's own card, some seconds
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "comfort/AnchorsPass.h"
#include "draw_rig.h"

using namespace rv;
using namespace rv::comfort::anchors;
using comfort::Around;
using comfort::Config;
using comfort::Motion;

namespace {

int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(double a, double b, double by) { return std::fabs(a - b) <= by; }

constexpr float kApart = 0.063f;

stereo::Quat Turned(float yawRight, float up, float tilt = 0) {  // degrees; the head's: to the right, up, the right ear down
    auto about = [](float x, float y, float z, float deg) {
        const float h = deg * kDeg / 2, s = std::sin(h);
        return stereo::Quat{x * s, y * s, z * s, std::cos(h)};
    };
    auto times = [](stereo::Quat a, stereo::Quat b) {
        return stereo::Quat{a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
                            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
    };
    return times(times(about(0, 1, 0, -yawRight), about(1, 0, 0, up)), about(0, 0, 1, -tilt));
}

// ---- The shapes ------------------------------------------------------------------------------------------------------------------

// Metres along a ray to the first face turned toward its beginning; over 1e6: none.
float Hit(const std::vector<Face>& faces, V3 from, V3 way) {
    float best = 1e7f;
    for (const Face& f : faces) {
        const float down = Dot(f.normal, way);
        if (down >= -1e-5f) continue;
        for (int t = 0; t < 2; ++t) {
            const V3 a = f.corner[0], e1 = f.corner[t + 1] - a, e2 = f.corner[t + 2] - a, p = Cross(way, e2);
            const float det = Dot(e1, p);
            if (std::fabs(det) < 1e-12f) continue;
            const V3 s = from - a;
            const float u = Dot(s, p) / det;
            const V3 q = Cross(s, e1);
            const float v = Dot(way, q) / det, d = Dot(e2, q) / det;
            if (u >= -1e-5f && v >= -1e-5f && u + v <= 1.00001f && d > 0.01f) best = std::min(best, d);
        }
    }
    return best;
}

void Shapes() {
    const std::vector<Face> faces = Cockpit();
    bool good = true, turnedOut = true;
    float nearest = 1e9f;
    for (const Face& f : faces) {
        const V3 mid = (f.corner[0] + f.corner[1] + f.corner[2] + f.corner[3]) * 0.25f;
        good &= Near(Len(f.normal), 1, 1e-3) && std::isfinite(mid.x + mid.y + mid.z);
        for (int i = 0; i < 4; ++i) {
            nearest = std::min(nearest, Len(f.corner[i]));
            turnedOut &= std::fabs(Dot(f.normal, f.corner[i] - mid)) < 0.004f;  // flat, or nearly: a strut that turns
        }
    }
    std::printf("      the cockpit: %zu faces, the nearest corner %.2f m from the eyes\n", faces.size(), static_cast<double>(nearest));
    Check(good && turnedOut && faces.size() < 900 && nearest > 0.55f, "every face is flat, has its normal, and none is near the eyes");
    int inMiddle = 0, atEnemies = 0, solid = 0, all = 0, ground = 0, groundFree = 0, left = 0, right = 0;
    for (float up = -41; up <= 41; up += 0.5f) {
        for (float az = -50; az <= 50; az += 0.5f) {
            const V3 way = Toward(az, up);
            const bool hit = Hit(faces, {}, way) < 1e6f;
            const float off = std::acos(std::clamp(way.z, -1.0f, 1.0f)) / kDeg;
            ++all;
            solid += hit;
            (az < 0 ? left : right) += hit && az != 0;
            inMiddle += hit && off < 21;
            atEnemies += hit && std::fabs(az) <= 33 && up >= -12 && up <= 28;
            if (std::fabs(az) <= 30 && up < -8) {
                ++ground;
                groundFree += !hit;
            }
        }
    }
    std::printf("      of what the headset shows %.1f %% is solid; of the ground ahead %.0f %% is in sight\n", 100.0 * solid / all, 100.0 * groundFree / ground);
    Check(inMiddle == 0, "nothing solid in the middle 40 degrees");
    Check(atEnemies == 0, "nothing at the enemies' usual height as far as 33 degrees to either side");
    Check(100.0 * solid / all < 17 && 100.0 * groundFree / ground > 70 && std::abs(left - right) < 60, "slender, the same on both sides, and the ground is in sight");
    int horizon = 0;
    const std::vector<Mark> marks = Marks(&horizon);
    int crosses = 0, below = 0, above = 0, ticks = 0, longer = 0;
    float close = 1e9f;
    for (size_t i = 0; i < marks.size(); ++i) {
        const Mark& m = marks[i];
        if (m.kind < 0.5f) continue;
        if (m.kind < 1.5f) {
            ++ticks;
            longer += m.half.y > 0.13f;
            continue;
        }
        ++crosses;
        (m.at.y < 0 ? below : above) += 1;
        for (size_t j = 0; j < i; ++j)
            if (marks[j].kind > 1.5f) close = std::min(close, std::acos(std::clamp(Dot(Unit(m.at), Unit(marks[j].at)), -1.0f, 1.0f)) / kDeg);
    }
    std::printf("      %d crosses, %d below the eyes and %d above, at least %.1f degrees apart; the horizon has %d ticks, %d longer ones\n", crosses, below, above, static_cast<double>(close), ticks, longer);
    Check(crosses > 90 && below > above && close > 12.5f && ticks == 24 && longer == 8, "the crosses some 15 degrees apart, more of them below; a tick every 15 degrees, a longer one every 45");
}

// ---- When ------------------------------------------------------------------------------------------------------------------------

FrameIn In(double at, const Config& c, float amount, bool play = true) {
    FrameIn in;
    in.at = at;
    in.nowMs = 100000 + static_cast<uint64_t>(at * 1000);
    in.play = play;
    in.config = c;
    in.haveMotion = true;
    in.motion.frame = 5;
    in.motion.tickMs = in.nowMs;
    in.motion.play = play;
    in.motion.amount = amount;
    in.generation = 1;
    in.reference.p = in.head.p = {0.2f, 1.1f, -0.4f};
    return in;
}

void When() {
    Config c;
    c.on = true;
    c.around = Around::Cockpit;
    c.aroundLight = 0.4f;
    c.crosses = 1;
    c.horizon = 2;
    Flow f;
    double t = 1;
    const double dt = 1.0 / 72;
    Levels was, now;
    float jump = 0;
    auto run = [&](float amount, double seconds, bool still = false, const Config* other = nullptr) {
        for (const double end = t + seconds; t < end; t += dt) {
            FrameIn in = In(t, other ? *other : c, amount);
            in.still = still;
            now = f.Step(in);
            for (const float d : {now.cockpit - was.cockpit, now.crosses - was.crosses, now.horizon - was.horizon, now.visor - was.visor}) jump = std::max(jump, std::fabs(d));
            was = now;
        }
    };
    run(0, 1);
    const Levels rest = now;
    Check(Near(rest.cockpit, 0.4, 0.01) && rest.crosses == 0 && Near(rest.horizon, kAlwaysAtRest, 0.01) && rest.visor == 0, "at rest: the frame as clear as asked for, no crosses with `moving`, the horizon with `always`");
    run(1, 0.35);
    Check(Near(now.cockpit, 1, 0.01) && Near(now.crosses, 1, 0.01) && Near(now.horizon, 1, 0.01), "in a boost everything is there after a third of a second");
    run(0, 0.15);
    const bool between = now.crosses > 0.2f && now.crosses < 0.8f;
    run(0, 1);
    Check(between && now.crosses == 0 && Near(now.cockpit, 0.4, 0.01), "and goes as softly when the flight ends");
    run(1, 0.5, true);
    Check(!now.Any(), "the game's pause menu: nothing");
    run(0, 0.5);
    Config visor = c;
    visor.around = Around::Visor;
    run(0, 0.5, false, &visor);
    Check(now.cockpit == 0 && Near(now.visor, 0.4, 0.01), "the visor in the cockpit's place");
    Config off;
    run(1, 0.5, false, &off);
    Check(!now.Any(), "the file gone: nothing");
    std::printf("      the greatest step from frame to frame, all through this: %.3f\n", static_cast<double>(jump));
    Check(jump < 0.09f, "nothing ever pops in or out");
    run(1, 1);
    Check(!f.Step(In(t += dt, c, 1, false)).Any(), "a menu, a scene, the garage: at once");
    run(1, 1);
    FrameIn old = In(t += dt, c, 1);
    old.motion.tickMs = old.nowMs - 900;
    Check(Wanted(c, true, &old.motion, old.nowMs).crosses == 0 && Wanted(c, true, nullptr, old.nowMs).cockpit > 0.3f, "nobody measures: as at rest");
    old.motion.tickMs = old.nowMs;
    old.motion.amount = std::nanf("");
    Check(Wanted(c, true, &old.motion, old.nowMs).crosses == 0, "no number: as at rest");
}

// ---- Where ------------------------------------------------------------------------------------------------------------------------

struct D3 {
    double x = 0, y = 0, z = 0;
};

void Where() {
    // The whole way of a camera (render/CamWrite.cpp): the AC flies at 229 m/s and turns, by the stick, by a lock, in a snap; the view's base goes with it;
    // the head looks round, leans and tilts. A point fixed to the pilot's room is worked out once through the game's world and once as the picture does it.
    double worst = 0, moved = 0;
    double ac[3] = {1403.0, 81.0, -912.0}, base = 0.3;
    const V3 strut{0.60f, 0.10f, 0.72f};
    const stereo::Pose ref{Turned(20, 0), {0.3f, 1.2f, 0.4f}};
    V3 firstRoom;
    for (const float scale : {1.0f, 1.6f}) {
        for (int i = 0; i < 300; ++i) {
            const double t = i / 72.0;
            ac[0] += 229.0 / 72 * std::sin(base);
            ac[2] += 229.0 / 72 * std::cos(base);
            base += i == 150 ? 0.785 : 2.0 / 72;  // 115 degrees a second, and a snap of 45
            const stereo::Quat q = Turned(20 + 35 * static_cast<float>(std::sin(t)), 15 * static_cast<float>(std::sin(1.7 * t)), 8 * static_cast<float>(std::cos(t)));
            const stereo::Vec3 head = stereo::Add(ref.p, {0.12f * static_cast<float>(std::sin(2 * t)), 0.05f, 0.1f * static_cast<float>(std::cos(t))});
            for (const bool right : {false, true}) {
                EyeIn e;
                e.scale = scale;
                e.apart = kApart * scale;
                e.shift = right ? e.apart : 0;
                e.left.q = q;
                const stereo::Vec3 off = stereo::Rotate(q, {-0.5f * kApart, 0, 0});
                e.left.p = stereo::Add(ref.p, stereo::Scale(stereo::Add(stereo::Sub(head, ref.p), off), scale));
                EyeNumbers k;
                Place(e, ref, ref, &k);
                const V3 seen = InEye(k, strut);
                // Through the world: the camera stands at the AC's eyes, turned by the base, moved by the head; the strut `scale` times as far.
                auto world = [&](V3 inBase) {
                    const double s = std::sin(base), co = std::cos(base);
                    return D3{ac[0] + inBase.x * co + inBase.z * s, ac[1] + 9 + inBase.y, ac[2] - inBase.x * s + inBase.z * co};
                };
                const V3 cam = Of(stereo::Rotate(stereo::Conjugate(ref.q), stereo::Sub(e.left.p, ref.p)));
                auto way = [&](stereo::Vec3 v) { return Of(stereo::Rotate(stereo::Conjugate(ref.q), stereo::Rotate(q, v))); };
                const V3 r = way({1, 0, 0}), u = way({0, 1, 0}), a = way({0, 0, -1});
                const D3 eye = world(cam + r * e.shift), at = world(strut * scale), o = world({}), wr = world(r), wu = world(u), wa = world(a);
                auto along = [&](const D3& w) { return ((at.x - eye.x) * (w.x - o.x) + (at.y - eye.y) * (w.y - o.y) + (at.z - eye.z) * (w.z - o.z)) / scale; };
                worst = std::max({worst, std::fabs(along(wr) - seen.x), std::fabs(along(wu) - seen.y), std::fabs(along(wa) - seen.z)});
                // And back into the room.
                const V3 back{seen.x * scale + e.shift, seen.y * scale, seen.z * scale};
                const V3 room = Of(stereo::Add(e.left.p, stereo::Rotate(q, Of(back))));
                if (i == 0 && !right) firstRoom = room;
                moved = std::max(moved, static_cast<double>(Len(room - firstRoom)));
            }
        }
    }
    std::printf("      300 frames at 229 m/s: at most %.4f mm between the two ways; in the room the strut moved %.4f mm\n", worst * 1000, moved * 1000);
    Check(worst < 0.0002 && moved < 0.00001, "fixed to the room: no boost, no turn of the AC, no snap and no turn of the head moves it");

    EyeIn l;
    l.apart = kApart;
    l.left.p = {-0.5f * kApart, 0, 0};
    EyeIn r = l;
    r.shift = kApart;
    EyeNumbers kl, kr;
    Place(l, {}, {}, &kl);
    Place(r, {}, {}, &kr);
    const V3 a = InEye(kl, strut), b = InEye(kr, strut);
    Check(Near(a.x - b.x, kApart, 1e-5) && Near(a.z, b.z, 1e-6) && Near(kl.eye[0], -kApart / 2, 1e-6) && Near(kr.eye[0], kApart / 2, 1e-6), "each eye has it from its own place: as far off as it is");
    Check(Near(a.x - kl.eye[3], b.x - kr.eye[3], 1e-5), "and both fade what is looked at in the same way");

    // The seat.
    Seat s;
    const stereo::Pose at{Turned(30, 0), {1, 1.2f, 2}};
    const double dt = 1.0 / 72;
    s.Step(at, 1, at, static_cast<float>(dt));
    auto step = [&](const stereo::Pose& head, double seconds, uint32_t gen = 1) {
        bool jumped = false;
        for (double t = 0; t < seconds; t += dt) {
            const stereo::Pose was = s.At();
            const float there = s.There();
            s.Step(at, gen, head, static_cast<float>(dt));
            const bool now = stereo::Length(stereo::Sub(was.p, s.At().p)) > 1e-6f || std::fabs(was.q.y - s.At().q.y) > 1e-6f;
            jumped |= now && there > 0.06f;
        }
        return !jumped;
    };
    stereo::Pose lean = at;
    lean.p = stereo::Add(lean.p, {0.25f, -0.15f, 0.2f});
    lean.q = Turned(90, -40, 20);
    bool soft = step(lean, 10);
    Check(soft && stereo::Length(stereo::Sub(s.At().p, at.p)) < 1e-6f && s.There() == 1, "leaning and looking to the side: the seat stays");
    stereo::Pose up = at;
    up.p.y += 0.5f;
    soft &= step(up, 1.5);
    const bool patient = s.At().p.y < 1.3f;
    soft &= step(up, 3);
    Check(patient && soft && Near(s.At().p.y, 1.7, 1e-4) && s.There() == 1, "the pilot stands up: after a while it goes out, moves unseen, and comes back");
    stereo::Pose round_ = up;
    round_.q = Turned(-150, 10, 5);
    soft &= step(round_, 4);
    Check(soft && Near(std::remainder(YawOf(s.At().q) / kDeg - 150, 360.0), 0, 0.5), "the chair turned round: the same");
    soft = step(at, 0.02, 2);
    Check(Near(s.At().p.y, 1.2, 1e-5) && s.There() < 0.2f, "a recentre: taken anew, and it comes up softly");
}

// The cockpit comes round after the head as the mech does; the seat, with the crosses and the horizon, does not.
void CockpitFollows() {
    const Follow with{true, 15, 3};
    const float dt = 1.0f / 72;
    struct Way {
        float most = 0, jolt = 0, past = 0;  // degrees a second; its change in one frame; beyond the head, degrees
        bool out = false, seat = true;
    };
    const stereo::Pose at{Turned(30, 0), {1, 1.2f, 2}};
    auto turnTo = [&](Seat& s, float right, double seconds, const Follow& f, Way* w) {
        const stereo::Pose head{Turned(30 + right, -10, 5), at.p};
        float speed = 0;
        for (double t = 0; t < seconds; t += dt) {
            const float was = s.Turned();
            s.Step(at, 1, head, dt, f);
            const float now = std::remainder(s.Turned() - was, 6.28318531f) / kDeg / dt;
            if (!w) continue;
            w->most = std::max(w->most, std::fabs(now));
            w->jolt = std::max(w->jolt, std::fabs(now - speed));
            speed = now;
            const float off = std::remainder(-right - s.Turned() / kDeg, 360.0f);  // left positive; what the head is still ahead of it
            w->past = std::max(w->past, right > 0 ? off : -off);
            w->out |= s.There() < 1;
            w->seat &= std::fabs(std::remainder(YawOf(s.At().q) / kDeg + 30, 360.0f)) < 0.01f;
        }
    };
    Seat s;
    s.Step(at, 1, at, dt, with);
    turnTo(s, 0, 1, with, nullptr);
    Way w;
    turnTo(s, 14, 3, with, &w);
    Check(s.Turned() == 0 && w.most == 0, "a glance of 14 degrees: the cockpit stands still, as the mech does");
    turnTo(s, 60, 3, with, &w);
    std::printf("      the head 60 degrees round: the cockpit at %.1f, up to %.0f degrees a second, at most %.0f more from one frame to the next, %.1f past the head\n", static_cast<double>(-s.Turned() / kDeg), static_cast<double>(w.most), static_cast<double>(w.jolt), static_cast<double>(w.past));
    Check(std::fabs(-s.Turned() / kDeg - 60) <= 3.6f && w.most <= 180.5f && w.jolt < 25 && w.past < 1 && w.seat && !w.out, "60 degrees: it comes round to within 3, softly, and the seat of the crosses and the horizon stays");
    const float held = s.Turned();
    turnTo(s, 60 + 11, 2, with, &w);
    Check(std::fabs(s.Turned() - held) < 1e-4f, "it is at rest again until the head is 15 degrees off its front");
    w = {};
    turnTo(s, -150, 5, with, &w);
    Check(std::fabs(std::remainder(-s.Turned() / kDeg + 150, 360.0f)) <= 3.6f && !w.out && w.seat, "the chair turned right round: it follows, and nothing goes out");
    Seat off;
    off.Step(at, 1, at, dt);
    turnTo(off, 0, 1, {}, nullptr);
    turnTo(off, 60, 3, {}, nullptr);
    Check(off.Turned() == 0, "the mech does not turn after the head (no body lock): neither does the cockpit");
}

void Light() {
    V3 way[kPatches], colour[kPatches];
    for (int i = 0; i < kPatches; ++i) {
        float x, y;
        PatchAt(i, &x, &y);
        way[i] = Unit({x * 1.3f, y * 0.9f, 1});
        colour[i] = y > 0.5f ? V3{0.5f, 0.6f, 0.9f} : V3{0.02f, 0.02f, 0.02f};
    }
    EyeNumbers k;
    const Daylight sky = LightFrom(way, colour, kPatches);
    PutLight(sky, &k);
    auto at = [&](V3 n) { return sky.rgb[2][0] * n.x + sky.rgb[2][1] * n.y + sky.rgb[2][2] * n.z + sky.rgb[2][3]; };
    Check(at({0, 1, 0}) > 2 * at({0, -1, 0}) && at({0, 0, 1}) > at({0, 0, -1}) && k.sun[1] > 0.5f && sky.rgb[2][3] > sky.rgb[0][3], "a bright sky lights what is turned up and out, in its own colour");
    Daylight eased;
    Ease(&eased, sky, 0.1f);
    Check(eased.rgb[2][3] < 0.3f * sky.rgb[2][3] + 0.06f, "and a flash outside does not flash in here");
}

// ---- Pictures ----------------------------------------------------------------------------------------------------------------------

struct View {
    stereo::Quat q;           // the head's
    stereo::Vec3 off;         // from the seat
    float tanH = 1.5945f, tanV = 0.8969f;
};
EyePicture PictureOf(rig::Gpu& g, const View& v, bool right, const Levels& l, const Daylight& d = {}) {
    EyePicture p;
    p.image = g.image.Get();
    p.eye.left.q = v.q;
    p.eye.left.p = stereo::Add(v.off, stereo::Rotate(v.q, {-0.5f * kApart, 0, 0}));
    p.eye.apart = kApart;
    p.eye.shift = right ? kApart : 0;
    p.eye.p00 = 1 / v.tanH;
    p.eye.p11 = 1 / v.tanV;
    p.levels = l;
    p.light = d;
    p.depthA = rig::kLens.a;
    p.depthB = rig::kLens.b;
    p.depth = g.depth.Get();
    p.depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    p.timed = true;
    p.readLight = true;
    return p;
}
std::vector<uint8_t> Draw(rig::Gpu& g, AnchorsPass& pass, const rig::Scene& s, EyePicture p, bool lit = false) {
    rig::Show(g, s);
    if (lit) {  // the light of this very picture, as it is after a while
        pass.Draw(g.queue.Get(), p);
        pass.WaitIdle(60000);
        pass.TakeLight(&p.light);
        rig::Show(g, s);
    }
    if (!pass.Draw(g.queue.Get(), p)) std::printf("      not drawn: %s\n", pass.Why());
    pass.WaitIdle(60000);
    return rig::Read(g);
}
struct At {
    double x = 0, y = 0;
};
At Pixel(const rig::Gpu& g, const EyePicture& p, V3 point) {
    EyeNumbers k;
    Place(p.eye, p.seat, p.reference, &k);
    const V3 v = InEye(k, point);
    return {(v.x / v.z * p.eye.p00 * 0.5 + 0.5) * g.w, (0.5 - v.y / v.z * p.eye.p11 * 0.5) * g.h};
}

rig::Scene Load(const rig::Gpu& g, const std::string& path, float dark) {
    rig::Scene s = rig::Flat(g, 0.2f, 0.2f, 0.2f, 120);
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") || !f) return s;
    if (std::fread(s.rgba.data(), 1, s.rgba.size(), f) != s.rgba.size()) std::printf("      %s is not %ux%u\n", path.c_str(), g.w, g.h);
    std::fclose(f);
    if (dark > 0) {  // as a vignette would leave it
        for (UINT y = 0; y < g.h; ++y) {
            for (UINT x = 0; x < g.w; ++x) {
                const float tx = (2 * (static_cast<float>(x) + 0.5f) / static_cast<float>(g.w) - 1) * 1.5945f, ty = (2 * (static_cast<float>(y) + 0.5f) / static_cast<float>(g.h) - 1) * 0.8969f;
                const float deg = std::atan(std::sqrt(tx * tx + ty * ty)) / kDeg, e = std::clamp((deg - 26) / 14, 0.0f, 1.0f), keep = 1 - dark * e * e * (3 - 2 * e);
                for (int c = 0; c < 3; ++c) {
                    uint8_t& v = s.rgba[(static_cast<size_t>(y) * g.w + x) * 4 + static_cast<size_t>(c)];
                    v = static_cast<uint8_t>(std::pow(std::pow(v / 255.0f, 2.2f) * keep, 1 / 2.2f) * 255 + 0.5f);
                }
            }
        }
    }
    return s;
}
std::vector<uint8_t> Crop(const std::vector<uint8_t>& p, UINT w, UINT x0, UINT y0, UINT cw, UINT ch) {
    std::vector<uint8_t> o(static_cast<size_t>(cw) * ch * 4);
    for (UINT y = 0; y < ch; ++y) std::memcpy(o.data() + static_cast<size_t>(y) * cw * 4, p.data() + (static_cast<size_t>(y0 + y) * w + x0) * 4, static_cast<size_t>(cw) * 4);
    return o;
}

void Pictures(const std::string& folder, const std::string& back) {
    rig::Gpu g;
    g.w = 2560;
    g.h = 1440;
    AnchorsPass pass;
    if (!rig::Open(g, false) || !pass.Make(g.device.Get(), rig::kFormat, g.w, g.h)) return;
    struct Shot {
        const char* name;
        Levels l;
        float yaw, up, dark;
    };
    const Shot shots[] = {
        {"cockpit", {1, 0, 0, 0}, 0, 0, 0},        {"cockpit_rest", {0.5f, 0, 0, 0}, 0, 0, 0}, {"cockpit_right", {1, 0, 0, 0}, 48, -14, 0}, {"cockpit_up", {1, 0, 0, 0}, 8, 24, 0}, {"visor", {0, 0, 0, 1}, 0, 0, 0},
        {"crosses", {0, 1, 0, 0}, 0, 0, 0},        {"horizon", {0, 0, 1, 0}, 0, 0, 0},         {"all", {1, 1, 1, 0}, 0, 0, 0},              {"all_dark", {1, 1, 1, 0}, 0, 0, 0.93f},   {"visor_dark", {0, 1, 1, 1}, 0, 0, 0.93f},
    };
    for (const char* place : {"hall", "city"}) {
        for (const Shot& s : shots) {
            const rig::Scene scene = Load(g, back + "/" + place + ".rgba", s.dark);
            std::vector<std::vector<uint8_t>> eyes;
            for (const bool right : {false, true}) {
                View v;
                v.q = Turned(s.yaw, s.up);
                eyes.push_back(Draw(g, pass, scene, PictureOf(g, v, right, s.l), true));
            }
            rig::WriteRow(folder + "/" + place + "_" + s.name + ".png", g, eyes);
            if (std::string(s.name) == "cockpit" || std::string(s.name) == "crosses" || std::string(s.name) == "visor") {
                rig::Write(folder + "/" + place + "_" + s.name + "_crop.png", 900, 900, Crop(eyes[0], g.w, 20, 540, 900, 900));
            }
        }
    }
}

// How far a pixel is from the picture before, 0..255, the worst of its three colours.
int Differs(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, size_t at) {
    int d = 0;
    for (size_t c = 0; c < 3; ++c) d = std::max(d, std::abs(a[at * 4 + c] - b[at * 4 + c]));
    return d;
}
// Where a bright line crosses a row of the picture near x, pixels; under 0: there is none.
double Crosses(const rig::Gpu& g, const std::vector<uint8_t>& p, double x, double y, int reach) {
    double sum = 0, at = 0;
    for (int i = -reach; i <= reach; ++i) {
        const int xi = static_cast<int>(x) + i;
        if (xi < 0 || xi >= static_cast<int>(g.w)) continue;
        const double v = std::max(0, p[(static_cast<size_t>(y) * g.w + static_cast<size_t>(xi)) * 4 + 2] - 70);
        sum += v;
        at += v * (xi + 0.5);
    }
    return sum > 40 ? at / sum : -1;
}

void Drawn() {
    const bool debug = rig::Debug();
    rig::Gpu g;
    g.w = 1280;
    g.h = 720;
    if (!rig::Open(g, true)) {
        std::printf("SKIP: no Direct3D 12 WARP device here\n");
        return;
    }
    AnchorsPass pass;
    const bool made = pass.Make(g.device.Get(), rig::kFormat, g.w, g.h);
    Check(made && pass.Fits(rig::kFormat, g.w, g.h) && !pass.Fits(rig::kFormat, g.w + 1, g.h) && pass.Room(AnchorsPass::kSlots) && !pass.Lost() && pass.Linear(), "the shaders compile and everything is made, once");
    if (!made) return;
    const View ahead;
    const Levels everything{1, 1, 1, 0}, frame{1, 0, 0, 0}, crosses{0, 1, 0, 0}, line{0, 0, 1, 0}, visor{0, 0, 0, 1};
    const rig::Scene grey = rig::Flat(g, 0.4f, 0.4f, 0.4f, 300), black = rig::Flat(g, 0, 0, 0, 300);
    {
        rig::Show(g, grey);
        Check(!pass.Draw(g.queue.Get(), PictureOf(g, ahead, false, {})) && rig::Read(g) == grey.rgba, "all of it off: nothing is drawn");
    }
    auto offAxis = [&](UINT x, UINT y, bool right) {  // degrees from where the pilot looks, for something far away
        const double tx = (2 * (x + 0.5) / g.w - 1) * ahead.tanH, ty = (1 - 2 * (y + 0.5) / g.h) * ahead.tanV;
        (void)right;
        return std::atan(std::hypot(tx, ty)) / kDeg;
    };
    {
        int inMiddle = 0, elsewhere = 0, alpha = 0;
        for (const bool right : {false, true}) {
            for (const Levels& l : {everything, visor}) {
                const std::vector<uint8_t> p = Draw(g, pass, grey, PictureOf(g, ahead, right, l));
                for (UINT y = 0; y < g.h; ++y) {
                    for (UINT x = 0; x < g.w; ++x) {
                        const size_t at = static_cast<size_t>(y) * g.w + x;
                        const int d = Differs(p, grey.rgba, at);
                        (offAxis(x, y, right) < 19 ? inMiddle : elsewhere) += d > 1;
                        alpha += p[at * 4 + 3] != 77;
                    }
                }
            }
        }
        std::printf("      with everything on: %d pixels changed in the middle, %d elsewhere\n", inMiddle, elsewhere);
        Check(inMiddle == 0 && elsewhere > 200000 && alpha == 0, "the middle 40 degrees are the game's own picture, to the bit, in both eyes");
    }
    {
        // The cockpit turned by as much as the head is where it was; the crosses and the horizon are not turned with it.
        const Levels others{0, 1, 1, 0};
        for (const bool right : {false, true}) {
            EyePicture straight = PictureOf(g, View{}, right, frame), round_ = PictureOf(g, View{Turned(24, 0), {}}, right, frame);
            round_.turned = -24 * kDeg;
            const std::vector<uint8_t> a = Draw(g, pass, black, straight), b = Draw(g, pass, black, round_);
            EyePicture same = PictureOf(g, View{}, right, others), turned = same;
            turned.turned = -24 * kDeg;
            const std::vector<uint8_t> c = Draw(g, pass, black, same), d = Draw(g, pass, black, turned);
            int moved = 0, seen = 0, marks = 0, lit = 0;
            for (size_t i = 0; i < a.size() / 4; ++i) {
                moved += Differs(a, b, i) > 6;
                seen += Differs(a, black.rgba, i) > 6;
                marks += Differs(c, d, i) > 0;
                lit += Differs(c, black.rgba, i) > 6;
            }
            std::printf("      %s eye: %d of the cockpit's %d pixels elsewhere, %d of the marks' %d\n", right ? "right" : "left", moved, seen, marks, lit);
            Check(seen > 20000 && moved < seen / 100 && lit > 500 && marks == 0, right ? "the right eye the same" : "the cockpit turns with the mech, the crosses and the horizon stay in the room");
        }
    }
    {
        // The light in the struts, measured in the picture, against the maths: the head still, turned, leaning.
        double worst = 0, least = 1e9;
        int found = 0;
        const V3 low{0.505f, -0.45f, 0.735f}, high{0.600f, -0.14f, 0.755f};
        for (const View& v : {View{}, View{Turned(12, -6, 0), {}}, View{Turned(-15, 4, 0), {0.08f, 0.05f, 0.10f}}, View{Turned(5, 0, 6), {-0.1f, 0, 0}}}) {
            for (const float side : {-1.0f, 1.0f}) {
                double x[2] = {-1, -1}, want[2] = {};
                for (const bool right : {false, true}) {
                    const EyePicture p = PictureOf(g, v, right, frame);
                    const std::vector<uint8_t> s = Draw(g, pass, black, p);
                    // The strut's face is half its depth nearer to the pilot than its middle.
                    const V3 mid = low + (high - low) * 0.62f, t = Unit(high - low), looks = V3{0, 0.05f, -0.75f} - mid, face = Unit(looks - t * Dot(looks, t)) * 0.0275f;
                    const V3 at = mid + face;
                    const At q = Pixel(g, p, {at.x * side, at.y, at.z});
                    if (q.x < 6 || q.x > g.w - 6 || q.y < 2 || q.y > g.h - 2) continue;
                    x[right] = Crosses(g, s, q.x, q.y, 5);
                    want[right] = q.x;
                    if (x[right] < 0) continue;
                    ++found;
                    worst = std::max(worst, std::fabs(x[right] - q.x));
                }
                if (x[0] > 0 && x[1] > 0) {
                    least = std::min(least, x[0] - x[1]);
                    worst = std::max(worst, std::fabs((x[0] - x[1]) - (want[0] - want[1])));
                }
            }
        }
        std::printf("      the light in the struts, %d times in both eyes: at most %.2f px off the maths, at least %.1f px apart between the eyes\n", found, worst, least);
        Check(found >= 12 && worst < 1.0 && least > 20, "both eyes see the struts where they are, as near as they are");
    }
    {
        // One looks at a strut: it opens.
        View at;
        at.q = Turned(39, -3);
        const std::vector<uint8_t> s = Draw(g, pass, grey, PictureOf(g, at, false, frame)), t = Draw(g, pass, grey, PictureOf(g, ahead, false, frame));
        int most = 0, beside = 0;
        for (UINT y = 0; y < g.h; ++y) {
            for (UINT x = 0; x < g.w; ++x) {
                const int d = Differs(s, grey.rgba, static_cast<size_t>(y) * g.w + x);
                if (offAxis(x, y, false) < 17) most = std::max(most, d);
                beside = std::max(beside, Differs(t, grey.rgba, static_cast<size_t>(y) * g.w + x));
            }
        }
        std::printf("      looked at, a strut changes the picture by %d of 255 at most, beside the look by %d\n", most, beside);
        Check(most > 0 && most < 22 && beside > 80, "a strut that is looked at gives way: what is behind it is seen");
    }
    {
        // Something of the game's nearer than ours, and behind it.
        auto changed = [&](const Levels& l, float metres) {
            const rig::Scene s = rig::Flat(g, 0.4f, 0.4f, 0.4f, metres);
            const std::vector<uint8_t> p = Draw(g, pass, s, PictureOf(g, ahead, false, l));
            int n = 0;
            for (size_t i = 0; i < p.size() / 4; ++i) n += Differs(p, s.rgba, i) > 2;
            return n;
        };
        const int frameNear = changed(frame, 0.3f), frameFar = changed(frame, 3), crossNear = changed(crosses, 2), crossFar = changed(crosses, 9), lineNear = changed(line, 5), lineFar = changed(line, 200);
        std::printf("      changed pixels: the frame %d behind a wall 0.3 m away, %d before one at 3 m; the crosses %d and %d; the horizon %d and %d\n", frameNear, frameFar, crossNear, crossFar, lineNear, lineFar);
        Check(frameNear == 0 && frameFar > 50000 && crossNear == 0 && crossFar > 1000 && lineNear == 0 && lineFar > 800, "what is nearer hides them, by the scene's own depth: guns and hands stay before the crosses");
    }
    {
        // Seen against a bright sky and in a dark hall, and faint in both.
        auto contrast = [&](const Levels& l, float v) {
            const rig::Scene s = rig::Flat(g, v, v, v, 300);
            const std::vector<uint8_t> p = Draw(g, pass, s, PictureOf(g, ahead, false, l));
            int most = 0;
            for (size_t i = 0; i < p.size() / 4; ++i) most = std::max(most, Differs(p, s.rgba, i));
            return most;
        };
        const int c[4] = {contrast(crosses, 0.92f), contrast(crosses, 0.04f), contrast(line, 0.92f), contrast(line, 0.04f)};
        std::printf("      against a bright sky and a dark hall, of 255: the crosses %d and %d, the horizon %d and %d\n", c[0], c[1], c[2], c[3]);
        Check(c[0] > 25 && c[1] > 60 && c[2] > 25 && c[3] > 60, "the crosses and the horizon are seen against a bright sky and in a dark hall");
    }
    {
        // The horizon is level with the room, whatever the head does.
        View v;
        v.q = Turned(10, 8, 12);
        const EyePicture p = PictureOf(g, v, false, line);
        const std::vector<uint8_t> s = Draw(g, pass, black, p);
        double worst = 0;
        int n = 0;
        for (float az = -28; az <= 48; az += 1) {
            if (std::fabs(az - 10) < 33 || std::fabs(std::remainder(az, 15.0f)) < 1.5f) continue;  // open where one looks; a tick
            const At q = Pixel(g, p, Toward(az, 0) * kHorizonFar);
            if (q.x < 4 || q.y < 8 || q.x > g.w - 4 || q.y > g.h - 8) continue;
            double sum = 0, at = 0;
            for (int i = -5; i <= 5; ++i) {
                const double b = s[(static_cast<size_t>(q.y + i) * g.w + static_cast<size_t>(q.x)) * 4 + 2];
                sum += b;
                at += b * (std::floor(q.y + i) + 0.5);
            }
            if (sum < 60) continue;
            ++n;
            worst = std::max(worst, std::fabs(at / sum - q.y));
        }
        std::printf("      the horizon under a tilted head: %d places, at most %.2f px off the level\n", n, worst);
        Check(n >= 6 && worst < 0.8, "the horizon stays level when the head tilts");
    }
    {
        // The light that comes in.
        auto mean = [&](float v) {
            EyePicture p = PictureOf(g, ahead, false, frame);
            const rig::Scene s = rig::Flat(g, v, v, v, 300);
            const std::vector<uint8_t> with = Draw(g, pass, s, p, true);
            double sum = 0;
            int n = 0;
            for (size_t i = 0; i < with.size() / 4; ++i) {
                if (Differs(with, s.rgba, i) < 3) continue;
                sum += with[i * 4];
                ++n;
            }
            return sum / std::max(n, 1);
        };
        const double dark = mean(0.05f), bright = mean(0.9f);
        std::printf("      the metal's mean red: %.0f of 255 in a dark hall, %.0f under a bright sky\n", dark, bright);
        Check(dark > 3 && dark < 40 && bright > dark + 12 && bright < 130, "dark matt metal, lit by what stands round it");
    }
    {
        // Two frames that differ by nothing are the same: nothing blinks, nothing crawls.
        const EyePicture p = PictureOf(g, ahead, false, {1, 1, 1, 1});
        Check(Draw(g, pass, grey, p) == Draw(g, pass, grey, p), "nothing of it moves by itself");
        // The head right in a strut, behind everything, on its back, and nonsense.
        bool fine = true;
        for (const View& v : {View{Turned(0, 0), {0.6f, 0.0f, -0.72f}}, View{Turned(180, 0), {}}, View{Turned(90, -89, 90), {}}, View{Turned(0, 0), {std::nanf(""), 0, 0}}, View{Turned(0, 0), {0, 0, 3}}})
            fine &= Draw(g, pass, grey, PictureOf(g, v, false, {1, 1, 1, 1})).size() == grey.rgba.size();
        Check(fine && SUCCEEDED(g.device->GetDeviceRemovedReason()), "from anywhere, looking anywhere: drawn, or left out");
    }
    Check(pass.GpuMs() > 0, "the timers work");
    {
        // The GPU behind: nobody waits.
        rig::ComPtr<ID3D12Fence> gate;
        g.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate));
        rig::Show(g, black);
        g.queue->Wait(gate.Get(), 1);
        int drawn = 0;
        for (int i = 0; i < AnchorsPass::kSlots + 2; ++i) drawn += pass.Draw(g.queue.Get(), PictureOf(g, ahead, i % 2 == 1, everything));
        const bool room = pass.Room(2), idle = pass.WaitIdle(10);
        gate->Signal(1);
        Check(drawn == AnchorsPass::kSlots && !room && !idle && pass.WaitIdle(60000) && pass.Room(2), "the GPU behind: refused, never waited for");
    }
    pass.Release();
    Check(!pass.Made() && SUCCEEDED(g.device->GetDeviceRemovedReason()) && pass.Make(g.device.Get(), DXGI_FORMAT_R10G10B10A2_UNORM, 640, 480) && !pass.Linear() && pass.Make(g.device.Get(), rig::kFormat, 640, 480),
          "let go of cleanly, made again, and for a ten-bit picture");
    pass.Release();
    Check(rig::Errors(g.device.Get()) == 0, debug ? "the debug layer reports no error" : "no debug layer on this PC: nothing reported");
}

// The time on the PC's own card.
void Cost(UINT width, UINT height, float tanH, float tanV) {
    rig::Gpu g;
    g.w = width;
    g.h = height;
    AnchorsPass pass;
    if (!rig::Open(g, false) || !pass.Make(g.device.Get(), rig::kFormat, g.w, g.h)) {
        std::printf("no graphics card to time it on\n");
        return;
    }
    rig::Show(g, rig::Flat(g, 0.2f, 0.2f, 0.2f, 60));
    View v;
    v.tanH = tanH;
    v.tanV = tanV;
    struct Case {
        const char* name;
        Levels l;
        float yaw;
    };
    for (const Case& c : {Case{"the cockpit", {1, 0, 0, 0}, 0}, Case{"the cockpit, looking right", {1, 0, 0, 0}, 60}, Case{"the visor", {0, 0, 0, 1}, 0}, Case{"the crosses", {0, 1, 0, 0}, 0}, Case{"the horizon", {0, 0, 1, 0}, 0},
                          Case{"cockpit, crosses, horizon", {1, 1, 1, 0}, 0}, Case{"visor, crosses, horizon", {0, 1, 1, 1}, 0}}) {
        v.q = Turned(c.yaw, 0);
        LARGE_INTEGER t0, t1, f;
        QueryPerformanceFrequency(&f);
        double cpu = 0;
        for (int i = 0; i < 1500;) {  // without a pause, or the card slows its clock down
            if (!pass.Room(1)) {
                YieldProcessor();
                continue;
            }
            pass.GpuMs();
            EyePicture p = PictureOf(g, v, i % 2 == 1, c.l);
            p.readLight = i % 12 == 0;
            p.depthA = -0.0001f;  // the game's lens: near 1 m
            p.depthB = 1.0001f;
            QueryPerformanceCounter(&t0);
            pass.Draw(g.queue.Get(), p);
            QueryPerformanceCounter(&t1);
            cpu += static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(f.QuadPart);
            ++i;
        }
        pass.WaitIdle(5000);
        std::printf("%-28s %ux%u an eye: GPU %.3f ms for both eyes; %.0f us of the thread for both\n", c.name, g.w, g.h, 2 * pass.GpuMs(), cpu / 1500 * 2e6);
    }
}

}  // namespace

int main(int argc, char** argv) {
    std::string folder, back;
    bool gpu = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--png" && i + 1 < argc) folder = argv[i + 1];
        if (std::string(argv[i]) == "--back" && i + 1 < argc) back = argv[i + 1];
        gpu |= std::string(argv[i]) == "--gpu";
    }
    if (gpu) {
        Cost(2944, 3216, 1.30f, 1.30f);
        Cost(2560, 1440, 1.5945f, 0.8969f);  // what the game draws with `fit width`, before the upscaler
        return 0;
    }
    if (!folder.empty()) {
        Pictures(folder, back);
        return 0;
    }
    Shapes();
    When();
    Where();
    CockpitFollows();
    Light();
    Drawn();
    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
