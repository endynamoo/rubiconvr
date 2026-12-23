#pragma once

// The VRIK body's answer for one game frame (body/VrikFrame.h solves it, body/Vrik.cpp publishes it): every
// bone's transform with the player's arms and chest in it, beside the game's own pose it was solved from.
// Where it is written is somebody else's business: Vrik.cpp puts it into the pose's arrays, and the draw data's
// writer can take the same answer (vrik::LatestSolution in body/Vrik.h). Pure, trivially copyable (a SeqBox).

#include <cstdint>

#include "body/BodyPose.h"

namespace rv::vrik {

inline constexpr int kMostBones = 256;  // the game's skeletons have 130 to 210 (docs/LEGS.md), an AC's own a few helpers more; as palette::kBones

enum : uint8_t {
    kMovedModel = 1,  // the bone's model-space transform is not the game's
    kMovedLocal = 2,  // ... and its place in its parent is not either (the rest are carried by their parents)
};

struct Solution {
    uint64_t frame = 0;       // the present count at the camera write the solve belongs to (vrik::Kick's)
    uint64_t poseFrame = 0;   // the one its game pose was read in: `frame`, or an earlier one when this look was torn
    uint64_t tickMs = 0;      // GetTickCount64 at the solve
    uint32_t count = 0;       // solves so far
    uint32_t layout = 0;      // acEyes::LayoutGeneration of the skeleton the bone numbers belong to
    int32_t bones = 0;        // the skeleton's bone count; 0: nothing is posed now (the game's pose stands)
    float fade[2] = {};       // how far each arm is the player's (0 left, 1 right; 0..1), already in `solved`
    // The AC's own matrix as the solve read it (the physics module's): world = acPos + acTurn * model. `placed` false:
    // not read this once, or a test pose.
    bool placed = false;
    camwrite::V3 acPos;
    stereo::Quat acTurn;
    uint8_t moved[kMostBones] = {};  // kMovedModel | kMovedLocal, by bone number
    body::Qs game[kMostBones];       // the game's own pose, model space
    body::Qs solved[kMostBones];     // with the arms and the chest posed, model space (a bone not moved: the game's)
    body::Qs local[kMostBones];      // the same pose, each bone in its parent
    // A weapon that is stowed, or on its way (carry/CarryPose.h), by arm slot. Its mesh hangs on its arm somewhere below the
    // elbow, and not always on the weapon bone: the right gun goes with the hand, the left sword with the wrist [live, run62
    // and run63's palettes]. So this says where that hand and that wrist would be if they still carried it there; the bones
    // in `solved` are the real hand's (and the weapon bone, which is in its holster). carry/CarryPalette.h reads it.
    uint8_t away[2] = {};
    uint8_t below[kMostBones] = {};  // while one is away: 1 and 2 the left arm's bones below the elbow (2: at or under the Hand), 3 and 4 the right's
    int32_t handBone[2] = {-1, -1}, wristBone[2] = {-1, -1}, weaponBone[2] = {-1, -1};
    body::Qs awayHand[2], awayWrist[2];
};

}  // namespace rv::vrik
