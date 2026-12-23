#pragma once

// Holsters in the draw data (docs/HOLSTERS.md, docs/BONE-PALETTE.md): which of the AC's bone palettes is a weapon's, and
// where the bones it follows go while that weapon is stowed. A palette tells only which bones it moves with, and a gun
// that has never left the hand fits the Hand, the weapon bone and two fingers alike; the sword follows the Wrist
// (run62, run63 [live]). Moving the weapon bone alone would leave both on the arm. So a weapon's palette gets a hand and
// a wrist of its own (Solution::awayHand, awayWrist), and every bone below the elbow goes along with one of the two.
// The arm's own palettes are never touched by this. Pure: carry_pose_selftest.

#include <algorithm>
#include <cstdint>

#include "body/PaletteMath.h"
#include "body/PerBone.h"
#include "body/VrikMath.h"
#include "body/VrikSolution.h"

namespace rv::carry {

// One answer's stowed weapons, by bone.
struct Carried {
    bool any = false;
    int n = 0;                   // the skeleton's bones, while a weapon is away: `of` is theirs
    body::PerBone<uint8_t> of;   // 1: goes with the left arm's weapon, 2: the right's, 0: neither is away, or not below an elbow
    body::PerBone<body::Qs> to;  // model space, of those that go with one
};

inline void CarriedBones(const vrik::Solution& s, Carried* out) {
    out->any = false;
    out->n = 0;
    if (s.bones <= 0 || s.bones > vrik::kMostBones || (!s.away[0] && !s.away[1])) return;
    out->n = s.bones;
    std::fill_n(&out->of[0], out->n, uint8_t{0});
    // Every bone keeps its place against the hand (or the wrist) as the game's own pose has it.
    for (int side = 0; side < 2; ++side) {
        const int hand = s.handBone[side], wrist = s.wristBone[side];
        if (!s.away[side] || hand < 0 || hand >= s.bones || wrist < 0 || wrist >= s.bones) continue;
        for (int b = 0; b < s.bones; ++b) {
            if (s.below[b] != 1 + side * 2 && s.below[b] != 2 + side * 2) continue;
            const bool byHand = s.below[b] == 2 + side * 2;
            out->to[b] = vrik::Mul(byHand ? s.awayHand[side] : s.awayWrist[side], vrik::LocalFromModel(s.game[byHand ? hand : wrist], s.game[b]));
            out->of[b] = static_cast<uint8_t>(side + 1);
        }
        out->any = true;
    }
}

// For every other palette: a stowed weapon's bone stays in the real hand. An entry of the hand can carry its name (they
// have only ever moved as one), and would be drawn from the hand to the back.
inline void LeaveInHand(const vrik::Solution& s, body::Qs* solved, uint8_t* moved) {
    for (int side = 0; side < 2; ++side) {
        const int hand = s.handBone[side], weapon = s.weaponBone[side];
        if (!s.away[side] || hand < 0 || hand >= s.bones || weapon < 0 || weapon >= s.bones) continue;
        solved[weapon] = vrik::Mul(s.solved[hand], vrik::LocalFromModel(s.game[hand], s.game[weapon]));
        moved[weapon] = moved[hand];
    }
}

// Whose weapon a palette is, while that weapon is away: 1 the left arm's, 2 the right's; 0: none, leave it to the arms.
// A weapon is modelled about an origin of its own (7.5 to 7.9 m from the rest pose [live, run62, run63]); the arms, with
// the hands and fingers in one palette, are modelled in the rest pose (0.45 m).
inline int WeaponOf(const palette::Learned& l, const Carried& c) {
    if (!c.any || (l.bindMetres < 2.0f && l.bindDeg < 1.0f)) return 0;
    int side = 0;
    for (int i = 0; i < l.count && static_cast<size_t>(i) < l.bone.size(); ++i) {
        const int b = l.bone[i];
        if (b < 0) continue;
        if (b >= c.n || !c.of[b] || (side && c.of[b] != side)) return 0;
        side = c.of[b];
    }
    return side;
}

// palette::MovesTo for such a palette. `drawn`: the snapshot the palette was made from.
inline void CarriedMoves(const palette::Pose& drawn, const Carried& c, int side, int n, palette::Moves* out) {
    uint8_t moved[vrik::kMostBones];
    n = std::min(n, c.n);
    for (int b = 0; b < n; ++b) moved[b] = c.of[b] == side ? 1 : 0;
    palette::MovesTo(drawn, c.to, moved, n, out);
}

}  // namespace rv::carry
