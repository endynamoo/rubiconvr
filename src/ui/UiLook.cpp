// The VR UI's eyes on the back buffer (ui/UiLook.h). The read-back is render/NsReplay.cpp's `snap`, for a few
// patches (Sample) or for the whole of two images (Dump).
#include "ui/UiLook.h"

#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <vector>

#include "common/Log.h"
#include "nstereo/PngWrite.h"
#include "platform/RealDevice.h"

namespace rv::uilook {
namespace {

using Microsoft::WRL::ComPtr;

ComPtr<ID3D12Fence> g_fence;  // both parts' (the Present thread signals it)
uint64_t g_value = 0;

void LogFailure(const char* what, HRESULT hr) {
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 6) Log("ui: %s failed (0x%08X)", what, static_cast<unsigned>(hr));
}

bool EnsureFence(ID3D12Device* device) {
    if (g_fence) return true;
    const HRESULT hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence));
    if (FAILED(hr)) LogFailure("the UI look's fence", hr);
    return SUCCEEDED(hr);
}

struct Recorder {
    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> list;

    // Open for recording (its last use must be done on the GPU).
    bool Open(ID3D12Device* device) {
        HRESULT hr = S_OK;
        if (!alloc) hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
        if (SUCCEEDED(hr) && !list) {
            hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&list));
            if (SUCCEEDED(hr)) hr = list->Close();
        }
        if (SUCCEEDED(hr)) hr = alloc->Reset();
        if (SUCCEEDED(hr)) hr = list->Reset(alloc.Get(), nullptr);
        if (FAILED(hr)) LogFailure("the UI look's command list", hr);
        return SUCCEEDED(hr);
    }
    // Closed, run on `queue` and signalled: the fence's value (0: failed).
    uint64_t Run(ID3D12CommandQueue* queue) {
        const HRESULT hr = list->Close();
        if (FAILED(hr)) {
            LogFailure("closing the UI look's list", hr);
            list.Reset();
            alloc.Reset();
            return 0;
        }
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        queue->Signal(g_fence.Get(), ++g_value);
        return g_value;
    }
};

bool ReadBackBuffer(ID3D12Device* device, UINT64 bytes, ComPtr<ID3D12Resource>* out) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC b{};
    b.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    b.Width = bytes;
    b.Height = 1;
    b.DepthOrArraySize = 1;
    b.MipLevels = 1;
    b.SampleDesc.Count = 1;
    b.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    out->Reset();
    const HRESULT hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &b, D3D12_RESOURCE_STATE_COPY_DEST,
                                                       nullptr, IID_PPV_ARGS(out->GetAddressOf()));
    if (FAILED(hr)) LogFailure("the UI look's read-back buffer", hr);
    return SUCCEEDED(hr);
}

void Barrier(ID3D12GraphicsCommandList* list, ID3D12Resource* r, D3D12_RESOURCE_STATES before,
             D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    list->ResourceBarrier(1, &b);
}

// 32 bits a pixel, the kinds a back buffer or a UI target is.
bool FourBytes(DXGI_FORMAT f) {
    return f == DXGI_FORMAT_R8G8B8A8_TYPELESS || f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
           f == DXGI_FORMAT_B8G8R8A8_UNORM || f == DXGI_FORMAT_B8G8R8A8_TYPELESS || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
           f == DXGI_FORMAT_R10G10B10A2_UNORM;
}

// ---- The samples ------------------------------------------------------------------------------------------

constexpr int kSlots = 4;
constexpr int kGrid = 3;                        // 3 x 3 patches
constexpr UINT kPatchW = 64, kPatchH = 4;       // a row is 256 bytes: the row pitch's own alignment
constexpr UINT kPatchBytes = 256 * kPatchH;     // 1024: a multiple of the placement's 512
struct Slot {
    Recorder rec;
    ComPtr<ID3D12Resource> buffer;
    uint64_t value = 0;  // 0: free
    bool tenBits = false;  // R10G10B10A2, else 8 bits a channel
    ui::Look look;
};
Slot g_slots[kSlots];
int g_next = 0;    // the slot written next
int g_oldest = 0;  // the slot read next

