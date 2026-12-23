#pragma once

// The palette self-tests' synthetic AC: a small skeleton with the names the code looks for, poses of it, parts with
// binds of their own, and their palettes' entries as the theory has them (body/PaletteMath.h).

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "body/PaletteMath.h"
#include "body/VrikMath.h"

namespace palettetest {

using namespace rv::palette;
using rv::stereo::Quat;
namespace camwrite = rv::camwrite;
namespace vrik = rv::vrik;

struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull + 1) {}
    uint32_t Next() {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        return static_cast<uint32_t>(s >> 16);
    }
    float Range(float a, float b) { return a + (b - a) * (static_cast<float>(Next() & 0xFFFFFF) / 16777216.0f); }
    int Below(int n) { return static_cast<int>(Next() % static_cast<uint32_t>(n)); }
    V3 Dir() { return vrik::UnitOr({Range(-1, 1), Range(-1, 1), Range(-1, 1)}, V3{0, 1, 0}); }
};

inline Quat Turn(V3 axis, float deg) { return vrik::AxisAngle(axis, deg / kDeg); }
inline Xf Rigid(Quat q, V3 t) {
    Qs x;
    x.q = q;
    x.t = t;
    return rv::body::FromQs(x);
}

// ---- An AC of 64 bones: the names the code looks for, and helpers -------------------------------------------------

struct Rig {
    std::vector<std::string> names;
    std::vector<int16_t> parents;
    std::vector<Qs> rest;  // parent-relative
    std::vector<Xf> refInv;
    int Add(const char* name, int parent, V3 t, Quat q = {}) {
        Qs x;
        x.t = t;
        x.q = q;
        names.push_back(name);
        parents.push_back(static_cast<int16_t>(parent));
        rest.push_back(x);
        return static_cast<int>(names.size()) - 1;
    }
    int Find(const char* n) const { return vrik::FindBone(names, n); }
    int N() const { return static_cast<int>(names.size()); }
};

inline Rig MakeRig() {
    Rig r;
    Rng rng(7);
    const int root = r.Add("Master", -1, {});
    const int pelvis = r.Add("Pelvis", root, {0, 4.5f, 0});
    for (int side = 0; side < 2; ++side) {
        const float x = side ? -1.0f : 1.0f;
        const std::string p = side ? "R_" : "L_";
        const int thigh = r.Add((p + "Thigh").c_str(), pelvis, {x * 0.9f, -0.2f, 0}, Turn({0, 0, 1}, x * 170));
        const int calf = r.Add((p + "Calf").c_str(), thigh, {0, 2.0f, 0.1f}, Turn({1, 0, 0}, 25));
        r.Add((p + "Foot").c_str(), calf, {0, 2.1f, 0}, Turn({1, 0, 0}, -80));
    }
    const int spine = r.Add("Spine1", pelvis, {0, 2.6f, 0}, Turn({1, 0, 0}, 3));
    const int neck = r.Add("Neck", spine, {0, 2.2f, 0.1f}, Turn({1, 0, 0}, -8));
    const int head = r.Add("Head", neck, {0, 0.4f, 0}, Turn({1, 0, 0}, 5));
    r.Add("Head_Antenna", head, {0.2f, 0.5f, 0}, Turn({0, 0, 1}, 12));
    for (int side = 0; side < 2; ++side) {
        const float x = side ? -1.0f : 1.0f;
        const std::string p = side ? "R_" : "L_";
        const int clav = r.Add((p + "Clavicle").c_str(), spine, {x * 1.6f, 1.5f, 0.4f}, Turn({0, 1, 0}, side ? 180.0f : 0.0f));
        const int joint = r.Add((p + "ArmJoint").c_str(), clav, {0.01f, 0, 0});
        const int upper = r.Add((p + "UpperArm").c_str(), joint, {0.65f, 0, 0}, Turn({0, 0, 1}, -70));
        r.Add((p + "UpArmTwist").c_str(), upper, {0.8f, 0, 0}, Turn({1, 0, 0}, 20));
        const int fore = r.Add((p + "ForeArm").c_str(), upper, {2.594f, 0, 0}, Turn({0, 1, 0}, -40));
        r.Add((p + "Elbow").c_str(), fore, {0, 0.1f, 0}, Turn({0, 0, 1}, 45));
        const int wrist = r.Add((p + "Wrist").c_str(), fore, {2.32f, 0, 0}, Turn({1, 0, 0}, 30));
        const int hand = r.Add((p + "Hand").c_str(), wrist, {0.1f, 0, 0}, Turn({0, 1, 0}, 10));
        for (int f = 0; f < 5; ++f) {
            int at = hand;
            for (int j = 0; j < 3; ++j) {
                char name[24];
                if (j) std::snprintf(name, sizeof(name), "%sFinger%d%d", p.c_str(), f, j);
                else std::snprintf(name, sizeof(name), "%sFinger%d", p.c_str(), f);
                at = r.Add(name, at, {0.25f, 0.1f * (f - 2), 0}, Turn(rng.Dir(), rng.Range(5, 40)));
            }
        }
        r.Add((p + "Weapon_00").c_str(), hand, {0.57f, -0.2f, 0.17f}, Turn({0, 1, 0}, 90));
    }
    std::vector<Qs> model(r.rest.size());
    for (int i = 0; i < r.N(); ++i) {
        vrik::ModelFromLocal(r.rest, r.parents, i, &model[i]);
        r.refInv.push_back(Inverse(rv::body::FromQs(model[i])));
    }
    return r;
}

