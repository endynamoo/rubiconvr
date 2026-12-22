#pragma once

// Pipelines ("shaders") the game makes while it plays, counted and timed for the "long:" lines (render/LongFrameLive.h):
// ID3D12Device's CreateGraphicsPipelineState and CreateComputePipelineState and ID3D12Device2's CreatePipelineState,
// hooked in the D3D12 runtime's own DLL, never in the game's exe. Only when `long` stands in rubiconvr_pace.txt as the
// game makes its device; without it nothing is hooked. A pipeline taken from a library (ID3D12PipelineLibrary) is not
// counted: loading it is what is quick.

struct ID3D12Device;

namespace rv::shaderwatch {

// When the game's device is there (render/NsProbe.cpp, with its own device hooks). Once.
void Install(ID3D12Device* device);

}  // namespace rv::shaderwatch
