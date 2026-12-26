#pragma once
// Comfort, the anchors (docs/COMFORT.md "What stands still with you"): when each of them is seen and how clearly, where the seat is, the light that falls
// into the cockpit, and the numbers of one eye for the shader. Pure (no Windows, D3D or game code): comfort_anchors_selftest.
//
// THE SEAT is a place in the pilot's room (OpenXR's LOCAL space, xr/StereoMath.h), and an eye's picture is drawn from a pose in the same space, the one the
// headset is told with that picture (xr/AerTag.h Tag::view). So what is fixed to the seat needs nothing of the game: no speed of the AC, no turn of it, no
// late frame can move it. The view's base turns with the AC and the seat with the base (body/BodyLock.h); the room under both stays the room.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "comfort/AnchorsShape.h"
#include "comfort/ComfortTypes.h"
#include "xr/StereoMath.h"

namespace rv::comfort::anchors {

inline constexpr float kFade = 0.3f;          // seconds from nothing to all of it
inline constexpr float kAlwaysAtRest = 0.6f;  // `always`: how clearly while nothing moves
inline constexpr uint64_t kOldMs = 250;       // a Motion older than this says nothing

// How clearly each of them is seen, 0..1.
struct Levels {
    float cockpit = 0, crosses = 0, horizon = 0, visor = 0;
    bool Any() const { return cockpit > 0 || crosses > 0 || horizon > 0 || visor > 0; }
};

// `play`: the head camera is at the AC's eyes, and the game does not stand still (its pause menu).
inline Levels Wanted(const Config& c, bool play, const Motion* m, uint64_t nowMs) {
    Levels l;
    if (!c.on || !play || (m && m->frame && !m->play)) return l;
    float amount = m && nowMs - m->tickMs <= kOldMs && std::isfinite(m->amount) ? std::clamp(m->amount, 0.0f, 1.0f) : 0.0f;
    const float light = std::isfinite(c.aroundLight) ? std::clamp(c.aroundLight, 0.0f, 1.0f) : 0.5f;
    const float around = light + (1 - light) * amount;
    if (c.around == Around::Cockpit) l.cockpit = around;
    if (c.around == Around::Visor) l.visor = around;
    auto when = [&](int word) { return word >= 2 ? kAlwaysAtRest + (1 - kAlwaysAtRest) * amount : word == 1 ? amount : 0.0f; };
    l.crosses = when(c.crosses);
    l.horizon = when(c.horizon);
    return l;
}

// ---- The seat ----------------------------------------------------------------------------------------------------------------

inline stereo::Vec3 Of(V3 v) { return {v.x, v.y, -v.z}; }  // the seat's axes (z ahead) and OpenXR's (z back)
inline V3 Of(stereo::Vec3 v) { return {v.x, v.y, -v.z}; }

inline float YawOf(const stereo::Quat& q) {  // radians about up, OpenXR's: to the left is positive
    return 2 * std::atan2(q.y, q.w);
}
inline stereo::Pose Upright(const stereo::Pose& p) {
    const float n = std::sqrt(p.q.y * p.q.y + p.q.w * p.q.w);
    return {n > 1e-4f ? stereo::Quat{0, p.q.y / n, 0, p.q.w / n} : stereo::Quat{}, p.p};
}

// Where the pilot sits. Taken with the view's own reference (a mission's start, a recentre). Someone who then sits down elsewhere, or stands up, or turns the
// chair round, would have a strut before the nose for good: when the head has been out of the seat for a while, everything goes out, the seat is taken
// anew, and everything comes back. Nothing is ever seen to move.
class Seat {
public:
    static constexpr float kAside = 0.42f, kUp = 0.28f;  // metres the head may be off for good ...
    static constexpr float kTurned = 75.0f * kDeg;       // ... or turned
    static constexpr float kWait = 2.5f;                 // seconds

