#pragma once

// Where each hand's gun points, for the hand aim (docs/HAND-AIM.md): one ray per hand in the game's world
// space (metres, the game's axes), its origin on the barrel's line where a shot starts (BarrelAim.h ShotStart), `dir` of unit length, `tickMs` the
// GetTickCount64 it was made at. Any thread, never blocks. False (and `valid` false) while there is none.

#include <cstdint>

namespace rv::aim {

struct HandRay {
    bool valid;
    float origin[3];
    float dir[3];
    uint64_t tickMs;
};

bool LatestRay(int hand /*0 left, 1 right*/, HandRay* out);

// The weapon bone's axis the barrel runs along, as the VRIK body has it (`barrel`): +-1 X, +-2 Y, +-3 Z; the left hand's with
// its Y turned round. +X until it is told.
void SetBarrelAxis(int rightAxis);
int BarrelAxisOf(int hand);

}  // namespace rv::aim
