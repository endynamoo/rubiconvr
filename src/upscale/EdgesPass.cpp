// Smooth edges, the GPU side (upscale/EdgesPass.h). Written new for Rubicon Eyes around the SMAA reference (third_party/smaa, MIT).
#include "upscale/EdgesPass.h"

#include <windows.h>
#include <d3dcompiler.h>

#include <cstring>
#include <mutex>
#include <string>

#include "common/Log.h"
#include "smaa_hlsl.h"  // made by the build: third_party/smaa/SMAA.hlsl as bytes
#include "AreaTex.h"    // third_party/smaa
#include "SearchTex.h"
#include "upscale/EdgesShaders.h"

namespace rv::upscale {
namespace {

std::mutex g_compileMutex;
bool g_tried = false, g_compiled = false;
ID3DBlob* g_vs = nullptr;
ID3DBlob* g_ps[3] = {};

constexpr DXGI_FORMAT kEdgesFormat = DXGI_FORMAT_R8G8_UNORM, kWeightsFormat = DXGI_FORMAT_R8G8B8A8_UNORM;

struct Table {
    const unsigned char* bytes;
    uint32_t w, h, pitch;
    DXGI_FORMAT format;
};
constexpr Table kTables[2] = {{areaTexBytes, AREATEX_WIDTH, AREATEX_HEIGHT, AREATEX_PITCH, DXGI_FORMAT_R8G8_UNORM},
                              {searchTexBytes, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, SEARCHTEX_PITCH, DXGI_FORMAT_R8_UNORM}};
static_assert(sizeof(areaTexBytes) == AREATEX_SIZE && sizeof(searchTexBytes) == SEARCHTEX_SIZE, "SMAA's tables as they came");

template <class T>
void Drop(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

D3D12_RESOURCE_BARRIER Change(ID3D12Resource* r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    return b;
}

D3D12_RESOURCE_DESC Picture(DXGI_FORMAT format, uint32_t w, uint32_t h, D3D12_RESOURCE_FLAGS flags) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = w;
    d.Height = h;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.Format = format;
    d.SampleDesc = {1, 0};
    d.Flags = flags;
    return d;
}

// Where the two tables lie in the upload buffer; its size.
UINT64 Layout(ID3D12Device* device, D3D12_PLACED_SUBRESOURCE_FOOTPRINT at[2]) {
    constexpr UINT64 kAlign = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
    UINT64 total = 0;
    for (int i = 0; i < 2; ++i) {
        const D3D12_RESOURCE_DESC d = Picture(kTables[i].format, kTables[i].w, kTables[i].h, D3D12_RESOURCE_FLAG_NONE);
        UINT64 size = 0;
        device->GetCopyableFootprints(&d, 0, 1, total, &at[i], nullptr, nullptr, &size);
        total = (total + size + kAlign - 1) & ~(kAlign - 1);
    }
    return total;
}

HRESULT MakePipeline(ID3D12Device* device, ID3D12RootSignature* root, int pass, DXGI_FORMAT format, ID3D12PipelineState** out) {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
    d.pRootSignature = root;
    d.VS = {g_vs->GetBufferPointer(), g_vs->GetBufferSize()};
    d.PS = {g_ps[pass]->GetBufferPointer(), g_ps[pass]->GetBufferSize()};
    d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    d.SampleMask = 0xFFFFFFFFu;
    d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    d.RasterizerState.DepthClipEnable = TRUE;
    d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    d.NumRenderTargets = 1;
    d.RTVFormats[0] = format;
    d.SampleDesc = {1, 0};
    return device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(out));
}

HRESULT MakeRoot(ID3D12Device* device, ID3D12RootSignature** out) {
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.Num32BitValues = kEdgesConstantCount;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_DESCRIPTOR_RANGE range{};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = EdgesPass::kSrvs - 1;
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
    HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr);
    if (SUCCEEDED(hr) && blob) hr = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(out));
    if (blob) blob->Release();
    return hr;
}

}  // namespace

