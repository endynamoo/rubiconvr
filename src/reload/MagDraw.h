#pragma once
// Manual reloads: the magazines drawn into a finished eye image (docs/RELOAD.md "The magazine and its well"): the
// Direct3D 12 side. It knows nothing of the game: MagazineView.cpp says what, where and into which image.
//
// Two threads, never at once: Make and Release run on ours while the painter is not in use (they compile, allocate and
// wait); Room, Draw and TakePatches run at Present, record one short list and never wait: with no free slot nothing is
// drawn. No lock is taken here. magazine_draw_selftest.
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>

#include "reload/MagMotion.h"
#include "reload/MagShaders.h"

namespace rv::reload {

inline constexpr int kMostItems = 32;
inline constexpr int kMostLights = 6;  // things lit by the picture around them; the others share the first light

struct DrawItem {
    Shape shape = Shape::Box;
    Place at;             // in the world
    V3 scale{1, 1, 1};
    float solid = 1;      // 0..1
    float shines = 0;     // over 0: a spark, this bright
    int light = 0;        // which light
};

struct EyeImage {
    ID3D12Resource* image = nullptr;  // the finished picture, in the PRESENT state; left in it
    Eye eye;
    DepthLens lens;
    // The scene's depth and the state its depth plane is in (left in it). Null: drawn over everything.
    ID3D12Resource* depth = nullptr;
    uint32_t depthState = 0;
    float hidden = 0;                 // how solid a pixel behind the scene stays (`mesh xray`)
    bool readLight = false;           // copy the patches around each light's thing out (the left eye's image)
    bool timed = false;
};

struct Patches {
    int lights = 0;
    std::array<std::array<V3, kRing>, kMostLights> rgb{};
    std::array<std::array<bool, kRing>, kMostLights> have{};
};

class Painter {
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

    // At least `n` slots are free now: both eyes are drawn or neither.
    bool Room(int n) const;
    // One eye: `lights` has one for each index the items use.
    bool Draw(ID3D12CommandQueue* queue, const EyeImage& to, const DrawItem* items, int count, const Light* lights, int lightCount);

    // The newest patches the GPU has written (each once), and the timers.
    bool TakePatches(Patches* out);
    // The GPU's time for the timed draws, evened out, milliseconds an eye (0: none yet).
    double GpuMs() const { return gpuMs_; }
    // False: the GPU is still using something after `ms`.
    bool WaitIdle(unsigned ms) const;

    // The meshes are there from the start: MagazineView asks for their sizes.
    static const Mesh& MeshOf(Shape s);
    uint64_t Drawn() const { return drawn_; }
    // Why the last Draw drew nothing (a literal).
    const char* Why() const { return why_; }
    // Whether a depth target like `d` can be looked at from a shader. False: `why` (a literal) says what is in the way.
    static bool DepthUsable(const D3D12_RESOURCE_DESC& d, const char** why);

private:
    template <class T>
    using ComPtr = Microsoft::WRL::ComPtr<T>;

    struct Slot {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        ComPtr<ID3D12Resource> readback;
        const uint8_t* mapped = nullptr;
        uint64_t value = 0;  // the fence's when it is done; 0: never used
        uint64_t draw = 0;
        bool patches = false, timed = false;
        int lights = 0;
        std::array<std::array<bool, kRing>, kMostLights> have{};
    };

    bool MakeAll(ID3D12Device* device, const char** what);
    int FreeSlot() const;
    void CopyPatches(Slot& s, const EyeImage& to, const DrawItem* items, int count, int lightCount, uint32_t* state);
    void Record(Slot& s, int index, const EyeImage& to, const DrawItem* items, int count, const Light* lights, int lightCount);

    bool made_ = false;
    DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
    uint32_t width_ = 0, height_ = 0;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> pso_;
    ComPtr<ID3D12Resource> depth_, constants_, vertices_;
    ComPtr<ID3D12DescriptorHeap> rtvs_, dsv_, srvs_;
    ComPtr<ID3D12QueryHeap> times_;
    ComPtr<ID3D12Fence> fence_;
    uint8_t* constantsMapped_ = nullptr;
    D3D12_VERTEX_BUFFER_VIEW vbv_{};
    UINT first_[kShapes] = {}, count_[kShapes] = {};
    UINT rtvStep_ = 0, srvStep_ = 0;
    Slot slots_[kSlots];
    uint64_t lastValue_ = 0, drawn_ = 0, takenDraw_ = 0;
    uint64_t frequency_ = 0;
    double gpuMs_ = 0;
    const char* why_ = "";
};

}  // namespace rv::reload
