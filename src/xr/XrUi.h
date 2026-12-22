#pragma once

// The VR UI's headset side (docs/VR-UI.md 3): the game's UI, split off the eye images by ui/UiSplit.h, on ONE flat
// quad layer above the eyes (or above M1's screen): sized from the headset (ui/UiMath.h SizeHud: 60 deg wide, its
// corners within 35 deg, 1.4 m away, its image at the eyes' own pixel density), placed by a FloatingPanel with
// the lazy follow (xr/PanelFollow.h), premultiplied alpha (XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT).
// Each new UI image is drawn into the layer's swapchain by one full-screen triangle that filters it down to the
// swapchain's size and turns the game's display-coded, transmittance-alpha texels into linear premultiplied ones
// (UiMath.h ToLayer).
//
// Only with `on` in rubiconvr_vr_ui.txt. Without it (or with `watch`) Frame returns nullptr and nothing is made.

#include <openxr/openxr.h>

#include <cstdint>
#include <vector>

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
};

// After the session is made (the XR thread). The split then runs while Frame says so, each headset frame.
void Begin(const SessionInfo& info);
// Each headset frame, after xrBeginFrame: draws a new UI image if there is one and returns the quad layer to
// submit above the others (nullptr: none this frame). `view`, `eyeW`, `tanL`, `tanR`: the headset's view and the
// left eye's recommended width and tangents (0 until located). `split`: whether the UI should come off the game's
// image now. M1 passes true (the test: the screen without its HUD, the HUD on its quad); with native stereo, true
// only while the eyes show the game (play), so menus and the garage stay whole on the theater screen.
const XrCompositionLayerBaseHeader* Frame(const XrFrameState& frame, const screen::HalfView& view, uint32_t eyeW,
                                          float tanL, float tanR, bool split);
// Before the session goes: the split stops, the XR queue is waited for, the swapchain destroyed.
void End();
// The player recentred: the HUD goes in front again at once.
void Recentred();

}  // namespace rv::xrui
