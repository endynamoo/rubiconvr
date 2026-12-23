#pragma once

// Holsters, the picture (docs/HOLSTERS.md): a stowed weapon hangs on the AC's back behind that shoulder, flies the last bit
// into the hand (the magnet), and the empty hand opens. Works on the VRIK body's answer (body/VrikFrame.h) right after its
// solve, once a game frame, in the AC's model space: the AC's own travel (229 m/s in a boost) is not in it. Pure:
// carry_pose_selftest.
//
// - BackRig: the chest and where the shoulders are on it, of any AC: the legs do not matter.
// - AtBack: the weapon bone's place there. It hangs from the CHEST as it is drawn, turned with the player's own torso, never
//   from the clavicle: that one goes along with an arm that reaches.
// - CarryPoser: how far each weapon is on its way (Update, before the solve: the solver needs to know the empty hands), and
//   the bones (Apply, after it). Nothing jumps: a change of mind starts from where the weapon is shown, and a state that
//   comes late, or stops coming, is moved to at a limited speed.
//
// A weapon longer than the height it hangs at leans further back (LeanOffGround), and never comes nearer to the ground than `ground`
// says: a tank's shoulders are 3 m lower than those over two legs.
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
#include "carry/WeaponSize.h"

namespace rv::carry {

using body::Qs;
using camwrite::V3;
using stereo::Quat;

inline constexpr uint64_t kCarryMs = 500;       // a Carry older than this is nobody's: the weapons go back to the hands
inline constexpr float kOwnSeconds = 0.35f;     // the way when nobody gives one (`show`, or the Carry gone)
inline constexpr float kFastest = 8.0f;         // of the way a second: 1/8 s for the whole of it at least, whatever `way` says
inline constexpr float kTurnSpeed = 1440 * vrik::kRad;  // the weapon's fastest turn on its way
inline constexpr float kLeanSpeed = 240 * vrik::kRad;   // how fast a hanging weapon leans further back, or less (the legs crouch)
inline constexpr float kClearFrom = 0.4f;       // of the way: from here on a weapon on its way is over the ground in full
inline constexpr float kPast = 0.5f;            // metres: the way passes the shoulder no further inside it than this
inline constexpr float kAhead = 1.0f;           // metres ahead of the shoulder from which on the way goes over it in full
inline constexpr float kMostStep = 0.05f;       // seconds: a longer gap counts as this much (a hitch is not a jump)

// ---- The back ------------------------------------------------------------------------------------------------------

struct BackRig {
    bool ok = false;
    const char* why = "the skeleton is not known yet";  // when not ok (a constant)
    int chest = -1;                        // the bone the shoulders hang from
    std::string chestName;
    Quat chestRest;
    V3 fwd{0, 0, -1}, up{0, 1, 0}, right{-1, 0, 0};  // the model's own, at rest
    V3 shoulder[kSides];                   // the upper arm's joint at rest, in the chest's own frame
    int fore[2] = {-1, -1};
    std::vector<uint8_t> below;            // Solution::below
    std::vector<int> weaponTree[2], fingerTree[2];  // parents before children
    std::vector<uint8_t> joint;            // 1: a finger's joint
};

inline BackRig MakeBackRig(const std::vector<std::string>& names, const std::vector<int16_t>& parents, const vrik::BodyRig& rig) {
    using namespace vrik;
    BackRig h;
    if (!rig.Usable() || names.size() != parents.size() || static_cast<size_t>(rig.n) != names.size() || rig.chest < 0 || rig.chest >= rig.n) {
        h.why = rig.Usable() ? "the skeleton has no chest that carries both arms" : rig.why;
        return h;
    }
    h.fwd = UnitOr({rig.front.x, 0, rig.front.z}, h.fwd);
    h.right = Cross(h.up, h.fwd);  // the game's rule (VrikMath.h ModelAxes)
    h.chest = rig.chest;
    h.chestName = names[rig.chest];
    const Qs& chest = rig.restModel[rig.chest];
    h.chestRest = chest.q;
    h.below.assign(static_cast<size_t>(rig.n), 0);
    h.joint.assign(static_cast<size_t>(rig.n), 0);
    for (int side = 0; side < 2; ++side) {
        const ArmBones& a = rig.arm[side];
        h.shoulder[side] = Rot(QConj(chest.q), rig.restModel[a.upper].t - chest.t);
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

// The barrel's frame (x along it, y its upper side) for `hang`'s three angles, from the chest's own directions.
inline Quat HangFrame(V3 fwd, V3 up, V3 outward, const float hang[3]) {
    using namespace vrik;
    const float p = hang[0] * kRad, y = hang[1] * kRad, r = hang[2] * kRad;
    const V3 ahead = fwd * std::cos(y) + outward * std::sin(y), aside = outward * std::cos(y) - fwd * std::sin(y);
    const V3 barrel = ahead * std::cos(p) - up * std::sin(p), top = up * std::cos(p) + ahead * std::sin(p);
    const V3 turned = top * std::cos(r) + aside * std::sin(r);
    return FromAxes(barrel, turned, Cross(barrel, turned));
}

struct BackPlace {
    Qs at;                    // the barrel's frame at the grip, model space
    V3 shoulder;              // that side's joint
    V3 fwd, up, outward;      // the chest's; outward: away from the body on that side
};

// `m`: the body as it is drawn, with the player's torso in it.
inline BackPlace AtBack(const BackRig& h, const std::vector<Qs>& m, int side, const PoseConfig& c) {
    using namespace vrik;
    BackPlace r;
    const Qs& chest = m[h.chest];
    const Quat turn = QNorm(QMul(chest.q, QConj(h.chestRest)));
    r.fwd = Rot(turn, h.fwd);
    r.up = Rot(turn, h.up);
    r.outward = Rot(turn, h.right) * (side == 0 ? -1.0f : 1.0f);
    r.shoulder = chest.t + Rot(chest.q, h.shoulder[side]);
    const float* o = c.place[side];
    r.at.t = r.shoulder + r.outward * o[0] + r.up * o[1] + r.fwd * o[2];
    r.at.q = HangFrame(r.fwd, r.up, r.outward, c.hang[side]);
    return r;
}

// How many degrees more than `hang` says a weapon has to lean so that its end (`end`, in the barrel's frame) is `floor` high, in model
// space, whose origin is at the AC's feet. A barrel that hangs down and back goes on backwards, up to level; one that
// was asked to hang forward goes forward. 0: it hangs high enough.
inline float LeanOffGround(const BackPlace& at, const float hang[3], V3 end, float floor) {
    const auto height = [&](float more) {
        const float turned[3] = {hang[0] + more, hang[1], hang[2]};
        return at.at.t.y + vrik::Rot(HangFrame(at.fwd, at.up, at.outward, turned), end).y;
    };
    if (!(hang[0] > 0) || !(height(0) < floor)) return 0;  // (one that points up is not made to)
    float low = 0, high = (hang[0] >= 90 ? 180.0f : 0.0f) - hang[0];
    if (!(height(high) > floor)) return high;
    for (int i = 0; i < 16; ++i) {
        const float half = 0.5f * (low + high);
        (height(half) < floor ? low : high) = half;
    }
    return high;
}

// ---- The way ---------------------------------------------------------------------------------------------------------

inline float Ease(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

// `a` of the way from the hand to the back, the shorter turn. From a hand that is behind the shoulder already, as it is when
// the pilot reaches there, the way is straight. From one ahead of it (`show`, a controller lost) a straight way would go
// through the chest, so it is lifted: `arc` metres over the joint where it passes the shoulder, and none at either end.
inline Qs OnTheWay(const Qs& hand, const Qs& end, float a, const BackPlace& at, float arc) {
    using namespace vrik;
    a = std::clamp(a, 0.0f, 1.0f);
    Qs x = hand;
    x.t = Lerp(hand.t, end.t, a);
    x.q = Nlerp(hand.q, end.q, a);
    const float ahead = Dot(hand.t - at.shoulder, at.fwd), behind = -Dot(end.t - at.shoulder, at.fwd);
    if (ahead <= 0 || behind <= 0) return x;
    const float pass = ahead / (ahead + behind);
    const V3 there = Lerp(hand.t, end.t, pass) - at.shoulder;
    const V3 lift = at.up * std::max(0.0f, arc - Dot(there, at.up)) + at.outward * std::max(0.0f, -kPast - Dot(there, at.outward));
    const float part = a <= pass ? a / pass : (1 - a) / (1 - pass);
    x.t = x.t + lift * (std::sin(0.5f * kPi * part) * Ease(ahead / kAhead));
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
            const int side = want.side < kSides ? want.side : w;
            s.stowing = want.place == Place::Holster;
            if (s.stowing && (first || s.a <= 0)) s.side = side;
            if (!s.stowing && first) s.side = want.from < kSides ? want.from : w;  // on its way from behind that shoulder
            float goal = s.stowing ? 1.0f : 0.0f;
            if (s.stowing && s.side != side) {  // from one shoulder to the other: by the hand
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
    // 0 in the hand .. 1 on the back, as shown.
    float Away(int weapon) const { return s_[weapon].a; }
    bool Busy() const { return s_[0].a > 0 || s_[1].a > 0; }

    // After it: `m` is the whole body in model space with the player's arms in it (the game's own pose when they are not).
    // Moves each weapon that is away and opens its hand's fingers; nothing else. False when it moved nothing. `size`: how long the
    // two weapons are (null, or not known: each hangs as `hang` says).
    bool Apply(const BackRig& h, const vrik::BodyRig& rig, const PoseConfig& c, const vrik::Config& v, const std::vector<Qs>& game,
               std::vector<Qs>* pose, const WeaponSize* size = nullptr) {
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
            BackPlace at = AtBack(h, m, s.side, c);
            const bool sized = size && size[w].known && c.ground >= 0;
            const float lean = sized ? LeanOffGround(at, c.hang[s.side], size[w].end, c.ground) : 0.0f, most = kLeanSpeed / kRad * dt_;
            s.lean = s.seen ? s.lean + std::clamp(lean - s.lean, -most, most) : lean;
            if (s.lean != 0) {
                const float turned[3] = {c.hang[s.side][0] + s.lean, c.hang[s.side][1], c.hang[s.side][2]};
                at.at.q = HangFrame(at.fwd, at.up, at.outward, turned);
            }
            Qs end = at.at;  // the bone's place there, the barrel's frame turned back into the bone's
            end.q = QNorm(QMul(at.at.q, QConj(aim::BarrelInBone(v.barrel, v.barrelUp, w))));
            const Qs held = InTheHand(rig, a, game);
            const Qs gun0 = Mul(m[a.hand], held), wrist0 = m[a.wrist];
            Qs gun = OnTheWay(gun0, end, s.a, at, c.arc), wrist = OnTheWay(wrist0, end, s.a, at, c.arc);
            if (!s.seen) {
                s.gunTurn = s.a < 1 ? gun0.q : gun.q;
                s.wristTurn = s.a < 1 ? wrist0.q : wrist.q;
                s.seen = true;
            }
            gun.q = s.gunTurn = TurnToward(s.gunTurn, gun.q, kTurnSpeed * dt_);
            wrist.q = s.wristTurn = TurnToward(s.wristTurn, wrist.q, kTurnSpeed * dt_);
            if (sized) {  // on its way it swings through straight down, and the lean may be a moment behind: over the ground by height
                const Quat barrel = QMul(gun.q, aim::BarrelInBone(v.barrel, v.barrelUp, w));
                const float lift = std::max(0.0f, c.ground - (gun.t.y + Rot(barrel, size[w].end).y)) * Ease(s.a / kClearFrom);
                gun.t.y += lift;
                wrist.t.y += lift;
            }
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
    void Put(const BackRig& h, const vrik::BodyRig& rig, vrik::Solution* out) const {
        const size_t n = static_cast<size_t>(std::clamp(rig.n, 0, vrik::kMostBones));
        std::fill_n(out->below, n, uint8_t{0});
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
        for (size_t b = 0; b < h.below.size() && b < n; ++b) out->below[b] = h.below[b];
    }

    // The bone `carrier` names, when it may be moved: below that arm's elbow, and the hand does not hang from it. -1: none.
    static int Carrier(const BackRig& h, const vrik::BodyRig& rig, const PoseConfig& c, int w) {
        const int b = c.carrierBone[w];
        if (b < 0 || b >= rig.n || static_cast<size_t>(b) >= h.below.size() || h.below[b] != 1 + w * 2) return -1;
        return vrik::IsUnder(rig.parents, rig.arm[w].hand, b) ? -1 : b;
    }

    // For the log, once a second.
    std::string Text(const BackRig& h) const {
        char t[480];
        std::string s = "carry: ";
        if (!h.ok) return s + "no back to hang a weapon on: " + h.why;
        std::snprintf(t, sizeof(t), "stowed weapons hang from %s%s", h.chestName.c_str(),
                      live_ ? "" : "; nobody says where the weapons are (no Carry): in the hands unless `show`");
        s += t;
        for (int w = 0; w < kWeapons; ++w) {
            const State& x = s_[w];
            const char* name = w == 0 ? "L" : "R";
            if (!x.shown) std::snprintf(t, sizeof(t), " | %s in its hand%s", name, x.a > 0 ? " (NOT drawn on the back: no body to put it on)" : "");
            else
                std::snprintf(t, sizeof(t), " | %s %.2f of the way behind the %s shoulder, its grip at (%.2f,%.2f,%.2f)", name, x.a,
                              x.side == 0 ? "left" : "right", x.gun.t.x, x.gun.t.y, x.gun.t.z);
            if (x.shown && x.lean != 0) {
                s += t;
                std::snprintf(t, sizeof(t), ", leaning %.0f deg further to stay off the ground", std::fabs(x.lean));
            }
            s += t;
        }
        return s;
    }

private:
    struct State {
        bool stowing = false;
        int side = 0;       // behind which shoulder
        float a = 0;        // shown: 0 in the hand, 1 on the back
        float from = 0;     // where the present way's curve begins (laid through what is shown: it may lie outside 0..1)
        float t = 0;        // our own clock for a way nobody gives
        float way = 0;      // last frame's (-1: ours)
        int key = 0;        // which way it was
        bool seen = false;  // the two turns are last frame's
        Quat gunTurn, wristTurn;
        float lean = 0;     // degrees more than `hang` says (LeanOffGround), as shown
        bool shown = false;  // the rest is this frame's
        Qs gun, handThere, wristThere;
        int extra = -1;     // the carrier moved along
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