// ---- The dump ---------------------------------------------------------------------------------------------

struct Image {
    ComPtr<ID3D12Resource> buffer;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    uint32_t w = 0, h = 0;
};
struct DumpJob {
    Image back, hud;
    bool head = false;  // the head layer's part as well, by `mask`
    ui::Mask mask;
    ComPtr<ID3D12Fence> fence;
    uint64_t value = 0;
    std::wstring dir;
};
Recorder g_dumpRec;
std::atomic<bool> g_dumping{false};

bool CopyWhole(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* from, D3D12_RESOURCE_STATES state,
               Image* out) {
    const D3D12_RESOURCE_DESC d = from->GetDesc();
    UINT rows = 0;
    UINT64 rowBytes = 0, total = 0;
    device->GetCopyableFootprints(&d, 0, 1, 0, &out->fp, &rows, &rowBytes, &total);
    if (!ReadBackBuffer(device, total, &out->buffer)) return false;
    out->format = d.Format;
    out->w = static_cast<uint32_t>(d.Width);
    out->h = d.Height;
    Barrier(list, from, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION to{}, src{};
    to.pResource = out->buffer.Get();
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint = out->fp;
    src.pResource = from;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    list->CopyTextureRegion(&to, 0, 0, 0, &src, nullptr);
    Barrier(list, from, D3D12_RESOURCE_STATE_COPY_SOURCE, state);
    return true;
}

void WriteFileAll(const std::wstring& path, const std::string& bytes, uint32_t w, uint32_t h) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD wrote = 0;
    if (f != INVALID_HANDLE_VALUE) {
        WriteFile(f, bytes.data(), static_cast<DWORD>(bytes.size()), &wrote, nullptr);
        CloseHandle(f);
    }
    Log("ui: dump: %ls %s (%ux%u, %lu bytes)", path.c_str(), wrote == bytes.size() ? "written" : "NOT written", w, h,
        static_cast<unsigned long>(wrote));
}

bool Bgra(DXGI_FORMAT f) {
    return f == DXGI_FORMAT_B8G8R8A8_UNORM || f == DXGI_FORMAT_B8G8R8A8_TYPELESS || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
}

