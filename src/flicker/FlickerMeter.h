#pragma once

// The flicker meter (docs/FLICKER-METER.md): every new pair of eye images is looked at as it goes to the headset, in
// both eyes and at the headset's full rate, and rubiconvr.log says once a second ("flicker:") how many flickered,
// where, in which eye, and what the mod knows about those frames.
//
// Behind rubiconvr_flicker.txt next to the game's exe (FlickerMath.h ParseConfig: `on`, `snap [n]`, `list`, `level`,
// `tiles`), read live; without it a thread looks for the file twice a second and nothing else happens. What to look
// for is in FlickerMath.h (pure), the GPU's part in FlickerGpu.h, what the rest of the mod notes about each frame in
// FrameNotes.h.
//
// Who does what: the XR thread adds a few small draws to the end of its own list for a new pair. The meter's own
// low-priority thread makes the GPU objects, reads the results, judges, logs and saves pictures. The XR thread and the
// game's threads never wait for it: when it is late a pair is not measured, and the log says how many.

#include <d3d12.h>

#include <cstdint>
#include <string>

#include "flicker/FlickerGpu.h"

namespace rv::flicker::meter {

// At start: from now on the file is looked for (`exeDir` ends in a backslash).
void Configure(const std::wstring& exeDir);

// A session's start and end, on the XR thread. The fence is the one signalled after each of the XR side's lists.
void Begin(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Fence* fence);
void End();

// On the XR thread: whether Record has anything to do (it measures, or has something to give back).
bool Busy();
// A new pair, on the XR thread, at the end of the list that puts it into the swapchains (the `li`th; its last run is
// done on the GPU). `info`: gameFrame, headFrame and the views; the rest is filled in here. Then Queued, after that
// list's fence was signalled (whatever Record did, and `ok` false when the list was not submitted).
void Record(ID3D12GraphicsCommandList* list, int li, const EyeSource src[2], PairInfo info);
void Queued(uint64_t fenceValue, bool ok);

}  // namespace rv::flicker::meter
