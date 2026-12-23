#pragma once

// The VR UI's converter (docs/VR-UI.md 3): one full-screen triangle that draws a UI image (the game's UI target as
// copied by ui/UiSplit.h: display-coded, premultiplied, transmittance alpha) into a render target of another size
// (the HUD quad's swapchain image), filtered down and turned into the layer's linear premultiplied texels exactly
// as ui/UiMath.h ToLayer does (ui_convert_selftest checks the GPU's against it). D3D12 only (no OpenXR): used by
// xr/XrUi.cpp. The shader is compiled at start by Windows' own d3dcompiler_47.dll.

#include <d3d12.h>
#include <wrl/client.h>

#include "ui/ReticleSplit.h"
#include "ui/UiPass.h"

namespace rv::ui {

// The view a copied UI image is sampled through: a typeless texture through its UNORM view (the stored display
// code; the shader decodes), anything else as it is.
inline DXGI_FORMAT SampledFormat(DXGI_FORMAT stored, int64_t viewFormat) {
    if (stored == DXGI_FORMAT_R8G8B8A8_TYPELESS) return DXGI_FORMAT_R8G8B8A8_UNORM;
    if (stored == DXGI_FORMAT_B8G8R8A8_TYPELESS) return DXGI_FORMAT_B8G8R8A8_UNORM;
    (void)viewFormat;
    return stored;
}

// Which part of the UI image a draw keeps (ui/ReticleSplit.h): all of it, the head layer's share, or the panel's (the rest).
enum class Part { Whole, Head, Panel };

class Converter {
public:
    // The pipeline for render targets of `rtvFormat` (an _SRGB one: the hardware encodes the linear output), with
    // `slots` SRVs (one per command list in flight). Again with another format: the pipeline is made anew.
    bool Init(ID3D12Device* device, DXGI_FORMAT rtvFormat, int slots);
    // Records the draw: `source` must be in PIXEL_SHADER_RESOURCE, the target in RENDER_TARGET. `slot`: the SRV
    // to use (not one a list still in flight uses). `part` of `mask`; `only`: the target's pixels to draw (nullptr: all).
    void Record(ID3D12GraphicsCommandList* list, ID3D12Resource* source, DXGI_FORMAT sampled,
                D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t width, uint32_t height, AlphaMode alpha, int slot,
                Part part = Part::Whole, const Mask& mask = Mask{}, const PxRect* only = nullptr);
    void Reset();
    const char* Error() const { return error_; }

private:
    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> root_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pso_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> srvHeap_;
    DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
    UINT srvInc_ = 0;
    int slots_ = 0;
    const char* error_ = "";
};

}  // namespace rv::ui