// The AC's own skeleton: 133 bones, their names and parents as our probe logs them (run32), with places and turns made
// up. Its helpers are what the learning stumbled over in run62: HandTwist lies where the Wrist does and turns with it.
inline Rig MakeAcRig() {
    static const char* const kBonesOfAc =
        "Master<-1|Foot_Target_Offset<0|L_Foot_Target2<1|L_Foot_Target1<2|L_Foot_Target<3|R_Foot_Target2<1|R_Foot_Target1<5|R_Foot_Target<6|"
        "FreeAnim<0|Root<0|Pelvis<9|Pelvis_Rot_XYZ<10|APM_LG_1<11|AP_LG_1<12|AP_LG_2<12|L_Coxa<11|"
        "L_ThighLink<15|L_Thigh<16|L_Calf<17|L_CalfTwist_A<18|L_CalfTwist_B<18|L_Foot<18|L_Foot_EX_A<21|L_FootTwist<21|"
        "L_OffsetToe<21|L_Toe<24|L_Knee<18|Offset_L_Thigh_EX<17|L_Thigh_EX_A<27|L_Thigh_EX_B<27|Offset_L_Thigh_EX_B1<29|L_Thigh_EX_B1<30|"
        "L_ThighLink_EX<16|R_Coxa<11|R_ThighLink<33|R_Thigh<34|Offset_R_Thigh_EX<35|R_Thigh_EX_A<36|R_Thigh_EX_B<36|Offset_R_Thigh_EX_B1<38|"
        "R_Thigh_EX_B1<39|R_Calf<35|R_CalfTwist_A<41|R_CalfTwist_B<41|R_Foot<41|R_Foot_EX_A<44|R_FootTwist<44|R_OffsetToe<44|"
        "R_Toe<47|R_Knee<41|R_ThighLink_EX<34|Root_Rot_XYZ<9|BD_Root<51|Spine<52|Offset_SpineLink<53|SpineLink<54|"
        "Offset_Spine1<55|Spine1<56|Neck<57|Head<58|Offset_ClavicleLink<57|L_ClavicleLink<60|L_ClavicleLink_EX<61|Offset_L_Clavicle<61|"
        "L_Clavicle<63|L_ArmJoint<64|L_ClavicleEX_A<65|L_ClavicleEX_B<65|Root_L_UpperArm<65|L_UpperArm<68|L_ForeArm<69|L_Elbow<70|"
        "L_ForeArmTwist<70|L_HandTwist<70|L_Wrist<70|Root_L_Hand<74|L_Hand<75|L_Finger0<76|L_Finger01<77|L_Finger02<78|"
        "L_Finger1<76|L_Finger11<80|L_Finger12<81|L_Finger2<76|L_Finger21<83|L_Finger22<84|L_Finger3<76|L_Finger31<86|"
        "L_Finger32<87|L_Finger4<76|L_Finger41<89|L_Finger42<90|L_Weapon_00<76|L_UpArmEX_A<69|L_UpArmEX_B<69|L_UpArmTwist<69|"
        "R_ClavicleLink<60|Offset_R_Clavicle<96|R_Clavicle<97|R_ArmJoint<98|R_ClavicleEX_A<99|R_ClavicleEX_B<99|Root_R_UpperArm<99|R_UpperArm<102|"
        "R_ForeArm<103|R_Elbow<104|R_ForeArmTwist<104|R_HandTwist<104|R_Wrist<104|Root_R_Hand<108|R_Hand<109|R_Finger0<110|"
        "R_Finger01<111|R_Finger02<112|R_Finger1<110|R_Finger11<114|R_Finger12<115|R_Finger2<110|R_Finger21<117|R_Finger22<118|"
        "R_Finger3<110|R_Finger31<120|R_Finger32<121|R_Finger4<110|R_Finger41<123|R_Finger42<124|R_Weapon_00<110|R_UpArmEX_A<103|"
        "R_UpArmEX_B<103|R_UpArmTwist<103|R_ClavicleLink_EX<96|Spine1_EX<57|Spine_EX<53";
    Rig r;
    Rng rng(133);
    const std::string all = kBonesOfAc;
    for (size_t at = 0; at < all.size();) {
        const size_t end = std::min(all.find('|', at), all.size());
        const std::string one = all.substr(at, end - at);
        at = end + 1;
        const size_t cut = one.find('<');
        const std::string name = one.substr(0, cut);
        const int parent = std::atoi(one.c_str() + cut + 1);
        const float side = name[0] == 'R' && name[1] == '_' ? -1.0f : 1.0f;
        const std::string part = name[1] == '_' ? name.substr(2) : name;
        V3 t = rng.Dir() * 0.5f;
        Quat q = Turn(rng.Dir(), rng.Range(10, 80));
        if (name == "Master" || name == "FreeAnim" || name == "Root" || name.starts_with("Offset_") || name.starts_with("Root_")) t = {}, q = {};
        if (name == "Pelvis") t = {0, 4.5f, 0};
        if (name == "Root_Rot_XYZ") t = {0, 4.6f, 0};
        if (name == "BD_Root") t = {0, 0.1f, 0}, q = Turn({0, 1, 0}, 12);
        if (name == "Spine") t = {0, 0.5f, 0}, q = Turn({1, 0, 0}, 4);
        if (name == "SpineLink") t = {0, 0.8f, 0}, q = Turn({1, 0, 0}, -6);
        if (name == "Spine1") t = {0, 0.6f, 0}, q = Turn({1, 0, 0}, 3);
        if (name == "Neck") t = {0, 2.2f, 0.1f};
        if (name == "Head") t = {0, 0.4f, 0};
        if (part == "ClavicleLink") t = {side * 0.6f, 1.8f, 0.4f}, q = Turn({0, 1, 0}, side < 0 ? 180.0f : 0.0f);
        if (part == "Clavicle") t = {1.0f, 0.3f, 0}, q = Turn({0, 0, 1}, 5);
        if (part == "ArmJoint") t = {0.01f, 0, 0}, q = {};
        if (part == "UpperArm") t = {0.64f, 0, 0}, q = Turn({0, 0, 1}, -70);
        if (part == "ForeArm") t = {2.594f, 0, 0}, q = Turn({0, 1, 0}, -40);
        if (part == "Wrist" || part == "HandTwist") t = {2.32f, 0, 0}, q = Turn({1, 0, 0}, 90);
        if (part == "Hand") t = {}, q = Turn({0, 1, 0}, 25);
        if (part == "Weapon_00") t = {0.573f, -0.212f, 0.175f}, q = {};
        r.Add(name.c_str(), parent, t, q);
    }
    std::vector<Qs> model(r.rest.size());
    for (int i = 0; i < r.N(); ++i) {
        vrik::ModelFromLocal(r.rest, r.parents, i, &model[i]);
        r.refInv.push_back(Inverse(rv::body::FromQs(model[i])));
    }
    return r;
}

