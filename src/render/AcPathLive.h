#pragma once

// The camera's path meter, the running part (camwrite/AcPath.h, docs/CAMERA-PATH.md). The camera watcher pushes one
// note a game frame (a ring, never waiting); the keeper's thread (render/CamWrite.cpp) works them out, logs the
// `path:` line once a second and, with the head file's `path csv`, writes rubiconvr_ac_path.csv next to the game.
// Touches no game memory and hooks nothing.

#include <cstdint>
#include <string>

#include "camwrite/AcPath.h"

namespace rv::acpath {

inline constexpr const wchar_t* kCsvFile = L"rubiconvr_ac_path.csv";

// The camera watcher: a frame's note. Never waits, never allocates.
void Push(const Note& n);

// The palettes' writer, under its lock (one at a time): the root the AC of frame `present` is drawn with, and the AC's
// place when that pose was read. Never waits.
void PushDrawn(uint64_t present, V3 root, V3 place);

// The keeper's thread, all three. `dir`: the game's folder, with its slash; `step`: liveplace::Step.
void Configure(const std::wstring& dir, bool csv, int step);
void Tick();
void LogSecond();

}  // namespace rv::acpath
