#pragma once
// The closing view drawn into a finished eye image (docs/COMFORT.md "The view"): the Direct3D 12 side, built like slash/SlashPass.h and drawn
// at the same moment. It knows nothing of the game.
//
// Make and Release run on our own slow thread, Room and Draw at Present, never at once (VignetteLive.cpp's lock, which Present only tries).
// Draw records one short list and never waits: with no free slot nothing is drawn. comfort_view_selftest.
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>

#include "comfort/VignetteShape.h"

namespace rv::comfort::view {

struct Eye {
    ID3D12Resource* image = nullptr;  // the finished picture, in the PRESENT state; left in it
    float tanH = 1, tanV = 1;         // its lens, symmetric
    bool look = false;                // take a look at its colours as well (Mean), before anything is drawn on it
};

class VignettePass {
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
    // One eye. A look that shows nothing records only the look at the colours, if asked for.
    bool Draw(ID3D12CommandQueue* queue, const Eye& to, const Look& k);
    // The mean colour of a picture looked at since the last call, display values. False: no new one.
    bool Mean(Rgb* out);
    // The GPU's time for the draws, evened out, milliseconds an eye (0: none yet).
    double GpuMs();
    // ... of a look at the colours together with its draw, the last one.
    double LookMs() const { return lookMs_; }
    // False: the GPU is still using something after `ms`.
    bool WaitIdle(unsigned ms) const;
    // Why the last Draw drew nothing (a literal).
    const char* Why() const { return why_; }

private:
    template <class T>
    using ComPtr = Microsoft::WRL::ComPtr<T>;
    struct Slot {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        uint64_t value = 0;  // the fence's when it is done; 0: never used
        bool timed = false, looked = false, withLook = false;  // withLook: its time is a look's
    };
    bool MakeAll(ID3D12Device* device, const char** what);
    int FreeSlot() const;
    void Record(Slot& s, int index, const Eye& to, const Look& k);

    bool made_ = false, linear_ = false;
    DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN, view_ = DXGI_FORMAT_UNKNOWN;
    uint32_t width_ = 0, height_ = 0;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> pipeline_;
    ComPtr<ID3D12Resource> readback_;
    ComPtr<ID3D12DescriptorHeap> rtvs_;
    ComPtr<ID3D12QueryHeap> times_;
    ComPtr<ID3D12Fence> fence_;
    const uint8_t* readMapped_ = nullptr;
    UINT rtvStep_ = 0;
    Slot slots_[kSlots];
    uint64_t lastValue_ = 0, frequency_ = 0;
    double gpuMs_ = 0, lookMs_ = 0;
    const char* why_ = "";
};

}  // namespace rv::comfort::view
