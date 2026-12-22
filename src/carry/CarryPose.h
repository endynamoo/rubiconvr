#pragma once

// Holsters, the picture (docs/HOLSTERS.md): a stowed weapon hangs at the AC's hip, flies the last bit into the hand (the
// magnet), and the empty hand opens. Works on the VRIK body's answer (body/VrikFrame.h) right after its solve, once a
// game frame, in the AC's model space: the AC's own travel (229 m/s in a boost) is not in it. Pure: carry_pose_selftest.
//
// - HipRig: the pelvis (the lowest bone both thighs hang from) and the thighs, of any leg type; a tank has no thighs.
// - AtHip: the weapon bone's place at a hip, from the GAME's pose: it goes with the pelvis, never with the head.
// - CarryPoser: how far each weapon is on its way (Update, before the solve: the solver needs to know the empty hands), and
//   the bones (Apply, after it). Nothing jumps: a change of mind starts from where the weapon is shown, and a state that
//   comes late, or stops coming, is moved to at a limited speed.
//
// The weapon hangs by its grip: `the barrel` is +X of the weapon bone, its upper side +Y (the left: -Y), as aim/BarrelAim.h
// has it. A weapon on the wrist (the sword) gets the same place for its wrist, whose +X runs along the forearm.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "aim/BarrelAim.h"
#include "body/VrikFrame.h"
#include "body/VrikSolution.h"
#include "carry/CarryPoseConfig.h"
#include "carry/CarryTypes.h"

