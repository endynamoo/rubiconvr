#pragma once
// The closing view, the live part (docs/COMFORT.md "The view"): the words `vignette`, `shape`, `narrow`, `blink` (and `tint`, `blinkhold`,
// `blinkdark`) of rubiconvr_comfort.txt, which comfort/MotionLive.* reads for all of comfort.
//
// Which way a value goes:
//   any thread                               Blink: a short dark, at the next picture
//   the Present thread (render/NsReplay.cpp) DrawEye, once for each finished eye image; it never waits
//   our own slow thread                      the shaders and buffers, the log
//   to the XR thread                         upscale::eyes::SetSideLimit: with `narrow`, what the headset need not be given
// Nothing of the game's is written here but the finished picture. Off: one load a frame.

#include "comfort/VignetteStory.h"
#include "reload/MagazineView.h"

namespace rv::comfort {

// A short dark, if the pilot has chosen `blink`: 1 (view::kAtSnap) at a snap turn, at most view::kAtBoost at a quick boost. Any thread, no wait.
// Asked too often, it holds instead of flickering, and never begins more than twice in a second.
void Blink(float strength);

namespace view {

// Once, at the mod's start, after the comfort words' reader.
void Start();
// Something of it is switched on.
bool Wants();
// One finished eye image at Present: the left eye's, then the right's. After everything of the world and the sword; what must be seen over the
// dark edges (the visor, the crosses, the horizon) is drawn after it. The HUD and the reticle are layers of their own, above.
void DrawEye(const reload::view::EyeShot& e);

}  // namespace view
}  // namespace rv::comfort
