#pragma once

// `temporal probe` in rubiconvr_upscale.txt: what a frame of the game does, told in the log (nstereo/FrameStory.h;
// docs/EYE-TEMPORAL.md "The one-minute look"). Read-only: it looks at the notes the mirrors take and makes no Direct3D call
// but GetDesc on textures this very frame used. Off: one atomic load per pass.

#include <cstdint>
#include <vector>

#include "nstereo/ListNotes.h"

namespace rv::frameprobe {

void SetOn(bool on);
bool On();
// A pass's targets, on the recording thread: `targets` as OMSetRenderTargets got them (`range`: the first one's alone).
void OnTargets(nstereo::ListNotes* notes, unsigned count, const uint64_t* targets, bool range, uint64_t depth, bool ui);
// The Present thread: the frame's lists in the order submitted, those the right eye replays, and the frame's number.
void OnFrame(const std::vector<const nstereo::ListNotes*>& lists, const std::vector<const nstereo::ListNotes*>& replayed, uint32_t screenW,
             uint32_t screenH, uint64_t frame, bool uiSplit);

}  // namespace rv::frameprobe
