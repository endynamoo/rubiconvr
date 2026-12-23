#pragma once

// The chest on the hips as they stand now (docs/VRIK-V1-BUILD.md 16). Pure (no Windows or game code): arm_grip_selftest.
//
// The answer is in both of the pose's arrays: in the model array every bone where it belongs, in the local one the chest as it is turned
// against the hips OF THE FRAME IT WAS SOLVED FROM. By the time the game's next frame uses it, its hips have turned on. While nothing is
// fired that is nothing: the AC's whole body turns to where it walks (body/FacingNow.h) and the hips stand still in it. While a gun is
// fired the body holds its facing, and the hips turn under the chest with every new direction of the walk, by several degrees a frame.
// Whoever makes the bones from the local array then has the whole upper body turned by one frame of that, and decaying as they come to
// rest: in run93 the gun swung by 8 to 11 degrees beside a hand held still while the AC fired and changed its direction, and by 0.3 while it
// fired on the spot. So the chest's own turn is made anew for the hips the game has just written, each time.
//
// Only its turn. Its place in its parent stays the bone's own: the game leaves a place there as it finds it (body/ArmGrip.h).

#include <cstdint>

#include "body/VrikFrame.h"

namespace rv::vrik {

inline constexpr int kMostHips = 12;  // the bones the chest hangs from; an AC has four or five

// The bone the chest hangs from, in the model, made from the local array's bytes. False: one of them is no whole transform (the game is at it).
inline bool HipsNow(const BodyRig& rig, const uint8_t* local, size_t bytes, Qs* out) {
    if (!local || rig.spine < 0 || rig.spine >= rig.n || bytes < static_cast<size_t>(rig.n) * kQs) return false;
    int chain[kMostHips], n = 0;
    for (int b = rig.parents[rig.spine]; b >= 0; b = rig.parents[b]) {
        if (n == kMostHips) return false;
        chain[n++] = b;
    }
    if (!n) return false;
    Qs at;
    while (n) {
        const Qs x = body::LoadQs(local + static_cast<size_t>(chain[--n]) * kQs);
        if (!WholeQs(x)) return false;
        at = Mul(at, x);
    }
    at.q = QNorm(at.q);
    *out = at;
    return true;
}

// The answer's chest, turned against these hips so that it stands in the model as it was solved. False: the chest is not ours, nothing changed.
inline bool StandOn(const BodyRig& rig, const Qs& hips, Solution* s) {
    if (rig.spine < 0 || rig.spine >= s->bones || !(s->moved[rig.spine] & kMovedLocal)) return false;
    s->local[rig.spine].q = QNorm(QMul(QConj(hips.q), s->solved[rig.spine].q));
    return true;
}

// A bone made from the local array's bytes up its parents, as the game makes its model array.
inline bool MadeOf(const BodyRig& rig, const uint8_t* local, size_t bytes, int bone, Qs* out) {
    if (!local || bone < 0 || bone >= rig.n || bytes < static_cast<size_t>(rig.n) * kQs) return false;
    Qs x = body::LoadQs(local + static_cast<size_t>(bone) * kQs);
    int guard = 0;
    for (int p = rig.parents[bone]; p >= 0; p = rig.parents[p]) {
        if (++guard > rig.n) return false;
        x = Mul(body::LoadQs(local + static_cast<size_t>(p) * kQs), x);
    }
    *out = x;
    return true;
}

}  // namespace rv::vrik
