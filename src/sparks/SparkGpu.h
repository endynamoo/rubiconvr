#pragma once
// What the painters of flying sparks share on the Direct3D 12 side: the numbers of their shaders (SparkShaders.h `Sparks`), the views of the
// game's pictures and depths, small makers, and the box a light can reach in. Used by sparks/SparkPass.cpp and boom/BoomPass.cpp.
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "sparks/SparkStory.h"

namespace rv::sparks {

struct SparkConstants {  // cbuffer Sparks
    float eyeAt[4], eyeRight[4], eyeUp[4], eyeAhead[4];
    float lightAt[kLights][4], lightBox[kLights][4], lightHow[kLights][4];
    float lineA[kLines][4], lineB[kLines][4];
};
static_assert(sizeof(SparkConstants) == 21 * 16 && kLights == 3 && kLines == 4 && kSamples == 96);

inline D3D12_RESOURCE_BARRIER Barrier(ID3D12Resource* r, uint32_t before, uint32_t after, UINT subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = subresource;
    b.Transition.StateBefore = static_cast<D3D12_RESOURCE_STATES>(before);
    b.Transition.StateAfter = static_cast<D3D12_RESOURCE_STATES>(after);
    return b;
}

// The format a depth target is read with (reload/MagDraw.cpp has the same table; Painter::DepthUsable refuses the others).
inline DXGI_FORMAT DepthView(DXGI_FORMAT f) {
    switch (f) {
        case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
        case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
        case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        case DXGI_FORMAT_R16_TYPELESS: return DXGI_FORMAT_R16_UNORM;
        default: return DXGI_FORMAT_UNKNOWN;
    }
}

// The view that blends in linear light (slash/SlashPass.cpp).
inline DXGI_FORMAT SrgbView(DXGI_FORMAT f) {
    switch (f) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        default: return DXGI_FORMAT_UNKNOWN;
    }
}

inline HRESULT Buffer(ID3D12Device* device, D3D12_HEAP_TYPE heap, UINT64 bytes, Microsoft::WRL::ComPtr<ID3D12Resource>* out) {
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = heap;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d,
                                           heap == D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                           IID_PPV_ARGS(out->ReleaseAndGetAddressOf()));
}

inline HRESULT Heap(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT n, bool visible, Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>* out) {
    D3D12_DESCRIPTOR_HEAP_DESC d{};
    d.Type = type;
    d.NumDescriptors = n;
    d.Flags = visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    return device->CreateDescriptorHeap(&d, IID_PPV_ARGS(out->ReleaseAndGetAddressOf()));
}

inline void Set(float out[4], V3 v, float w) {
    out[0] = v.x;
    out[1] = v.y;
    out[2] = v.z;
    out[3] = w;
}

// Where in the picture a light can reach anything: the box around its ball as the eye sees it. False: nowhere.
inline bool BoxOf(V3 at, float reach, const Eye& eye, float out[4]) {
    out[0] = out[1] = -1;
    out[2] = out[3] = 1;
    if (at.z + reach < 0.3f) return false;
    // In one plane through the eye: the two lines that touch the ball. One that goes beside or behind the eye bounds nothing.
    auto side = [&](float across, float lens, float* lo, float* hi) {
        const float d2 = across * across + at.z * at.z;
        if (!(d2 > reach * reach * 1.0001f)) return;  // the eye is in it
        const float middle = std::atan2(across, at.z), half = std::asin(reach / std::sqrt(d2));
        if (middle - half > -1.5f) *lo = std::max(*lo, middle - half < 1.5f ? std::tan(middle - half) * lens : 1.0f);
        if (middle + half < 1.5f) *hi = std::min(*hi, middle + half > -1.5f ? std::tan(middle + half) * lens : -1.0f);
    };
    side(at.x, eye.p00, &out[0], &out[2]);
    side(at.y, eye.p11, &out[1], &out[3]);
    return out[0] < out[2] && out[1] < out[3];
}

}  // namespace rv::sparks