// The same AC with its parts' own bones, `most` in all, on its hips and numbered before the chest: the arms have the numbers above them
// (run90's tank in play has 304).
inline Rig WithParts(const Rig& r, int most) {
    const int more = std::max(0, most - r.N()), at = r.Find("Root_Rot_XYZ") >= 0 ? r.Find("Root_Rot_XYZ") : r.Find("Spine1");
    Rig big;
    const auto moved = [&](int b) { return b >= at ? b + more : b; };
    for (int i = 0; i < r.N(); ++i) {
        for (int k = 0; i == at && k < more; ++k)
            big.Add(("AP_LG_1510_" + std::to_string(100 + k)).c_str(), r.Find("Pelvis"), {0.7f + 0.01f * k, 0.3f * (k % 7), 0.2f * (k % 5)}, Turn({0, 0.6f, 0.8f}, 3.0f * k));
        const Qs& x = r.rest[i];
        big.Add(r.names[i].c_str(), r.parents[i] < 0 ? -1 : moved(r.parents[i]), x.t, x.q);
    }
    std::vector<Qs> model(big.rest.size());
    for (int i = 0; i < big.N(); ++i) {
        vrik::ModelFromLocal(big.rest, big.parents, i, &model[i]);
        big.refInv.push_back(Inverse(rv::body::FromQs(model[i])));
    }
    return big;
}

