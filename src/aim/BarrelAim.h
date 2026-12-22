#pragma once

// The gun points where the controller points (docs/HAND-RAY.md): the maths between the controller's aim pose, the
// barrel in the AC's hand, the wrist that must carry it, and the ray in the game's world. Pure (no Windows, OpenXR
// or game code): hand_ray_selftest.
//
// - The barrel in the weapon bone's own frame is +X, its upper side +Y in the right hand and -Y in the left (the
//   left arm is the right one mirrored in its bones' Y). From run51's log and video: while the game itself fires
//   the right gun at its reticle, R_Hand's +X points 0 to 5 degrees off the model's front and the forearm 0 to 11
//   degrees off the barrel; the weapon bone sits in the hand unturned in every line of the log.
// - The controller's aim ray is OpenXR's aim pose: -Z ahead, +Y up (the specification's "Standard pose
//   identifiers"), the same on every controller profile.
// - The steadiness is the One-Euro filter: G. Casiez, N. Roussel, D. Vogel, "1 EUR Filter: A Simple Speed-based
//   Low-pass Filter for Noisy Input in Interactive Systems", CHI 2012 (the published formulas, written here for a
//   rotation): still, it is a low-pass at `cutoff` Hz; the faster the hand turns, the higher the cutoff.

#include <algorithm>
#include <cmath>

#include "body/VrikMath.h"

namespace rv::aim {

using camwrite::V3;
using stereo::Quat;

inline constexpr float kWeaponNear = 2.0f;  // metres: a weapon bone further from its hand is not in it (it sits 0.64 m
                                            // from it; run51 had it 4.5 m away three times)
inline constexpr float kWristSoftDeg = 20;  // the wrist eases over this much before its limit
inline constexpr float kRateHz = 2.0f;      // the filter's own smoothing of the hand's speed
inline constexpr float kSnapDeg = 45;       // further behind than this: a recentre, not a movement

// ---- The barrel in the weapon bone -------------------------------------------------------------------------------

// An axis by number: +-1 x, +-2 y, +-3 z.
inline V3 Axis(int a) {
    const float s = a < 0 ? -1.0f : 1.0f;
    const int i = a < 0 ? -a : a;
    return {i == 1 ? s : 0.0f, i == 2 ? s : 0.0f, i == 3 ? s : 0.0f};
}

// The rotation from the barrel's frame (x along the barrel, y its upper side, z = x cross y) into the weapon bone's,
// for the RIGHT hand's two axes; the left hand's are the same with their Y turned round. Identity when the two axes
// are not two different ones.
inline Quat BarrelInBone(int barrel, int up, int side) {
    if (std::abs(barrel) == std::abs(up)) return {};
    V3 b = Axis(barrel), u = Axis(up);
    if (side == 0) {
        b.y = -b.y;
        u.y = -u.y;
    }
    return vrik::FromAxes(b, u, vrik::Cross(b, u));
}

// ---- The controller's aim ------------------------------------------------------------------------------------------

// The barrel's frame the player asks for, in the view base's frame (camwrite::InStartFrame: x right, y up, z ahead),
// from the controller's aim pose in LOCAL. `offsetDeg`: pitch (up), yaw (to the right) and roll (clockwise as the
// player sees it), about the controller's own axes, the same for both hands.
inline Quat AskedBarrel(const stereo::Pose& ref, const stereo::Pose& aim, const float offsetDeg[3]) {
    using namespace vrik;
    const Quat q = QMul(QNorm(aim.q), QMul(AxisAngle({0, 1, 0}, -offsetDeg[1] * kRad),
                                           QMul(AxisAngle({1, 0, 0}, offsetDeg[0] * kRad), AxisAngle({0, 0, 1}, -offsetDeg[2] * kRad))));
    const V3 b = camwrite::InStartFrame(ref, stereo::Rotate(q, {0, 0, -1}));
    const V3 u = camwrite::InStartFrame(ref, stereo::Rotate(q, {0, 1, 0}));
    return FromAxes(b, u, Cross(b, u));
}

// That frame in the model's space (vrik::BaseToModel, which may mirror: so its two directions, not the quaternion),
// then through `lean`: the part of the body's rotation that is not its yaw, undone.
inline Quat BarrelToModel(Quat asked, const vrik::MapSettings& map, Quat lean) {
    const V3 b = vrik::Rot(lean, vrik::BaseToModel(vrik::Rot(asked, {1, 0, 0}), map));
    const V3 u = vrik::Rot(lean, vrik::BaseToModel(vrik::Rot(asked, {0, 1, 0}), map));
    return vrik::FromAxes(b, u, vrik::Cross(b, u));
}

// ---- Steady ------------------------------------------------------------------------------------------------------------

// The One-Euro filter on a rotation. `cutoffHz` 0: none. `beta`: Hz of cutoff for each degree per second.
// What it costs: a hand turning steadily at v deg/s is followed 1 / (2 pi (cutoff + beta v)) seconds late, so never
// more than 1 / (2 pi beta) degrees behind, however fast (LagMs, LagDeg).
struct SteadyTurn {
    bool have = false;
    Quat q, raw;
    V3 rate;  // the turn's speed, a rotation vector a second (radians), smoothed

