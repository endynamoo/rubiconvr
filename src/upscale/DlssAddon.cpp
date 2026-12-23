// rubiconvr_dlss.dll: NVIDIA's NGX behind one table (upscale/DlssAddon.h, docs/DLSS.md "The add-on"). Only with RUBICONVR_DLSS=ON, and never in
// the mod itself. Written new for Rubicon Eyes; NVIDIA's library is linked in and is under NVIDIA's licence.
#include "upscale/DlssAddon.h"

#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "common/Log.h"

namespace {
std::atomic<void(__cdecl*)(const char*)> g_line{nullptr};
}

// What the add-on's code logs goes to the mod, which owns the log file.
namespace rv {
void Log(const char* fmt, ...) {
    const auto line = g_line.load(std::memory_order_acquire);
    if (!line) return;
    char text[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    line(text);
}
}  // namespace rv

namespace rv::upscale::dlss {
namespace {

Place PlaceOf(const AddonPlace* p) { return p ? Place{p->dll ? p->dll : L"", p->data ? p->data : L""} : Place{}; }

void __cdecl SetLog(void(__cdecl* line)(const char*)) { g_line.store(line, std::memory_order_release); }
void __cdecl Ask(IDXGIAdapter* adapter, const AddonPlace* place, AddonRequirements* out) {
    const Requirements r = NgxApi()->Ask(adapter, PlaceOf(place));
    out->result = r.result;
    out->support = r.support;
    strncpy_s(out->leastSystem, r.leastSystem.c_str(), _TRUNCATE);
}
uint32_t __cdecl Start(ID3D12Device* device, const AddonPlace* place) { return NgxApi()->Start(device, PlaceOf(place)); }
void __cdecl Look(Capabilities* out) { *out = NgxApi()->Look(); }
void __cdecl Sizes(Size out, uint32_t quality, Range* range) { *range = NgxApi()->Sizes(out, quality); }
uint32_t __cdecl Create(ID3D12GraphicsCommandList* list, const Feature* feature, void** handle) { return NgxApi()->Create(list, *feature, handle); }
uint32_t __cdecl Evaluate(ID3D12GraphicsCommandList* list, void* handle, const Frame* frame) { return NgxApi()->Evaluate(list, handle, *frame); }
uint32_t __cdecl ReleaseFeature(void* handle) { return NgxApi()->Release(handle); }
uint64_t __cdecl Memory() { return NgxApi()->Memory(); }
void __cdecl Stop(ID3D12Device* device) { NgxApi()->Stop(device); }

constexpr AddonTable kTable{kAddonVersion, sizeof(AddonTable), &SetLog, &Ask, &Start, &Look, &Sizes, &Create, &Evaluate, &ReleaseFeature, &Memory, &Stop};

}  // namespace
}  // namespace rv::upscale::dlss

extern "C" __declspec(dllexport) const rv::upscale::dlss::AddonTable* __cdecl rubiconvr_dlss_table(uint32_t version) {
    return version == rv::upscale::dlss::kAddonVersion ? &rv::upscale::dlss::kTable : nullptr;
}
