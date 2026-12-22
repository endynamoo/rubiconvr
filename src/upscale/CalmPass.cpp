// The calm pass's GPU side (upscale/CalmPass.h). Written new for Rubicon Eyes.
#include "upscale/CalmPass.h"

#include <windows.h>
#include <d3dcompiler.h>

#include <mutex>

#include "common/Log.h"
#include "upscale/CalmShaders.h"

namespace rv::upscale {
namespace {

std::mutex g_compileMutex;
bool g_tried = false;
ID3DBlob* g_vs = nullptr;
ID3DBlob* g_ps = nullptr;

}  // namespace

bool CalmPass::Compile() {
    std::lock_guard lock(g_compileMutex);
    if (g_tried) return g_ps != nullptr;
    g_tried = true;
    // The system's compiler only, as SpatialPass.cpp's.
    HMODULE dll = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto compile = dll ? reinterpret_cast<pD3DCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
    if (!compile) {
        Log("upscale: the calm shader was not compiled: no D3DCompile from System32's d3dcompiler_47.dll");
        return false;
    }
    auto one = [&](const char* entry, const char* target, ID3DBlob** out) {
        ID3DBlob* errors = nullptr;
        const HRESULT hr = compile(kCalmHlsl, sizeof(kCalmHlsl) - 1, "rubiconvr_calm.hlsl", nullptr, nullptr, entry, target,
                                   D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &errors);
        const bool ok = SUCCEEDED(hr) && *out;
        if (!ok)
            Log("upscale: the calm shader %s did not compile (0x%08X): %s", entry, static_cast<unsigned>(hr),
                errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no message");
        if (errors) errors->Release();
        return ok;
    };
    return one("VSMain", "vs_5_0", &g_vs) && one("CalmPS", "ps_5_0", &g_ps);
}

bool CalmPass::Compiled() {
    std::lock_guard lock(g_compileMutex);
    return g_ps != nullptr;
}

bool CalmPass::Init(ID3D12Device* device) {
    if (pso_) return true;
    Release();
    if (!device || !Compiled()) return false;
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.Num32BitValues = calm::kCalmConstantCount;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_DESCRIPTOR_RANGE range{};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = 2;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges = &range;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = 2;
    desc.pParameters = params;
    desc.NumStaticSamplers = 1;
    desc.pStaticSamplers = &sampler;
    desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS | D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS |
                 D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS;
    ID3DBlob* blob = nullptr;
    ID3DBlob* errors = nullptr;
    HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors);
    if (SUCCEEDED(hr) && blob)
        hr = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root_));
    if (blob) blob->Release();
    if (errors) errors->Release();
    if (SUCCEEDED(hr) && root_) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = root_;
        d.VS = {g_vs->GetBufferPointer(), g_vs->GetBufferSize()};
        d.PS = {g_ps->GetBufferPointer(), g_ps->GetBufferSize()};
        d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        d.SampleMask = 0xFFFFFFFFu;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        d.RasterizerState.DepthClipEnable = TRUE;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets = 1;
        d.RTVFormats[0] = kCalmFormat;
        d.SampleDesc = {1, 0};
        hr = device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso_));
    }
    if (FAILED(hr) || !pso_) {
        Log("upscale: the calm pass's root signature or pipeline was not made (0x%08X)", static_cast<unsigned>(hr));
        Release();
        return false;
    }
    return true;
}

void CalmPass::Release() {
    if (pso_) pso_->Release();
    if (root_) root_->Release();
    pso_ = nullptr;
    root_ = nullptr;
}

bool CalmPass::Draw(ID3D12GraphicsCommandList* list, D3D12_GPU_DESCRIPTOR_HANDLE srvs, D3D12_CPU_DESCRIPTOR_HANDLE rtv,
                    uint32_t w, uint32_t h, const calm::CalmConstants& constants) {
    if (!list || !pso_ || !w || !h) return false;
    list->SetGraphicsRootSignature(root_);
    list->SetPipelineState(pso_);
    list->SetGraphicsRoot32BitConstants(0, calm::kCalmConstantCount, &constants, 0);
    list->SetGraphicsRootDescriptorTable(1, srvs);
    list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    const D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f};
    const D3D12_RECT scissor{0, 0, static_cast<LONG>(w), static_cast<LONG>(h)};
    list->RSSetViewports(1, &vp);
    list->RSSetScissorRects(1, &scissor);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->DrawInstanced(3, 1, 0, 0);
    return true;
}

}  // namespace rv::upscale
