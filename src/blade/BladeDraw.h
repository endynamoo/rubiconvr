#pragma once
// The energy blade in both eyes, the live part (docs/BLADE.md "The picture"): a white-hot beam out of the AC's weapon, its
// glow and its trail, drawn into each finished eye image before it goes to the headset.
//   rubiconvr_blade.txt   next to the game's exe, read again every 250 ms; its words for the picture are in
//                         blade/BladeDrawConfig.h. Without the file nothing here runs
//
// Which way a value goes:
//   the arms' thread   (body/Vrik.cpp)       AfterSolve: this frame's blade and the AC it hangs on are kept, by game frame
//   the Present thread (render/NsReplay.cpp) DrawEye, once for each finished eye image, with the blade of the game frame that
//                                            image was drawn from. It never waits: what is not ready is not drawn
//   our own slow thread                      the file, the shaders and buffers, the log
// Nothing of the game's is read or written here but the picture itself, and its depth is read.

#include "blade/BladeTypes.h"
#include "body/VrikSolution.h"
#include "reload/MagazineView.h"

namespace rv::blade::draw {

// Once, at the mod's start. `latest`: the newest Blade (blade/Blade.h Latest); null: only `test` draws.
void Start(bool (*latest)(Blade* out));

// The arms' thread, after a frame's answer was published AND the hand made its Blade of it (Blade.h AfterArms).
// `bones`: each arm's shoulder, elbow and wrist, for hiding the blade behind the AC's own arms where no depth is found.
void AfterSolve(const vrik::Solution& s, const int bones[kArms][3]);

// The file is there: the scene's depth is looked for.
bool Wants();

// One finished eye image at Present, in the PRESENT state and left in it: the left eye's first, then the right's. After
// the magazines (reload::view::DrawEye), with the same numbers.
void DrawEye(const reload::view::EyeShot& e);

}  // namespace rv::blade::draw
