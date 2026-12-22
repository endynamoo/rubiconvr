#pragma once
// Manual reloads: what the player's weapon models are made of (docs/RELOAD.md "The magazine and its well"), read only,
// through the bridge's guarded memory. Each weapon model has a Havok skeleton of its own, named after it (WP_R_1820: 7
// bones, WP_L_4610: 18; run12 to run27); what its bones are called was never written down. `well bones` in
// rubiconvr_reload.txt writes it down, once, and marks the ones that sound like a magazine. That answer decides whether
// a weapon's own magazine can be moved by its bone.
//
// How: the walk of body/HeadHide.h, four steps from the player. A `CSPartsModelIns(WP_...)...animpose` object is of the
// class that holds the player's own moving pose, and is read the same way (body/BodyFind.h SetKnownPose): its hkaPose at
// +0xA0, that one's skeleton at +0x60 and model places at +0x78. A hkaSkeleton met on the walk with a weapon's name
// counts too, without a pose. Pure (no Windows code): magazine_selftest, over the bridge's fake memory.
// This walk is a survey and misses some (two plain blocks lie on the way to a weapon's pose, and it crosses only one). The
// way itself, for every frame, is reload/PartFind.h.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "body/BodyFind.h"
#include "body/HeadHide.h"
#include "bridge/Memory.h"

