#pragma once
// The game's pipelines, told apart (docs/SWORD-EFFECT.md): as each one is made, the few of its settings that say what it draws
// (its blending, its depth test, its targets, its input) and the shaders' own digests, which stay the same from run to run. Hooks in the
// Direct3D runtime only (render/ShaderWatch.cpp calls Made); nothing of a pipeline is kept but these numbers.

#include <d3d12.h>

#include <cstddef>
#include <cstdint>

namespace rv::effect::book {

struct Page {
    uint64_t pso = 0;
    uint64_t vs = 0, ps = 0;            // the first half of each shader's digest (compute: vs)
    uint64_t rootSig = 0;
    uint32_t vsBytes = 0, psBytes = 0;
    uint8_t blend = 0, src = 0, dst = 0, op = 0, srcA = 0, dstA = 0, mask = 0;  // the first target's
    uint8_t depth = 0, depthWrite = 0, depthFunc = 0, cull = 0, topology = 0;
    uint8_t targets = 0, elements = 0, strips = 0;
    uint8_t compute = 0, mesh = 0, geometry = 0;
    uint32_t rtv = 0, dsv = 0;          // DXGI_FORMAT
    struct Element {
        char name[16];
        uint8_t index, slot, perInstance;
        uint16_t offset;
        uint32_t format;
    } element[16];
};

// Whether the book is kept: asked once, when the game's device is made.
void SetWanted(bool on);
bool Wanted();

void Made(const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc, void* pso);
void Made(const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc, void* pso);
void Made(const D3D12_PIPELINE_STATE_STREAM_DESC* desc, void* pso);

// False: not made while the book was kept.
bool Find(uint64_t pso, Page* out);
size_t Pages();

const char* BlendText(uint8_t b);

// The stream's walk, for the self-test: false when it does not parse to its end.
bool ReadStream(const void* stream, size_t bytes, Page* out);

}  // namespace rv::effect::book