// A pose: every joint turned from its rest by up to `amount` degrees (the fingers only when `fingers`), at a place.
struct Posed {
    std::vector<Qs> model;
    std::shared_ptr<Pose> pose;
};
inline Posed MakePose(const Rig& r, uint64_t seed, float amount, V3 at, float yaw, bool fingers = true) {
    Rng rng(seed);
    std::vector<Qs> local = r.rest;
    for (int i = 0; i < r.N(); ++i) {
        const bool finger = r.names[i].find("Finger") != std::string::npos;
        const float deg = rng.Range(-amount, amount);
        const V3 axis = rng.Dir();
        if (finger && !fingers) continue;
        local[i].q = vrik::QNorm(vrik::QMul(local[i].q, Turn(axis, deg)));
    }
    Posed p;
    p.model.resize(local.size());
    p.pose = std::make_shared<Pose>();
    p.pose->frame = seed;
    p.pose->n = r.N();
    for (int i = 0; i < r.N(); ++i) {
        vrik::ModelFromLocal(local, r.parents, i, &p.model[i]);
        p.pose->model[i] = rv::body::FromQs(p.model[i]);
    }
    p.pose->world = Rigid(Turn({0, 1, 0}, yaw), at);
    p.pose->hasCam = true;
    p.pose->cam = at + V3{3, 9, -4};
    return p;
}

// A part: the bones its palette follows, and its own bind for each.
struct PartOf {
    std::vector<int> bones;
    std::vector<Xf> ib;
};
inline std::vector<Xf> Entries(const PartOf& part, const Pose& p, Space space, const Xf& found = Xf{}) {
    std::vector<Xf> e;
    const Xf v = SpaceXf(space, p, found);
    for (size_t i = 0; i < part.bones.size(); ++i) e.push_back(Predict(part.ib[i], p.model[part.bones[i]], v));
    return e;
}
inline PartOf RestPart(const Rig& r, std::vector<int> bones) {
    PartOf p;
    p.bones = bones;
    for (int b : bones) p.ib.push_back(r.refInv[b]);
    return p;
}
inline PartOf OwnBind(const Rig&, std::vector<int> bones, uint64_t seed) {
    PartOf p;
    p.bones = bones;
    Rng rng(seed);
    for (size_t i = 0; i < bones.size(); ++i)
        p.ib.push_back(Rigid(Turn(rng.Dir(), rng.Range(10, 170)), {rng.Range(-3, 3), rng.Range(-3, 3), rng.Range(-3, 3)}));
    return p;
}
inline std::vector<int> ArmBonesOf(const Rig& r) {
    std::vector<int> b;
    for (int i = 0; i < r.N(); ++i)
        if (r.names[i].find("L_") == 0 && r.names[i].find("Thigh") == std::string::npos &&
            r.names[i].find("Calf") == std::string::npos && r.names[i].find("Foot") == std::string::npos)
            b.push_back(i);
    // Not in the skeleton's order: the palette has an order of its own.
    for (size_t i = 0; i + 3 < b.size(); i += 3) std::swap(b[i], b[i + 2]);
    return b;
}
inline std::vector<int> CoreBonesOf(const Rig& r) {
    return {r.Find("Spine1"), r.Find("L_Clavicle"), r.Find("Pelvis"), r.Find("R_Clavicle"), r.Find("Neck"), r.Find("L_UpperArm")};
}

inline void PutEntry(std::vector<float>* f, size_t byteOff, Layout l, const Xf& x) {
    float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    Pack(x, l, m);
    std::memcpy(reinterpret_cast<uint8_t*>(f->data()) + byteOff, m, FloatsOf(l) * 4);
}

}  // namespace palettetest