bool EdgesPass::Compile() {
    std::lock_guard lock(g_compileMutex);
    if (g_tried) return g_compiled;
    g_tried = true;
    // The system's compiler only, as SpatialPass.cpp's.
    HMODULE dll = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto compile = dll ? reinterpret_cast<pD3DCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
    if (!compile) {
        Log("upscale: edges: the shaders were not compiled: no D3DCompile from System32's d3dcompiler_47.dll");
        return false;
    }
    const ULONGLONG start = GetTickCount64();
    std::string source = kEdgesBefore;
    source.append(reinterpret_cast<const char*>(kSmaaHlsl), sizeof(kSmaaHlsl));
    source += kEdgesAfter;
    auto one = [&](const char* entry, const char* target, ID3DBlob** out) {
        ID3DBlob* errors = nullptr;
        const HRESULT hr = compile(source.data(), source.size(), "rubiconvr_edges.hlsl", nullptr, nullptr, entry, target,
                                   D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &errors);
        const bool ok = SUCCEEDED(hr) && *out;
        if (!ok)
            Log("upscale: edges: the shader %s did not compile (0x%08X): %s", entry, static_cast<unsigned>(hr),
                errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no message");
        if (errors) errors->Release();
        return ok;
    };
    g_compiled = one("EdgesVS", "vs_5_0", &g_vs) && one("FindPS", "ps_5_0", &g_ps[0]) && one("WeighPS", "ps_5_0", &g_ps[1]) &&
                 one("BlendPS", "ps_5_0", &g_ps[2]);
    if (g_compiled) Log("upscale: edges: the SMAA shaders compiled in %llu ms", static_cast<unsigned long long>(GetTickCount64() - start));
    return g_compiled;
}

bool EdgesPass::Compiled() {
    std::lock_guard lock(g_compileMutex);
    return g_compiled;
}

bool EdgesPass::Init(ID3D12Device* device) {
    if (root_ && device_ == device) return true;
    Release();
    if (!device || !Compiled()) return false;
    device_ = device;
    HRESULT hr = MakeRoot(device, &root_);
    if (SUCCEEDED(hr)) hr = MakePipeline(device, root_, 0, kEdgesFormat, &pso_[0]);
    if (SUCCEEDED(hr)) hr = MakePipeline(device, root_, 1, kWeightsFormat, &pso_[1]);
    if (SUCCEEDED(hr)) {
        D3D12_DESCRIPTOR_HEAP_DESC d{};
        d.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        d.NumDescriptors = kPasses;
        hr = device->CreateDescriptorHeap(&d, IID_PPV_ARGS(&rtvs_));
        rtvStep_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    }
    // The two tables, and one upload buffer with both: the first Record copies them in.
    for (int i = 0; i < 2 && SUCCEEDED(hr); ++i) {
        const D3D12_RESOURCE_DESC d = Picture(kTables[i].format, kTables[i].w, kTables[i].h, D3D12_RESOURCE_FLAG_NONE);
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&table_[i]));
    }
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT at[2]{};
    if (SUCCEEDED(hr)) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width = Layout(device, at);
        d.Height = 1;
        d.DepthOrArraySize = 1;
        d.MipLevels = 1;
        d.SampleDesc = {1, 0};
        d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_UPLOAD;
        hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload_));
    }
    uint8_t* to = nullptr;
    if (SUCCEEDED(hr)) hr = upload_->Map(0, nullptr, reinterpret_cast<void**>(&to));
    if (SUCCEEDED(hr) && to) {
        for (int i = 0; i < 2; ++i)
            for (size_t y = 0; y < kTables[i].h; ++y)
                std::memcpy(to + at[i].Offset + y * at[i].Footprint.RowPitch, kTables[i].bytes + y * kTables[i].pitch, kTables[i].pitch);
        upload_->Unmap(0, nullptr);
        return true;
    }
    Log("upscale: edges: the root signature, the pipelines or the tables were not made (0x%08X)", static_cast<unsigned>(hr));
    Release();
    return false;
}

bool EdgesPass::Fits(uint32_t w, uint32_t h, DXGI_FORMAT format) const {
    return tex_[2] && format_ == format && w <= w_ && h <= h_ && w_ <= w * 2 && h_ <= h * 2;
}

