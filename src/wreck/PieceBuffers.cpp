// Vertices and indices of ours in the card's own memory: see wreck/PieceBuffers.h. Written for this mod.
#include "wreck/PieceBuffers.h"

#include <cstring>

#include "render/ListMirror.h"

namespace rv::wreck {

Microsoft::WRL::ComPtr<ID3D12Resource> MakeBuffer(ID3D12Device* device, D3D12_HEAP_TYPE type, uint64_t bytes) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = type;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = d.DepthOrArraySize = d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    Microsoft::WRL::ComPtr<ID3D12Resource> r;
    if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&r)))) return nullptr;
    return r;
}

bool PieceBuffers::Open(ID3D12Device* device) {
    if (queue_ && device_.Get() == device) return true;
    list_.Reset(), allocator_.Reset(), queue_.Reset(), fence_.Reset();
    device_ = device;
    value_ = 0;
    D3D12_COMMAND_QUEUE_DESC q{};
    q.Type = D3D12_COMMAND_LIST_TYPE_COPY;
    if (FAILED(device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue_))) || FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COPY, IID_PPV_ARGS(&allocator_))) ||
        FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COPY, allocator_.Get(), nullptr, IID_PPV_ARGS(&list_))) || FAILED(list_->Close()) ||
        FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)))) {
        queue_.Reset();
        return false;
    }
    queue_->SetName(L"Rubicon Eyes: pieces to the card");
    return true;
}

Microsoft::WRL::ComPtr<ID3D12Resource> PieceBuffers::Make(ID3D12Device* device, const uint8_t* data, size_t bytes, SubmitFn submit, SignalFn signal, const char** why) {
    const listmirror::OwnLists own;  // our list goes past the mirror and everybody who looks at the game's lists
    if (stuck_ || !device || !bytes || !submit || !signal) {
        *why = stuck_ ? "an earlier copy to the card never ended" : "nothing to copy to the card";
        return nullptr;
    }
    if (!Open(device)) {
        *why = "Direct3D refused a copy queue";
        return nullptr;
    }
    ComPtr<ID3D12Resource> card = MakeBuffer(device, D3D12_HEAP_TYPE_DEFAULT, bytes), up = MakeBuffer(device, D3D12_HEAP_TYPE_UPLOAD, bytes);
    void* at = nullptr;
    const D3D12_RANGE none{0, 0};
    if (!card || !up || FAILED(up->Map(0, &none, &at)) || !at) {
        *why = "no memory for the pieces";
        return nullptr;
    }
    std::memcpy(at, data, bytes);
    up->Unmap(0, nullptr);
    if (FAILED(allocator_->Reset()) || FAILED(list_->Reset(allocator_.Get(), nullptr))) {
        *why = "the copy's list did not start";
        return nullptr;
    }
    list_->CopyBufferRegion(card.Get(), 0, up.Get(), 0, bytes);
    HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ID3D12CommandList* lists[] = {list_.Get()};
    bool ok = done && SUCCEEDED(list_->Close());
    if (ok) {
        submit(queue_.Get(), 1, lists);
        ok = SUCCEEDED(signal(queue_.Get(), fence_.Get(), ++value_)) && SUCCEEDED(fence_->SetEventOnCompletion(value_, done)) && WaitForSingleObject(done, 2000) == WAIT_OBJECT_0 && fence_->GetCompletedValue() != ~0ull;
        if (!ok) {
            stuck_ = true;
            up.Detach(), card.Detach();  // the card may still be at it
        }
    }
    if (done) CloseHandle(done);
    if (!ok) *why = "the copy to the card did not end";
    return ok ? card : nullptr;
}

}  // namespace rv::wreck
