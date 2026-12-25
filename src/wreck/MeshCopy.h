#pragma once

// An enemy's mesh out of the card's memory (docs/WRECK.md). The game's draws name their buffers by address alone, and a buffer may be freed
// as soon as the game's own fence for the frame has passed. So the copy goes in FRONT of the very lists that draw the mesh, on the same queue,
// in the same submit: while the game still needs the buffers, they are there. It reads them by address too (a root view: no resource of the
// game's is touched, held or changed), with a small compute shader, into a buffer of ours, and from there into one the processor reads.
//
// Two threads: ours prepares and reads (it compiles, allocates, records); the game's submitting thread only submits the finished list and
// a signal. One copy at a time. enemy_mesh_selftest runs it on WARP.

#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>

#include "wreck/EnemyDraws.h"

namespace rv::wreck {

// The runtime's own functions, past our hooks (native stereo must not take our list for one of the frame's).
using SubmitFn = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
using SignalFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, ID3D12Fence*, UINT64);

class MeshCopy {
public:
    static constexpr int kParts = 1 + draws::kSlots;       // the index buffer, then the vertex buffers
    static constexpr uint64_t kMostBytes = 48ull << 20;

    struct Buffer {
        uint64_t va = 0;
        uint32_t bytes = 0;
        bool operator==(const Buffer& o) const { return va == o.va && bytes == o.bytes; }
    };
    struct Want {
        uint64_t key = 0;
        Buffer part[kParts];
    };
    enum class State : int { Idle, Ready, Submitting, Flying };

    // Our thread, only while Idle. False: `why` (a literal) says what is in the way.
    bool Prepare(ID3D12Device* device, const Want& want, const char** why);
    // Our thread: Ready -> Idle. False: it was submitted meanwhile.
    bool GiveUp();
    // Our thread, while Flying: 1 it is there, 0 not yet, -1 the device is lost.
    int Landed() const;
    const uint8_t* Bytes(int part) const { return mapped_ ? mapped_ + at_[part] + (want_.part[part].va & 3) : nullptr; }
    void Done() { state_.store(State::Idle, std::memory_order_release); }

    State Now() const { return state_.load(std::memory_order_acquire); }
    // What is prepared; to be asked only while Ready or Flying.
    const Want& Wanted() const { return want_; }
    // Which of all that were prepared it is: asked before Wanted by the submitting thread, given back to Submit.
    uint32_t Turn() const { return turn_.load(std::memory_order_acquire); }

    // The game's submitting thread, before the lists that draw it. False: not that one any more, or already gone.
    bool Submit(ID3D12CommandQueue* queue, uint32_t turn, SubmitFn submit, SignalFn signal);

private:
    template <class T>
    using ComPtr = Microsoft::WRL::ComPtr<T>;
    bool Make(ID3D12Device* device, const char** why);

    std::atomic<State> state_{State::Idle};
    Want want_;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> pso_;
    ComPtr<ID3D12CommandAllocator> allocator_;
    ComPtr<ID3D12GraphicsCommandList> list_;
    ComPtr<ID3D12Resource> ours_, readback_;
    ComPtr<ID3D12Fence> fence_;
    const uint8_t* mapped_ = nullptr;
    uint64_t at_[kParts] = {}, size_ = 0;
    std::atomic<uint64_t> value_{0};
    std::atomic<uint32_t> turn_{0};
    bool tried_ = false;
};

}  // namespace rv::wreck