namespace rv::reload {

inline std::string Lower(std::string s) {
    for (char& c : s) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    return s;
}

// Whether a bone's (or a material's) name speaks of a magazine. "Mag" as a word of its own is enough (the game's own
// weapon material is "P[WP_1820]_Mag"; also WeaponMag, MagOut), but not inside another: Magnet, image, damage.
inline bool MagazineName(const std::string& name) {
    const std::string s = Lower(name);
    for (const char* k : {"magazine", "cartridge", "clip", "drum", "shell", "bullet", "ammo"})
        if (s.find(k) != std::string::npos) return true;
    auto lower = [&](size_t i) { return name[i] >= 'a' && name[i] <= 'z'; };
    auto upper = [&](size_t i) { return name[i] >= 'A' && name[i] <= 'Z'; };
    for (size_t at = s.find("mag"); at != std::string::npos; at = s.find("mag", at + 1)) {
        const size_t end = at + 3;
        const bool begins = at == 0 || !(lower(at - 1) || upper(at - 1)) || (upper(at) && lower(at - 1));
        const bool ends = end >= name.size() || !(lower(end) || upper(end)) || (upper(end) && lower(end - 1));
        if (begins && ends) return true;
    }
    return false;
}

// "WP_R_1820" out of any text that has it ("CSPartsModelIns(WP_R_1820).chrDeco..."); "" when there is none.
inline std::string ModelIn(const std::string& text) {
    const size_t at = text.find("WP_");
    if (at == std::string::npos) return {};
    size_t end = at;
    auto part = [](char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'; };
    while (end < text.size() && part(text[end])) ++end;
    return text.substr(at, end - at);
}

struct WeaponRig {
    std::string model;       // WP_R_1820
    int side = -1;           // 0 left, 1 right, -1 neither (WP_A_...)
    body::Skeleton bones;
    std::vector<body::Xf> rest;   // each bone in the weapon's own space, at rest
    std::vector<body::Xf> now;    // ... and in the moving pose (empty: no pose was found)
    int magazine = -1;       // the first bone that sounds like one
};

inline int SideOfModel(const std::string& model) {
    if (model.compare(0, 5, "WP_L_") == 0) return 0;
    if (model.compare(0, 5, "WP_R_") == 0) return 1;
    return -1;
}

inline constexpr uint32_t kPoseInOwner = 0xA0;

struct WeaponSurvey {
    std::vector<WeaponRig> rigs;
    std::vector<std::string> names;  // debug names in the walk that speak of a weapon AND a magazine (its material)
    headhide::WalkStats walk;
};

inline bool RigFrom(bridge::Memory& m, uint64_t skeleton, uint64_t skeletonVt, uint64_t pose, const std::string& model,
                    WeaponRig* out) {
    if (!bridge::PlausiblePointer(skeleton) || !m.HasVtable(static_cast<uintptr_t>(skeleton), static_cast<uintptr_t>(skeletonVt)))
        return false;
    WeaponRig r;
    std::string why;
    if (!body::ParseSkeleton(m, skeleton, &r.bones, &why)) return false;
    r.model = model.empty() ? ModelIn(r.bones.name) : model;
    if (r.model.empty()) return false;
    r.side = SideOfModel(r.model);
    r.rest = body::RestModel(r.bones);
    const size_t n = r.bones.bones.size();
    uint64_t arr[2] = {};
    std::vector<body::Xf> now;
    if (pose && m.ReadBytes(static_cast<uintptr_t>(pose + body::kKnownPoseModel), arr, sizeof(arr)) &&
        bridge::PlausiblePointer(arr[0]) && static_cast<uint32_t>(arr[1]) == static_cast<uint32_t>(n) &&
        body::ReadBones(m, arr[0], n, body::BoneRep::Qs, &now))
        r.now = std::move(now);
    for (size_t i = 0; i < n && r.magazine < 0; ++i)
        if (MagazineName(r.bones.bones[i])) r.magazine = static_cast<int>(i);
    *out = std::move(r);
    return true;
}

// One look, a second or two on a slow thread; nothing is written.
inline WeaponSurvey SurveyWeapons(bridge::Memory& m, uint64_t player, uint64_t skeletonVt, const headhide::WalkSkip& skip) {
    WeaponSurvey s;
    if (!player || !skeletonVt) return s;
    headhide::WalkLimits lim;
    lim.maxDepth = 4;
    lim.maxNodes = 12000;
    const std::vector<headhide::Node> nodes = headhide::Walk(m, player, lim, skip, &s.walk);
    // A model met twice (its skeleton alone, then its moving pose) is one weapon: the one with a pose is kept.
    auto add = [&](WeaponRig&& r) {
        for (WeaponRig& have : s.rigs) {
            if (have.model != r.model) continue;
            if (have.now.empty() && !r.now.empty()) have = std::move(r);
            return;
        }
        s.rigs.push_back(std::move(r));
    };
    for (const headhide::Node& n : nodes) {
        WeaponRig r;
        if (n.vtable == skeletonVt) {
            if (RigFrom(m, n.addr, skeletonVt, 0, "", &r)) add(std::move(r));
            continue;
        }
        const std::string model = ModelIn(n.name);
        if (model.empty()) continue;
        if (MagazineName(n.name) && std::find(s.names.begin(), s.names.end(), n.name) == s.names.end()) s.names.push_back(n.name);
        if (headhide::NameKind(n.name) != "CSPartsModelIns") continue;
        uint64_t pose = 0, skeleton = 0;
        if (m.Read(static_cast<uintptr_t>(n.addr + kPoseInOwner), &pose) && bridge::PlausiblePointer(pose) &&
            m.Read(static_cast<uintptr_t>(pose + body::kKnownPoseSkeleton), &skeleton) &&
            RigFrom(m, skeleton, skeletonVt, pose, model, &r))
            add(std::move(r));
    }
    return s;
}

// "  3 Magazine_00 under 1 Body, at rest (0.012, -0.300, 0.455) <- a magazine?"
inline std::string BoneLine(const WeaponRig& r, int i) {
    const size_t k = static_cast<size_t>(i);
    char t[320];
    const int p = r.bones.parents[k];
    const V3 at = k < r.rest.size() ? r.rest[k].t : V3{};
    std::snprintf(t, sizeof(t), "%3d %s under %d %s, at rest (%.3f, %.3f, %.3f)", i, r.bones.bones[k].c_str(), p,
                  p >= 0 ? r.bones.bones[static_cast<size_t>(p)].c_str() : "nothing", at.x, at.y, at.z);
    std::string s = t;
    if (k < r.now.size()) {
        const V3 now = r.now[k].t;
        std::snprintf(t, sizeof(t), ", now (%.3f, %.3f, %.3f)", now.x, now.y, now.z);
        s += t;
    }
    if (MagazineName(r.bones.bones[k])) s += " <- a magazine?";
    return s;
}

}  // namespace rv::reload