    // `reference`: the view's, and its number; `head`: between the eyes. Both in LOCAL, the pilot's metres.
    void Step(const stereo::Pose& reference, uint32_t generation, const stereo::Pose& head, float dt) {
        if (!have_ || generation != generation_) {
            have_ = true;
            generation_ = generation;
            at_ = Upright(reference);
            out_ = 0;
            there_ = 0;  // comes up softly in its new place
            moving_ = false;
            return;
        }
        const V3 off = Of(stereo::ToLocal(at_, head.p));
        const float turned = std::fabs(std::remainder(YawOf(Upright(head).q) - YawOf(at_.q), 6.28318531f));
        const bool out = std::hypot(off.x, off.z) > kAside || std::fabs(off.y) > kUp || turned > kTurned;
        out_ = out ? out_ + dt : 0;
        if (out_ > kWait) moving_ = true;
        there_ = std::clamp(there_ + (moving_ ? -dt : dt) / kFade, 0.0f, 1.0f);
        if (moving_ && there_ <= 0) {
            at_ = Upright(head);
            moving_ = false;
            out_ = 0;
        }
    }
    const stereo::Pose& At() const { return at_; }
    float There() const { return there_; }
    bool Have() const { return have_; }

private:
    stereo::Pose at_;
    uint32_t generation_ = 0;
    bool have_ = false, moving_ = false;
    float out_ = 0, there_ = 0;
};

// ---- What a frame shows ------------------------------------------------------------------------------------------------------

struct FrameIn {
    double at = 0;  // seconds, any steady clock
    uint64_t nowMs = 0;
    bool play = false, still = false;
    Config config;
    bool haveMotion = false;
    Motion motion;
    stereo::Pose reference, head;
    uint32_t generation = 0;
};

class Flow {
public:
    // Once a frame, before its first eye.
    Levels Step(const FrameIn& in) {
        const float dt = last_ > 0 ? static_cast<float>(std::clamp(in.at - last_, 0.0, 0.1)) : 0.0f;
        last_ = in.at;
        if (!in.play) {  // a menu, a scene, the end of a sortie: at once
            now_ = {};
            return {};
        }
        seat_.Step(in.reference, in.generation, in.head, dt);
        const Levels to = Wanted(in.config, !in.still, in.haveMotion ? &in.motion : nullptr, in.nowMs);
        auto go = [&](float* v, float want) { *v += std::clamp(want - *v, -dt / kFade, dt / kFade); };
        go(&now_.cockpit, to.cockpit);
        go(&now_.crosses, to.crosses);
        go(&now_.horizon, to.horizon);
        go(&now_.visor, to.visor);
        const float t = seat_.There(), there = t * t * (3 - 2 * t);
        return {now_.cockpit * there, now_.crosses * there, now_.horizon * there, now_.visor};
    }
    const Seat& Where() const { return seat_; }

private:
    double last_ = 0;
    Levels now_;
    Seat seat_;
};

// ---- The light that comes in ---------------------------------------------------------------------------------------------------

// Small pieces of the left eye's finished picture, spread over it: what stands round the cockpit lights it.
inline constexpr int kPatches = 12, kPatchSide = 8;
inline void PatchAt(int i, float* x, float* y) {  // -1..1, right and up
    static constexpr float kX[4] = {-0.78f, -0.28f, 0.28f, 0.78f}, kY[3] = {-0.62f, 0.02f, 0.66f};
    *x = kX[i % 4];
    *y = kY[i / 4];
}

// For each colour: from where (x, y, z in the seat) and evenly (w). Linear light, the display's white is 1.
struct Daylight {
    float rgb[3][4] = {{0.0f, 0.02f, 0.05f, 0.05f}, {0.0f, 0.02f, 0.05f, 0.053f}, {0.0f, 0.02f, 0.05f, 0.06f}};
};
// What is behind the pilot is not in the picture: taken for a good third of what is before.
inline Daylight LightFrom(const V3* way, const V3* colour, int n) {
    Daylight l;
    if (n <= 0) return l;
    for (int c = 0; c < 3; ++c) {
        auto of = [&](int i) { return c == 0 ? colour[i].x : c == 1 ? colour[i].y : colour[i].z; };
        float mean = 0;
        V3 sum;
        for (int i = 0; i < n; ++i) {
            mean += of(i) / static_cast<float>(n);
            sum = sum + way[i] * (of(i) / static_cast<float>(n));
        }
        V3 middle;
        for (int i = 0; i < n; ++i) middle = middle + way[i] * (1 / static_cast<float>(n));
        sum = (sum - middle * (0.35f * mean)) * 0.5f;  // with the mirrored ones behind
        l.rgb[c][0] = 1.9f * sum.x;
        l.rgb[c][1] = 1.9f * sum.y;
        l.rgb[c][2] = 1.9f * sum.z;
        l.rgb[c][3] = 0.675f * mean;
    }
    return l;
}
inline void Ease(Daylight* now, const Daylight& to, float k) {
    for (int c = 0; c < 3; ++c)
        for (int i = 0; i < 4; ++i) now->rgb[c][i] += (to.rgb[c][i] - now->rgb[c][i]) * k;
}
inline float FromDisplay(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }

// ---- One eye's numbers -----------------------------------------------------------------------------------------------------------

// The shader's constants (comfort/AnchorsShaders.h, cbuffer Eye).
struct EyeNumbers {
    float toView[3][4] = {};  // the seat's point to the eye's axes (right, up, ahead), the pilot's metres
    float lens[4] = {};       // P00, P11, 2 / width, 2 / height
    float depth[4] = {};      // the scene's: d = a + b / z, z in the pilot's metres; 1: look at it; 1: the target encodes by itself
    float pixel[4] = {};      // the depth's pixels to one of the picture's; zw: its last pixel
    float eye[4] = {};        // the eye in the seat; w: from it to the middle between both, along its right axis
    float show[4] = {};       // cockpit, crosses, horizon, visor
    float sky[3][4] = {};
    float sun[4] = {};        // from where most of the light comes; w: how much more than from elsewhere, 0..1
    float visor[4] = {};      // its opening: tangents to a side, up, down; w: a hairline's width in pixels
    float gleam[4] = {};      // what the sun's side throws back from an edge
};
static_assert(sizeof(EyeNumbers) == 224);

// An eye in the room: its picture's pose (the right eye's: the left's, `shift` further along its right axis, as native stereo moves the game's camera), the
// lens, and how many of the game's metres are one of the pilot's (camwrite::EyeScale: 1 unless the world's size was changed).
struct EyeIn {
    stereo::Pose left;
    float shift = 0, apart = 0;  // this eye's, and the right one's: the game's metres
    float p00 = 1, p11 = 1;
    float scale = 1;
};

// The seat as the eye's picture has it: `reference` is where the view's movements are counted from, and with a scale they are longer there.
inline void Place(const EyeIn& e, const stereo::Pose& seat, const stereo::Pose& reference, EyeNumbers* k) {
    const float s = e.scale > 0.01f && std::isfinite(e.scale) ? e.scale : 1.0f;
    const stereo::Vec3 at = stereo::Add(reference.p, stereo::Scale(stereo::Sub(seat.p, reference.p), s));
    const stereo::Quat back = stereo::Conjugate(e.left.q);
    const V3 axes[3] = {Of(stereo::Rotate(back, stereo::Rotate(seat.q, {1, 0, 0}))), Of(stereo::Rotate(back, stereo::Rotate(seat.q, {0, 1, 0}))),
                        Of(stereo::Rotate(back, stereo::Rotate(seat.q, {0, 0, -1})))};
    V3 place = Of(stereo::Rotate(back, stereo::Sub(at, e.left.p)));
    place.x -= e.shift;
    place = place * (1 / s);
    for (int c = 0; c < 3; ++c) {
        k->toView[0][c] = axes[c].x;
        k->toView[1][c] = axes[c].y;
        k->toView[2][c] = axes[c].z;
        k->eye[c] = -Dot(axes[c], place);
    }
    k->toView[0][3] = place.x;
    k->toView[1][3] = place.y;
    k->toView[2][3] = place.z;
    k->eye[3] = (0.5f * e.apart - e.shift) / s;
    k->lens[0] = e.p00;
    k->lens[1] = e.p11;
}
inline V3 InEye(const EyeNumbers& k, V3 p) {
    auto row = [&](int i) { return k.toView[i][0] * p.x + k.toView[i][1] * p.y + k.toView[i][2] * p.z + k.toView[i][3]; };
    return {row(0), row(1), row(2)};
}

inline void PutLight(const Daylight& d, EyeNumbers* k) {
    for (int c = 0; c < 3; ++c)
        for (int i = 0; i < 4; ++i) k->sky[c][i] = d.rgb[c][i];
    auto grey = [&](int i) { return 0.25f * d.rgb[0][i] + 0.6f * d.rgb[1][i] + 0.15f * d.rgb[2][i]; };
    const V3 from{grey(0), grey(1), grey(2)};
    const float much = Len(from);
    const V3 to = much > 1e-5f ? from * (1 / much) : V3{0, 0.4f, 0.9f};
    k->sun[0] = to.x;
    k->sun[1] = to.y;
    k->sun[2] = to.z;
    k->sun[3] = std::clamp(much / std::max(grey(3), 1e-4f), 0.0f, 1.0f);
    for (int c = 0; c < 3; ++c) k->gleam[c] = std::max(0.0f, d.rgb[c][0] * to.x + d.rgb[c][1] * to.y + d.rgb[c][2] * to.z + d.rgb[c][3]) * k->sun[3];
}

}  // namespace rv::comfort::anchors
