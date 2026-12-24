#pragma once

// Each eye's own temporal inputs (docs/EYE-TEMPORAL.md), the pure parts: where a pixel of an eye's image was in THAT
// eye's last image, from its depth and the two cameras; the sub-pixel jitter and the camera's lens shift that makes it;
// when a history must start again; and the constants of the pass that does it on the GPU (upscale/TemporalPass.h,
// TemporalShaders.h). No Windows, D3D or OpenXR code: tests/temporal_math_selftest.cpp. Pixel() below is the shader in
// C++, line for line; tests/temporal_pass_selftest.cpp holds the shader to it.
//
// The vectors are in the shape AMD's and NVIDIA's upscalers both take: render pixels of the kept part, x right, y down,
// from the pixel to where it was (previous minus current), without the jitter in them; scale 1, 1.
//
// What has a vector here. Everything that stands still in the world is exact: the camera's turn and travel, at the
// pixel's own depth. The game's own AC is drawn round the camera and travels with it, so its arms would get the world's
// vector and be wrong by the AC's whole step; near pixels are therefore tried a second way, as part of the AC (`body`),
// and the way the last image agrees with better is taken. What moves by itself (enemies, shots) has no vector of its
// own: where the last image does not look like this one there, the pixel is marked (the mask), and the upscaler
// leans on the new image.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "upscale/CalmMath.h"
#include "upscale/StereoUpscaleMath.h"
#include "upscale/UpscaleMath.h"

