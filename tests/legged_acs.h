#pragma once

// Made-up ACs on every kind of legs, for the self-tests (docs/LEGS.md). From the hips up they have the bones, the names and
// the parents that every AC skeleton of the game's shares, with round numbers near the real sizes; the legs are inventions
// with the few names that tell the kinds apart. No game data: nothing here is copied from a skeleton.

#include <cmath>
#include <string>
#include <vector>

#include "body/Legs.h"
#include "body/VrikFrame.h"

namespace rv::legged {

using camwrite::V3;
using stereo::Quat;
using vrik::Qs;

struct Ac {
    std::string skeleton;
    std::vector<std::string> names;
    std::vector<int16_t> parents;
    std::vector<Qs> model, rest;  // the rest pose, in the model and in the parent
    V3 up;                        // added to every bone of the upper body
    int Find(const std::string& name) const { return vrik::FindBone(names, name); }
    int Add(const std::string& name, const std::string& parent, V3 t, Quat q = {}) {
        const int p = parent.empty() ? -1 : Find(parent);
        Qs x;
        x.t = t;
        x.q = q;
        names.push_back(name);
        parents.push_back(static_cast<int16_t>(p));
        model.push_back(x);
        rest.push_back(p >= 0 ? vrik::LocalFromModel(model[static_cast<size_t>(p)], x) : x);
        return static_cast<int>(names.size()) - 1;
    }
};

struct Shape {
    float hips = 6.6f;         // the bone the chest turns at, over the ground
    float hipsZ = 0;           // ... and how far behind the AC's middle (the front is -Z)
    float headUp = 2.9f;       // the head over it
    float headAhead = 0.1f;    // ... and ahead of it
    float leanDeg = 0;         // the rest pose's chest leans forward
    float turnDeg = 0;         // ... and its chest bone has another turn of its own
};

// The chest, the head and both arms, on "Root".
inline void AddUpper(Ac* r, const Shape& s) {
    using vrik::kRad;
    const Quat chest = vrik::QMul(vrik::AxisAngle({0, 1, 0}, s.turnDeg * kRad), vrik::AxisAngle({1, 0, 0}, s.leanDeg * kRad));
    const auto at = [&](float side, float up, float ahead) { return V3{side, s.hips + up, s.hipsZ - ahead}; };
    r->Add("Root_Rot_XYZ", "Root", at(0, -0.2f, 0));
    r->Add("BD_Root", "Root_Rot_XYZ", at(0, -0.2f, 0));
    r->Add("Spine", "BD_Root", at(0, 0, 0), chest);
    r->Add("Offset_SpineLink", "Spine", at(0, 0.6f, 0), chest);
    r->Add("SpineLink", "Offset_SpineLink", at(0, 0.6f, 0), chest);
    r->Add("Offset_Spine1", "SpineLink", at(0, 1.4f, s.headAhead * 0.3f), chest);
    r->Add("Spine1", "Offset_Spine1", at(0, 1.4f, s.headAhead * 0.3f), chest);
    r->Add("Neck", "Spine1", at(0, s.headUp - 0.3f, s.headAhead));
    r->Add("Head", "Neck", at(0, s.headUp, s.headAhead));
    r->Add("Offset_ClavicleLink", "Spine1", at(0, s.headUp - 0.4f, 0));
    for (int side = 0; side < 2; ++side) {
        const std::string p = side == 0 ? "L_" : "R_";
        const float x = side == 0 ? 1.0f : -1.0f;
        const V3 j = at(x * 2.3f, s.headUp - 0.4f, s.headAhead * 0.5f - 0.3f);
        const V3 u = vrik::UnitOr(V3{x * 0.3f, -0.9f, 0.25f}, {}), f = vrik::UnitOr(V3{x * 0.2f, -0.3f, -0.8f}, {});
        const V3 e = j + u * 2.6f, w = e + f * 2.3f;
        const V3 h = vrik::UnitOr(vrik::Cross(u, f), {});
        const Quat qu = vrik::FromAxes(u, h, vrik::Cross(u, h)), qf = vrik::FromAxes(f, h, vrik::Cross(f, h));
        const V3 c{x * 1.4f, j.y, j.z};
        r->Add(p + "ClavicleLink", "Offset_ClavicleLink", c);
        r->Add("Offset_" + p + "Clavicle", p + "ClavicleLink", c);
        r->Add(p + "Clavicle", "Offset_" + p + "Clavicle", c);
        r->Add(p + "ArmJoint", p + "Clavicle", c);
        r->Add("Root_" + p + "UpperArm", p + "ArmJoint", j);
        r->Add(p + "UpperArm", "Root_" + p + "UpperArm", j, qu);
        r->Add(p + "ForeArm", p + "UpperArm", e, qf);
        r->Add(p + "Wrist", p + "ForeArm", w, qf);
        r->Add("Root_" + p + "Hand", p + "Wrist", w, qf);
        r->Add(p + "Hand", "Root_" + p + "Hand", w, qf);
        const V3 across = vrik::UnitOr(vrik::Cross(f, V3{0, 1, 0}), {}) * -x;
        for (int k = 0; k < 5; ++k) {
            const V3 root = w + f * (k == 0 ? 0.2f : 0.6f) + across * (k == 0 ? 0.3f : 0.2f * (2 - k));
            const std::string name = p + "Finger" + std::to_string(k);
            r->Add(name, p + "Hand", root, qf);
            r->Add(name + "1", name, root + f * 0.2f, qf);
            r->Add(name + "2", name + "1", root + f * 0.4f, qf);
        }
        r->Add(p + "Weapon_00", p + "Hand", w + f * 0.3f, qf);
    }
}

// `most`: so many bones in all, however many its kind has (an AC in play has its parts' own on top; run90: 264 on four legs, 304 on a
// tank). `partsFirst`: those come before the chest and the arms, whose numbers are the high ones then.
inline Ac Make(legs::Kind kind, Shape s = {}, size_t most = 0, bool partsFirst = false) {
    using legs::Kind;
    Ac r;
    r.Add("Master", "", {});
    size_t bones = 133;
    const char* helper = "AP_LG_1400_";
    const auto leg = [&](const std::string& p, float x, float z, float up, const char* upper) {
        r.Add(p + upper, "Pelvis", {x, up, z});
        r.Add(p + "_Calf", p + upper, {x, up * 0.55f, z - 0.3f});
        r.Add(p + "_Foot", p + "_Calf", {x, 0.3f, z});
    };
    r.Add("Root", "Master", {0, s.hips - 0.2f, s.hipsZ});
    r.Add("Pelvis", "Root", {0, s.hips - 0.2f, s.hipsZ});
    switch (kind) {
        case Kind::Two:
            r.skeleton = "c0001_CSSkeleton";
            leg("L", 1, 0, 6, "_Thigh");
            leg("R", -1, 0, 6, "_Thigh");
            break;
        case Kind::Reverse:
            r.skeleton = "c0200_CSSkeleton";
            bones = 186;  // 182 and helpers
            helper = "AP_LG_2100_";
            for (const char* p : {"L", "R"}) {
                const float x = p[0] == 'L' ? 1.2f : -1.2f;
                const std::string a = std::string(p) + "_Thigh_A", b = std::string(p) + "_Thigh_B";
                r.Add(a, "Pelvis", {x, 6, 0});
                r.Add(b, a, {x, 4.5f, -1.5f});
                r.Add(std::string(p) + "_Calf", b, {x, 2.5f, 1});
                r.Add(std::string(p) + "_Foot", std::string(p) + "_Calf", {x, 0.3f, 0});
            }
            break;
        case Kind::Four:
            r.skeleton = "c0100_CSSkeleton";
            bones = 216;  // 210 and helpers
            helper = "AP_LG_3100_";
            for (int k = 0; k < 4; ++k) leg(std::string("Leg") + std::to_string(k), k & 1 ? -2.0f : 2.0f, k & 2 ? 2.5f : -2.5f, 5, "_Upper");
            break;
        case Kind::Tank:
            r.skeleton = "c0300_CSSkeleton";
            bones = 139;
            helper = "AP_LG_4000_";
            r.Add("Tank_Height", "Pelvis", {0, 1.8f, 0});
            for (const char* p : {"LB", "LF", "RB", "RF"}) leg(p, p[0] == 'L' ? 2.5f : -2.5f, p[1] == 'B' ? 3.0f : -3.0f, 1.5f, "_Thigh");
            break;
        case Kind::Unknown:
            r.skeleton = "c0900_CSSkeleton";
            r.Add("Wheel", "Pelvis", {0, 1, 0});
            break;
    }
    if (most) bones = most;
    constexpr size_t kUpper = 62;  // the bones AddUpper adds
    int k = 0;
    for (; partsFirst && r.names.size() + kUpper < bones; ++k) r.Add(helper + std::to_string(100 + k), "Pelvis", {0.02f * static_cast<float>(k), 1.0f, 0.4f});
    AddUpper(&r, s);
    for (; r.names.size() < bones; ++k) r.Add(helper + std::to_string(100 + k), "Pelvis", {0.02f * static_cast<float>(k), 1.0f, 0.4f});
    return r;
}

// The sizes near the game's own for each kind (docs/LEGS.md 1).
inline Shape Near(legs::Kind kind) {
    using legs::Kind;
    if (kind == Kind::Reverse) return {6.9f, 0.4f, 2.7f, 0.76f, 12, 0};
    if (kind == Kind::Four) return {6.0f, 0, 2.85f, 0.07f, 0, 0};
    if (kind == Kind::Tank) return {3.9f, 0, 2.9f, 0.2f, 0, 0};
    return {};
}

inline std::vector<Qs> Composed(const std::vector<Qs>& local, const std::vector<int16_t>& parents) {
    std::vector<Qs> m(local.size());
    for (int i = 0; i < static_cast<int>(local.size()); ++i) vrik::ModelFromLocal(local, parents, i, &m[static_cast<size_t>(i)]);
    return m;
}
inline std::vector<uint8_t> Bytes(const std::vector<Qs>& pose) {
    std::vector<uint8_t> b(pose.size() * vrik::kQs, 0);
    for (size_t i = 0; i < pose.size(); ++i) vrik::StoreQs(b.data() + i * vrik::kQs, pose[i]);
    return b;
}

}  // namespace rv::legged
