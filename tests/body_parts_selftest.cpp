// Whatever AC the player brings (src/body/BodyParts.h, docs/BODY-PARTS.md): made-up bodies with other arms, cores and weapons,
// each put through the whole way of a frame (the arrays' bytes, TakePose, ArmOffsets, the solve, the bytes back) with a game that
// moves the body and leaves our places standing. Run:
//   build\bin\body_parts_selftest.exe
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "body/BodyParts.h"

using namespace rv::vrik;
using rv::stereo::Pose;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
float Deg(float rad) { return rad / kRad; }

// ---- A made-up AC ------------------------------------------------------------------------------------------------------------
// The upper body's bones, names, parents and axes as all seven skeletons in the logs have them (run12 to run33's probe lists:
// 81 bones from BD_Root up, the same in each); its measures are the ones that change with the parts.
struct Parts {
    std::string name;
    float upper = 2.594f, fore = 2.320f;           // the arms' bones, metres
    float wristToHand = 0;                         // the hand's own bone beside the wrist
    float out = 2.31f, up = 9.23f, back = 0.41f;   // the shoulders
    float headUp = 9.57f;
    V3 weapon{0.573f, 0.212f, 0.175f};             // the weapon bone in the right hand (the left: Y turned round)
    Quat weaponTurn;
    bool fingers = true, weaponBone = true;
    bool straight = false;                         // the rest arm hangs straight down: no hinge to see
    int armour = 0;                                // more bones on each arm, between the usual ones
    float base = 4.8f;                             // the hips' height: a tank's is lower
};
struct Ac {
    std::vector<std::string> names;
    std::vector<int16_t> parents;
    std::vector<Qs> model, rest;
    int Bone(const std::string& n) const { return FindBone(names, n); }
    int Add(const std::string& name, const char* parent, V3 t, Quat q = {}) {
        const int p = parent ? Bone(parent) : -1;
        Qs x;
        x.t = t;
        x.q = q;
        names.push_back(name);
        parents.push_back(static_cast<int16_t>(p));
        model.push_back(x);
        rest.push_back(p >= 0 ? LocalFromModel(model[p], x) : x);
        return static_cast<int>(names.size()) - 1;
    }
};
Ac Make(const Parts& k) {
    Ac r;
    const float chest = k.up - 0.7f;
    r.Add("Master", nullptr, {});
    r.Add("Root", "Master", {});
    r.Add("Pelvis", "Root", {0, k.base - 0.2f, 0});
    r.Add("L_Thigh", "Pelvis", {1, k.base - 0.4f, 0});
    r.Add("R_Thigh", "Pelvis", {-1, k.base - 0.4f, 0});
    r.Add("Root_Rot_XYZ", "Root", {0, k.base, 0});
    r.Add("BD_Root", "Root_Rot_XYZ", {0, k.base, 0});
    r.Add("Spine", "BD_Root", {0, k.base + 0.2f, 0.1f}, AxisAngle({1, 0, 0}, 0.05f));
    r.Add("SpineLink", "Spine", {0, k.base + 1.2f, 0.1f});
    r.Add("Spine1", "SpineLink", {0, chest - 0.6f, 0.2f});
    r.Add("Neck", "Spine1", {0, k.headUp - 0.5f, 0.1f});
    r.Add("Head", "Neck", {0, k.headUp, -0.11f});
    for (int side = 0; side < 2; ++side) {
        const std::string p = side == 0 ? "L_" : "R_";
        const float x = side == 0 ? 1.0f : -1.0f;
        auto at = [&](float px, float py, float pz) { return V3{x * px, py, pz}; };
        const V3 s = at(k.out, k.up, k.back);
        const V3 u = k.straight ? V3{0, -1, 0} : UnitOr(at(0.838f, -2.378f, 0.609f), {});
        const V3 f = k.straight ? V3{0, -1, 0} : UnitOr(at(0.69f, -0.95f, -1.97f), {});
        const V3 e = s + u * k.upper, w = e + f * k.fore;
        const V3 h = k.straight ? at(1, 0, 0) * x : UnitOr(Cross(u, f), {});
        const Quat qu = FromAxes(u, h, Cross(u, h)), qf = FromAxes(f, h, Cross(f, h));
        r.Add(p + "ClavicleLink", "Spine1", at(0.9f, k.up - 0.03f, k.back));
        r.Add("Offset_" + p + "Clavicle", (p + "ClavicleLink").c_str(), at(1.2f, k.up - 0.03f, k.back));
        r.Add(p + "Clavicle", ("Offset_" + p + "Clavicle").c_str(), at(k.out - 0.653f, k.up - 0.014f, k.back), AxisAngle({0, 0, 1}, x * 0.1f));
        r.Add(p + "ArmJoint", (p + "Clavicle").c_str(), at(k.out - 0.643f, k.up - 0.014f, k.back), AxisAngle({0, 0, 1}, x * 0.1f));
        r.Add("Root_" + p + "UpperArm", (p + "ArmJoint").c_str(), s);
        for (int i = 0; i < k.armour; ++i) r.Add("APM_AM_" + p + std::to_string(i), (p + "ArmJoint").c_str(), s + at(0.1f * i, 0.2f, 0.3f));
        r.Add(p + "UpperArm", ("Root_" + p + "UpperArm").c_str(), s, qu);
        r.Add(p + "UpArmTwist", (p + "UpperArm").c_str(), s + u * (0.5f * k.upper), qu);
        r.Add(p + "ForeArm", (p + "UpperArm").c_str(), e, qf);
        for (int i = 0; i < k.armour; ++i) r.Add("APM_AM_F" + p + std::to_string(i), (p + "ForeArm").c_str(), e + f * (0.2f * i), qf);
        r.Add(p + "ForeArmTwist", (p + "ForeArm").c_str(), e + f * (0.5f * k.fore), qf);
        r.Add(p + "Wrist", (p + "ForeArm").c_str(), w, qf);
        r.Add("Root_" + p + "Hand", (p + "Wrist").c_str(), w + f * k.wristToHand, qf);
        r.Add(p + "Hand", ("Root_" + p + "Hand").c_str(), w + f * k.wristToHand, qf);
        const V3 hand = w + f * k.wristToHand;
        for (int i = 0; k.fingers && i < 5; ++i) {
            const V3 root = hand + Rot(qf, V3{i == 0 ? 0.2f : 0.66f, 0, (i == 0 ? 0.3f : 0.15f * (2 - i))});
            const std::string name = p + "Finger" + std::to_string(i);
            r.Add(name, (p + "Hand").c_str(), root, qf);
            r.Add(name + "1", name.c_str(), root + f * 0.227f, qf);
            r.Add(name + "2", (name + "1").c_str(), root + f * 0.454f, qf);
        }
        if (k.weaponBone) {
            const V3 in{k.weapon.x, side == 0 ? -k.weapon.y : k.weapon.y, k.weapon.z};
            r.Add(p + "Weapon_00", (p + "Hand").c_str(), hand + Rot(qf, in), QNorm(QMul(qf, k.weaponTurn)));
        }
    }
    return r;
}
rv::body::Skeleton SkeletonOf(const Ac& a) {
    rv::body::Skeleton s;
    s.bones = a.names;
    s.parents = a.parents;
    s.reference = a.rest;
    for (const Qs& x : a.rest) s.refT.push_back(x.t);
    return s;
}
std::vector<Qs> Composed(const std::vector<Qs>& local, const std::vector<int16_t>& parents) {
    std::vector<Qs> m(local.size());
    for (int i = 0; i < static_cast<int>(local.size()); ++i) ModelFromLocal(local, parents, i, &m[i]);
    return m;
}
std::vector<uint8_t> Bytes(const std::vector<Qs>& pose) {
    std::vector<uint8_t> b(pose.size() * kQs, 0);
    for (size_t i = 0; i < pose.size(); ++i) StoreQs(b.data() + i * kQs, pose[i]);
    return b;
}

