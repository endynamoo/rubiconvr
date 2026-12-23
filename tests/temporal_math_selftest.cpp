// Each eye's own temporal inputs, the pure parts (src/upscale/TemporalMath.h): points of a made-up world put through two
// cameras and compared with what the pass's constants say: a head turn, a step sideways, a boost at 200 m/s, an off-axis
// frustum, a kept part that moves, the AC's own arms, a cut, and the two eyes never mixed. The jitter through the game's own
// lens shift (its projection written out here). Run: build\bin\temporal_math_selftest.exe
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "upscale/TemporalMath.h"

using namespace rv::upscale;
using namespace rv::upscale::temporal;
using rv::stereo::Fov;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
constexpr double kDeg = 3.14159265358979 / 180.0;

struct World {
    float m[16] = {};
};
// A CSCamera world matrix: turned right by `yaw`, up by `pitch`, rolled, at (x, y, z). Rows right, up, forward, position.
World At(double yaw, double pitch, double roll, double x, double y, double z) {
    const double cy = std::cos(yaw * kDeg), sy = std::sin(yaw * kDeg), cp = std::cos(pitch * kDeg), sp = std::sin(pitch * kDeg);
    const double cr = std::cos(roll * kDeg), sr = std::sin(roll * kDeg);
    const double f[3] = {sy * cp, sp, cy * cp}, r0[3] = {cy, 0, -sy}, u0[3] = {-sy * sp, cp, -cy * sp};
    World w;
    for (int i = 0; i < 3; ++i) {
        w.m[i] = static_cast<float>(r0[i] * cr + u0[i] * sr);
        w.m[4 + i] = static_cast<float>(u0[i] * cr - r0[i] * sr);
        w.m[8 + i] = static_cast<float>(f[i]);
    }
    w.m[12] = static_cast<float>(x);
    w.m[13] = static_cast<float>(y);
    w.m[14] = static_cast<float>(z);
    w.m[15] = 1;
    return w;
}
World MovedRight(World w, float s) {
    for (int i = 0; i < 3; ++i) w.m[12 + i] += s * w.m[i];
    return w;
}

constexpr uint32_t kW = 2560, kH = 1440;
const DepthLens kGame{-1.0f / 9999.0f, 10000.0f / 9999.0f};  // near 1, far 10000, as run 70 on measured it

Fov Symmetric(double tanH, double tanV) {
    const float h = static_cast<float>(std::atan(tanH)), v = static_cast<float>(std::atan(tanV));
    return {-h, h, v, -v};
}
EyePlan Kept(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    EyePlan p;
    p.ok = true;
    p.imgW = kW;
    p.imgH = kH;
    p.srcX = x;
    p.srcY = y;
    p.srcW = w;
    p.srcH = h;
    return p;
}
Shot Make1(const World& w, const EyePlan& p, Jitter j, uint64_t frame, const Fov& image = Symmetric(1.6, 0.9)) {
    Shot s;
    s.s = calm::ShotOf(w.m, image, p, 28, frame * 14);
    s.jitter = j;
    s.lens = kGame;
    s.outW = 3151;
    s.outH = 2161;
    s.frame = frame;
    return s;
}

// A point of the world in a shot's kept part, in its pixels, without the jitter; its distance ahead.
bool Project(const Shot& s, const double p[3], double at[2], double* z) {
    const double d[3] = {p[0] - s.s.cam.p[0], p[1] - s.s.cam.p[1], p[2] - s.s.cam.p[2]};
    *z = calm::Dot(d, s.s.cam.f);
    if (!(*z > 0.2)) return false;
    const Tan4 t = TanOf(s.s.image);
    at[0] = (calm::Dot(d, s.s.cam.r) / *z - t.l) / (t.r - t.l) * s.s.imgW - s.s.srcX;
    at[1] = (t.u - calm::Dot(d, s.s.cam.u) / *z) / (t.u - t.d) * s.s.imgH - s.s.srcY;
    return true;
}
void Point(const Shot& s, double x, double y, double z, double out[3]) {
    const Tan4 t = TanOf(s.s.image);
    const double across = t.l + (x + s.s.srcX) * (t.r - t.l) / s.s.imgW, up = t.u - (y + s.s.srcY) * (t.u - t.d) / s.s.imgH;
    for (int i = 0; i < 3; ++i) out[i] = s.s.cam.p[i] + z * (across * s.s.cam.r[i] + up * s.s.cam.u[i] + s.s.cam.f[i]);
}
float DepthOf(double z) { return static_cast<float>(kGame.a + kGame.b / z); }

