// Slow things made aside (upscale/MadeAside.h). Written new for Rubicon Eyes.
#include "upscale/MadeAside.h"

#include <wrl/client.h>

#include "upscale/EyeUpscaler.h"

namespace rv::upscale {
namespace {
using Microsoft::WRL::ComPtr;
constexpr DWORD kMostMs = 10000;
}  // namespace

HRESULT MakeUncleared(ID3D12Device* device, const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state, REFIID iid, void** out) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    constexpr auto kNotZeroed = static_cast<D3D12_HEAP_FLAGS>(0x1000);  // D3D12_HEAP_FLAG_CREATE_NOT_ZEROED, Windows 10 2004
    const HRESULT hr = device->CreateCommittedResource(&heap, kNotZeroed, &desc, state, nullptr, iid, out);
    if (hr != E_INVALIDARG) return hr;
    return device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, iid, out);
}

bool RunAside(ID3D12Device* device, const std::function<bool(ID3D12GraphicsCommandList*)>& record) {
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    const D3D12_COMMAND_QUEUE_DESC q{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, D3D12_COMMAND_QUEUE_FLAG_NONE, 0};
    if (FAILED(device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue))) ||
        FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) ||
        FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list))) ||
        FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))))
        return false;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event) return false;
    const bool recorded = record(list.Get());
    // What was recorded runs even if the rest of it was not: a half-made feature may be released only when the card is done with it.
    bool done = false;
    if (SUCCEEDED(list->Close())) {
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        done = SUCCEEDED(queue->Signal(fence.Get(), 1)) && SUCCEEDED(fence->SetEventOnCompletion(1, event)) &&
               WaitForSingleObject(event, kMostMs) == WAIT_OBJECT_0 && SUCCEEDED(device->GetDeviceRemovedReason());
        if (fence->GetCompletedValue() < 1) {  // still running: these must outlive it, so they are never freed
            queue.Detach();
            allocator.Detach();
            list.Detach();
            fence.Detach();
        }
    }
    CloseHandle(event);
    return done && recorded;
}

bool WarmUp(ID3D12Device* device, Size render, Size out, int64_t colourFormat, int64_t outFormat,
            const std::function<uint32_t(int eye, const EyeInputs& in)>& draw) {
    ComPtr<ID3D12Resource> tex[4];
    const DXGI_FORMAT formats[4] = {static_cast<DXGI_FORMAT>(colourFormat), DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R16G16_FLOAT, static_cast<DXGI_FORMAT>(outFormat)};
    for (int i = 0; i < 4; ++i) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Width = i == 3 ? out.w : render.w;
        d.Height = i == 3 ? out.h : render.h;
        d.DepthOrArraySize = d.MipLevels = 1;
        d.Format = formats[i];
        d.SampleDesc = {1, 0};
        d.Flags = i == 3 ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        // Cleared: black, far, still.
        if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d,
                                                   i == 3 ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, nullptr,
                                                   IID_PPV_ARGS(&tex[i]))))
            return false;
    }
    uint32_t code = 0;
    const bool ran = RunAside(device, [&](ID3D12GraphicsCommandList* list) {
        for (int eye = 0; eye < kEyes && !code; ++eye) {
            EyeInputs x;
            x.list = list;
            x.color = tex[0].Get();
            x.depth = tex[1].Get();
            x.motionVectors = tex[2].Get();
            x.output = tex[3].Get();
            x.render = render;
            x.mvScale = {1.0f, 1.0f};
            x.nearM = 1.0f;
            x.farM = 10000.0f;
            x.dispatchFlags = kDispatchNonLinearSrgb;
            x.frame.gameReset = true;
            x.frame.nowMs = GetTickCount64();
            code = draw(eye, x);
        }
        return code == 0;
    });
    if (!ran)
        for (auto& t : tex) t.Detach();  // the card may still be at it: a leak, once, is better than a texture gone under it
    return ran;
}

}  // namespace rv::upscale
