// Pipelines made while the game plays: see render/ShaderWatch.h. Written for this mod.
#include "render/ShaderWatch.h"

#include <windows.h>
#include <d3d12.h>

#include <atomic>
#include <string>

#include <safetyhook.hpp>

#include "common/Log.h"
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
    const Timed timed;
    return call(self, desc, riid, out);
}
HRESULT STDMETHODCALLTYPE HkCompute(ID3D12Device* self, const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc, REFIID riid, void** out) {
    const auto call = g_compute.Original();
    const Timed timed;
    return call(self, desc, riid, out);
}
HRESULT STDMETHODCALLTYPE HkStream(ID3D12Device2* self, const D3D12_PIPELINE_STATE_STREAM_DESC* desc, REFIID riid, void** out) {
    const auto call = g_stream.Original();
    const Timed timed;
    return call(self, desc, riid, out);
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
    if (module && module != GetModuleHandleW(nullptr) && hooktarget::AllowedModule(hooktarget::BaseName(path))) return true;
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
    if (!device || once.exchange(true) || !pace::LongFramesWanted(ExeDir())) return;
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
    if (n) longframe::ShadersCounted();
    Log("long: `long` is in rubiconvr_pace.txt: %d of 3 ways to make a pipeline are counted", n);
}

}  // namespace rv::shaderwatch
