#pragma once

// The palette self-tests' synthetic AC: a small skeleton with the names the code looks for, poses of it, parts with
// binds of their own, and their palettes' entries as the theory has them (body/PaletteMath.h).

#include <cmath>
#include <cstdio>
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
