// The closing view (docs/COMFORT.md "The view"): where it is dark, when, what need not be drawn then, and the picture on the software device.
//   comfort_view_selftest                                                  everything
//   comfort_view_selftest --png <folder> [<rgba> <w> <h> [<pitch>]]   only pictures of every shape and strength, over one of raw RGBA bytes if given
//   comfort_view_selftest --gpu                                            only its cost on the PC's own card
#include <cstdlib>
#include <random>

#include "comfort/VignettePass.h"
#include "comfort/VignetteStory.h"
#include "draw_rig.h"
#include "nstereo/EyeCut.h"
#include "upscale/StereoUpscaleMath.h"

using namespace rv::comfort;
using namespace rv::comfort::view;
namespace up = rv::upscale;
namespace ns = rv::nstereo;

namespace {

int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// The game's picture as run96 had it: 2560x1440, `fit width`, 1.16 of a Quest 3's 54 degrees: 57.9 to a side, 41.9 up and down.
constexpr float kTanH = 1.5966f, kTanV = 0.8981f;
constexpr float kOut = 54, kNose = 40;  // the headset's own edges
rv::stereo::Fov Deg(float l, float r, float u, float d) { return {l * kDeg, r * kDeg, u * kDeg, d * kDeg}; }

// A camera looking `yaw` to the right, `pitch` up, `roll` over to the right, as the game's rows.
struct Camera {
    float m[16] = {};
    Camera(float yaw, float pitch, float roll) {
        const float cy = std::cos(yaw * kDeg), sy = std::sin(yaw * kDeg), cp = std::cos(pitch * kDeg), sp = std::sin(pitch * kDeg), cr = std::cos(roll * kDeg), sr = std::sin(roll * kDeg);
        const V3 f{sy * cp, sp, cy * cp}, r0{cy, 0, -sy}, u0{-sy * sp, cp, -cy * sp};
        const V3 r{r0.x * cr - u0.x * sr, r0.y * cr - u0.y * sr, r0.z * cr - u0.z * sr}, u{u0.x * cr + r0.x * sr, u0.y * cr + r0.y * sr, u0.z * cr + r0.z * sr};
        const float all[16] = {r.x, r.y, r.z, 0, u.x, u.y, u.z, 0, f.x, f.y, f.z, 0, 100, 9, -40, 1};
        std::memcpy(m, all, sizeof(m));
    }
    // Where a direction of the world is in the picture, tangents. False: behind.
    bool Seen(V3 d, float* x, float* y) const {
        auto dot = [&](int row) { return d.x * m[row * 4] + d.y * m[row * 4 + 1] + d.z * m[row * 4 + 2]; };
        const float z = dot(2);
        *x = dot(0) / z;
        *y = dot(1) / z;
        return z > 0.05f;
    }
};
// `side` degrees to the right of straight ahead over the ground, `upward` above the horizon.
V3 Way(float side, float upward) { return {std::sin(side * kDeg) * std::cos(upward * kDeg), std::sin(upward * kDeg), std::cos(side * kDeg) * std::cos(upward * kDeg)}; }

Config Words(int vignette, Shape shape, float narrow = 0, bool blink = false) {
    Config c;
    c.on = true;
    c.vignette = vignette;
    c.shape = shape;
    c.narrow = narrow;
    c.blink = blink;
    return c;
}

// The story run at a headset's rate.
struct Sim {
    Story story;
    Config c;
    Motion m;
    In in;
    float hz = 72;
    Look look;
    explicit Sim(const Config& words = {}) : c(words) {
        in.now = 100;
        in.play = m.play = true;
        in.motion = &m;
    }
    Look Step(float amount, float asked = 0) {
        in.now += 1.0 / static_cast<double>(hz);
        m.amount = amount;
        in.asked = asked;
        return look = story.Step(c, in);
    }
    Look Run(float amount, float seconds) {
        for (int i = 0; i < static_cast<int>(seconds * hz); ++i) Step(amount);
        return look;
    }
};
Look Full(int strength, Shape s, const Camera& at = Camera(0, 0, 0), float narrow = 0) {
    Sim sim(Words(strength, s, narrow));
    sim.in.world = at.m;
    return sim.Run(1, 2);
}
float AtDeg(const Look& k, float x, float y) { return Dark(k, std::tan(x * kDeg), std::tan(y * kDeg)); }

// The most that any place of the picture changes from one look to the next.
float Jump(const Look& a, const Look& b) {
    float most = 0;
    for (int y = -20; y <= 20; ++y)
        for (int x = -30; x <= 30; ++x) {
            const float tx = kTanH * static_cast<float>(x) / 30, ty = kTanV * static_cast<float>(y) / 20;
            most = std::max(most, std::fabs(Dark(a, tx, ty) - Dark(b, tx, ty)));
        }
    return most;
}

// ---- Where ------------------------------------------------------------------------------------------------------------------------------------

void Shapes() {
    const Shape all[] = {Shape::Round, Shape::Sides, Shape::Floor};
    bool middle = true, outward = true;
    for (int s = 1; s <= 3; ++s)
        for (Shape shape : all) {
            const Look k = Full(s, shape, Camera(30, 0, 0), 30);  // with the narrowest view as well
            for (int a = 0; a < 360; a += 5) {
                const float cx = std::cos(static_cast<float>(a) * kDeg), cy = std::sin(static_cast<float>(a) * kDeg);
                for (float r = 0; r < 20; r += 1) middle = middle && Dark(k, std::tan(r * kDeg) * cx, std::tan(r * kDeg) * cy) == 0;
                if (shape == Shape::Floor) continue;
                float last = 0;
                for (float r = 0; r <= 80; r += 2) {
                    const float d = Dark(k, std::tan(r * kDeg) * cx, std::tan(r * kDeg) * cy);
                    outward = outward && d >= last - 1e-6f;
                    last = d;
                }
            }
        }
    Check(middle, "the middle 40 degrees are free, whatever the strength, the shape and `narrow 30`");
    Check(outward, "round and sides: only ever darker outwards");

    const Look light = Full(1, Shape::Round), medium = Full(2, Shape::Round), strong = Full(3, Shape::Round);
    std::printf("      dark at 30, 40, 48, 54 degrees to the side: light %.2f %.2f %.2f %.2f, medium %.2f %.2f %.2f %.2f, strong %.2f %.2f %.2f %.2f; 42 up: %.2f %.2f %.2f\n",
                AtDeg(light, 30, 0), AtDeg(light, 40, 0), AtDeg(light, 48, 0), AtDeg(light, kOut, 0), AtDeg(medium, 30, 0), AtDeg(medium, 40, 0), AtDeg(medium, 48, 0), AtDeg(medium, kOut, 0),
                AtDeg(strong, 30, 0), AtDeg(strong, 40, 0), AtDeg(strong, 48, 0), AtDeg(strong, kOut, 0), AtDeg(light, 0, 41.9f), AtDeg(medium, 0, 41.9f), AtDeg(strong, 0, 41.9f));
    Check(AtDeg(light, 34, 0) < 0.001f && AtDeg(light, kNose, 0) < 0.2f && AtDeg(light, 48, 0) > 0.6f && AtDeg(light, kOut, 0) > 0.85f && AtDeg(light, kOut, 0) <= 0.9f,
          "light: only begins where both eyes see, and is plainly there at the outermost edge");
    bool less = true;
    for (float r = 0; r <= 60; r += 1) less = less && AtDeg(light, r, 0) <= AtDeg(medium, r, 0) + 1e-6f && AtDeg(medium, r, 0) <= AtDeg(strong, r, 0) + 1e-6f;
    Check(less, "light is nowhere darker than medium, medium nowhere than strong");
    Check(AtDeg(medium, 30, 0) < 0.001f && AtDeg(medium, 48, 0) > 0.99f && AtDeg(strong, 35, 0) > 0.99f && AtDeg(strong, 25, 0) < 0.35f, "medium: closed at 48 degrees; strong: at 35");
    const Look sides = Full(2, Shape::Sides);
    Check(AtDeg(sides, 0, 41.9f) == 0 && AtDeg(sides, 25, 41) == 0 && AtDeg(sides, 48, 0) > 0.99f && AtDeg(sides, 48, 0) == AtDeg(sides, 48, 30) && AtDeg(sides, -48, 0) == AtDeg(sides, 48, 0),
          "sides: upright edges left and right, all of the height open");
    Check(!Look{}.Any() && Dark(Look{}, 3, 3) == 0, "nothing asked for: nothing dark");
}

void Ground() {
    // The ground ahead stays in sight, the sky and the sides do not.
    const Camera level(70, 0, 0);
    const Look k = Full(3, Shape::Floor, level);
    std::printf("      floor, strong, looking level: dark %.2f at 40 up, %.2f at 45 to the side, %.2f at 40 down, %.2f at 30 down and 25 aside, %.2f at 20 down and 50 aside\n", AtDeg(k, 0, 40),
                AtDeg(k, 45, 0), AtDeg(k, 0, -40), AtDeg(k, 25, -30), AtDeg(k, 50, -20));
    Check(AtDeg(k, 0, 40) > 0.99f && AtDeg(k, 45, 0) > 0.99f && AtDeg(k, -45, 0) > 0.99f && AtDeg(k, 0, -40) == 0 && AtDeg(k, 25, -30) < 0.05f && AtDeg(k, 50, -20) > 0.6f,
          "floor: closed above and at the sides, open on the ground ahead and below");
    // A place on the ground is as open as before when the head nods: its opening is the ground's, not the head's.
    double worst = 0;
    int places = 0;
    for (float pitch : {-60.0f, -40.0f, -20.0f, 15.0f, 35.0f}) {
        for (float down : {2.0f, 6.0f, 10.0f, 20.0f, 45.0f, 75.0f}) {
            const Camera c(70, pitch, 0);
            Look n;
            SetGround(c.m, &n);
            float x, y, x0, y0;
            if (!c.Seen(Way(70 + 8, -down), &x, &y) || !level.Seen(Way(70 + 8, -down), &x0, &y0)) continue;
            ++places;
            worst = std::max(worst, static_cast<double>(std::fabs(GroundOpen(n, x, y) - GroundOpen(k, x0, y0))));
        }
    }
    std::printf("      the same places of the ground with the head nodding from 60 down to 35 up: their opening differs by %.4f at most, %d places\n", worst, places);
    Check(places > 20 && worst < 0.001, "as you look up or down it stays with the ground");
    const Look down = Full(3, Shape::Floor, Camera(0, -45, 0)), upward = Full(3, Shape::Floor, Camera(0, 40, 0));
    Check(AtDeg(down, 0, 25) < 0.01f && AtDeg(down, 0, -40) == 0 && AtDeg(upward, 0, -35) > 0.99f && AtDeg(upward, 0, 35) > 0.99f, "looking down it is all ground, looking up there is none of it");
    // The head on one side: the opening is where the ground is, on one side of the picture and not on the other.
    const Camera tilted(0, 0, 30);
    const Look tilt = Full(3, Shape::Floor, tilted);
    float x, y;
    const bool seen = tilted.Seen(Way(0, -38), &x, &y);
    std::printf("      the head tilted 30 degrees: dark %.2f on the ground below, %.2f at its mirror place\n", Dark(tilt, x, y), Dark(tilt, -x * 1.6f, y * 0.3f));
    Check(seen && std::fabs(x) > 0.2f && Dark(tilt, x, y) == 0 && Dark(tilt, -x * 1.6f, y * 0.3f) > 0.3f, "with the head tilted the opening stays under the pilot");
    Look odd;
    const float nan16[16] = {std::nanf(""), std::nanf(""), std::nanf("")};
    SetGround(nan16, &odd);
    Look flat;
    SetGround(Camera(0, 0, 90).m, &flat);
    Check(odd.down.y == -1 && std::isfinite(GroundOpen(flat, 0.3f, 0.2f)) && std::isfinite(GroundOpen(odd, 0, -1)), "a camera that is none, or the head right on its side: no nonsense");
}

// ---- Both eyes ---------------------------------------------------------------------------------------------------------------------------------

// The column of an eye's own view (its part of the picture) where the right edge is half dark, and from that the direction it stands in.
double EdgeAngle(const Look& k, const up::EyePlan& p) {
    const up::Tan4 t = up::TanOf(p.fov);
    for (uint32_t x = 0; x < p.outW; ++x) {
        const double at = t.l + (t.r - t.l) * (x + 0.5) / p.outW;
        if (at > 0 && Dark(k, static_cast<float>(at), 0) >= 0.5f) return std::atan(at) / static_cast<double>(kDeg);
    }
    return 999;
}
void Eyes() {
    // Each eye through its own part of the picture, as the headset gets it: the edge stands in one direction, so it floats at infinity.
    up::EyeOutSettings s;
    const rv::stereo::Fov image{-std::atan(kTanH), std::atan(kTanH), std::atan(kTanV), -std::atan(kTanV)};
    const up::EyePlan l = up::PlanEye(2560, 1440, image, Deg(-kOut, kNose, 44, -55), 2688, 2880, s), r = up::PlanEye(2560, 1440, image, Deg(-kNose, kOut, 44, -55), 2688, 2880, s);
    const Look k = Full(3, Shape::Round);
    const double a = EdgeAngle(k, l), b = EdgeAngle(k, r);
    std::printf("      the right edge is half dark %.2f degrees off straight ahead for the left eye, %.2f for the right: %.2f degrees of disparity (a circle in each eye's own view: %.0f)\n", a, b,
                std::fabs(a - b), static_cast<double>(kOut - kNose));
    Check(l.ok && r.ok && a > 25 && a < 32 && std::fabs(a - b) < 0.04, "the edge is single: in the same direction for both eyes, through their two different views");
}

// ---- When --------------------------------------------------------------------------------------------------------------------------------------------

void Moving() {
    for (float hz : {72.0f, 120.0f}) {
        float in = 0, out = 0, first = -1;
        Sim s(Words(3, Shape::Round));
        s.hz = hz;
        Look was = s.Step(0);
        const bool none = !was.Any();
        for (int i = 0; i < 40; ++i) {
            const Look k = s.Step(1);
            if (first < 0) first = Jump(was, k);
            in = std::max(in, Jump(was, k));
            was = k;
        }
        const bool shut = AtDeg(was, 36, 0) > 0.99f;
        for (int i = 0; i < 80; ++i) {
            const Look k = s.Step(0);
            out = std::max(out, Jump(was, k));
            was = k;
        }
        std::printf("      %.0f Hz, the motion from nothing to all at once: at most %.2f darker from one picture to the next (%.3f in the first), %.2f lighter\n", static_cast<double>(hz), in, first, out);
        Check(none && shut && !was.Any() && first < 0.1f && in < 0.4f && out < 0.2f, "it comes and goes in steps the eye follows, from nothing to nothing");
    }
    {
        Sim s(Words(2, Shape::Round));
        s.Run(1, 1);
        const bool closed = AtDeg(s.look, 48, 0) > 0.99f;
        s.in.motion = nullptr;  // the measure stopped
        int n = 0;
        while (s.Step(1).Any() && n < 500) ++n;
        std::printf("      the measure stops: open again after %.2f s\n", n / 72.0);
        Check(closed && n / 72.0 > 0.2 && n / 72.0 < 0.45, "nobody measures any more: it opens, softly");
        s.in.motion = &s.m;
        s.Run(1, 1);
        s.in.play = false;  // a menu, a scene
        n = 0;
        while (s.Step(1).Any() && n < 500) ++n;
        Check(n / 72.0 < 0.16, "a menu or a scene: gone in an eighth of a second, whatever the measure says");
        s.in.play = true;
        s.Run(std::nanf(""), 0.5f);
        Check(!s.look.Any(), "an amount that is no number closes nothing");
    }
    {
        // Another strength and shape while it is closed.
        Sim s(Words(3, Shape::Round));
        Look was = s.Run(1, 1);
        s.c = Words(1, Shape::Sides);
        float most = 0;
        for (int i = 0; i < 100; ++i) {
            const Look k = s.Step(1);
            most = std::max(most, Jump(was, k));
            was = k;
        }
        std::printf("      strong round to light sides while closed: %.2f at most from one picture to the next\n", most);
        Check(most < 0.25f && was.shape == Shape::Sides && AtDeg(was, 30, 0) == 0 && AtDeg(was, kOut, 0) > 0.2f, "other words in flight: over by way of open");
        s.c.on = false;
        s.Run(1, 0.6f);
        Check(!s.look.Any() && !s.story.Busy(), "the file says off: nothing, after it has opened");
    }
    {
        // Half the motion: less far, less dark.
        Sim s(Words(2, Shape::Round));
        const Look half = s.Run(0.5f, 1);
        const float a = AtDeg(half, 45, 0), b = AtDeg(Full(2, Shape::Round), 45, 0);
        std::printf("      half the motion, medium: %.2f dark at 45 degrees, %.2f at 54; all of it: %.2f at 45\n", a, AtDeg(half, kOut, 0), b);
        Check(a < 0.5f * b && AtDeg(half, kOut, 0) > 0.03f, "half the motion closes it about half way");
    }
}

void Tones() {
    const Rgb hall{0.10f, 0.09f, 0.08f}, snow{0.62f, 0.64f, 0.68f}, fire{0.7f, 0.3f, 0.1f}, night{0.004f, 0.004f, 0.006f};
    bool dim = true;
    for (const Rgb& m : {hall, snow, fire}) {
        const Rgb e = EdgeOf(m, Tint::Picture);
        std::printf("      a picture of %.2f %.2f %.2f closes to %.3f %.3f %.3f\n", m.r, m.g, m.b, e.r, e.g, e.b);
        dim = dim && Bright(e) < 0.46f * Bright(m) && Bright(e) > 0.015f;
    }
    Check(dim, "the edge's tone is dimmer than the picture, and not black");
    const Rgb n = EdgeOf(night, Tint::Picture), f = EdgeOf(fire, Tint::Picture), b = EdgeOf(fire, Tint::Black);
    Check(Bright(n) < 0.5f * Bright(night) && Bright(EdgeOf({}, Tint::Picture)) < 1e-3f && f.r > f.b && b.r + b.g + b.b == 0, "in the dark darker still, never a glow; a hint of the picture's colour; black on request");
    // A flash of light over the whole view does not make the edges flicker.
    Sim s(Words(2, Shape::Round));
    s.in.haveMean = true;
    s.in.mean = hall;
    const Look was = s.Run(1, 2);
    s.in.mean = {1, 1, 1};
    const Look now = s.Run(1, 0.2f);
    const float up1 = now.edge[1] - was.edge[1];
    s.in.mean = hall;
    s.Run(0, 1);
    s.in.mean = snow;
    const Look anew = s.Run(1, 0.1f);
    std::printf("      an explosion of 0.2 s: the tone goes up by %.1f of 255\n", static_cast<double>(up1) * 255);
    Check(up1 >= 0 && up1 < 2.0f / 255 && std::fabs(anew.edge[1] - EdgeOf(snow, Tint::Picture).g) < 1e-3f, "the tone follows slowly while it is seen, and at once while it is not");
}

// ---- The fixed narrower view ---------------------------------------------------------------------------------------------------------------------------

void Narrow() {
    std::printf("      narrow on a Quest 3 (54 a side):");
    for (float n : {5.0f, 10.0f, 15.0f, 20.0f, 30.0f}) {
        const Narrowed a = NarrowAt(Narrower::Target(n, kOut));
        std::printf(" %.0f: clear %.0f closed %.0f;", static_cast<double>(n), a.clear, a.closed);
    }
    std::printf("\n");
    // Whatever is asked for in whatever order: where a picture of the last quarter of a second was given up, it is black now.
    std::mt19937 rng(5);
    Sim s(Words(0, Shape::Round));
    bool black = true, free = true;
    float jump = 0, least = 99;
    std::vector<float> limits;
    int given = 0;
    Look was = s.Step(0);
    for (int i = 0; i < 40000; ++i) {
        if (rng() % 90 == 0) {
            const float asks[] = {0, 0, 3, 8, 10, 15, 20, 30};
            s.c.narrow = asks[rng() % 8];
        }
        if (rng() % 400 == 0) s.in.play = !s.in.play;
        if (rng() % 700 == 0) {  // no pictures for a while: none on their way either
            s.in.now += 0.7;
            limits.clear();
        }
        const Look k = s.Step(0);
        limits.push_back(s.story.Limit());
        for (size_t j = limits.size() > 18 ? limits.size() - 18 : 0; j < limits.size(); ++j) {
            if (limits[j] <= 0) continue;
            ++given;
            const float t = TanDeg(limits[j]);
            float tone = 0;
            black = black && Dark(k, t, 0, &tone) > 0.999f && tone < 0.001f && Dark(k, -t, 0.5f) > 0.999f;
        }
        free = free && AtDeg(k, 19.9f, 0) == 0 && AtDeg(k, 0, 41) == 0;
        if (!limits.empty() && limits.size() > 1) jump = std::max(jump, Jump(was, k));
        if (k.Sided()) least = std::min(least, (std::atan(k.sideClosed) - std::atan(k.sideClear)) / kDeg);
        was = k;
    }
    std::printf("      40000 pictures of changing words: at most %.2f from one to the next; the edge at least %.1f degrees wide\n", jump, least);
    Check(given > 1000 && black, "what the headset is not given is black: now, and for the pictures already on their way");
    Check(free && jump < 0.35f && least > 5.9f, "the middle stays free, nothing jumps, the edge is soft");
    Sim q(Words(3, Shape::Round, 10));
    q.in.play = false;
    q.Run(1, 2);
    Check(q.look.Sided() && !q.look.Ringed() && std::fabs(q.story.Limit() - 45) < 0.01f, "always there, also at rest");
    Sim z(Words(2, Shape::Round, 0));
    z.Run(1, 1);
    Check(!z.look.Sided() && z.story.Limit() == 0, "`narrow 0`: nothing is given up");
}

// What it saves: the part of the picture that is upscaled and sent, and with `cut on` the part that is drawn.
void Spared() {
    const rv::stereo::Fov image{-std::atan(kTanH), std::atan(kTanH), std::atan(kTanV), -std::atan(kTanV)};
    const rv::stereo::Fov eye[2] = {Deg(-kOut, kNose, 44, -55), Deg(-kNose, kOut, 44, -55)};
    up::EyeOutSettings s;
    up::EyePlan whole[2];
    for (int e = 0; e < 2; ++e) whole[e] = up::PlanEye(2560, 1440, image, eye[e], 2688, 2880, s);
    double spared20 = 0, drawn20 = 0;
    bool sound = whole[0].ok && whole[1].ok, density = true, shares = true, twoFrames = true;
    for (float n : {5.0f, 10.0f, 15.0f, 20.0f, 30.0f}) {
        const Narrowed a = NarrowAt(Narrower::Target(n, kOut));
        Look k;
        k.sideClear = TanDeg(a.clear), k.sideClosed = TanDeg(a.closed);
        up::EyePlan p[2];
        ns::KeptPart kept[2], was[2];
        for (int e = 0; e < 2; ++e) {
            p[e] = up::PlanEye(2560, 1440, image, eye[e], 2688, 2880, s, a.Limit() * kDeg);
            // Every column that is not black, and that the eye sees, is there.
            for (uint32_t x = 0; x < 2560; ++x) {
                const float t = kTanH * ((static_cast<float>(x) + 0.5f) / 1280 - 1);
                const bool seen = x >= whole[e].srcX && x < whole[e].srcX + whole[e].srcW, in = x >= p[e].srcX && x < p[e].srcX + p[e].srcW;
                if (seen && !in && Dark(k, t, 0) < 0.999f) sound = false;
                if (in && !seen) sound = false;
            }
            kept[e] = {p[e].srcX, p[e].srcY, p[e].srcW, p[e].srcH, 2560, 1440};
            was[e] = {whole[e].srcX, whole[e].srcY, whole[e].srcW, whole[e].srcH, 2560, 1440};
        }
        up::UnifyOut(p);
        const double d0 = static_cast<double>(whole[0].outW) / whole[0].srcW, d1 = static_cast<double>(p[0].outW) / p[0].srcW;
        density = density && std::fabs(d0 / d1 - 1) < 0.003 && p[0].srcH == whole[0].srcH;
        // With `cut on`: in turns.
        const ns::EyeCut plain = ns::MakeCut(kept, 48), before = ns::MakeCut(was, 48);
        double drawn = 0, drawnBefore = 0;
        std::vector<int> last(2560, -1);
        for (int f = 0; f < 8; ++f) {
            const ns::EyeCut c = ns::InTurns(plain, static_cast<uint64_t>(f));
            for (int e = 0; e < 2; ++e) {
                shares = shares && c.eye[e].left <= plain.eye[e].left && c.eye[e].right >= plain.eye[e].right;
                drawn += 1 - c.Spared(e);
                drawnBefore += 1 - before.Spared(e);
                for (int x = c.eye[e].left; x < c.eye[e].right; ++x) last[static_cast<size_t>(x)] = f;
            }
            if (f >= 2)
                for (int at : last) twoFrames = twoFrames && f - at < 2;
        }
        if (n == 20) spared20 = 1 - static_cast<double>(p[0].outW) / whole[0].outW, drawn20 = 1 - drawn / drawnBefore;
        std::printf("      narrow %2.0f: %u of %u columns kept, %.0f %% less to upscale; with `cut on` %.0f %% fewer pixels drawn\n", static_cast<double>(n), p[0].srcW, whole[0].srcW,
                    100 - 100.0 * p[0].outW / whole[0].outW, 100 - 100 * drawn / drawnBefore);
    }
    Check(sound, "narrower: what the eye still sees is all there, and nothing is taken in anew");
    Check(spared20 > 0.4 && drawn20 > 0.2, "`narrow 20` spares two fifths of the upscaling, and a fifth of the drawing with `cut on`");
    Check(density, "as sharp as before: the same pixels per degree, all rows");
    Check(shares && twoFrames, "`cut on`: no part of the image is older than two frames, for bloom and exposure");
    const up::EyePlan same = up::PlanEye(2560, 1440, image, eye[0], 2688, 2880, s, 0);
    Check(same.srcX == whole[0].srcX && same.srcW == whole[0].srcW && same.outW == whole[0].outW, "without it: as it was");
    const ns::KeptPart q3[2] = {{0, 0, 2082, 1440, 2560, 1440}, {478, 0, 2082, 1440, 2560, 1440}};
    const ns::EyeCut c = ns::MakeCut(q3, 48);
    Check(ns::InTurns(c, 0).Same(c) && ns::InTurns(c, 1).Same(c) && !ns::InTurns(ns::EyeCut{}, 1).On(), "... and the cut too: each side is one eye's own already");
}

// ---- The short dark -----------------------------------------------------------------------------------------------------------------------------------------

struct Dip {
    double at = 0, end = 0;
    float most = 0;
};
// Every time it went dark and came back to clear.
std::vector<Dip> Blinks(Blinker& b, const std::vector<std::pair<double, float>>& asks, double seconds, float hz, std::vector<float>* levels = nullptr) {
    std::vector<Dip> dips;
    size_t next = 0;
    float last = 0;
    for (int i = 0; i < static_cast<int>(seconds * static_cast<double>(hz)); ++i) {
        const double now = 50 + i / static_cast<double>(hz);
        while (next < asks.size() && 50 + asks[next].first <= now) b.Ask(now, asks[next++].second);
        const float v = b.Step(now, 1 / hz);
        if (levels) levels->push_back(v);
        if (v > 0 && last <= 0) dips.push_back({now - 50, 99, 0});
        if (v > 0) dips.back().most = std::max(dips.back().most, v);
        if (v <= 0 && last > 0) dips.back().end = now - 50;
        last = v;
    }
    return dips;
}
void Blinking() {
    for (float hz : {72.0f, 90.0f, 120.0f}) {
        Blinker b;
        std::vector<float> levels;
        const std::vector<Dip> d = Blinks(b, {{0.1, kAtSnap}}, 1, hz, &levels);
        const int full = static_cast<int>(std::count(levels.begin(), levels.end(), 1.0f));
        std::printf("      a snap at %.0f Hz: %.0f ms from its first dark picture to clear, %d pictures wholly dark\n", static_cast<double>(hz), d.empty() ? 0 : (d[0].end - d[0].at) * 1000, full);
        Check(d.size() == 1 && d[0].most == 1 && d[0].end - d[0].at > 0.15 && d[0].end - d[0].at < 0.23 && full >= 4, "a snap: one short dark, about a fifth of a second");
    }
    {
        // Boost after boost, every 0.3 s for four seconds.
        Blinker b;
        std::vector<std::pair<double, float>> asks;
        for (int i = 0; i < 14; ++i) asks.push_back({0.1 + 0.3 * i, kAtBoost});
        std::vector<float> levels;
        const std::vector<Dip> d = Blinks(b, asks, 6, 72, &levels);
        float held0 = 9, held1 = 0;
        for (size_t i = static_cast<size_t>(0.6 * 72); i < static_cast<size_t>(4.0 * 72); ++i) held0 = std::min(held0, levels[i]), held1 = std::max(held1, levels[i]);
        const double clear = d.empty() ? 0 : d.back().end - asks.back().first;
        std::printf("      fourteen boosts, one every 0.3 s: %zu times dark, first %.2f, then held between %.2f and %.2f, clear %.2f s after the last\n", d.size(), d.empty() ? 0.0f : d[0].most, held0, held1, clear);
        Check(d.size() == 2 && d[0].most <= 0.8501f && held0 == held1 && held0 > 0.4f && held0 < 0.6f && clear < 1, "boosts one after another: it holds, half dark, and does not flicker");
    }
    {
        // Anything at any time.
        std::mt19937 rng(11);
        size_t most = 0, all = 0;
        float darkest = 0;
        for (int run = 0; run < 60; ++run) {
            Blinker b;
            std::vector<std::pair<double, float>> asks;
            const double gap = 0.05 + 0.02 * run;
            for (double t = 0.1; t < 28; t += gap * std::uniform_real_distribution<double>(0.3, 1.7)(rng)) asks.push_back({t, kAtBoost});
            const std::vector<Dip> d = Blinks(b, asks, 30, 90);
            all += d.size();
            for (size_t i = 0; i < d.size(); ++i) {
                size_t n = 1;
                while (i + n < d.size() && d[i + n].at - d[i].at < 0.999) ++n;
                most = std::max(most, n);
                darkest = std::max(darkest, d[i].most);
            }
        }
        std::printf("      sixty rhythms of boosts, half an hour: %zu darks, never more than %zu in a second, never over %.2f\n", all, most, darkest);
        Check(all > 200 && most <= 2 && darkest <= 0.8501f, "never more than two in any second, never wholly dark at a boost");
    }
    {
        Blinker b;
        const std::vector<Dip> d = Blinks(b, {{0.1, kAtBoost}, {0.12, kAtSnap}, {0.13, kAtSnap}}, 1, 90);
        Check(d.size() == 1 && d[0].most == 1 && d[0].end - d[0].at < 0.26, "a boost and a snap in one moment, asked for twice: one dark, the darker one");
        Blinker c;
        Check(Blinks(c, {{0.1, 0.0f}, {0.2, -1.0f}, {0.3, std::nanf("")}}, 1, 90).empty(), "no strength, or none that is a number: nothing");
    }
    Sim s(Words(0, Shape::Round, 0, true));
    s.Run(0, 0.2f);
    s.Step(0, 1);
    s.Run(0, 0.05f);
    const bool dark = AtDeg(s.look, 0, 0) == 1;
    s.in.play = false;
    s.Step(0, 1);
    Check(dark && s.look.blink == 0 && !s.look.Any(), "in play it takes the whole view; a menu has it gone at once");
    Sim q(Words(0, Shape::Round, 0, false));
    q.Step(0, 1);
    q.Run(0, 0.05f);
    Check(!q.look.Any(), "`blink off`: whoever asks");
}

// ---- The picture ---------------------------------------------------------------------------------------------------------------------------------------------

// A bright place outdoors: a sky, hills, a plain with rocks and lines.
rig::Scene Plain(const rig::Gpu& g, const Camera& cam) {
    const rig::Eye eye = rv::reload::MakeEye(cam.m, 0, 1 / kTanH, 1 / kTanV);
    return rig::Make(g, eye, [&](rv::camwrite::V3 ray, rv::camwrite::V3 from, float rgb[3], float*) {
        const float n = 1 / std::sqrt(ray.x * ray.x + ray.y * ray.y + ray.z * ray.z), upward = ray.y * n;
        const float hill = 0.05f + 0.04f * std::sin(std::atan2(ray.x, ray.z) * 7) + 0.02f * std::sin(std::atan2(ray.x, ray.z) * 23);
        if (upward > hill) {
            rgb[0] = 0.62f - 0.25f * upward, rgb[1] = 0.70f - 0.18f * upward, rgb[2] = 0.80f - 0.05f * upward;
        } else if (upward > -0.004f) {
            rgb[0] = 0.40f, rgb[1] = 0.41f, rgb[2] = 0.45f;
        } else {
            const float t = -from.y / ray.y, x = from.x + ray.x * t, z = from.z + ray.z * t, fade = std::exp(-t / 160);
            const bool line = std::fabs(x / 12 - std::round(x / 12)) < 0.03f || std::fabs(z / 12 - std::round(z / 12)) < 0.03f;
            const float spot = 0.06f * std::sin(x * 1.3f) * std::sin(z * 1.1f) * fade;
            rgb[0] = 0.52f + spot - (line ? 0.2f * fade : 0), rgb[1] = 0.47f + spot - (line ? 0.18f * fade : 0), rgb[2] = 0.40f + spot - (line ? 0.12f * fade : 0);
        }
    });
}

std::vector<uint8_t> Draw(rig::Gpu& g, VignettePass& pass, const rig::Scene& scene, const Look& k, bool look = false) {
    rig::Show(g, scene);
    view::Eye e;
    e.image = g.image.Get();
    e.tanH = kTanH;
    e.tanV = kTanV;
    e.look = look;
    if (!pass.Draw(g.queue.Get(), e, k)) std::printf("      not drawn: %s\n", pass.Why());
    pass.WaitIdle(60000);
    return rig::Read(g);
}
float TanX(const rig::Gpu& g, UINT x) { return ((static_cast<float>(x) + 0.5f) / static_cast<float>(g.w) * 2 - 1) * kTanH; }
float TanY(const rig::Gpu& g, UINT y) { return (1 - (static_cast<float>(y) + 0.5f) / static_cast<float>(g.h) * 2) * kTanV; }

void Picture() {
    const bool debug = rig::Debug();
    rig::Gpu g;
    g.w = 1280;
    g.h = 720;
    if (!rig::Open(g, true)) {
        std::printf("SKIP: no Direct3D 12 WARP device here\n");
        return;
    }
    VignettePass pass;
    const bool made = pass.Make(g.device.Get(), rig::kFormat, g.w, g.h);
    Check(made && pass.Fits(rig::kFormat, g.w, g.h) && !pass.Fits(rig::kFormat, g.w + 1, g.h) && pass.Room(VignettePass::kSlots) && !pass.Lost(), "the shaders compile and everything is made, once");
    if (!made) return;
    const Camera cam(20, -8, 6);
    const rig::Scene plain = Plain(g, cam);
    Check(Draw(g, pass, plain, Look{}) == plain.rgba && pass.Room(VignettePass::kSlots), "off: the picture as it was");
    {
        // Every shape and strength, and everything at once, against the CPU's sums: what is free to the bit, what is dark to a step.
        bool free = true, alpha = true, twins = true;
        int worst = 0;
        size_t clear = 0;
        for (int s = 1; s <= 3; ++s) {
            for (Shape shape : {Shape::Round, Shape::Sides, Shape::Floor}) {
                Look k = Full(s, shape, cam, s == 2 ? 12.0f : 0.0f);
                if (s == 1 && shape == Shape::Sides) k.blink = 0.4f;
                const std::vector<uint8_t> l = Draw(g, pass, plain, k), r = Draw(g, pass, plain, k);
                twins = twins && l == r;
                for (UINT y = 0; y < g.h; ++y) {
                    for (UINT x = 0; x < g.w; ++x) {
                        float tone = 0;
                        const float d = Dark(k, TanX(g, x), TanY(g, y), &tone);
                        const size_t i = (static_cast<size_t>(y) * g.w + x) * 4;
                        if (d <= 0) {
                            ++clear;
                            free = free && std::memcmp(&l[i], &plain.rgba[i], 4) == 0;
                        }
                        alpha = alpha && l[i + 3] == 77;
                        for (size_t c = 0; c < 3; ++c) {
                            const float want = static_cast<float>(plain.rgba[i + c]) * (1 - d) + 255 * k.edge[c] * tone;
                            worst = std::max(worst, static_cast<int>(std::ceil(std::fabs(static_cast<float>(l[i + c]) - want) - 1.52f)));
                        }
                    }
                }
            }
        }
        std::printf("      nine looks: %zu clear pixels; the others at most %d step(s) further off the sums than the pattern takes them\n", clear, worst);
        Check(free && clear > 1000000, "the clear middle is untouched to the bit");
        Check(worst <= 0 && alpha, "the shader does what the sums say, and leaves the picture's own alpha");
        Check(twins, "the second eye gets exactly what the first has");
    }
    // No rings: over an even picture the mean of small patches goes down as evenly as the sums, not in steps: never half of one of the display's own
    // steps off, in any strength, and less than without the pattern wherever that would show some.
    for (const int strength : {1, 2, 3})
    for (float grey : {0.78f, 0.16f}) {
        const rig::Scene sky = rig::Flat(g, grey, grey, grey);
        const Look k = Full(strength, Shape::Round);
        const std::vector<uint8_t> p = Draw(g, pass, sky, k);
        double steps = 0, plainSteps = 0, off = 0, last = 0, lastPlain = 0;
        for (UINT x = g.w / 2; x + 8 <= g.w; x += 8) {
            double got = 0, want = 0, rounded = 0;
            for (UINT dy = 0; dy < 16; ++dy)
                for (UINT dx = 0; dx < 8; ++dx) {
                    const UINT y = g.h / 2 - 8 + dy;
                    const double d = Dark(k, TanX(g, x + dx), TanY(g, y)), v = static_cast<double>(sky.rgba[0]) * (1 - d) + 255 * static_cast<double>(k.edge[0]) * d;
                    got += p[(static_cast<size_t>(y) * g.w + x + dx) * 4];
                    want += v;
                    rounded += std::floor(v + 0.5);
                }
            const double e = (got - want) / 128, r = (rounded - want) / 128;
            off = std::max(off, std::fabs(e));
            if (x > g.w / 2) steps = std::max(steps, std::fabs(e - last)), plainSteps = std::max(plainSteps, std::fabs(r - lastPlain));
            last = e;
            lastPlain = r;
        }
        std::printf("      strength %d, an even picture of %d: from patch to patch at most %.2f of a step off an even ramp (without the pattern %.2f); %.2f off in all\n", strength, sky.rgba[0], steps, plainSteps, off);
        Check(steps < 0.5 && (steps < plainSteps || plainSteps < 0.4) && off < 0.7, "no rings in the ramp");
    }
    {
        Look k = Full(3, Shape::Round);
        k.blink = 1;
        const std::vector<uint8_t> p = Draw(g, pass, plain, k);
        int lo = 255, hi = 0;
        for (size_t i = 1; i < p.size(); i += 4) lo = std::min(lo, static_cast<int>(p[i])), hi = std::max(hi, static_cast<int>(p[i]));
        const std::vector<uint8_t> n = Draw(g, pass, plain, Full(0, Shape::Round, cam, 20));
        auto at = [&](float deg) { return &n[(static_cast<size_t>(g.h / 2) * g.w + static_cast<size_t>((TanDeg(deg) / kTanH + 1) * 0.5f * static_cast<float>(g.w))) * 4]; };
        std::printf("      a snap's dark: %d to %d over the whole picture; `narrow 20`: %d of %d at 30.5 degrees, %d at 34.5\n", lo, hi, at(30.5f)[1], plain.rgba[static_cast<size_t>(&at(30.5f)[1] - n.data())], at(34.5f)[1]);
        Check(hi - lo <= 1 && hi > 3 && hi < 40, "the whole dark is one even tone");
        Check(at(30.5f)[1] > 20 && at(34.5f)[0] + at(34.5f)[1] + at(34.5f)[2] == 0, "past the narrower view's end: black, as where there is no picture");
    }
    {
        // The look at the colours, taken before anything of ours is on them.
        Rgb m;
        const bool early = pass.Mean(&m);
        const rig::Scene flat = rig::Flat(g, 0.5f, 0.25f, 0.75f);
        Look k = Full(3, Shape::Round);
        k.blink = 1;
        Draw(g, pass, flat, k, true);
        const bool have = pass.Mean(&m), twice = pass.Mean(&m);
        const std::vector<uint8_t> only = Draw(g, pass, plain, Look{}, true);
        Rgb p;
        const bool again = pass.Mean(&p);
        double sum = 0;
        size_t n = 0;
        for (UINT y = 0; y < g.h; ++y)
            for (UINT x = 0; x < g.w; ++x)
                if (std::fabs(TanX(g, x)) < 0.84f && std::fabs(TanY(g, y)) < 0.7f) sum += plain.rgba[(static_cast<size_t>(y) * g.w + x) * 4 + 1], ++n;
        const double all = sum / static_cast<double>(n) / 255;
        std::printf("      the mean: %.3f %.3f %.3f; of a real picture's middle %.3f, by 768 of its pixels %.3f\n", m.r, m.g, m.b, all, p.g);
        Check(!early && have && !twice && std::fabs(m.r - 0.5f) < 0.005f && std::fabs(m.g - 0.25f) < 0.005f && std::fabs(m.b - 0.75f) < 0.005f, "its colours are read before the dark goes over them");
        Check(again && only == plain.rgba && std::fabs(static_cast<double>(p.g) - all) < 0.04, "a look alone changes nothing");
    }
    Check(!pass.Draw(nullptr, view::Eye{}, Full(1, Shape::Round)) && *pass.Why(), "without a picture nothing is drawn, and it says why");
    // The other formats a swap chain may have.
    bool formats = true;
    for (DXGI_FORMAT f : {DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_R16G16B16A16_FLOAT}) {
        rig::ComPtr<ID3D12Resource> t;
        VignettePass other;
        view::Eye e;
        const bool there = rig::Texture(g, f, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT, nullptr, &t) && other.Make(g.device.Get(), f, g.w, g.h);
        e.image = t.Get();
        e.tanH = kTanH, e.tanV = kTanV;
        e.look = true;
        formats = formats && there && other.Draw(g.queue.Get(), e, Full(2, Shape::Floor, cam)) && other.WaitIdle(60000);
    }
    Check(formats, "the other formats of a picture");
    if (debug) Check(rig::Errors(g.device.Get()) == 0, "Direct3D's debug layer has nothing to say");
    else std::printf("      (no Direct3D debug layer here)\n");
}

// ---- To look at -------------------------------------------------------------------------------------------------------------------------------------------------

void Pictures(const std::string& folder, const char* back, UINT w, UINT h, float pitch) {
    rig::Gpu g;
    g.w = w;
    g.h = h;
    if (!rig::Open(g, true)) return;
    VignettePass pass;
    if (!pass.Make(g.device.Get(), rig::kFormat, g.w, g.h)) return;
    const Camera cam(0, pitch, 0);
    rig::Scene scene = Plain(g, cam);
    if (back) {
        FILE* f = nullptr;
        if (fopen_s(&f, back, "rb") || !f || std::fread(scene.rgba.data(), 1, scene.rgba.size(), f) != scene.rgba.size()) {
            std::printf("FAIL: %s is not %u x %u of RGBA\n", back, w, h);
            ++g_failures;
        }
        if (f) std::fclose(f);
    }
    Rgb mean;
    Draw(g, pass, scene, Look{}, true);
    pass.Mean(&mean);
    static const char* const kShapes[] = {"round", "sides", "floor"};
    auto one = [&](const std::string& name, Look k, Tint t) {
        const Rgb e = EdgeOf(mean, t);
        k.edge[0] = e.r, k.edge[1] = e.g, k.edge[2] = e.b;
        rig::Write(folder + "/" + name + ".png", g.w, g.h, Draw(g, pass, scene, k));
    };
    rig::Write(folder + "/none.png", g.w, g.h, scene.rgba);
    for (int s = 1; s <= 3; ++s)
        for (Shape shape : {Shape::Round, Shape::Sides, Shape::Floor}) one(std::string(kShapes[static_cast<int>(shape)]) + std::to_string(s), Full(s, shape, cam), Tint::Picture);
    one("round2_black", Full(2, Shape::Round), Tint::Black);
    one("round2_grey", Full(2, Shape::Round), Tint::Grey);
    Sim half(Words(2, Shape::Round));
    one("round2_half", half.Run(0.5f, 1), Tint::Picture);
    for (float n : {10.0f, 20.0f, 30.0f}) one("narrow" + std::to_string(static_cast<int>(n)), Full(0, Shape::Round, cam, n), Tint::Picture);
    Look boost;
    boost.blink = kAtBoost;
    one("blink_boost", boost, Tint::Picture);
    boost.blink = kAtBoost * Blinker::kChained;
    one("blink_held", boost, Tint::Picture);
}

// ---- Its cost ----------------------------------------------------------------------------------------------------------------------------------------------------

void Cost() {
    rig::Gpu g;
    if (!rig::Open(g, false)) {
        std::printf("SKIP: no Direct3D 12 device here\n");
        return;
    }
    const DXGI_FORMAT f = rig::kFormat;
    const UINT sizes[2][2] = {{2944, 3216}, {2560, 1440}};
    for (const auto& size : sizes) {
        const UINT w = size[0], h = size[1];
        g.w = w;
        g.h = h;
        rig::ComPtr<ID3D12Resource> t;
        VignettePass pass;
        if (!rig::Texture(g, f, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT, nullptr, &t) || !pass.Make(g.device.Get(), f, w, h)) return Check(false, "a picture on the PC's own card");
        auto time = [&](const char* name, const Look& k) {
            view::Eye e;
            e.image = t.Get();
            e.tanH = w > h ? kTanH : 1.38f;
            e.tanV = w > h ? kTanV : 1.43f;
            const uint64_t until = GetTickCount64() + 150;
            while (GetTickCount64() < until) {  // one after another, so that the card runs at the clock it has in play
                if (pass.Room(1)) pass.Draw(g.queue.Get(), e, k);
                pass.GpuMs();
            }
            pass.WaitIdle(1000);
            std::printf("      %ux%u, %s: %.3f ms for both eyes\n", w, h, name, 2 * pass.GpuMs());
        };
        time("(warming up)", Full(3, Shape::Round));
        time("round light", Full(1, Shape::Round));
        time("round strong", Full(3, Shape::Round));
        time("sides strong", Full(3, Shape::Sides));
        time("floor strong", Full(3, Shape::Floor));
        time("narrow 10", Full(0, Shape::Round, Camera(0, 0, 0), 10));
        Look all = Full(3, Shape::Floor, Camera(0, 0, 0), 10);
        all.blink = 0.85f;
        time("floor strong, narrow 10 and a blink at once", all);
        view::Eye look;
        look.image = t.Get();
        look.tanH = kTanH, look.tanV = kTanV;
        look.look = true;
        double worst = 0;
        for (int i = 0; i < 20; ++i) {
            pass.Draw(g.queue.Get(), look, Look{});
            pass.WaitIdle(1000);
            pass.GpuMs();
            if (i > 4) worst = std::max(worst, pass.LookMs());
        }
        std::printf("      %ux%u, a look at the colours, one eye, four times a second: %.3f ms at most\n", w, h, worst);
    }
}

}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "";
    if (mode == "--gpu") {
        Cost();
        return g_failures ? 1 : 0;
    }
    if (mode == "--png" && argc > 2) {
        const bool back = argc > 5;
        Pictures(argv[2], back ? argv[3] : nullptr, back ? static_cast<UINT>(std::atoi(argv[4])) : 1280u, back ? static_cast<UINT>(std::atoi(argv[5])) : 720u, argc > 6 ? static_cast<float>(std::atof(argv[6])) : 0.0f);
        return g_failures ? 1 : 0;
    }
    Shapes();
    Ground();
    Eyes();
    Moving();
    Tones();
    Narrow();
    Spared();
    Blinking();
    Picture();
    std::printf("%s: %d failure(s)\n", g_failures ? "FAILED" : "ok", g_failures);
    return g_failures ? 1 : 0;
}
