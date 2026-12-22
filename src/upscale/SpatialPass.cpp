// The spatial upscaler's GPU side (upscale/SpatialPass.h). Written new for Rubicon Eyes.
#include "upscale/SpatialPass.h"

#include <windows.h>
#include <d3dcompiler.h>

#include <cstring>
#include <mutex>
#include <string>

#include "common/Log.h"
#include "upscale/SpatialShaders.h"

namespace rv::upscale {
namespace {

std::mutex g_compileMutex;
bool g_compiled = false;
bool g_compileTried = false;
std::string g_compileError;
ID3DBlob* g_vs = nullptr;
ID3DBlob* g_ps[kSpatialKinds] = {};

const char* KindName(SpatialKind k) {
    switch (k) {
        case SpatialKind::Easu: return "EASU";
        case SpatialKind::Rcas: return "RCAS";
        case SpatialKind::Copy: return "COPY";
    }
    return "?";
}

const char* EntryOf(SpatialKind k) {
    switch (k) {
        case SpatialKind::Easu: return "EasuPS";
        case SpatialKind::Rcas: return "RcasPS";
        case SpatialKind::Copy: return "CopyPS";
    }
    return "";
}

}  // namespace

bool SpatialPass::Compile() {
    std::lock_guard lock(g_compileMutex);
    if (g_compiled) return true;
    if (g_compileTried) return false;  // one try: a failure is logged once
    g_compileTried = true;
    // The system's compiler only (System32), never one from the game's folder or the search path.
    HMODULE dll = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) {
        g_compileError = "d3dcompiler_47.dll is not in System32";
        Log("upscale: the spatial shaders were not compiled: d3dcompiler_47.dll did not load from System32 (error %lu)",
            GetLastError());
        return false;
    }
    const auto compile = reinterpret_cast<pD3DCompile>(GetProcAddress(dll, "D3DCompile"));
    if (!compile) {
        g_compileError = "no D3DCompile";
        Log("upscale: the spatial shaders were not compiled: d3dcompiler_47.dll has no D3DCompile");
        return false;
    }
    const ULONGLONG start = GetTickCount64();
    auto one = [&](const char* entry, const char* target, ID3DBlob** out) {
        ID3DBlob* errors = nullptr;
        const HRESULT hr = compile(kSpatialHlsl, sizeof(kSpatialHlsl) - 1, "rubiconvr_spatial.hlsl", nullptr, nullptr, entry,
                                   target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &errors);
        if (FAILED(hr) || !*out) {
            g_compileError = errors ? std::string(static_cast<const char*>(errors->GetBufferPointer()),
                                                  errors->GetBufferSize())
                                    : std::string("no message");
            Log("upscale: the spatial shader %s did not compile (0x%08X): %s", entry, static_cast<unsigned>(hr),
                g_compileError.c_str());
            if (errors) errors->Release();
            return false;
        }
        if (errors) errors->Release();
        return true;
    };
    bool ok = one("VSMain", "vs_5_0", &g_vs);
    for (int k = 0; ok && k < kSpatialKinds; ++k) ok = one(EntryOf(static_cast<SpatialKind>(k)), "ps_5_0", &g_ps[k]);
    if (!ok) return false;
    g_compiled = true;
    g_compileError.clear();
    Log("upscale: the spatial shaders (EASU, RCAS, COPY) compiled in %llu ms",
        static_cast<unsigned long long>(GetTickCount64() - start));
    return true;
}

bool SpatialPass::Compiled() {
    std::lock_guard lock(g_compileMutex);
    return g_compiled;
}

const char* SpatialPass::CompileError() {
    std::lock_guard lock(g_compileMutex);
    return g_compileError.c_str();
}

bool SpatialPass::Init(ID3D12Device* device) {
    if (root_ && device_ == device) return true;
    Release();
    if (!device || !Compiled()) return false;
    device_ = device;
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.ShaderRegister = 0;
    params[0].Constants.RegisterSpace = 0;
    params[0].Constants.Num32BitValues = kSpatialConstantCount;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_DESCRIPTOR_RANGE range{};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = 1;
    range.BaseShaderRegister = 0;
    range.RegisterSpace = 0;
    range.OffsetInDescriptorsFromTableStart = 0;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges = &range;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = 2;
    desc.pParameters = params;
    desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS | D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS |
                 D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS;
    ID3DBlob* blob = nullptr;
    ID3DBlob* errors = nullptr;
    HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors);
    if (SUCCEEDED(hr) && blob) {
        hr = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root_));
    }
    if (FAILED(hr) || !root_) {
        Log("upscale: the spatial root signature was not made (0x%08X)%s%s", static_cast<unsigned>(hr), errors ? ": " : "",
            errors ? static_cast<const char*>(errors->GetBufferPointer()) : "");
        root_ = nullptr;
        device_ = nullptr;
    }
    if (blob) blob->Release();
    if (errors) errors->Release();
    return root_ != nullptr;
}

void SpatialPass::Release() {
    for (auto& kind : pipes_) {
        for (Pipe& p : kind) {
            if (p.pso) p.pso->Release();
            p = Pipe{};
        }
    }
    if (root_) root_->Release();
    root_ = nullptr;
    device_ = nullptr;
}

SpatialPass::Pipe* SpatialPass::Find(SpatialKind kind, DXGI_FORMAT format) {
    Pipe* free = nullptr;
    for (Pipe& p : pipes_[static_cast<int>(kind)]) {
        if (p.format == format && (p.pso || p.failed)) return &p;
        if (!free && !p.pso && !p.failed) free = &p;
    }
    return free;
}

bool SpatialPass::Ready(SpatialKind kind, DXGI_FORMAT rtvFormat) {
    if (!root_ || !g_vs) return false;
    Pipe* p = Find(kind, rtvFormat);
    if (!p) return false;  // more formats than kept: never in practice (two or three a session)
    if (p->pso) return true;
    if (p->failed) return false;
    p->format = rtvFormat;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
    d.pRootSignature = root_;
    d.VS = {g_vs->GetBufferPointer(), g_vs->GetBufferSize()};
    ID3DBlob* ps = g_ps[static_cast<int>(kind)];
    d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    d.SampleMask = 0xFFFFFFFFu;
    d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    d.RasterizerState.DepthClipEnable = TRUE;
    d.DepthStencilState.DepthEnable = FALSE;
    d.DepthStencilState.StencilEnable = FALSE;
    d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    d.NumRenderTargets = 1;
    d.RTVFormats[0] = rtvFormat;
    d.SampleDesc = {1, 0};
    const HRESULT hr = device_->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&p->pso));
    if (FAILED(hr) || !p->pso) {
        p->pso = nullptr;
        p->failed = true;
        Log("upscale: the %s pipeline for format %d was not made (0x%08X)", KindName(kind), static_cast<int>(rtvFormat),
            static_cast<unsigned>(hr));
        return false;
    }
    return true;
}

bool SpatialPass::Draw(ID3D12GraphicsCommandList* list, SpatialKind kind, DXGI_FORMAT rtvFormat,
                       D3D12_GPU_DESCRIPTOR_HANDLE srv, D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t w, uint32_t h,
                       const SpatialConstants& constants) {
    if (!list || !root_ || !w || !h) return false;
    Pipe* p = Find(kind, rtvFormat);
    if (!p || !p->pso) return false;
    list->SetGraphicsRootSignature(root_);
    list->SetPipelineState(p->pso);
    list->SetGraphicsRoot32BitConstants(0, kSpatialConstantCount, &constants, 0);
    list->SetGraphicsRootDescriptorTable(1, srv);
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
