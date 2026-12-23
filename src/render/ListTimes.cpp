// The right eye's lists timed on the graphics card (render/ListTimes.h).
#include "render/ListTimes.h"

#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <utility>

#include "common/Log.h"
#include "render/ListMirror.h"

namespace rv::listtimes {
namespace {

using Microsoft::WRL::ComPtr;

struct Objects {
    bool tried = false, ok = false;
    ComPtr<ID3D12QueryHeap> heap;
    ComPtr<ID3D12Resource> back;
    ComPtr<ID3D12CommandAllocator> marksAlloc, endAlloc;
    ComPtr<ID3D12GraphicsCommandList> marks[kMostLists];  // mark i: timestamp i, recorded once
    ComPtr<ID3D12GraphicsCommandList> end;                // the last timestamp and the read-back, recorded for each frame
};
Objects g_o;
std::vector<What> g_what;  // the frame on its way (empty: none)
uint64_t g_value = 0;      // its fence value (0: not queued yet)
uint64_t g_lastMs = 0;

bool Make(ID3D12Device* device) {
    const listmirror::OwnLists own;  // our lists are neither mirrored nor taken for the game's
    Objects& o = g_o;
    D3D12_QUERY_HEAP_DESC q{};
    q.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    q.Count = kMostLists + 1;
    if (FAILED(device->CreateQueryHeap(&q, IID_PPV_ARGS(&o.heap)))) return false;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = (kMostLists + 1) * sizeof(uint64_t);
    d.Height = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                               IID_PPV_ARGS(&o.back))) ||
        FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&o.marksAlloc))) ||
        FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&o.endAlloc))))
        return false;
    for (size_t i = 0; i < kMostLists; ++i) {
        if (FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, o.marksAlloc.Get(), nullptr, IID_PPV_ARGS(&o.marks[i]))))
            return false;
        o.marks[i]->EndQuery(o.heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, static_cast<UINT>(i));
        if (FAILED(o.marks[i]->Close())) return false;
    }
    return SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, o.endAlloc.Get(), nullptr, IID_PPV_ARGS(&o.end))) &&
           SUCCEEDED(o.end->Close());
}

}  // namespace

bool Due(ID3D12Device* device, uint64_t everyMs) {
    if (!g_what.empty() || (g_lastMs && GetTickCount64() - g_lastMs < everyMs)) return false;
    if (!g_o.tried) {
        g_o.tried = true;
        g_o.ok = device && Make(device);
        if (!g_o.ok) Log("native: gputime: the timestamps' objects could not be made: no times");
    }
    return g_o.ok;
}

bool Weave(std::vector<ID3D12CommandList*>* submit, std::vector<What> what) {
    const size_t n = what.size();
    if (!g_o.ok || !g_what.empty() || !n || n > kMostLists || submit->size() != n + 1) return false;
    {
        const listmirror::OwnLists own;
        const UINT last = static_cast<UINT>(n);
        if (FAILED(g_o.endAlloc->Reset()) || FAILED(g_o.end->Reset(g_o.endAlloc.Get(), nullptr))) return false;
        g_o.end->EndQuery(g_o.heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, last);
        // Mark i has timestamp i, so the ones of this frame are 0..n in a row.
        g_o.end->ResolveQueryData(g_o.heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, last + 1, g_o.back.Get(), 0);
        if (FAILED(g_o.end->Close())) return false;
    }
    std::vector<ID3D12CommandList*> out;
    out.reserve(2 * n + 2);
    out.push_back((*submit)[0]);
    for (size_t i = 0; i < n; ++i) {
        out.push_back(g_o.marks[i].Get());
        out.push_back((*submit)[i + 1]);
    }
    out.push_back(g_o.end.Get());
    submit->swap(out);
    g_what = std::move(what);
    g_value = 0;
    g_lastMs = GetTickCount64();
    return true;
}

void Queued(uint64_t value) {
    if (!g_what.empty() && !g_value) g_value = value;
}

bool Poll(uint64_t done, ID3D12CommandQueue* queue) {
    if (g_what.empty() || !g_value || done < g_value) return false;
    const size_t n = g_what.size();
    UINT64 hz = 0;
    const D3D12_RANGE read{0, (n + 1) * sizeof(uint64_t)}, none{0, 0};
    void* p = nullptr;
    bool said = false;
    // ~0: the device is gone and every fence says done.
    if (done != ~0ull && queue && SUCCEEDED(queue->GetTimestampFrequency(&hz)) && hz && SUCCEEDED(g_o.back->Map(0, &read, &p)) && p) {
        const auto* ticks = static_cast<const uint64_t*>(p);
        std::vector<double> at;
        for (size_t i = 0; i <= n; ++i)
            at.push_back(ticks[i] >= ticks[0] ? static_cast<double>(ticks[i] - ticks[0]) * 1000.0 / static_cast<double>(hz) : 0.0);
        g_o.back->Unmap(0, &none);
        Log("native: gputime: %s", Text(g_what, at, 14).c_str());
        said = true;
    }
    g_what.clear();
    g_value = 0;
    return said;
}

std::string Text(const std::vector<What>& what, const std::vector<double>& at, size_t most) {
    static const char* const kNames[kKinds] = {"without targets", "with the scene's depth", "whole-screen passes", "smaller targets", "the HUD"};
    if (what.empty() || at.size() != what.size() + 1) return "no times";
    double sums[kKinds] = {};
    int counts[kKinds] = {};
    std::vector<std::pair<double, size_t>> order;
    for (size_t i = 0; i < what.size(); ++i) {
        const double ms = std::max(0.0, at[i + 1] - at[i]);
        const int k = what[i].kind >= 0 && what[i].kind < kKinds ? what[i].kind : kOther;
        sums[k] += ms;
        ++counts[k];
        order.push_back({ms, i});
    }
    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    char b[96];
    std::snprintf(b, sizeof(b), "the right eye's %zu lists took %.2f ms:", what.size(), at.back() - at.front());
    std::string s = b;
    for (int k = 0; k < kKinds; ++k) {
        if (!counts[k]) continue;
        std::snprintf(b, sizeof(b), " %s %.2f ms (%d),", kNames[k], sums[k], counts[k]);
        s += b;
    }
    s.back() = ';';
    s += " the longest:";
    for (size_t i = 0; i < order.size() && i < most && (!i || order[i].first >= 0.01); ++i) {
        const What& w = what[order[i].second];
        std::snprintf(b, sizeof(b), "%s list %d %.2f ms [", i ? "," : "", w.number, order[i].first);
        s += b + w.text + "]";
    }
    return s;
}

}  // namespace rv::listtimes
