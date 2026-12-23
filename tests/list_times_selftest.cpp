// `gputime` (src/render/ListTimes.h): the log's text, and the timestamps woven between real lists on Direct3D's software
// device: every list still runs, once and in order, and the times come back.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstdio>
#include <string>
#include <vector>

#include "render/ListTimes.h"

using Microsoft::WRL::ComPtr;
namespace lt = rv::listtimes;

namespace {

int g_failed = 0, g_checks = 0;
void Check(bool ok, const char* what) {
    ++g_checks;
    if (ok) return;
    ++g_failed;
    std::printf("FAIL: %s\n", what);
}
bool Has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

void Texts() {
    const std::vector<lt::What> what = {{3, "1 x D32S8 2560x1440 depth alone", lt::kScene}, {4, "2 x R11G11B10F 2560x1440", lt::kFullScreen}, {9, "", lt::kOther}};
    const std::string s = lt::Text(what, {10.0, 10.5, 12.25, 12.25}, 14);
    Check(Has(s, "3 lists took 2.25 ms") && Has(s, "with the scene's depth 0.50 ms (1)") && Has(s, "whole-screen passes 1.75 ms (1);") &&
              Has(s, "without targets 0.00 ms (1),") && !Has(s, "smaller"),
          "the sums by kind");
    Check(Has(s, "the longest: list 4 1.75 ms [2 x R11G11B10F 2560x1440], list 3 0.50 ms [") && !Has(s, "list 9"), "the longest first, the empty one not named");
    Check(!Has(lt::Text(what, {10.0, 10.5, 12.25, 12.25}, 1), "list 3 "), "no more than asked for");
    Check(lt::Text(what, {1.0}, 4) == "no times" && lt::Text({}, {1.0}, 4) == "no times", "not enough timestamps");
    Check(Has(lt::Text(what, {10.0, 9.0, 11.0, 11.0}, 4), "with the scene's depth 0.00 ms"), "a step backwards counts as nothing");
}

void Woven() {
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> warp;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12Resource> out;
    const D3D12_COMMAND_QUEUE_DESC qd{};
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))) ||
        FAILED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) ||
        FAILED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue))) || FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) {
        Check(false, "a software device");
        return;
    }
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = 4096;
    d.Height = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&out)))) {
        Check(false, "a buffer to write to");
        return;
    }
    // Lists that each write their number to a place of their own, and one shared place that must end with the last one's.
    constexpr size_t kLists = lt::kMostLists;
    ComPtr<ID3D12CommandAllocator> alloc;
    device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
    std::vector<ComPtr<ID3D12GraphicsCommandList>> lists(kLists + 1);
    for (size_t i = 0; i < lists.size(); ++i) {
        ComPtr<ID3D12GraphicsCommandList2> two;
        device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&lists[i]));
        if (i && SUCCEEDED(lists[i].As(&two))) {
            const D3D12_WRITEBUFFERIMMEDIATE_PARAMETER p[2] = {{out->GetGPUVirtualAddress() + i * 4, static_cast<UINT>(i)}, {out->GetGPUVirtualAddress(), static_cast<UINT>(i)}};
            two->WriteBufferImmediate(2, p, nullptr);
        }
        lists[i]->Close();
    }
    uint64_t value = 0;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    auto frame = [&](size_t n) {
        std::vector<ID3D12CommandList*> submit;
        std::vector<lt::What> what;
        for (size_t i = 0; i <= n; ++i) submit.push_back(lists[i].Get());
        for (size_t i = 0; i < n; ++i) what.push_back({static_cast<int>(i), "x", lt::kScene});
        Check(lt::Due(device.Get(), 0), "a frame may be timed");
        Check(lt::Weave(&submit, what) && submit.size() == 2 * n + 2, "a timestamp before each list and one after the last");
        Check(!lt::Due(device.Get(), 0) && !lt::Weave(&submit, what), "one frame at a time");
        void* p = nullptr;
        out->Map(0, nullptr, &p);
        std::memset(p, 0, 4096);
        out->Unmap(0, nullptr);
        queue->ExecuteCommandLists(static_cast<UINT>(submit.size()), submit.data());
        queue->Signal(fence.Get(), ++value);
        Check(!lt::Poll(value, queue.Get()), "nothing to read before its fence value is known");
        lt::Queued(value);
        Check(!lt::Poll(value - 1, queue.Get()), "nothing to read before it is done");
        fence->SetEventOnCompletion(value, event);
        WaitForSingleObject(event, 60000);
        Check(lt::Poll(fence->GetCompletedValue(), queue.Get()), "the times are read and logged");
        const D3D12_RANGE none{0, 0};
        out->Map(0, nullptr, &p);
        const auto* got = static_cast<const uint32_t*>(p);
        bool all = got[0] == n;
        for (size_t i = 1; i <= n; ++i) all = all && got[i] == i;
        out->Unmap(0, &none);
        Check(all, "every list ran, the last one last");
    };
    frame(3);
    frame(80);
    frame(kLists);
    frame(1);
    Check(!lt::Due(device.Get(), 60000), "not again before its time");
    std::vector<ID3D12CommandList*> submit(kLists + 2, lists[0].Get());
    Check(!lt::Weave(&submit, std::vector<lt::What>(kLists + 1)) && submit.size() == kLists + 2, "too many lists: untouched");
    Check(device->GetDeviceRemovedReason() == S_OK, "the device is still there");
    CloseHandle(event);
}

}  // namespace

int main() {
    Texts();
    Woven();
    std::printf("%s: %d of %d checks passed\n", g_failed ? "FAILED" : "ok", g_checks - g_failed, g_checks);
    return g_failed ? 1 : 0;
}
