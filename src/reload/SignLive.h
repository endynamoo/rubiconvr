#pragma once
// The sign at each gun that wants a reload, the live part (docs/RELOAD.md "The sign at the gun").
//   rubiconvr_reload_sign.txt   next to the game's exe, read again every 250 ms (reload/SignConfig.h). No file: off
//
// Which way a value goes:
//   the arms' thread   (reload/Reload.cpp)    AfterStep: what each gun needs, of the step just made
//                      (body/Vrik.cpp)        AfterSolve: where the guns are in this frame
//   the Present thread (render/NsReplay.cpp)  DrawEye, once for each finished eye image; it never waits
//   our own slow thread                       the file, the shaders and buffers, the log
// Without a word from the hands (reloads switched off, Hybrid, a menu that stops the camera) a sign goes out by itself in a quarter of a second.
// Nothing of the game's is written but the finished picture, and its depth is read.

#include "body/VrikSolution.h"
#include "reload/MagazineView.h"
#include "reload/ReloadFlow.h"

namespace rv::reload::sign {

// Once, at the mod's start.
void Start();
// The arms' thread, after each step of the hands. `wave`: RackLights::Wave. Bit i of the answer: hand i is to feel a short tick now (`tick`).
unsigned AfterStep(const hands::Input& in, const hands::Output& out, float wave);
// The arms' thread, as view::AfterSolve: this frame's answer, and which bones are the weapons'.
void AfterSolve(const vrik::Solution& s, int leftWeapon, int rightWeapon);
// A sign may be drawn soon: the scene's depth is looked for.
bool Wants();
// One finished eye image at Present: the left eye's, then the right's. After what is around the pilot (comfort/AnchorsLive.h): it is nearer.
void DrawEye(const view::EyeShot& e);

}  // namespace rv::reload::sign
