#pragma once
// What the game does not draw of an enemy in pieces, into a finished eye image (docs/WRECK.md "Our own painter"): the molten faces of the cuts,
// and the pieces themselves once the game has stopped drawing that body. The Direct3D 12 side, built like sparks/SparkPass.h and drawn at the
// same moment. It knows nothing of the game: WreckDraw.cpp and EnemyMesh.cpp say what and where.
//
// Make and Release run on our own slow thread, the rest at Present, never at once (WreckDraw.cpp's lock, which Present only tries). Draw records
// one short list and never waits: with no free slot nothing is drawn. wreck_draw_selftest.
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>

#include "blade/BladePass.h"
#include "wreck/WreckTypes.h"

namespace rv::wreck {

// A corner of a piece or of a cut's face, from Body::origin as at the death.
struct PaintVertex {
    float at[3];
    int8_t normal[4];   // either way round: the side that is seen counts
    float edge;         // of a cut's face: metres to its rim
    uint32_t piece;     // and kWound
};
static_assert(sizeof(PaintVertex) == 24);
inline constexpr uint32_t kWound = 0x80000000u;

// One enemy in one frame.
struct WreckShot {
    uint64_t handle = 0;
    D3D12_VERTEX_BUFFER_VIEW vb{};
    D3D12_INDEX_BUFFER_VIEW ib{};        // the pieces' triangles, then the faces'
    uint32_t bodyCount = 0, capCount = 0;
    const M34* piece = nullptr;          // where each is in this frame, from `origin`
    int pieces = 0;
    V3 origin;                           // world
    bool body = false;                   // the pieces too: the game did not draw them in this frame
    float age = 0;                       // the world's seconds since the death: how far the faces have cooled
    float colour[3] = {0.16f, 0.16f, 0.17f};  // as the game showed that body last, a display's values
    V3 spot[8];                          // where to look for that colour: on the pieces, world
    int spots = 0;
};
struct Measured {
    uint64_t handle = 0;
    float colour[3] = {};
};

class WreckPass {
public:
    static constexpr int kSlots = 8;       // two eyes, up to four frames on their way
    static constexpr int kMostShots = 8, kMostPieces = 256;

    static bool Compile();
    bool Make(ID3D12Device* device, DXGI_FORMAT format, uint32_t width, uint32_t height);
    void Release();
    bool Made() const { return made_; }
    bool Fits(DXGI_FORMAT format, uint32_t width, uint32_t height) const { return made_ && format == format_ && width == width_ && height == height_; }
    bool Lost() const { return fence_ && fence_->GetCompletedValue() == UINT64_MAX; }
    // At least `n` slots are free now: both eyes are drawn or neither.
    bool Room(int n) const;
    // One eye. `look`: the colours at the spots are copied out of it, before anything of ours is in it.
    bool Draw(ID3D12CommandQueue* queue, const blade::EyePicture& to, const WreckShot* shots, int count, bool look);
    // A colour that has come back, each once.
    bool Take(Measured* out);
    double GpuMs();
    bool WaitIdle(unsigned ms) const;
    const char* Why() const { return why_; }

private:
    template <class T>
    using ComPtr = Microsoft::WRL::ComPtr<T>;
    struct Slot {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        uint64_t value = 0;  // the fence's when it is done; 0: never used
        bool timed = false;
        int looks = 0;       // patches on their way, and whose
        uint64_t whose = 0;
    };
    bool MakeAll(ID3D12Device* device, const char** what);
    int FreeSlot() const;
    void Record(Slot& s, int index, const blade::EyePicture& to, const WreckShot* shots, int count, bool look);

    bool made_ = false, linear_ = false;
    DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN, view_ = DXGI_FORMAT_UNKNOWN;
    uint32_t width_ = 0, height_ = 0;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> body_, face_;
    ComPtr<ID3D12Resource> upload_, readback_, patches_, depth_;
    ComPtr<ID3D12DescriptorHeap> rtvs_, dsv_, srvs_;
    ComPtr<ID3D12QueryHeap> times_;
    ComPtr<ID3D12Fence> fence_;
    uint8_t* mapped_ = nullptr;
    const uint8_t *readMapped_ = nullptr, *patchMapped_ = nullptr;
    UINT rtvStep_ = 0, srvStep_ = 0;
    Slot slots_[kSlots];
    uint64_t lastValue_ = 0, frequency_ = 0;
    double gpuMs_ = 0;
    const char* why_ = "";
};

}  // namespace rv::wreck
