#pragma once
// Where every bone of the two arm weapons is, in every game frame (docs/RELOAD-PARTS.md "The watch"): read through the
// game bridge, never written. The live part is PartWatch.cpp; how a weapon's pose is found, pinned and lost again is
// PartFind.h, what a reload's track is and the trace's lines are PartTrack.h (both pure: part_watch_selftest).
//
// The way to a weapon's pose. The game's own names (at +0x48) and vtables, seen in run14's head probe:
//   "CSPartsModelIns(WP_R_4610).chrDecoAnimData.animpose", vtable +0x3A79088: the POSER of one weapon model. It is the class
//   of the AC's own "ChrIns(c0000).m_animToMdlModifier" at PlayerIns +0x58 +0x120, whose pose the arms are written into
//   [poser +0xA0] the POSE: an object with Havok's hkaPose in it: the skeleton +0x60, the local array +0x68, the model array
//   +0x78, the bones' flags +0x88. For the AC's own pose all of that is seen live (run32); for a weapon's it is taken from
//   the same class and checked at every find: until a run's log says `parts: ... found`, a guess
//
// Threads: one of ours reads, some hundreds of times a second while it is on. Everything below may be asked from any
// thread: no lock, no waiting.
#include <cstdint>
#include <string>
#include <vector>

#include "body/BodyPose.h"
#include "reload/PartPlan.h"
#include "reload/PartTypes.h"
#include "reload/ReloadTypes.h"

namespace rv::reload::watch {

// Offsets, for who writes what this part reads (PartHold). In the poser and in the pose.
inline constexpr uint32_t kPoserPose = 0xA0;       // the poser: its pose
inline constexpr uint32_t kPoseSkeleton = 0x60;    // the pose: hkaSkeleton*
inline constexpr uint32_t kPoseLocal = 0x68;       // hkArray<hkQsTransform>: each bone in its parent
inline constexpr uint32_t kPoseModel = 0x78;       // hkArray<hkQsTransform>: each bone in the weapon model's own space
inline constexpr uint32_t kPoseFlags = 0x88;       // hkArray<uint32>: body/BodyPose.h kBoneModelDirty and its fellows

// What a weapon model is made of. Made once for each generation and never freed or changed: a pointer to it stays good.
struct Rig {
    std::string model;                 // WP_R_4610
    std::vector<std::string> names;
    std::vector<int16_t> parents;
    std::vector<body::Xf> rest;        // the skeleton's reference pose in the weapon model's own space
    // From the weapon model's own space to the weapon bone's frame, the one PartTrack and WeaponPlan use:
    // body::Compose(bone, toWeapon). `measured` false: not known, and the identity.
    body::Xf toWeapon;
    bool measured = false;
};

// One arm's weapon as last looked at. Every address was checked at that look; check again before a write.
struct Watched {
    bool ok = false;
    uint32_t weapon = 0;               // the game's id (Ammo::weapon)
    uint64_t player = 0;
    uint64_t poser = 0, poserVt = 0;   // the poser and its vtable (an address in the exe)
    uint64_t pose = 0;                 // [poser + kPoserPose]
    uint64_t skeleton = 0;             // [pose + kPoseSkeleton]
    uint64_t local = 0, posed = 0, flags = 0;  // the three arrays' data (0: not there)
    int bones = 0;
    uint32_t generation = 0;           // up by one when any of the above, or the rig, is another
    const Rig* rig = nullptr;          // this generation's; never null while ok
    uint64_t tickMs = 0;               // GetTickCount64 of the look
};

// Other parts' words to the watch; any may be null.
struct Others {
    // Whether something of ours writes this arm's weapon bones now (PartHold): such a reload is never handed on as the game's.
    bool (*writing)(Arm arm) = nullptr;
    // A whole watched reload of the game's own, on our own slow thread (PartPlanStore).
    void (*track)(const PartTrack& track) = nullptr;
};

// Once, at the mod's start, after the bridge and the ammunition. Reads only while rubiconvr_reload.txt asks for it.
void Start(const Others& others);

// Any thread. False: not found, or not looked at in the last quarter second. Asking starts the watch.
bool Latest(Arm arm, Watched* out);

// Any thread, right before a write: the whole way from the player to these very bones once more, about twenty guarded reads.
bool StillThere(const Watched& w);

}  // namespace rv::reload::watch
