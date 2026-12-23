// Every kind of legs (docs/LEGS.md, src/body/Legs.h) with the VRIK body on it: two legs, reverse joints, four legs, a tank
// and legs nobody knows. Which kind it is, that its pose is taken in every stance, that the chest and the arms are the
// player's on it while the legs turn all the way round under them, and that the answer holds all its bones.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "body/AcEyes.h"
#include "body/BodyFind.h"
#include "body/LegEyes.h"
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

// An answer of the solver's has room for every bone, and the drawn body's side (render/Palette.cpp) has it too. (run90: 304.)
static_assert(kMostBones >= 512 && kMostBones == palette::kBones);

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

legs::EyeFit Fit(const legged::Ac& ac) {
    return legs::FitEyes(ac.names, ac.parents, ac.skeleton, [&](int i) { return ac.model[static_cast<size_t>(i)].t; });
}

void TestPlain() {
    // A body nobody can put arms on: said so, and nothing of it is solved.
    legged::Ac ac = legged::Make(Kind::Two);
    for (std::string& n : ac.names)
        if (n == "L_ForeArm") n = "L_Something";
    const BodyRig rig = MakeBodyRig(ac.names, ac.parents, ac.rest);
    GamePose p;
    Check(!rig.Usable() && !Taken(rig, ac, ac.rest, &p), "an arm without a forearm: not usable, the arms stay the game's");
    const auto why = [](const BodyRig& r) { return std::string(r.why) + " | " + r.whyAll; };
    const auto has = [](const std::string& s, const char* what) { return s.find(what) != std::string::npos; };
    std::printf("      %s\n", why(rig).c_str());
    Check(has(why(rig), "left arm") && has(why(rig), "no L_ForeArm") && !has(why(rig), "Head") && !has(why(rig), "right") && !has(why(rig), "bones"), "... and that is the one reason given");

    const legged::Ac many = legged::Make(Kind::Tank, legged::Near(Kind::Tank), kMostBones + 1);
    const BodyRig over = MakeBodyRig(many.names, many.parents, many.rest);
    std::printf("      %s\n", why(over).c_str());
    Check(!over.Usable() && !Taken(over, many, many.rest, &p), std::to_string(over.n) + " bones: more than an answer holds, the arms stay the game's");
    Check(has(why(over), std::to_string(kMostBones + 1).c_str()) && has(why(over), std::to_string(kMostBones).c_str()) && !has(why(over), "Head") && !has(why(over), "arm is"), "... said with its number and the limit, and nothing else");

    legged::Ac bare = legged::Make(Kind::Four);
    for (std::string& n : bare.names)
        if (n == "Head" || n == "R_Hand") n = "Something";
    const BodyRig two = MakeBodyRig(bare.names, bare.parents, bare.rest);
    std::printf("      %s\n", why(two).c_str());
    Check(!two.Usable() && has(two.whyAll, "no Head bone") && has(two.whyAll, "no R_Hand") && !has(two.whyAll, "left"), "no head and half an arm: both are named");
    const BodyRig rest = MakeBodyRig(bare.names, bare.parents, {});
    std::printf("      %s\n", why(rest).c_str());
    Check(!rest.Usable() && has(rest.why, "rest pose") && has(rest.whyAll, "216"), "no rest pose: said so");
    std::vector<int16_t> loop = many.parents;
    loop[5] = 5;
    Check(!MakeBodyRig(many.names, loop, many.rest).Usable() && has(MakeBodyRig(many.names, loop, many.rest).why, "tree"), "parents in a loop: said so");
    const legged::Ac good = legged::Make(Kind::Tank);
    const BodyRig fine = MakeBodyRig(good.names, good.parents, good.rest);
    Check(fine.Usable() && !fine.why[0] && fine.whyAll.empty(), "and of a body with arms nothing is said");
}

// ---- As many bones as an AC in play has (run90: 264 on four legs, 304 on a tank; the limit was 256) --------------------------

bool SameQs(const Qs& a, const Qs& b) { return std::memcmp(&a, &b, sizeof(a)) == 0; }

