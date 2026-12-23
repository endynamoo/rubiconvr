#pragma once

// The reticle's own layer (ui/ReticleSplit.h, docs/VR-UI.md 3c): a quad in the headset's VIEW space, so the headset itself keeps
// it in front of the eyes and nothing of ours can make it late. xr/XrUi.cpp draws the HUD's middle part into it, in the same
// command list as the panel, and says when it shows. XR thread only.

#include <d3d12.h>
#include <openxr/openxr.h>

#include <cstdint>

#include "ui/ReticleSplit.h"
#include "xr/XrUi.h"

namespace rv::xrreticle {

void Begin(const xrui::SessionInfo& info);
// An image of `w` x `h` to draw into, in RENDER_TARGET. False: there is none (logged): the HUD stays whole on the panel. After true,
// Release must follow.
bool Acquire(uint32_t w, uint32_t h, int64_t format, D3D12_CPU_DESCRIPTOR_HANDLE* rtv);
// The draw is queued (`drawn`) or was not made. `shown`: the pixels that hold something; `at`, `distanceM`: where they stand.
void Release(bool drawn, const ui::PxRect& shown, const ui::HeadView& at, float distanceM);
// The layer with the last image drawn (nullptr: none).
const XrCompositionLayerBaseHeader* Layer();
// Before the session goes.
void End();

}  // namespace rv::xrreticle
