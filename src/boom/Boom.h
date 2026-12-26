#pragma once
// The explosion of a dying enemy, the live part (docs/BOOM.md). It adds to the game's own and changes nothing of it.
//   rubiconvr_boom.txt   next to the game's exe, read again every 250 ms (boom/BoomConfig.h). No file: off
//
// Which way a value goes:
//   whoever sees it  (any thread of ours)     Burst: a blast into a box, without a lock
//   the Present thread (render/NsReplay.cpp)  DrawEye, once for each finished eye image: takes the blasts out, moves the clocks on, draws. It never waits
//   our own slow thread                       the file, the shaders and buffers, the log; with the word `deaths` it listens to who died
// Nothing of the game's is written here but the finished picture, and its depth is read.

#include "boom/BoomTypes.h"
#include "reload/MagazineView.h"
#include "wreck/WreckTypes.h"

namespace rv::boom {

// Once, at the mod's start.
void Start();
// Something blew up, from any thread: some tens of nanoseconds, no lock, nothing allocated. False: it is switched off, or 32 of them wait already.
bool Burst(const Blast& b);
// An enemy shot down, as a blast: for wreck/BreakUp.h, which says when.
void ShotDown(const wreck::Death& d);
// The file is there: the scene's depth is looked for.
bool Wants();
// One finished eye image at Present: the left eye's, then the right's. After the enemies' pieces, before all that is the player's own.
void DrawEye(const reload::view::EyeShot& e);

}  // namespace rv::boom
