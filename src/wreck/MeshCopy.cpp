// An enemy's mesh out of the card's memory: see wreck/MeshCopy.h. Written for this mod. The way shaders are compiled follows
// upscale/SpatialPass.cpp.
#include "wreck/MeshCopy.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <string>

#include "common/Log.h"
#include "render/ListMirror.h"

namespace rv::wreck {
namespace {

// 4 bytes a thread, so that nothing behind the buffer's end is read.
constexpr char kHlsl[] = R"(
cbuffer C : register(b0) { uint from, to, words; }
ByteAddressBuffer src : register(t0);
RWByteAddressBuffer dst : register(u0);
[numthreads(256, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x < words) dst.Store(to + id.x * 4, src.Load(from + id.x * 4));
}
)";
constexpr UINT kThreads = 256, kMostGroups = 65535;

}  // namespace

bool MeshCopy::Make(ID3D12Device* device, const char** why) {
    if (pso_ && device_.Get() == device) return true;
    if (tried_) {
        *why = "it could not be made before";
        return false;
    }
    tried_ = true;
    HMODULE dll = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto compile = dll ? reinterpret_cast<pD3DCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
    ComPtr<ID3DBlob> code, errors;
    if (!compile || FAILED(compile(kHlsl, sizeof(kHlsl) - 1, "rubiconvr_mesh_copy.hlsl", nullptr, nullptr, "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors))) {
        *why = "its shader did not compile";
        return false;
    }
    D3D12_ROOT_PARAMETER p[3]{};
    p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    p[0].Constants = {0, 0, 3};
    p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    const D3D12_ROOT_SIGNATURE_DESC rd{3, p, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> blob;
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
    if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, errors.ReleaseAndGetAddressOf())) ||
        FAILED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(root_.ReleaseAndGetAddressOf())))) {
        *why = "no root signature";
        return false;
    }
    pd.pRootSignature = root_.Get();
    pd.CS = {code->GetBufferPointer(), code->GetBufferSize()};
    if (FAILED(device->CreateComputePipelineState(&pd, IID_PPV_ARGS(pso_.ReleaseAndGetAddressOf()))) ||
        FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(allocator_.ReleaseAndGetAddressOf()))) ||
        FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator_.Get(), pso_.Get(), IID_PPV_ARGS(list_.ReleaseAndGetAddressOf()))) ||
        FAILED(list_->Close()) || FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence_.ReleaseAndGetAddressOf())))) {
        pso_.Reset();
        *why = "Direct3D refused its pipeline or its list";
        return false;
    }
    list_->SetName(L"Rubicon Eyes: a mesh copied out");
    device_ = device;
    tried_ = false;
    return true;
}

bool MeshCopy::Prepare(ID3D12Device* device, const Want& want, const char** why) {
    if (Now() != State::Idle || !device) {
        *why = "busy";
        return false;
    }
    turn_.fetch_add(1, std::memory_order_acq_rel);  // before anything of the last one is written over
    const listmirror::OwnLists own;  // our list goes past the mirror and everybody who looks at the game's lists
    if (!Make(device, why)) return false;
    uint64_t size = 0;
    UINT words[kParts] = {};
    for (int i = 0; i < kParts; ++i) {
        at_[i] = size;
        if (!want.part[i].va || !want.part[i].bytes) continue;
        words[i] = static_cast<UINT>((static_cast<uint64_t>(want.part[i].bytes) + (want.part[i].va & 3) + 3) / 4);
        size += (static_cast<uint64_t>(words[i]) * 4 + 255) & ~255ull;
        if (words[i] > kMostGroups * kThreads) size = kMostBytes + 1;
        if (size > kMostBytes) {
            *why = "its buffers are too big";
            return false;
        }
    }
    if (!size) {
        *why = "it has no buffers";
        return false;
    }
    if (size > size_) {
        const uint64_t wanted = std::max<uint64_t>(size, 4ull << 20);
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width = wanted;
        d.Height = d.DepthOrArraySize = d.MipLevels = 1;
        d.SampleDesc.Count = 1;
        d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        mapped_ = nullptr;
        size_ = 0;
        void* at = nullptr;
        bool ok = SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(ours_.ReleaseAndGetAddressOf())));
        heap.Type = D3D12_HEAP_TYPE_READBACK;
        d.Flags = D3D12_RESOURCE_FLAG_NONE;
        ok = ok && SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(readback_.ReleaseAndGetAddressOf()))) &&
             SUCCEEDED(readback_->Map(0, nullptr, &at));
        if (!ok) {
            *why = "no memory for it";
            return false;
        }
        mapped_ = static_cast<const uint8_t*>(at);
        size_ = wanted;
    }
    if (FAILED(allocator_->Reset()) || FAILED(list_->Reset(allocator_.Get(), pso_.Get()))) {
        *why = "its list did not start";
        return false;
    }
    list_->SetComputeRootSignature(root_.Get());
    list_->SetComputeRootUnorderedAccessView(2, ours_->GetGPUVirtualAddress());
    for (int i = 0; i < kParts; ++i) {
        if (!words[i]) continue;
        const UINT c[3] = {0, static_cast<UINT>(at_[i]), words[i]};
        list_->SetComputeRoot32BitConstants(0, 3, c, 0);
        list_->SetComputeRootShaderResourceView(1, want.part[i].va & ~3ull);
        list_->Dispatch((words[i] + kThreads - 1) / kThreads, 1, 1);
    }
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {ours_.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE};
    list_->ResourceBarrier(1, &b);
    list_->CopyBufferRegion(readback_.Get(), 0, ours_.Get(), 0, size);
    b.Transition = {ours_.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON};
    list_->ResourceBarrier(1, &b);
    if (FAILED(list_->Close())) {
        *why = "its list did not close";
        return false;
    }
    want_ = want;
    state_.store(State::Ready, std::memory_order_release);
    return true;
}

bool MeshCopy::GiveUp() {
    State is = State::Ready;
    return state_.compare_exchange_strong(is, State::Idle, std::memory_order_acq_rel);
}

bool MeshCopy::Submit(ID3D12CommandQueue* queue, uint32_t turn, SubmitFn submit, SignalFn signal) {
    State is = State::Ready;
    if (!queue || !submit || !signal || !state_.compare_exchange_strong(is, State::Submitting, std::memory_order_acq_rel)) return false;
    if (Turn() != turn) {  // another mesh was prepared meanwhile: its buffers were not seen in these lists
        state_.store(State::Ready, std::memory_order_release);
        return false;
    }
    ID3D12CommandList* lists[] = {list_.Get()};
    submit(queue, 1, lists);
    const uint64_t v = value_.load(std::memory_order_relaxed) + 1;
    value_.store(v, std::memory_order_relaxed);
    // Not signalled: it stays Flying for ever, and nothing of it is used again.
    if (FAILED(signal(queue, fence_.Get(), v))) Log("wreck: the copy's signal failed: no more copies");
    state_.store(State::Flying, std::memory_order_release);
    return true;
}

int MeshCopy::Landed() const {
    if (Now() != State::Flying) return 0;
    const uint64_t done = fence_->GetCompletedValue();
    return done == ~0ull ? -1 : done >= value_.load(std::memory_order_relaxed) ? 1 : 0;
}

}  // namespace rv::wreck
