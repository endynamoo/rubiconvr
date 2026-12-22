#pragma once

// The VRIK body, one answer per game frame (docs/VRIK-V1-BUILD.md 12): the game's pose taken once, whole, at
// the camera write; the chest and both arms solved once from it; the same bytes put back wherever and as often
// as the game overwrites them. Pure (no Windows or game code): vrik_frame_selftest replays run51's failure.
//
// run51 (2026-12-22, the owner: "the hands and arms spin like crazy") solved again at every write of the
// game's, from whatever the arrays held at that moment: half-blended samples, our own last answer, or both.
//
// - BodyRig: what never changes for a skeleton: the trees, the hinges, the chest's front, the rest pose.
// - TakePose: the game's own pose for this frame, or no (a torn look). Bones that hold ours come from the ledger.
// - BodySolver: the pose with the player's chest and arms in it, and everything that must be continuous.
// - ApplySolution: the answer into the arrays' bytes; never solves.
//
// Three frames of reference. MODEL: the pose's own; this skeleton looks along -Z and has its left at +X, and
// the physics body's rotation carries it into the world as it is, so that rotation's +Z is the AC's BACK
// (run51: within 30 degrees of opposite the chase camera in 82 % of all seconds, and the picture shows the AC from
// behind). VIEW: the head camera's yaw base, where the player's hands are. CHEST: the turned chest's own axes.
// Whatever must be smooth is kept smooth in VIEW: the body turning under the player is no motion of the arms.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "body/VrikMath.h"
#include "body/VrikPlan.h"
#include "body/VrikSolution.h"

namespace rv::vrik {

// ---- The skeleton ------------------------------------------------------------------------------------------------

struct BodyRig {
    int n = 0;
    std::vector<int16_t> parents;
    std::vector<int> order;                  // every bone, parents before children
    std::vector<Qs> restLocal, restModel;
    ArmBones arm[2];
    int head = -1;
    int spine = -1;                          // the bone the chest turns at, with everything above it (-1: none)
    int chest = -1;                          // the bone that carries the shoulders (Spine1)
    std::vector<int> armTree[2], torsoTree;  // parents before children
    std::vector<uint8_t> need;               // 1: must be known, 2: the arms hang from it or it is their chain
    int needed = 0;
    V3 front{0, 0, -1};                      // the model's front, from the rest pose's shoulders
    float frontYaw = kPi;                    // its yaw in model space
    V3 hinge[2];                             // the elbow's hinge in the upper arm's own frame
    V3 coneLocal[2];                         // the rest upper arm's direction in the shoulder joint's frame
    int coneBone[2] = {-1, -1};

