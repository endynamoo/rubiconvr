// Every kind of legs (docs/LEGS.md, src/body/Legs.h) with the VRIK body on it: two legs, reverse joints, four legs, a tank
// and legs nobody knows. Which kind it is, that its pose is taken in every stance, that the chest and the arms are the
// player's on it while the legs turn all the way round under them, and that the answer holds all its bones.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "body/AcEyes.h"
#include "body/BodyFind.h"
#include "body/Legs.h"
#include "body/PaletteMath.h"
#include "body/VrikFrame.h"
#include "legged_acs.h"

using namespace rv;
using namespace rv::vrik;
using legs::Kind;
using stereo::Pose;

namespace {
int g_failures = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}
void CheckUnder(double value, double most, const std::string& what) {
    std::printf("%s: %s: %.2f (under %.2f)\n", value < most ? "ok  " : "FAIL", what.c_str(), value, most);
    if (!(value < most)) ++g_failures;
}

// An answer of the solver's has room for every bone, and the drawn body's side (render/Palette.cpp) has it too.
static_assert(kMostBones >= 216 && kMostBones <= palette::kBones);

constexpr Kind kKinds[] = {Kind::Two, Kind::Reverse, Kind::Four, Kind::Tank, Kind::Unknown};

// The game's pose: the hips `up` metres higher than at rest, turned and leaning, the arms swinging.
std::vector<Qs> Stance(const legged::Ac& ac, float up, float yaw = 0, float lean = 0, float swing = 0) {
    std::vector<Qs> l = ac.rest;
    l[static_cast<size_t>(ac.Find("Root"))].t.y += up;
    Qs& spine = l[static_cast<size_t>(ac.Find("Spine"))];
    spine.q = QNorm(QMul(QMul(AxisAngle({0, 1, 0}, yaw * kRad), AxisAngle({1, 0, 0}, lean * kRad)), spine.q));
    for (const char* a : {"L_UpperArm", "R_UpperArm"}) {
        Qs& x = l[static_cast<size_t>(ac.Find(a))];
        x.q = QNorm(QMul(x.q, AxisAngle({0, 1, 0}, swing * kRad)));
    }
    return l;
}
bool Taken(const BodyRig& rig, const legged::Ac& ac, const std::vector<Qs>& local, GamePose* out) {
    return TakePose(rig, legged::Bytes(legged::Composed(local, ac.parents)), legged::Bytes(local), Ledger{}, nullptr, out);
}

void TestKinds() {
    for (Kind k : kKinds) {
        const legged::Ac ac = legged::Make(k, legged::Near(k));
        const legs::Found f = legs::Find(ac.names, ac.skeleton);
        Check(f.kind == k, std::string("kind: ") + legs::KindText(k) + " is told by " + f.by);
        const int part = k == Kind::Reverse ? 2100 : k == Kind::Four ? 3100 : k == Kind::Tank ? 4000 : 1400;
        Check(f.part == part, "... and its leg part's number read: " + std::to_string(f.part));
        Check(legs::Find(ac.names, "").kind == (k == Kind::Four ? Kind::Unknown : k), "... without the skeleton's name: four legs alone need it, or four thighs");
    }
    legged::Ac four = legged::Make(Kind::Four);
    for (std::string& n : four.names)
        if (const size_t at = n.find("_Upper"); at != std::string::npos && n.compare(0, 3, "Leg") == 0) n = n.substr(0, at) + "_Thigh";
    Check(legs::Find(four.names, "").kind == Kind::Four, "four thighs are four legs, whatever the skeleton is called");
    const legs::Found none = legs::Find({}, "");
    Check(none.kind == Kind::Unknown && none.part == 0 && none.by[0], "nothing at all: not known, and said so");
    Check(legs::Find({"AP_LG_"}, "").part == 0 && legs::Find({"AP_LG_14x0_100"}, "").part == 0 && legs::Find({"AP_LG_140"}, "").part == 0, "a helper's name cut short has no number");
}

