// The VR UI split's own D3D12 hooks (ui/UiHooks.h). The hook pattern (inline, in the system's D3D12 runtime only,
// the method addresses from a list of our own) is render/NsProbe.cpp's.
#include "ui/UiHooks.h"

#include <windows.h>

#include <safetyhook.hpp>

#include <atomic>
#include <cstring>

#include "common/Log.h"
#include "probe/D3D12Slots.h"
#include "render/HookTarget.h"
#include "render/NsProbe.h"
#include "ui/UiSplit.h"

namespace rv::uihooks {
namespace {

bool ModuleName(const void* address, char* name, size_t size) {
    HMODULE m = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(address), &m) ||
        !m) {
        if (size) name[0] = '\0';
        return false;
    }
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(m, path, MAX_PATH);
    char narrow[MAX_PATH * 4]{};
    WideCharToMultiByte(CP_UTF8, 0, path, -1, narrow, sizeof(narrow), nullptr, nullptr);
    strncpy_s(name, size, hooktarget::BaseName(narrow), _TRUNCATE);
    return true;
}

bool InsideGameExe(const void* address) {
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!base) return false;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    return hooktarget::InsideImage(reinterpret_cast<uintptr_t>(address), base, nt->OptionalHeader.SizeOfImage);
}

template <typename Fn> struct Hook {
    SafetyHookInline hook;
    std::atomic<Fn> fn{nullptr};
};

template <typename Fn> Fn Orig(const Hook<Fn>& h) {
    Fn f = h.fn.load(std::memory_order_acquire);
    while (!f) {
        YieldProcessor();
        f = h.fn.load(std::memory_order_acquire);
    }
    return f;
}

template <typename Fn> bool Install(Hook<Fn>& h, void* target, void* detour, const char* what) {
    if (!target) {
        Log("ui: %s: no method address: not hooked", what);
        return false;
    }
    char name[MAX_PATH]{};
    const bool inModule = ModuleName(target, name, sizeof(name));
    if (InsideGameExe(target) || !inModule || !hooktarget::AllowedModule(name)) {
        Log("ui: %s at %p is in %s: NOT hooked (only the D3D12 runtime; never the game's exe)", what, target,
            inModule ? name : "no module");
        return false;
    }
    h.hook = safetyhook::create_inline(target, detour);
    if (!h.hook) {
        Log("ui: FAILED to hook %s at %p (%s)", what, target, name);
        return false;
    }
    h.fn.store(h.hook.original<Fn>(), std::memory_order_release);
    Log("ui: %s hooked at %p (%s)", what, target, name);
    return true;
}

using PFN_CreateDevice = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
using PFN_CreateRtv = void(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Resource*, const D3D12_RENDER_TARGET_VIEW_DESC*,
                                               D3D12_CPU_DESCRIPTOR_HANDLE);
using L = ID3D12GraphicsCommandList;
using PFN_SetRts = void(STDMETHODCALLTYPE*)(L*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, BOOL,
                                            const D3D12_CPU_DESCRIPTOR_HANDLE*);
using PFN_ClearRtv = void(STDMETHODCALLTYPE*)(L*, D3D12_CPU_DESCRIPTOR_HANDLE, const FLOAT[4], UINT,
                                              const D3D12_RECT*);

Hook<PFN_CreateDevice> g_hCreateDevice;
Hook<PFN_CreateRtv> g_hCreateRtv;
Hook<PFN_SetRts> g_hSetRts;
Hook<PFN_ClearRtv> g_hClearRtv;
std::atomic<bool> g_started{false};
std::atomic<bool> g_deviceHooked{false};

void STDMETHODCALLTYPE HkCreateRtv(ID3D12Device* self, ID3D12Resource* res, const D3D12_RENDER_TARGET_VIEW_DESC* desc,
                                   D3D12_CPU_DESCRIPTOR_HANDLE h) {
    Orig(g_hCreateRtv)(self, res, desc, h);
    uisplit::OnCreateRtv(res, desc, h);
}

