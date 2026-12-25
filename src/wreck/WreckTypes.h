#pragma once

// A killed enemy comes apart (docs/WRECK.md): what the parts of the feature tell each other. The owner, 2026-12-25: "implement mesh
// slicing like we have in genko", and "have the meshes of enemies be sliced with melee and explode into pieces with gun shots, right now
// there is an explosion and it looks nice but if we had pieces fly off the enemies that are their own mesh it would look even better".
//
//   the deaths  (wreck/DeathWatch.*)  who died, by what, from where                                -> Death
//   the mesh    (wreck/EnemyMesh.*)   which draws are that enemy's, its triangles and bones         -> Body
//   the break   (wreck/Break.h)       the sword's plane cuts it; a gun's kill bursts it into parts  -> Broken
//   the motion  (wreck/PieceMotion.h) each piece falls, tumbles, lands                              -> Rigid, one a piece and frame
//   the picture (wreck/WreckDraw.*)   the pieces in both eyes, or in the game's own draws; the cut faces glow and cool
//
// Plain data, no Windows, D3D or game code. World metres, the game's axes (Y up). Everything here is relative to `Body::origin`
// (the enemy's place at its death), so floats stay exact far from the world's middle.

#include <array>
#include <cstdint>
#include <vector>

namespace rv::wreck {

struct V3 {
    float x = 0, y = 0, z = 0;
};
struct Quat {
    float x = 0, y = 0, z = 0, w = 1;
};
// p' = Rotate(turn, p - about) + about + move, with p from Body::origin.
struct Rigid {
    Quat turn;
    V3 about, move;
};
// p' = m * (p, 1).
struct M34 {
    float m[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
};

enum class By : uint8_t { Sword, Gun, Other };  // Other: a wall, a mission's script, another enemy: nothing is broken

struct Death {
    uint64_t handle = 0;    // the enemy's (bridge/TargetObjects.h)
    uint64_t tickMs = 0;
    By by = By::Other;
    V3 place;               // world: its feet
    float radius = 0, height = 0;
    V3 at;                  // world: where it was hit
    V3 dir;                 // unit: the way the blow or the shots went
    V3 normal;              // the sword: unit, across the cut's plane through `at`; 0: a stab, or not known
    bool stab = false;
    float strength = 1;     // 0..1
    V3 speed;               // m/s: how it went when it died (a boosting AC); its pieces go on with it
    bool flying = false;    // its feet were not on the ground: their height says nothing about where the ground is
};

// One draw of the enemy: one mesh with one material.
struct Part {
    uint64_t key = 0;                               // the mesh's, the same for every enemy of this model
    std::vector<V3> bind;                           // as in the vertex buffer
    std::vector<std::array<uint16_t, 4>> joint;     // rows of `palette`
    std::vector<std::array<float, 4>> weight;       // adds up to 1; a rigid mesh: {1, 0, 0, 0}
    std::vector<uint32_t> index;                    // triangles, as drawn
    std::vector<M34> palette;                       // bind -> world from Body::origin, as drawn at the death
};
struct Body {
    uint64_t handle = 0;
    V3 origin;                                      // world
    std::vector<Part> parts;
};

// A vertex the cut made: every lane of `a` and `b` (same part) mixed by `t`, a + (b - a) * t. The PLACES as posed at the death, not the
// ones in the bind pose: only those lie on the cut. `a` and `b` may be earlier ones of this list (a torso torn twice).
struct NewVertex {
    uint32_t a = 0, b = 0;
    float t = 0;
};
struct PartPieces {
    std::vector<NewVertex> added;                   // their numbers go on from the part's own vertices
    std::vector<std::vector<uint32_t>> index;       // one triangle list a piece (Broken::pieces of them), may be empty
};
// The closed faces of a cut: molten where the blade went through, then cold metal. From Body::origin, as at the death.
struct Cap {
    int piece = 0;
    std::vector<V3> at;
    std::vector<uint32_t> index;                    // turned as the enemy's own triangles are
    V3 normal;                                      // out of the piece
    std::vector<float> edge;                        // one a point: metres to the face's own rim
    int cut = 0;                                    // which cut made it; the two sides of one have the same
    bool wound = false;                             // not a cut's: where the blade went in or came out (a stab), on the hull
};
struct Piece {
    V3 middle;                                      // of its mass, from Body::origin
    V3 half;                                        // its box about `middle`
    float share = 0;                                // 0..1 of the whole
    std::vector<V3> hull;                           // its outermost points (20 at most), from Body::origin: what lands on the ground
    int body = 0;                                   // pieces with the same number still hang together by `joints`
};
// Two pieces that still hold together: an arm at its shoulder. The motion lets it bend, and give way.
struct Joint {
    int a = 0, b = 0;                               // pieces; `a` is the heavier one
    V3 at;                                          // from Body::origin
};
// Cut: in two or more by the sword. Fold: whole, its joints give way. Burst: apart, thrown by a shot.
enum class Fall : uint8_t { Cut, Fold, Burst };
struct Broken {
    uint64_t handle = 0;
    Fall fall = Fall::Cut;
    std::vector<Piece> pieces;
    std::vector<PartPieces> parts;                  // as Body::parts
    std::vector<Cap> caps;
    std::vector<Joint> joints;
};

}  // namespace rv::wreck
