#pragma once

// Each eye's temporal inputs (docs/EYE-TEMPORAL.md), on the headset's queue: from one eye's image, its depth and its two
// cameras to the EyeInputs an upscaler takes (upscale/EyeUpscaler.h), in place of today's single-frame path. `temporal on` in
// rubiconvr_upscale.txt, with `fsr`; off by default. It owns, per eye, the kept part's colour and depth of two images (this
// one and the last), the vectors and the mask, and the last image's camera, so nothing of one eye reaches the other.
//
// What is handed over: colour, depth (R32_FLOAT, as the game drew it: d = a + b / z, 1 near), vectors (R16G16_FLOAT, render
// pixels of the kept part, to where the pixel was, no jitter in them) and the mask, all at the kept part's size and in
// NON_PIXEL_SHADER_RESOURCE; our jitter, when the frame's own constants show it was drawn with it (else none); the planes; when to
// start again.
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

// Before the pair is recorded: this pair's textures (at least `render` big) in `format`, and what the other threads are to do.
// False: today's path (not wanted, or it could not be set up: logged once until the file changes). `idle`: waits for the GPU.
bool Prepare(ID3D12Device* device, Size render, int64_t format, uint32_t outW, void (*idle)());
// Whether this pair has all it needs; both eyes or none, so one is never sharper than the other. The reasons are counted.
bool Pair(const stereo::EyeImage pair[2], const EyePlan plans[2], uint32_t outW, uint32_t outH);
// Where this eye's kept colour goes (in NON_PIXEL_SHADER_RESOURCE, to be left so). nullptr: not on.
ID3D12Resource* Colour(int eye);
// Records the vectors, the mask and the kept depth and fills `x`. False: nothing recorded, `x` as it was. It sets a
// descriptor heap of its own.
bool Fill(ID3D12GraphicsCommandList* list, int listIndex, int eye, const stereo::EyeImage& image, EyeInputs* x);

// The per-second line ("" when there is nothing to say).
void Stats(double seconds);
void Release();  // the session ends (the GPU is idle)

}  // namespace rv::upscale::eyetemporal
