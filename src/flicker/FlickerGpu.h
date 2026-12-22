#pragma once

// The flicker meter's GPU side (docs/FLICKER-METER.md): both eyes' images, shrunk and read back.
// Recorded at the end of the headset queue's own list for a new pair, after the images are in the swapchains:
//   1. each eye's image into a quarter-size one (each side a quarter; every pixel is read, once);
//   2. that into the small one, 80 x 80 cells (flicker/FlickerMath.h);
//   3. the small ones and two GPU timestamps into a read-back buffer.
// With `snap` the last 16 pairs' quarter-size images are kept, and three of them can be fetched for a picture, over a
// COPY queue of its own: the headset's queue has no part in it.
//
// Threads: Compile, Make, Oldest, Free, Pull and the destructor on the meter's own thread; Fits, Record and Queued on
// the XR thread. Record only records: nothing is made, waited for or logged there. A pair the meter's thread has no
// free place for is not measured (Record returns false).

#include <d3d12.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "flicker/FlickerMath.h"

namespace rv::flicker {

// One eye's image and the part of it the headset gets.
struct EyeSource {
    ID3D12Resource* texture = nullptr;
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;  // it is in, and is left in
    int64_t format = 0;                                         // DXGI_FORMAT to read it with
    uint32_t width = 0, height = 0;                             // the whole image
    uint32_t x = 0, y = 0, w = 0, h = 0;                        // the part
};

class FlickerGpu {
public:
    static constexpr int kListSlots = 3;  // the XR side's lists in flight (xr/XrStereo.cpp kLists)
    static constexpr int kReads = 16;     // pairs under way to the meter's thread
    static constexpr int kKept = 16;      // pairs kept at a quarter size for the pictures

    // The shaders, once (the system's d3dcompiler_47.dll, as upscale/SpatialPass.cpp). False: `why`.
    static bool Compile(std::string* why);
    // For eye images of about w x h. nullptr: `why`.
    static FlickerGpu* Make(ID3D12Device* device, uint32_t w, uint32_t h, bool pictures, double ticksPerMs, std::string* why);
    ~FlickerGpu();
    FlickerGpu(const FlickerGpu&) = delete;
    FlickerGpu& operator=(const FlickerGpu&) = delete;

    bool Pictures() const { return pictures_; }
    uint32_t QuarterW() const { return qw_; }
    uint32_t QuarterH() const { return qh_; }

    // ---- The XR thread ----
    bool Fits(uint32_t w, uint32_t h) const;  // to a twentieth: a kept part may grow by a pixel or two
    // Into `list` (the `li`th of the XR side's lists, whose last run is done on the GPU). False: not measured.
    bool Record(ID3D12GraphicsCommandList* list, int li, const EyeSource src[2], const PairInfo& info);
    // The list was submitted and `fence` will be signalled with `value` after it (`ok` false: it was not submitted).
    // Only after a Record that returned true. `cpuUs`: what the XR thread spent.
    void Queued(uint64_t value, bool ok, float cpuUs);

    // ---- The meter's thread ----
    struct Done {
        PairInfo info;
        const uint8_t* eye[2] = {};  // kH rows, `pitch` bytes apart, until Free
        size_t pitch = 0;
        double gpuMs = -1;           // -1: not measured
        float cpuUs = 0;
    };
    // The oldest pair the GPU is done with (`done`: the fence's completed value). False: none.
    bool Oldest(uint64_t done, Done* out);
    void Free();
    // The quarter-size images of three pairs (by PairInfo::seq): [pair * 2 + eye], tightly packed RGBA rows. Waits
    // for the copy. False: `why` (one is gone already).
    bool Pull(const uint64_t seq[3], uint64_t done, std::vector<uint8_t> out[6], std::string* why);

    uint64_t lastUse = 0;  // the fence value after its last use, set by the XR thread as it hands this back

private:
    FlickerGpu() = default;
    bool Init(ID3D12Device* device, uint32_t w, uint32_t h, std::string* why);
    bool InitCopies(std::string* why);
    D3D12_GPU_DESCRIPTOR_HANDLE Srv(int i) const { return {srv0_.ptr + static_cast<UINT64>(i) * srvStep_}; }
    D3D12_CPU_DESCRIPTOR_HANDLE SrvCpu(int i) const { return {srvCpu0_.ptr + static_cast<SIZE_T>(i) * srvStep_}; }
    D3D12_CPU_DESCRIPTOR_HANDLE Rtv(int i) const { return {rtv0_.ptr + static_cast<SIZE_T>(i) * rtvStep_}; }
    void Shrink(ID3D12GraphicsCommandList* list, D3D12_GPU_DESCRIPTOR_HANDLE from, D3D12_CPU_DESCRIPTOR_HANDLE to, uint32_t toW,
                uint32_t toH, uint32_t texW, uint32_t texH, float x, float y, float w, float h, bool encode) const;

    template <class T>
    using ComPtr = Microsoft::WRL::ComPtr<T>;

    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> pso_;
    ComPtr<ID3D12DescriptorHeap> srv_, rtvHeap_;  // SRVs: [list][eye] the images, then [kept][eye]; RTVs: [eye] small, then [kept][eye]
    D3D12_GPU_DESCRIPTOR_HANDLE srv0_{};
    D3D12_CPU_DESCRIPTOR_HANDLE srvCpu0_{}, rtv0_{};
    UINT srvStep_ = 0, rtvStep_ = 0;
    uint32_t w_ = 0, h_ = 0, qw_ = 0, qh_ = 0;
    bool pictures_ = false;
    double ticksPerMs_ = 0;

    ComPtr<ID3D12Resource> small_[2];  // rest in COPY_SOURCE
    // A pair at a quarter size; the images rest in COMMON.
    struct Kept {
        ComPtr<ID3D12Resource> image[2];
        std::atomic<int> state{0};  // 0: free to use; 1: the XR thread is recording it; 2: the meter's thread reads it
        uint64_t seq = 0, value = 0;
    };
    Kept kept_[kKept];
    int keptCount_ = 1, nextKept_ = 0;

    ComPtr<ID3D12QueryHeap> queries_;  // [list][start, end]
    ComPtr<ID3D12Resource> read_;      // [read] slots of kSlotBytes
    const uint8_t* mapped_ = nullptr;
    struct Read {
        std::atomic<int> state{0};  // 0: free; 1: queued, for the meter's thread
        uint64_t value = 0;
        PairInfo info;
        float cpuUs = 0;
        bool ok = false;
    };
    Read reads_[kReads];
    int nextRead_ = 0;   // the XR thread's
    int oldestRead_ = 0;  // the meter's thread's
    int openKept_ = -1;  // between Record and Queued

    // The pictures' way back.
    ComPtr<ID3D12CommandQueue> copyQueue_;
    ComPtr<ID3D12CommandAllocator> copyAlloc_;
    ComPtr<ID3D12GraphicsCommandList> copyList_;
    ComPtr<ID3D12Fence> copyFence_;
    ComPtr<ID3D12Resource> copyRead_;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT quarterFp_{};
    uint64_t quarterBytes_ = 0;
    uint64_t copyValue_ = 0;
    HANDLE copyEvent_ = nullptr;
};

}  // namespace rv::flicker