DWORD WINAPI DumpThread(void* p) {
    DumpJob* job = static_cast<DumpJob*>(p);
    if (job->fence->GetCompletedValue() < job->value) {
        if (HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr)) {
            job->fence->SetEventOnCompletion(job->value, ev);
            WaitForSingleObject(ev, 5000);
            CloseHandle(ev);
        }
    }
    const bool done = job->fence->GetCompletedValue() >= job->value;
    if (!done) Log("ui: dump: the GPU did not finish the copies in 5 s: nothing written");
    const D3D12_RANGE none{0, 0};
    const uint8_t* data = nullptr;
    if (done && SUCCEEDED(job->back.buffer->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint8_t**>(&data))))) {
        const Image& i = job->back;
        const size_t pitch = i.fp.Footprint.RowPitch;
        WriteFileAll(job->dir + L"rubiconvr_back.png",
                     nstereo::EncodePng(i.w, i.h, [&](uint32_t y) { return data + y * pitch; }, Bgra(i.format)), i.w, i.h);
        i.buffer->Unmap(0, &none);
    }
    data = nullptr;
    if (done && job->hud.buffer &&
        SUCCEEDED(job->hud.buffer->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint8_t**>(&data))))) {
        const Image& i = job->hud;
        const size_t pitch = i.fp.Footprint.RowPitch;
        WriteFileAll(job->dir + L"rubiconvr_hud.png",
                     nstereo::EncodePng(i.w, i.h, [&](uint32_t y) { return data + y * pitch; }, Bgra(i.format)), i.w, i.h);
        std::vector<uint8_t> row(static_cast<size_t>(i.w) * 4);
        uint64_t touched = 0, solid = 0;
        WriteFileAll(job->dir + L"rubiconvr_hud_alpha.png",
                     nstereo::EncodePng(i.w, i.h,
                                        [&](uint32_t y) {
                                            const uint8_t* s = data + y * pitch;
                                            for (uint32_t x = 0; x < i.w; ++x) {
                                                const uint8_t a = s[x * 4 + 3];
                                                std::memset(&row[static_cast<size_t>(x) * 4], a, 4);
                                                if (a != 255 || s[x * 4] || s[x * 4 + 1] || s[x * 4 + 2]) ++touched;
                                                if (a == 0) ++solid;
                                            }
                                            return static_cast<const uint8_t*>(row.data());
                                        }),
                     i.w, i.h);
        if (job->head) {
            WriteFileAll(job->dir + L"rubiconvr_hud_head.png",
                         nstereo::EncodePng(i.w, i.h,
                                            [&](uint32_t y) {
                                                const uint8_t* s = data + y * pitch;
                                                const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(i.h);
                                                for (uint32_t x = 0; x < i.w; ++x) {
                                                    const float w = ui::HeadShare(job->mask, (static_cast<float>(x) + 0.5f) / static_cast<float>(i.w), v);
                                                    for (uint32_t c = 0; c < 4; ++c)
                                                        row[static_cast<size_t>(x) * 4 + c] = static_cast<uint8_t>(static_cast<float>(s[x * 4 + c]) * w + 0.5f);
                                                }
                                                return static_cast<const uint8_t*>(row.data());
                                            },
                                            Bgra(i.format)),
                         i.w, i.h);
        }
        const double all = static_cast<double>(i.w) * static_cast<double>(i.h);
        Log("ui: dump: the HUD's texture: %.1f%% of it drawn into (not 0,0,0,1), %.1f%% with alpha 0. A HUD is a few "
            "percent drawn; a scene is all of it",
            100.0 * static_cast<double>(touched) / all, 100.0 * static_cast<double>(solid) / all);
        job->hud.buffer->Unmap(0, &none);
    }
    delete job;
    g_dumping.store(false, std::memory_order_release);
    return 0;
}

}  // namespace