    bool Usable() const { return n > 0 && n <= kMostBones && arm[0].Usable() && arm[1].Usable() && head >= 0; }
};

// The elbow's hinge from the rest pose: the axis of the upper arm's frame nearest the bent elbow's; +Y (what
// the live arms show in every pose, both sides, run51; Genkō's skeleton has the same) when the rest arm is
// too straight to tell.
inline V3 RestHinge(const std::vector<Qs>& rest, const ArmBones& a) {
    const V3 u = rest[a.fore].t - rest[a.upper].t, f = rest[a.wrist].t - rest[a.fore].t;
    V3 h = Cross(u, f);
    if (!(Len(h) > std::sin(15 * kRad) * Len(u) * Len(f)) || !Unit(&h)) return {0, 1, 0};
    h = Rot(QConj(rest[a.upper].q), h);
    const float x = std::fabs(h.x), y = std::fabs(h.y), z = std::fabs(h.z);
    if (y >= x && y >= z) return {0, h.y < 0 ? -1.0f : 1.0f, 0};
    if (x >= z) return {h.x < 0 ? -1.0f : 1.0f, 0, 0};
    return {0, 0, h.z < 0 ? -1.0f : 1.0f};
}

inline BodyRig MakeBodyRig(const std::vector<std::string>& names, const std::vector<int16_t>& parents, const std::vector<Qs>& rest) {
    BodyRig r;
    const int n = static_cast<int>(std::min({names.size(), parents.size(), rest.size()}));
    if (n <= 0 || static_cast<size_t>(n) != parents.size()) return r;
    r.parents = parents;
    r.restLocal.assign(rest.begin(), rest.begin() + n);
    r.restModel.resize(static_cast<size_t>(n));
    std::vector<int> depth(static_cast<size_t>(n), 0);
    for (int i = 0; i < n; ++i) {
        if (!ModelFromLocal(r.restLocal, parents, i, &r.restModel[i])) return BodyRig{};  // a loop or a bad parent
        for (int p = parents[i]; p >= 0; p = parents[p]) ++depth[i];
        r.order.push_back(i);
    }
    std::stable_sort(r.order.begin(), r.order.end(), [&](int x, int y) { return depth[x] < depth[y]; });
    r.n = n;
    r.head = FindBone(names, "Head");
    for (int side = 0; side < 2; ++side) r.arm[side] = FindArm(names, parents, side);
    if (!r.Usable()) return r;
    auto tree = [&](int root) {
        std::vector<int> t;
        for (int i : r.order)
            if (IsUnder(parents, i, root)) t.push_back(i);
        return t;
    };
    // The waist: the lowest bone both arms hang from and the legs do not. In the AC's skeletons (run32's lists)
    // the legs are under Pelvis < Root, and the body part beside them: Spine < BD_Root < Root_Rot_XYZ < Root.
    const int pelvis = FindBone(names, "Pelvis");
    for (const char* name : {"Spine", "BD_Root", "SpineLink", "Spine1"}) {
        const int b = FindBone(names, name);
        if (b < 0 || !IsUnder(parents, r.arm[0].upper, b) || !IsUnder(parents, r.arm[1].upper, b)) continue;
        if (pelvis >= 0 && IsUnder(parents, pelvis, b)) continue;
        r.spine = b;
        break;
    }
    if (r.spine >= 0) {
        r.torsoTree = tree(r.spine);
        const int c = FindBone(names, "Spine1");
        r.chest = c >= 0 && IsUnder(parents, c, r.spine) ? c : r.spine;
    }
    r.need.assign(static_cast<size_t>(n), 0);
    auto line = [&](int from) {
        for (int b = from; b >= 0; b = parents[b]) r.need[b] = 2;
    };
    for (int b : r.torsoTree) r.need[b] = 1;
    line(r.head);
    ModelAxes ax;
    if (AxesFromShoulders(r.restModel[r.arm[0].upper].t, r.restModel[r.arm[1].upper].t, &ax)) {
        r.front = ax.fwd;
        r.frontYaw = std::atan2(ax.fwd.x, ax.fwd.z);
    }
    for (int side = 0; side < 2; ++side) {
        const ArmBones& a = r.arm[side];
        r.armTree[side] = tree(a.upper);
        for (int b : r.armTree[side]) r.need[b] = 1;
        r.hinge[side] = RestHinge(r.restModel, a);
        const int frame = a.joint >= 0 ? a.joint : a.clavicle;
        V3 dir = r.restModel[a.fore].t - r.restModel[a.upper].t;
        if (frame >= 0 && Unit(&dir)) {
            r.coneLocal[side] = Rot(QConj(r.restModel[frame].q), dir);
            r.coneBone[side] = frame;
        }
    }
    for (int side = 0; side < 2; ++side) line(r.arm[side].hand);
    for (uint8_t v : r.need) r.needed += v ? 1 : 0;
    return r;
}

// ---- The game's pose for this frame ----------------------------------------------------------------------------------

struct GamePose {
    bool ok = false;
    const char* why = "";   // when not ok (a constant)
    int bone = -1;          // the bone that gave it away
    uint64_t frame = 0;
    double at = 0;          // seconds, when it was read
    std::vector<Qs> local, model;
};

// The game's own pose out of the arrays' bytes (`local` empty: the skeleton has only the model array). A bone
// that holds ours gives the game's value the ledger kept; when that was caught half-blended, the last whole
// pose's. Refused, with `out` not ok, when the look is torn: a chain bone that is not a whole transform, more
// than a tenth of the others not whole, or two arrays that are not one pose. A bone's length is a coarse test only
// (half to one and a half times the rest pose's): the equipped parts decide it, not the skeleton's rest pose.
inline bool TakePose(const BodyRig& rig, const std::vector<uint8_t>& model, const std::vector<uint8_t>& local, const Ledger& ledger,
                     const GamePose* last, GamePose* out) {
    out->ok = false;
    out->bone = -1;
    const size_t n = static_cast<size_t>(rig.n), size = n * kQs;
    if (!rig.Usable() || model.size() < size || (!local.empty() && local.size() < size)) {
        out->why = "the arrays are not the skeleton's";
        return false;
    }
    if (last && (!last->ok || last->local.size() != n)) last = nullptr;
    std::vector<Qs> m(n), l(n);
    std::vector<uint8_t> whole(n, 1), ours(n, 0);
    auto value = [&](Array a, const std::vector<uint8_t>& bytes, int i, bool* mine) {
        const Kept* k = ledger.Live(a, i);
        *mine = k != nullptr;
        if (k && !k->sane) whole[i] = 0;
        return body::LoadQs(k ? k->game : bytes.data() + static_cast<size_t>(i) * kQs);
    };
    for (int i : rig.order) {
        bool mineModel = false, mineLocal = false;
        m[i] = value(Array::Model, model, i, &mineModel);
        const int p = rig.parents[i];
        if (local.empty()) l[i] = p >= 0 ? LocalFromModel(m[p], m[i]) : m[i];
        else {
            whole[i] = 1;  // the model value's soundness is the agreement test's, below
            l[i] = value(Array::Local, local, i, &mineLocal);
        }
        if (!WholeQs(l[i])) whole[i] = 0;
        if (rig.need[i] == 2) {
            const float rest = Len(rig.restLocal[i].t), now = Len(l[i].t);
            if (rest > 0.5f && (now < rest * 0.5f || now > rest * 1.45f)) whole[i] = 0;
        }
        // Ours, or carried by one of ours: no witness for whether the game's two arrays agree.
        ours[i] = mineModel || mineLocal || (p >= 0 && ours[p]);
        const bool mine = local.empty() ? mineModel : mineLocal;
        const uint8_t need = rig.need[i];
        if (whole[i]) continue;
        if (need == 2 && !(mine && last)) {
            out->why = "a bone of the arms' chain is not a whole transform (the game was writing)";
            out->bone = i;
            return false;
        }
        l[i] = last ? last->local[i] : rig.restLocal[i];
    }
    int torn = 0;
    for (int i = 0; i < rig.n; ++i) {
        if (whole[i] || !rig.need[i] || ledger.Live(local.empty() ? Array::Model : Array::Local, i)) continue;
        ++torn;
        out->bone = i;
    }
    if (torn * 10 > rig.needed) {
        out->why = "too many bones are not whole transforms (the game was writing)";
        return false;
    }
    if (!local.empty()) {
        int checked = 0, agree = 0;
        for (int i = 0; i < rig.n; ++i) {
            const int p = rig.parents[i];
            if (!whole[i]) continue;
            const QsDiff d = Diff(p >= 0 ? Mul(m[p], l[i]) : l[i], m[i]);
            const bool same = d.metres < 0.02f && d.radians < 1.0f * kRad;
            if (!ours[i]) {
                ++checked;
                if (same) ++agree;
                else out->bone = i;
            }
            // A bone the game places in the model array alone (a weapon bone stood 4.5 m from its local place in
            // three of run51's looks): it keeps that place against its parent.
            if (!same && p >= 0 && rig.need[i] == 1 && WholeQs(m[i]) && WholeQs(m[p])) {
                const Kept *a = ledger.Live(Array::Model, i), *b = ledger.Live(Array::Model, p);
                if ((!a || a->sane) && (!b || b->sane)) l[i] = LocalFromModel(m[p], m[i]);
            }
        }
        if (checked >= 4 && agree * 10 < checked * 9) {
            out->why = "the local and the model array are not one pose (the game was between them)";
            return false;
        }
    }
    out->bone = -1;
    out->local.swap(l);
    out->model.resize(n);
    for (int i : rig.order) {
        const int p = rig.parents[i];
        out->model[i] = p >= 0 ? Mul(out->model[p], out->local[i]) : out->local[i];
    }
    out->why = "";
    out->ok = true;
    return true;
}

// ---- The solve ----------------------------------------------------------------------------------------------------------

inline constexpr float kTiltSeconds = 0.1f;             // the chest's own lean, from the game, evened out over this
inline constexpr float kEyeSeconds = 0.5f;              // the eyes' place in the model: the camera does not bob with the walk
inline constexpr float kMostEyeForward = 1.5f;          // metres: an eye_forward past this is a debugging view
inline constexpr float kSoftShare = 0.07f;              // of the arm: where a reach starts to ease (SoftReach)
inline constexpr float kElbowSpeed = 360 * kRad;        // the elbow's fastest turn about the reach

struct SolveInput {
    uint64_t frame = 0;
    double now = 0;                  // seconds
    const GamePose* pose = nullptr;  // the newest whole pose (its own time says how old it is)
    bool haveView = false;           // yawRad was read this frame
    float yawRad = 0;                // the view's base in model space: its yaw minus the physics body's
    float eyeForward = 0;            // the head camera ahead of the Head bone, along the view's base, AC metres
    bool haveHead = false;
    stereo::Pose ref, head;          // OpenXR LOCAL: the view base's reference, the headset now
    bool hand[2] = {};
    stereo::Pose grip[2];
    float curl[2] = {};              // the triggers, 0..1 (fingers on)
    void (*pullGoal)(int side, HandGoal* goal) = nullptr;  // reloads by hand: the goal eased to a magazine well (reload/Reload.h)
};

struct ArmReport {
    bool on = false, hand = false, posed = false;
    HandGoal goal;       // model space
    ArmSolved solved;
    float scale = 0, fade = 0;
    float miss = 0;      // the posed hand bone to the goal, metres
};

struct SolveReport {
    ArmReport arm[2];
    float torsoFade = 0, twistDeg = 0, wantDeg = 0, frontDeg = 0;  // the chest's turn, asked for, the body's front in the view
    float spinDeg = 0;   // the largest turn of one posed bone since the last solve, as the player sees it
    float spinRate = 0;  // the same per second
    int spinBone = -1;
    int slowed = 0;      // bones the joint speed limit held back
    const char* why = "";
};

class BodySolver {
public:
    void Reset() { *this = BodySolver{}; }