void TestMany() {
    for (const auto& [kind, bones] : {std::pair{Kind::Four, 264}, std::pair{Kind::Tank, 304}, std::pair{Kind::Four, kMostBones}, std::pair{Kind::Tank, kMostBones}}) {
        for (const bool partsFirst : {false, true}) {
            const legged::Ac ac = legged::Make(kind, legged::Near(kind), static_cast<size_t>(bones), partsFirst);
            const std::string who = std::string(legs::KindText(kind)) + ", " + std::to_string(bones) + " bones, " + (partsFirst ? "the parts' first" : "the parts' last");
            const BodyRig rig = MakeBodyRig(ac.names, ac.parents, ac.rest);
            const int left = rig.arm[0].hand, right = rig.arm[1].weapon;
            std::printf("      (%s: the left hand is bone %d, the right weapon %d)\n", who.c_str(), left, right);
            Check(rig.Usable() && rig.n == bones && (!partsFirst || right > 255), who + ": a body the arms can be put on");
            const Seen s = Sortie(ac);
            Check(s.lost == 0 && s.bones == bones, "... every one of " + std::to_string(s.frames) + " frames has the player's arms (" + std::to_string(s.lost) + " without)");
            CheckUnder(s.off, 0.5, "... each gun's grip is on the player's hand in the picture, deg off at most");
            CheckUnder(s.miss, 0.05, "... metres off");
            CheckUnder(s.spin, 9, "... no bone turns further in a frame, deg");
            const legs::EyeFit f = Fit(ac), few = Fit(legged::Make(kind, legged::Near(kind)));
            Check(f.ok && f.own && f.head == rig.head && Len(f.at - few.at) < 1e-5f && std::fabs(f.ahead - few.ahead) < 1e-5f && f.hips == few.hips, "... its eyes are where they are with fewer bones");
        }
    }

    // The arms are the same whatever else hangs on the AC, to the bit; and what is written into the game's arrays is the answer, also at the
    // numbers from 256 on (one of a byte's would land on bone 0 and up).
    const legged::Ac few = legged::Make(Kind::Tank, legged::Near(Kind::Tank)), many = legged::Make(Kind::Tank, legged::Near(Kind::Tank), 304, true);
    Solution a, b;
    std::vector<Qs> game[2];
    Solution* const answer[2] = {&a, &b};
    const legged::Ac* const acs[2] = {&few, &many};
    int stray = 0, unwritten = 0, high = 0;
    for (int k = 0; k < 2; ++k) {
        const legged::Ac& ac = *acs[k];
        const BodyRig rig = MakeBodyRig(ac.names, ac.parents, ac.rest);
        const std::vector<Qs> local = Stance(ac, 0.2f, 20, 5, 10);
        game[k] = legged::Composed(local, ac.parents);
        GamePose pose;
        Taken(rig, ac, local, &pose);
        std::vector<Qs> posed = pose.model;
        for (int side = 0; side < 2; ++side) TurnSubtree(&posed, ac.parents, rig.arm[side].upper, AxisAngle({0, 0, 1}, 0.7f), true);
        const char* why = "";
        Check(MakeSolution(rig, pose, posed, 1, 0, answer[k], &why), "an answer is made of it");
        std::vector<uint8_t> bytes[kArrays] = {legged::Bytes(local), legged::Bytes(game[k])};
        const std::vector<uint8_t> was = bytes[1];
        std::vector<uint8_t> memory = was;
        Ledger ledger;
        std::vector<Kept> stale;
        ApplySolution(*answer[k], Space::Both, bytes, &ledger, &stale, [&](Array array, int first, const uint8_t* from, int count) {
            if (array == Array::Model) std::memcpy(memory.data() + static_cast<size_t>(first) * kQs, from, static_cast<size_t>(count) * kQs);
            return true;
        });
        for (int i = 0; i < rig.n; ++i) {
            const Qs now = body::LoadQs(memory.data() + static_cast<size_t>(i) * kQs), before = body::LoadQs(was.data() + static_cast<size_t>(i) * kQs);
            const bool arm = IsUnder(ac.parents, i, rig.arm[0].upper) || IsUnder(ac.parents, i, rig.arm[1].upper);
            stray += !arm && !SameQs(now, before) ? 1 : 0;
            unwritten += arm && !SameQs(now, answer[k]->solved[i]) ? 1 : 0;
            high += arm && i > 255 ? 1 : 0;
        }
    }
    Check(high > 30 && stray == 0 && unwritten == 0, "304 bones: the arms' " + std::to_string(high) + " bones from number 256 on are written where they belong, and no other bone is");
    int apart = 0;
    for (size_t i = 0; i < few.names.size(); ++i) {
        const int j = many.Find(few.names[i]);
        if (j < 0 || few.names[i].rfind("AP_LG", 0) == 0) continue;
        apart += !SameQs(a.solved[i], b.solved[j]) || a.moved[i] != b.moved[j] ? 1 : 0;
    }
    Check(apart == 0, "... and they are, to the bit, those of the same tank with 139 bones");
}

