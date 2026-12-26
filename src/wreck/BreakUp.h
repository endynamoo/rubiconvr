#pragma once

// The killed enemy comes apart, live (docs/WRECK.md "Joined"): who died (DeathWatchLive.h) -> its body as last drawn (EnemyMesh.h Take) -> the break
// (Break.h) -> the pieces in the game's own draws (Show) -> their fall, a step each frame (PieceMotion.h, Move) -> gone (Drop).
//
// Two threads of ours. The MAKER breaks: it waits for a pose from after the death, cuts, and shows; what can be learnt of a mesh beforehand
// (ShellPrep.h, 50 ms for an AC) it learns while the enemy lives. The MOVER wakes with each of the game's frames and moves all that lies about.
// Nothing here runs on a thread of the game's, and whenever something is missing the enemy is drawn as the game draws it.
//
// The word `break` in rubiconvr_wreck.txt; the words of PieceConfig.h tune it, live.

#include <cstdint>
#include <vector>

#include "wreck/WreckTypes.h"

namespace rv::wreck::breakup {

// What it asks of the rest of the mod. All of them quick, from any thread.
struct World {
    float (*speed)() = nullptr;                               // the world's seconds a real one has (slow motion)
    bool (*play)() = nullptr;                                 // false: a scene, the garage, a loading screen: everything is let go
    bool (*still)() = nullptr;                                // the game stands still (its pause menu)
    void (*ground)(V3, float, std::vector<V3>*) = nullptr;    // DeathWatchLive.h GroundNear
    void (*want)(bool) = nullptr;                             // ... Want
    void (*blast)(const Death&) = nullptr;                    // shot down: its fire, in the moment its pieces are there (or it is left to the game)
};
// Once, at the mod's start, after wreck::Start and deaths::Start. `file`: the switch file's whole path.
void Start(const wchar_t* file, const World& world);

// deaths::Listen. They only note it down.
void Died(const Death& d);
void Rose(uint64_t handle);

struct Tally {
    uint32_t died = 0, broken = 0, left = 0, over = 0, rose = 0, learnt = 0;  // left: the game's own way; learnt: meshes prepared while alive
    int lying = 0;                                                             // in pieces now
};
Tally SoFar();

}  // namespace rv::wreck::breakup