// ---- The player ----------------------------------------------------------------------------------------------------------------
Quat GripTurn(V3 fingers, V3 thumb) {
    V3 f[3];
    if (!MakeFrame(fingers, thumb, f)) return {};
    const V3 y = f[0] * -1.0f, z = f[1] * -1.0f;
    return FromAxes(Cross(y, z), y, z);
}
struct Hands {
    Pose ref, head, grip[2];
};
Hands HandsAt(float t) {
    Hands p;
    p.ref.p = {0, 1.7f, 0};
    p.head.p = {0.05f * std::sin(t * 1.3f), 1.7f, 0.04f * std::sin(t * 0.9f)};
    for (int s = 0; s < 2; ++s) {
        const float x = s == 0 ? -1.0f : 1.0f;
        // From the hip to an arm held out nearly straight.
        const float out = 0.33f + 0.17f * std::sin(t * 1.1f + s);
        p.grip[s].p = {p.head.p.x + x * (0.2f + 0.06f * std::sin(t * 1.9f + s)), p.head.p.y - 0.3f + 0.08f * std::sin(t * 2.3f + s), p.head.p.z - out};
        p.grip[s].q = QMul(AxisAngle({0, 1, 0}, 0.3f * std::sin(t * 1.7f + s)), GripTurn({0, 0, -1}, {0, 1, 0}));
    }
    return p;
}