namespace rv::upscale::temporal {

// --- The depth as the game draws it: d = a + b / z (z: metres ahead of the eye) --------------------------------

struct DepthLens {
    float a = 0, b = 0;
    bool Ok() const { return std::isfinite(a) && std::isfinite(b) && b > 1e-4f && b < 1e4f && std::fabs(a) < 0.5f * b; }
};
inline float InvZ(const DepthLens& l, float depth) { return (depth - l.a) / l.b; }
// The near and far planes of a reversed depth (d = 1 at the near one, 0 at the far one). far 0: infinite.
inline void PlanesOf(const DepthLens& l, float* nearM, float* farM) {
    *nearM = l.b / (1.0f - l.a);
    *farM = l.a < -1e-7f ? l.b / -l.a : 0.0f;
}

// --- The jitter ---------------------------------------------------------------------------------------------------

// The game's camera has a lens shift (docs/EYE-TEMPORAL.md "The jitter"): its window moves by shift x (the image's
// HEIGHT) on both axes, right and up. The picture moves the other way. So a picture moved by `j` pixels (right, down):
struct LensShift {
    float x = 0, y = 0;
};
inline LensShift ShiftOf(Jitter j, uint32_t imgH) {
    if (!imgH) return {};
    return {-j.x / static_cast<float>(imgH), j.y / static_cast<float>(imgH)};
}
// What we put into the game's cameras, to tell it from the game's own shift. The game copies its cameras from one another in every frame,
// our shift with them (slot 3 into 1, 1 into 0, and 0 is drawn: docs/CAMERA-PATH.md), so a slot may hold ours though we wrote it into
// another. Taken for the game's own, it was added to a second and a third time (run92: "NOT as asked").
class ShiftBook {
public:
    void Note(LensShift ours, LensShift games) {
        if (Find(ours) < 0) kept_[next_++ % kKept] = {ours, games, true};
    }
    bool Ours(LensShift there) const { return Find(there) >= 0; }
    // The game's own value under what stands there.
    LensShift Games(LensShift there) const {
        const int i = Find(there);
        return i < 0 ? there : kept_[i].games;
    }

private:
    struct Kept {
        LensShift ours, games;
        bool used = false;
    };
    // To the bit: a copy of ours is exact.
    int Find(LensShift s) const {
        for (int i = 0; i < kKept; ++i)
            if (kept_[i].used && kept_[i].ours.x == s.x && kept_[i].ours.y == s.y) return i;
        return -1;
    }
    static constexpr int kKept = 32;  // a jitter's phases, and more
    Kept kept_[kKept];
    unsigned next_ = 0;
};

// Back from the projection drawn (column vectors, row 3 = 0 0 1 0): its [0][2] and [1][2], on an imgW x imgH image.
inline Jitter JitterOf(float p02, float p12, uint32_t imgW, uint32_t imgH) {
    return {p02 * 0.5f * static_cast<float>(imgW), -p12 * 0.5f * static_cast<float>(imgH)};
}
inline bool SameJitter(Jitter a, Jitter b, float px = 0.02f) { return std::fabs(a.x - b.x) <= px && std::fabs(a.y - b.y) <= px; }

// --- One eye's image, as its next one needs it -------------------------------------------------------------------

struct Shot {
    calm::Shot s;       // the camera, the image's angles, the kept part, the format and the time
    Jitter jitter;      // as drawn, in the image's pixels
    DepthLens lens;
    calm::Camera body;  // the AC's own place and turn when it was drawn (not ok: not known)
    uint32_t outW = 0, outH = 0;
    uint64_t frame = 0;  // the game's
};

enum class Reset : int { None = 0, First, NoCamera, Changed, Gap, Jump, NoDepth, Order };
inline constexpr int kResets = 8;
inline const char* ResetName(Reset r) {
    static constexpr const char* kNames[kResets] = {"none", "first", "no camera", "image changed", "gap", "jump", "no depth", "order"};
    const int i = static_cast<int>(r);
    return i >= 0 && i < kResets ? kNames[i] : "?";
}

// Whether `last` (this eye's last image given to the upscaler; nullptr: none) can be the history of `now`.
inline Reset Judge(const Shot* last, const Shot& now) {
    if (!now.lens.Ok()) return Reset::NoDepth;
    const calm::Reset c = calm::Judge(last ? &last->s : nullptr, now.s);
    if (c != calm::Reset::None) return static_cast<Reset>(static_cast<int>(c));
    if (!last->lens.Ok()) return Reset::NoDepth;
    if (last->outW != now.outW || last->outH != now.outH) return Reset::Changed;
    if (last->frame && now.frame && now.frame <= last->frame) return Reset::Order;
    return Reset::None;
}
static_assert(static_cast<int>(calm::Reset::Jump) == static_cast<int>(Reset::Jump), "the first six are the calm pass's");

// --- The pass's constants (upscale/TemporalShaders.h, cbuffer Temporal) --------------------------------------------

inline constexpr uint32_t kHistory = 1u << 0;  // the last image is there
inline constexpr uint32_t kBody = 1u << 1;     // the AC's own rows are there
inline constexpr uint32_t kMask = 1u << 2;     // the mask is asked for

// (x, y, 1, w): x, y a pixel's place in this kept part without its jitter, w = 1 / its distance ahead. The row's
// product, over the third one's, is its place in the last kept part (x, y), without that image's jitter.
struct Rows {
    float x[4] = {1, 0, 0, 0}, y[4] = {0, 1, 0, 0}, z[4] = {0, 0, 1, 0};
};

struct Constants {
    Rows world, body;
    float jitter[2] = {0, 0}, lastJitter[2] = {0, 0};
    float depth[2] = {0, 1}, lastDepth[2] = {0, 1};  // a, 1 / b
    int32_t corner[2] = {0, 0}, size[2] = {0, 0};    // the kept part in the depth's image
    float lastSize[2] = {0, 0};                      // the last kept part
    float toNow[2] = {1, 1};                         // its pixels in this one's (they differ by a pixel at most)
    float bodyW = 0;                                 // 1 / the reach of what may be the AC's own
    uint32_t flags = 0;
    float pad[2] = {0, 0};
};
static_assert(sizeof(Constants) == 176, "eleven rows of four root constants");
inline constexpr uint32_t kConstantCount = sizeof(Constants) / 4;

inline constexpr float kBodyReachM = 12.0f;  // the AC's arms and what they hold, from its eyes

namespace detail {

// `lastCam`: where the last image's camera counts as standing, in this image's world.
inline bool MakeRows(const Shot& now, const Shot& last, const calm::Camera& lastCam, Rows* out) {
    const Tan4 I = TanOf(now.s.image), J = TanOf(last.s.image);
    if (!ValidTan(I) || !ValidTan(J) || !now.s.imgW || !now.s.imgH || !last.s.imgW || !last.s.imgH) return false;
    // A pixel's tangents: across = ax x + bx, up = ay y + by (y goes down, so ay is negative).
    const double ax = (I.r - I.l) / now.s.imgW, ay = -(I.u - I.d) / now.s.imgH;
    const double bx = I.l + now.s.srcX * ax, by = I.u + now.s.srcY * ay;
    const double lx = (J.r - J.l) / last.s.imgW, ly = -(J.u - J.d) / last.s.imgH;
    const double cx = -J.l / lx - last.s.srcX, cy = -J.u / ly - last.s.srcY;
    const double* axes[3] = {lastCam.r, lastCam.u, lastCam.f};
    const double t[3] = {now.s.cam.p[0] - lastCam.p[0], now.s.cam.p[1] - lastCam.p[1], now.s.cam.p[2] - lastCam.p[2]};
    double m[3][4];  // along the last camera's axes: (across, up, 1, w)
    for (int i = 0; i < 3; ++i) {
        m[i][0] = calm::Dot(now.s.cam.r, axes[i]);
        m[i][1] = calm::Dot(now.s.cam.u, axes[i]);
        m[i][2] = calm::Dot(now.s.cam.f, axes[i]);
        m[i][3] = calm::Dot(t, axes[i]);
    }
    auto row = [&](double kAxis, int axis, double kDepth, float to[4]) {
        double v[4];
        for (int k = 0; k < 4; ++k) v[k] = m[axis][k] * kAxis + m[2][k] * kDepth;
        to[0] = static_cast<float>(v[0] * ax);
        to[1] = static_cast<float>(v[1] * ay);
        to[2] = static_cast<float>(v[0] * bx + v[1] * by + v[2]);
        to[3] = static_cast<float>(v[3]);
    };
    row(1.0 / lx, 0, cx, out->x);
    row(1.0 / ly, 1, cy, out->y);
    row(0.0, 2, 1.0, out->z);
    return true;
}

// The last camera carried along with the AC: where it would stand now had it been fixed to the AC.
inline calm::Camera Carried(const calm::Camera& cam, const calm::Camera& was, const calm::Camera& is) {
    calm::Camera o;
    auto turn = [&](const double* v, double* to) {
        const double k[3] = {calm::Dot(v, was.r), calm::Dot(v, was.u), calm::Dot(v, was.f)};
        for (int i = 0; i < 3; ++i) to[i] = k[0] * is.r[i] + k[1] * is.u[i] + k[2] * is.f[i];
    };
    turn(cam.r, o.r);
    turn(cam.u, o.u);
    turn(cam.f, o.f);
    const double d[3] = {cam.p[0] - was.p[0], cam.p[1] - was.p[1], cam.p[2] - was.p[2]};
    turn(d, o.p);
    for (int i = 0; i < 3; ++i) o.p[i] += is.p[i];
    o.ok = true;
    return o;
}

}  // namespace detail

// `last`: this eye's last image, when Judge says None; nullptr: no history this time (the vectors are zero).
inline Constants Make(const Shot& now, const Shot* last, bool mask) {
    Constants c;
    c.jitter[0] = now.jitter.x;
    c.jitter[1] = now.jitter.y;
    if (now.lens.Ok()) {
        c.depth[0] = now.lens.a;
        c.depth[1] = 1.0f / now.lens.b;
    }
    c.corner[0] = static_cast<int32_t>(now.s.srcX);
    c.corner[1] = static_cast<int32_t>(now.s.srcY);
    c.size[0] = static_cast<int32_t>(now.s.srcW);
    c.size[1] = static_cast<int32_t>(now.s.srcH);
    c.bodyW = 1.0f / kBodyReachM;
    if (mask) c.flags |= kMask;
    if (!last || !now.lens.Ok() || !last->lens.Ok() || !last->s.srcW || !last->s.srcH) return c;
    if (!detail::MakeRows(now, *last, last->s.cam, &c.world)) return c;
    c.lastJitter[0] = last->jitter.x;
    c.lastJitter[1] = last->jitter.y;
    c.lastDepth[0] = last->lens.a;
    c.lastDepth[1] = 1.0f / last->lens.b;
    c.lastSize[0] = static_cast<float>(last->s.srcW);
    c.lastSize[1] = static_cast<float>(last->s.srcH);
    c.toNow[0] = static_cast<float>(now.s.srcW) / c.lastSize[0];
    c.toNow[1] = static_cast<float>(now.s.srcH) / c.lastSize[1];
    c.flags |= kHistory;
    if (now.body.ok && last->body.ok &&
        detail::MakeRows(now, *last, detail::Carried(last->s.cam, last->body, now.body), &c.body))
        c.flags |= kBody;
    return c;
}

// --- One pixel, as the shader does it ---------------------------------------------------------------------------

// Where the place (ux, uy) (no jitter) at 1 / distance `w` was. False: behind the last camera.
inline bool Before(const Rows& r, float ux, float uy, float w, float at[2], float* lastW) {
    const float qx = r.x[0] * ux + r.x[1] * uy + r.x[2] + r.x[3] * w, qy = r.y[0] * ux + r.y[1] * uy + r.y[2] + r.y[3] * w,
                qz = r.z[0] * ux + r.z[1] * uy + r.z[2] + r.z[3] * w;
    if (!(qz > 1e-4f)) return false;
    at[0] = qx / qz;
    at[1] = qy / qz;
    *lastW = w / qz;
    return true;
}

struct Result {
    float mv[2] = {0, 0};
    float mask = 0;
    bool body = false;  // taken as part of the AC (tests)
};

inline constexpr float kDepthTol = 0.03f;                       // the same distance, as a share of it
inline constexpr float kFromRatio = 0.45f, kToRatio = 0.85f;    // the 3x3 averages' difference over their contrast
inline constexpr float kFromDiff = 0.02f, kToDiff = 0.06f;      // ... and by itself
inline constexpr float kNoDepthMatch = 0.35f;                   // the choice: what a distance that does not fit costs

inline float Sat(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }

struct Patch {
    float mean[3] = {0, 0, 0};
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
};
template <class Src>
Patch PatchAt(Src&& src, int x, int y) {
    Patch p;
    for (int j = -1; j <= 1; ++j)
        for (int i = -1; i <= 1; ++i) {
            const calm::Rgb c = src(x + i, y + j);
            for (int k = 0; k < 3; ++k) {
                p.mean[k] += c.v[k] / 9.0f;
                p.lo[k] = std::min(p.lo[k], c.v[k]);
                p.hi[k] = std::max(p.hi[k], c.v[k]);
            }
        }
    return p;
}

// How unlike the two places are: x the difference over the contrast, y the difference.
inline void Unlike(const Patch& a, const Patch& b, float* ratio, float* diff) {
    float d = 0, range = 0;
    for (int k = 0; k < 3; ++k) {
        d = std::max(d, std::fabs(a.mean[k] - b.mean[k]));
        range = std::max(range, std::max(a.hi[k], b.hi[k]) - std::min(a.lo[k], b.lo[k]));
    }
    *diff = d;
    *ratio = d / std::max(range, 1.0f / 64.0f);
}

// `depth(x, y)`: the image's, at a pixel of the whole image; `lastDepth(x, y)`, `src(x, y)`, `last(x, y)`: the last kept
// part's depth, this kept part's colour and the last one's (all clamped by the caller).
template <class Depth, class LastDepth, class Src, class Last>
Result Pixel(const Constants& c, int px, int py, Depth&& depth, LastDepth&& lastDepth, Src&& src, Last&& last) {
    Result out;
    if (!(c.flags & kHistory)) return out;
    const float w = std::max((depth(px + c.corner[0], py + c.corner[1]) - c.depth[0]) * c.depth[1], 0.0f);
    const float ux = static_cast<float>(px) + 0.5f - c.jitter[0], uy = static_cast<float>(py) + 0.5f - c.jitter[1];
    const bool tryBody = (c.flags & kBody) && w > c.bodyW;
    const bool look = tryBody || (c.flags & kMask);
    Patch now;
    if (look) now = PatchAt(src, px, py);
    float best = 1e30f, bestRatio = 0, bestDiff = 0;
    bool seen = false;
    for (int way = 0; way < (tryBody ? 2 : 1); ++way) {
        float at[2], lastW = 0;
        if (!Before(way ? c.body : c.world, ux, uy, w, at, &lastW)) continue;
        float cost = 2.0f, ratio = 0, diff = 0;  // outside the last image: nothing to compare with
        const float sx = at[0] + c.lastJitter[0], sy = at[1] + c.lastJitter[1];
        const bool in = sx >= 0.0f && sy >= 0.0f && sx < c.lastSize[0] && sy < c.lastSize[1];
        if (look && in) {
            const int ix = static_cast<int>(sx), iy = static_cast<int>(sy);
            Unlike(now, PatchAt(last, ix, iy), &ratio, &diff);
            float off = 1e30f;
            for (int j = -1; j <= 1; ++j)
                for (int i = -1; i <= 1; ++i)
                    off = std::min(off, std::fabs((lastDepth(ix + i, iy + j) - c.lastDepth[0]) * c.lastDepth[1] - lastW));
            cost = ratio * Sat(diff / kToDiff) + (off > kDepthTol * lastW ? kNoDepthMatch : 0.0f);
        }
        if (seen && cost > best) continue;  // the AC's own wins a tie: it is what is near
        seen = true;
        best = cost;
        bestRatio = ratio;
        bestDiff = diff;
        out.body = way == 1;
        out.mv[0] = at[0] * c.toNow[0] - ux;
        out.mv[1] = at[1] * c.toNow[1] - uy;
    }
    if (c.flags & kMask)
        out.mask = Sat((bestRatio - kFromRatio) / (kToRatio - kFromRatio)) * Sat((bestDiff - kFromDiff) / (kToDiff - kFromDiff));
    return out;
}

}  // namespace rv::upscale::temporal