const calm::Rgb kGrey{{0.4f, 0.4f, 0.4f}};

// The worst error, in pixels, of the vectors over a grid of pixels and distances, against the points themselves.
double WorstError(const Shot& now, const Shot& last, double* longest) {
    const Constants c = Make(now, &last, false);
    double worst = 0;
    *longest = 0;
    int n = 0;
    for (int y = 3; y < static_cast<int>(now.s.srcH); y += 97)
        for (int x = 5; x < static_cast<int>(now.s.srcW); x += 131)
            for (const double z : {1.5, 6.0, 25.0, 180.0, 2500.0, 9990.0}) {
                // The game drew the pixel's middle with the jitter: what it shows sits at the middle less the jitter.
                const double ux = x + 0.5 - now.jitter.x, uy = y + 0.5 - now.jitter.y;
                double p[3], was[2], zWas = 0;
                Point(now, ux, uy, z, p);
                if (!Project(last, p, was, &zWas) || std::fabs(was[0]) > 5000 || std::fabs(was[1]) > 5000) continue;
                const Result r = Pixel(c, x, y, [&](int, int) { return DepthOf(z); }, [](int, int) { return 0.0f; },
                                       [](int, int) { return kGrey; }, [](int, int) { return kGrey; });
                const double sx = static_cast<double>(now.s.srcW) / last.s.srcW, sy = static_cast<double>(now.s.srcH) / last.s.srcH;
                const double wx = was[0] * sx - ux, wy = was[1] * sy - uy;
                worst = std::fmax(worst, std::hypot(r.mv[0] - wx, r.mv[1] - wy) / std::fmax(1.0, std::hypot(wx, wy) * 0.01));
                *longest = std::fmax(*longest, std::hypot(wx, wy));
                ++n;
            }
    return n > 200 ? worst : 1e9;
}

// The projection the game builds (docs/EYE-TEMPORAL.md "The jitter", read from its code): the window's height 2 n tan(fov / 2),
// its width by the aspect, moved right and up by the shifts times the height. Column vectors, row 3 = 0 0 1 0.
void GameProjection(double fovY, double aspect, double n, double shiftX, double shiftY, float* p02, float* p12) {
    const double H = 2 * n * std::tan(fovY / 2), W = aspect * H;
    const double left = -W / 2 + H * shiftX, right = left + W, top = H / 2 + H * shiftY, bottom = top - H;
    *p02 = static_cast<float>(-(right + left) / (right - left));
    *p12 = static_cast<float>(-(top + bottom) / (top - bottom));
}
}  // namespace

