#pragma once

// The Direct3D 12 device itself, below any wrapper.
//
// ReShade (the graphics mods for this game come as its add-ons) gives the game a device of its own that stands in front of the runtime's.
// Whoever asks a texture for its device gets that wrapper too. Everything of ours has to work with the runtime's own: a command list made
// through the wrapper is a wrapper as well, and the queue we submit to would be given an object that is not a command list at all.
//
// The way below it needs no knowledge of the wrapper: a fence is not wrapped, so a fence made through whatever device there is belongs to
// the runtime's, and says so. Where nothing wraps, the same device comes back, and the check costs two compares.
//
// Seen in the game on 2026-12-28 with ReShade 6.8.0 (docs/BESIDE-RESHADE.md).

#include <windows.h>
#include <d3d12.h>

#include <atomic>

namespace rv::realdevice {

namespace detail {
// The last answer: a device's address (as it was given to us) and the one below it. The game has one device for its whole life, and both
// live as long as it does, so the pair is not freed.
struct Pair {
    ID3D12Device* given = nullptr;
    ID3D12Device* below = nullptr;
};
inline std::atomic<const Pair*> g_last{nullptr};
}  // namespace detail

// The device below `device`, with a reference of its own. The same one when nothing wraps it, or when it cannot be found out.
inline HRESULT Below(ID3D12Device* device, ID3D12Device** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (!device) return E_INVALIDARG;
    if (const detail::Pair* last = detail::g_last.load(std::memory_order_acquire); last && (last->given == device || last->below == device)) {
        last->below->AddRef();
        *out = last->below;
        return S_OK;
    }
    ID3D12Device* below = nullptr;
    ID3D12Fence* fence = nullptr;
    if (SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))) && fence) {
        if (FAILED(fence->GetDevice(IID_PPV_ARGS(&below)))) below = nullptr;
        fence->Release();
    }
    if (!below) {
        device->AddRef();
        *out = device;
        return S_OK;
    }
    if (const detail::Pair* pair = new (std::nothrow) detail::Pair{device, below}) {
        below->AddRef();   // the pair's, kept
        device->AddRef();  // so that its address is never another device's
        detail::g_last.store(pair, std::memory_order_release);
    }
    *out = below;
    return S_OK;
}

// child->GetDevice, below any wrapper.
inline HRESULT Of(ID3D12DeviceChild* child, ID3D12Device** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (!child) return E_INVALIDARG;
    ID3D12Device* device = nullptr;
    const HRESULT hr = child->GetDevice(IID_PPV_ARGS(&device));
    if (FAILED(hr) || !device) return FAILED(hr) ? hr : E_NOINTERFACE;
    const HRESULT below = Below(device, out);
    device->Release();
    return below;
}

// The same for a smart pointer.
template <class Pointer> auto Of(const Pointer& child, ID3D12Device** out) -> decltype(child.Get(), HRESULT{}) {
    return Of(static_cast<ID3D12DeviceChild*>(child.Get()), out);
}

}  // namespace rv::realdevice
