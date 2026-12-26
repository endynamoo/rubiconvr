#pragma once
// The sparks of the sword, the live part (docs/SPARKS.md).
//   rubiconvr_sparks.txt   next to the game's exe, read again every 250 ms (sparks/SparkConfig.h). No file: off
//
// Which way a value goes:
//   the arms' thread   (body/Vrik.cpp)       AfterSolve: this frame's blade, the hits' news, the AC's own arms -> the sparks
//   the Present thread (render/NsReplay.cpp) DrawEye, once for each finished eye image; it never waits. The left eye's depth is asked where
//                                            the blade is in it, and the answer of two or three frames ago goes to the sparks
//   our own slow thread                      the file, the shaders and buffers, the log
// Nothing of the game's is written here but the finished picture, and its depth is read.

#include "blade/BladeTypes.h"
#include "body/VrikSolution.h"
#include "reload/MagazineView.h"

namespace rv::sparks {

// Once, at the mod's start.
void Start();
// The arms' thread, after the blade and its hits of this frame are made. `bones`: each arm's upper arm, forearm and wrist, as for
// blade::draw::AfterSolve: what the blade touches there is no touch.
void AfterSolve(const vrik::Solution& s, const int bones[blade::kArms][3]);
// The file is there: the scene's depth is looked for.
bool Wants();
// One finished eye image at Present: the left eye's, then the right's. After the slash.
void DrawEye(const reload::view::EyeShot& e);

}  // namespace rv::sparks