void TestTaken() {
    for (Kind k : kKinds) {
        const std::string who = legs::KindText(k);
        const legged::Ac ac = legged::Make(k, legged::Near(k));
        const BodyRig rig = MakeBodyRig(ac.names, ac.parents, ac.rest);
        Check(rig.Usable(), who + ": " + std::to_string(rig.n) + " bones, a body the arms can be put on");
        Check(rig.spine == ac.Find("Spine") && rig.chest == ac.Find("Spine1"), "... the chest turns at Spine");
        Check(rig.front.z < -0.999f, "... and its front is the model's -Z");
        GamePose p;
        const float hips = legged::Near(k).hips;
        // Down to a third of the hips' height (two legs at the launch: 3.26 of 6.65 m), up by a hover, a jump, a tank's springs.
        float refused = 0;
        for (float up = -hips * 0.67f; up <= 5.0f; up += 0.25f)
            if (!Taken(rig, ac, Stance(ac, up, 30, 12, 20), &p)) refused += 1;
        Check(refused == 0, "... its pose is taken from the deepest crouch to 5 m over the ground (refused: " + std::to_string(static_cast<int>(refused)) + ")");
        // And a torn look still is not.
        std::vector<Qs> half = Stance(ac, 0);
        for (Qs& x : half) {
            x.t = x.t * 0.6f;
            x.q = {x.q.x * 0.6f, x.q.y * 0.6f, x.q.z * 0.6f, x.q.w * 0.6f};
        }
        Check(!Taken(rig, ac, half, &p), "... half written it is not");
        std::vector<Qs> far = Stance(ac, 0);
        far[static_cast<size_t>(ac.Find("Root"))].t.y = 40;
        Check(!Taken(rig, ac, far, &p), "... nor with the hips 40 m up");
        std::vector<Qs> arm = Stance(ac, 0);
        arm[static_cast<size_t>(ac.Find("L_ForeArm"))].t = arm[static_cast<size_t>(ac.Find("L_ForeArm"))].t * 1.6f;
        Check(!Taken(rig, ac, arm, &p), "... nor with a forearm 1.6 times too far out");
    }
}

// ---- A sortie -------------------------------------------------------------------------------------------------------------

Quat XrYaw(float rightDeg) { return AxisAngle({0, 1, 0}, -rightDeg * kRad); }

struct Seen {
    float miss = 0;    // the gun's grip off the player's hand, AC metres
    float off = 0;     // ... in the picture: the angle between them from the camera, deg
    float spin = 0;    // the most one posed bone turned in a frame in the view, deg
    float chest = 0;   // the chest's front off the head's way, deg
    float lean = 0;    // the shoulders out of level, deg
    float eye = 0;     // the camera off the AC's own head (its rest pose's, on the AC's matrix), AC metres
    int lost = 0, frames = 0, bones = 0;
};

