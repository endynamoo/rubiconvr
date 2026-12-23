#pragma once

// Smooth edges, the GPU side (docs/UPSCALE.md "Smooth edges"; the area and the constants: EdgesMath.h): SMAA 1x, after its authors' reference
// (third_party/smaa), on one eye's image before anything else is done with it. Three full-screen passes over the work area: the edges,
// how much each pixel takes from its neighbour, the blending. It needs no other image than this one: nothing of the last frame, nothing of the
// other eye.
//
// The work textures serve both eyes, one after the other, in one list. Threads and rules as upscale/SpatialPass.h: Compile on any thread,
// the rest on the one that records; Record only records (and writes the descriptors it is given).

#include <d3d12.h>

#include <cstdint>

#include "upscale/EdgesMath.h"

namespace rv::upscale {

class EdgesPass {
public:
    static constexpr int kSrvs = 6;  // descriptors a Record needs: what the shaders read, then the result

    EdgesPass() = default;
    ~EdgesPass() { Release(); }
    EdgesPass(const EdgesPass&) = delete;
    EdgesPass& operator=(const EdgesPass&) = delete;

    static bool Compile();  // once; a failure is logged once
    static bool Compiled();

    // Everything but the work textures (Compile first). False: nothing is left behind.
    bool Init(ID3D12Device* device);
    // Work textures for areas up to w x h with a result in `format`: Fits says whether those there will do; Make makes them (the GPU must be
    // done with the old ones).
    bool Fits(uint32_t w, uint32_t h, DXGI_FORMAT format) const;
    bool Make(uint32_t w, uint32_t h, DXGI_FORMAT format);
    void Release();  // the GPU must be done with everything

    // `image` (in PIXEL_SHADER_RESOURCE) smoothed over EdgeAreaOf(plan) into Result(), which is in PIXEL_SHADER_RESOURCE before and after.
    // `cpu`, `gpu`: the first of kSrvs free descriptors `step` apart, in the heap the caller has set. False: nothing recorded.
    bool Record(ID3D12GraphicsCommandList* list, ID3D12Resource* image, const EyePlan& plan, float threshold, bool floatImage,
                D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE gpu, UINT step);
    ID3D12Resource* Result() const { return tex_[2]; }
    static D3D12_GPU_DESCRIPTOR_HANDLE ResultSrv(D3D12_GPU_DESCRIPTOR_HANDLE gpu, UINT step) {
        return {gpu.ptr + static_cast<UINT64>(kSrvs - 1) * step};
    }

private:
    static constexpr int kPasses = 3;  // edges, weights, result: each pass and the texture it writes

    ID3D12Device* device_ = nullptr;
    ID3D12RootSignature* root_ = nullptr;
    ID3D12PipelineState* pso_[kPasses] = {};
    ID3D12DescriptorHeap* rtvs_ = nullptr;
    UINT rtvStep_ = 0;
    ID3D12Resource* tex_[kPasses] = {};
    uint32_t w_ = 0, h_ = 0;
    DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT blendFormat_ = DXGI_FORMAT_UNKNOWN;  // pso_[2]'s
    ID3D12Resource* table_[2] = {};                  // SMAA's area and search tables
    ID3D12Resource* upload_ = nullptr;
    bool tablesThere_ = false;                       // copied in by the first Record
};

}  // namespace rv::upscale
