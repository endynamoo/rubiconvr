#pragma once

// One frame's solved arms, handed from whoever solves them (the VRIK body, body/Vrik.h) to whoever writes them
// into what is drawn (render/Palette.h, docs/BONE-PALETTE.md 5). Pure.
//
// The two poses are whole ones, in the AC's model space, of the same skeleton: `source` is the game's pose the
// solve started from (one consistent snapshot, taken after the game wrote its camera), `solved` the same with the
// arms posed; a bone the solve did not move is the same in both, bit for bit. The writer uses only the change
// between them, so a solve that is a frame old still turns the arms about the right shoulder.

#include <cstdint>

#include "body/BodyPose.h"

namespace rv::body {

inline constexpr int kArmPoseBones = 256;

struct ArmPose {
    uint64_t frame = 0;  // counts up with each solve; the same number is the same solve
    int bones = 0;       // the skeleton's bone count
    Qs source[kArmPoseBones];
    Qs solved[kArmPoseBones];
};

// The newest solve, copied without waiting. False: none now (no hands tracked, the arms off, the gate shut): the
// game's own arms are then drawn. Called from the palette's own thread, several times a frame while it waits for
// this frame's solve.
using ArmPoseFn = bool (*)(ArmPose* out);

}  // namespace rv::body
