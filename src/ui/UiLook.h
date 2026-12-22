#pragma once

// The VR UI's eyes on the back buffer (docs/VR-UI.md 2c, 4), on the present queue, never waiting:
// - Sample / TakeSample: nine small patches of the back buffer read back and hashed, for the safety net
//   (ui/SceneWatch.h: does the scene still reach the back buffer?);
// - Dump: the whole back buffer and our HUD texture, and the part of it on the head's layer, to PNG files next to the game
//   (the `dump` word), so whoever tests the HUD can see what is in it. The PNG encoder is native stereo's `snap`'s (nstereo/PngWrite.h).

#include <d3d12.h>

#include <cstdint>
#include <string>

#include "ui/ReticleSplit.h"
#include "ui/SceneWatch.h"

namespace rv::uilook {

// The Present thread, before the game's Present: `backbuffer` is in PRESENT. `with`: what goes with this image (the
// hash, `flat` and the means are filled in when it is read back). False: none taken (the last ones are still on the GPU).
bool Sample(ID3D12Resource* backbuffer, ID3D12CommandQueue* queue, const ui::Look& with);
// The oldest finished one. False: none.
bool TakeSample(ui::Look* out);

// The back buffer (in PRESENT) and `hud` (ours, in RENDER_TARGET; nullptr: none) into rubiconvr_back.png,
// rubiconvr_hud.png (its colours), rubiconvr_hud_alpha.png (its alpha as grey) and, with a `mask`, rubiconvr_hud_head.png (the
// colours on the head's layer) in `dir`, written on a thread of its own. False: not started (one is still being written, or
// a D3D12 failure: logged).
bool Dump(ID3D12Resource* backbuffer, ID3D12Resource* hud, const ui::Mask* mask, ID3D12CommandQueue* queue, const std::wstring& dir);

// ResizeBuffers: waits (at most `ms`) for our copies on the game's queue.
bool Drain(unsigned ms);

}  // namespace rv::uilook