bool EdgesPass::Make(uint32_t w, uint32_t h, DXGI_FORMAT format) {
    if (!root_ || !w || !h) return false;
    for (ID3D12Resource*& t : tex_) Drop(t);
    w_ = h_ = 0;
    format_ = DXGI_FORMAT_UNKNOWN;
    // Rounded up, so an area that grows by a pixel does not make them again.
    w = (w + 63) & ~63u;
    h = (h + 63) & ~63u;
    HRESULT hr = S_OK;
    if (blendFormat_ != format || !pso_[2]) {
        Drop(pso_[2]);
        hr = MakePipeline(device_, root_, 2, format, &pso_[2]);
        blendFormat_ = format;
    }
    const DXGI_FORMAT formats[kPasses] = {kEdgesFormat, kWeightsFormat, format};
    for (int i = 0; i < kPasses && SUCCEEDED(hr); ++i) {
        const D3D12_RESOURCE_DESC d = Picture(formats[i], w, h, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_CLEAR_VALUE none{};
        none.Format = formats[i];
        hr = device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, i < 2 ? &none : nullptr,
                                              IID_PPV_ARGS(&tex_[i]));
        if (FAILED(hr)) break;
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvs_->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += static_cast<SIZE_T>(i) * rtvStep_;
        device_->CreateRenderTargetView(tex_[i], nullptr, rtv);
    }
    if (FAILED(hr)) {
        Log("upscale: edges: the work textures %ux%u (format %d) were not made (0x%08X)", w, h, static_cast<int>(format), static_cast<unsigned>(hr));
        for (ID3D12Resource*& t : tex_) Drop(t);
        return false;
    }
    w_ = w;
    h_ = h;
    format_ = format;
    return true;
}

void EdgesPass::Release() {
    for (ID3D12Resource*& t : tex_) Drop(t);
    for (ID3D12Resource*& t : table_) Drop(t);
    for (ID3D12PipelineState*& p : pso_) Drop(p);
    Drop(upload_);
    Drop(rtvs_);
    Drop(root_);
    device_ = nullptr;
    w_ = h_ = 0;
    format_ = blendFormat_ = DXGI_FORMAT_UNKNOWN;
    tablesThere_ = false;
}

bool EdgesPass::Record(ID3D12GraphicsCommandList* list, ID3D12Resource* image, const EyePlan& plan, float threshold, bool floatImage,
                       D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE gpu, UINT step) {
    const EdgeArea area = EdgeAreaOf(plan);
    if (!list || !image || !tex_[2] || !pso_[2] || !area.w || !area.h || area.w > w_ || area.h > h_) return false;
    constexpr D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, kWrite = D3D12_RESOURCE_STATE_RENDER_TARGET;
    if (!tablesThere_) {
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT at[2]{};
        Layout(device_, at);
        D3D12_RESOURCE_BARRIER done[2];
        for (int i = 0; i < 2; ++i) {
            D3D12_TEXTURE_COPY_LOCATION from{}, to{};
            from.pResource = upload_;
            from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            from.PlacedFootprint = at[i];
            to.pResource = table_[i];
            to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
            done[i] = Change(table_[i], D3D12_RESOURCE_STATE_COPY_DEST, kRead);
        }
        list->ResourceBarrier(2, done);
        tablesThere_ = true;
    }
    ID3D12Resource* const reads[kSrvs] = {image, tex_[0], tex_[1], table_[0], table_[1], tex_[2]};
    for (int i = 0; i < kSrvs; ++i) device_->CreateShaderResourceView(reads[i], nullptr, {cpu.ptr + static_cast<SIZE_T>(i) * step});

    const EdgesConstants constants = MakeEdges(plan, area, threshold, floatImage, w_, h_);
    const D3D12_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(area.w), static_cast<float>(area.h), 0.0f, 1.0f};
    const D3D12_RECT scissor{0, 0, static_cast<LONG>(area.w), static_cast<LONG>(area.h)};
    list->SetGraphicsRootSignature(root_);
    list->SetGraphicsRoot32BitConstants(0, kEdgesConstantCount, &constants, 0);
    list->SetGraphicsRootDescriptorTable(1, gpu);
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &scissor);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    for (int i = 0; i < kPasses; ++i) {
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvs_->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += static_cast<SIZE_T>(i) * rtvStep_;
        D3D12_RESOURCE_BARRIER b = Change(tex_[i], kRead, kWrite);
        list->ResourceBarrier(1, &b);
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        // Whole, not the area only: beyond it there must be no edge and no weight, and a whole clear is the fast one.
        const float none[4] = {};
        if (i < 2) list->ClearRenderTargetView(rtv, none, 0, nullptr);
        list->SetPipelineState(pso_[i]);
        list->DrawInstanced(3, 1, 0, 0);
        b = Change(tex_[i], kWrite, kRead);
        list->ResourceBarrier(1, &b);
    }
    return true;
}

}  // namespace rv::upscale