// ---- The way of a frame ----------------------------------------------------------------------------------------------------------
// As body/Vrik.cpp goes it, with the arrays of a game that writes its own turns each frame and in two of three leaves the places.
struct Frames {
    Ac ac;
    BodyRig rig;
    BodySolver solver;
    ArmOffsets offsets;
    PartLengths lengths;
    ArmJudge judge[2];
    Config c;
    GamePose last, look;
    std::vector<Qs> memLocal, posed;
    bool bare[2] = {};
    double now = 0;
    int frame = 0, torn = 0, refused = 0, steps = 0;
    bool learned = false;
    SolveReport r;

    void Wear(const Ac& a, bool sameArrays = false) {  // RefreshLayout
        ac = a;
        rig = MakeBodyRig(a.names, a.parents, a.rest);
        if (!sameArrays || memLocal.size() != a.rest.size()) memLocal = a.rest;
        solver.Reset();
        offsets.Reset();
        lengths.Reset();
        for (ArmJudge& j : judge) j.Reset();
        last.ok = false;
    }
    // `game`: its own pose this frame, parent-relative.
    bool Step(const std::vector<Qs>& game, bool keepPlaces = true) {
        now += 1 / 90.0;
        ++frame;
        std::vector<Qs> local = game;
        if (keepPlaces && frame % 3 && !posed.empty() && posed.size() == local.size())
            for (int side = 0; side < 2; ++side)
                for (int b : {rig.jointTree[side].front(), rig.arm[side].fore, rig.arm[side].wrist}) local[b].t = LocalFromModel(posed[rig.parents[b]], posed[b]).t;
        const std::vector<uint8_t> lb = Bytes(local), mb = Bytes(Composed(local, rig.parents));
        const Ledger none;
        look.at = now;
        if (TakePose(rig, mb, lb, none, &last, &look)) {
            offsets.Hold(rig, c, now, &look);
            std::swap(last, look);
            for (int side = 0; side < 2; ++side) judge[side].Look(SizeOf(rig, side, last.model));
        } else {
            ++torn;
            learned |= lengths.Look(&rig, lb);
            if (!last.ok) return false;
        }
        const Hands h = HandsAt(static_cast<float>(now));
        SolveInput in;
        in.now = now;
        in.pose = &last;
        in.haveView = in.haveHead = in.haveEye = true;
        in.yawRad = kPi;
        in.ref = h.ref;
        in.head = h.head;
        in.eyeForward = 1;
        in.eye = rig.restModel[rig.head].t + V3{0, 0.35f, -1.0f};
        for (int s = 0; s < 2; ++s) {
            in.hand[s] = in.aiming[s] = true;
            in.grip[s] = in.aim[s] = h.grip[s];
            in.empty[s] = bare[s];
            in.leave[s] = judge[s].Left();
        }
        if (!solver.Step(rig, c, in, &posed, &r)) return false;
        ++steps;
        Solution s;
        const char* why = "";
        if (!MakeSolution(rig, last, posed, static_cast<uint64_t>(frame), 0, &s, &why)) ++refused;
        offsets.Told(rig, posed);
        return true;
    }
};