    void Reset() { *this = SteadyTurn{}; }
    static float Share(float hz, float dt) {
        const float tau = 1.0f / (2 * vrik::kPi * hz);
        return 1.0f / (1.0f + tau / dt);
    }
    Quat Step(Quat in, float dt, float cutoffHz, float beta) {
        using namespace vrik;
        if (!(cutoffHz > 0) || !have || dt > 0.25f || QAngle(q, in) > kSnapDeg * kRad) {
            *this = SteadyTurn{};
            have = true;
            q = raw = in;
            return q;
        }
        if (!(dt > 1e-5f)) return q;
        Quat d = QMul(in, QConj(raw));
        if (d.w < 0) d = {-d.x, -d.y, -d.z, -d.w};
        const V3 v{d.x, d.y, d.z};
        const float s = Len(v);
        const V3 now = s > 1e-7f ? v * (2.0f * std::atan2(s, d.w) / (s * dt)) : V3{};
        rate = Lerp(rate, now, Share(kRateHz, dt));
        raw = in;
        q = Nlerp(q, in, Share(cutoffHz + beta * Len(rate) / kRad, dt));
        return q;
    }
};
inline float LagMs(float degPerSecond, float cutoffHz, float beta) {
    return cutoffHz > 0 ? 1000.0f / (2 * vrik::kPi * (cutoffHz + beta * degPerSecond)) : 0.0f;
}
inline float LagDeg(float degPerSecond, float cutoffHz, float beta) { return degPerSecond * LagMs(degPerSecond, cutoffHz, beta) / 1000.0f; }

// ---- The wrist ------------------------------------------------------------------------------------------------------------

struct WristBend {
    Quat turn;           // what brings the hand inside the limit (identity when it is)
    float askedDeg = 0;  // the angle between the forearm and the barrel asked for
    float deg = 0;       // ... and allowed
};

// The hand held within `limitDeg` of the forearm's line: untouched up to kWristSoftDeg short of it, then ever closer
// to it and never there, always in the plane the player bends it in. `barrel` and `fore`: unit, the same space.
inline WristBend LimitBend(V3 barrel, V3 fore, float limitDeg) {
    using namespace vrik;
    WristBend b;
    b.askedDeg = b.deg = AngleBetween(fore, barrel) / kRad;
    if (limitDeg >= 179.9f) return b;
    b.deg = SoftReach(b.askedDeg, limitDeg, std::min(kWristSoftDeg, limitDeg * 0.5f));
    if (!(b.askedDeg - b.deg > 1e-3f)) return b;
    V3 axis = Cross(fore, barrel);
    if (!Unit(&axis)) axis = AnyPerpendicular(fore);
    b.turn = AxisAngle(axis, (b.deg - b.askedDeg) * kRad);
    return b;
}

// How much of the hand's turn is about the forearm's own line. The AC's wrist is two joints in one place: the Wrist
// bone rolls about the forearm (the game only ever rolls it, run51), the Hand bone bends. `hand`: the hand's rotation;
// `straight`: the hand at rest on this forearm; `barrelInHand`: the barrel in the hand's frame; `fore`: unit. The
// roll is measured from the rest hand with its barrel laid along the forearm, so it has no answer only for a barrel
// that points straight back at the elbow, which the limit above keeps away.
inline Quat WristRoll(Quat hand, Quat straight, V3 barrelInHand, V3 fore) {
    using namespace vrik;
    const Quat along = QMul(Arc(UnitOr(Rot(straight, barrelInHand), fore), fore), straight);
    const Quat d = QMul(hand, QConj(along));
    const float t = d.x * fore.x + d.y * fore.y + d.z * fore.z;
    if (!(t * t + d.w * d.w > 1e-6f)) return {};
    return QNorm({fore.x * t, fore.y * t, fore.z * t, d.w});
}

// The elbow goes behind the gun, as a person's does: the elbow's direction `elbow` (unit, across `reach`), turned about
// the reach toward the side that lays the forearm along the barrel, the more the further the wrist would have to bend
// with `elbow` as it is (`fore`: the forearm then; not at all up to kElbowFromDeg, all the way at kElbowToDeg), times
// `share` (0..1). All unit, the same space. `way`: the sense of the last turn, the caller's to keep: about half way round
// from the better side the elbow goes on the way it went, it does not dither between the two.
inline constexpr float kElbowFromDeg = 30, kElbowToDeg = 75;
inline V3 ElbowBehindGun(V3 elbow, V3 reach, V3 barrel, V3 fore, float share, float* way) {
    using namespace vrik;
    auto smooth = [](float v, float from, float to) {
        const float t = std::clamp((v - from) / (to - from), 0.0f, 1.0f);
        return t * t * (3 - 2 * t);
    };
    V3 best = (barrel - reach * Dot(barrel, reach)) * -1.0f;
    const float across = Len(best);  // a barrel along the reach leaves the elbow no better side
    const float k = share * smooth(AngleBetween(fore, barrel) / kRad, kElbowFromDeg, kElbowToDeg) * smooth(across, 0.1f, 0.4f);
    if (!(k > 1e-4f) || !Unit(&best)) {
        *way = 0;
        return elbow;
    }
    float a = std::atan2(Dot(Cross(elbow, best), reach), Dot(elbow, best));
    if (std::fabs(a) > 150 * kRad && *way * a < 0) a += *way > 0 ? 2 * kPi : -2 * kPi;
    *way = a > 0 ? 1.0f : -1.0f;
    return Rot(AxisAngle(reach, k * a), elbow);
}

// ---- The ray ------------------------------------------------------------------------------------------------------------------

// The muzzle from the weapon bone: `muzzle` metres ahead along the barrel, up its upper side, and to its right.
// `barrel`: the barrel's frame (x along, y up) in the space `bone` is in.
inline V3 MuzzleAt(V3 bone, Quat barrel, const float muzzle[3]) {
    const V3 ahead = vrik::Rot(barrel, {1, 0, 0}), up = vrik::Rot(barrel, {0, 1, 0});
    return bone + ahead * muzzle[0] + up * muzzle[1] + vrik::Cross(up, ahead) * muzzle[2];  // the game's rule: right = up x ahead
}

// Where the bullet is made: on the barrel's own line, but further back than its end, inside the gun. The game draws a shot
// back to its own side of a wall the barrel is poked through (+0x735050, +0x14ABC50); a shot that takes our matrix is not
// checked. So it starts where the hand is: a wall or an enemy between the hand and the muzzle is hit, not passed.
// `ahead`: the muzzle's distance from the weapon bone, `start`: the shot's (never past the muzzle). `dir`: unit.
inline V3 ShotStart(V3 muzzle, V3 dir, float ahead, float start) {
    return muzzle - dir * std::max(0.0f, ahead - start);
}

}  // namespace rv::aim
