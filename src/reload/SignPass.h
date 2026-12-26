#pragma once
// The signs at the guns, drawn into a finished eye image (docs/RELOAD.md "The sign at the gun"): the Direct3D 12 side, built like
// sparks/SparkPass.h and drawn at the same moment. It knows nothing of the game: SignLive.cpp says what, where and into which image.
//
// Make and Release run on our own slow thread, the rest at Present, never at once (SignLive.cpp's lock, which Present only tries). Draw records
// one short list and never waits: with no free slot nothing is drawn. reload_sign_selftest.
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>

#include "reload/MagMotion.h"
#include "reload/SignFlow.h"
#include "reload/SignPlace.h"

namespace rv::reload::sign {

// One sign, the same for both eyes.
struct Sign {
    Where where;
    Shown shown;
    float wave = 0;
    bool left = false;    // the left gun's: its barrel points to the right
    bool number = true;   // `count`
};

struct EyePicture {
    ID3D12Resource* image = nullptr;  // the finished picture, in the PRESENT state; left in it
    Eye eye;
    DepthLens lens;
    // The scene's depth and the state its depth plane is in (left in it). Null: drawn over everything.
    ID3D12Resource* depth = nullptr;
    uint32_t depthState = 0;
    float bright = 1;
    bool timed = false;
};

inline constexpr float kHidden = 0.22f;  // how solid a sign stays behind the AC's own arm or a wall: one can tell that there is one

// Whether anything of it can be seen: else there is nothing to draw, and nothing is.
inline bool Visible(const Sign& s) { return s.where.ok && s.shown.solid > 0.004f && s.shown.now != Picture::None; }

class SignPass {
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
    // One eye, up to kMostSigns of them. True also when none can be seen: then nothing is touched.
    bool Draw(ID3D12CommandQueue* queue, const EyePicture& to, const Sign* signs, int count);
    // The GPU's time for the timed draws, evened out, milliseconds an eye (0: none yet).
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

    bool made_ = false, linear_ = false;
    DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN, view_ = DXGI_FORMAT_UNKNOWN;
    uint32_t width_ = 0, height_ = 0;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> pso_;
    ComPtr<ID3D12Resource> upload_, readback_;
    ComPtr<ID3D12DescriptorHeap> rtvs_, srvs_;
    ComPtr<ID3D12QueryHeap> times_;
    ComPtr<ID3D12Fence> fence_;
    uint8_t* mapped_ = nullptr;
    const uint8_t* readMapped_ = nullptr;
    UINT rtvStep_ = 0, srvStep_ = 0;
    Slot slots_[kSlots];
    uint64_t lastValue_ = 0, frequency_ = 0;
    double gpuMs_ = 0;
    const char* why_ = "";
};

}  // namespace rv::reload::sign
