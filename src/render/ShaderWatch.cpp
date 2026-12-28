// Pipelines made while the game plays: see render/ShaderWatch.h. Written for this mod.
#include "render/ShaderWatch.h"

#include <windows.h>
#include <d3d12.h>

#include <atomic>
#include <string>

#include <safetyhook.hpp>

#include "common/Log.h"
#include "effect/PipelineBook.h"
#include "platform/WindowsModule.h"
#include "probe/D3D12Slots.h"
#include "render/FramePace.h"
#include "render/HookTarget.h"
#include "render/LongFrameLive.h"

namespace rv::shaderwatch {
namespace {

template <typename Fn> struct Hook {
    SafetyHookInline hook;
    std::atomic<Fn> fn{nullptr};
    // The game may call while the hook is being made: until the original is known.
    Fn Original() const {
        Fn f = fn.load(std::memory_order_acquire);
        while (!f) {
            YieldProcessor();
            f = fn.load(std::memory_order_acquire);
        }
        return f;
    }
};

using PFN_Graphics = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_GRAPHICS_PIPELINE_STATE_DESC*, REFIID, void**);
using PFN_Compute = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_COMPUTE_PIPELINE_STATE_DESC*, REFIID, void**);
using PFN_Stream = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device2*, const D3D12_PIPELINE_STATE_STREAM_DESC*, REFIID, void**);
Hook<PFN_Graphics> g_graphics;
Hook<PFN_Compute> g_compute;
Hook<PFN_Stream> g_stream;

// One of these may call another: the outermost counts.
thread_local int t_depth = 0;
struct Timed {
    int64_t from = 0;
    Timed() {
        if (++t_depth == 1 && longframe::On()) from = longframe::live::Ticks();
    }
    ~Timed() {
        --t_depth;
        if (from) longframe::ShaderMade(longframe::live::Ticks() - from);
    }
};

HRESULT STDMETHODCALLTYPE HkGraphics(ID3D12Device* self, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc, REFIID riid, void** out) {
    const auto call = g_graphics.Original();
    HRESULT hr;
    {
        const Timed timed;
        hr = call(self, desc, riid, out);
    }
    if (SUCCEEDED(hr) && out) effect::book::Made(desc, *out);  // the sword's effect (off: one load)
    return hr;
}
HRESULT STDMETHODCALLTYPE HkCompute(ID3D12Device* self, const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc, REFIID riid, void** out) {
    const auto call = g_compute.Original();
    HRESULT hr;
    {
        const Timed timed;
        hr = call(self, desc, riid, out);
    }
    if (SUCCEEDED(hr) && out) effect::book::Made(desc, *out);
    return hr;
}
HRESULT STDMETHODCALLTYPE HkStream(ID3D12Device2* self, const D3D12_PIPELINE_STATE_STREAM_DESC* desc, REFIID riid, void** out) {
    const auto call = g_stream.Original();
    HRESULT hr;
    {
        const Timed timed;
        hr = call(self, desc, riid, out);
    }
    if (SUCCEEDED(hr) && out) effect::book::Made(desc, *out);
    return hr;
}

// Pipelines out of a library the game kept on disk (ID3D12PipelineLibrary): only for the sword's effect, which has to know them
// too. The library's own methods are hooked when the game makes its first one.
using PFN_Library = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device1*, const void*, SIZE_T, REFIID, void**);
using PFN_LoadGraphics = HRESULT(STDMETHODCALLTYPE*)(ID3D12PipelineLibrary*, LPCWSTR, const D3D12_GRAPHICS_PIPELINE_STATE_DESC*, REFIID, void**);
using PFN_LoadCompute = HRESULT(STDMETHODCALLTYPE*)(ID3D12PipelineLibrary*, LPCWSTR, const D3D12_COMPUTE_PIPELINE_STATE_DESC*, REFIID, void**);
using PFN_LoadStream = HRESULT(STDMETHODCALLTYPE*)(ID3D12PipelineLibrary1*, LPCWSTR, const D3D12_PIPELINE_STATE_STREAM_DESC*, REFIID, void**);
Hook<PFN_Library> g_library;
Hook<PFN_LoadGraphics> g_loadGraphics;
Hook<PFN_LoadCompute> g_loadCompute;
Hook<PFN_LoadStream> g_loadStream;

template <typename Fn> bool Put(Hook<Fn>& h, void* target, Fn detour, const char* what);