bool Sample(ID3D12Resource* backbuffer, ID3D12CommandQueue* queue, const ui::Look& with) {
    if (!backbuffer || !queue) return false;
    Slot& s = g_slots[g_next];
    if (s.value) return false;  // not read back yet
    const D3D12_RESOURCE_DESC d = backbuffer->GetDesc();
    if (!FourBytes(d.Format) || d.Width < kPatchW * kGrid || d.Height < kPatchH * kGrid || d.SampleDesc.Count != 1) return false;
    ComPtr<ID3D12Device> device;
    if (FAILED(realdevice::Of(backbuffer, &device)) || !EnsureFence(device.Get())) return false;
    if (!s.buffer && !ReadBackBuffer(device.Get(), kPatchBytes * kGrid * kGrid, &s.buffer)) return false;
    if (!s.rec.Open(device.Get())) return false;
    ID3D12GraphicsCommandList* list = s.rec.list.Get();
    Barrier(list, backbuffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    for (int i = 0; i < kGrid * kGrid; ++i) {
        // The patch's middle in the middle of its ninth of the image.
        const UINT left = static_cast<UINT>(d.Width * static_cast<UINT64>(2 * (i % kGrid) + 1) / (2 * kGrid)) - kPatchW / 2;
        const UINT top = d.Height * static_cast<UINT>(2 * (i / kGrid) + 1) / (2 * kGrid) - kPatchH / 2;
        D3D12_TEXTURE_COPY_LOCATION to{}, from{};
        to.pResource = s.buffer.Get();
        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint.Offset = static_cast<UINT64>(i) * kPatchBytes;
        to.PlacedFootprint.Footprint = {d.Format, kPatchW, kPatchH, 1, 256};
        from.pResource = backbuffer;
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        const D3D12_BOX box{left, top, 0, left + kPatchW, top + kPatchH, 1};
        list->CopyTextureRegion(&to, 0, 0, 0, &from, &box);
    }
    Barrier(list, backbuffer, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
    s.value = s.rec.Run(queue);
    if (!s.value) return false;
    s.look = with;
    s.tenBits = d.Format == DXGI_FORMAT_R10G10B10A2_UNORM;
    g_next = (g_next + 1) % kSlots;
    return true;
}

bool TakeSample(ui::Look* out) {
    Slot& s = g_slots[g_oldest];
    if (!s.value || !g_fence || g_fence->GetCompletedValue() < s.value) return false;
    s.value = 0;
    g_oldest = (g_oldest + 1) % kSlots;
    *out = s.look;
    void* p = nullptr;
    if (FAILED(s.buffer->Map(0, nullptr, &p)) || !p) return false;
    const auto* texel = static_cast<const uint32_t*>(p);
    constexpr size_t kTexels = static_cast<size_t>(kPatchBytes) * kGrid * kGrid / 4;
    uint64_t hash = 14695981039346656037ull;  // FNV-1a, a texel at a time
    bool flat = true;
    for (size_t i = 0; i < kTexels; ++i) {
        hash = (hash ^ texel[i]) * 1099511628211ull;
        flat = flat && texel[i] == texel[0];
    }
    // Each patch's mean brightness, 0 to 255 (the three channels alike).
    constexpr size_t kPatchTexels = kPatchBytes / 4;
    for (size_t p9 = 0; p9 < static_cast<size_t>(kGrid) * kGrid; ++p9) {
        uint64_t sum = 0;
        for (size_t i = 0; i < kPatchTexels; ++i) {
            const uint32_t t = texel[p9 * kPatchTexels + i];
            sum += s.tenBits ? (t & 1023u) + ((t >> 10) & 1023u) + ((t >> 20) & 1023u) : (t & 255u) + ((t >> 8) & 255u) + ((t >> 16) & 255u);
        }
        out->mean[p9] = static_cast<float>(sum) / static_cast<float>(kPatchTexels * 3) * (s.tenBits ? 255.0f / 1023.0f : 1.0f);
    }
    const D3D12_RANGE none{0, 0};
    s.buffer->Unmap(0, &none);
    out->hash = hash;
    out->flat = flat;
    return true;
}

bool Dump(ID3D12Resource* backbuffer, ID3D12Resource* hud, const ui::Mask* mask, ID3D12CommandQueue* queue, const std::wstring& dir) {
    if (!backbuffer || !queue || g_dumping.exchange(true, std::memory_order_acq_rel)) return false;
    ComPtr<ID3D12Device> device;
    auto* job = new DumpJob;
    job->dir = dir;
    job->head = mask != nullptr;
    if (mask) job->mask = *mask;
    bool ok = SUCCEEDED(realdevice::Of(backbuffer, &device)) && EnsureFence(device.Get());
    ok = ok && g_dumpRec.Open(device.Get());
    if (ok) {
        ok = FourBytes(backbuffer->GetDesc().Format) &&
             CopyWhole(device.Get(), g_dumpRec.list.Get(), backbuffer, D3D12_RESOURCE_STATE_PRESENT, &job->back);
        if (ok && hud) ok = CopyWhole(device.Get(), g_dumpRec.list.Get(), hud, D3D12_RESOURCE_STATE_RENDER_TARGET, &job->hud);
        if (ok) job->value = g_dumpRec.Run(queue);
        else g_dumpRec.list->Close();
        ok = ok && job->value;
    }
    job->fence = g_fence;
    HANDLE t = ok ? CreateThread(nullptr, 0, DumpThread, job, 0, nullptr) : nullptr;
    if (!t) {
        // A copy already queued still needs its buffers: they are kept (this happens once, if ever).
        if (!job->value) delete job;
        Log("ui: dump: could not copy the images: nothing written");
        g_dumping.store(false, std::memory_order_release);
        return false;
    }
    CloseHandle(t);
    return true;
}

bool Drain(unsigned ms) {
    if (!g_fence || g_fence->GetCompletedValue() >= g_value) return true;
    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!ev) return false;
    g_fence->SetEventOnCompletion(g_value, ev);
    WaitForSingleObject(ev, ms);
    CloseHandle(ev);
    return g_fence->GetCompletedValue() >= g_value;
}

}  // namespace rv::uilook
