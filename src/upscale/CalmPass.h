#pragma once

// The calm pass's GPU side (docs/UPSCALE.md "The shimmer"; the shader CalmShaders.h, the maths CalmMath.h): one
// root signature (28 root constants at b0, two SRVs from t0, a linear clamping sampler) and one pipeline into half
// floats. Threads and rules as upscale/SpatialPass.h: Compile on any thread, the rest on the one that records;
// Draw only records.

#include <d3d12.h>

#include <cstdint>

#include "upscale/CalmMath.h"

namespace rv::upscale {

inline constexpr DXGI_FORMAT kCalmFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;

class CalmPass {
public:
    CalmPass() = default;
    ~CalmPass() { Release(); }
    CalmPass(const CalmPass&) = delete;
    CalmPass& operator=(const CalmPass&) = delete;

    static bool Compile();  // once; a failure is logged once
    static bool Compiled();

    // The root signature and the pipeline (Compile first). False: logged.
    bool Init(ID3D12Device* device);
    void Release();
    bool Initialised() const { return pso_ != nullptr; }

    // `srvs`: two descriptors in a row, the image and the last result (a null view without one). `rtv`: w x h, the
    // kept part's size. The caller has set the descriptor heap.
    bool Draw(ID3D12GraphicsCommandList* list, D3D12_GPU_DESCRIPTOR_HANDLE srvs, D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t w,
              uint32_t h, const calm::CalmConstants& constants);

private:
    ID3D12RootSignature* root_ = nullptr;
    ID3D12PipelineState* pso_ = nullptr;
};

}  // namespace rv::upscale