// 30 seconds: the AC boosts about and leans, its legs turn under the player's view all the way round and back, its hips go
// up and down by a metre and a half and its chest swings; the player looks about and moves both hands. The camera is made as the
// camera write makes it (acEyes::EyeBase; the tested settings: `source body`, eye_forward 1.0, eye_up 0.35).
Seen Sortie(const legged::Ac& ac) {
    const BodyRig rig = MakeBodyRig(ac.names, ac.parents, ac.rest);
    const Config c;
    Seen s;
    BodySolver solver;
    GamePose pose;
    Solution answer;
    const int count = 30 * 90;
    for (int i = 0; i < count; ++i) {
        const float t = i / 90.0f;
        ++s.frames;
        // The view's base turns as the player turns it; the legs go their own way round.
        const float view = 40 * std::sin(t * 0.4f) * kRad;
        const float legsBack = WrapPi(view + kPi + (t < 15 ? t * 24 : (30 - t) * 24) * kRad);  // the matrix' +Z: the AC's back
        const Quat turn = QNorm(QMul(AxisAngle({0, 1, 0}, legsBack), AxisAngle(UnitOr(V3{1, 0, 0.6f}, {}), 14 * std::sin(t * 1.9f) * kRad)));
        const float q[4] = {turn.x, turn.y, turn.z, turn.w};
        const body::Xf at = body::PlaceXf({60 * std::sin(t), 20 + 5 * std::sin(t * 0.8f), t * 90}, q);

        const std::vector<Qs> local = Stance(ac, 1.5f * std::sin(t * 1.3f), 25 * std::sin(t * 1.1f), 15 * std::sin(t * 2.3f), 30 * std::sin(t * 3));
        if (!TakePose(rig, legged::Bytes(legged::Composed(local, ac.parents)), legged::Bytes(local), Ledger{}, nullptr, &pose)) {
            ++s.lost;
            continue;
        }
        pose.at = t;
        pose.frame = static_cast<uint64_t>(i);

        Pose ref, head, grip[2];
        ref.p = head.p = {0, 1.7f, 0};
        head.p.x += 0.08f * std::sin(t * 1.3f);
        const float look = 14 * std::sin(t * 0.7f);
        head.q = QMul(XrYaw(look), AxisAngle({1, 0, 0}, 0.3f * std::sin(t * 1.7f)));

        acEyes::Anchor a;
        a.bone = body::Apply(at, rig.restModel[static_cast<size_t>(rig.head)].t);
        a.hasBodyFwd = true;
        a.bodyFwd = {std::sin(view), 0, std::cos(view)};
        const camwrite::CamPose base = acEyes::EyeBase({}, a, {1.0f, 0.35f, false, true});
        const auto moved = stereo::Sub(head.p, ref.p);
        const V3 centre = base.pos + base.right * moved.x + base.up * moved.y - base.fwd * moved.z;
        s.eye = std::max(s.eye, Len(base.pos - a.bone));

        SolveInput in;
        in.frame = pose.frame;
        in.now = t;
        in.pose = &pose;
        in.haveView = in.haveHead = in.haveEye = true;
        in.eyeForward = 1.0f;
        in.yawRad = WrapPi(view - legsBack);
        in.lean = QNorm(QMul(QConj(turn), AxisAngle({0, 1, 0}, std::atan2(at.r2.x, at.r2.z))));
        in.yawRad = WrapPi(view - std::atan2(at.r2.x, at.r2.z));
        in.eye = EyeInModel(at, centre);
        in.ref = ref;
        in.head = head;
        for (int side = 0; side < 2; ++side) {
            const float x = side == 0 ? -1.0f : 1.0f;
            grip[side].p = {head.p.x + x * (0.24f + 0.05f * std::sin(t * 1.9f)), 1.38f + 0.06f * std::sin(t * 2.3f + side), head.p.z - 0.33f};
            grip[side].q = XrYaw(10 * std::sin(t * 1.7f));
            in.hand[side] = true;
            in.grip[side] = grip[side];
        }
        std::vector<Qs> m;
        SolveReport r;
        if (!solver.Step(rig, c, in, &m, &r) || !r.arm[0].posed || !r.arm[1].posed) {
            if (i > 0) ++s.lost;
            continue;
        }
        const char* why = "";
        if (!MakeSolution(rig, pose, m, pose.frame, 0, &answer, &why)) ++s.lost;
        s.bones = answer.bones;
        if (t < 1.5f) continue;  // the fades
        for (int side = 0; side < 2; ++side) {
            s.miss = std::max(s.miss, r.arm[side].miss);
            const Qs& hand = m[static_cast<size_t>(rig.arm[side].hand)];
            const V3 to = body::Apply(at, hand.t + Rot(hand.q, rig.palm[side])) - centre;
            const auto off = stereo::Sub(grip[side].p, head.p);
            const V3 d = V3{off.x, off.y, off.z} * r.arm[side].scale;
            const V3 real = base.right * d.x + base.up * d.y - base.fwd * d.z;
            s.off = std::max(s.off, AngleBetween(to, real) / kRad);
        }
        s.spin = std::max(s.spin, r.spinDeg);
        const V3 across = body::ApplyDir(at, Rot(in.lean, m[static_cast<size_t>(rig.arm[1].upper)].t - m[static_cast<size_t>(rig.arm[0].upper)].t));
        const V3 front = Rot(QMul(m[static_cast<size_t>(rig.chest)].q, QConj(rig.restModel[static_cast<size_t>(rig.chest)].q)), rig.front);
        s.chest = std::max(s.chest, std::fabs(WrapPi(std::atan2(front.x, front.z) - in.yawRad)) / kRad);
        s.lean = std::max(s.lean, std::fabs(std::asin(std::clamp(UnitOr(across, {1, 0, 0}).y, -1.0f, 1.0f))) / kRad);
    }
    return s;
}

void TestSortie() {
    for (Kind k : kKinds) {
        const legged::Ac ac = legged::Make(k, legged::Near(k));
        const std::string who = std::string("sortie on ") + legs::KindText(k);
        const Seen s = Sortie(ac);
        Check(s.lost == 0 && s.bones == static_cast<int>(ac.names.size()), who + ": every one of " + std::to_string(s.frames) + " frames has the player's arms (" + std::to_string(s.lost) + " without)");
        CheckUnder(s.off, 0.5, "... each gun's grip is on the player's hand in the picture, deg off at most");
        CheckUnder(s.miss, 0.05, "... metres off");
        CheckUnder(s.spin, 9, "... no bone turns further in a frame, deg");
        CheckUnder(s.chest, 40, "... the chest is under the head while the legs go all the way round, deg off");
        CheckUnder(s.eye, 1.1, "... and the camera never leaves the AC's head, metres from it");
    }
    // A rest pose that leans forward or has its chest bone turned a quarter round: no turn of the body, only its own way to say "at rest".
    for (const auto& [lean, turn] : {std::pair{25.0f, 0.0f}, std::pair{0.0f, 90.0f}, std::pair{-15.0f, 180.0f}}) {
        legged::Shape shape = legged::Near(Kind::Tank);
        shape.leanDeg = lean;
        shape.turnDeg = turn;
        const Seen s = Sortie(legged::Make(Kind::Tank, shape));
        const std::string how = "a rest pose leaning " + std::to_string(static_cast<int>(lean)) + " deg, its bone turned " + std::to_string(static_cast<int>(turn));
        Check(s.lost == 0 && s.off < 0.5f && s.spin < 9, how + ": the hands are on the player's all the same");
        CheckUnder(s.chest, 40, "... and the chest is under the head, deg off");
    }
}