    // One frame. `posed`: the whole body in model space. False when nothing is posed: no whole pose or view yet,
    // or every fade is out. Nothing here is ever reset by a failure: the last goal, view and pose carry on for
    // kHoldSeconds, then the fades run out over kFadeSeconds.
    bool Step(const BodyRig& rig, const Config& c, const SolveInput& in, std::vector<Qs>* posed, SolveReport* rep) {
        *rep = SolveReport{};
        const float dt = have_ ? static_cast<float>(std::clamp(in.now - last_, 0.0, 0.25)) : 0.0f;
        const bool steady = have_ && in.now - last_ < 0.25;  // near enough to the last solve to be compared with it
        last_ = in.now;
        have_ = true;
        if (!rig.Usable() || !in.pose || !in.pose->ok) {
            rep->why = "no whole pose of the game's yet";
            return false;
        }
        if (in.haveView) {
            yaw_ = in.yawRad;
            haveYaw_ = true;
        }
        if (in.haveHead) {
            ref_ = in.ref;
            head_ = in.head;
            haveHead_ = true;
        }
        if (!haveYaw_ || !haveHead_) {
            rep->why = haveYaw_ ? "no head pose or no head reference yet" : "the view's or the body's yaw was not read yet";
            return false;
        }
        const bool fresh = in.now - in.pose->at <= kHoldSeconds;
        const bool good = fresh && in.haveView && in.haveHead;
        if (!fresh) rep->why = "no whole pose of the game's for a quarter of a second";
        else if (!good) rep->why = "the view or the head was not read";

        local_ = in.pose->local;
        *posed = in.pose->model;
        std::vector<Qs>& m = *posed;
        const Quat view = AxisAngle({0, 1, 0}, yaw_);
        step_ = {view, dt, steady, c.jointSpeed * kRad, rep};

        // The chest. Its yaw is given outright (the player's shoulders do not swing with the AC's walk); its lean
        // stays the game's.
        const bool wantTorso = c.torso && rig.spine >= 0;
        const float tf = torsoFade_.Step(wantTorso && good, in.now, dt);
        const float bodyFront = WrapPi(rig.frontYaw - yaw_);
        rep->torsoFade = tf;
        rep->frontDeg = bodyFront / kRad;
        HeadYaw(ref_, head_, &headYaw_);
        if (tf > 0) {
            const float twist = torso_.Step(headYaw_, bodyFront, dt, {c.torsoLimitDeg * kRad, c.torsoSmooth, c.torsoSlackDeg * kRad});
            rep->twistDeg = twist / kRad;
            rep->wantDeg = torso_.want / kRad;
            const Quat game = local_[rig.spine].q;
            tilt_ = haveTilt_ ? Nlerp(tilt_, game, 1.0f - std::exp(-dt / kTiltSeconds)) : game;
            haveTilt_ = true;
            local_[rig.spine].q = Nlerp(game, tilt_, tf);
            Compose(rig, rig.torsoTree, &m);
            const V3 f = Rot(QMul(m[rig.chest].q, QConj(rig.restModel[rig.chest].q)), rig.front);
            const float turn = f.x * f.x + f.z * f.z > 0.04f ? WrapPi(rig.frontYaw + twist - std::atan2(f.x, f.z)) * tf : 0.0f;
            const Quat q = Held(kChestSlot, rig.spine, QMul(AxisAngle({0, 1, 0}, turn), m[rig.spine].q));
            local_[rig.spine].q = InParent(rig, m, rig.spine, q);
            Compose(rig, rig.torsoTree, &m);
        } else {
            torso_.Reset();
            haveTilt_ = false;
            if (rig.spine >= 0) Leave(kChestSlot, m[rig.spine].q);
        }

        // The chest's own axes, for the elbows.
        ModelAxes ax;
        {
            const int chest = rig.chest >= 0 ? rig.chest : rig.arm[0].joint;
            V3 f = chest >= 0 ? Rot(QMul(m[chest].q, QConj(rig.restModel[chest].q)), rig.front) : rig.front;
            f.y = 0;
            ax.fwd = UnitOr(f, rig.front);
            ax.up = {0, 1, 0};
            ax.right = Cross(ax.up, ax.fwd);
        }
        // The eyes in the model: where the head camera sits (over the unturned body, without its bob).
        const V3 eye = in.pose->model[rig.head].t;
        eye_ = haveEye_ ? Lerp(eye_, eye, 1.0f - std::exp(-dt / kEyeSeconds)) : eye;
        haveEye_ = true;
        MapSettings ahead;
        ahead.yawRad = yaw_;
        // Not a camera set back to look at the AC from outside (run51's eye_forward -10).
        origin_ = eye_ + BaseToModel({0, 0, std::fabs(in.eyeForward) <= kMostEyeForward ? in.eyeForward : 0.0f}, ahead);

        bool any = tf > 0;
        for (int side = 0; side < 2; ++side)
            if (Arm(rig, c, in, side, good, dt, ax, &m)) any = true;
        if (!any && !rep->why[0]) rep->why = in.hand[0] || in.hand[1] ? "the arms are off, or just coming in" : "no hand poses (controllers off, or not tracked)";
        return any;
    }

private:
    static constexpr int kChestSlot = 0, kSlots = 7;  // the chest, then upper arm, forearm and hand of each side