HRESULT STDMETHODCALLTYPE HkLoadGraphics(ID3D12PipelineLibrary* self, LPCWSTR name, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc, REFIID riid, void** out) {
    const HRESULT hr = g_loadGraphics.Original()(self, name, desc, riid, out);
    if (SUCCEEDED(hr) && out) effect::book::Made(desc, *out);
    return hr;
}
HRESULT STDMETHODCALLTYPE HkLoadCompute(ID3D12PipelineLibrary* self, LPCWSTR name, const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc, REFIID riid, void** out) {
    const HRESULT hr = g_loadCompute.Original()(self, name, desc, riid, out);
    if (SUCCEEDED(hr) && out) effect::book::Made(desc, *out);
    return hr;
}
HRESULT STDMETHODCALLTYPE HkLoadStream(ID3D12PipelineLibrary1* self, LPCWSTR name, const D3D12_PIPELINE_STATE_STREAM_DESC* desc, REFIID riid, void** out) {
    const HRESULT hr = g_loadStream.Original()(self, name, desc, riid, out);
    if (SUCCEEDED(hr) && out) effect::book::Made(desc, *out);
    return hr;
}
HRESULT STDMETHODCALLTYPE HkLibrary(ID3D12Device1* self, const void* blob, SIZE_T bytes, REFIID riid, void** out) {
    const HRESULT hr = g_library.Original()(self, blob, bytes, riid, out);
    static std::atomic<bool> once{false};
    if (FAILED(hr) || !out || !*out || once.exchange(true)) return hr;
    ID3D12PipelineLibrary* l = nullptr;
    if (SUCCEEDED(static_cast<IUnknown*>(*out)->QueryInterface(IID_PPV_ARGS(&l))) && l) {
        void** vt = *reinterpret_cast<void***>(l);
        Put(g_loadGraphics, vt[rv_d3d12_slots.libraryLoadGraphicsPipeline], &HkLoadGraphics, "PipelineLibrary::LoadGraphicsPipeline");
        Put(g_loadCompute, vt[rv_d3d12_slots.libraryLoadComputePipeline], &HkLoadCompute, "PipelineLibrary::LoadComputePipeline");
        l->Release();
    }
    ID3D12PipelineLibrary1* l1 = nullptr;
    if (SUCCEEDED(static_cast<IUnknown*>(*out)->QueryInterface(IID_PPV_ARGS(&l1))) && l1) {
        Put(g_loadStream, (*reinterpret_cast<void***>(l1))[rv_d3d12_slots.library1LoadPipeline], &HkLoadStream, "PipelineLibrary1::LoadPipeline");
        l1->Release();
    }
    Log("effect: the game keeps its pipelines in a library of %zu KB: what it loads from it is seen too", static_cast<size_t>(bytes) / 1024);
    return hr;
}

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) dir.resize(slash + 1);
    return dir;
}

// Only code of the D3D12 runtime (render/HookTarget.h).
bool Allowed(void* target, const char* what) {
    HMODULE module = nullptr;
    char path[MAX_PATH]{};
    if (target && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                     static_cast<LPCSTR>(target), &module) && module)
        GetModuleFileNameA(module, path, MAX_PATH);
    if (module && module != GetModuleHandleW(nullptr) && hooktarget::AllowedModule(hooktarget::BaseName(path), winmodule::FromWindows(target))) return true;
    Log("long: %s at %p is in %s: NOT hooked (only the D3D12 runtime; never the game's exe)", what, target,
        path[0] ? hooktarget::BaseName(path) : "no module");
    return false;
}

template <typename Fn> bool Put(Hook<Fn>& h, void* target, Fn detour, const char* what) {
    if (!Allowed(target, what)) return false;
    h.hook = safetyhook::create_inline(target, reinterpret_cast<void*>(detour));
    if (!h.hook) {
        Log("long: FAILED to hook %s at %p", what, target);
        return false;
    }
    h.fn.store(h.hook.template original<Fn>(), std::memory_order_release);
    return true;
}

}  // namespace

void Install(ID3D12Device* device) {
    static std::atomic<bool> once{false};
    if (!device || once.exchange(true)) return;
    const bool counted = pace::LongFramesWanted(ExeDir()), wanted = effect::book::Wanted();
    if (!counted && !wanted) return;
    void** vt = *reinterpret_cast<void***>(device);
    const auto& s = rv_d3d12_slots;
    void* const graphics = vt[s.deviceCreateGraphicsPipelineState];
    void* const compute = vt[s.deviceCreateComputePipelineState];
    int n = Put(g_graphics, graphics, &HkGraphics, "Device::CreateGraphicsPipelineState") ? 1 : 0;
    if (compute != graphics && Put(g_compute, compute, &HkCompute, "Device::CreateComputePipelineState")) ++n;
    ID3D12Device2* d2 = nullptr;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&d2))) && d2) {
        void* const stream = (*reinterpret_cast<void***>(d2))[s.device2CreatePipelineState];
        if (stream != graphics && stream != compute && Put(g_stream, stream, &HkStream, "Device2::CreatePipelineState")) ++n;
        d2->Release();
    }
    if (wanted) {
        ID3D12Device1* d1 = nullptr;
        bool library = false;
        if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&d1))) && d1) {
            library = Put(g_library, (*reinterpret_cast<void***>(d1))[s.device1CreatePipelineLibrary], &HkLibrary, "Device1::CreatePipelineLibrary");
            d1->Release();
        }
        Log("effect: the game's pipelines are noted as they are made (%d of 3 ways, a library %s)", n, library ? "too" : "NOT");
    }
    if (!counted) return;
    if (n) longframe::ShadersCounted();
    Log("long: `long` is in rubiconvr_pace.txt: %d of 3 ways to make a pipeline are counted", n);
}

}  // namespace rv::shaderwatch