// What the game does with the body: it swings the chest, bends the arms and the fingers, drops the hips.
std::vector<Qs> Animated(const Ac& a, float t) {
    std::vector<Qs> l = a.rest;
    auto turn = [&](const std::string& n, V3 axis, float rad) {
        const int b = a.Bone(n);
        if (b >= 0) l[b].q = QNorm(QMul(l[b].q, AxisAngle(axis, rad)));
    };
    l[a.Bone("Root_Rot_XYZ")].t.y -= 0.6f + 0.6f * std::sin(t * 2.7f);
    turn("Spine", {1, 0, 0}, 0.2f * std::sin(t * 5));
    for (const char* p : {"L_", "R_"}) {
        turn(std::string(p) + "Clavicle", {0, 0, 1}, 0.1f * std::sin(t * 6));
        turn(std::string(p) + "UpperArm", {0, 1, 0}, 0.4f * std::sin(t * 3));
        turn(std::string(p) + "ForeArm", {0, 1, 0}, 0.4f * std::sin(t * 4));
        turn(std::string(p) + "Finger1", {0, 1, 0}, 0.8f);
    }
    return l;
}

struct Seen {
    float miss = 0, barrel = 0, longest = 0, shortest = 1e9f, finger = 0, body = 0, jump = 0;
    int posed = 0;
};
// The posed body, looked at: is it one arm of that AC's bones, is the hand where the player's is, does the gun lie on the ray, and
// is the rest of the body the game's.
void Judge(const Frames& f, const std::vector<Qs>& game, Seen* s, std::vector<Qs>* before) {
    const std::vector<Qs>& m = f.posed;
    for (int side = 0; side < 2; ++side) {
        const ArmBones& a = f.rig.arm[side];
        const ArmReport& r = f.r.arm[side];
        if (!r.posed || r.fade < 1) continue;
        ++s->posed;
        s->miss = std::max(s->miss, r.miss);
        if (r.aimed) s->barrel = std::max(s->barrel, r.offDeg);
        const float own = SizeOf(f.rig, side, f.last.model).upper + SizeOf(f.rig, side, f.last.model).fore;
        const float now = SizeOf(f.rig, side, m).upper + SizeOf(f.rig, side, m).fore;
        s->longest = std::max(s->longest, now / own);
        s->shortest = std::min(s->shortest, now / own);
        // Fingers, weapon and armour ride as the game has them: only the arm's four joints are ours.
        for (int b : f.rig.armTree[side]) {
            if (b == a.upper || b == a.fore || b == a.wrist || b == a.hand) continue;
            const QsDiff d = Diff(LocalFromModel(m[f.rig.parents[b]], m[b]), game[b]);
            s->finger = std::max({s->finger, d.metres, d.radians});
        }
        if (!before->empty()) s->jump = std::max(s->jump, Len(m[a.fore].t - (*before)[a.fore].t));
    }
    for (int i = 0; i < f.rig.n; ++i)
        if (!IsUnder(f.rig.parents, i, f.rig.spine)) s->body = std::max(s->body, Diff(m[i], f.last.model[i]).metres);
    *before = m;
}
Seen Play(Frames* f, float seconds, const std::function<std::vector<Qs>(float)>& game) {
    Seen s;
    std::vector<Qs> before;
    const double from = f->now;
    while (f->now < from + seconds) {
        const std::vector<Qs> g = game(static_cast<float>(f->now));
        if (f->Step(g)) Judge(*f, g, &s, &before);
        else before.clear();
    }
    return s;
}

