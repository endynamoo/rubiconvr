#pragma once

// Each eye's image upscaled on its way to the headset (DESIGN.md 5d; docs/UPSCALE.md "In the stereo path"),
// behind rubiconvr_upscale.txt next to the game (no file, or `off`: nothing changes, the images are copied as
// before). Called by xr/XrStereo.cpp, on the XR thread and its DIRECT queue (high priority), where the pair
// used to be copied into the swapchains:
// - Plan: which part of each eye's image is kept (its own view plus a margin; StereoUpscaleMath.h PlanEye)
//   and the size it is drawn at (the headset's pixels per degree there); the swapchains take that size;
// - Prepare: what that needs (the intermediate textures, the pipelines; for `fsr` the two FidelityFX
//   contexts, for `dlss` the two features), made only when a size or format changes (waiting for the XR queue first);
// - Record: per eye, into the XR queue's list, with GPU timestamps around each eye:
//     `spatial`: EASU from the game's image into an intermediate, RCAS into the swapchain image (or EASU
//     straight in with sharpness 0);
//     `fsr`: the kept part copied out, the FidelityFX upscaler (AMD's signed DLL beside the mod, or the
//     `dll` named: swappable, never modified or compiled in) into the intermediate, then copied into the
//     swapchain image. The eye images are the game's finished frames. By themselves each dispatch is a fresh
//     history (reset), zero vectors, no jitter: FSR's single-frame path. With `temporal on` each eye's own depth,
//     vectors, jitter and last image go in as well (EyeTemporal.h, docs/EYE-TEMPORAL.md);
//     `dlss`: the same way with NVIDIA's DLSS (docs/DLSS.md; only with the DLSS add-on beside the mod and on an NVIDIA RTX card),
//     then RCAS. It draws only pairs with a history; any other is `spatial`'s.
//   With `edges smaa` each eye's edges are smoothed first (EdgesPass.h), by `spatial` and by single-frame `fsr`: never for an image that
//   goes in with its history.
//   A pair goes one way for both eyes; which one, and why, is in the log ("upscaling: ... draws"), which the launcher reads.
// - Once a second: the sizes, the mode and the GPU time per eye in the log ("upscale: per second").
// Never lowers or caps the headset's frame rate; no dynamic resolution.

#include <d3d12.h>

#include <cstdint>
#include <string>

#include "nstereo/EyeCut.h"
#include "upscale/StereoUpscaleMath.h"
#include "xr/EyeSource.h"

namespace rv::upscale::eyes {

// The mod's thread, at start (before the XR thread): reads rubiconvr_upscale.txt (logged). With the file
// there: compiles the spatial shaders, and with `fsr` loads the FidelityFX API DLL from beside the mod
// (slow: the signature check; chosen later, it is loaded on a thread of its own). Without the file: off for the whole session (the file is read again live only
// when it was there at start).
void Configure(const std::wstring& exeDir);

// The XR thread: the session's device, its queue and that queue's fence (and last signalled value).
void Begin(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Fence* fence, uint64_t* fenceValue);
void End();

// Each headset frame: re-reads the file when it changed (looked at once a second); the per-second line.
void Poll();
// Upscaling is asked for and can run (shaders compiled, the session's objects made).
bool On();

// Both eyes' plans for this pair (one output size for both). `headset[e]`: the eye's own view this frame;
// eyeW x eyeH: the per-eye size. False: show the images as they are (copied).
bool Plan(const stereo::EyeImage pair[2], const stereo::Fov headset[2], uint32_t eyeW, uint32_t eyeH,
          EyePlan out[2]);
// Any thread: both eyes' pictures are black, and stay so, past this many radians to either side of straight ahead (`narrow`, comfort/VignetteLive.h):
// from the next pair on they are neither upscaled nor sent there. 0: there is no such place. A change makes the swapchains anew.
void SetSideLimit(float radians);
// After the swapchains are made at the plans' size in `chainFormat`: everything Record needs. False (logged
// once per cause): copy this pair instead.
bool Prepare(const EyePlan plans[2], int64_t imageFormat, int64_t chainFormat);
// After Prepare: AMD's file is being loaded, or FSR's contexts or DLSS's features for these plans are being made, each on a thread of its own;
// `spatial` draws meanwhile.
bool Settling();
// The runtime refused swapchains at the plans' size: off (the images as they are) until the file changes.
void SwapchainRefused(uint32_t w, uint32_t h);
// Records both eyes into `list` (the XR queue's, slot `listIndex` of its ring), from the pair's images (in
// COMMON) into the acquired swapchain images `target` (in RENDER_TARGET, left so).
void Record(ID3D12GraphicsCommandList* list, int listIndex, const stereo::EyeImage pair[2], const EyePlan plans[2],
            ID3D12Resource* const target[2]);
// The XR thread, for each new pair: the parts of the two images that went to the headset (nullptr: the whole images), and
// what any thread may ask (nstereo/EyeCut.h: the rest is not drawn). False: whole images, or nothing for `maxAgeMs`.
void NoteKept(const EyePlan* plans);
bool Kept(uint64_t maxAgeMs, nstereo::KeptPart out[2]);
// The list of slot `listIndex` is done on the GPU (its fence passed): its timestamps are read.
void ListDone(int listIndex);

inline constexpr int kListSlots = 3;  // XrStereo's ring of lists

}  // namespace rv::upscale::eyes
