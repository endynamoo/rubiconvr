// Holsters, the picture (src/carry/CarryPose.h, CarryPalette.h, CarryPoseConfig.h; docs/HOLSTERS.md): the stowed place
// on the chest while the AC turns, walks and boosts, the way over the shoulder without a jump, two weapons at once, and
// nothing else of the skeleton moved; then the same through the pose's arrays and through the draw data. Run:
//   build\bin\carry_pose_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "body/VrikFrame.h"
#include "carry/CarryPalette.h"
#include "carry/CarryPose.h"
#include "legged_acs.h"

using namespace rv::vrik;
using namespace rv::carry;
using rv::stereo::Pose;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
void CheckUnder(double value, double most, const char* what) {
    std::printf("%s: %s: %.3f (under %.3f)\n", value < most ? "ok  " : "FAIL", what, value, most);
    if (!(value < most)) ++g_failures;
}

// The AC of tests/vrik_frame_selftest.cpp (names, order, arm lengths and axes from run51's probe lines) with the bones
// that matter here: the pelvis' turning joint, the hands' twist helpers and a closed fist.
struct AcRig {
    std::vector<std::string> names;
    std::vector<int16_t> parents;
    std::vector<Qs> model, rest;
    int Add(const std::string& name, const char* parent, V3 t, Quat q = {}) {
        int p = -1;
        for (size_t i = 0; parent && i < names.size(); ++i)
            if (names[i] == parent) p = static_cast<int>(i);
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
enum class Legs { Two, Four, Tank };
AcRig MakeAc(Legs legs = Legs::Two) {
    AcRig r;
    r.Add("Master", nullptr, {});
    r.Add("Root", "Master", {});
    r.Add("Pelvis", "Root", {0, 4.6f, 0});
    r.Add("Pelvis_Rot_XYZ", "Pelvis", {0, 4.6f, 0}, AxisAngle({1, 0, 0}, 0.1f));
    for (const char* s : {"L_", "R_"}) {
        const float x = s[0] == 'L' ? 1.0f : -1.0f;
        const std::string p = s;
        if (legs == Legs::Two) {
            r.Add(p + "ThighLink", "Pelvis_Rot_XYZ", {x * 0.6f, 4.5f, 0});
            r.Add(p + "Thigh", (p + "ThighLink").c_str(), {x, 4.4f, 0});
            r.Add("Offset_" + p + "Thigh_EX", (p + "Thigh").c_str(), {x, 4.2f, 0});
            r.Add(p + "Calf", (p + "Thigh").c_str(), {x * 1.1f, 2.4f, -0.3f});
            r.Add(p + "Foot", (p + "Calf").c_str(), {x * 1.1f, 0.4f, 0});
        } else if (legs == Legs::Four) {
            for (const char* f : {"F_", "B_"}) {
                const std::string q = p.substr(0, 1) + f;
                const float z = f[0] == 'F' ? -1.2f : 1.2f;
                r.Add(q + "Thigh", "Pelvis_Rot_XYZ", {x * 0.9f, 4.4f, z});
                r.Add(q + "Calf", (q + "Thigh").c_str(), {x * 3.0f, 4.0f, z * 3});
            }
        }
    }
    r.Add("Root_Rot_XYZ", "Root", {0, 4.8f, 0});
    r.Add("BD_Root", "Root_Rot_XYZ", {0, 4.8f, 0});
    r.Add("Spine", "BD_Root", {0, 5.0f, 0.1f}, AxisAngle({1, 0, 0}, 0.05f));
    r.Add("Spine1", "Spine", {0, 7.2f, 0.2f});
    r.Add("Neck", "Spine1", {0, 8.5f, 0.1f});
    r.Add("Head", "Neck", {0, 8.9f, -0.1f});
    for (int side = 0; side < 2; ++side) {
        const std::string p = side == 0 ? "L_" : "R_";
        const float x = side == 0 ? 1.0f : -1.0f;
        auto at = [&](float px, float py, float pz) { return V3{x * px, py, pz}; };
        const V3 s = at(2.31f, 8.52f, 0.40f);
        const V3 u = UnitOr(at(0.838f, -2.378f, 0.609f), {}), f = UnitOr(at(0.69f, -0.95f, -1.97f), {});
        const V3 e = s + u * 2.594f, w = e + f * 2.320f;
        const V3 h = UnitOr(Cross(u, f), {});
        const Quat qu = FromAxes(u, h, Cross(u, h)), qf = FromAxes(f, h, Cross(f, h));
        r.Add(p + "Clavicle", "Spine1", at(1.657f, 8.506f, 0.405f), AxisAngle({0, 0, 1}, x * 0.1f));
        r.Add(p + "ArmJoint", (p + "Clavicle").c_str(), at(1.667f, 8.506f, 0.405f), AxisAngle({0, 0, 1}, x * 0.1f));
        r.Add(p + "UpperArm", (p + "ArmJoint").c_str(), s, qu);
        r.Add(p + "ForeArm", (p + "UpperArm").c_str(), e, qf);
        r.Add(p + "HandTwist", (p + "ForeArm").c_str(), w, qf);
        r.Add(p + "Wrist", (p + "ForeArm").c_str(), w, qf);
        r.Add("Root_" + p + "Hand", (p + "Wrist").c_str(), w, qf);
        const int hand = r.Add(p + "Hand", ("Root_" + p + "Hand").c_str(), w, qf);
        const V3 along = UnitOr(at(0.25f, -0.39f, -0.88f), {});
        V3 across = at(-0.25f, 0.80f, -0.55f);
        across = UnitOr(across - along * Dot(across, along), {});
        for (int k = 0; k < 5; ++k) {
            const V3 root = w + along * (k == 0 ? 0.2f : 0.66f) + across * (k == 0 ? 0.3f : 0.2f * (2 - k));
            const std::string name = p + "Finger" + std::to_string(k);
            r.Add(name, (p + "Hand").c_str(), root, qf);
            r.Add(name + "1", name.c_str(), root + along * 0.227f, qf);
            r.Add(name + "2", (name + "1").c_str(), root + along * 0.454f, qf);
        }
        // Where the live log has it: unturned in the hand (docs/HAND-RAY.md).
        Qs inHand;
        inHand.t = {0.573f, side == 0 ? -0.212f : 0.212f, 0.175f};
        const Qs gun = Mul(r.model[hand], inHand);
        r.Add(p + "Weapon_00", (p + "Hand").c_str(), gun.t, gun.q);
        r.Add(p + "UpArmTwist", (p + "UpperArm").c_str(), s + u * 1.2f, qu);
    }
    return r;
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

// ---- The player, OpenXR LOCAL ----
Quat GripTurn(V3 fingers, V3 thumb) {
    V3 f[3];
    if (!MakeFrame(fingers, thumb, f)) return {};
    const V3 y = f[0] * -1.0f, z = f[1] * -1.0f;
    return FromAxes(Cross(y, z), y, z);
}

struct World {
    AcRig ac = MakeAc();
    BodyRig rig = MakeBodyRig(ac.names, ac.parents, ac.rest);
    BackRig back = MakeBackRig(ac.names, ac.parents, rig);
    Config vrik = ParseConfig("arms on\nat pose\naim_offset 0 0 0\narm_length 1\narm_stretch 0\n").config;
    PoseConfig cfg = ParsePoseConfig("").config;
    BodySolver solver;
    CarryPoser poser;
    GamePose pose;
    std::vector<Qs> posed;
    SolveReport rep;
    double t = 0;
    float yaw = kPi;  // the view in the model
    bool hands = true, moving = true;
    float legs = 0, spread = 0, twist = 0, lean = 0, shrug = 0;  // the game's legs, pelvis and clavicles, radians
    bool ok = false;

    int Bone(const char* n) const { return FindBone(ac.names, n); }
    // The game's own pose at `t`: legs, a pelvis that turns against the chest and leans, closed fists.
    void Game() {
        std::vector<Qs> l = ac.rest;
        auto turn = [&](const char* b, Quat q) { l[Bone(b)].q = QNorm(QMul(l[Bone(b)].q, q)); };
        turn("Pelvis_Rot_XYZ", QMul(AxisAngle({0, 1, 0}, twist), AxisAngle({1, 0, 0}, lean)));
        turn("L_Thigh", QMul(AxisAngle({1, 0, 0}, legs), AxisAngle({0, 0, 1}, spread)));
        turn("R_Thigh", QMul(AxisAngle({1, 0, 0}, -legs), AxisAngle({0, 0, 1}, -spread)));
        turn("L_Clavicle", AxisAngle({0, 0, 1}, shrug));
        turn("R_Clavicle", AxisAngle({0, 0, 1}, -shrug));
        for (int s = 0; s < 2; ++s)
            for (int f = 1; f < 5; ++f)
                for (int j = 0; j < 3; ++j) l[rig.arm[s].finger[f][j]].q = QMul(l[rig.arm[s].finger[f][j]].q, AxisAngle({0, 1, 0}, 60 * kRad));
        pose.ok = true;
        pose.at = t;
        pose.local = l;
        pose.model = Composed(l, ac.parents);
    }
    SolveInput In() const {
        SolveInput in;
        in.now = t;
        in.pose = &pose;
        in.haveView = in.haveHead = true;
        in.yawRad = yaw;
        in.ref.p = in.head.p = {0, 1.7f, 0};
        for (int s = 0; s < 2; ++s) {
            const float x = s == 0 ? -1.0f : 1.0f, w = moving ? static_cast<float>(t) : 0.0f;
            in.hand[s] = in.aiming[s] = hands;
            in.grip[s].p = {x * (0.24f + 0.05f * std::sin(3 * w)), 1.32f + 0.12f * std::sin(2 * w + s), -0.28f + 0.06f * std::cos(4 * w)};
            in.grip[s].q = QMul(GripTurn({0, 0, -1}, {0, 1, 0}), AxisAngle({1, 0, 0}, -0.5f));
            in.aim[s].p = in.grip[s].p;
            in.aim[s].q = QMul(AxisAngle({0, 1, 0}, 0.2f * std::sin(2 * w)), AxisAngle({1, 0, 0}, 0.15f * std::sin(3 * w)));
        }
        return in;
    }
    // As body/Vrik.cpp does it.
    void Frame(const Carry* carry, float dt = 1 / 90.0f) {
        t += dt;
        Game();
        SolveInput in = In();
        poser.Update(cfg, carry, Ms(), t);
        for (int s = 0; s < 2; ++s) in.empty[s] = poser.Empty(s);
        ok = solver.Step(rig, vrik, in, &posed, &rep);
        if (poser.Busy()) {
            if (!ok) posed = pose.model;
            ok |= poser.Apply(back, rig, cfg, vrik, pose.model, &posed);
        }
    }
    uint64_t Ms() const { return 1000 + static_cast<uint64_t>(t * 1000); }
    // A weapon's bone in the chest's own frame.
    Qs AtChest(int w) const { return LocalFromModel(posed[back.chest], posed[rig.arm[w].weapon]); }
};

Carry Said(const World& w, Place left, Place right, float way = 1.0f) {
    Carry c;
    c.tickMs = w.Ms();
    c.weapon[0] = {left, 0, way};
    c.weapon[1] = {right, 1, way};
    return c;
}
V3 Barrel(const World& w, int side, const Qs& gun) { return Rot(QMul(gun.q, rv::aim::BarrelInBone(w.vrik.barrel, w.vrik.barrelUp, side)), {1, 0, 0}); }
V3 Top(const World& w, int side, const Qs& gun) { return Rot(QMul(gun.q, rv::aim::BarrelInBone(w.vrik.barrel, w.vrik.barrelUp, side)), {0, 1, 0}); }

// The least distance between two segments, sampled (the numbers here are decimetres apart).
float Apart(V3 a0, V3 a1, V3 b0, V3 b1) {
    float least = 1e9f;
    for (int i = 0; i <= 40; ++i)
        for (int k = 0; k <= 40; ++k) least = std::min(least, Len(Lerp(a0, a1, i / 40.0f) - Lerp(b0, b1, k / 40.0f)));
    return least;
}
// A gun as long as the longest, about its grip: its body lies on the upper side (run62, the muzzle at 1.30, 1.40 in the bone).
struct Gun {
    V3 stock, muzzle;
};
Gun GunOf(const World& w, int side) {
    const Qs bone = w.posed[w.rig.arm[side].weapon];
    const V3 middle = bone.t + Top(w, side, bone) * 0.7f, along = Barrel(w, side, bone);
    return {middle - along * 1.0f, middle + along * 3.0f};
}

// A weapon on the back of an AC on any legs, that stands and may crouch or lean; how long the weapon is, is told or not.
struct Hung {
    rv::legged::Ac ac;
    BodyRig rig;
    BackRig back;
    Config vrik = ParseConfig("arms on\nat pose\naim_offset 0 0 0\narm_length 1\narm_stretch 0\n").config;
    PoseConfig cfg = ParsePoseConfig("").config;
    CarryPoser poser;
    WeaponSize size[2];
    std::vector<Qs> posed;
    double t = 0;
    float sink = 0, lean = 0;  // metres down, radians forward
    explicit Hung(rv::legs::Kind kind)
        : ac(rv::legged::Make(kind, rv::legged::Near(kind))), rig(MakeBodyRig(ac.names, ac.parents, ac.rest)), back(MakeBackRig(ac.names, ac.parents, rig)) {}
    void Long(float ahead, float up = 0.5f) {
        for (WeaponSize& s : size) s = {true, true, {ahead, up, 0}, 200};
    }
    void Frame(Place place, float way, float dt = 1 / 90.0f) {
        t += dt;
        std::vector<Qs> game = ac.model;
        const V3 hips = ac.model[rig.spine].t;
        for (int b : Subtree(rig.parents, rig.spine)) {
            const Quat q = AxisAngle({1, 0, 0}, -lean);  // (the front is -Z)
            game[b].t = hips + Rot(q, game[b].t - hips) - V3{0, sink, 0};
            game[b].q = QNorm(QMul(q, game[b].q));
        }
        Carry c;
        c.tickMs = Ms();
        c.weapon[0] = {place, 0, way};
        c.weapon[1] = {place, 1, way};
        poser.Update(cfg, &c, Ms(), t);
        posed = game;
        poser.Apply(back, rig, cfg, vrik, game, &posed, size);
    }
    uint64_t Ms() const { return 1000 + static_cast<uint64_t>(t * 1000); }
    const Qs& Bone(int w) const { return posed[rig.arm[w].weapon]; }
    Quat BarrelOf(int w) const { return QMul(Bone(w).q, rv::aim::BarrelInBone(vrik.barrel, vrik.barrelUp, w)); }
    float EndUp(int w, V3 end) const { return Bone(w).t.y + Rot(BarrelOf(w), end).y; }
};
rv::bridge::ModelPoint Point(int id, float x, float y, float z) {
    rv::bridge::ModelPoint p;
    p.id = id;
    p.at[0] = x, p.at[1] = y, p.at[2] = z;
    return p;
}
}  // namespace

int main() {
    // ---- The skeleton ----
    {
        World w;
        Check(w.back.ok && w.back.chest == w.Bone("Spine1") && Len(w.back.shoulder[0] - V3{2.31f, 1.32f, 0.2f}) < 0.01f && Len(w.back.shoulder[1] - V3{-2.31f, 1.32f, 0.2f}) < 0.01f,
              "the back: the chest, and where both shoulders are on it");
        Check(w.back.below[w.Bone("L_Wrist")] == 1 && w.back.below[w.Bone("L_HandTwist")] == 1 && w.back.below[w.Bone("L_Hand")] == 2 &&
                  w.back.below[w.Bone("R_Weapon_00")] == 4 && w.back.below[w.Bone("L_ForeArm")] == 0 && w.back.below[w.Bone("L_Thigh")] == 0,
              "the bones below each elbow, those with the hand apart from those with the wrist");
        bool same = true;
        for (const Legs legs : {Legs::Four, Legs::Tank}) {
            const AcRig ac = MakeAc(legs);
            const BackRig b = MakeBackRig(ac.names, ac.parents, MakeBodyRig(ac.names, ac.parents, ac.rest));
            for (int side = 0; b.ok && side < 2; ++side) same = same && Len(AtBack(b, ac.model, side, w.cfg).at.t - AtBack(w.back, w.ac.model, side, w.cfg).at.t) < 1e-4f;
            same = same && b.ok;
        }
        Check(same, "four legs and a tank carry them at the same place: the legs do not matter");
        std::vector<std::string> none = w.ac.names;
        for (std::string& n : none)
            if (n.find("L_") == 0) n = "X_" + n.substr(2);
        Check(!MakeBackRig(none, w.ac.parents, MakeBodyRig(none, w.ac.parents, w.ac.rest)).ok, "a skeleton without two arms: no back to hang a weapon on, and it says so");
    }

    // ---- The place ----
    {
        World w;
        Carry c = Said(w, Place::Holster, Place::Holster);
        double head = 1e9, arm = 1e9, chest = 1e9, high = -1e9;
        for (int i = 0; i < 400; ++i) {
            c.tickMs = w.Ms(), w.Frame(&c);
            if (i < 30) continue;
            for (int s = 0; s < 2; ++s) {
                const Gun g = GunOf(w, s);
                const ArmBones& a = w.rig.arm[s];
                head = std::min(head, static_cast<double>(Apart(g.stock, g.muzzle, w.posed[w.Bone("Neck")].t, w.posed[w.Bone("Head")].t + V3{0, 0.5f, 0})));
                arm = std::min(arm, static_cast<double>(std::min(Apart(g.stock, g.muzzle, w.posed[a.upper].t, w.posed[a.fore].t), Apart(g.stock, g.muzzle, w.posed[a.fore].t, w.posed[a.wrist].t))));
                chest = std::min(chest, static_cast<double>(Apart(g.stock, g.muzzle, w.posed[w.Bone("Spine")].t, w.posed[w.Bone("Neck")].t)));
                high = std::max(high, static_cast<double>(std::max(g.stock.y, g.muzzle.y) - w.posed[a.upper].t.y));
            }
        }
        for (int s = 0; s < 2; ++s) {
            const Qs gun = w.posed[w.rig.arm[s].weapon];
            const V3 b = Barrel(w, s, gun), top = Top(w, s, gun), joint = w.ac.model[w.rig.arm[s].upper].t;
            const float out = s == 0 ? 1.0f : -1.0f;  // the model's left is +X, its front -Z
            std::printf("      %s: the grip (%.2f,%.2f,%.2f), the barrel (%.2f,%.2f,%.2f), its upper side (%.2f,%.2f,%.2f)\n", s ? "right" : "left", gun.t.x,
                        gun.t.y, gun.t.z, b.x, b.y, b.z, top.x, top.y, top.z);
            Check(gun.t.x * out > 1.2f && gun.t.x * out < 2.3f && gun.t.y < joint.y - 0.8f && gun.t.z > joint.z + 1.8f && b.y < -0.95f && b.z > 0.05f && b.z < 0.4f && top.x * out > 0.9f,
                  "behind the shoulder and below it, the barrel down and slightly back, its upper side outward");
        }
        std::printf("      the gun's middle line: %.2f m from the head and neck, %.2f from its arm, %.2f from the spine, at most %.2f above the shoulder\n", head, arm, chest, high);
        Check(head > 2 && arm > 1.2 && chest > 1.8, "it keeps clear of the head, the back and the arm on that side, the hands moving in front");
        Check(high < 0.3, "... and lies under the shoulder weapon, which is a metre above the shoulder (run68)");
        World still;
        still.moving = false;
        for (int i = 0; i < 60; ++i) c.tickMs = still.Ms(), still.Frame(&c);
        const Qs l = still.posed[still.rig.arm[0].weapon], r = still.posed[still.rig.arm[1].weapon];
        const V3 bl = Barrel(still, 0, l), br = Barrel(still, 1, r);
        Check(Len(V3{-l.t.x, l.t.y, l.t.z} - r.t) < 0.02f && Len(V3{-bl.x, bl.y, bl.z} - br) < 0.02f, "the two sides are mirrored");
        PoseConfig turned = w.cfg;
        turned.hang[0][1] = turned.hang[1][1] = 30, turned.hang[0][2] = turned.hang[1][2] = 40;
        for (int s = 0; s < 2; ++s) {
            const BackPlace p = AtBack(w.back, w.ac.model, s, turned);
            const V3 b = Rot(p.at.q, {1, 0, 0}), top = Rot(p.at.q, {0, 1, 0});
            Check(b.y < -0.95f && Dot(b, p.outward) < -0.05f && Dot(top, p.outward) > 0.6f, "yaw and roll turn it outward, on both sides alike");
        }
        // Another barrel axis in rubiconvr_vrik.txt, and a weapon behind the other shoulder.
        World o;
        o.vrik.barrel = -3, o.vrik.barrelUp = 1;
        Carry cross;
        cross.weapon[1] = {Place::Holster, 0, 1.0f};
        for (int i = 0; i < 60; ++i) cross.tickMs = o.Ms(), o.Frame(&cross);
        const Qs g = o.posed[o.rig.arm[1].weapon];
        Check(Barrel(o, 1, g).y < -0.95f && g.t.x > 1.2f && g.t.z > 2 && Len(LocalFromModel(o.posed[o.rig.arm[0].hand], o.posed[o.rig.arm[0].weapon]).t) < 0.7f,
              "the right gun behind the LEFT shoulder hangs the same way, and the left weapon stays in its hand");
    }

    // ---- A weapon longer than the height it hangs at ----
    {
        using rv::legs::Kind;
        const struct {
            Kind kind;
            const char* name;
        } kinds[] = {{Kind::Two, "two legs"}, {Kind::Reverse, "reverse joints"}, {Kind::Four, "four legs"}, {Kind::Tank, "a tank"}};
        bool clear = true, same = true, there = true;
        double before = 1e9;
        for (const auto& k : kinds) {
            std::string row;
            for (const float length : {0.9f, 3.58f, 5.0f, 6.5f, 8.5f}) {
                Hung with(k.kind), without(k.kind);
                with.Long(length);
                for (int i = 0; i < 3; ++i) with.Frame(Place::Holster, 1), without.Frame(Place::Holster, 1);
                float lean = 0;
                for (int w = 0; w < 2; ++w) {
                    const V3 end = with.size[w].end;
                    const float was = without.EndUp(w, end), now = with.EndUp(w, end);
                    lean = AngleBetween(Rot(with.BarrelOf(w), {1, 0, 0}), Rot(without.BarrelOf(w), {1, 0, 0})) / kRad;
                    before = std::min(before, static_cast<double>(was));
                    clear = clear && now > 0.499f;
                    there = there && Len(with.Bone(w).t - without.Bone(w).t) < 1e-4f;
                    if (was >= 0.5f) same = same && std::memcmp(&with.Bone(w), &without.Bone(w), sizeof(Qs)) == 0;
                    else same = same && now < 0.51f;  // no further than it has to
                }
                char t[64];
                std::snprintf(t, sizeof(t), "  %.2f m: %3.0f deg", length, lean);
                row += t;
            }
            std::printf("      %-14s leans further back by%s\n", k.name, row.c_str());
        }
        Check(before < -2, "as it was, an 8.5 m weapon's end is more than 2 m under a tank's ground");
        Check(clear, "on every kind of legs, up to 8.5 m long: its end half a metre over the ground");
        Check(there, "... by the same grip, in the same place");
        Check(same, "... one that hangs free is where it was, to the bit; the others lean no further than they have to");
        {
            Hung rifle(Kind::Tank), unknown(Kind::Tank), off(Kind::Tank), asIs(Kind::Tank);
            rifle.Long(3.58f);
            off.Long(8.5f);
            off.cfg = ParsePoseConfig("ground off\n").config;
            for (int i = 0; i < 3; ++i) rifle.Frame(Place::Holster, 1), unknown.Frame(Place::Holster, 1), off.Frame(Place::Holster, 1), asIs.Frame(Place::Holster, 1);
            Check(std::memcmp(&rifle.Bone(1), &asIs.Bone(1), sizeof(Qs)) == 0, "the rifle of the test runs hangs on a tank as it did");
            Check(std::memcmp(&off.Bone(1), &asIs.Bone(1), sizeof(Qs)) == 0 && std::memcmp(&unknown.Bone(0), &asIs.Bone(0), sizeof(Qs)) == 0, "`ground off`, or a length not known: as it was");
            Check(off.poser.Text(off.back).find("leaning") == std::string::npos, "... and the log says nothing of leaning");
        }
        {
            // Stowed and drawn again, both ways in a fifth of a second.
            Hung a(Kind::Tank), b(Kind::Tank);
            a.Long(8.5f);
            double lowest = 1e9, step = 0, plain = 0;
            V3 was = {}, wasB = {};
            for (int i = 0; i < 60; ++i) {
                const float way = std::min(1.0f, static_cast<float>(i % 30) / 18.0f);
                const Place p = i < 30 ? Place::Holster : Place::Hand;
                a.Frame(p, way), b.Frame(p, way);
                if (i && i != 30) step = std::max(step, static_cast<double>(Len(a.Bone(1).t - was))), plain = std::max(plain, static_cast<double>(Len(b.Bone(1).t - wasB)));
                was = a.Bone(1).t, wasB = b.Bone(1).t;
                if (a.poser.Away(1) >= kClearFrom) lowest = std::min(lowest, static_cast<double>(a.EndUp(1, a.size[1].end)));
            }
            std::printf("      the way: its end no lower than %.2f m; the grip moves %.2f m a frame at most (%.2f as it was)\n", lowest, step, plain);
            Check(lowest > 0.499, "on its way to the back and to the hand: over the ground from four tenths of it on");
            CheckUnder(step, 1.0, "... and no jump: metres the grip moves in a frame");
            Check(std::memcmp(&a.Bone(1), &b.Bone(1), sizeof(Qs)) == 0, "... and in the hand it is the hand's");
        }
        {
            // The legs give way by two metres in a quarter of a second and come up again; the chest rocks to and fro.
            Hung a(Kind::Two);
            a.Long(7.8f);
            double lowest = 1e9, turn = 0;
            Quat was;
            bool said = false;
            for (int i = 0; i < 360; ++i) {
                const double x = a.t;
                a.sink = static_cast<float>(x < 1 ? 0 : x < 1.25 ? 8 * (x - 1) : x < 2 ? 2 : x < 2.25 ? 8 * (2.25 - x) : 0);
                a.lean = static_cast<float>(0.35 * std::sin(5 * x));
                const Quat chest = a.posed.empty() ? Quat{} : a.posed[a.back.chest].q;
                a.Frame(Place::Holster, 1);
                lowest = std::min(lowest, static_cast<double>(a.EndUp(0, a.size[0].end)));
                if (i) turn = std::max(turn, static_cast<double>((AngleBetween(Rot(was, {1, 0, 0}), Rot(a.BarrelOf(0), {1, 0, 0})) - QAngle(chest, a.posed[a.back.chest].q)) / kRad));
                was = a.BarrelOf(0);
                said |= a.poser.Text(a.back).find("deg further to stay off the ground") != std::string::npos;
            }
            Check(lowest > 0.499, "crouching and leaning: never lower than half a metre");
            CheckUnder(turn, 240 / 90.0 + 0.1, "... it swings, and does not snap: degrees a frame beside the chest's own");
            Check(said, "... and the log says how far it leans");
        }
        {
            // Lower than at rest, as in play (run76, run80: by up to 2.5 m).
            Hung a(Kind::Tank);
            a.Long(3.58f);
            a.sink = 2;
            for (int i = 0; i < 3; ++i) a.Frame(Place::Holster, 1);
            const float lean = AngleBetween(Rot(a.BarrelOf(1), {1, 0, 0}), V3{0, -1, 0}) / kRad;
            std::printf("      a tank 2 m lower: the rifle's grip %.2f m up, its barrel %.0f deg from straight down\n", a.Bone(1).t.y, lean);
            Check(a.EndUp(1, a.size[1].end) > 0.499f && a.EndUp(0, a.size[0].end) > 0.499f && lean > 15, "a tank that stands 2 m lower: the rifle leans too, over the ground");
        }
        {
            // `hang` some other way.
            Hung a(Kind::Tank);
            a.Long(8.0f);
            a.cfg = ParsePoseConfig("hang 70 0 90\nground 1\n").config;
            a.Frame(Place::Holster, 1);
            const V3 b = Rot(a.BarrelOf(1), {1, 0, 0});
            Check(a.EndUp(1, a.size[1].end) > 0.999f && Dot(b, a.back.fwd) > 0.3f, "one asked to hang forward leans forward; `ground 1`: a metre");
            Hung up(Kind::Tank), as(Kind::Tank);
            up.Long(8.0f);
            up.cfg = as.cfg = ParsePoseConfig("hang -80 0 90\n").config;
            up.Frame(Place::Holster, 1), as.Frame(Place::Holster, 1);
            Check(std::memcmp(&up.Bone(1), &as.Bone(1), sizeof(Qs)) == 0, "one that points up stays as it is");
        }
        // ---- How long it is ----
        rv::bridge::ModelPiece p;
        p.points = {Point(10, 0, 0.81f, -0.32f), Point(200, 0, 0.50f, -3.58f), Point(300, 0, 0.50f, -3.58f), Point(800, 0, -0.35f, -1.47f), Point(1, 0, 0, -10), Point(2, 0, 0, -20), Point(9, 0, NAN, -4)};
        WeaponSize s = SizeOfWeapon(p, true);
        Check(s.known && s.gun && s.point == 200 && s.end.x == 3.58f && s.end.y == 0.5f, "the rifle's points: 3.58 m ahead of its grip; marks at 10 and 20 m and a broken one are not it");
        p.points = {Point(10, 0.54f, 0.16f, 0.06f), Point(300, 0.52f, -0.20f, -1.36f)};
        s = SizeOfWeapon(p, false);
        Check(s.known && !s.gun && std::fabs(s.end.x - 1.47f) < 0.01f && s.end.y == 0, "the pulse blade's, whichever way it stands: at most 1.47 m");
        p.points = {Point(800, 0, 0.1f, 2.0f), Point(5, 3, 0, -4)};
        Check(!SizeOfWeapon(p, true).known && !SizeOfWeapon({}, false).known, "a gun with nothing ahead of its grip, or no points: not known");
        SizeWatch look;
        rv::bridge::ModelPiece rifle, folded;
        rifle.points = {Point(200, 0, 0.50f, -3.58f)};
        folded.points = {Point(200, 0, 0.2f, -1.1f)};
        Check(look.Wants(10020100, 1, true) && !look.Look(&folded) && !look.Look(&rifle) && !look.Now().known && look.Look(&rifle) && look.Now().end.x == 3.58f && !look.Wants(10020100, 1, true),
              "being put together: known when two looks agree, and then not asked again");
        Check(!look.Wants(0, 0, false) && look.Now().known, "a look that saw nothing: what is known stands");
        Check(look.Wants(10020200, 1, true) && !look.Now().known, "another weapon: asked anew");
        for (int i = 0; i < SizeWatch::kTries; ++i) look.Look(nullptr);
        Check(look.GaveUp() && !look.Wants(10020200, 1, true) && SizeText(look.Now()).find("not known") != std::string::npos, "one that cannot be read is given up after a quarter of a minute, and said");
    }

    // ---- On the chest while the AC turns, walks and boosts ----
    {
        World w;
        Carry c = Said(w, Place::Holster, Place::Holster);
        for (int i = 0; i < 60; ++i) c.tickMs = w.Ms(), w.Frame(&c);
        const Qs first[2] = {w.AtChest(0), w.AtChest(1)};
        double drift = 0, turned = 0, worldDrift = 0, torso = 0;
        V3 ac{120, 5, -300};
        for (int i = 0; i < 900; ++i) {
            const float k = i / 90.0f;
            w.twist = 1.6f * std::sin(k * 1.3f);  // the legs turn right round under the chest ...
            w.lean = 0.5f * std::sin(k * 2.1f);   // ... the body leans into its boosts ...
            w.legs = 0.7f * std::sin(k * 5);      // ... the legs run ...
            w.shrug = 0.4f * std::sin(k * 3);     // ... and the clavicles go along with the arms
            w.yaw = kPi + 2.5f * std::sin(k * 0.8f);
            c.tickMs = w.Ms();
            w.Frame(&c);
            torso = std::max(torso, static_cast<double>(QAngle(w.posed[w.back.chest].q, w.ac.model[w.back.chest].q) / kRad));
            ac = ac + V3{0.6f, 0.2f, 2.1f};  // 200 m/s
            const Quat facing = AxisAngle({0, 1, 0}, k * 2.0f);
            for (int s = 0; s < 2; ++s) {
                const QsDiff d = Diff(w.AtChest(s), first[s]);
                drift = std::max(drift, static_cast<double>(d.metres));
                turned = std::max(turned, static_cast<double>(d.radians / kRad));
                Qs place;
                place.t = ac, place.q = facing;
                const Qs gun = Mul(place, w.posed[w.rig.arm[s].weapon]), chest = Mul(place, w.posed[w.back.chest]);
                worldDrift = std::max(worldDrift, static_cast<double>(std::fabs(Len(gun.t - chest.t) - Len(first[s].t))));
            }
        }
        std::printf("      the chest turned up to %.0f deg from its rest\n", torso);
        CheckUnder(drift * 1000, 2, "turning, leaning, running, boosting at 200 m/s for 10 s: the grip's most drift from the chest, mm");
        CheckUnder(turned, 0.2, "... and its most turn against it, deg");
        CheckUnder(worldDrift * 1000, 3, "... the same in the world, mm");
        Check(torso > 15, "... while the chest itself does turn with the pilot's");
    }

    // ---- The way ----
    {
        // Every kind of change, both weapons, the hands moving: how far a weapon jumps in one frame.
        World w;
        Carry c = Said(w, Place::Hand, Place::Hand);
        for (int i = 0; i < 90; ++i) c.tickMs = w.Ms(), w.Frame(&c);
        Qs before[2] = {w.posed[w.rig.arm[0].weapon], w.posed[w.rig.arm[1].weapon]};
        double metres = 0, deg = 0, perSecond = 0;
        const char* at = "";
        const char* now = "";
        int stowed = 0, inHands = 0;
        auto go = [&](const char* name, int frames, float dt, auto&& say) {
            now = name;
            for (int i = 0; i < frames; ++i) {
                Carry x = c;
                x.tickMs = w.Ms();
                const Carry* give = say(i, &x) ? &x : nullptr;
                w.Frame(give, dt);
                for (int s = 0; s < 2; ++s) {
                    const Qs gun = w.posed[w.rig.arm[s].weapon];
                    const QsDiff d = Diff(gun, before[s]);
                    if (d.metres > metres) metres = d.metres, at = now;
                    deg = std::max(deg, static_cast<double>(d.radians / kRad));
                    perSecond = std::max(perSecond, static_cast<double>(d.metres / dt));
                    before[s] = gun;
                    stowed += w.poser.Away(s) >= 1;
                    inHands += w.poser.InHand(s);
                }
            }
        };
        const float f = 1 / 90.0f;
        auto way = [&](int i, float seconds) { return std::min(i * f / seconds, 1.0f); };
        go("both stowed in 0.25 s", 45, f, [&](int i, Carry* x) { x->weapon[0] = {Place::Holster, 0, way(i, 0.25f)}, x->weapon[1] = {Place::Holster, 1, way(i, 0.25f)}; return true; });
        Check(w.poser.Away(0) == 1 && w.poser.Away(1) == 1, "stowed: both are on the back");
        go("both drawn in 0.25 s", 45, f, [&](int i, Carry* x) { x->weapon[0].way = x->weapon[1].way = way(i, 0.25f); return true; });
        Check(w.poser.InHand(0) && w.poser.InHand(1) && !w.poser.Busy(), "drawn: both are in their hands");
        go("a change of mind half way", 60, f, [&](int i, Carry* x) {
            for (int s = 0; s < 2; ++s) x->weapon[s] = {i < 12 || i > 24 ? Place::Holster : Place::Hand, static_cast<uint8_t>(s), way(i < 12 ? i : i > 24 ? i - 25 : i - 12, 0.25f)};
            return true;
        });
        Check(w.poser.Away(0) == 1, "... and it ends on the back");
        // Turned back on its way, as carry/CarryFlow.h says it: 1 - way, from the same place.
        go("turned back at a third of the way", 60, f, [&](int i, Carry* x) {
            const float third = 0.33f;
            for (int s = 0; s < 2; ++s)
                x->weapon[s] = i * f / 0.2f < third ? Weapon{Place::Hand, static_cast<uint8_t>(s), way(i, 0.2f)}
                                                    : Weapon{Place::Holster, static_cast<uint8_t>(s), std::min(1 - third + (i - third * 0.2f / f) * f / 0.2f, 1.0f)};
            return true;
        });
        Check(w.poser.Away(0) == 1, "... and it is on the back again");
        go("to the other shoulder", 120, f, [&](int, Carry* x) { x->weapon[0] = {Place::Holster, 1, 1.0f}, x->weapon[1] = {Place::Holster, 1, 1.0f}; return true; });
        go("the Carry gone", 60, f, [&](int, Carry*) { return false; });
        Check(w.poser.InHand(0) && w.poser.InHand(1), "nobody says where the weapons are: in the hands");
        go("a Carry that says it is there at once", 30, f, [&](int, Carry* x) { x->weapon[0] = {Place::Holster, 0, 1.0f}; return true; });
        go("... and gone", 40, f, [&](int, Carry*) { return false; });
        w.cfg.show[0] = w.cfg.show[1] = true;
        go("show both", 60, f, [&](int, Carry*) { return false; });
        Check(w.poser.Away(0) == 1 && w.poser.Away(1) == 1, "show both: stowed without any hands' part");
        w.cfg.show[0] = w.cfg.show[1] = false;
        go("show off", 60, f, [&](int, Carry*) { return false; });
        w.hands = false;
        w.cfg.show[1] = true;
        go("the controllers lost", 120, f, [&](int, Carry*) { return false; });
        Check(w.ok && w.poser.Away(1) == 1, "the controllers lost: the arms are the game's, the stowed weapon stays on the back");
        std::printf("      the most: %.3f m in one frame (%s), %.1f deg, %.1f m/s\n", metres, at, deg, perSecond);
        CheckUnder(metres, 1.10, "over all of that, the most a weapon moves between two frames at 90 Hz, m");
        CheckUnder(deg, 26.5, "... and turns, deg (16 its own, 10 the arm's)");
        Check(stowed > 100 && inHands > 100, "... and it was on the back and in the hands in between");
    }
    {
        // A plain stow and draw with still hands: the numbers of the way alone.
        World w;
        w.moving = false;
        Carry c = Said(w, Place::Hand, Place::Hand);
        for (int i = 0; i < 90; ++i) c.tickMs = w.Ms(), w.Frame(&c);
        for (const Place to : {Place::Holster, Place::Hand}) {
            double metres = 0, deg = 0, head = 1e9, chest = 1e9, over = -1e9;
            Qs before = w.posed[w.rig.arm[1].weapon];
            const V3 from = before.t, shoulder = AtBack(w.back, w.posed, 1, w.cfg).shoulder;
            for (int i = 0; i < 40; ++i) {
                c = Said(w, Place::Hand, to, std::min(i / 90.0f / 0.25f, 1.0f));
                c.weapon[0].way = 1;
                w.Frame(&c);
                const Qs gun = w.posed[w.rig.arm[1].weapon];
                const QsDiff d = Diff(gun, before);
                metres = std::max(metres, static_cast<double>(d.metres));
                deg = std::max(deg, static_cast<double>(d.radians / kRad));
                const V3 middle = Lerp(before.t, gun.t, 0.5f);
                head = std::min(head, static_cast<double>(Apart(before.t, gun.t, w.posed[w.Bone("Neck")].t, w.posed[w.Bone("Head")].t + V3{0, 0.5f, 0})));
                chest = std::min(chest, static_cast<double>(Apart(before.t, gun.t, w.posed[w.Bone("Spine")].t, w.posed[w.Bone("Neck")].t)));
                if (std::fabs(middle.z - shoulder.z) < 0.6f) over = std::max(over, static_cast<double>(middle.y - shoulder.y));
                before = gun;
            }
            std::printf("      %s in 0.25 s over %.2f m, from a hand ahead: %.3f m and %.1f deg in one frame at most, %.2f m over the shoulder, %.2f from the head, %.2f from the spine\n",
                        to == Place::Holster ? "stowed" : "drawn", Len(before.t - from), metres, deg, over, head, chest);
            CheckUnder(metres, 0.16 * Len(before.t - from) + 0.05, "still hands, a 0.25 s way: the most metres in one frame");
            CheckUnder(deg, 16.1, "... and degrees");
            Check(over > 0.7 && head > 1.2 && chest > 1.5, "... and it goes over the shoulder, never through the body or the head");
        }
        {
            // As a stow really is: the hand beside the neck, a bit above and behind the shoulder's line. Straight, and short.
            const BackPlace at = AtBack(w.back, w.ac.model, 1, w.cfg);
            for (const float ahead : {-1.0f, -0.05f, 0.0f, 0.05f, 0.3f}) {
                Qs hand;
                hand.t = at.shoulder + at.up * 1.5f + at.fwd * ahead - at.outward * 0.9f;
                double off = 0, step = 0;
                V3 last = hand.t;
                for (int i = 1; i <= 100; ++i) {
                    const Qs x = OnTheWay(hand, at.at, i / 100.0f, at, w.cfg.arc);
                    off = std::max(off, static_cast<double>(Len(x.t - Lerp(hand.t, at.at.t, i / 100.0f))));
                    step = std::max(step, static_cast<double>(Len(x.t - last)) * 100 / Len(at.at.t - hand.t));
                    last = x.t;
                }
                Check(off < 0.35 && step < 1.6, "from a hand beside the neck the way is all but straight, wherever the shoulder's line is");
            }
            // The same hand a centimetre further ahead or back: no other way.
            double jump = 0;
            for (int k = 0; k < 400; ++k)
                for (int i = 0; i <= 20; ++i) {
                    Qs a, b;
                    a.t = at.shoulder + at.up * -1.0f + at.fwd * (-1.0f + 0.01f * k) - at.outward * 0.4f;
                    b.t = a.t + at.fwd * 0.01f;
                    jump = std::max(jump, static_cast<double>(Len(OnTheWay(a, at.at, i / 20.0f, at, w.cfg.arc).t - OnTheWay(b, at.at, i / 20.0f, at, w.cfg.arc).t)));
                }
            CheckUnder(jump * 100, 8, "a hand that moves a centimetre on the way: the weapon moves at most so many");
        }
        // A hitch: a third of a second without a frame, then on.
        c = Said(w, Place::Hand, Place::Holster, 0.2f);
        w.Frame(&c);
        const Qs a = w.posed[w.rig.arm[1].weapon];
        c = Said(w, Place::Hand, Place::Holster, 1.0f);
        w.Frame(&c, 0.33f);
        CheckUnder(w.poser.Away(1), kFastest * kMostStep + 0.05, "a third of a second lost: the way goes on from there, not at its end");
        for (int i = 0; i < 30; ++i) c.tickMs = w.Ms(), w.Frame(&c);
        Check(w.poser.Away(1) == 1 && Len(w.posed[w.rig.arm[1].weapon].t - a.t) > 1, "... and arrives");
        c.tickMs = w.Ms() - kCarryMs - 100;
        w.Frame(&c);
        w.Frame(&c);
        Check(w.poser.Away(1) < 1 && w.poser.Away(1) > 0.9f, "a Carry over half a second old is not believed; the weapon starts back, it does not jump");
        c.tickMs = w.Ms();
        for (int i = 0; i < 12; ++i) c.tickMs = w.Ms(), w.Frame(&c);
        Check(w.poser.Away(1) == 1, "... and is on the back again as soon as a new one says so");
        // Begun again in the middle of a draw from behind the left shoulder: it comes from there.
        w.poser.Reset();
        c = Said(w, Place::Hand, Place::Hand, 0.1f);
        c.weapon[0].way = 1;
        c.weapon[1].from = 0;
        w.Frame(&c);
        Check(w.posed[w.rig.arm[1].weapon].t.x > 0.8f, "a draw already under way comes from the side it says, here the other one");
        w.poser.Reset();
        c = Said(w, Place::Hand, Place::Holster);
        w.Frame(&c);
        Check(w.poser.Away(1) == 1 && w.poser.InHand(0), "after a menu it is on the back at once: nothing flies");
    }

    // ---- Nothing else moves; the empty hand ----
    {
        World with, without;
        double other = 0;
        int otherBone = -1;
        bool same = true, aimedAlways = true, gripWhenEmpty = true;
        double off = 0;
        for (int i = 0; i < 400; ++i) {
            Carry c = Said(with, i > 100 && i < 250 ? Place::Holster : Place::Hand, Place::Hand);
            c.weapon[0].way = i > 100 && i < 250 ? std::min((i - 101) / 20.0f, 1.0f) : i >= 250 ? std::min((i - 250) / 20.0f, 1.0f) : 1.0f;
            with.Frame(&c);
            without.t = with.t;
            without.Game();
            SolveInput in = without.In();
            in.empty[0] = with.poser.Empty(0);
            without.solver.Step(without.rig, without.vrik, in, &without.posed, &without.rep);
            for (int b = 0; b < with.rig.n; ++b) {
                const bool mine = IsUnder(with.ac.parents, b, with.rig.arm[0].weapon) ||
                                  (with.ac.names[b].compare(0, 8, "L_Finger") == 0);
                const QsDiff d = Diff(with.posed[b], without.posed[b]);
                const bool eq = std::memcmp(&with.posed[b], &without.posed[b], sizeof(Qs)) == 0;
                if (!mine && d.metres + d.radians > other) other = d.metres + d.radians, otherBone = b;
                if (!mine) same = same && eq;
                if (!with.poser.Busy()) same = same && eq;
            }
            if (i > 60) {
                aimedAlways = aimedAlways && with.rep.arm[1].aimed;
                if (i > 101 && i < 250) gripWhenEmpty = gripWhenEmpty && !with.rep.arm[0].aimed;
                if (i > 300) off = std::max(off, static_cast<double>(with.rep.arm[0].offDeg));
            }
        }
        std::printf("      the most any other bone differs: %.6f%s%s\n", other, otherBone < 0 ? "" : " at ", otherBone < 0 ? "" : with.ac.names[otherBone].c_str());
        Check(same, "the left weapon stowed and drawn: byte for byte, no bone but it and that hand's fingers differs");
        Check(gripWhenEmpty && aimedAlways, "the empty hand follows the grip, the other one goes on aiming");
        CheckUnder(off, 2.0, "drawn again, the barrel is back on the controller's ray, deg off");

        World f;
        Carry c = Said(f, Place::Holster, Place::Hand);
        for (int i = 0; i < 90; ++i) c.tickMs = f.Ms(), f.Frame(&c);
        auto bent = [&](int side, const std::vector<Qs>& m) { return QAngle(LocalFromModel(m[f.rig.arm[side].hand], m[f.rig.arm[side].finger[2][0]]).q, f.rig.restLocal[f.rig.arm[side].finger[2][0]].q) / kRad; };
        std::printf("      a finger from the rest pose: %.1f deg in the full hand, %.1f in the empty one\n", bent(1, f.posed), bent(0, f.posed));
        Check(std::fabs(bent(1, f.posed) - 60) < 1 && std::fabs(bent(0, f.posed) - 30) < 1, "the empty hand's fingers are half open, the full one's as the game has them");
        const int tip = f.rig.arm[0].finger[2][2], mid = f.rig.arm[0].finger[2][1];
        Check(std::fabs(Len(f.posed[tip].t - f.posed[mid].t) - 0.227f) < 1e-3f, "... and keep their lengths");
    }

    // ---- Into the pose's arrays and back out of them ----
    {
        World w;
        Ledger ledger;
        Solution answer;
        GamePose last;
        const char* why = "";
        std::vector<uint8_t> bytes[kArrays];
        bool planned = true, one = true, taken = true, kept = true;
        float farthest = 0;
        for (int i = 0; i < 200; ++i) {
            w.legs = 0.5f * std::sin(i * 0.05f);
            Carry c = Said(w, i > 40 && i < 120 ? Place::Holster : Place::Hand, i > 60 && i < 140 ? Place::Holster : Place::Hand);
            w.Frame(&c);
            // The game writes its own pose, except every third frame (paused, or our bytes still there): then ours is what is read.
            if (i % 3 != 1) bytes[0] = Bytes(w.pose.local), bytes[1] = Bytes(w.pose.model);
            for (int a = 0; a < kArrays; ++a) ledger.Look(static_cast<Array>(a), Hook::Camera, bytes[a].data(), static_cast<size_t>(w.rig.n));
            GamePose got;
            got.at = w.t;
            taken = TakePose(w.rig, bytes[1], bytes[0], ledger, last.ok ? &last : nullptr, &got) && taken;
            for (int s = 0; s < 2 && got.ok; ++s) {
                const Qs x = LocalFromModel(got.model[w.rig.arm[s].hand], got.model[w.rig.arm[s].weapon]);
                taken = taken && std::fabs(Len(x.t) - 0.6358f) < 2e-3f;  // the game's gun is in its hand, wherever ours is
            }
            last = got;
            if (!MakeSolution(w.rig, w.pose, w.posed, static_cast<uint64_t>(i), 0, &answer, &why)) {
                if (planned) std::printf("      frame %d: no plan: %s\n", i, why);
                planned = false;
                continue;
            }
            w.poser.Put(w.back, w.rig, &answer);
            std::vector<Kept> stale;
            ApplySolution(answer, Space::Both, bytes, &ledger, &stale, [](Array, int, const uint8_t*, int) { return true; });
            for (const Kept& k : stale)  // as body/Vrik.cpp puts them back
                if (k.sane) std::memcpy(bytes[static_cast<int>(k.array)].data() + static_cast<size_t>(k.bone) * kQs, k.game, kQs);
            std::vector<Qs> l(static_cast<size_t>(w.rig.n)), m(static_cast<size_t>(w.rig.n));
            for (int b = 0; b < w.rig.n; ++b) l[b] = rv::body::LoadQs(bytes[0].data() + b * kQs), m[b] = rv::body::LoadQs(bytes[1].data() + b * kQs);
            // One pose but for the weapons: their places are in the model array alone.
            for (int s = 0; s < 2; ++s) {
                const int gun = w.rig.arm[s].weapon;
                one = one && Diff(m[gun], w.posed[gun]).metres < 1e-3f;
                kept = kept && std::memcmp(&l[gun].t, &w.pose.local[gun].t, sizeof(V3)) == 0;
                farthest = std::max(farthest, Len(LocalFromModel(m[w.rig.arm[s].hand], m[gun]).t));
                m[gun] = Mul(m[w.rig.arm[s].hand], l[gun]);
            }
            const PoseSync sync = CheckSync(l, m, w.ac.parents);
            if (one && !(sync.worstM < 0.002f)) std::printf("      frame %d: the arrays differ by %.4f m at %s\n", i, sync.worstM, sync.worstBone >= 0 ? w.ac.names[sync.worstBone].c_str() : "?");
            one = one && sync.worstM < 0.002f;
        }
        std::printf("      a weapon bone up to %.2f m from its hand\n", farthest);
        Check(planned && one && farthest > 2, "the plan's rules let a weapon bone sit metres from its hand; else both arrays are one pose");
        Check(kept, "... and its place in the local array stays the game's: nothing is left behind there for the game to keep");
        Check(taken, "... and the game's own pose is read back whole while ours is in the arrays, its guns in their hands");
    }

    {
        // A game that writes only the bones' turns into its local array and leaves the places as it finds them (run64), then
        // composes the model array from it. Stowed, drawn, and let go in the middle of a way: the gun is in its hand again.
        for (const bool letGo : {false, true}) {
            World w;
            Ledger ledger;
            Solution answer;
            const char* why = "";
            w.Game();
            std::vector<uint8_t> bytes[kArrays];
            bytes[0] = Bytes(w.pose.local);
            double off = 0;
            for (int i = 0; i < 160; ++i) {
                Carry c = Said(w, Place::Hand, i > 20 && i < 80 ? Place::Holster : Place::Hand);
                w.t += 1 / 90.0;
                w.legs = 0.5f * std::sin(i * 0.05f);
                w.Game();
                std::vector<Qs> l(static_cast<size_t>(w.rig.n));
                for (int b = 0; b < w.rig.n; ++b) {
                    l[b] = rv::body::LoadQs(bytes[0].data() + b * kQs);
                    l[b].q = w.pose.local[b].q;
                }
                bytes[0] = Bytes(l);
                bytes[1] = Bytes(Composed(l, w.ac.parents));
                const std::vector<Qs> games = Composed(l, w.ac.parents);
                for (int a = 0; a < kArrays; ++a) ledger.Look(static_cast<Array>(a), Hook::Camera, bytes[a].data(), static_cast<size_t>(w.rig.n));
                if (i > 130 || (letGo && i > 85)) off = std::max(off, static_cast<double>(Diff(LocalFromModel(games[w.rig.arm[1].hand], games[w.rig.arm[1].weapon]), w.rig.restLocal[w.rig.arm[1].weapon]).metres));
                if (letGo && i >= 85) continue;  // half way back into the hand: nothing of ours from here on
                w.pose.local = l, w.pose.model = games;
                w.poser.Update(w.cfg, &c, w.Ms(), w.t);
                SolveInput in = w.In();
                in.empty[1] = w.poser.Empty(1);
                w.solver.Step(w.rig, w.vrik, in, &w.posed, &w.rep);
                if (w.poser.Busy()) w.poser.Apply(w.back, w.rig, w.cfg, w.vrik, w.pose.model, &w.posed);
                if (!MakeSolution(w.rig, w.pose, w.posed, static_cast<uint64_t>(i), 0, &answer, &why)) continue;
                w.poser.Put(w.back, w.rig, &answer);
                std::vector<Kept> stale;
                ApplySolution(answer, Space::Both, bytes, &ledger, &stale, [](Array, int, const uint8_t*, int) { return true; });
            }
            CheckUnder(off * 1000, 0.1, letGo ? "a game that leaves our places, let go half way: the gun off its place in the hand, mm" : "a game that leaves our places, stowed and drawn: the gun off its place in the hand, mm");
        }
    }

    // ---- In the draw data ----
    {
        using namespace rv::palette;
        World w;
        Carry c = Said(w, Place::Holster, Place::Holster);
        for (int i = 0; i < 90; ++i) c.tickMs = w.Ms(), w.Frame(&c);
        Solution answer;
        const char* why = "";
        Check(MakeSolution(w.rig, w.pose, w.posed, 1, 0, &answer, &why), "an answer with both weapons away");
        w.poser.Put(w.back, w.rig, &answer);
        auto carried = std::make_unique<Carried>();
        CarriedBones(answer, carried.get());
        rv::palette::Pose drawn;
        drawn.n = w.rig.n;
        for (int b = 0; b < w.rig.n; ++b) drawn.model[b] = rv::body::FromQs(w.pose.model[b]);
        // A weapon's palette: a part about an origin of its own, on the bone `on`; the game may name another that moved as one.
        auto part = [&](int named, float away) {
            Learned l;
            l.count = 2;
            l.bone = {static_cast<int16_t>(named), static_cast<int16_t>(named)};
            l.bindMetres = away;
            l.how = {How::Sure, How::Sure};
            Qs ib;
            ib.t = {0.3f, 0.1f, 7.6f};
            l.ib = {rv::body::FromQs(ib), rv::body::FromQs(ib)};
            return l;
        };
        const int rHand = w.Bone("R_Hand"), rGun = w.Bone("R_Weapon_00"), lWrist = w.Bone("L_Wrist"), lTwist = w.Bone("L_HandTwist"), lHand = w.Bone("L_Hand");
        Check(WeaponOf(part(rHand, 7.93f), *carried) == 2 && WeaponOf(part(rGun, 7.93f), *carried) == 2 && WeaponOf(part(lWrist, 7.6f), *carried) == 1,
              "the gun's palette is the right weapon's by whichever bone it was named, the sword's on the wrist the left's");
        Learned arms = part(rHand, 0.45f), both = part(rHand, 7.9f), core = part(w.Bone("Spine1"), 10.5f);
        both.bone[1] = static_cast<int16_t>(lHand);
        Check(WeaponOf(arms, *carried) == 0 && WeaponOf(both, *carried) == 0 && WeaponOf(core, *carried) == 0, "the arms' palette, one with both hands and a back unit are no hand's weapon");
        auto moves = std::make_unique<Moves>();
        const Xf v;  // the drawn space is the model's here
        // The gun: a point of its mesh keeps its place against the weapon bone.
        CarriedMoves(drawn, *carried, 2, w.rig.n, moves.get());
        const V3 point{0.2f, 0.5f, -7.0f};
        const Learned gun = part(rHand, 7.93f);
        const V3 inHand = rv::body::Apply(PlaceEntry(gun.ib[0], drawn.model[rHand], v), point), there = rv::body::Apply(PlaceEntry(gun.ib[0], moves->to[rHand], v), point);
        const V3 a = Rot(QConj(w.pose.model[rGun].q), inHand - w.pose.model[rGun].t), b = Rot(QConj(w.posed[rGun].q), there - w.posed[rGun].t);
        Check(moves->ok && moves->on[rHand] && !moves->on[lWrist] && Len(a - b) < 2e-3f, "the gun drawn by the Hand's entry lies on the weapon bone on the back, as it lay in the hand");
        const V3 byGun = rv::body::Apply(Mul(rv::body::FromQs(LocalFromModel(w.pose.model[rGun], w.pose.model[rHand])), moves->to[rGun]), {}), byHand = moves->to[rHand].t;
        Check(Len(byGun - byHand) < 2e-3f, "... and by the weapon bone's entry at the same place");
        // The sword: its wrist hangs where the place says, its +X (along the forearm) down; the twist helper alike.
        CarriedMoves(drawn, *carried, 1, w.rig.n, moves.get());
        const BackPlace there0 = AtBack(w.back, w.posed, 0, w.cfg);
        const V3 along = moves->to[lWrist].r0;
        std::printf("      the sword's wrist at (%.2f,%.2f,%.2f), along (%.2f,%.2f,%.2f)\n", moves->to[lWrist].t.x, moves->to[lWrist].t.y, moves->to[lWrist].t.z, along.x, along.y, along.z);
        Check(moves->on[lWrist] && Len(moves->to[lWrist].t - there0.at.t) < 1e-3f && along.y < -0.95f && Len(moves->to[lTwist].t - moves->to[lWrist].t) < 1e-3f,
              "the sword, which hangs on the wrist, is behind the left shoulder too, pointing down");
        // The arm keeps its own: in the answer's bones the wrist and the hand are the player's.
        Check(Len(answer.solved[lWrist].t - w.rep.arm[0].solved.wrist) < 0.05f && Len(answer.solved[lWrist].t - moves->to[lWrist].t) > 1.5f, "... while the arm's own wrist stays where the hand is");
        // An entry of the hand that carries the weapon bone's name stays on the hand.
        std::vector<Qs> solved(answer.solved, answer.solved + answer.bones);
        std::vector<uint8_t> moved(answer.moved, answer.moved + answer.bones);
        LeaveInHand(answer, solved.data(), moved.data());
        const Qs inReal = LocalFromModel(solved[rHand], solved[rGun]), inGame = LocalFromModel(w.pose.model[rHand], w.pose.model[rGun]);
        bool others = true;
        for (int b = 0; b < answer.bones; ++b)
            if (b != rGun && b != w.Bone("L_Weapon_00")) others = others && std::memcmp(&solved[b], &answer.solved[b], sizeof(Qs)) == 0;
        Check(Len(inReal.t - inGame.t) < 1e-3f && moved[rGun] == moved[rHand] && others && Len(solved[rGun].t - answer.solved[rGun].t) > 2,
              "for the arms' own palettes the weapon bone stays in the real hand: nothing is drawn from the hand to the back");
        Solution plain = answer;
        plain.away[0] = plain.away[1] = 0;
        CarriedBones(plain, carried.get());
        Check(!carried->any && WeaponOf(part(rHand, 7.93f), *carried) == 0, "both in their hands: every palette goes with the arms");
    }

    // ---- `carrier` ----
    {
        World w;
        auto at = [&](const char* name) {
            w.cfg.carrier[0] = name;
            FindCarriers(w.ac.names, &w.cfg);
            return CarryPoser::Carrier(w.back, w.rig, w.cfg, 0);
        };
        Check(at("L_HandTwist") == w.Bone("L_HandTwist") && at("L_Wrist") < 0 && at("L_Hand") < 0 && at("R_HandTwist") < 0 && at("Head") < 0 && at("Nothing") < 0,
              "carrier takes a helper below that elbow, never a bone the hand hangs from");
        at("L_HandTwist");
        w.cfg.show[0] = true;
        for (int i = 0; i < 60; ++i) w.Frame(nullptr);
        const BackPlace at0 = AtBack(w.back, w.posed, 0, w.cfg);
        Check(Len(w.posed[w.Bone("L_HandTwist")].t - at0.at.t) < 1e-3f && Len(w.posed[w.Bone("L_Wrist")].t - at0.at.t) > 1.5f, "... and it goes to the back alone");
    }

    // ---- The words ----
    {
        PoseConfigParse p = ParsePoseConfig("# holsters\non\nreach 30\nshow both\nshoulder 18 -10 5\nplace 1 0.5 -0.25\nplace left 2 0 0\nhang right 95 -10 5\nground 0.8\narc 2\nopen 0.75\ncarrier left L_HandTwist\n");
        Check(p.errors.empty() && p.others == "on reach shoulder" && p.config.there && p.config.show[0] && p.config.show[1] && p.config.place[0][0] == 2 &&
                  p.config.place[1][0] == 1 && p.config.place[1][2] == -0.25f && p.config.hang[0][0] == 100 && p.config.hang[1][1] == -10 &&
                  p.config.arc == 2 && p.config.ground == 0.8f && p.config.open == 0.75f && p.config.carrier[0] == "L_HandTwist",
              "every word, one side and both; the hands' words are left alone and named");
        p = ParsePoseConfig("place 1 2\nplace up 1 2 3\nhang 200 0 0\nshow all\nopen 2\narc -1\ncarrier L_HandTwist\nspread 1\nground -1\n");
        const PoseConfig d;
        bool all = true;
        for (int i = 1; i <= 9; ++i) all = all && p.errors.find("line " + std::to_string(i) + ":") != std::string::npos;
        Check(all && p.config.place[0][0] == d.place[0][0] && p.config.hang[0][0] == d.hang[0][0] && p.config.open == d.open && p.config.arc == d.arc && !p.config.show[0],
              "words that make no sense, or are no longer needed, change nothing and are named by line");
        Check(!PoseConfig{}.there && ParsePoseConfig("\xEF\xBB\xBFshow left\n").config.show[0], "no file: off; a file saved with a mark at its start is read");
        World w;
        w.cfg = PoseConfig{};
        Carry c = Said(w, Place::Holster, Place::Holster);
        for (int i = 0; i < 30; ++i) c.tickMs = w.Ms(), w.Frame(&c);
        Check(!w.poser.Busy() && w.poser.InHand(0) && !w.poser.Empty(1), "without the file a Carry moves nothing");
    }

    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}
