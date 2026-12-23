// The VR UI's converter (ui/UiConvert.h, docs/VR-UI.md 3).
#include "ui/UiConvert.h"

#include <windows.h>
#include <d3dcompiler.h>

#include <climits>

namespace rv::ui {
namespace {

using Microsoft::WRL::ComPtr;

// The shader's constants, as its cbuffer lays them out.
struct Constants {
    float tap[2];
    float transmittance;
    float part;
    Rect region, messages, hints;
    float mark[3];
    float aspect;
    float soft;
};
static_assert(sizeof(Rect) == 16 && sizeof(Constants) == 21 * 4);

// The filter and the colour maths: UiMath.h ToLayer, per pixel. Four bilinear taps a quarter of an output pixel
// from its middle average the 2x2 block of source pixels it covers at the usual ~1.8x reduction (premultiplied, so
// the average is right at edges). Then: coverage from the alpha (transmittance: 1 - a); the light decoded from
// display code; the alpha fitted so the linear-light blend is exact over black and white scenes. The render
// target is the swapchain's (_SRGB: the hardware encodes, the runtime decodes). An image drawn at its own size takes the
// texels as they are. Last, the part's share of the pixel: ReticleSplit.h HeadShare (the layers' linear premultiplied texels
// times w and 1 - w).
constexpr char kShader[] = R"(
Texture2D<float4> ui : register(t0);
SamplerState linearClamp : register(s0);
cbuffer C : register(b0) {
    float2 tap; float transmittance; float part;  // part: 0 all, 1 the head's, 2 the panel's
    float4 region; float4 messages; float4 hints;  // left, top, right, bottom
    float3 mark; float aspect;                    // the reticle under lock: u, v, radius
    float soft;
};
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
V VS(uint id : SV_VertexID) {
    V o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.uv = uv;
    o.pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
float3 Lin(float3 c) {
    float3 lo = c / 12.92;
    float3 hi = pow(max((c + 0.055) / 1.055, 0.0), 2.4);
    return float3(c.r <= 0.04045 ? lo.r : hi.r, c.g <= 0.04045 ? lo.g : hi.g, c.b <= 0.04045 ? lo.b : hi.b);
}
float Ramp(float inside) { return saturate(inside / (2.0 * soft) + 0.5); }
float Inside(float4 r, float2 p) {
    float2 a = min(p - r.xy, r.zw - p);
    return min(a.x * aspect, a.y);
}
float Share(float2 p) {
    if (part < 0.5) return 1.0;
    float w = Ramp(Inside(region, p)) * (1.0 - Ramp(Inside(messages, p))) * (1.0 - Ramp(Inside(hints, p)));
    if (mark.z > 0.0) w = max(w, Ramp(mark.z - length((p - mark.xy) * float2(aspect, 1.0))));
    return part < 1.5 ? w : 1.0 - w;
}
float4 PS(V i) : SV_Target {
    float share = Share(i.uv);
    if (share <= 0.0) return float4(0, 0, 0, 0);
    float2 d = tap;
    float4 t = 0.25 * (ui.Sample(linearClamp, i.uv + float2(-d.x, -d.y)) + ui.Sample(linearClamp, i.uv + float2(d.x, -d.y)) +
                       ui.Sample(linearClamp, i.uv + float2(-d.x, d.y)) + ui.Sample(linearClamp, i.uv + float2(d.x, d.y)));
    float cov = saturate(transmittance > 0.5 ? 1.0 - t.a : t.a);
    if (cov <= 0.5 / 255.0) return float4(0, 0, 0, 0);
    float3 u = saturate(t.rgb);
    float3 l = Lin(u);
    float3 k = Lin(min(u + (1.0 - cov), 1.0)) - l;
    return share * float4(l, saturate(1.0 - (k.r + k.g + k.b) / 3.0));
}
)";

}  // namespace

bool Converter::Init(ID3D12Device* device, DXGI_FORMAT rtvFormat, int slots) {
    if (pso_ && device_.Get() == device && format_ == rtvFormat && slots_ >= slots) return true;
    if (device_.Get() != device) Reset();
    device_ = device;
    HMODULE compiler = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto compile = compiler ? reinterpret_cast<pD3DCompile>(GetProcAddress(compiler, "D3DCompile")) : nullptr;
    if (!compile) return error_ = "Windows' d3dcompiler_47.dll not found", false;
    ComPtr<ID3DBlob> vs, ps, errors;
    HRESULT hr = compile(kShader, sizeof(kShader) - 1, "UiConvert", nullptr, nullptr, "VS", "vs_5_0", 0, 0, &vs, &errors);
    if (SUCCEEDED(hr)) {
        hr = compile(kShader, sizeof(kShader) - 1, "UiConvert", nullptr, nullptr, "PS", "ps_5_0", 0, 0, &ps, &errors);
    }
    if (FAILED(hr)) return error_ = "the shader did not compile", false;
    if (!root_) {
        D3D12_DESCRIPTOR_RANGE range{};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range.NumDescriptors = 1;
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[0].DescriptorTable.NumDescriptorRanges = 1;
        params[0].DescriptorTable.pDescriptorRanges = &range;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[1].Constants.Num32BitValues = sizeof(Constants) / 4;
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_STATIC_SAMPLER_DESC sampler{};
        sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.MaxLOD = D3D12_FLOAT32_MAX;
        sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC rd{};
        rd.NumParameters = 2;
        rd.pParameters = params;
        rd.NumStaticSamplers = 1;
        rd.pStaticSamplers = &sampler;
        ComPtr<ID3DBlob> blob;
        if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) ||
            FAILED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root_)))) {
            return error_ = "the root signature failed", false;
        }
    }
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = root_.Get();
    pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;  // no blending: replaced
    pd.SampleMask = UINT_MAX;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = rtvFormat;
    pd.SampleDesc.Count = 1;
    pso_.Reset();
    if (FAILED(device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso_)))) return error_ = "the pipeline failed", false;
    format_ = rtvFormat;
    if (!srvHeap_ || slots_ < slots) {
        srvHeap_.Reset();
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        hd.NumDescriptors = static_cast<UINT>(slots > 0 ? slots : 1);
        hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if (FAILED(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&srvHeap_)))) return error_ = "the SRV heap failed", false;
        srvInc_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        slots_ = static_cast<int>(hd.NumDescriptors);
    }
    error_ = "";
    return true;
}

