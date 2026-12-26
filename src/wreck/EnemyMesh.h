#pragma once

// The enemies' draws, found in the game's own command lists (docs/WRECK.md). Behind rubiconvr_wreck.txt next to the game's exe. The file must be
// there when the game starts (the pipelines are noted as they are made); its words are read again live. Without it nothing is listened to.
//
//   probe        read-only: for each kind of enemy its meshes, their vertices, how their bones are bound, the passes that draw them; after each
//                death how long every one of its draws goes on, and what new ones appear at its place
//   copy         ... and each kind's meshes copied out of the card's memory once, and what they are
//   range <m>    how far off enemies are looked at (200)
//   pieces       the meshes and poses of the enemies near are kept ready, and one of them can be drawn in pieces:
//
//     Take(handle, &body);              // its meshes, as they were drawn in one frame: before its death or after it
//     ... cut it (wreck/Break.h) ...
//     Show(broken);                     // from now on the game's own draws of that enemy draw the pieces
//     Move(handle, rigid, n);           // where each piece is; every frame
//     Drop(handle);                     // the game's draws are its own again
//
//   break        ... and whoever is killed comes apart (wreck/BreakUp.h)
//   way recorded | submitted            for tests: how that enemy's draws are told from those of others with the same mesh (docs/WRECK.md)
//   off
//
// `probe` and `copy` change nothing of the game's. The log: "wreck:" lines, a few for each kind of enemy and each death.

#include <windows.h>
#include <d3d12.h>

#include <cstdint>
#include <vector>

#include "wreck/MeshCopy.h"
#include "wreck/Roster.h"
#include "wreck/WreckTypes.h"

namespace rv::wreck {

inline constexpr const wchar_t* kFile = L"rubiconvr_wreck.txt";

// The loader's thread, before nsprobe::Start.
void Start();
bool Armed();

// The Present hook, at each real Present: a frame ends.
void OnPresent();
// The probe's ExecuteCommandLists detour, before the game's call. `submit` and `signal`: the runtime's own.
void OnEcl(ID3D12CommandQueue* queue, unsigned n, ID3D12CommandList* const* lists, SubmitFn submit, SignalFn signal);

// ---- An enemy in pieces: from any thread of ours, never from the game's (they take a lock of ours and some milliseconds) ----

struct TakeSay {
    const char* why = "";      // when there is nothing to take (a literal)
    uint64_t poseMs = 0;       // GetTickCount64 of the frame the pose is from: before the death or after it
    int filled = 0;            // meshes not drawn in that frame: as they were a moment before
    int meshes = 0, missing = 0;  // in the body, and those too small to matter that could not be read: they vanish when it breaks
    uint32_t triangles = 0;
};
// The enemy as it was last drawn, all its meshes from one frame. It may still live. False: say->why.
// `hurry`: it is dead, and there is no time to read the rest of it: up to a quarter may be missing.
bool Take(uint64_t handle, Body* out, TakeSay* say = nullptr, bool hurry = false);
// What was cut from the body last taken of that enemy: its draws are the pieces from the next frame on. False: `why`; the enemy stays whole.
bool Show(const Broken& broken, const char** why = nullptr);
// The pieces' places now, as many as Broken has, and the world's seconds since the death (slow motion counts slowly): the cuts cool by it.
// Without a call for three seconds the game's draws are its own again.
void Move(uint64_t handle, const Rigid* piece, int n, float age = 0);
// `keepHidden`: nothing of it is drawn any more, for as long as its character is in the world (its pieces are gone).
void Drop(uint64_t handle, bool keepHidden = false);

// Who could be taken now: seen whole, and not in pieces. And the frame a body's pose is from (GetTickCount64; 0: none).
void WholeOnes(std::vector<uint64_t>* handles);
// That mesh (Part::key) is no part of an enemy after all: a wall it stands at. It is not taken with one any more.
void NotTheirs(uint64_t key);
uint64_t PoseTime(uint64_t handle);
bool SizeOf(uint64_t handle, float* radius, float* height);  // metres; false: not in the world
// Set at each of the game's frames, for one waiting thread of ours. Null before Start.
HANDLE FrameBeat();

struct Showing {
    bool there = false;        // shown, or about to be
    uint32_t frames = 0;       // frames in which the game drew it for us
    uint64_t lastMs = 0;       // ... and when it did last (GetTickCount64). Long ago: the game has stopped drawing that enemy
};
Showing HowShown(uint64_t handle);

// For our own painter (WreckDraw.cpp), at Present after OnPresent: every enemy in pieces as the frame that has just ended shows it. How many.
struct WreckShot;
struct Measured;
int FrameShots(WreckShot* out, int most);
void Colour(const Measured& m);
// ... and who makes and frees what it needs, on our slow thread (WreckDraw.h Keep). Before Start.
void SetKeeper(void (*keep)(bool on));

// What it has cost since the start, all together: for the log and the self-test.
struct PieceCosts {
    uint64_t draws = 0, leftOut = 0, unknown = 0, noRoom = 0, rows = 0;  // draws made ours; passes a piece is missing in; draws of passes not known yet
    double recordMs = 0, submitMs = 0, presentMs = 0;                    // on the game's recording threads, at its submits, at Present
};
PieceCosts CostsSoFar();

// Who is in the world, the player's AC first. nullptr (the default): the bridge says it (Roster.h). For the self-test.
using PeopleFn = void (*)(uint64_t nowMs, float range, std::vector<Person>* out);
void SetPeople(PeopleFn fn);

}  // namespace rv::wreck
