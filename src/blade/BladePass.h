#pragma once
// The energy blade drawn into a finished eye image (docs/BLADE.md "The picture"): the Direct3D 12 side. It knows nothing
// of the game: BladeDraw.cpp says what, where and into which image. Built like reload/MagDraw.h, which draws the
// magazines at the same moment, and what the two share should become one (docs/BLADE.md says what).
//
// Make and Release run on our own slow thread, Room and Draw at Present, never at once (BladeDraw.cpp's lock, which Present
// only tries). Draw records one short list and never waits: with no free slot nothing is drawn. blade_draw_selftest.
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>

#include "blade/BladeMesh.h"
#include "blade/BladeTypes.h"

namespace rv::blade {

struct EyePicture {
    ID3D12Resource* image = nullptr;  // the finished picture, in the PRESENT state; left in it
    Eye eye;
    DepthLens lens;
    // The scene's depth and the state its depth plane is in (left in it). Null: drawn over everything.
    ID3D12Resource* depth = nullptr;
    uint32_t depthState = 0;
    bool timed = false;
};

class Pass {
public:
    static constexpr int kSlots = 8;  // two eyes, up to four frames on their way

    // The shaders, once a process. False: said in the log.
    static bool Compile();

    // For pictures of this format and size. Slow; replaces what was there (nothing of it may be in use: WaitIdle first).
    bool Make(ID3D12Device* device, DXGI_FORMAT format, uint32_t width, uint32_t height);
    void Release();
    bool Made() const { return made_; }
    bool Fits(DXGI_FORMAT format, uint32_t width, uint32_t height) const {
        return made_ && format == format_ && width == width_ && height == height_;
    }
    // The device is gone, and everything of ours with it: to be released.
    bool Lost() const { return fence_ && fence_->GetCompletedValue() == UINT64_MAX; }

    // At least `n` slots are free now: both eyes are drawn or neither.
    bool Room(int n) const;
    // One eye: `shots` has kArms of them, `blocks` hide them where there is no depth.
    bool Draw(ID3D12CommandQueue* queue, const EyePicture& to, const BeamShot* shots, const Look& look, const Block* blocks, int blockCount);

    // The GPU's time for the timed draws, evened out, milliseconds an eye (0: none yet). Reads what has come back since.
    double GpuMs();
    // False: the GPU is still using something after `ms`.
    bool WaitIdle(unsigned ms) const;

    // Our light is added in linear light, by the target's own sRGB view (else by the shader, over the display's values).
    bool Linear() const { return linear_; }
    // Why the last Draw drew nothing (a literal).
    const char* Why() const { return why_; }

private:
    template <class T>
    using ComPtr = Microsoft::WRL::ComPtr<T>;

    struct Slot {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        uint64_t value = 0;  // the fence's when it is done; 0: never used
        bool timed = false;
    };

    bool MakeAll(ID3D12Device* device, const char** what);
    int FreeSlot() const;
    void Record(Slot& s, int index, const EyePicture& to, const BeamShot* shots, const Look& look, const Block* blocks, int blockCount);

    bool made_ = false, linear_ = false;
    DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN, view_ = DXGI_FORMAT_UNKNOWN;
    uint32_t width_ = 0, height_ = 0;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> beam_, trail_;
    ComPtr<ID3D12Resource> upload_, indices_, readback_;
    ComPtr<ID3D12DescriptorHeap> rtvs_, srvs_;
    ComPtr<ID3D12QueryHeap> times_;
    ComPtr<ID3D12Fence> fence_;
    uint8_t* mapped_ = nullptr;
    const uint8_t* readMapped_ = nullptr;
    D3D12_INDEX_BUFFER_VIEW ibv_{};
    UINT rtvStep_ = 0, srvStep_ = 0;
    Slot slots_[kSlots];
    uint64_t lastValue_ = 0, frequency_ = 0;
    double gpuMs_ = 0;
    const char* why_ = "";
};

}  // namespace rv::blade