std::vector<Parts> Bodies() {
    std::vector<Parts> all;
    auto add = [&](const char* name) -> Parts& {
        all.push_back(Parts{});
        all.back().name = name;
        return all.back();
    };
    add("the AC of the test runs");
    { Parts& p = add("long, heavy arms, 24 more bones"); p.upper = 3.4f, p.fore = 3.1f, p.armour = 12; }
    { Parts& p = add("short arms"); p.upper = 1.7f, p.fore = 1.6f; }
    { Parts& p = add("a short upper arm, a long forearm"); p.upper = 1.6f, p.fore = 3.3f; }
    { Parts& p = add("a wide, high core"); p.out = 3.3f, p.up = 10.1f; }
    { Parts& p = add("a narrow, low core"); p.out = 1.5f, p.up = 8.3f; }
    { Parts& p = add("on a tank's legs"); p.base = 2.4f, p.up = 6.5f, p.headUp = 6.84f; }
    { Parts& p = add("the hand 30 cm from the wrist (no skeleton of the game's is so)"); p.wristToHand = 0.3f; }
    { Parts& p = add("another place for the weapon"); p.weapon = {0.9f, 0.5f, -0.3f}; }
    { Parts& p = add("the weapon turned 20 deg in the hand"); p.weaponTurn = AxisAngle({0, 0, 1}, 20 * kRad); }
    { Parts& p = add("no finger bones"); p.fingers = false; }
    { Parts& p = add("no weapon bone"); p.weaponBone = false; }
    { Parts& p = add("arms that hang straight at rest"); p.straight = true; }
    return all;
}
}  // namespace

