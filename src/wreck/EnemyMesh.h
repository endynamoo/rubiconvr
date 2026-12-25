#pragma once

// The enemies' draws, found in the game's own command lists (docs/WRECK.md). Behind rubiconvr_wreck.txt next to the game's exe. The file must be
// there when the game starts (the pipelines are noted as they are made); its words are read again live. Without it nothing is listened to.
//
//   probe        read-only: for each kind of enemy its meshes, their vertices, how their bones are bound, the passes that draw them; after each
//                death how long every one of its draws goes on, and what new ones appear at its place
//   copy         ... and each kind's meshes copied out of the card's memory once, and what they are
//   range <m>    how far off enemies are looked at (200)
//   off
//
// Nothing of the game is changed. The log: "wreck:" lines, a few for each kind of enemy and each death.

#include <windows.h>
#include <d3d12.h>

#include <cstdint>
#include <vector>

#include "wreck/MeshCopy.h"
#include "wreck/Roster.h"

namespace rv::wreck {

inline constexpr const wchar_t* kFile = L"rubiconvr_wreck.txt";

// The loader's thread, before nsprobe::Start.
void Start();
bool Armed();

// The Present hook, at each real Present: a frame ends.
void OnPresent();
// The probe's ExecuteCommandLists detour, before the game's call. `submit` and `signal`: the runtime's own.
void OnEcl(ID3D12CommandQueue* queue, unsigned n, ID3D12CommandList* const* lists, SubmitFn submit, SignalFn signal);

// Who is in the world, the player's AC first. nullptr (the default): the bridge says it (Roster.h). For the self-test.
using PeopleFn = void (*)(uint64_t nowMs, float range, std::vector<Person>* out);
void SetPeople(PeopleFn fn);

}  // namespace rv::wreck
