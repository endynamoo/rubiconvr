// The VR UI split's D3D12 hooks (ui/UiHooks.h): its own, or (native stereo) the list mirror's detours calling it.
// The hook pattern (inline, in the system's D3D12 runtime only, the method addresses from a list of our own) is
// render/NsProbe.cpp's.
#include "ui/UiHooks.h"

#include <windows.h>

#include <safetyhook.hpp>

#include <atomic>
#include <cstdint>
#include <cstring>

#include "common/Log.h"
#include "platform/RealDevice.h"
#include "platform/WindowsModule.h"
#include "probe/D3D12Slots.h"
#include "render/HookTarget.h"
#include "render/ListMirror.h"
#include "render/NsProbe.h"
#include "render/NsReplay.h"
#include "ui/UiPass.h"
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
    if (InsideGameExe(target) || !inModule || !hooktarget::AllowedModule(name, winmodule::FromWindows(target))) {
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
using PFN_Draw = void(STDMETHODCALLTYPE*)(L*, UINT, UINT, UINT, UINT);
using PFN_DrawIndexed = void(STDMETHODCALLTYPE*)(L*, UINT, UINT, UINT, INT, UINT);

Hook<PFN_CreateDevice> g_hCreateDevice;
Hook<PFN_CreateRtv> g_hCreateRtv;
Hook<PFN_SetRts> g_hSetRts;
Hook<PFN_ClearRtv> g_hClearRtv;
Hook<PFN_Draw> g_hDraw;
Hook<PFN_DrawIndexed> g_hDrawIndexed;
std::atomic<bool> g_started{false};
std::atomic<bool> g_deviceHooked{false};
std::atomic<bool> g_viaMirror{false};
ui::HookPlan g_plan;  // set once in Start, before any hook

void STDMETHODCALLTYPE HkCreateRtv(ID3D12Device* self, ID3D12Resource* res, const D3D12_RENDER_TARGET_VIEW_DESC* desc,
                                   D3D12_CPU_DESCRIPTOR_HANDLE h) {
    Orig(g_hCreateRtv)(self, res, desc, h);
    uisplit::OnCreateRtv(res, desc, h);
}

void STDMETHODCALLTYPE HkSetRts(L* self, UINT n, const D3D12_CPU_DESCRIPTOR_HANDLE* rts, BOOL single,
                                const D3D12_CPU_DESCRIPTOR_HANDLE* dsv) {
    D3D12_CPU_DESCRIPTOR_HANDLE ours{};
    if (uisplit::RedirectTargets(self, n, rts, single != FALSE, dsv, &ours)) {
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

void STDMETHODCALLTYPE HkDraw(L* self, UINT vertices, UINT instances, UINT firstVertex, UINT firstInstance) {
    uisplit::OnDraw(self);
    Orig(g_hDraw)(self, vertices, instances, firstVertex, firstInstance);
}

void STDMETHODCALLTYPE HkDrawIndexed(L* self, UINT indices, UINT instances, UINT firstIndex, INT baseVertex,
                                     UINT firstInstance) {
    uisplit::OnDraw(self);
    Orig(g_hDrawIndexed)(self, indices, instances, firstIndex, baseVertex, firstInstance);
}

// ---- Native stereo: the same entry points from the list mirror's detours (render/ListMirror.h SetTargetHooks) ----
// The mirror's file speaks D3D12's C interface and keeps D3D12 types out of its header: the descriptors come as
// integers and the list as the game's ID3D12GraphicsCommandList*. The mirror calls these before it records the bind
// (and after the clear), so the game's list and its mirror get the same targets.

bool MirrorRedirect(void* gameList, unsigned n, const uint64_t* rtvs, bool range, uint64_t dsv, uint64_t* out) {
    static_assert(sizeof(D3D12_CPU_DESCRIPTOR_HANDLE) == sizeof(uint64_t), "a descriptor handle is one integer");
    const D3D12_CPU_DESCRIPTOR_HANDLE ds{static_cast<SIZE_T>(dsv)};
    D3D12_CPU_DESCRIPTOR_HANDLE ours{};
    if (!uisplit::RedirectTargets(gameList, n, reinterpret_cast<const D3D12_CPU_DESCRIPTOR_HANDLE*>(rtvs), range,
                                  dsv ? &ds : nullptr, &ours) ||
        !ours.ptr)
        return false;
    *out = static_cast<uint64_t>(ours.ptr);
    return true;
}

void MirrorDrawn(void* gameList) { uisplit::OnDraw(gameList); }

void MirrorCleared(void* gameList, uint64_t rtv, const float* color, unsigned rects) {
    uisplit::OnClearRtv(static_cast<ID3D12GraphicsCommandList*>(gameList), {static_cast<SIZE_T>(rtv)}, color, rects);
}

void InstallDeviceHooks(ID3D12Device* device, const char* when) {
    if (!device || g_deviceHooked.exchange(true)) return;
    Log("ui: hooking %s %s", g_plan.ownDevice ? "the D3D12 device's and command lists' methods"
                                              : "the command lists' methods (over the probe's)", when);
    void** vt = *reinterpret_cast<void***>(device);
    const auto& s = rv_d3d12_slots;
    if (g_plan.ownDevice) {
        Install(g_hCreateRtv, vt[s.deviceCreateRenderTargetView], reinterpret_cast<void*>(&HkCreateRtv),
                "Device::CreateRenderTargetView");
    }
    if (!g_plan.ownLists) return;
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
    // Which candidate is drawn into (ui/UiJudge.h): the scene's image at the title is cleared as the UI's is, and
    // nothing draws into it.
    Install(g_hDraw, lvt[s.listDrawInstanced], reinterpret_cast<void*>(&HkDraw), "List::DrawInstanced");
    Install(g_hDrawIndexed, lvt[s.listDrawIndexedInstanced], reinterpret_cast<void*>(&HkDrawIndexed),
            "List::DrawIndexedInstanced");
    list->Close();
    list->Release();
    alloc->Release();
}

HRESULT WINAPI HkCreateDevice(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID riid, void** out) {
    const HRESULT hr = Orig(g_hCreateDevice)(adapter, level, riid, out);
    if (SUCCEEDED(hr) && out && *out) {
        ID3D12Device* device = nullptr;
        if (SUCCEEDED(static_cast<IUnknown*>(*out)->QueryInterface(IID_PPV_ARGS(&device))) && device) {
            // Beside ReShade this is its wrapper; the hooks belong on the runtime's own device below it.
            ID3D12Device* real = nullptr;
            if (SUCCEEDED(realdevice::Below(device, &real)) && real) {
                InstallDeviceHooks(real, real == device ? "at the game's D3D12CreateDevice" : "at the game's D3D12CreateDevice, below another mod's wrapper");
                real->Release();
            }
            device->Release();
        }
    }
    return hr;
}

}  // namespace

void Start() {
    if (!uisplit::Enabled() || g_started.load()) return;
    g_plan = ui::PlanHooks(nsprobe::Enabled(), nsreplay::Armed());
    if (g_plan.viaMirror) {
        // Native stereo: the mirror's detours are the outermost on the two list methods; ours would sit over them
        // and the mirror would record the game's own target. The descriptors come from the probe's detour.
        listmirror::SetTargetHooks(&MirrorRedirect, &MirrorCleared, &MirrorDrawn);
        g_viaMirror.store(true);
        g_started.store(true);
        Log("ui: native stereo is on: the UI split runs inside the list mirror's OMSetRenderTargets and "
            "ClearRenderTargetView detours, before each command is mirrored, so the right eye's replay draws the HUD "
            "into our texture too and both eyes' images are UI-free (docs/VR-UI.md 5)");
        return;
    }
    if (!g_plan.ownDevice) {
        Log("ui: the native-stereo probe is on: the UI split's list hooks go over the probe's (outermost); the "
            "render targets' descriptors come from the probe's detour");
    }
    HMODULE d3d12 = winmodule::Load(L"d3d12.dll");
    void* create = d3d12 ? reinterpret_cast<void*>(GetProcAddress(d3d12, "D3D12CreateDevice")) : nullptr;
    // Installed after the probe's (nsprobe::Start runs first): ours is the outer detour, so the device's hooks (and
    // with them the list hooks) are put in after the probe's.
    Install(g_hCreateDevice, create, reinterpret_cast<void*>(&HkCreateDevice), "D3D12CreateDevice");
    g_started.store(true);
}

bool Installed() {
    if (g_viaMirror.load()) return listmirror::TargetHooksInstalled();
    return g_deviceHooked.load();
}

void OnSwapchain(ID3D12Device* device) {
    if (!g_started.load()) return;
    if (g_viaMirror.load()) {
        // The probe hooks the mirror at its device hooks (at D3D12CreateDevice, or late just before this call).
        static std::atomic<bool> told{false};
        if (!told.exchange(true)) {
            if (listmirror::TargetHooksInstalled()) {
                Log("ui: the list mirror's OMSetRenderTargets and ClearRenderTargetView detours are in: the UI split "
                    "rides on them");
            } else {
                Log("ui: the list mirror's OMSetRenderTargets / ClearRenderTargetView are NOT hooked: the UI split "
                    "cannot run (the game's HUD stays in the eye images; the per-second ui line shows 0 binds)");
            }
        }
        return;
    }
    if (g_deviceHooked.load()) return;
    InstallDeviceHooks(device, "LATE, at the swap chain (render targets made earlier are not known)");
}

}  // namespace rv::uihooks