int main() {
    const Config tested = ParseConfig("arms on\n").config;

    // ---- Every body, two guns: the hand on the player's, the gun on the ray, the arm in one piece ----
    std::printf("---- any arms, any core, a gun in each hand\n");
    for (const Parts& p : Bodies()) {
        Frames f;
        f.c = tested;
        f.Wear(Make(p));
        Play(&f, 1.0f, [&](float t) { return Animated(f.ac, t); });
        const Seen s = Play(&f, 8.0f, [&](float t) { return Animated(f.ac, t); });
        char t[320];
        std::snprintf(t, sizeof(t), "%s: %d of %d arms posed, the hand %.3f m off, the gun %.2f deg off the ray, the arm x%.2f to x%.2f, the elbow moves %.2f m a frame at most", p.name.c_str(),
                      s.posed, 2 * 720, s.miss, s.barrel, s.shortest, s.longest, s.jump);
        Check(f.rig.Usable() && s.posed >= 2 * 718 && f.torn == 0 && f.refused == 0 && s.miss < (p.wristToHand > 0 ? 0.2f : 0.02f) && s.barrel < 0.5f && s.shortest > 1.09f && s.longest < 1.1f * kMostGrowth && s.jump < 0.6f, t);
        std::snprintf(t, sizeof(t), "  ... the fingers, the weapon and the armour as the game has them (%.5f), the hips and legs the game's (%.5f m)", s.finger, s.body);
        Check(s.finger < 2e-3f && s.body < 1e-5f, t);
    }

    // ---- What is in the hands ----
    std::printf("---- what is in the hands\n");
    {
        HeldLook gun, blade, none, fist, fistGun, shield, dark, darkNone;
        gun.slotRead = gun.partRead = gun.partThere = true, gun.id = 10020100, gun.type = 0x11;
        blade = gun, blade.id = 20010000, blade.type = 0x17;
        none.slotRead = none.slotEmpty = none.partRead = true;
        fist.slotRead = fist.partRead = true, fist.id = 20000100, fist.type = 0x17;
        fistGun = fist, fistGun.partThere = true;
        shield = gun, shield.id = 30990000, shield.type = 0x0C;
        darkNone.partRead = true;
        HeldLook lance = gun;
        lance.id = 20040000, lance.type = 0x18;
        Check(HeldOf(gun) == Held::Gun && HeldOf(blade) == Held::Melee && HeldOf(lance) == Held::Melee && HeldOf(shield) == Held::Shield, "a gun, a blade, a lance or pile bunker, a shield");
        Check(HeldOf(none) == Held::Bare && HeldOf(fist) == Held::Bare && HeldOf(darkNone) == Held::Bare, "an empty slot; the bare fist's row and no model in the hand; a slot that cannot be read and no model");
        Check(HeldOf(fistGun) == Held::Melee && HeldOf(dark) == Held::Unknown, "that row with a model is a weapon; nothing read at all: not known, held as a gun");
        HeldJudge j;
        Check(j.Look(gun) && j.Now() == Held::Gun && j.Id() == 10020100 && !j.Look(gun), "a weapon is known at the first look, and said once");
        Check(!j.Look(none) && j.Now() == Held::Gun && !j.Look(gun) && !j.Look(none) && j.Now() == Held::Gun && !j.Look(gun), "one look without it (a change going on): still there");
        Check(!j.Look(dark) && j.Now() == Held::Gun, "a look that failed says nothing");
        Check(!j.Look(none) && j.Look(none) && j.Now() == Held::Bare && j.Id() == 0, "thrown away: the hand is bare after two looks");
        Check(j.Look(blade) && j.Now() == Held::Melee, "another weapon out of the bay: known at once");
        // The hand itself.
        for (const bool left : {true, false}) {
            Frames f;
            f.c = tested;
            f.Wear(Make(Bodies()[1]));
            f.bare[left ? 0 : 1] = true;
            Seen s;
            std::vector<Qs> before;
            float off = 0;
            bool aimed = true, other = true;
            for (int i = 0; i < 360; ++i) {
                const std::vector<Qs> g = Animated(f.ac, static_cast<float>(f.now));
                if (!f.Step(g)) continue;
                Judge(f, g, &s, &before);
                if (i < 60) continue;
                const int hand = left ? 0 : 1;
                aimed = aimed && !f.r.arm[hand].aimed;
                other = other && f.r.arm[1 - hand].aimed;
                // The open fingers lie along the player's.
                V3 fingers, across;
                HandAxes(f.posed, f.rig.arm[hand], &fingers, &across);
                std::vector<Qs> restHand = f.rig.restModel;
                const V3 own = Rot(f.posed[f.rig.arm[hand].hand].q, f.rig.fingersOwn[hand]);
                off = std::max(off, Deg(AngleBetween(own, f.r.arm[hand].goal.fingers)));
            }
            char t[200];
            std::snprintf(t, sizeof(t), "%s hand empty, a gun in the other: the empty one is on the player's (%.3f m), its fingers along the player's (%.2f deg), and points nowhere",
                          left ? "the left" : "the right", s.miss, off);
            Check(aimed && other && s.miss < 0.02f && off < 0.5f, t);
        }
        // Thrown away in play and picked up again: no jump.
        Frames f;
        f.c = tested;
        f.Wear(Make(Parts{}));
        Seen s;
        std::vector<Qs> before;
        float turn = 0;
        Quat was[2];
        for (int i = 0; i < 540; ++i) {
            f.bare[1] = i >= 200 && i < 400;
            const std::vector<Qs> g = Animated(f.ac, static_cast<float>(f.now));
            if (!f.Step(g)) continue;
            Judge(f, g, &s, &before);
            const Quat q = f.posed[f.rig.arm[1].hand].q;
            if (i > 90) turn = std::max(turn, Deg(QAngle(was[1], q)));
            was[1] = q;
        }
        char t[160];
        std::snprintf(t, sizeof(t), "a gun thrown away in play, another taken: the hand turns over at most %.1f deg a frame, off by %.3f m", turn, s.miss);
        Check(turn < 15 && s.miss < 0.02f, t);
    }

    // ---- Other parts under the same names, at the same address ----
    std::printf("---- the parts changed between two sorties\n");
    {
        const Ac a = Make(Bodies()[0]);
        Parts longer = Bodies()[0];
        longer.fore = 2.9f;
        const Ac b = Make(longer);
        Parts turned = Bodies()[0];
        turned.weaponTurn = AxisAngle({1, 0, 0}, 0.02f);
        const rv::body::Skeleton sa = SkeletonOf(a), sb = SkeletonOf(b), st = SkeletonOf(Make(turned));
        Check(a.names == b.names && a.parents == b.parents, "the same bones, names and order: nothing but the rest pose tells the two apart");
        Check(SameRest(sa, sa) && !SameRest(sa, sb) && !SameRest(sa, st), "the rest pose does: a longer forearm, a bone turned by a degree");
        // Taken for the old AC, as until now: the old rest pose's arm on the new one's bones.
        for (const bool afresh : {false, true}) {
            Frames f;
            f.c = tested;
            f.Wear(a);
            Play(&f, 2.0f, [&](float t) { return Animated(a, t); });
            if (afresh) f.Wear(b, true);
            f.posed.clear();
            float wrong = 0;
            int first = -1;
            Seen s;
            std::vector<Qs> before;
            for (int i = 0; i < 270; ++i) {
                const std::vector<Qs> g = Animated(b, static_cast<float>(f.now));
                if (!f.Step(g)) continue;
                if (first < 0) first = i;
                Judge(f, g, &s, &before);
                for (int side = 0; side < 2; ++side) wrong = std::max(wrong, std::fabs(SizeOf(f.rig, side, f.last.model).fore - 2.9f));
            }
            char t[200];
            if (!afresh) {
                std::snprintf(t, sizeof(t), "(kept as the old AC, the forearm was solved %.2f m too short at first; now the new length is believed after %d looks)", wrong, ArmOffsets::kLongLooks);
                Check(wrong > 0.5f, t);
            } else {
                std::snprintf(t, sizeof(t), "seen as another AC: its own length from the first frame (%.4f m off), the hand %.3f m off, no wrong frame", wrong, s.miss);
                Check(wrong < 1e-3f && first <= 1 && s.miss < 0.02f, t);
            }
        }
        // The other way round, a shorter arm after a longer one; and the finder publishing the same AC again, ours still in the arrays.
        Frames f;
        f.c = tested;
        f.Wear(b);
        Play(&f, 2.0f, [&](float t) { return Animated(b, t); });
        const std::vector<Qs> ours = f.posed;
        f.Wear(b, true);  // the same AC, found again
        f.posed = ours;
        f.frame = 0;      // the game leaves our places standing in the next two frames
        float most = 0;
        for (int i = 0; i < 200; ++i) {
            const std::vector<Qs> g = Animated(b, static_cast<float>(f.now));
            f.Step(g);
            for (int side = 0; side < 2; ++side) {
                const ArmSize s = SizeOf(f.rig, side, f.last.model);
                most = std::max({most, std::fabs(s.fore - 2.9f), std::fabs(s.upper - 2.594f)});
            }
        }
        char t[200];
        std::snprintf(t, sizeof(t), "the same AC found again with our longer arm still standing in its arrays: ours is not taken for the game's (%.4f m off)", most);
        Check(most < 1e-3f, t);
    }

    // ---- A skeleton that does not say how long its parts are ----
    std::printf("---- lengths that are not the skeleton's\n");
    {
        const Ac a = Make(Parts{});
        for (const float k : {0.4f, 1.7f, 2.4f}) {
            std::vector<Qs> own = a.rest;
            for (const char* b : {"L_ForeArm", "R_ForeArm", "L_Wrist", "R_Wrist"}) own[a.Bone(b)].t = own[a.Bone(b)].t * k;
            Ac live = a;
            live.rest = own;
            Frames f;
            f.c = tested;
            f.Wear(a);
            f.memLocal = own;
            int first = -1;
            Seen s;
            std::vector<Qs> before;
            for (int i = 0; i < 400; ++i) {
                const std::vector<Qs> g = Animated(live, static_cast<float>(f.now));
                if (!f.Step(g)) continue;
                if (first < 0) first = i;
                if (i > first + 60) Judge(f, g, &s, &before);
            }
            char t[220];
            std::snprintf(t, sizeof(t), "arms x%.1f of what the skeleton says: learned in %d looks (they never came on before), then the hand %.3f m off, the gun %.2f deg", k, first, s.miss, s.barrel);
            Check(f.learned && first <= PartLengths::kLooks + 1 && s.miss < 0.02f && s.barrel < 0.5f && s.posed > 400, t);
        }
        // Never a blend: every bone by the same factor, look after look; or a length that changes.
        for (const float w : {1.6f, 3.0f, 11.777f, 0.3f}) {
            std::vector<Qs> sum = a.rest;
            for (Qs& x : sum) x.t = x.t * w;
            BodyRig rig = MakeBodyRig(a.names, a.parents, a.rest);
            PartLengths l;
            bool any = false;
            for (int i = 0; i < 1000; ++i) any = any || l.Look(&rig, Bytes(sum));
            Check(!any && rig.partLength.empty(), "a blend's sum that stands for a thousand looks, every place by one factor: never a part");
        }
        BodyRig rig = MakeBodyRig(a.names, a.parents, a.rest);
        PartLengths l;
        bool any = false;
        for (int i = 0; i < 1000; ++i) {
            std::vector<Qs> odd = a.rest;
            odd[a.Bone("L_ForeArm")].t = odd[a.Bone("L_ForeArm")].t * (1.8f + 0.2f * std::sin(i * 0.1f));
            any = any || l.Look(&rig, Bytes(odd));
        }
        Check(!any, "a length that changes from look to look: torn, not a part's");
        std::vector<Qs> scaled = a.rest;
        scaled[a.Bone("L_ForeArm")].t = scaled[a.Bone("L_ForeArm")].t * 1.8f;
        scaled[a.Bone("L_UpperArm")].s = {1.3f, 1.3f, 1.3f};
        for (int i = 0; i < 1000; ++i) any = any || l.Look(&rig, Bytes(scaled));
        Check(!any, "a scaled bone in the chain: not taken, both arms stay the game's");
    }

    // ---- What is no arm: that one alone is left to the game ----
    std::printf("---- an arm nobody could pose\n");
    {
        ArmSize good{2.6f, 2.3f, 0, {2.3f, 9.2f, 0.4f}};
        Check(!NoArm(good)[0] && !NoArm({1.0f, 3.5f, 0.3f, {}})[0] && NoArm({0.1f, 2, 0, {}})[0] && NoArm({9, 9, 0, {}})[0] && NoArm({4.5f, 0.9f, 0, {}})[0] &&
                  NoArm({2, 2, 3, {}})[0] && NoArm({2, 2, 0, {NAN, 0, 0}})[0],
              "an arm; and what is none: no length, too long, two bones that do not fit, a hand far from its wrist, nowhere");
        const Ac a = Make(Parts{});
        std::vector<Qs> odd = a.rest;
        odd[a.Bone("L_Hand")].t = {2.5f, 0, 0};  // its hand hangs 2.5 m off the wrist
        Ac live = a;
        live.rest = odd;
        Frames f;
        f.c = tested;
        f.Wear(live);
        int posedLeft = 0;
        float armLeft = 0;
        Seen s;
        std::vector<Qs> before;
        for (int i = 0; i < 500; ++i) {
            const std::vector<Qs> g = Animated(live, static_cast<float>(f.now));
            if (!f.Step(g)) continue;
            if (i < 100) continue;
            posedLeft += f.r.arm[0].posed;
            // Under the turned chest, its joints exactly as the game has them.
            for (int b : f.rig.armTree[0]) armLeft = std::max(armLeft, Diff(LocalFromModel(f.posed[f.rig.parents[b]], f.posed[b]), g[b]).radians);
            Judge(f, g, &s, &before);
        }
        char t[200];
        std::snprintf(t, sizeof(t), "a left hand 2.5 m off its wrist: that arm is the game's (%.4f deg off it), the right one plays on (%.3f m, %.2f deg)", Deg(armLeft), s.miss, s.barrel);
        Check(posedLeft == 0 && f.judge[0].Left() && !f.judge[1].Left() && armLeft < 1e-3f && s.posed >= 399 && s.miss < 0.02f && s.barrel < 0.5f, t);
        ArmJudge j;
        int looks = 0;
        while (!j.Look({0.1f, 2, 0, {}})) ++looks;
        for (int i = 0; i < ArmJudge::kGood - 1; ++i) j.Look(good);
        const bool still = j.Left();
        j.Look(good);
        Check(looks == ArmJudge::kBad - 1 && still && !j.Left(), "a few bad looks leave it, a good while of sound ones takes it back");
        HeldJudge held;
        HeldLook gun;
        gun.slotRead = true, gun.id = 10020100, gun.type = 0x11;
        held.Look(gun);
        ArmJudge fine;
        const std::string line = ArmText(1, good, held, fine, 1.1f), bad = ArmText(0, good, held, f.judge[0], 1.1f);
        std::printf("      %s\n      %s\n", line.c_str(), bad.c_str());
        Check(line.find("a gun (10020100, type 0x11)") != std::string::npos && line.find("LEFT") == std::string::npos && bad.find("LEFT TO THE GAME: its hand") != std::string::npos,
              "the log says which case each arm is");
    }

    std::printf(g_failures ? "\n%d FAILED\n" : "\nall ok\n", g_failures);
    return g_failures ? 1 : 0;
}
