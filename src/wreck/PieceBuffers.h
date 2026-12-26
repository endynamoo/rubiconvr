#pragma once

// Vertices and indices of ours in the card's own memory (docs/WRECK.md "Drawn in pieces"): put there through a copy queue of our own, so the
// game's queue does nothing for it. One thread of ours at a time; it waits, some milliseconds at most.

#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <cstddef>
#include <cstdint>

#include "wreck/MeshCopy.h"

namespace rv::wreck {

class PieceBuffers {
public:
    // A buffer with these bytes, there when it returns. nullptr: `why` (a literal) says what was in the way.
    Microsoft::WRL::ComPtr<ID3D12Resource> Make(ID3D12Device* device, const uint8_t* data, size_t bytes, SubmitFn submit, SignalFn signal, const char** why);

private:
    template <class T>
    using ComPtr = Microsoft::WRL::ComPtr<T>;
    bool Open(ID3D12Device* device);

    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<ID3D12CommandAllocator> allocator_;
    ComPtr<ID3D12GraphicsCommandList> list_;
    ComPtr<ID3D12Fence> fence_;
    uint64_t value_ = 0;
    bool stuck_ = false;  // a copy did not come back: nothing more is made
};

// A plain buffer. nullptr: refused.
Microsoft::WRL::ComPtr<ID3D12Resource> MakeBuffer(ID3D12Device* device, D3D12_HEAP_TYPE type, uint64_t bytes);

}  // namespace rv::wreck