// ---- The answer's way to the other threads ------------------------------------------------------------------------------------

// An answer that says its own number in every bone it has.
void Stamp(Solution* s, int bones, uint32_t number) {
    s->count = number;
    s->bones = bones;
    s->frame = number;
    for (int i = 0; i < bones; ++i) {
        s->moved[i] = s->below[i] = static_cast<uint8_t>(number);
        s->game[i].t.x = s->solved[i].s.z = s->local[i].q.w = static_cast<float>(number);
    }
}
bool Stamped(const Solution& s) {
    const float n = static_cast<float>(s.count);
    bool good = s.frame == s.count;
    for (int i = 0; i < s.bones; ++i)
        good &= s.moved[i] == static_cast<uint8_t>(s.count) && s.below[i] == static_cast<uint8_t>(s.count) && s.game[i].t.x == n && s.solved[i].s.z == n && s.local[i].q.w == n;
    return good;
}

void TestBox() {
    const auto s = std::make_unique<Solution>(), r = std::make_unique<Solution>();
    const auto box = std::make_unique<SolutionBox>();
    Check(!box->Read(r.get()), "an answer's box is empty at first");
    bool whole = true, untouched = true;
    uint32_t number = 0;
    for (const int bones : {133, 304, kMostBones, 1, 0, 185, 264}) {
        Stamp(s.get(), bones, ++number);
        for (int i = 0; i < kMostBones; ++i) r->solved[i].t.y = 77;
        box->Write(*s);
        whole &= box->Read(r.get()) && r->bones == bones && r->count == number && Stamped(*r);
        for (int i = bones; i < kMostBones; ++i) untouched &= r->solved[i].t.y == 77;
        for (int i = 0; i < bones; ++i) whole &= r->solved[i].t.y == s->solved[i].t.y;
        const auto copy = std::make_unique<Solution>();
        for (int i = 0; i < kMostBones; ++i) copy->solved[i].t.y = 77;
        CopySolution(*s, copy.get());
        whole &= copy->bones == bones && Stamped(*copy);
        for (int i = bones; i < kMostBones; ++i) untouched &= copy->solved[i].t.y == 77;
    }
    Check(whole, "answers of 133, 304, the most, 1 and no bones come through whole, one after the other");
    Check(untouched, "... and nothing behind an answer's last bone is copied");

    // Two threads: sizes change under the reader (another AC), and it never sees half of one.
    std::atomic<bool> done{false};
    std::thread writer([&] {
        const auto w = std::make_unique<Solution>();
        const int sizes[] = {133, 304, 185, kMostBones, 0, 264};
        for (uint32_t i = 0; i < 20000; ++i) {
            Stamp(w.get(), sizes[i / 7 % 6], 100 + i);
            box->Write(*w);
        }
        done.store(true);
    });
    int reads = 0, torn = 0;
    while (!done.load()) {
        if (!box->Read(r.get())) continue;
        ++reads;
        torn += Stamped(*r) ? 0 : 1;
    }
    writer.join();
    Check(box->Read(r.get()) && Stamped(*r) && r->count == 20099 && torn == 0, "a reader beside the writer: " + std::to_string(reads) + " answers read, " + std::to_string(torn) + " of them torn");
}