// The pose at its known place is believed (body/BodyFind.h SetKnownPose) when its bones sit where the skeleton has them.
void TestFit() {
    for (Kind k : kKinds) {
        const legged::Ac ac = legged::Make(k, legged::Near(k));
        body::Skeleton s;
        s.bones = ac.names;
        s.parents = ac.parents;
        for (const Qs& x : ac.rest) s.refT.push_back(x.t);
        const auto fits = [&](const std::vector<Qs>& local) {
            std::vector<body::Xf> bones;
            for (const Qs& x : legged::Composed(local, ac.parents)) bones.push_back(body::FromQs(x));
            return body::FitBody(bones, s).space == body::PoseSpace::Hierarchical;
        };
        std::vector<Qs> slid = Stance(ac, -1, 40, 10, 30);
        const int pelvis = ac.Find("Pelvis");
        for (size_t i = 0; i < slid.size(); ++i)
            if (IsUnder(ac.parents, static_cast<int>(i), pelvis)) slid[i].t = slid[i].t + V3{0.4f, 0.5f, 0.3f};
        Check(fits(Stance(ac, 2, 40, 10, 30)) && fits(slid), std::string("pose of ") + legs::KindText(k) + ": known by its bones, also with every leg bone slid half a metre");
        for (size_t i = 0; i < slid.size(); ++i) slid[i].t = slid[i].t + V3{0.4f, 0.5f, 0.3f};
        Check(!fits(slid), "... and not when the arms' bones are off as well");
    }
}

void TestPlain() {
    // A body nobody can put arms on: said so, and nothing of it is solved.
    legged::Ac ac = legged::Make(Kind::Two);
    for (std::string& n : ac.names)
        if (n == "L_ForeArm") n = "L_Something";
    const BodyRig rig = MakeBodyRig(ac.names, ac.parents, ac.rest);
    GamePose p;
    Check(!rig.Usable() && !Taken(rig, ac, ac.rest, &p), "an arm without a forearm: not usable, the arms stay the game's");
    legged::Ac many = legged::Make(Kind::Four);
    while (many.names.size() < 300) many.Add("Extra" + std::to_string(many.names.size()), "Pelvis", {0, 1, 0});
    Check(!MakeBodyRig(many.names, many.parents, many.rest).Usable(), "300 bones: more than an answer holds, the arms stay the game's");
}

void TestLine() {
    legs::Line l;
    const legged::Ac ac = legged::Make(Kind::Tank, legged::Near(Kind::Tank));
    l.found = legs::Find(ac.names, ac.skeleton);
    l.skeleton = ac.skeleton;
    l.bones = static_cast<int>(ac.names.size());
    l.haveEye = true;
    l.eye = 7.15f;
    l.head = 6.8f;
    l.hips = 3.6f;
    l.restHips = 3.9f;
    l.scale = 8.19f;
    std::string s = legs::LineText(l);
    std::printf("      %s\n", s.c_str());
    Check(s.find("a tank") != std::string::npos && s.find("4000") != std::string::npos && s.find("7.15 m up") != std::string::npos && s.find("8.19 to 1") != std::string::npos,
          "the line says the legs, their part, the eyes' height and the scale");
    l.haveEye = false;
    l.noArms = "the AC's moving pose is not found (yet)";
    s = legs::LineText(l);
    std::printf("      %s\n", s.c_str());
    Check(s.find("GAME'S") != std::string::npos && s.find("not found") != std::string::npos, "... and why the arms are the game's");
}
}  // namespace

int main() {
    TestKinds();
    TestTaken();
    TestSortie();
    TestFit();
    TestPlain();
    TestLine();
    std::printf("%s (%d failure(s))\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures ? 1 : 0;
}
