#pragma once

// The aim dots in the headset (aim/AimDots.h, docs/HAND-RAY.md 4): up to two small quad layers in LOCAL, one a hand,
// at the point of the world its gun points at, between the eyes' layer and the HUD's. The game's own reticle is not
// touched (the shoulder weapons keep it). Only with `on` in rubiconvr_aim_dots.txt, re-read once a second.

#include <openxr/openxr.h>

#include <cstdint>
#include <vector>

#include "aim/AimDots.h"

struct ID3D12Device;
struct ID3D12CommandQueue;
struct ID3D12Fence;

namespace rv::xraimdots {

struct SessionInfo {
    XrSession session = XR_NULL_HANDLE;
    XrSpace local = XR_NULL_HANDLE;
    const std::vector<int64_t>* formats = nullptr;  // the runtime's swapchain formats
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;  // the XR queue (the session's)
    ID3D12Fence* fence = nullptr;         // the XR queue's fence, shared with XrScreen
    uint64_t* fenceValue = nullptr;       // its last signalled value (XR thread only)
};

inline constexpr int kMostLayers = 4;  // a line and a mark for each hand

// After the session is made (the XR thread). Nothing is made before the file says `on`.
void Begin(const SessionInfo& info);
// Each headset frame, after xrstereo::Frame: the layers to submit above the eyes' (0 to kMostLayers, written to `out`).
// `show`: the eyes show the game in play (not a menu, a scene or a pause). `shownHeadFrame`: the headset frame whose
// pose the shown image was drawn with (xrstereo::ShownHeadFrame), `shownGameFrame`: the game frame it was drawn in: the
// line and the dot belong to that image's guns (aim/HandRayStore.h ViewRayFor).
int Frame(bool show, uint64_t shownHeadFrame, uint64_t shownGameFrame, const XrCompositionLayerBaseHeader* out[kMostLayers]);
// The words as they are now, and whether there are any marks with them. The XR thread (for the window's copy, spectator/Spectator.h).
bool Shows(aim::DotConfig* out);
// Before the session goes: the XR queue is waited for, the swapchain destroyed.
void End();

}  // namespace rv::xraimdots
