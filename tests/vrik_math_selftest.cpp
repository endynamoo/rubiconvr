// M3, the VRIK body: the arm maths (src/body/VrikMath.h): hkQsTransform composed and inverted, a local
// pose into model space and back, the arm's bones by name, two-bone IK with its limits, the rigid pieces,
// and the player's space mapped to the AC's. Run:
//   build\bin\vrik_math_selftest.exe
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "body/VrikMath.h"

using namespace rv::vrik;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(V3 a, V3 b, float eps = 1e-4f) { return Len(a - b) < eps; }
bool NearQ(Quat a, Quat b, float eps = 1e-3f) { return QAngle(a, b) < eps; }

// A small AC upper body by the game's names: a spine, a head, and two arms with the helper bones the
// real skeleton has between the joints (run32's list), a hand with five three-joint fingers.
struct Rig {
    std::vector<std::string> names;
    std::vector<int16_t> parents;
    std::vector<Qs> local;
    int Add(const std::string& name, int parent, V3 t, Quat q = {}) {
        names.push_back(name);
        parents.push_back(static_cast<int16_t>(parent));
        Qs x;
        x.t = t;
        x.q = q;
        local.push_back(x);
        return static_cast<int>(names.size()) - 1;
    }
    std::vector<Qs> Model() const {
        std::vector<Qs> m(local.size());
        for (int i = 0; i < static_cast<int>(local.size()); ++i) ModelFromLocal(local, parents, i, &m[i]);
        return m;
    }
};

Rig MakeRig() {
    Rig r;
    const int root = r.Add("Master", -1, {});
    const int spine = r.Add("Spine1", root, {0, 12, 0}, AxisAngle({0, 1, 0}, 0.2f));
    const int neck = r.Add("Neck", spine, {0, 1.2f, 0});
    r.Add("Head", neck, {0, 0.25f, 0.1f});
    for (int side = 0; side < 2; ++side) {
        const std::string p = side == 0 ? "L_" : "R_";
        const float sx = side == 0 ? -1.0f : 1.0f;
        const int clav = r.Add(p + "Clavicle", spine, {sx * 0.8f, 0.9f, 0}, AxisAngle({0, 0, 1}, sx * 0.1f));
        const int joint = r.Add(p + "ArmJoint", clav, {sx * 0.9f, 0, 0});
        const int rootUpper = r.Add("Root_" + p + "UpperArm", joint, {sx * 0.1f, 0, 0});
        // The arm hangs down and a little out, bent forward at the elbow by 30 degrees.
        const int upper = r.Add(p + "UpperArm", rootUpper, {0, 0, 0}, AxisAngle({0, 0, 1}, sx * 0.15f));
        r.Add(p + "UpArmTwist", upper, {0, -0.9f, 0});
        const int fore = r.Add(p + "ForeArm", upper, {0, -1.9f, 0}, AxisAngle({1, 0, 0}, -30 * kRad));
        r.Add(p + "Elbow", fore, {0, 0, -0.2f});
        r.Add(p + "ForeArmTwist", fore, {0, -0.8f, 0});
        const int wrist = r.Add(p + "Wrist", fore, {0, -1.6f, 0});
        const int rootHand = r.Add("Root_" + p + "Hand", wrist, {0, -0.05f, 0});
        const int hand = r.Add(p + "Hand", rootHand, {0, -0.2f, 0});
        for (int f = 0; f < 5; ++f) {
            // Fingers point down from the hand; finger 1 (index) to finger 4 (little) run front to back.
            const int j0 = r.Add(p + "Finger" + std::to_string(f), hand, {f == 0 ? sx * -0.1f : 0.0f, -0.25f, 0.15f - 0.08f * f});
            const int j1 = r.Add(p + "Finger" + std::to_string(f) + "1", j0, {0, -0.12f, 0});
            r.Add(p + "Finger" + std::to_string(f) + "2", j1, {0, -0.1f, 0});
        }
        r.Add(p + "Weapon_00", hand, {0, -0.1f, 0.3f});
    }
    return r;
}

float Dist(const std::vector<Qs>& m, int a, int b) { return Len(m[a].t - m[b].t); }
}  // namespace

