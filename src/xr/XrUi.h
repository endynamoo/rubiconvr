#pragma once

// The VR UI's headset side (docs/VR-UI.md 3): the game's UI, split off the eye images by ui/UiSplit.h, on ONE
// layer above the eyes (or above M1's screen): a cylinder round the head when the runtime offers
// XR_KHR_composition_layer_cylinder (ui/HudCurve.h SizeCylinder: a 60 deg arc at 1.4 m, tilted 8 deg down, its
// image at the eyes' own pixel density; docs/VR-UI.md 3b), else (or with `curve off`) one flat quad (ui/UiMath.h
// SizeHud: 60 deg wide, its corners within 35 deg, 1.4 m away); placed by a FloatingPanel with the lazy follow
// (xr/PanelFollow.h), premultiplied alpha (XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT). The layout words
// of rubiconvr_vr_ui.txt (`curve`, `radius`, `angle`, `scale`, `tilt`, `size`, `distance`) are re-read live.
// Each new UI image is drawn into the layer's swapchain by one full-screen triangle that filters it down to the
// swapchain's size and turns the game's display-coded, transmittance-alpha texels into linear premultiplied ones
// (UiMath.h ToLayer).
//
// In play the reticle, its arcs and the lock marks are cut out of that layer and shown on one of their own, locked to the head
// (ui/ReticleSplit.h, xr/XrReticle.h; `reticle head|panel`, docs/VR-UI.md 3c).
//
// Only with `on` in rubiconvr_vr_ui.txt. Without it (or with `watch`) Frame returns nullptr and nothing is made.

#include <openxr/openxr.h>

#include <cstdint>
#include <vector>

#include "ui/HudPlace.h"
#include "xr/ScreenMath.h"

struct ID3D12Device;
struct ID3D12CommandQueue;
struct ID3D12Fence;

namespace rv::xrui {

struct SessionInfo {
    XrSession session = XR_NULL_HANDLE;
    XrSpace local = XR_NULL_HANDLE;
    XrSpace view = XR_NULL_HANDLE;
    const std::vector<int64_t>* formats = nullptr;  // the runtime's swapchain formats
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;  // the XR queue (the session's)
    ID3D12Fence* fence = nullptr;         // the XR queue's fence, shared with XrScreen
    uint64_t* fenceValue = nullptr;       // its last signalled value (XR thread only)
    bool pinned = false;                  // rubiconvr_screen_fixed.txt: placed, never follows
    bool cylinder = false;                // XR_KHR_composition_layer_cylinder is enabled: the curved HUD can be
};

// After the session is made (the XR thread). The split then runs while Frame says so, each headset frame.
void Begin(const SessionInfo& info);
// Each headset frame, after xrBeginFrame: draws a new UI image if there is one and returns the quad layer to
// submit above the others (nullptr: none this frame). `view`, `eyeW`, `tanL`, `tanR`: the headset's view and the
// left eye's recommended width and tangents (0 until located). `split`: whether the UI should come off the game's
// image now. M1 passes true (the test: the screen without its HUD, the HUD on its quad); with native stereo, true
// only while the eyes show the game (play), so menus and the garage stay whole on the theater screen. `play`: the game is
// played, not paused: only then is the reticle on its own layer.
const XrCompositionLayerBaseHeader* Frame(const XrFrameState& frame, const screen::HalfView& view, uint32_t eyeW,
                                          float tanL, float tanR, bool split, bool play);
// After Frame: the reticle's layer, to submit under the one Frame returned (nullptr: it is on that one).
const XrCompositionLayerBaseHeader* ReticleLayer();
// Whether things are to be bent round the player (`curve on`, the default): the screen of menus and scenes goes by it too.
bool Curved();
// Before the session goes: the split stops, the XR queue is waited for, the swapchain destroyed.
void End();
// The player recentred: the HUD goes in front again at once.
void Recentred();
// Where the HUD's layer stands, as last submitted (LOCAL). Any thread, never blocks. False: the HUD is not on a layer
// of its own now, so whatever it shows is in the game's picture.
bool HudPlaceNow(ui::HudPlace* out);
// The XR thread, after Frame returned a layer: whether the reticle's part is on ReticleLayer(), and by which words.
bool ReticleCut(ui::ReticleConfig* words);

}  // namespace rv::xrui