namespace rv::carry {

using body::Qs;
using camwrite::V3;
using stereo::Quat;

inline constexpr uint64_t kCarryMs = 500;       // a Carry older than this is nobody's: the weapons go back to the hands
inline constexpr float kOwnSeconds = 0.35f;     // the way when nobody gives one (`show`, or the Carry gone)
inline constexpr float kFastest = 8.0f;         // of the way a second: 1/8 s for the whole of it at least, whatever `way` says
inline constexpr float kTurnSpeed = 1440 * vrik::kRad;  // the weapon's fastest turn on its way
inline constexpr float kMostSpread = 1.2f;      // metres: a leg pushes the weapon out no further than this
inline constexpr float kMostStep = 0.05f;       // seconds: a longer gap counts as this much (a hitch is not a jump)

// ---- The hips ------------------------------------------------------------------------------------------------------

struct HipRig {
    bool ok = false;
    const char* why = "the skeleton is not known yet";  // when not ok (a constant)
    int pelvis = -1;
    std::string pelvisName;
    Quat pelvisRest;
    V3 fwd{0, 0, -1}, up{0, 1, 0}, right{-1, 0, 0};  // the model's own, at rest
    int legs[kSides] = {};                 // thighs on that side: 1, or 2 on four legs, 0 on a tank
    int thigh[kSides][2] = {{-1, -1}, {-1, -1}};
    int knee[kSides] = {-1, -1};           // one leg on that side: its Calf bone
    float half = 1.3f;                     // no thighs: metres from the middle
    int fore[2] = {-1, -1};
    std::vector<uint8_t> below;            // Solution::below
    std::vector<int> weaponTree[2], fingerTree[2];  // parents before children
    std::vector<uint8_t> joint;            // 1: a finger's joint
};

inline HipRig MakeHipRig(const std::vector<std::string>& names, const std::vector<int16_t>& parents, const vrik::BodyRig& rig) {
    using namespace vrik;
    HipRig h;
    if (!rig.Usable() || names.size() != parents.size() || static_cast<size_t>(rig.n) != names.size()) {
        h.why = "the skeleton has no two arms and a head";
        return h;
    }
    h.fwd = UnitOr({rig.front.x, 0, rig.front.z}, h.fwd);
    h.right = Cross(h.up, h.fwd);  // the game's rule (VrikMath.h ModelAxes)
    auto endsWith = [](const std::string& s, const char* tail) {
        const size_t n = std::strlen(tail);
        return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
    };
    const float middle = Dot(rig.restModel[rig.head].t, h.right);
    std::vector<int> thighs;
    for (int i = 0; i < rig.n; ++i) {
        if (!endsWith(names[i], "_Thigh") || names[i].find("Offset") != std::string::npos) continue;
        const int side = Dot(rig.restModel[i].t, h.right) > middle ? 1 : 0;
        if (h.legs[side] >= 2) continue;
        h.thigh[side][h.legs[side]++] = i;
        thighs.push_back(i);
    }
    for (int side = 0; side < kSides; ++side) {
        if (h.legs[side] != 1) continue;
        const std::string& t = names[h.thigh[side][0]];
        const int calf = FindBone(names, t.substr(0, t.size() - 5) + "Calf");
        if (calf >= 0 && IsUnder(parents, calf, h.thigh[side][0])) h.knee[side] = calf;
    }
    if (h.legs[0] && h.legs[1]) {
        for (int b = parents[thighs[0]]; b >= 0 && h.pelvis < 0; b = parents[b])
            if (std::all_of(thighs.begin(), thighs.end(), [&](int t) { return IsUnder(parents, t, b); })) h.pelvis = b;
    } else {
        h.legs[0] = h.legs[1] = 0;  // a side without a leg: not a pair of legs we know
        h.knee[0] = h.knee[1] = -1;
        h.pelvis = FindBone(names, "Pelvis_Rot_XYZ");
        if (h.pelvis < 0) h.pelvis = FindBone(names, "Pelvis");
        const float shoulders = Len(rig.restModel[rig.arm[0].upper].t - rig.restModel[rig.arm[1].upper].t);
        if (shoulders > 1.0f && shoulders < 20.0f) h.half = 0.28f * shoulders;
    }
    if (h.pelvis < 0) {
        h.why = "the skeleton has no pelvis by a name known";
        return h;
    }
    h.pelvisName = names[h.pelvis];
    h.pelvisRest = rig.restModel[h.pelvis].q;
    h.below.assign(static_cast<size_t>(rig.n), 0);
    h.joint.assign(static_cast<size_t>(rig.n), 0);
    for (int side = 0; side < 2; ++side) {
        const ArmBones& a = rig.arm[side];
        h.fore[side] = a.fore;
        for (int b : rig.armTree[side]) {
            if (b != a.fore && IsUnder(parents, b, a.fore)) h.below[b] = static_cast<uint8_t>(1 + side * 2 + (IsUnder(parents, b, a.hand) ? 1 : 0));
            if (a.weapon >= 0 && IsUnder(parents, b, a.weapon)) h.weaponTree[side].push_back(b);
            for (const auto& f : a.finger) {
                if (f[0] >= 0 && IsUnder(parents, b, f[0])) h.fingerTree[side].push_back(b);
                for (int j : f) h.joint[b] |= j == b ? 1 : 0;
            }
        }
    }
    h.why = "";
    h.ok = true;
    return h;
}

// The barrel's frame (x along it, y its upper side) for `hang`'s three angles, from the pelvis' own directions.
inline Quat HangFrame(V3 fwd, V3 up, V3 outward, const float hang[3]) {
    using namespace vrik;
    const float p = hang[0] * kRad, y = hang[1] * kRad, r = hang[2] * kRad;
    const V3 ahead = fwd * std::cos(y) + outward * std::sin(y), aside = outward * std::cos(y) - fwd * std::sin(y);
    const V3 barrel = ahead * std::cos(p) - up * std::sin(p), top = up * std::cos(p) + ahead * std::sin(p);
    const V3 turned = top * std::cos(r) + aside * std::sin(r);
    return FromAxes(barrel, turned, Cross(barrel, turned));
}

struct HipPlace {
    Qs at;        // the barrel's frame at the grip, model space
    V3 outward;   // unit, away from the body on that side
    float pushed = 0;  // metres the leg's spread moved it out
};

inline HipPlace AtHip(const HipRig& h, const std::vector<Qs>& game, int side, const PoseConfig& c) {
    using namespace vrik;
    HipPlace r;
    const Quat turn = QNorm(QMul(game[h.pelvis].q, QConj(h.pelvisRest)));
    const V3 fwd = Rot(turn, h.fwd), up = Rot(turn, h.up);
    r.outward = Rot(turn, h.right) * (side == 0 ? -1.0f : 1.0f);
    V3 joint = game[h.pelvis].t + r.outward * h.half;
    if (h.legs[side] == 1) joint = game[h.thigh[side][0]].t;
    else if (h.legs[side] == 2) joint = (game[h.thigh[side][0]].t + game[h.thigh[side][1]].t) * 0.5f;
    if (h.knee[side] >= 0) r.pushed = std::clamp(Dot(game[h.knee[side]].t - joint, r.outward), 0.0f, kMostSpread) * c.spread;
    const float* o = c.place[side];
    r.at.t = joint + r.outward * (o[0] + r.pushed) + up * o[1] + fwd * o[2];
    r.at.q = HangFrame(fwd, up, r.outward, c.hang[side]);
    return r;
}

// ---- The way ---------------------------------------------------------------------------------------------------------

inline float Ease(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

// `a` of the way from the hand to the hip: a small bow outward, the shorter turn. Short ways bow less.
inline Qs OnTheWay(const Qs& hand, const Qs& hip, float a, V3 outward, float arc) {
    using namespace vrik;
    Qs x = hand;
    const float bow = std::min(arc, 0.25f * Len(hip.t - hand.t)) * std::sin(kPi * std::clamp(a, 0.0f, 1.0f));
    x.t = Lerp(hand.t, hip.t, a) + outward * bow;
    x.q = Nlerp(hand.q, hip.q, a);
    return x;
}

class CarryPoser {
public:
    // Forgets everything: the next Update puts the weapons where they belong at once (after a menu nothing flies).
    void Reset() { *this = CarryPoser{}; }

    // Before the frame's solve. `carry`: the newest one, or null. `now` in seconds, `nowMs` on GetTickCount64's clock.
    void Update(const PoseConfig& c, const Carry* carry, uint64_t nowMs, double now) {
        const bool first = !have_;
        const float dt = first ? 0.0f : static_cast<float>(std::clamp(now - last_, 0.0, static_cast<double>(kMostStep)));
        last_ = now;
        have_ = true;
        dt_ = dt;
        live_ = c.there && carry && (carry->tickMs >= nowMs || nowMs - carry->tickMs <= kCarryMs);
        for (int w = 0; w < kWeapons; ++w) {
            State& s = s_[w];
            Weapon want;  // nobody says anything: in its hand
            float way = -1.0f;
            int source = 0;
            if (c.there && c.show[w]) {
                want.place = Place::Holster;
                want.side = static_cast<uint8_t>(w);
                source = 1;
            } else if (live_) {
                want = carry->weapon[w];
                way = std::isfinite(want.way) ? std::clamp(want.way, 0.0f, 1.0f) : 1.0f;
                source = 2;
            }
            const int hip = want.side < kSides ? want.side : w;
            s.stowing = want.place == Place::Holster;
            if (s.stowing && (first || s.a <= 0)) s.hip = hip;
            if (!s.stowing && first) s.hip = want.from < kSides ? want.from : w;  // on its way out of that hip
            float goal = s.stowing ? 1.0f : 0.0f;
            if (s.stowing && s.hip != hip) {  // from one hip to the other: by the hand
                goal = 0;
                way = -1;
            }
            const int key = 1 + source * 2 + (goal > 0 ? 1 : 0);
            const bool fresh = key != s.key || way < s.way - 1e-3f;  // another way than last frame's
            s.key = key;
            s.way = way;
            s.t = first ? 1.0f : fresh ? 0.0f : std::min(s.t + dt / kOwnSeconds, 1.0f);
            const float t = way >= 0 ? way : s.t;
            // The curve is laid through where the weapon is shown now, wherever `way` stands: a weapon turned back half way
            // (the hands then say 1 - way) goes back along its own path, and one we hear of late starts from its place.
            const float left = 1 - Ease(t);
            if (first) s.from = 1 - goal;
            else if (fresh) s.from = left > 1e-3f ? goal + (s.a - goal) / left : goal;
            const float to = goal + (s.from - goal) * left;
            s.a = std::clamp(first ? to : s.a + std::clamp(to - s.a, -kFastest * dt, kFastest * dt), 0.0f, 1.0f);
            if (t >= 1 && std::fabs(s.a - goal) < 1e-4f) s.a = goal;
            s.shown = false;  // Apply says so again, each frame
            if (!(s.a > 0)) s.seen = false;
        }
    }

    // The hand has no weapon, or is just giving it away: it follows the grip, not the aim ray.
    bool Empty(int hand) const { return hand >= 0 && hand < 2 && s_[hand].stowing; }
    // The weapon is in its hand and has arrived: it may aim and fire.
    bool InHand(int weapon) const { return weapon < 0 || weapon >= kWeapons || (!s_[weapon].stowing && s_[weapon].a <= 0); }
    // 0 in the hand .. 1 at the hip, as shown.
    float Away(int weapon) const { return s_[weapon].a; }
    bool Busy() const { return s_[0].a > 0 || s_[1].a > 0; }
    float Pushed(int weapon) const { return s_[weapon].pushed; }  // metres, by the leg's spread

    // After it: `m` is the whole body in model space with the player's arms in it (the game's own pose when they are not).
    // Moves each weapon that is away and opens its hand's fingers; nothing else. False when it moved nothing.
    bool Apply(const HipRig& h, const vrik::BodyRig& rig, const PoseConfig& c, const vrik::Config& v, const std::vector<Qs>& game,
               std::vector<Qs>* pose) {
        using namespace vrik;
        std::vector<Qs>& m = *pose;
        bool any = false;
        const bool usable = h.ok && m.size() == static_cast<size_t>(rig.n) && game.size() == m.size();
        for (int w = 0; w < kWeapons; ++w) {
            State& s = s_[w];
            s.shown = false;
            if (!usable || !(s.a > 0)) {
                s.seen = false;
                continue;
            }
            const ArmBones& a = rig.arm[w];
            const HipPlace hip = AtHip(h, game, s.hip, c);
            s.pushed = hip.pushed;
            Qs end = hip.at;  // the bone's place there, the barrel's frame turned back into the bone's
            end.q = QNorm(QMul(hip.at.q, QConj(aim::BarrelInBone(v.barrel, v.barrelUp, w))));
            const Qs held = InTheHand(rig, a, game);
            const Qs gun0 = Mul(m[a.hand], held), wrist0 = m[a.wrist];
            Qs gun = OnTheWay(gun0, end, s.a, hip.outward, c.arc), wrist = OnTheWay(wrist0, end, s.a, hip.outward, c.arc);
            if (!s.seen) {
                s.gunTurn = s.a < 1 ? gun0.q : gun.q;
                s.wristTurn = s.a < 1 ? wrist0.q : wrist.q;
                s.seen = true;
            }
            gun.q = s.gunTurn = TurnToward(s.gunTurn, gun.q, kTurnSpeed * dt_);
            wrist.q = s.wristTurn = TurnToward(s.wristTurn, wrist.q, kTurnSpeed * dt_);
            s.gun = gun;
            s.extra = -1;
            s.handThere = Mul(gun, Inverse(held));
            s.wristThere = wrist;
            s.shown = any = true;

            // The skeleton: the weapon bone with all below it, and the bone `carrier` names.
            const Qs was = a.weapon >= 0 ? m[a.weapon] : Qs{};
            for (int b : h.weaponTree[w]) {
                Qs to = Mul(gun, LocalFromModel(was, m[b]));
                to.s = m[b].s;
                m[b] = to;
            }
            const int extra = s.extra = Carrier(h, rig, c, w);
            if (extra >= 0) {
                Qs to = Mul(wrist, LocalFromModel(wrist0, m[extra]));
                to.s = m[extra].s;
                m[extra] = to;
            }
            // The fingers, from how the game closes them toward the rest pose's.
            const float open = c.open * s.a;
            if (open > 0 && !h.fingerTree[w].empty()) {
                scratch_ = m;
                for (int b : h.fingerTree[w]) {
                    const int p = rig.parents[b];
                    Qs l = LocalFromModel(scratch_[p], scratch_[b]);
                    if (h.joint[b]) l.q = Nlerp(l.q, rig.restLocal[b].q, open);
                    m[b] = Mul(m[p], l);
                }
            }
        }
        return any;
    }

    // Into the published answer, for whoever draws the weapons by the bones they hang on (carry/CarryPalette.h).
    // A weapon's place goes into the model array alone, never into the local one: the game often writes only a bone's turn
    // there and leaves its place (run64 [live], body/VrikFrame.h ArmOffsets), so the weapon would hang beside its hand for
    // good once we let go. The model array the game composes anew each frame. Nothing hangs from these bones.
    void Put(const HipRig& h, const vrik::BodyRig& rig, vrik::Solution* out) const {
        std::memset(out->below, 0, sizeof(out->below));
        for (int w = 0; w < kWeapons; ++w) {
            out->away[w] = s_[w].shown ? 1 : 0;
            if (!s_[w].shown) continue;
            out->awayHand[w] = s_[w].handThere;
            out->awayWrist[w] = s_[w].wristThere;
            out->handBone[w] = rig.arm[w].hand;
            out->wristBone[w] = rig.arm[w].wrist;
            out->weaponBone[w] = rig.arm[w].weapon;
            for (int b : h.weaponTree[w]) out->moved[b] &= static_cast<uint8_t>(~vrik::kMovedLocal);
            if (s_[w].extra >= 0) out->moved[s_[w].extra] &= static_cast<uint8_t>(~vrik::kMovedLocal);
        }
        if (!out->away[0] && !out->away[1]) return;
        for (size_t b = 0; b < h.below.size() && b < static_cast<size_t>(vrik::kMostBones); ++b) out->below[b] = h.below[b];
    }

    // The bone `carrier` names, when it may be moved: below that arm's elbow, and the hand does not hang from it. -1: none.
    static int Carrier(const HipRig& h, const vrik::BodyRig& rig, const PoseConfig& c, int w) {
        const int b = c.carrierBone[w];
        if (b < 0 || b >= rig.n || static_cast<size_t>(b) >= h.below.size() || h.below[b] != 1 + w * 2) return -1;
        return vrik::IsUnder(rig.parents, rig.arm[w].hand, b) ? -1 : b;
    }

    // For the log, once a second.
    std::string Text(const HipRig& h) const {
        char t[480];
        std::string s = "carry: ";
        if (!h.ok) return s + "no hips: " + h.why;
        std::snprintf(t, sizeof(t), "the hips hang from %s, thighs L %d R %d%s", h.pelvisName.c_str(), h.legs[0], h.legs[1],
                      live_ ? "" : "; nobody says where the weapons are (no Carry): in the hands unless `show`");
        s += t;
        for (int w = 0; w < kWeapons; ++w) {
            const State& x = s_[w];
            const char* name = w == 0 ? "L" : "R";
            if (!x.shown) std::snprintf(t, sizeof(t), " | %s in its hand%s", name, x.a > 0 ? " (NOT drawn at the hip: no body to put it on)" : "");
            else
                std::snprintf(t, sizeof(t), " | %s %.2f of the way to the %s hip, its grip at (%.2f,%.2f,%.2f), pushed out %.2f m by the leg", name, x.a,
                              x.hip == 0 ? "left" : "right", x.gun.t.x, x.gun.t.y, x.gun.t.z, x.pushed);
            s += t;
        }
        return s;
    }

private:
    struct State {
        bool stowing = false;
        int hip = 0;
        float a = 0;        // shown: 0 in the hand, 1 at the hip
        float from = 0;     // where the present way's curve begins (laid through what is shown: it may lie outside 0..1)
        float t = 0;        // our own clock for a way nobody gives
        float way = 0;      // last frame's (-1: ours)
        int key = 0;        // which way it was
        bool seen = false;  // the two turns are last frame's
        Quat gunTurn, wristTurn;
        bool shown = false;  // the rest is this frame's
        Qs gun, handThere, wristThere;
        int extra = -1;     // the carrier moved along
        float pushed = 0;
    };

    // The weapon bone in its hand: as the game has it, or as at rest when the game keeps it elsewhere (a slash moves it).
    static Qs InTheHand(const vrik::BodyRig& rig, const vrik::ArmBones& a, const std::vector<Qs>& game) {
        Qs x;
        if (a.weapon < 0) return x;
        x = vrik::LocalFromModel(game[a.hand], game[a.weapon]);
        if (vrik::WholeQs(x) && vrik::Len(x.t) <= aim::kWeaponNear) return x;
        x = vrik::LocalFromModel(rig.restModel[a.hand], rig.restModel[a.weapon]);
        if (!(vrik::Len(x.t) <= aim::kWeaponNear)) x.t = {};
        return x;
    }

    bool have_ = false, live_ = false;
    double last_ = 0;
    float dt_ = 0;
    State s_[kWeapons];
    std::vector<Qs> scratch_;
};

}  // namespace rv::carry
