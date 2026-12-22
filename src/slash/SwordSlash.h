#pragma once
// The slash along the player's real cut, the live part (docs/SWORD-SLASH.md).
//   rubiconvr_sword_slash.txt   next to the game's exe, read again every 250 ms (slash/SlashConfig.h). No file: off
//
// Which way a value goes:
//   the arms' thread   (body/Vrik.cpp)       AfterSolve: this frame's blade, touch and cockpit become a slash's place
//   the Present thread (render/NsReplay.cpp) DrawEye, once for each finished eye image; it never waits
//   our own slow thread                      the file, the shaders and buffers, the log
// Nothing of the game's is written here but the finished picture.

#include <cstdint>

#include "body/VrikSolution.h"
#include "reload/MagazineView.h"
#include "slash/SlashStory.h"

namespace rv::slash {

// Once, at the mod's start.
void Start();
// The arms' thread, after the blade and its hits of this frame are made (blade::draw::AfterSolve).
void AfterSolve(const vrik::Solution& s);
// The file is there: the scene's depth is looked for.
bool Wants();
// One finished eye image at Present: the left eye's, then the right's. After the blade.
void DrawEye(const reload::view::EyeShot& e);

// For another picture of the slash (the game's own effect, once it is caught): the slashes of that game frame, the newest
// first, at most kMostSlashes. Any thread, a few microseconds. With `picture off` in the file only this is worked out.
int PlacesNow(uint64_t frame, Place out[kMostSlashes]);

}  // namespace rv::slash
