#pragma once

// The contract between rubiconvr.asi and rubiconvr_dlss.dll, the optional add-on that has NVIDIA's NGX library in it (docs/DLSS.md "The
// add-on"). The mod has no NVIDIA code and no NVIDIA symbol; it asks the add-on for one table of functions. Plain data only: nothing that is
// allocated on one side is freed on the other, no class crosses, and no function throws.
//
// kAddonVersion goes up with every change in this file or in the plain structs it takes from upscale/DlssApi.h. The add-on gives its table only to
// a mod with the same number, and the mod takes no other.

#include <d3d12.h>
#include <dxgi.h>

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "upscale/DlssApi.h"

namespace rv::upscale::dlss {

inline constexpr uint32_t kAddonVersion = 1;
inline constexpr const wchar_t* kAddonFile = L"rubiconvr_dlss.dll";
inline constexpr const char* kAddonExport = "rubiconvr_dlss_table";

struct AddonPlace {
    const wchar_t* dll;   // DlssApi.h Place
    const wchar_t* data;
};
struct AddonRequirements {
    uint32_t result, support;
    char leastSystem[64];
};

struct AddonTable {
    uint32_t version;  // kAddonVersion
    uint32_t size;     // sizeof(AddonTable)
    // NVIDIA's and the add-on's own lines, from any thread; the mod's until it says nullptr.
    void(__cdecl* log)(void(__cdecl* line)(const char* text));
    // DlssApi.h Api, one for one.
    void(__cdecl* ask)(IDXGIAdapter* adapter, const AddonPlace* place, AddonRequirements* out);
    uint32_t(__cdecl* start)(ID3D12Device* device, const AddonPlace* place);
    void(__cdecl* look)(Capabilities* out);
    void(__cdecl* sizes)(Size out, uint32_t quality, Range* range);
    uint32_t(__cdecl* create)(ID3D12GraphicsCommandList* list, const Feature* feature, void** handle);
    uint32_t(__cdecl* evaluate)(ID3D12GraphicsCommandList* list, void* handle, const Frame* frame);
    uint32_t(__cdecl* release)(void* handle);
    uint64_t(__cdecl* memory)();
    void(__cdecl* stop)(ID3D12Device* device);
};
// The one export. nullptr: the add-on is of another version.
using AddonExport = const AddonTable*(__cdecl*)(uint32_t version);

template <class T>
inline constexpr bool kPlain = std::is_trivially_copyable_v<T> && std::is_standard_layout_v<T>;
static_assert(kPlain<AddonTable> && kPlain<AddonRequirements> && kPlain<Capabilities> && kPlain<Range> && kPlain<Feature> && kPlain<Frame> && kPlain<Size>);
static_assert(sizeof(Capabilities) == 24 && sizeof(Range) == 28 && sizeof(Feature) == 28 && sizeof(Frame) == 80 && sizeof(AddonRequirements) == 72 &&
                  sizeof(AddonTable) == 88,
              "a change here is a new kAddonVersion");

}  // namespace rv::upscale::dlss