// Not a check: what a frame costs.
void Timing() {
    const auto us = [](auto&& what) {
        double best = 1e9;
        for (int round = 0; round < 20; ++round) {
            const auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < 100; ++i) what();
            best = std::min(best, std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 100);
        }
        return best;
    };
    for (const auto& [kind, bones] : {std::pair{Kind::Two, 133}, std::pair{Kind::Four, 264}, std::pair{Kind::Tank, 304}, std::pair{Kind::Tank, kMostBones}}) {
        const legged::Ac ac = legged::Make(kind, legged::Near(kind), static_cast<size_t>(bones));
        const BodyRig rig = MakeBodyRig(ac.names, ac.parents, ac.rest);
        const std::vector<Qs> local = Stance(ac, 0.2f, 20, 5, 10);
        const std::vector<uint8_t> modelBytes = legged::Bytes(legged::Composed(local, ac.parents)), localBytes = legged::Bytes(local);
        const Config c;
        const Ledger ledger;
        BodySolver solver;
        GamePose pose;
        std::vector<Qs> posed;
        SolveReport r;
        const auto s = std::make_unique<Solution>(), to = std::make_unique<Solution>();
        const auto box = std::make_unique<SolutionBox>();
        double t = 0;
        const double solve = us([&] {
            TakePose(rig, modelBytes, localBytes, ledger, nullptr, &pose);
            SolveInput in;
            in.now = pose.at = t += 1 / 72.0;
            in.pose = &pose;
            in.haveView = in.haveHead = true;
            in.yawRad = rig.frontYaw;
            in.ref.p = in.head.p = {0, 1.7f, 0};
            for (int side = 0; side < 2; ++side) {
                in.hand[side] = true;
                in.grip[side].p = {side ? 0.25f : -0.25f, 1.4f, -0.35f};
            }
            solver.Step(rig, c, in, &posed, &r);
            const char* why = "";
            MakeSolution(rig, pose, posed, 1, 0, s.get(), &why);
        });
        Check(s->bones == bones && r.arm[0].posed && r.arm[1].posed, "timed: a whole answer of " + std::to_string(bones) + " bones");
        const double copy = us([&] { CopySolution(*s, to.get()); }), box2 = us([&] {
            box->Write(*s);
            box->Read(to.get());
        });
        std::printf("      timing: %d bones: pose taken, solved and answered %.1f us; copied %.2f us; through the box and out %.2f us\n", bones, solve, copy, box2);
    }
}

// `seconds` of an AC at 72 frames a second, its hips `below` their rest; `sway`: the idle animation's.
struct Standing {
    legs::StandWatch watch;
    double t = 0;
    float x = 0, least = 9, most = -9, fastest = 0;
    int measured = 0;
    void Run(float seconds, float below, bool feet = true, float speed = 0, float sway = 0.03f, bool alive = true) {
        for (int i = 0, n = static_cast<int>(seconds * 72); i < n; ++i) {
            t += 1 / 72.0;
            x += speed / 72;
            legs::Stance s;
            s.place = {x, 0, 0};
            s.below = below + (alive ? sway * std::sin(static_cast<float>(t) * 2.5f) : 0);
            s.head = {0, 9 - s.below, 0};
            s.feet = feet;
            const float was = watch.Down();
            measured += watch.Tick(s, t);
            least = std::min(least, watch.Down());
            most = std::max(most, watch.Down());
            fastest = std::max(fastest, std::fabs(watch.Down() - was) * 72);
        }
    }
};
// The camera over the AC's origin, the AC at `yaw` (radians, its back's) and the player facing `view`.
V3 Camera(const legged::Ac& ac, const legs::EyeFit& f, bool own, float down, float yaw, float view, const acEyes::EyeOptions& o = {1.0f, 0.35f, false, true}) {
    const Quat turn = AxisAngle({0, 1, 0}, yaw);
    const float q[4] = {turn.x, turn.y, turn.z, turn.w};
    const body::Xf at = body::PlaceXf({}, q);
    acEyes::Anchor a;
    a.bone = body::Apply(at, ac.model[static_cast<size_t>(ac.Find("Head"))].t);
    a.hasBodyFwd = true;
    a.bodyFwd = {std::sin(view), 0, std::cos(view)};
    a.ownEye = own;
    a.eyeAxis = body::Apply(at, f.at - V3{0, down, 0});
    a.eyeAhead = f.ahead;
    return acEyes::EyeBase({}, a, o).pos;
}

