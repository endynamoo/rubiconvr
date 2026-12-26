#pragma once
// Comfort, the anchors' live part (docs/COMFORT.md "What stands still with you"): the cockpit, the visor, the crosses and the horizon in both eyes.
// The words are rubiconvr_comfort.txt's `around`, `clear`, `crosses` and `horizon` (comfort/ComfortConfig.h); with all of them off nothing runs here.
//
// Which way a value goes:
//   the Present thread (render/NsReplay.cpp)  DrawEye, once for each finished eye image, with the words, the measure and the seat as they are now
//   our own slow thread                       the shaders and buffers, the log
// Nothing of the game's is read here but the finished picture and its depth, and nothing written but the picture.
#include "reload/MagazineView.h"

namespace rv::comfort::anchors {

// Once, at the mod's start, after comfort::Start.
void Start();
// Something of ours is asked for: the scene's depth is looked for.
bool Wants();
// One finished eye image at Present: the left eye's, then the right's. The last of all that is drawn into it, after the vignette too: the frame is
// nearest to the eye, and what stands still has to be seen where the view closes. Never waits.
void DrawEye(const reload::view::EyeShot& e);

}  // namespace rv::comfort::anchors
