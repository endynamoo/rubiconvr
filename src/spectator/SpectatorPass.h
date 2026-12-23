#pragma once

// The spectator view's Direct3D 12 side (docs/VR-UI.md 8). It knows nothing of the game or the headset: Spectator.cpp says when and what.
//
// Everything runs on ONE queue, the game's present queue, in the order it is recorded: the pictures and the display's images are copied into
// textures of our own (two places each for the eye's, the menus' and the display's; SpectatorMath.h TwoPlaces), then one triangle draws the window's picture. The images the
// headset gets are only ever read by others or copied from by us, and the window's picture is drawn when all of that is done.
//
// Make, MakeHud and Release run on our own slow thread, Take and Draw at Present, never at once (Spectator.cpp's lock, which Present only
// tries). Nothing at Present waits, makes anything or writes to the log: with no free list it is left out. spectator_pass_selftest.

#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>

#include "spectator/SpectatorMath.h"
#include "upscale/EdgesPass.h"

namespace rv::spectator {

enum class In : int { Picture = 0, Hud = 1 };

struct Shot {
    ID3D12Resource* window = nullptr;  // the picture that will be presented, in PRESENT; left in it
    const Scene* scene = nullptr;
    int picture = -1;                  // which place holds the base's image, 0 to kPictures - 1
    int hud = -1;                      // ... and the display's
    bool edges = false;                // smooth the picture's edges first
    int takeInto = -1;                 // before anything is drawn: the window's picture into this place
};

class Pass {
public:
    static constexpr int kSlots = 16;     // up to three lists a Present, some five Presents on their way
    static constexpr int kPictures = 4;   // two for the eye's, two for the menus'

    static bool Compile();  // once a process; a failure is said in the log

    // For a window's picture of this format and size, and marks in these colours. Slow; nothing of the old may be in use (WaitIdle).
    bool Make(ID3D12Device* device, ID3D12CommandQueue* queue, DXGI_FORMAT format, uint32_t w, uint32_t h, const uint32_t colour[2]);
    // For the display's image as the game has it.
    bool MakeHud(DXGI_FORMAT format, uint32_t w, uint32_t h);
    void Release();
    bool Made() const { return made_; }
    bool Fits(ID3D12CommandQueue* queue, DXGI_FORMAT format, uint32_t w, uint32_t h, const uint32_t colour[2]) const {
        return made_ && queue == queue_.Get() && format == format_ && w == w_ && h == h_ &&
               (!colour || (colour[0] == colour_[0] && colour[1] == colour_[1]));  // nullptr: whatever they are
    }
    bool FitsHud(DXGI_FORMAT format, uint32_t w, uint32_t h) const { return hud_[0] && format == hudFormat_ && w == hudW_ && h == hudH_; }
    bool Lost() const { return fence_ && fence_->GetCompletedValue() == UINT64_MAX; }
    bool WaitIdle(unsigned ms) const;
    // The images hold linear light (half floats).
    bool Linear() const { return format_ == DXGI_FORMAT_R16G16B16A16_FLOAT; }
    bool SmoothsEdges() const { return edgesMade_; }

    // `from` (in `state`, left in it) into a place.
    bool Take(In what, int place, ID3D12Resource* from, D3D12_RESOURCE_STATES state);
    bool Draw(const Shot& shot);

    // The GPU's time, evened out, milliseconds: a picture taken, a display's image taken, the drawing. Reads what has come back.
    struct Times {
        double picture = 0, hud = 0, draw = 0;
    };
    Times GpuMs();
    const char* Why() const { return why_; }  // why the last one did nothing (a literal)

private:
    template <class T>
    using ComPtr = Microsoft::WRL::ComPtr<T>;
    struct Slot {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        uint64_t value = 0;  // the fence's when it is done; 0: never used
        int timed = -1;      // whose time its stamps are; -1: read already
    };

    bool MakeAll(ID3D12Device* device, const char** what);
    int Open();  // a free slot, its list begun; -1: none
    bool Finish(int slot, int kind);
    void RecordDraw(int slot, const Shot& shot);

    bool made_ = false, edgesMade_ = false, atlasThere_ = false;
    DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN, hudFormat_ = DXGI_FORMAT_UNKNOWN;
    uint32_t w_ = 0, h_ = 0, hudW_ = 0, hudH_ = 0, colour_[2] = {};
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> pso_;
    ComPtr<ID3D12DescriptorHeap> rtvs_, srvs_;
    ComPtr<ID3D12Resource> picture_[kPictures], hud_[2], atlas_, atlasUp_, numbers_, readback_;
    ComPtr<ID3D12QueryHeap> stamps_;
    ComPtr<ID3D12Fence> fence_;
    upscale::EdgesPass edges_;
    uint8_t* mapped_ = nullptr;
    const uint64_t* stampsBack_ = nullptr;
    UINT rtvStep_ = 0, srvStep_ = 0;
    Slot slots_[kSlots];
    uint64_t lastValue_ = 0, frequency_ = 0;
    double ms_[3] = {};
    const char* why_ = "";
};

}  // namespace rv::spectator