int main() {
    // The depth.
    {
        float n = 0, f = 0;
        PlanesOf(kGame, &n, &f);
        Check(std::fabs(n - 1.0f) < 1e-3f && std::fabs(f - 10000.0f) < 20.0f, "the game's depth: near 1 m, far 10 km");
        PlanesOf({0.0f, 0.1f}, &n, &f);
        Check(std::fabs(n - 0.1f) < 1e-6f && f == 0.0f, "an infinite far plane reads as 0");
        Check(std::fabs(1.0f / InvZ(kGame, DepthOf(37.0)) - 37.0f) < 0.01f && DepthLens{}.Ok() == false && kGame.Ok(),
              "a depth gives its distance back; no lens is not one");
    }
    // The jitter: through the game's lens shift and back out of its projection; the whole sequence, evenly spread.
    {
        bool same = true, half = true;
        double sx = 0, sy = 0;
        const int32_t phases = JitterPhaseCount(2082, 3151);
        for (int i = 0; i < phases; ++i) {
            const Jitter j = JitterOffset(i, phases);
            const LensShift s = ShiftOf(j, kH);
            float p02 = 0, p12 = 0;
            GameProjection(1.2, 16.0 / 9.0, 1.0, s.x, s.y, &p02, &p12);
            same &= SameJitter(JitterOf(p02, p12, kW, kH), j, 0.001f);
            const NdcOffset o = ProjectionJitter(j, {kW, kH});
            same &= std::fabs(o.x - p02) < 1e-6f && std::fabs(o.y - p12) < 1e-6f;
            half &= std::fabs(j.x) <= 0.5f && std::fabs(j.y) <= 0.5f;
            sx += j.x;
            sy += j.y;
        }
        Check(phases == 18, "2082 -> 3151 across: 18 phases");
        Check(same, "a jitter through the lens shift comes out of the projection the same, and is AMD's own offset");
        Check(half && std::fabs(sx / phases) < 0.06 && std::fabs(sy / phases) < 0.06, "each within half a pixel, round the middle");
        Check(ShiftOf({0.25f, 0.25f}, 0).x == 0.0f && !SameJitter({0.1f, 0}, {0.15f, 0}), "no image: no shift; 0.05 px is another jitter");
    }
    // Through the game's camera slots: every frame it writes its own shift into slot 3, copies 3 into 1 and 1 into 0, and draws from 0. We
    // write each slot after the game did, or too late for the next copy. One jitter must be in slot 0, never two or three.
    {
        for (const LensShift games : {LensShift{}, LensShift{0.002f, -0.001f}}) {
            ShiftBook book;
            LensShift slot[3];  // 3, 1, 0
            bool once = true, back = true;
            const int32_t phases = JitterPhaseCount(1575, 3151);
            for (int frame = 0; frame < 4 * phases; ++frame) {
                const LensShift want = ShiftOf(JitterOffset(frame, phases), kH);
                const LensShift right{games.x + want.x, games.y + want.y};
                for (int i = 0; i < 3; ++i) {
                    const LensShift ours = i ? slot[i - 1] : LensShift{};  // what we left in the slot before, or are only now writing there
                    slot[i] = i ? ours : games;
                    if (i && frame % 5 == i) slot[i] = games;  // the game copied it before our write had landed
                    const LensShift base = book.Games(slot[i]);
                    slot[i] = {base.x + want.x, base.y + want.y};
                    book.Note(slot[i], base);
                    once &= slot[i].x == right.x && slot[i].y == right.y;
                    back &= book.Ours(slot[i]) && std::fabs(book.Games(slot[i]).x - games.x) < 1e-9f && std::fabs(book.Games(slot[i]).y - games.y) < 1e-9f;
                }
            }
            Check(phases == 32, "1575 -> 3151 across, half the size: 32 phases, as many as the book keeps");
            Check(once, "copied from slot to slot by the game, our shift is there once, on top of the game's own");
            Check(back && !book.Ours(games), "... and the game's own is known under it");
        }
    }
    const EyePlan part = Kept(239, 0, 2082, 1440);
    const Jitter ja{0.31f, -0.22f}, jb{-0.44f, 0.17f};
    double longest = 0;
    // Nothing moved: the vectors are zero, whatever the jitters.
    {
        const World w = At(33, -4, 2, 1204, 88, -5120);
        const double e = WorstError(Make1(w, part, jb, 2), Make1(w, part, ja, 1), &longest);
        std::printf("      still: worst %.4f px\n", e);
        Check(e < 0.02 && longest < 1e-3, "a still camera: no motion, the jitters are not in the vectors");
    }
    struct Case {
        const char* name;
        World last, now;
    } cases[] = {
        {"a head turn of 3 degrees with roll", At(33, -4, 2, 1204, 88, -5120), At(36, -3, 1, 1204, 88, -5120)},
        {"a step sideways of 0.1 m", At(33, -4, 2, 1204, 88, -5120), MovedRight(At(33, -4, 2, 1204, 88, -5120), 0.1f)},
        {"a boost ahead at 200 m/s, 72 images a second", At(10, 0, 0, 300, 20, 300),
         At(10, 0, 0, 300 + 2.78 * std::sin(10 * kDeg), 20, 300 + 2.78 * std::cos(10 * kDeg))},
        {"a boost sideways while turning", At(10, 5, 0, 300, 20, 300), At(12, 4, 0, 302.7, 20.3, 299.4)},
    };
    for (const Case& k : cases) {
        const double e = WorstError(Make1(k.now, part, jb, 2), Make1(k.last, part, ja, 1), &longest);
        char what[160];
        std::snprintf(what, sizeof(what), "%s: every distance's vector within a tenth of a pixel (worst %.3f; the longest %.0f px)", k.name,
                      e, longest);
        Check(e < 0.1 && longest > 1.0, what);
    }
    // An off-axis frustum that changes, and a kept part that moves and grows by a pixel.
    {
        const Fov off{static_cast<float>(-52 * kDeg), static_cast<float>(38 * kDeg), static_cast<float>(41 * kDeg), static_cast<float>(-49 * kDeg)};
        const Fov off2{static_cast<float>(-51 * kDeg), static_cast<float>(39 * kDeg), static_cast<float>(41 * kDeg), static_cast<float>(-48 * kDeg)};
        const World a = At(33, -4, 2, 1204, 88, -5120), b = At(34, -4, 2, 1204.2, 88, -5119);
        double e = WorstError(Make1(b, part, jb, 2, off), Make1(a, part, ja, 1, off2), &longest);
        Check(e < 0.1, "an off-axis frustum, another one for each image");
        e = WorstError(Make1(b, Kept(241, 0, 2083, 1440), jb, 2), Make1(a, Kept(239, 0, 2082, 1440), ja, 1), &longest);
        Check(e < 0.1, "a kept part that moved by two pixels and grew by one");
    }
    // The two eyes: each against its own last image is still; against the other's it is not.
    {
        const World left = At(20, 0, 0, 50, 12, 50), right = MovedRight(left, 0.52f);
        const Shot l1 = Make1(left, part, ja, 1), r1 = Make1(right, part, ja, 1), l2 = Make1(left, part, jb, 2), r2 = Make1(right, part, jb, 2);
        double a = 0, b = 0, mixed = 0;
        WorstError(l2, l1, &a);
        WorstError(r2, r1, &b);
        WorstError(r2, l1, &mixed);
        Check(a < 1e-3 && b < 1e-3 && mixed > 50.0, "each eye against its own last image: still; against the other's: far off");
    }
    // The AC's own arm: the AC boosts and turns, the arm stands still before the eye.
    {
        Shot last = Make1(At(10, 0, 0, 300, 20, 300), part, ja, 1), now = Make1(At(12, 0, 0, 302, 20, 301.9), part, jb, 2);
        last.body = calm::CameraOf(At(10, 0, 0, 300, 10, 300).m);
        now.body = calm::CameraOf(At(12, 0, 0, 302, 10, 301.9).m);
        const Constants c = Make(now, &last, true);
        Check((c.flags & (kHistory | kBody | kMask)) == (kHistory | kBody | kMask), "the AC's place in both images: the second way is there");
        // An arm 3 m off that fills the pixels round (900, 700) in both images, striped; the world behind it a flat grey at 60 m.
        auto arm = [](int x, int y) { return std::abs(x - 900) < 40 && std::abs(y - 700) < 40; };
        auto colour = [&](int x, int y) {
            if (!arm(x, y)) return kGrey;
            const float v = (x / 4) & 1 ? 0.9f : 0.1f;
            return calm::Rgb{{v, v, v}};
        };
        auto depth = [&](int x, int y) { return DepthOf(arm(x, y) ? 3.0 : 60.0); };
        auto whole = [&](int x, int y) { return depth(x - 239, y); };
        const Result on = Pixel(c, 905, 702, whole, depth, colour, colour), off = Pixel(c, 400, 300, whole, depth, colour, colour);
        std::printf("      the arm: %.2f, %.2f px%s, mask %.2f; the world 60 m off: %.1f, %.1f px\n", on.mv[0], on.mv[1],
                    on.body ? " (the AC's way)" : "", on.mask, off.mv[0], off.mv[1]);
        Check(on.body && std::hypot(on.mv[0], on.mv[1]) < 0.6 && on.mask < 0.05f, "the AC's own arm goes with the AC: it stands still in the picture");
        Check(!off.body && std::hypot(off.mv[0], off.mv[1]) > 10.0, "the world behind it moves");
        // Without the AC's place: the world's way, wrong for the arm, and the mask says so where the last image differs.
        last.body = {};
        const Result lost = Pixel(Make(now, &last, true), 905, 702, whole, depth, colour, colour);
        Check(!lost.body && std::hypot(lost.mv[0], lost.mv[1]) > 50.0 && lost.mask > 0.9f, "its place not known: the arm is marked in the mask");
    }
    // What moved by itself is marked; a thin line that comes and goes with the jitter is not.
    {
        const World w = At(0, 0, 0, 0, 10, 0);
        const Constants c = Make(Make1(w, Kept(0, 0, kW, kH), jb, 2), nullptr, true);
        Check(!(c.flags & kHistory), "no last image: no history");
        const Shot last = Make1(w, Kept(0, 0, kW, kH), {}, 1), now = Make1(w, Kept(0, 0, kW, kH), {}, 2);
        const Constants k = Make(now, &last, true);
        auto far1 = [](int, int) { return DepthOf(80.0); };
        const calm::Rgb red{{0.8f, 0.2f, 0.1f}}, dark{{0.05f, 0.05f, 0.05f}};
        const Result moved = Pixel(k, 500, 500, far1, far1, [&](int, int) { return red; }, [&](int, int) { return kGrey; });
        const Result still = Pixel(k, 500, 500, far1, far1, [&](int, int) { return red; }, [&](int, int) { return red; });
        const Result line = Pixel(k, 500, 500, far1, far1, [&](int x, int) { return x == 501 ? red : dark; }, [&](int, int) { return dark; });
        Check(moved.mask > 0.95f && still.mask == 0.0f, "another colour there last time: marked; the same: not");
        Check(line.mask == 0.0f, "a line one pixel wide that was not in the last image: not marked");
        const Constants bare = Make(now, &last, false);
        const Result none = Pixel(bare, 500, 500, far1, far1, [&](int, int) { return red; }, [&](int, int) { return kGrey; });
        Check(none.mask == 0.0f, "the mask not asked for: none");
    }
    // When a history starts again.
    {
        const World w = At(0, 0, 0, 0, 10, 0);
        const Shot a = Make1(w, part, ja, 10);
        Shot b = Make1(w, part, jb, 11);
        Check(Judge(&a, b) == Reset::None && Judge(nullptr, b) == Reset::First, "the next image goes on; the first starts");
        Shot x = Make1(At(0, 0, 0, 0, 10, 26), part, jb, 11);
        Check(Judge(&a, x) == Reset::Jump, "26 m in one image: a cut");
        x = Make1(At(75, 0, 0, 0, 10, 0), part, jb, 11);
        Check(Judge(&a, x) == Reset::Jump, "75 degrees in one image: a cut");
        x = Make1(At(0, 0, 0, 0, 10, 2.78), part, jb, 11);
        Check(Judge(&a, x) == Reset::None, "200 m/s is not a cut");
        x = Make1(w, part, jb, 40);
        Check(Judge(&a, x) == Reset::Gap, "a quarter of a second without an image: a gap");
        x = b;
        x.lens = {};
        Check(Judge(&a, x) == Reset::NoDepth && Judge(&x, b) == Reset::NoDepth, "no depth on either side: no history");
        x = b;
        x.outW = 3200;
        Check(Judge(&a, x) == Reset::Changed, "another output size");
        x = b;
        x.frame = 10;
        Check(Judge(&a, x) == Reset::Order, "the same game frame again is not its own history");
        x = b;
        x.s.cam.ok = false;
        Check(Judge(&a, x) == Reset::NoCamera, "no camera");
        Check(std::string(ResetName(Reset::Order)) == "order", "the names");
    }
    std::printf(g_failures ? "FAILED (%d failure(s))\n" : "all ok\n", g_failures);
    return g_failures ? 1 : 0;
}