    struct ArmState {
        TimedFade fade;
        GoalSmoother goal;    // in the VIEW's frame, from the head (or the shoulder)
        ElbowKeeper elbow;
        bool have = false;    // `turn` holds a solve
        Quat turn[3];         // upper arm, forearm, hand: each in its parent, as last solved
    };
    struct StepNow {
        Quat view;
        float dt = 0;
        bool steady = false;
        float speed = 0;
        SolveReport* rep = nullptr;
    };

    static Quat ParentTurn(const BodyRig& rig, const std::vector<Qs>& m, int bone) {
        const int p = rig.parents[bone];
        return p >= 0 ? m[p].q : Quat{};
    }
    static Quat InParent(const BodyRig& rig, const std::vector<Qs>& m, int bone, Quat q) {
        return QNorm(QMul(QConj(ParentTurn(rig, m, bone)), q));
    }
    void Compose(const BodyRig& rig, const std::vector<int>& bones, std::vector<Qs>* m) const {
        for (int b : bones) {
            const int p = rig.parents[b];
            (*m)[b] = p >= 0 ? Mul((*m)[p], local_[b]) : local_[b];
        }
    }

    // A posed bone's turn, no further from its last one (as the player sees it) than the speed limit allows.
    Quat Held(int slot, int bone, Quat model) {
        Quat v = QNorm(QMul(QConj(step_.view), model));
        if (haveSeen_[slot] && step_.steady) {
            if (step_.speed > 0 && step_.dt > 0) v = TurnToward(seen_[slot], v, step_.speed * step_.dt, &step_.rep->slowed);
            const float deg = QAngle(seen_[slot], v) / kRad;
            if (deg > step_.rep->spinDeg) {
                step_.rep->spinDeg = deg;
                step_.rep->spinRate = step_.dt > 0 ? deg / step_.dt : 0;
                step_.rep->spinBone = bone;
            }
        }
        seen_[slot] = v;
        haveSeen_[slot] = true;
        return QNorm(QMul(step_.view, v));
    }
    // A bone left to the game: the next hold starts from where the game has it.
    void Leave(int slot, Quat model) {
        seen_[slot] = QNorm(QMul(QConj(step_.view), model));
        haveSeen_[slot] = true;
    }

