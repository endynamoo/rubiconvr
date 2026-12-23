#pragma once
// Manual reloads, the picture's live part (docs/RELOAD.md "The magazine and its well"): where each arm weapon's magazine
// well is, for the hands, and the magazine in both eyes: in the hand, on the well's line, falling out, let go.
//   rubiconvr_reload.txt   next to the game's exe, its lines that start with `mesh` or `well` (reload/WellMath.h has the
//                          words), read again every 250 ms; without the file nothing here runs
//
// Which way a value goes:
//   the arms' thread  (body/Vrik.cpp)      WellOf and OnEvent from the hands, then AfterSolve: the frame's body is kept
//   the Present thread (render/NsReplay.cpp)  DrawEye, once for each finished eye image, with the body of the game frame
//                                          that image was drawn from. It never waits: what is not ready is not drawn
//   our own slow thread                    the file, the shaders and buffers, the look at the weapons' bones, the log
// Nothing of the game's is written; its weapons' bones are read once, only with `well bones` or `well bone`.
#include <d3d12.h>

#include <cstdint>

#include "body/VrikSolution.h"
#include "reload/Reload.h"
#include "reload/ReloadTypes.h"
#include "xr/AerTag.h"

namespace rv::reload::view {

// Once, at the mod's start. `ammo`: the game side's, for the magazine's shape (null: a plain box until an event says more).
void Start(bool (*ammo)(Arm arm, Ammo* out));

// reload::PartSources::gun: the arm's weapon bone in the world, its own axes, at the same moment as WellOf's.
bool GunOf(Arm arm, const Carrier& ac, Place* out);
// reload::Parts::well and ::event, on the arms' thread (handed over by weaponammo::Start).
bool WellOf(Arm arm, const Carrier& ac, Place* out);
void OnEvent(const Flow& flow, const Ammo ammo[kArms]);
// The arms' thread, right after a frame's answer was published: that answer, and which bones are the weapons'.
void AfterSolve(const vrik::Solution& s, int leftWeapon, int rightWeapon);

// Whether anything may be drawn: the scene's depth is looked for only then.
bool Wants();

// One finished eye image at Present, in the PRESENT state and left in it. The left eye's first, then the right's.
struct EyeShot {
    ID3D12Resource* image = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    bool right = false;
    const stereo::aer::Tag* tag = nullptr;  // the image's: the left camera, its lens as drawn and its game frame
    float shift = 0;                        // metres along the camera's right axis: this eye's
    float depthA = 0, depthB = 0;           // the game's depth as drawn: d = a + b / z; 0, 0: not known
    ID3D12Resource* depth = nullptr;        // the scene's depth, with this eye in it; null: not found
    uint32_t depthState = 0;                // and its state now
};
void DrawEye(const EyeShot& e);

}  // namespace rv::reload::view
