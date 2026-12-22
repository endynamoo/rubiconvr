#pragma once

// The dummy points of the AC's own models (docs/SHOT-AIM.md 3b): named places the game hangs things on, a gun's muzzle among
// them. Read only, and only by the shot probe: nothing aims by them yet.
// Pure over the bridge's memory: shot_aim_selftest. Offsets [static], armoredcore6.exe 1.9.0.0.
//
// The way there is the game's own (PlayerIns' vtable +0x578 -> +0x10DE570 -> +0x11063F0 -> +0x10FA730): the assembled model
// holds up to 0x21 parts, a part up to 16 pieces, a piece its model item with two poses: the skeleton's and the points'.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "bridge/AimObjects.h"

namespace rv::bridge {

namespace layout {
inline constexpr uint32_t kPlayerModel = 0x47F8;    // PlayerIns: -> the assembled model
inline constexpr uint32_t kModelParts = 0xA8;       // -> 0x21 parts
inline constexpr int kMostParts = 0x21;
inline constexpr uint32_t kPartPieces = 0x08;       // -> its pieces, in place
inline constexpr uint32_t kPartPieceCount = 0x88;   // int, when ...
inline constexpr uint32_t kPartManyPieces = 0x8C;   // byte: 0, only the first counts
inline constexpr int kMostPieces = 16;
inline constexpr uint32_t kPieceItem = 0x10;        // -> the model item
inline constexpr uint32_t kItemBones = 0x640;       // -> its skeleton's pose
inline constexpr uint32_t kItemPoints = 0x650;      // -> its dummy points' pose
inline constexpr uint32_t kBonesCount = 0x98;       // uint32
inline constexpr uint32_t kBonesMatrices = 0xA0;    // -> 3 rows of 4 floats for each bone
inline constexpr uint32_t kPointsSet = 0x98;        // -> the model's points
inline constexpr uint32_t kSetRecords = 0x00;       // int: how many
inline constexpr uint32_t kSetIds = 0x04;           // int: how many numbers they go by
inline constexpr uint32_t kSetRecordsAt = 0x08;     // -> the points, 0x50 bytes each
inline constexpr uint32_t kSetIdsAt = 0x10;         // -> by number: { int number, int first point }, one more at the end
inline constexpr uint32_t kPointSize = 0x50;
inline constexpr uint32_t kPointBone = 0x04;        // int
inline constexpr uint32_t kPointAxes = 0x10;        // its X, Y, Z axes and its place in the bone, 4 floats each
}  // namespace layout

namespace rva1900 {
inline constexpr uint32_t kBonesPoseVtable = 0x3A78940;
inline constexpr uint32_t kPointsPoseVtable = 0x3A7BE78;
}  // namespace rva1900

struct ModelPoint {
    int id = 0, bone = 0;
    float at[3] = {};     // in the frame of the model's first bone, metres
    float along[3] = {};  // its Z there: where a shot from it goes (+0x73D5B0)
};
struct ModelPiece {
    int part = 0, piece = 0, bones = 0;
    uint64_t item = 0;
    std::vector<ModelPoint> points;
};

// A 3 by 4 matrix (rows of the rotation, the place in the last column) times a point or a direction.
inline void Through(const float m[12], const float v[3], bool place, float out[3]) {
    for (int r = 0; r < 3; ++r) out[r] = m[r * 4] * v[0] + m[r * 4 + 1] * v[1] + m[r * 4 + 2] * v[2] + (place ? m[r * 4 + 3] : 0.0f);
}
// ... and back through a rigid one.
inline void BackThrough(const float m[12], const float v[3], bool place, float out[3]) {
    float d[3];
    for (int i = 0; i < 3; ++i) d[i] = v[i] - (place ? m[i * 4 + 3] : 0.0f);
    for (int c = 0; c < 3; ++c) out[c] = m[c] * d[0] + m[4 + c] * d[1] + m[8 + c] * d[2];
}

// One piece's points. False: it has none, or something on the way is not what it should be.
inline bool ReadPiece(Memory& m, const AddressTable& t, uint64_t piece, ModelPiece* out) {
    constexpr int kMost = 1024;
    auto at = [](uint64_t p) { return static_cast<uintptr_t>(p); };
    uint64_t item = 0, bones = 0, points = 0, set = 0, matrices = 0, records = 0, ids = 0;
    if (!PlausiblePointer(piece) || !m.Read(at(piece + layout::kPieceItem), &item) || !PlausiblePointer(item) ||
        !m.Read(at(item + layout::kItemBones), &bones) || !m.HasVtable(bones, t.base + rva1900::kBonesPoseVtable) ||
        !m.Read(at(item + layout::kItemPoints), &points) || !m.HasVtable(points, t.base + rva1900::kPointsPoseVtable))
        return false;
    uint32_t boneCount = 0;
    int32_t count = 0, idCount = 0;
    if (!m.Read(at(bones + layout::kBonesCount), &boneCount) || !boneCount || boneCount > 4096 ||
        !m.Read(at(bones + layout::kBonesMatrices), &matrices) || !PlausiblePointer(matrices) ||
        !m.Read(at(points + layout::kPointsSet), &set) || !PlausiblePointer(set) || !m.Read(at(set + layout::kSetRecords), &count) ||
        !m.Read(at(set + layout::kSetIds), &idCount) || count <= 0 || count > kMost || idCount <= 0 || idCount > count ||
        !m.Read(at(set + layout::kSetRecordsAt), &records) || !PlausiblePointer(records) || !m.Read(at(set + layout::kSetIdsAt), &ids) ||
        !PlausiblePointer(ids))
        return false;
    float root[12];
    if (!m.ReadBytes(at(matrices), root, sizeof(root))) return false;
    out->item = item;
    out->bones = static_cast<int>(boneCount);
    for (int i = 0; i < idCount; ++i) {
        int32_t entry[4];  // this number and its first point, then the next one's
        if (!m.ReadBytes(at(ids + static_cast<uint64_t>(i) * 8), entry, sizeof(entry)) || entry[1] < 0 || entry[3] > count) return false;
        for (int k = entry[1]; k < entry[3]; ++k) {
            const uint64_t rec = records + static_cast<uint64_t>(k) * layout::kPointSize;
            ModelPoint p;
            float axes[16], bone[12], world[3];
            if (!m.Read(at(rec + layout::kPointBone), &p.bone) || !m.ReadBytes(at(rec + layout::kPointAxes), axes, sizeof(axes))) return false;
            if (p.bone < 0 || p.bone >= out->bones) continue;
            if (!m.ReadBytes(at(matrices + static_cast<uint64_t>(p.bone) * sizeof(bone)), bone, sizeof(bone))) return false;
            p.id = entry[0];
            Through(bone, axes + 12, true, world);
            BackThrough(root, world, true, p.at);
            Through(bone, axes + 8, false, world);
            BackThrough(root, world, false, p.along);
            out->points.push_back(p);
        }
    }
    return !out->points.empty();
}

// Every piece of the AC's model that has points. Only on the exe the offsets were read from.
inline std::vector<ModelPiece> ReadModelPoints(Memory& m, const AddressTable& t, uint64_t player) {
    std::vector<ModelPiece> all;
    uint64_t model = 0;
    if (!t.knownBuild || !t.base || !player || !m.HasVtable(player, t.Get(Addr::PlayerInsVtable)) ||
        !m.Read(static_cast<uintptr_t>(player + layout::kPlayerModel), &model) || !PlausiblePointer(model))
        return all;
    for (int i = 0; i < layout::kMostParts; ++i) {
        uint64_t part = 0;
        uint8_t many = 0;
        int32_t count = 1;
        if (!m.Read(static_cast<uintptr_t>(model + layout::kModelParts + static_cast<uint64_t>(i) * 8), &part) || !PlausiblePointer(part) ||
            !m.Read(static_cast<uintptr_t>(part + layout::kPartManyPieces), &many) ||
            (many && !m.Read(static_cast<uintptr_t>(part + layout::kPartPieceCount), &count)))
            continue;
        for (int k = 0; k < std::min<int32_t>(count, layout::kMostPieces); ++k) {
            uint64_t piece = 0;
            ModelPiece p;
            p.part = i;
            p.piece = k;
            if (m.Read(static_cast<uintptr_t>(part + layout::kPartPieces + static_cast<uint64_t>(k) * 8), &piece) && ReadPiece(m, t, piece, &p))
                all.push_back(std::move(p));
        }
    }
    return all;
}

// A gun's muzzle: its model looks along -Z, and rifle 10020100's points 200 and 300 lie 3.58 m that way, where the drawn muzzle is
// [live, run71]. Of the points 1 to 9 m ahead (a set of marks at 10, 20, 30 and 40 m is no gun) and no more than 1.5 m off the
// line, the furthest; of two in one place the first. Null: none. A blade's (300) is found as well: what is in the hand must be known beside it.
inline const ModelPoint* LikelyMuzzle(const ModelPiece& p) {
    const ModelPoint* best = nullptr;
    for (const ModelPoint& q : p.points) {
        const float ahead = -q.at[2];
        if (!(ahead > 1.0f && ahead < 9.0f) || !(std::hypot(q.at[0], q.at[1]) < 1.5f)) continue;
        if (!best || ahead > -best->at[2] + 0.01f) best = &q;
    }
    return best;
}

}  // namespace rv::bridge