    bool Arm(const BodyRig& rig, const Config& c, const SolveInput& in, int side, bool good, float dt, const ModelAxes& ax,
             std::vector<Qs>* m) {
        const ArmBones& a = rig.arm[side];
        const int bone[3] = {a.upper, a.fore, a.wrist};
        ArmState& s = arm_[side];
        ArmReport& r = step_.rep->arm[side];
        r.on = side == 0 ? c.left : c.right;
        r.hand = in.hand[side];
        const std::vector<Qs>& game = in.pose->model;
        const float l1 = Len(game[a.fore].t - game[a.upper].t), l2 = Len(game[a.wrist].t - game[a.fore].t);
        const float l3 = Len(game[a.hand].t - game[a.wrist].t);
        MapSettings map;
        map.scale = r.scale = c.autoScale ? (l1 + l2 + l3) / c.humanArm : c.scale;
        map.fromShoulder = c.fromShoulder;
        const bool hand = r.on && in.hand[side] && in.haveHead;
        if (hand) {
            stereo::Pose grip = in.grip[side];
            const float mirror = side == 0 ? -1.0f : 1.0f;
            const float* o = c.wristOffset;
            grip.q = QMul(grip.q, QMul(AxisAngle({0, 1, 0}, mirror * o[1] * kRad),
                                       QMul(AxisAngle({1, 0, 0}, o[0] * kRad), AxisAngle({0, 0, 1}, mirror * o[2] * kRad))));
            s.goal.Step(MapHand(ref_, head_, grip, V3{}, side, map), dt, c.smooth);  // map.yawRad 0: in the view's frame
        }
        const float fade = r.fade = s.fade.Step(hand && good, in.now, dt);
        if (!(fade > 0) || !(c.weight > 0) || !s.goal.have) {
            if (!(fade > 0)) {
                s.goal.Reset();
                s.have = false;
            }
            s.elbow.Reset();
            for (int k = 0; k < 3; ++k) Leave(1 + side * 3 + k, (*m)[bone[k]].q);
            return false;
        }

        // The arm from its rest pose on this frame's shoulder: the answer does not depend on how the game holds it.
        scratch_ = *m;
        for (int b : rig.armTree[side]) {
            Qs l = rig.restLocal[b];
            if (b == a.upper || b == a.fore || b == a.wrist || b == a.hand) l.t = local_[b].t;
            scratch_[b] = Mul(scratch_[rig.parents[b]], l);
        }
        const V3 shoulder = scratch_[a.upper].t;
        map.yawRad = yaw_;
        map.flipX = c.flipX;
        const HandGoal& v = s.goal.g;
        r.goal.grip = (c.fromShoulder ? shoulder : origin_) + BaseToModel(v.grip, map);
        r.goal.fingers = BaseToModel(v.fingers, map);
        r.goal.thumb = BaseToModel(v.thumb, map);
        if (in.pullGoal) in.pullGoal(side, &r.goal);

        ArmGoal g;
        const V3 to = r.goal.grip - shoulder;
        const float whole = l1 + l2 + l3;
        const V3 reach = UnitOr(to, ax.fwd);
        g.grip = shoulder + reach * SoftReach(Len(to), whole, kSoftShare * whole);
        g.haveHand = c.wrist;
        g.fingers = r.goal.fingers;
        g.thumb = r.goal.thumb;
        g.up = ax.up;
        auto toChest = [&](V3 x) { return V3{Dot(x, ax.right), Dot(x, ax.up), Dot(x, ax.fwd)}; };
        const V3 elbow = s.elbow.Step(toChest(reach), toChest(ElbowField(ax, side, reach, c.elbowOut, c.elbowDown, c.elbowBack)),
                                      kElbowSpeed, dt);
        g.elbowDir = ax.right * elbow.x + ax.up * elbow.y + ax.fwd * elbow.z;
        g.haveElbow = true;
        if (rig.coneBone[side] >= 0) {
            g.coneAxis = Rot((*m)[rig.coneBone[side]].q, rig.coneLocal[side]);
            g.haveCone = Unit(&g.coneAxis);
        }
        g.haveHinge = true;
        if (!HingeAxis(c.hinge, &g.hingeLocal)) g.hingeLocal = rig.hinge[side];
        r.solved = SolveArm(&scratch_, rig.parents, a, g, c.limits);
        if (r.solved.ok) {
            for (int k = 0; k < 3; ++k) s.turn[k] = InParent(rig, scratch_, bone[k], scratch_[bone[k]].q);
            s.have = true;
        }
        if (!s.have) {
            for (int k = 0; k < 3; ++k) Leave(1 + side * 3 + k, (*m)[bone[k]].q);
            return false;
        }

        // From the game's arm to the player's by turning each joint, so half way in is an arm half way there (the
        // first build moved the goal instead, and its elbow was at the hint's side from the first hundredth on).
        if (!c.wrist) s.turn[2] = local_[a.wrist].q;  // the hand rides the forearm as the game holds it
        const float w = std::min(fade * c.weight, 1.0f);
        for (int k = 0; k < 3; ++k) local_[bone[k]].q = w >= 1.0f ? s.turn[k] : Nlerp(local_[bone[k]].q, s.turn[k], w);
        Compose(rig, rig.armTree[side], m);
        Quat want[3];
        for (int k = 0; k < 3; ++k) want[k] = (*m)[bone[k]].q;
        for (int k = 0; k < 3; ++k) {
            local_[bone[k]].q = InParent(rig, *m, bone[k], Held(1 + side * 3 + k, bone[k], want[k]));
            Compose(rig, rig.armTree[side], m);
        }
        if (c.fingers) CurlFingers(m, rig.parents, a, in.curl[side] * w, c.fingerDeg, c.fingerFlip);
        r.miss = Len((*m)[a.hand].t - r.goal.grip);
        r.posed = true;
        return true;
    }

