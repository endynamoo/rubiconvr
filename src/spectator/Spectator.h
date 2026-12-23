#pragma once

// The game's window as the pilot sees it, for recordings and streams (docs/VR-UI.md 8). The headset puts the eyes' pictures and the mod's
// layers (the display on its curve, the reticle, the guns' lines, the menus' screen) together by itself, so the window, and whatever records it,
// never had them. With `on` in rubiconvr_spectator.txt (spectator/SpectatorConfig.h) we draw one eye's view of all that into the window's picture
// at the end of each Present. Off, every call here is one load.
//
// Nothing the headset gets is touched: at Present, on the game's own queue, the eye's picture and the display's image are copied into textures
// of our own; the window is drawn after every copy for the headset was queued. Nothing waits. On any trouble the window shows the game's own
// picture, as without us, and the log says why, once.
//
// Threads: NoteHeadsetFrame on the XR thread; the rest on the Present thread, in this order in each Present.

#include <d3d12.h>

#include <cstdint>

#include "spectator/SpectatorMath.h"
#include "xr/AerTag.h"

namespace rv::spectator {

void Start();   // the loader's thread
bool Wanted();  // switched on

// What a headset frame submits (only frames that show something).
void NoteHeadsetFrame(const Layers& layers);

// After the display's split had its Present and before native stereo's second drawing: the display's image is taken.
void FrameBegins(ID3D12CommandQueue* queue);
// The window's picture is an eye's now (in PRESENT, left in it): taken when it is the eye asked for.
void TakeEye(ID3D12Resource* window, ID3D12CommandQueue* queue, const stereo::aer::Tag& tag);
// The last thing before the game's own Present. `guardFrame`: render/NsReplay.h GuardFrame (0: none).
void OnPresent(ID3D12Resource* window, ID3D12CommandQueue* queue, uint64_t guardFrame);
// ResizeBuffers: our lists that name the window's pictures are done (waits at most `ms`).
bool Drain(unsigned ms);

}  // namespace rv::spectator
