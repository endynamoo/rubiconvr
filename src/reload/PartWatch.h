#pragma once
// Where every bone of the two arm weapons is, in every game frame (docs/RELOAD-PARTS.md "The watch"): read through the
// game bridge, never written. The live part is PartWatch.cpp; how a weapon's pose is found, checked and lost again is
// PartFind.h (the way there is written down in it), what a reload's track is and the trace's lines are PartTrack.h (both
// pure: part_watch_selftest).
//
// rubiconvr_reload.txt, re-read live:
//   parts trace     the weapons' bones by name and rest place into the log; every reload, a line a bone a frame, into
//                   rubiconvr_reload_parts.csv (the run before it: rubiconvr_reload_parts_before.csv)
//   parts off       nobody is handed anything: the reload as it was. `parts trace` still reads
//
// Threads: one of ours reads, some hundreds of times a second while it is on; another writes the file and hands on the
// tracks. Everything below may be asked from any thread: no lock of ours, no waiting.
#include <cstdint>
#include <string>
#include <vector>

#include "body/BodyPose.h"
#include "reload/PartPlan.h"
#include "reload/PartTypes.h"
#include "reload/ReloadTypes.h"

namespace rv::reload::watch {

// Offsets, for who writes what this part reads (PartHold).
inline constexpr uint32_t kPoserPose = 0xA0;       // the poser: its pose (the poser itself has no bones)
inline constexpr uint32_t kObjectToPose = 0x18;    // that pointer goes into the m_animPose object, this far
// In the pose, counted from that pointer. It is Havok's hkaPose, at the object's +0x78.
inline constexpr uint32_t kPoseSkeleton = 0x60;    // hkaSkeleton*
inline constexpr uint32_t kPoseLocal = 0x68;       // hkArray<hkQsTransform>: each bone in its parent
inline constexpr uint32_t kPoseModel = 0x78;       // hkArray<hkQsTransform>: each bone in the weapon model's own space
inline constexpr uint32_t kPoseFlags = 0x88;       // hkArray<uint32>: body/BodyPose.h kBoneModelDirty and its fellows

// What a weapon model is made of. Never freed or changed: a pointer to it stays good.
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

// The offsets from the player to the poser: the exe's, or what a search found (PartFind.h).
struct Route {
    uint32_t model = 0x47F8;
    uint32_t poser[4] = {0x190, 0, 0x10, 0};
    int steps = 3;
    bool Known() const { return steps == 3 && poser[0] == 0x190 && poser[1] == 0 && poser[2] == 0x10; }
};

// One arm's weapon as last looked at. Every address was checked at that look; ask StillThere again before a write.
struct Watched {
    bool ok = false;
    Arm arm = Arm::Left;
    uint32_t weapon = 0;               // the game's id (Ammo::weapon)
    uint64_t player = 0;
    uint64_t part = 0;                 // the weapon's model, a CSPartsModelIns
    uint64_t deco = 0, ctrl = 0;       // its animation's data and AnimCtrl (0: not known)
    uint64_t poser = 0, poserVt = 0;   // the poser and its vtable (an address in the exe)
    uint64_t object = 0, objectVt = 0; // the m_animPose object, which owns the bones, and its vtable
    uint64_t pose = 0;                 // [poser + kPoserPose] = object + kObjectToPose
    uint64_t skeleton = 0;             // [pose + kPoseSkeleton]
    uint64_t local = 0, posed = 0, flags = 0;  // the three arrays' data
    int bones = 0;
    Route route;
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

// Once, at the mod's start, after the bridge and the ammunition. Reads only while rubiconvr_reload.txt is there.
void Start(const Others& others);

// Any thread. False: not found, or not looked at in the last quarter second. Asking starts the watch.
bool Latest(Arm arm, Watched* out);

// Any thread, right before a write: the whole way from the player to these very bones once more, about twenty guarded reads.
bool StillThere(const Watched& w);

}  // namespace rv::reload::watch
