#pragma once

// `depth probe` in rubiconvr_upscale.txt: once a second, what the game did with the scene's depth target in a frame
// (nstereo/DepthTrace.h; docs/UPSCALE.md "Each eye's depth"). Read-only: it looks at the replay's own records and makes no
// Direct3D call. Off: one atomic load per call.

#include <cstddef>
#include <cstdint>
#include <vector>

#include "nstereo/ReplayPlan.h"

namespace rv::depthprobe {

void SetOn(bool on);
// A list binds a depth target of the screen's size (`handle`: its CPU descriptor) with `colours` render targets. Any
// recording thread.
void OnTargets(void* list, uint64_t handle, uint32_t colours);
// The list is recorded again: what it bound before is not its own any more.
void OnReset(void* list);
// The Present thread, with the frame's replayed lists and their transitions, in the order submitted. `leftOut`: lists of
// the frame not among them (shadow maps, `skiplists`): what they did to the depth is not seen, so it is logged.
void OnFrame(const std::vector<void*>& lists, const std::vector<nstereo::Transition>& transitions, size_t leftOut);

}  // namespace rv::depthprobe