    bool have_ = false;
    double last_ = 0;
    bool haveYaw_ = false, haveHead_ = false, haveEye_ = false, haveTilt_ = false;
    float yaw_ = 0, headYaw_ = 0;
    stereo::Pose ref_, head_;
    V3 eye_, origin_;
    Quat tilt_;
    TimedFade torsoFade_;
    TorsoFollow torso_;
    ArmState arm_[2];
    Quat seen_[kSlots];
    bool haveSeen_[kSlots] = {};
    StepNow step_;
    std::vector<Qs> local_, scratch_;
};

// ---- The answer, and its bytes ---------------------------------------------------------------------------------------------

// `posed` beside the pose it came from, as the published answer: which bones moved, and which of them changed
// their place in their parent. False (with `why`) when a value may not be written; `s` is then as it was.
inline bool MakeSolution(const BodyRig& rig, const GamePose& pose, const std::vector<Qs>& posed, uint64_t frame, uint64_t tickMs,
                         Solution* s, const char** why) {
    if (!pose.ok || rig.n > kMostBones || posed.size() != static_cast<size_t>(rig.n)) {
        *why = "no pose to publish";
        return false;
    }
    const Plan plan = PlanWrites(pose.model, &pose.local, posed, rig.parents, Space::Both);
    if (!plan.ok && std::strcmp(plan.why, kSamePose) != 0) {
        *why = plan.why;
        return false;
    }
    s->frame = frame;
    s->poseFrame = pose.frame;
    s->tickMs = tickMs;
    ++s->count;
    s->bones = plan.ok ? rig.n : 0;
    std::memset(s->moved, 0, sizeof(s->moved));
    for (int i = 0; i < rig.n; ++i) {
        s->game[i] = s->solved[i] = pose.model[i];
        s->local[i] = pose.local[i];
    }
    for (const BoneWrite& w : plan.writes) {
        s->moved[w.bone] |= w.array == Array::Model ? kMovedModel : kMovedLocal;
        (w.array == Array::Model ? s->solved : s->local)[w.bone] = w.value;
    }
    *why = "";
    return true;
}

struct Applied {
    int model = 0, local = 0;  // bones written
    int same = 0;              // already holding their bytes
    int refused = 0;           // the write failed
};

// The answer into the arrays: every moved bone that does not hold its bytes already is written, neighbours in
// one go, and entered in the ledger. `bytes[a]`: the array as just read (empty: not written); left as it is after.
// `write(array, first bone, bytes, bones)` does the writing and says whether it did. `stale` gets the bones an
// earlier answer held and this one leaves to the game. Nothing is solved here.
template <class Write>
Applied ApplySolution(const Solution& s, Space space, std::vector<uint8_t> bytes[kArrays], Ledger* ledger, std::vector<Kept>* stale,
                      Write&& write) {
    Applied done;
    for (Array a : {Array::Local, Array::Model}) {
        if (space == (a == Array::Local ? Space::Model : Space::Local)) continue;
        std::vector<uint8_t>& now = bytes[static_cast<int>(a)];
        if (s.bones <= 0 || now.size() < static_cast<size_t>(s.bones) * kQs) continue;
        const uint8_t flag = a == Array::Local ? kMovedLocal : kMovedModel;
        const Qs* value = a == Array::Local ? s.local : s.solved;
        uint8_t next[kMostBones * kQs];
        bool any = false;
        for (int i = 0; i < s.bones;) {
            int end = i;
            for (; end < s.bones && (s.moved[end] & flag); ++end) {
                uint8_t* to = next + (end - i) * kQs;
                std::memcpy(to, now.data() + static_cast<size_t>(end) * kQs, kQs);
                StoreQs(to, value[end]);
                if (std::memcmp(to, now.data() + static_cast<size_t>(end) * kQs, kQs) == 0) break;
            }
            if (end == i) {
                if (s.moved[i] & flag) {
                    ledger->Same(a, i);
                    ++done.same;
                    any = true;
                }
                ++i;
                continue;
            }
            const int count = end - i;
            if (write(a, i, next, count)) {
                for (int b = 0; b < count; ++b) {
                    uint8_t* cur = now.data() + static_cast<size_t>(i + b) * kQs;
                    ledger->Wrote(a, i + b, next + b * kQs, cur);
                    std::memcpy(cur, next + b * kQs, kQs);
                }
                (a == Array::Local ? done.local : done.model) += count;
                any = true;
            } else {
                done.refused += count;
            }
            i = end;
        }
        if (any) ledger->Batch(a, stale);
    }
    return done;
}

}  // namespace rv::vrik
