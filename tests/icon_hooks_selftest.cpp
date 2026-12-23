// What the list hooks tell the button icons (src/render/ListMirror.cpp SetTextureWritten, SetIconEvent), on real command lists of Windows'
// software device, recorded and never executed: each binding and draw once, in its order and with its arguments, whether the list is mirrored
// or not; every texture a list copies into; and nothing of our own lists. Run: build\bin\icon_hooks_selftest.exe
#include <windows.h>

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstdio>
#include <string>
#include <vector>

#include "render/ListMirror.h"

using Microsoft::WRL::ComPtr;
namespace lm = rv::listmirror;

namespace {
int g_failures = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

struct Heard {
    void* list;
    int kind;
    lm::IconArgs a;
    D3D12_VERTEX_BUFFER_VIEW vb;
};
std::vector<Heard> g_heard;
std::vector<void*> g_written;
void OnEvent(void* list, int kind, const lm::IconArgs& a) {
    Heard h{list, kind, a, {}};
    if (kind == lm::kIconVertexBuffers && a.c && a.b) h.vb = *reinterpret_cast<const D3D12_VERTEX_BUFFER_VIEW*>(a.c);
    g_heard.push_back(h);
}
void OnWritten(void* texture) { g_written.push_back(texture); }

struct Rig {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12DescriptorHeap> heap;
    ComPtr<ID3D12Resource> buffer, texture, other;
} r;

ComPtr<ID3D12Resource> Make(bool texture) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = texture ? D3D12_HEAP_TYPE_DEFAULT : D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = texture ? D3D12_RESOURCE_DIMENSION_TEXTURE2D : D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = texture ? 64 : 65536, d.Height = texture ? 64 : 1, d.DepthOrArraySize = d.MipLevels = 1, d.SampleDesc.Count = 1;
    d.Format = texture ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_UNKNOWN;
    d.Layout = texture ? D3D12_TEXTURE_LAYOUT_UNKNOWN : D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> out;
    r.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, texture ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&out));
    return out;
}

bool Open() {
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> warp;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))) || FAILED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&r.device)))) return false;
    const D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
    D3D12_ROOT_PARAMETER p[2]{};
    p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    p[1].DescriptorTable = {1, &range};
    const D3D12_ROOT_SIGNATURE_DESC rd{2, p, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
    ComPtr<ID3DBlob> blob, err;
    const D3D12_DESCRIPTOR_HEAP_DESC h{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 8, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    r.buffer = Make(false), r.texture = Make(true), r.other = Make(true);
    return SUCCEEDED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err)) && SUCCEEDED(r.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&r.root))) &&
           SUCCEEDED(r.device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&r.heap))) && SUCCEEDED(r.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&r.allocator))) &&
           SUCCEEDED(r.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, r.allocator.Get(), nullptr, IID_PPV_ARGS(&r.list))) && SUCCEEDED(r.list->Close()) && r.buffer && r.texture && r.other;
}

// One draw's worth of everything, and two copies into textures.
void Record() {
    g_heard.clear(), g_written.clear();
    r.allocator->Reset();
    r.list->Reset(r.allocator.Get(), nullptr);
    ID3D12GraphicsCommandList* const l = r.list.Get();
    const uint64_t va = r.buffer->GetGPUVirtualAddress();
    D3D12_TEXTURE_COPY_LOCATION to{}, from{};
    to.pResource = r.texture.Get();
    to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    from.pResource = r.buffer.Get();
    from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    from.PlacedFootprint = {0, {DXGI_FORMAT_R8G8B8A8_UNORM, 64, 64, 1, 256}};
    l->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    l->CopyResource(r.other.Get(), r.texture.Get());
    ID3D12DescriptorHeap* heaps[] = {r.heap.Get()};
    l->SetDescriptorHeaps(1, heaps);
    l->SetGraphicsRootSignature(r.root.Get());
    l->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    const D3D12_VERTEX_BUFFER_VIEW vb{va + 256, 1600, 16};
    l->IASetVertexBuffers(1, 1, &vb);
    const D3D12_INDEX_BUFFER_VIEW ib{va + 4096, 12, DXGI_FORMAT_R16_UINT};
    l->IASetIndexBuffer(&ib);
    l->SetGraphicsRootConstantBufferView(0, va + 512);
    D3D12_GPU_DESCRIPTOR_HANDLE t = r.heap->GetGPUDescriptorHandleForHeapStart();
    t.ptr += 3ull * r.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    l->SetGraphicsRootDescriptorTable(1, t);
    l->DrawIndexedInstanced(6, 2, 3, -4, 5);
    l->DrawInstanced(4, 1, 8, 9);
    l->Close();
}

bool Right() {
    const uint64_t va = r.buffer->GetGPUVirtualAddress(), table = r.heap->GetGPUDescriptorHandleForHeapStart().ptr + 3ull * r.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const int kinds[] = {lm::kIconReset, lm::kIconRootSig, lm::kIconTopology, lm::kIconVertexBuffers, lm::kIconIndexBuffer, lm::kIconCbv, lm::kIconTable, lm::kIconDrawIndexed, lm::kIconDraw};
    if (g_heard.size() != std::size(kinds)) {
        std::printf("      heard %zu\n", g_heard.size());
        return false;
    }
    bool ok = true;
    for (size_t i = 0; i < std::size(kinds); ++i) ok = ok && g_heard[i].kind == kinds[i] && g_heard[i].list == r.list.Get();
    const auto is = [&](size_t i, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e) {
        const lm::IconArgs& x = g_heard[i].a;
        return x.a == a && x.b == b && x.c == c && x.d == d && x.e == e;
    };
    return ok && is(1, reinterpret_cast<uint64_t>(r.root.Get()), 0, 0, 0, 0) && is(2, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP, 0, 0, 0, 0) && g_heard[3].a.a == 1 && g_heard[3].a.b == 1 && g_heard[3].vb.BufferLocation == va + 256 &&
           g_heard[3].vb.StrideInBytes == 16 && is(4, va + 4096, 12, DXGI_FORMAT_R16_UINT, 0, 0) && is(5, 0, va + 512, 0, 0, 0) && is(6, 1, table, 0, 0, 0) && is(7, 6, 2, 3, static_cast<uint64_t>(-4ll), 5) && is(8, 4, 1, 8, 0, 9);
}
bool Copies() { return g_written.size() == 2 && g_written[0] == r.texture.Get() && g_written[1] == r.other.Get(); }
}  // namespace

int main() {
    if (!Open()) {
        std::printf("SKIP: no software Direct3D 12 device\n");
        return 0;
    }
    if (!lm::Install(r.device.Get())) {
        std::printf("FAIL: the list hooks\n");
        return 1;
    }
    Record();
    Check(g_heard.empty() && g_written.empty(), "nobody asked: nobody told");
    lm::SetIconEvent(&OnEvent);
    lm::SetTextureWritten(&OnWritten);
    Record();
    Check(Right(), "every binding and draw, once, in order, with its arguments");
    Check(Copies(), "both textures copied into");
    lm::SetOn(true);
    Record();
    Check(lm::GetStats().recordings > 0 && Right() && Copies(), "the same of a list that is mirrored: once, not twice");
    lm::SetOn(false);
    {
        const lm::OwnLists own;
        Record();
        Check(g_heard.empty() && g_written.empty(), "a list of ours: nothing");
    }
    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    std::fflush(stdout);
    TerminateProcess(GetCurrentProcess(), g_failures ? 1 : 0);
}
