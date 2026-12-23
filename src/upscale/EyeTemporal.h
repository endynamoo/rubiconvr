#pragma once

// Each eye's temporal inputs (docs/EYE-TEMPORAL.md), on the headset's queue: from one eye's image, its depth and its two
// cameras to the EyeInputs an upscaler takes (upscale/EyeUpscaler.h; FSR and DLSS take the same). `temporal on` in
// rubiconvr_upscale.txt, with `fsr` or `dlss`; off by default. It owns, per eye, the kept part's colour and depth of two images (this
// one and the last), the vectors and the mask, and the last image's camera, so nothing of one eye reaches the other.
//
// What is handed over: colour, depth (R32_FLOAT, as the game drew it: d = a + b / z, 1 near), vectors (R16G16_FLOAT, render
// pixels of the kept part, to where the pixel was, no jitter in them) and the mask, all at the kept part's size and in
// NON_PIXEL_SHADER_RESOURCE; our jitter, as the frame's own constants show it was drawn (else none); the planes; when to
// start again.
//
// The jitter is asked for only while the inputs come: a picture that nobody puts together again would shake by half a pixel. It is
// given up, until the file changes, when the frames are not drawn with it.
//
// Threads: Compile on any thread; the rest on the XR thread, as upscale/StereoUpscale.cpp. Fill only records.

#include <d3d12.h>

#include <cstdint>

#include "upscale/EyeUpscaler.h"
#include "upscale/StereoUpscaleMath.h"
#include "xr/EyeSource.h"

namespace rv::upscale::eyetemporal {

inline constexpr int kLists = 8;  // the most command lists in flight Fill is told of

void Compile();
// The file's words; the textures go when it is turned off (at the next Prepare).
void Configure(const EyeOutSettings& settings);
bool Wanted();

// Before the pair is recorded: this pair's textures (at least `render` big) in `format`, and what the other threads are to do;
// `phases`: how many places the jitter has. False: without a history (not wanted, or it could not be set up: logged once until the
// file changes). `idle`: waits for the GPU.
bool Prepare(ID3D12Device* device, Size render, int64_t format, int32_t phases, void (*idle)());
// Something else draws now: the textures go, and nothing is wanted of the other threads.
void Rest(void (*idle)());
// Whether this pair has all it needs; both eyes or none, so one is never sharper than the other. The reasons are counted.
bool Pair(const stereo::EyeImage pair[2], const EyePlan plans[2], uint32_t outW, uint32_t outH);
const char* Missing();  // what the last pair was without, for the log ("" when it had all)
// Where this eye's kept colour goes (in NON_PIXEL_SHADER_RESOURCE, to be left so). nullptr: not on.
ID3D12Resource* Colour(int eye);
// Records the vectors, the mask and the kept depth and fills `x`. False: nothing recorded, `x` as it was. It sets a
// descriptor heap of its own.
bool Fill(ID3D12GraphicsCommandList* list, int listIndex, int eye, const stereo::EyeImage& image, EyeInputs* x);

// The per-second line ("" when there is nothing to say).
void Stats(double seconds);
void Release();  // the session ends (the GPU is idle)

}  // namespace rv::upscale::eyetemporal
