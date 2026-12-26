#pragma once
// Comfort, the anchors in a finished eye image (docs/COMFORT.md "What stands still with you"): the Direct3D 12 side. Built like slash/SlashPass.h, and
// drawn after it. It knows nothing of the game: AnchorsLive.cpp says what, where and into which image.
//
// Make and Release run on our own slow thread, Room, Draw and TakeLight at Present, never at once (AnchorsLive.cpp's lock, which Present only tries). Draw
// records one short list and never waits: with no free slot nothing is drawn. comfort_anchors_selftest.
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>

#include "comfort/AnchorsFlow.h"

namespace rv::comfort::anchors {

struct EyePicture {
    ID3D12Resource* image = nullptr;  // the finished picture, in the PRESENT state; left in it
    EyeIn eye;
    stereo::Pose seat, reference;     // both in LOCAL
    float turned = 0;                 // the cockpit against the seat, radians, left positive; the crosses and the horizon stay with the seat
    Levels levels;
    Daylight light;
    // The game's depth as drawn, d = a + b / z in the game's metres, the texture and the state its depth plane is in (left in it). Null: nothing hides ours.
    float depthA = 0, depthB = 0;
    ID3D12Resource* depth = nullptr;
    uint32_t depthState = 0;
    bool readLight = false;           // copy the patches out (before ours is drawn)
    bool timed = false;
};

class AnchorsPass {
public:
    static constexpr int kSlots = 8;  // two eyes, up to four frames on their way

    // The shaders, once a process. False: said in the log.
    static bool Compile();

    // For pictures of this format and size. Slow; replaces what was there (nothing of it may be in use: WaitIdle first).
    bool Make(ID3D12Device* device, DXGI_FORMAT format, uint32_t width, uint32_t height);
    void Release();
    bool Made() const { return made_; }
    bool Fits(DXGI_FORMAT format, uint32_t width, uint32_t height) const { return made_ && format == format_ && width == width_ && height == height_; }
    // The device is gone, and everything of ours with it: to be released.
    bool Lost() const { return fence_ && fence_->GetCompletedValue() == UINT64_MAX; }
    // At least `n` slots are free now: both eyes are drawn or neither.
    bool Room(int n) const;
    bool Draw(ID3D12CommandQueue* queue, const EyePicture& to);
    // The light of the newest patches the GPU has written, each once.
    bool TakeLight(Daylight* out);
    // The GPU's time for the timed draws, evened out, milliseconds an eye (0: none yet).
    double GpuMs();
    // False: the GPU is still using something after `ms`.
    bool WaitIdle(unsigned ms) const;
    // Ours is laid over in linear light, by the target's own sRGB view (else by the shader, over the display's values).
    bool Linear() const { return linear_; }
    int Faces() const { return static_cast<int>(faceCount_); }
    // Why the last Draw drew nothing (a literal).
    const char* Why() const { return why_; }

private:
    template <class T>
    using ComPtr = Microsoft::WRL::ComPtr<T>;

    struct Slot {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        uint64_t value = 0;  // the fence's when it is done; 0: never used
        bool timed = false, patches = false;
        EyeNumbers numbers;  // of the eye the patches are from: the cockpit's
    };

    bool MakeAll(ID3D12Device* device, const char** what);
    int FreeSlot() const;
    void CopyPatches(Slot& s, int index, ID3D12Resource* image);
    void Record(Slot& s, int index, const EyePicture& to);

    bool made_ = false, linear_ = false, filled_ = false;
    DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN, view_ = DXGI_FORMAT_UNKNOWN;
    uint32_t width_ = 0, height_ = 0;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> frame_, marks_, visor_, dark_;
    ComPtr<ID3D12Resource> upload_, shapes_, shapesUp_, wear_, readback_;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT wearAt_[kWearSizes] = {};
    ComPtr<ID3D12DescriptorHeap> rtvs_, srvs_;
    ComPtr<ID3D12QueryHeap> times_;
    ComPtr<ID3D12Fence> fence_;
    uint8_t* mapped_ = nullptr;
    const uint8_t* readMapped_ = nullptr;
    UINT rtvStep_ = 0, srvStep_ = 0, faceCount_ = 0, horizonCount_ = 0, crossCount_ = 0;
    UINT64 marksAt_ = 0, shapesBytes_ = 0;
    Slot slots_[kSlots];
    uint64_t lastValue_ = 0, frequency_ = 0;
    double gpuMs_ = 0;
    const char* why_ = "";
};

}  // namespace rv::comfort::anchors
