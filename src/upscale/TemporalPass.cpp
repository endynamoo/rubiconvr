// The temporal pass's GPU side (upscale/TemporalPass.h). Written new for Rubicon Eyes.
#include "upscale/TemporalPass.h"

#include <windows.h>
#include <d3dcompiler.h>

#include <mutex>

#include "common/Log.h"
#include "upscale/TemporalShaders.h"

namespace rv::upscale {
namespace {

std::mutex g_compileMutex;
bool g_tried = false;
ID3DBlob* g_cs = nullptr;

}  // namespace

bool TemporalPass::Compile() {
    std::lock_guard lock(g_compileMutex);
    if (g_tried) return g_cs != nullptr;
    g_tried = true;
    // The system's compiler only, as SpatialPass.cpp's.
    HMODULE dll = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto compile = dll ? reinterpret_cast<pD3DCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
    if (!compile) {
        Log("upscale: the temporal shader was not compiled: no D3DCompile from System32's d3dcompiler_47.dll");
        return false;
    }
    ID3DBlob* errors = nullptr;
    const HRESULT hr = compile(kTemporalHlsl, sizeof(kTemporalHlsl) - 1, "rubiconvr_temporal.hlsl", nullptr, nullptr, "CSMain",
                               "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &g_cs, &errors);
    if (FAILED(hr) || !g_cs)
        Log("upscale: the temporal shader did not compile (0x%08X): %s", static_cast<unsigned>(hr),
            errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no message");
    if (errors) errors->Release();
    return g_cs != nullptr;
}

bool TemporalPass::Compiled() {
    std::lock_guard lock(g_compileMutex);
    return g_cs != nullptr;
}

bool TemporalPass::Init(ID3D12Device* device) {
    if (pso_) return true;
    Release();
    if (!device || !Compiled()) return false;
    D3D12_DESCRIPTOR_RANGE ranges[2]{};
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[0].NumDescriptors = kSrvs;
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    ranges[1].NumDescriptors = kUavs;
    ranges[1].OffsetInDescriptorsFromTableStart = kSrvs;
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.Num32BitValues = temporal::kConstantCount;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable.NumDescriptorRanges = 2;
    params[1].DescriptorTable.pDescriptorRanges = ranges;
    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = 2;
    desc.pParameters = params;
    ID3DBlob* blob = nullptr;
    ID3DBlob* errors = nullptr;
    HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors);
    if (SUCCEEDED(hr) && blob)
        hr = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root_));
    if (blob) blob->Release();
    if (errors) errors->Release();
    if (SUCCEEDED(hr) && root_) {
        D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
        d.pRootSignature = root_;
        d.CS = {g_cs->GetBufferPointer(), g_cs->GetBufferSize()};
        hr = device->CreateComputePipelineState(&d, IID_PPV_ARGS(&pso_));
    }
    if (FAILED(hr) || !pso_) {
        Log("upscale: the temporal pass's root signature or pipeline was not made (0x%08X)", static_cast<unsigned>(hr));
        Release();
        return false;
    }
    return true;
}

void TemporalPass::Release() {
    if (pso_) pso_->Release();
    if (root_) root_->Release();
    pso_ = nullptr;
    root_ = nullptr;
}

bool TemporalPass::Run(ID3D12GraphicsCommandList* list, D3D12_GPU_DESCRIPTOR_HANDLE table, const temporal::Constants& constants) {
    if (!list || !pso_ || constants.size[0] <= 0 || constants.size[1] <= 0) return false;
    list->SetComputeRootSignature(root_);
    list->SetPipelineState(pso_);
    list->SetComputeRoot32BitConstants(0, temporal::kConstantCount, &constants, 0);
    list->SetComputeRootDescriptorTable(1, table);
    list->Dispatch(static_cast<UINT>(constants.size[0] + 7) / 8, static_cast<UINT>(constants.size[1] + 7) / 8, 1);
    return true;
}

}  // namespace rv::upscale