void STDMETHODCALLTYPE HkSetRts(L* self, UINT n, const D3D12_CPU_DESCRIPTOR_HANDLE* rts, BOOL single,
                                const D3D12_CPU_DESCRIPTOR_HANDLE* dsv) {
    D3D12_CPU_DESCRIPTOR_HANDLE ours{};
    if (uisplit::RedirectTargets(n, rts, dsv, &ours)) {
        Orig(g_hSetRts)(self, 1, &ours, single, dsv);
        return;
    }
    Orig(g_hSetRts)(self, n, rts, single, dsv);
}

void STDMETHODCALLTYPE HkClearRtv(L* self, D3D12_CPU_DESCRIPTOR_HANDLE h, const FLOAT color[4], UINT rects,
                                  const D3D12_RECT* r) {
    Orig(g_hClearRtv)(self, h, color, rects, r);
    uisplit::OnClearRtv(self, h, color, rects);
}

void InstallDeviceHooks(ID3D12Device* device, const char* when) {
    if (!device || g_deviceHooked.exchange(true)) return;
    Log("ui: hooking the D3D12 device's and command lists' methods %s", when);
    void** vt = *reinterpret_cast<void***>(device);
    const auto& s = rv_d3d12_slots;
    Install(g_hCreateRtv, vt[s.deviceCreateRenderTargetView], reinterpret_cast<void*>(&HkCreateRtv),
            "Device::CreateRenderTargetView");
    ID3D12CommandAllocator* alloc = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc))) || !alloc ||
        FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc, nullptr, IID_PPV_ARGS(&list))) ||
        !list) {
        Log("ui: could not make a command list to find its methods: the UI split is off");
        if (alloc) alloc->Release();
        return;
    }
    // Every command list of the runtime shares these methods; the hooks are inline in its code.
    void** lvt = *reinterpret_cast<void***>(list);
    Install(g_hSetRts, lvt[s.listOMSetRenderTargets], reinterpret_cast<void*>(&HkSetRts), "List::OMSetRenderTargets");
    Install(g_hClearRtv, lvt[s.listClearRenderTargetView], reinterpret_cast<void*>(&HkClearRtv),
            "List::ClearRenderTargetView");
    list->Close();
    list->Release();
    alloc->Release();
}

HRESULT WINAPI HkCreateDevice(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID riid, void** out) {
    const HRESULT hr = Orig(g_hCreateDevice)(adapter, level, riid, out);
    if (SUCCEEDED(hr) && out && *out) {
        ID3D12Device* device = nullptr;
        if (SUCCEEDED(static_cast<IUnknown*>(*out)->QueryInterface(IID_PPV_ARGS(&device))) && device) {
            InstallDeviceHooks(device, "at the game's D3D12CreateDevice");
            device->Release();
        }
    }
    return hr;
}

}  // namespace

void Start() {
    if (!uisplit::Enabled() || g_started.exchange(true)) return;
    if (nsprobe::Enabled()) {
        Log("ui: the native-stereo probe is on and owns the D3D12 list hooks: the UI split is not hooked here (the "
            "native-stereo merge calls it from the probe's hooks, docs/VR-UI.md 5)");
        g_started.store(false);
        return;
    }
    HMODULE d3d12 = LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    void* create = d3d12 ? reinterpret_cast<void*>(GetProcAddress(d3d12, "D3D12CreateDevice")) : nullptr;
    Install(g_hCreateDevice, create, reinterpret_cast<void*>(&HkCreateDevice), "D3D12CreateDevice");
}

bool Installed() { return g_deviceHooked.load(); }

void OnSwapchain(ID3D12Device* device) {
    if (!g_started.load() || g_deviceHooked.load()) return;
    InstallDeviceHooks(device, "LATE, at the swap chain (render targets made earlier are not known)");
}

}  // namespace rv::uihooks