void TestEyes() {
    using legs::StandWatch;
    // The check: the owner's own two ACs, by run81's log. Heads at rest 9.57 and 9.80 m up, hips 7.17 at rest and 6.74 as it stands,
    // the camera 9.92 and 10.15 m up.
    struct Tuned {
        float head, camera;
    };
    for (const Tuned& w : {Tuned{9.57f, 9.92f}, Tuned{9.80f, 10.15f}}) {
        legged::Shape shape;
        shape.hips = 7.17f;
        shape.headUp = w.head - 7.17f;
        const legged::Ac ac = legged::Make(Kind::Two, shape);
        const legs::EyeFit f = Fit(ac);
        Standing s;
        s.watch.Of(f.key);
        s.Run(3, 7.17f - 6.74f, true, 0, 0.01f);
        const V3 tuned = Camera(ac, f, false, 0, kPi, 0), rule = Camera(ac, f, true, s.watch.Down(), kPi, 0);
        std::printf("      (the owner's AC, head %.2f m at rest: the camera %.3f m up, %.3f m ahead of its middle; by the rule %.3f and %.3f)\n", w.head, tuned.y, tuned.z, rule.y, rule.z);
        Check(f.ok && !f.own, "the owner's AC: the eyes stay as tuned, whatever the rule says");
        CheckUnder(std::fabs(tuned.y - w.camera), 0.005, "... as high as in run81's log, m off");
        CheckUnder(Len(rule - tuned), 0.02, "... and the rule for the other legs comes out at the same place, m off");
    }
    const auto same = [](V3 a, V3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; };

    for (const auto& [k, bones] : {std::pair{Kind::Reverse, 0}, std::pair{Kind::Four, 0}, std::pair{Kind::Tank, 0}, std::pair{Kind::Four, 264}, std::pair{Kind::Tank, 304}, std::pair{Kind::Tank, kMostBones}}) {
        const legged::Ac ac = legged::Make(k, legged::Near(k), static_cast<size_t>(bones), true);
        const legs::EyeFit f = Fit(ac);
        const BodyRig rig = MakeBodyRig(ac.names, ac.parents, ac.rest);
        const std::string who = std::string("eyes on ") + legs::KindText(k) + " with " + std::to_string(rig.n) + " bones";
        Check(f.ok && f.own && f.head == rig.head && legs::TurnBone(ac.names, ac.parents) == rig.spine, who + ": from its head and the bone its chest turns at");
        const V3 head = ac.model[static_cast<size_t>(rig.head)].t, hips = ac.model[static_cast<size_t>(rig.spine)].t;
        float up = 0, ahead = 0, before = 0;
        for (float below : {-0.3f, 0.0f, 0.43f, 0.9f, 1.8f}) {
            Standing s;
            s.watch.Of(f.key);
            s.Run(6, below, true, 0, 0.01f);
            for (int deg = -180; deg < 180; deg += 15) {
                // The chest faces where the player does, the legs are `deg` off it. The head as it is drawn: over the hips as they
                // stand, the chest turned about them.
                const float view = 0.4f, yaw = view + kPi + deg * kRad;
                const V3 axis = Rot(AxisAngle({0, 1, 0}, yaw), hips - V3{0, below, 0});
                const V3 drawn = axis + Rot(AxisAngle({0, 1, 0}, view + kPi), head - hips);
                const V3 way{std::sin(view), 0, std::cos(view)};
                const auto off = [&](V3 camera, float* high, float* flat) {
                    const V3 d = camera - drawn;
                    *high = std::max(*high, std::fabs(d.y - 0.78f));
                    *flat = std::max(*flat, Len(V3{d.x, 0, d.z} - way));
                };
                off(Camera(ac, f, true, s.watch.Down(), yaw, view), &up, &ahead);
                float ignored = 0;
                off(Camera(ac, f, false, 0, yaw, view), &ignored, &before);
            }
        }
        std::printf("      (%s: the head %.2f m ahead of its hips; until now the camera was up to %.2f m beside its place as the legs turned)\n", legs::KindText(k), f.ahead, before);
        CheckUnder(up, 0.02, "... 0.78 m over the head as it stands, however low that is, m off");
        CheckUnder(ahead, 0.01, "... and 1.0 m ahead of it, wherever the legs point, m off");
        Check(same(Camera(ac, f, true, 1, kPi, 0, {1.0f, 0.35f, false, true, false}), Camera(ac, f, false, 0, kPi, 0)), "... own_eyes off: the rest pose's head, as before");
    }

    // Not understood: as before.
    legged::Ac ac = legged::Make(Kind::Unknown);
    Check(!Fit(ac).own, "legs of a kind not known: as before");
    ac = legged::Make(Kind::Tank);
    for (std::string& n : ac.names)
        if (n == "Head") n = "Something";
    Check(!Fit(ac).ok && !legs::FitEyes({}, {}, "", [](int) { return V3{}; }).ok, "no head: as before");
    ac = legged::Make(Kind::Tank);
    ac.model[static_cast<size_t>(ac.Find("Head"))].t.y = NAN;
    Check(!Fit(ac).ok, "a head that is nowhere: as before");

    // How low it stands.
    {
        Standing s;
        s.watch.Of(1);
        s.Run(2, 1.5f, true, 20);
        s.Run(2, 1.5f, false);
        s.Run(2, 1.5f, true, 0, 0, false);
        s.Run(2, 4.0f);
        s.Run(0.5f, 1.5f);
        Check(!s.watch.Measured() && s.most == 0 && s.least == 0,
              "nothing is measured on the move, off its feet, in a paused game, far from any stance, or in half a second");
        s.Run(3, 1.2f);
        const bool low = s.watch.Measured() && std::fabs(s.watch.Stands() - 1.2f) < 0.04f && std::fabs(s.watch.Down() - 0.77f) < 0.04f;
        s.Run(3, 0.6f);
        const float tall = s.watch.Down();
        s.Run(4, 1.6f);
        Check(low && std::fabs(tall - 0.17f) < 0.04f && s.watch.Down() == tall, "a low stance first, then the tall one: the camera rises to it, and stays there in a crouch");
        CheckUnder(s.fastest, StandWatch::kRate * 1.01, "... and it gets there gently, m/s at most");
        const int before = s.measured;
        s.Run(20, 0.6f);
        Check(s.measured == before, "... and the same stance again moves nothing");
        s.watch.Of(1);
        Check(s.watch.Down() == tall, "the same AC again (a new sortie) keeps it");
        s.watch.Of(2);
        Check(!s.watch.Measured() && s.watch.Down() == 0, "another AC starts over");
        s.Run(9, 2.9f);
        const float down = s.watch.Down();
        s.watch.Of(3);
        s.Run(9, -2.9f);
        Check(down == StandWatch::kDown && s.watch.Down() == -StandWatch::kUp, "never further than 2 m down or 1 m up");
    }
    legs::SayDown(7, 0.5f);
    Check(legs::DownFor(7) == 0.5f && legs::DownFor(8) == 0 && legs::DownFor(0) == 0, "one AC's number is never another's");
    legs::SayDown(7, NAN);
    Check(legs::DownFor(7) == 0, "no number: no move");

    // The camera write brings the place along with the AC, as it does the head.
    {
        const float a[4] = {0, std::sin(0.2f), 0, std::cos(0.2f)}, b[4] = {std::sin(0.1f), 0, 0, std::cos(0.1f)};
        liveplace::Source src;
        src.at = body::PlaceXf({10, 5, -3}, a);
        const body::Xf to = body::PlaceXf({11, 5.2f, -4}, b);
        const V3 p{0.1f, 9, 0.4f};
        CheckUnder(Len(liveplace::CarryPoint(src, to, body::Apply(src.at, p)) - body::Apply(to, p)), 1e-4, "the place goes with the AC between the read and the camera write, m off");
    }
    const legged::Ac tank = legged::Make(Kind::Tank, legged::Near(Kind::Tank));
    Standing s;
    s.watch.Of(Fit(tank).key);
    s.Run(3, 0.9f, true, 0, 0.002f);
    std::string line = legs::StandText(Fit(tank), s.watch);
    std::printf("      %s\n", line.c_str());
    Check(line.find("0.90 m under") != std::string::npos && line.find("the eyes go 0.47 m down") != std::string::npos, "the log says how low it stands and what the camera does");
    line = legs::StandText(Fit(legged::Make(Kind::Two)), s.watch);
    std::printf("      %s\n", line.c_str());
    Check(line.find("stay as tuned") != std::string::npos, "... and on two legs that it does nothing");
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
    l.hips = 0;
    l.noArms = MakeBodyRig(ac.names, {}, ac.rest).whyAll + std::string(600, '.') + "end";
    s = legs::LineText(l);
    Check(s.find("the hips 3.90 m up at rest") != std::string::npos && s.find("0.00") == std::string::npos && s.find("end") != std::string::npos, "... hips nobody has seen are not 0.00 m up, and no reason is cut short");
}
}  // namespace

int main() {
    TestKinds();
    TestTaken();
    TestSortie();
    TestFit();
    TestPlain();
    TestMany();
    TestBox();
    TestEyes();
    TestLine();
    Timing();
    std::printf("%s (%d failure(s))\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures ? 1 : 0;
}