void Converter::Record(ID3D12GraphicsCommandList* list, ID3D12Resource* source, DXGI_FORMAT sampled,
                       D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t width, uint32_t height, AlphaMode alpha, int slot,
                       Part part, const Mask& mask, const PxRect* only) {
    if (!pso_ || !list || !source || !width || !height || slot < 0 || slot >= slots_) return;
    D3D12_CPU_DESCRIPTOR_HANDLE srv = srvHeap_->GetCPUDescriptorHandleForHeapStart();
    srv.ptr += static_cast<SIZE_T>(slot) * srvInc_;
    D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = sampled;
    sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sd.Texture2D.MipLevels = 1;
    device_->CreateShaderResourceView(source, &sd, srv);
    D3D12_GPU_DESCRIPTOR_HANDLE srvGpu = srvHeap_->GetGPUDescriptorHandleForHeapStart();
    srvGpu.ptr += static_cast<UINT64>(slot) * srvInc_;
    list->SetPipelineState(pso_.Get());
    list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    const D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f};
    D3D12_RECT sc{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    if (only) sc = {only->x, only->y, only->x + only->w, only->y + only->h};
    list->RSSetViewports(1, &vp);
    list->RSSetScissorRects(1, &sc);
    list->SetGraphicsRootSignature(root_.Get());
    ID3D12DescriptorHeap* heaps[] = {srvHeap_.Get()};
    list->SetDescriptorHeaps(1, heaps);
    list->SetGraphicsRootDescriptorTable(0, srvGpu);
    const D3D12_RESOURCE_DESC from = source->GetDesc();
    const bool same = from.Width == width && from.Height == height;
    Constants c{};
    c.tap[0] = same ? 0.0f : 0.25f / static_cast<float>(width);
    c.tap[1] = same ? 0.0f : 0.25f / static_cast<float>(height);
    c.transmittance = alpha == AlphaMode::Transmittance ? 1.0f : 0.0f;
    c.part = static_cast<float>(part);
    c.region = mask.region;
    c.messages = mask.messages;
    c.hints = mask.hints;
    c.mark[0] = mask.u, c.mark[1] = mask.v, c.mark[2] = mask.radius;
    c.aspect = mask.aspect;
    c.soft = mask.soft;
    list->SetGraphicsRoot32BitConstants(1, sizeof(c) / 4, &c, 0);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->DrawInstanced(3, 1, 0, 0);
}

void Converter::Reset() {
    pso_.Reset();
    root_.Reset();
    srvHeap_.Reset();
    device_.Reset();
    format_ = DXGI_FORMAT_UNKNOWN;
    slots_ = 0;
}

}  // namespace rv::ui