int main() {
    // ---- Quaternions and frames ----
    {
        const Quat q = AxisAngle({0, 1, 0}, 90 * kRad);
        Check(Near(Rot(q, {0, 0, 1}), {1, 0, 0}), "90 deg about +Y carries z to x");
        Check(std::fabs(QAngle(q, Quat{}) - 90 * kRad) < 1e-4f, "its angle from the identity is 90 deg");
        Check(Near(Rot(Arc({1, 0, 0}, {0, 0, 1}), {1, 0, 0}), {0, 0, 1}), "the shortest arc carries a onto b");
        Check(Near(Rot(Arc({1, 0, 0}, {-1, 0, 0}), {1, 0, 0}), {-1, 0, 0}), "... also straight back (half a turn)");
        const V3 e0 = UnitOr({1, 2, 3}, {}), e1 = UnitOr(Cross(e0, {0, 1, 0}), {}), e2 = Cross(e0, e1);
        const Quat f = FromAxes(e0, e1, e2);
        Check(Near(Rot(f, {1, 0, 0}), e0) && Near(Rot(f, {0, 1, 0}), e1) && Near(Rot(f, {0, 0, 1}), e2),
              "a rotation from its three axes (general)");
        bool all = true;
        for (int i = 0; i < 24; ++i) {  // every branch of the conversion: turns about many axes by large angles
            const Quat t = AxisAngle({std::sin(i * 1.3f), std::cos(i * 0.7f), std::sin(i * 2.1f + 1)}, 0.4f + i * 0.25f);
            const Quat back = FromAxes(Rot(t, {1, 0, 0}), Rot(t, {0, 1, 0}), Rot(t, {0, 0, 1}));
            all = all && NearQ(t, back);
        }
        Check(all, "a rotation from its three axes: 24 turns up to a full turn come back");
        const Quat p = PieceTurn({0, -1, 0}, {1, 0, 0}, {0, 0, 1}, {1, 0, 0});
        Check(Near(Rot(p, {0, -1, 0}), {0, 0, 1}) && Near(Rot(p, {1, 0, 0}), {1, 0, 0}),
              "a piece's turn carries its bone AND keeps its hinge");
        Check(Near(Rot(PieceTurn({0, -1, 0}, {0, -2, 0}, {0, 0, 1}, {1, 0, 0}), {0, -1, 0}), {0, 0, 1}),
              "a hint along the bone: the shortest arc instead");
        V3 e[3];
        Check(!MakeFrame({0, 0, 0}, {1, 0, 0}, e) && !MakeFrame({1, 0, 0}, {2, 0, 0}, e), "no frame from a zero axis or a hint along it");
    }

    // ---- hkQsTransform ----
    {
        Qs a, b;
        a.t = {1, 2, 3};
        a.q = AxisAngle({0, 1, 0}, 90 * kRad);
        b.t = {0, 0, 2};
        b.q = AxisAngle({1, 0, 0}, 30 * kRad);
        const Qs ab = Mul(a, b);
        Check(Near(ab.t, {3, 2, 3}), "a child 2 m along its parent's z, the parent turned 90 deg about y: 2 m along x");
        const Qs id = Mul(Inverse(a), a), id2 = Mul(a, Inverse(a));
        Check(Near(id.t, {}) && NearQ(id.q, {}) && Near(id2.t, {}) && NearQ(id2.q, {}), "inverse times itself: the identity, both ways");
        const Qs back = LocalFromModel(a, ab);
        Check(Near(back.t, b.t) && NearQ(back.q, b.q), "local from model gives the child back");
        Qs s = a;
        s.s = {2, 2, 2};
        const Qs sb = Mul(s, b);
        Check(Near(sb.t, {5, 2, 3}) && Near(sb.s, {2, 2, 2}), "a parent at scale 2 doubles its child's offset");
        const Qs sid = Mul(Inverse(s), s);
        Check(Near(sid.t, {}) && Near(sid.s, {1, 1, 1}), "the inverse of a uniformly scaled transform");
        Check(UnitScale(a) && !UnitScale(s), "scale 1 told from scale 2");
        uint8_t bytes[0x30];
        const float pad[12] = {9, 9, 9, 7, 9, 9, 9, 9, 9, 9, 9, 5};
        std::memcpy(bytes, pad, sizeof(pad));
        StoreQs(bytes, ab);
        float f[12];
        std::memcpy(f, bytes, sizeof(f));
        const Qs loaded = rv::body::LoadQs(bytes);
        Check(f[3] == 7 && f[11] == 5, "storing keeps the two padding floats");
        Check(Near(loaded.t, ab.t) && NearQ(loaded.q, ab.q) && Near(loaded.s, ab.s), "... and loads back the same");
        Qs bad = a;
        bad.t.x = NAN;
        Qs far = a;
        far.t = {2e4f, 0, 0};
        Check(Writable(a) && !Writable(bad) && !Writable(far), "only finite, sane transforms may be written");
    }

    // ---- The arm by name ----
    const Rig rig = MakeRig();
    const ArmBones left = FindArm(rig.names, rig.parents, 0), right = FindArm(rig.names, rig.parents, 1);
    {
        Check(left.Usable() && right.Usable(), "both arms found by the game's bone names");
        Check(rig.names[right.upper] == "R_UpperArm" && rig.names[right.fore] == "R_ForeArm" && rig.names[right.wrist] == "R_Wrist" &&
                  rig.names[right.hand] == "R_Hand" && rig.names[right.joint] == "R_ArmJoint" && rig.names[right.weapon] == "R_Weapon_00",
              "the right arm's bones");
        Check(left.fingerBones == 15 && rig.names[left.finger[0][0]] == "L_Finger0" && rig.names[left.finger[4][2]] == "L_Finger42",
              "five fingers of three joints each");
        Rig noWrist = rig;
        noWrist.names[right.wrist] = "R_Other";
        const ArmBones r2 = FindArm(noWrist.names, noWrist.parents, 1);
        Check(r2.Usable() && r2.wrist == r2.hand, "without a Wrist bone the hand is the wrist");
        Rig broken = rig;
        broken.parents[right.fore] = 0;  // the forearm no longer under the upper arm
        Check(!FindArm(broken.names, broken.parents, 1).Usable(), "a chain that is not one line of parents: not usable");
        Check(Subtree(rig.parents, right.wrist).size() == 19 && IsUnder(rig.parents, right.weapon, right.upper) &&
                  !IsUnder(rig.parents, left.hand, right.upper),
              "the hand's piece: wrist, hand root, hand, 15 finger bones, the weapon bone");
    }

    // ---- Two-bone IK ----
    {
        ArmLimits lim;
        TwoBone tb;
        const V3 s{0, 10, 0};
        Check(SolveTwoBone(s, 2, 1.5f, {0.5f, 8, 1.5f}, {0, 0, -1}, lim, &tb), "a target in reach solves");
        Check(std::fabs(Len(tb.elbow - s) - 2) < 1e-4f && std::fabs(Len(tb.wrist - tb.elbow) - 1.5f) < 1e-4f && !tb.clamped &&
                  Near(tb.wrist, {0.5f, 8, 1.5f}),
              "both lengths kept, the wrist on the target");
        Check(Dot(tb.elbow - s, V3{0, 0, -1}) > 0 || Dot(tb.elbow - (s + tb.wrist) * 0.5f, V3{0, 0, -1}) > 0,
              "the elbow on the hint's side of the line from shoulder to wrist");
        Check(SolveTwoBone(s, 2, 1.5f, {0, 0, 0}, {0, 0, -1}, lim, &tb) && tb.clamped && std::fabs(tb.short_ - (10 - ReachFor(2, 1.5f, 175))) < 1e-3f,
              "out of reach: the arm points at it, almost straight, and says how far short");
        Check(std::fabs(InnerAngleDeg(s, tb.elbow, tb.wrist) - 175) < 0.1f, "... at the elbow's most angle (175 deg), never quite straight");
        Check(SolveTwoBone(s, 2, 1.5f, {0, 9.9f, 0}, {0, 0, -1}, lim, &tb) && tb.clamped &&
                  std::fabs(InnerAngleDeg(s, tb.elbow, tb.wrist) - 20) < 0.1f,
              "a target on the shoulder: folded to the elbow's least angle (20 deg), not through itself");
        Check(SolveTwoBone(s, 2, 1.5f, s, {0, 0, -1}, lim, &tb) && std::isfinite(tb.elbow.x) && std::isfinite(tb.wrist.y),
              "the target exactly on the shoulder: still finite");
        Check(!SolveTwoBone(s, 0, 1.5f, {0, 8, 1}, {0, 0, -1}, lim, &tb) && !SolveTwoBone(s, 2, 1.5f, {NAN, 8, 1}, {0, 0, -1}, lim, &tb),
              "a zero length or a NaN target: refused");
        V3 d;
        Check(ElbowDirection({0, 1, -1}, {0, 0, 1}, {0, 1, 0}, 0.0f, &d) && d.y <= 1e-5f, "an elbow hint pointing up is held level");
        Check(ElbowDirection({1, -1, 0}, {0, 0, 1}, {0, 1, 0}, 0.0f, &d) && Near(d, UnitOr({1, -1, 0}, {})), "a hint below level is kept");
        Check(!ElbowDirection({0, 0, 2}, {0, 0, 1}, {0, 1, 0}, 0.0f, &d), "a hint along the reach gives no direction");
        bool clamped = false;
        const V3 c = ClampToCone(UnitOr({0, 1, 0.01f}, {}), {0, -1, 0}, 150, &clamped);
        Check(clamped && std::fabs(AngleBetween(c, {0, -1, 0}) / kRad - 150) < 0.1f && c.z > 0,
              "a direction outside the cone is held on its edge, on the side it was");
        Check(Near(ClampToCone({1, 0, 0}, {0, -1, 0}, 150, &clamped), {1, 0, 0}) && !clamped, "inside the cone: unchanged");
    }

    // ---- One arm of a pose ----
    {
        const std::vector<Qs> base = rig.Model();
        ArmLimits lim;
        ArmGoal g;
        g.grip = base[right.upper].t + V3{0.3f, -1.0f, 2.2f};
        g.pole = {1, -1, -0.5f};
        std::vector<Qs> pose = base;
        const ArmSolved r = SolveArm(&pose, rig.parents, right, g, lim);
        Check(r.ok && !r.clamped && r.miss < 2e-3f, "the right hand bone meets a goal in reach (to 2 mm)");
        bool lengths = true, others = true;
        for (int i = 0; i < static_cast<int>(pose.size()); ++i) {
            const int p = rig.parents[i];
            if (p >= 0) lengths = lengths && std::fabs(Dist(pose, i, p) - Dist(base, i, p)) < 1e-4f;
            if (!IsUnder(rig.parents, i, right.upper)) others = others && Diff(pose[i], base[i]).metres == 0 && Diff(pose[i], base[i]).radians < 1e-6f;
        }
        Check(lengths, "no bone changed its distance to its parent");
        Check(others, "nothing outside the right arm moved (the left arm, the spine, the head)");
        Check(r.moved == static_cast<int>(Subtree(rig.parents, right.upper).size()), "every bone under the upper arm moved with it");
        // Rigid pieces: the twist helper keeps its place in the upper arm, the fingers in the hand.
        const int twist = FindBone(rig.names, "R_UpArmTwist"), tip = right.finger[2][2];
        const Qs twistLocal0 = LocalFromModel(base[right.upper], base[twist]), twistLocal1 = LocalFromModel(pose[right.upper], pose[twist]);
        const Qs tipLocal0 = LocalFromModel(base[right.hand], base[tip]), tipLocal1 = LocalFromModel(pose[right.hand], pose[tip]);
        Check(Near(twistLocal0.t, twistLocal1.t) && NearQ(twistLocal0.q, twistLocal1.q) && Near(tipLocal0.t, tipLocal1.t) &&
                  NearQ(tipLocal0.q, tipLocal1.q),
              "the twist helper rides the upper arm, the fingertip rides the hand (rigid pieces)");
        Check(r.elbowDeg > 20 && r.elbowDeg < 175 && pose[right.fore].t.y < base[right.upper].t.y + 1e-3f,
              "the elbow inside its range and not above the shoulder (the hint points down)");
        // The local pose that goes with it composes back.
        std::vector<Qs> local(pose.size());
        for (int i = 0; i < static_cast<int>(pose.size()); ++i)
            local[i] = rig.parents[i] >= 0 ? LocalFromModel(pose[rig.parents[i]], pose[i]) : pose[i];
        bool composes = true;
        for (int i = 0; i < static_cast<int>(pose.size()); ++i) {
            Qs m;
            composes = composes && ModelFromLocal(local, rig.parents, i, &m) && Near(m.t, pose[i].t, 1e-3f) && NearQ(m.q, pose[i].q, 2e-3f);
        }
        Check(composes, "the new model pose, taken to local and composed again, is itself");

        // Out of reach: points at it.
        std::vector<Qs> farPose = base;
        g.grip = base[right.upper].t + V3{0, 0, 30};
        const ArmSolved rf = SolveArm(&farPose, rig.parents, right, g, lim);
        const V3 dir = UnitOr(farPose[right.wrist].t - farPose[right.upper].t, {});
        Check(rf.ok && rf.clamped && dir.z > 0.99f && rf.miss > 20, "a goal 30 m ahead: the arm points at it and says it is out of range");

        // The hand's own turn from the goal's two directions.
        std::vector<Qs> handPose = base;
        g.grip = base[right.upper].t + V3{0.2f, -1.2f, 2.0f};
        g.haveHand = true;
        g.fingers = {0, 0, 1};
        g.thumb = {0, 1, 0};
        const ArmSolved rh = SolveArm(&handPose, rig.parents, right, g, lim);
        V3 fingers, across;
        Check(rh.ok && HandAxes(handPose, right, &fingers, &across), "a goal with the hand's directions solves");
        Check(Near(fingers, {0, 0, 1}, 2e-3f) && Dot(across, V3{0, 1, 0}) > 0.99f, "the fingers point where the goal says, the thumb side too");
        Check(rh.miss < 2e-3f, "... and the hand bone is still on the goal (the wrist stands back from it)");

        // Weight: half way, and none.
        std::vector<Qs> half = base;
        g.haveHand = false;
        g.weight = 0.5f;
        const V3 want = Lerp(base[right.hand].t, g.grip, 0.5f);
        Check(SolveArm(&half, rig.parents, right, g, lim).ok && Near(half[right.hand].t, want, 2e-3f), "weight 0.5: the hand half way to the goal");
        std::vector<Qs> none = base;
        g.weight = 0;
        const ArmSolved r0 = SolveArm(&none, rig.parents, right, g, lim);
        bool same = true;
        for (size_t i = 0; i < none.size(); ++i) same = same && std::memcmp(&none[i], &base[i], sizeof(Qs)) == 0;
        Check(!r0.ok && same, "weight 0: nothing changes, bit for bit");

        // The shoulder cone.
        std::vector<Qs> coned = base;
        g.weight = 1;
        g.grip = base[right.upper].t + V3{-0.5f, 3.0f, 0.2f};  // straight up and in
        g.haveCone = true;
        g.coneAxis = UnitOr(base[right.fore].t - base[right.upper].t, {});
        ArmLimits tight = lim;
        tight.shoulderDeg = 90;
        const ArmSolved rc = SolveArm(&coned, rig.parents, right, g, tight);
        const float off = AngleBetween(coned[right.fore].t - coned[right.upper].t, g.coneAxis) / kRad;
        Check(rc.ok && rc.coned && off < 90.5f, "a goal behind the shoulder cone: the upper arm stops on its edge");
        Check(std::fabs(Dist(coned, right.fore, right.upper) - Dist(base, right.fore, right.upper)) < 1e-4f &&
                  std::fabs(Dist(coned, right.wrist, right.fore) - Dist(base, right.wrist, right.fore)) < 1e-4f,
              "... with both lengths kept");

        // A known hinge.
        std::vector<Qs> hinged = base;
        g.haveCone = false;
        g.grip = base[right.upper].t + V3{0.3f, -1.0f, 2.2f};
        g.haveHinge = true;
        g.hingeLocal = Rot(QConj(base[right.upper].q), UnitOr(Cross(base[right.fore].t - base[right.upper].t, base[right.wrist].t - base[right.fore].t), {}));
        const ArmSolved rk = SolveArm(&hinged, rig.parents, right, g, lim);
        bool sameAsAuto = true;
        for (size_t i = 0; i < hinged.size(); ++i) sameAsAuto = sameAsAuto && Diff(hinged[i], pose[i]).metres < 1e-3f && Diff(hinged[i], pose[i]).radians < 2e-3f;
        Check(rk.ok && sameAsAuto, "the hinge given in the upper arm's frame gives the pose the bent arm's own plane gives");

        // Refusals.
        std::vector<Qs> bad = base;
        bad[right.fore].t = bad[right.upper].t;
        Check(!SolveArm(&bad, rig.parents, right, g, lim).ok, "a zero-length upper arm: refused");
        g.grip.x = NAN;
        std::vector<Qs> nan = base;
        Check(!SolveArm(&nan, rig.parents, right, g, lim).ok && std::memcmp(&nan[right.hand], &base[right.hand], sizeof(Qs)) == 0,
              "a NaN goal: refused, nothing changed");

        // The test write's pose.
        std::vector<Qs> raised = base;
        const int movedBones = TurnSubtree(&raised, rig.parents, right.upper, AxisAngle({0, 0, 1}, 60 * kRad));
        const float turned = AngleBetween(raised[right.fore].t - raised[right.upper].t, base[right.fore].t - base[right.upper].t) / kRad;
        Check(movedBones == static_cast<int>(Subtree(rig.parents, right.upper).size()) && Near(raised[right.upper].t, base[right.upper].t) &&
                  turned > 55 && turned < 60.5f,
              "test raise: the upper arm and all below it turned 60 deg about the shoulder");
        std::vector<Qs> alone = base;
        Check(TurnSubtree(&alone, rig.parents, right.upper, AxisAngle({0, 0, 1}, 60 * kRad), false) == 1 &&
                  Near(alone[right.fore].t, base[right.fore].t),
              "... or the one bone alone");

        // The fingers' first hold pose.
        std::vector<Qs> curled = base;
        const int fm = CurlFingers(&curled, rig.parents, right, 1.0f, 60, false);
        const V3 before = UnitOr(base[right.finger[2][2]].t - base[right.finger[2][1]].t, {});
        const V3 after = UnitOr(curled[right.finger[2][2]].t - curled[right.finger[2][1]].t, {});
        Check(fm > 0 && std::fabs(AngleBetween(before, after) / kRad - 120) < 1.0f && Near(curled[right.hand].t, base[right.hand].t),
              "fingers closed: the middle finger's second bone turned by two joints' 60 deg, the hand itself still");
        std::vector<Qs> open = base;
        Check(CurlFingers(&open, rig.parents, right, 0.0f, 60, false) == 0, "curl 0: nothing");
    }

    // ---- The player's space to the AC's ----
    {
        using rv::stereo::Pose;
        Pose ref, head, grip;
        ref.p = {0, 1.6f, 0};
        head = ref;
        grip.p = {0.2f, 1.3f, -0.4f};  // right, below, and in front of the head (OpenXR: -Z forward)
        MapSettings s;
        s.scale = 6;
        const V3 anchor{0, 14, 0.2f};
        HandGoal g = MapHand(ref, head, grip, anchor, 1, s);
        Check(Near(g.grip, anchor + V3{1.2f, -1.8f, 2.4f}, 1e-3f), "a hand 0.2 right, 0.3 down, 0.4 ahead of the head: 6 times that from the Head bone, ahead is +Z");
        Check(Near(g.fingers, {0, -1, 0}) && Near(g.thumb, {0, 0, 1}), "an unturned grip pose: fingers along -Y, thumb side ahead (OpenXR's -Z)");
        // The head moved: the eye moved with it at the head camera's scale, the hand's offset stays 6 times.
        head.p = {0.1f, 1.6f, 0};
        grip.p = {0.3f, 1.3f, -0.4f};
        g = MapHand(ref, head, grip, anchor, 1, s);
        Check(Near(g.grip, anchor + V3{0.1f + 1.2f, -1.8f, 2.4f}, 1e-3f), "the head 10 cm to the right: the goal 10 cm on, not 60");
        // The reference turned: the view's base frame turns with it.
        Pose refTurned = ref;
        refTurned.q = {0, std::sin(-45 * kRad), 0, std::cos(-45 * kRad)};  // facing +X in OpenXR (a turn to the right)
        head = refTurned;
        grip.p = {0.4f, 1.6f, 0};  // 0.4 m ahead of that facing
        g = MapHand(refTurned, head, grip, anchor, 1, s);
        Check(Near(g.grip, anchor + V3{0, 0, 2.4f}, 1e-3f), "a reference facing right: a hand ahead of it is ahead in the model (+Z)");
        // The view's base 90 deg to the right of the model's front.
        s.yawRad = 90 * kRad;
        head = ref;
        grip.p = {0, 1.6f, -0.4f};
        g = MapHand(ref, head, grip, anchor, 1, s);
        Check(Near(g.grip, anchor + V3{2.4f, 0, 0}, 1e-3f), "the view turned 90 deg right of the model's front: ahead of the view is the model's +X");
        s.flipX = true;
        g = MapHand(ref, head, grip, anchor, 1, s);
        Check(Near(g.grip, anchor + V3{-2.4f, 0, 0}, 1e-3f), "flip_x mirrors it");
        // From the shoulder.
        MapSettings sh;
        sh.scale = 6;
        sh.fromShoulder = true;
        const V3 acShoulder{2, 13, 0};
        grip.p = {0.18f, 1.6f - 0.22f - 0.5f, 0.08f};  // straight below the player's right shoulder by 0.5 m
        g = MapHand(ref, ref, grip, acShoulder, 1, sh);
        Check(Near(g.grip, acShoulder + V3{0, -3.0f, 0}, 1e-3f), "origin shoulder: a hand 0.5 m under the player's shoulder is 3 m under the AC's");
        grip.p.x = -0.18f;
        g = MapHand(ref, ref, grip, acShoulder, 0, sh);
        Check(Near(g.grip, acShoulder + V3{0, -3.0f, 0}, 1e-3f), "... and the left shoulder is mirrored");

        ModelAxes ax;
        Check(AxesFromShoulders({-2, 13, 0}, {2, 13.5f, 0}, &ax) && Near(ax.right, {1, 0, 0}) && Near(ax.fwd, {0, 0, 1}),
              "shoulders left at -X and right at +X: the model's front is +Z (right x up)");
        Check(AxesFromShoulders({2, 13, 0}, {-2, 13, 0}, &ax) && Near(ax.fwd, {0, 0, -1}), "the other way round: its front is -Z");
        Check(!AxesFromShoulders({1, 2, 3}, {1, 5, 3}, &ax), "shoulders above each other: no axes");
        AxesFromShoulders({-2, 13, 0}, {2, 13, 0}, &ax);
        const V3 pl = ElbowPole(ax, 0, 0.5f, 0.8f, 0.35f), pr = ElbowPole(ax, 1, 0.5f, 0.8f, 0.35f);
        Check(pl.x < 0 && pr.x > 0 && pl.y < 0 && pl.z < 0 && std::fabs(Len(pl) - 1) < 1e-4f, "the elbow's hint: out to its own side, down and back");

        GoalSmoother sm;
        HandGoal a, b;
        a.grip = {0, 0, 0};
        a.fingers = b.fingers = {0, 0, 1};
        a.thumb = b.thumb = {0, 1, 0};
        b.grip = {1, 0, 0};
        Check(Near(sm.Step(a, 0.01f, 0.1f).grip, {0, 0, 0}), "smoothing starts on the first goal");
        const V3 s1 = sm.Step(b, 0.1f, 0.1f).grip;
        Check(std::fabs(s1.x - 0.632f) < 0.01f, "one time constant later: 63 % of the way");
        Check(Near(sm.Step(b, 0.01f, 0.0f).grip, {1, 0, 0}), "smooth 0: straight on the goal");
    }

    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}
