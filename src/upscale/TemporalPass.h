#pragma once

// The temporal pass's GPU side (docs/EYE-TEMPORAL.md; the shader TemporalShaders.h, the maths TemporalMath.h): one compute
// root signature (44 root constants at b0, a table of four SRVs from t0 and three UAVs from u0) and one pipeline.
// Threads and rules as upscale/CalmPass.h: Compile on any thread, the rest on the one that records; Run only records.

#include <d3d12.h>

#include <cstdint>

#include "upscale/TemporalMath.h"

namespace rv::upscale {

inline constexpr DXGI_FORMAT kTemporalMvFormat = DXGI_FORMAT_R16G16_FLOAT;
inline constexpr DXGI_FORMAT kTemporalMaskFormat = DXGI_FORMAT_R8_UNORM;
inline constexpr DXGI_FORMAT kTemporalDepthFormat = DXGI_FORMAT_R32_FLOAT;

class TemporalPass {
public:
    static constexpr int kSrvs = 4;  // the eye's depth (the whole image), its last kept part's depth, colour, last colour
    static constexpr int kUavs = 3;  // vectors, mask, this kept part's depth
    static constexpr int kDescriptors = kSrvs + kUavs;

    TemporalPass() = default;
    ~TemporalPass() { Release(); }
    TemporalPass(const TemporalPass&) = delete;
    TemporalPass& operator=(const TemporalPass&) = delete;

    static bool Compile();  // once; a failure is logged once
    static bool Compiled();

    // The root signature and the pipeline (Compile first). False: logged.
    bool Init(ID3D12Device* device);
    void Release();
    bool Initialised() const { return pso_ != nullptr; }

    // `table`: kDescriptors in a row, the SRVs then the UAVs (a null view where there is no last image). The textures
    // are in NON_PIXEL_SHADER_RESOURCE and UNORDERED_ACCESS; the caller has set the descriptor heap.
    bool Run(ID3D12GraphicsCommandList* list, D3D12_GPU_DESCRIPTOR_HANDLE table, const temporal::Constants& constants);

private:
    ID3D12RootSignature* root_ = nullptr;
    ID3D12PipelineState* pso_ = nullptr;
};

}  // namespace rv::upscale
