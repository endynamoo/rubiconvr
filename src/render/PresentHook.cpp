// Adapted from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
// src/platform/Probe.cpp at commit 088f0ed6b: InstallFactoryVtable, HookCreateSwapChain,
// HookCreateSwapChainForHwnd/ForComposition, RememberPresentQueue, InstallSwapchainHooks,
// HookPresent/HookPresent1 with the recursion guard and WaitForTrampoline. Left out: Genkō's device,
// command-list and resource probes, its resolution override, Streamline's proxy queues (AC6 has no
// DLSS) and every game-specific call.
//
// What AC6 does (the owner's earlier AC6 VR project's logs, same exe 1.9.0.0; prior-work's
// docs/PRIOR-WORK.md): it makes its swap chain with the legacy IDXGIFactory::CreateSwapChain (slot
// 10; its first argument is the command queue), 3 buffers, R8G8B8A8_UNORM (28), flip-discard. The
// other two creation calls are hooked as well, in case a patch changes that.
#include "render/PresentHook.h"

#include <windows.h>
#include <dxgi1_6.h>

#include <atomic>

#include <safetyhook.hpp>

#include "body/DrawHide.h"
#include "body/HeadXf.h"
#include "common/Crumb.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "effect/SwordEffect.h"
#include "body/Vrik.h"
#include "platform/CrumbLive.h"
#include "platform/RealDevice.h"
#include "platform/WindowsModule.h"
#include "render/CamWrite.h"
#include "render/FrameCopy.h"
#include "render/FramePace.h"
#include "render/HookTarget.h"
#include "render/LongFrameLive.h"
#include "render/NsProbe.h"
#include "render/NsReplay.h"
#include "render/Palette.h"
#include "wreck/EnemyMesh.h"
#include "render/RenderSize.h"
#include "render/VTable.h"
#include "spectator/Spectator.h"
#include "ui/IconSwap.h"
#include "ui/UiHooks.h"
#include "ui/UiSplit.h"
#include "xr/GameEyeSource.h"

namespace rv::presenthook {
namespace {

using PFN_CreateSwapChain = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*,
                                                         IDXGISwapChain**);
using PFN_CreateSwapChainForHwnd = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND,
                                                                const DXGI_SWAP_CHAIN_DESC1*,
                                                                const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*,
                                                                IDXGIOutput*, IDXGISwapChain1**);
using PFN_CreateSwapChainForComposition = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*,
                                                                       const DXGI_SWAP_CHAIN_DESC1*, IDXGIOutput*,
                                                                       IDXGISwapChain1**);
using PFN_Present = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using PFN_Present1 = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using PFN_ResizeBuffers = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using PFN_ResizeBuffers1 = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT,
                                                        const UINT*, IUnknown* const*);

PFN_CreateSwapChain g_createSwapChain = nullptr;
PFN_CreateSwapChainForHwnd g_createSwapChainForHwnd = nullptr;
PFN_CreateSwapChainForComposition g_createSwapChainForComposition = nullptr;

VTablePatch g_factoryCreatePatch;       // IDXGIFactory::CreateSwapChain (10)
VTablePatch g_factoryHwndPatch;         // IDXGIFactory2::CreateSwapChainForHwnd (15)
VTablePatch g_factoryCompositionPatch;  // IDXGIFactory2::CreateSwapChainForComposition (24)
SafetyHookInline g_presentHook;         // IDXGISwapChain::Present (vtable 8), inline in dxgi.dll
SafetyHookInline g_present1Hook;        // IDXGISwapChain1::Present1 (vtable 22)
SafetyHookInline g_resizeHook;          // IDXGISwapChain::ResizeBuffers (vtable 13)
SafetyHookInline g_resize1Hook;         // IDXGISwapChain3::ResizeBuffers1 (vtable 39)
// Trampolines, published right after each hook is made: a thread that enters a detour first
// waits for them.
std::atomic<PFN_Present> g_present{nullptr};
std::atomic<PFN_Present1> g_present1{nullptr};
std::atomic<PFN_ResizeBuffers> g_resize{nullptr};
std::atomic<PFN_ResizeBuffers1> g_resize1{nullptr};

std::atomic<bool> g_swapchainHooked{false};
std::atomic<ID3D12CommandQueue*> g_queue{nullptr};
std::atomic<ID3D12Device*> g_device{nullptr};
// The window the game's swap chain presents to, and whether it was made windowed (the background
// focus, platform/BackgroundFocus.h).
std::atomic<HWND> g_window{nullptr};
std::atomic<bool> g_windowed{true};
thread_local int t_presentDepth = 0;

// ---- The Arxan guard (HookTarget.h) ------------------------------------------------------------

// The module `address` is in, its file name into `name` (UTF-8). False when in no module.
bool ModuleOf(const void* address, char* name, size_t size, HMODULE* module) {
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
    if (module) *module = m;
    return true;
}

// The game's own image (its PE header's SizeOfImage).
bool InsideGameExe(const void* address) {
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!base) return false;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    return hooktarget::InsideImage(reinterpret_cast<uintptr_t>(address), base, nt->OptionalHeader.SizeOfImage);
}

// Every hook target passes here first: refused (and logged) unless it is in an allowed system DLL
// (HookTarget.h) and not in the game's executable.
bool TargetAllowed(const void* address, const char* what) {
    char name[MAX_PATH]{};
    const bool inModule = ModuleOf(address, name, sizeof(name), nullptr);
    if (InsideGameExe(address) || !inModule || !hooktarget::AllowedModule(name, winmodule::FromWindows(address))) {
        Log("hooks: %s at %p is in %s: NOT hooked (only dxgi.dll and the D3D12 runtime are hooked; never the game's exe)", what, address,
            inModule ? name : "no module");
        return false;
    }
    return true;
}

// ---- Present -----------------------------------------------------------------------------------

// Present is hooked INLINE on the DXGI function, never through the vtable (Genkō): the Steam
// overlay inline-hooks whatever it finds in vtable slot 8 at each swap chain's creation; a detour
// in the slot made it hook ours and recurse until the stack overflowed.
constexpr int kMaxPresentDepth = 16;

struct PresentScope {
    PresentScope() { ++t_presentDepth; }
    ~PresentScope() { --t_presentDepth; }
};

bool PresentRecursing() {
    if (t_presentDepth <= kMaxPresentDepth) return false;
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true)) {
        Log("present: RECURSION depth=%d - another hook chains back into ours; frame dropped", t_presentDepth);
    }
    return true;
}

template <typename T> T WaitForTrampoline(const std::atomic<T>& slot) {
    T call = slot.load(std::memory_order_acquire);
    while (!call) {
        YieldProcessor();
        call = slot.load(std::memory_order_acquire);
    }
    return call;
}

// Before the game's Present: the back buffer about to be shown, copied for the headset. Nested
// calls are the same frame, and a TEST present shows nothing.
void OnPresent(IDXGISwapChain* self, UINT flags) {
    if (t_presentDepth != 1 || (flags & DXGI_PRESENT_TEST)) return;
    longframe::FrameStart();  // `long` in rubiconvr_pace.txt: which part of a long frame was late (off: one load each)
    exiting::OnPresent(GetTickCount64());  // a game still presenting is not closing (common/Exiting.h)
    crumb::FrameNow();                     // where a frame stands, for the crash report (common/Crumb.h): stores only
    framecopy::NotePresent();
    nsprobe::OnPresent();  // M2 P1: the native-stereo probe's burst clock (off: returns at once)
    crumb::At(crumb::Place::Camera);
    camwrite::OnPresent();  // M2 P2: the camera write's frame clock and its Present write (off: returns)
    crumb::At(crumb::Place::Body);
    vrik::OnPresent();  // M3, the VRIK body's `present` hook point (off: returns at once)
    rendersize::OnPresent();  // the render size's 30 s summary (off: returns)
    drawhide::OnPresent();    // the head's draws: the next frame's looks (one store)
    palette::OnPresent();     // the AC's bone palettes: the frame ends, before its lists run again (off: returns)
    effect::OnPresent();      // the sword's own effect (off: one load)
    wreck::OnPresent();       // the enemies' draws (off: one load)
    headxf::OnPresent();      // the head's transform from the draws (off: one load)
    static std::atomic<bool> firstLogged{false};
    if (!firstLogged.exchange(true)) Log("present: the game's first frame");
    const bool screen = framecopy::Wanted();
    const bool eyes = stereo::gameeyes::Wanted();  // M2 P3: alternate-eye rendering (off: false)
    const bool native = nsreplay::Armed();         // native stereo: the frame's lists again, for the right eye
    // The VR UI's split (ui/UiSplit.h; off without rubiconvr_vr_ui.txt) needs the output's size and the queue
    // even while the screen's copies are off.
    const bool ui = uisplit::Enabled();
    if (!screen && !eyes && !native && !ui) return;
    ID3D12CommandQueue* queue = g_queue.load(std::memory_order_acquire);
    if (!queue) return;
    crumb::At(crumb::Place::Screen);
    // Flip-model swap chains rotate their buffers: the current index is the one being presented.
    IDXGISwapChain3* swapchain3 = nullptr;
    if (FAILED(self->QueryInterface(IID_PPV_ARGS(&swapchain3))) || !swapchain3) return;
    const UINT index = swapchain3->GetCurrentBackBufferIndex();
    swapchain3->Release();
    ID3D12Resource* buffer = nullptr;
    if (SUCCEEDED(self->GetBuffer(index, IID_PPV_ARGS(&buffer))) && buffer) {
        // The VR UI's image first (docs/VR-UI.md 5): our UI texture is copied out on this queue BEFORE native
        // stereo's replay is queued, so the copy holds the game's own UI pass. The replay's UI lists then draw the
        // same UI into our texture again, after the copy: nothing reads that before the game's next frame clears
        // it, so it is harmless (and the eyes' images never get the UI: both lists were redirected).
        // The camera the mod wrote for this image, if it did: the split's safety net compares it with the picture.
        if (ui) {
            const stereo::aer::Tag tag = native ? camwrite::TagCurrentPresent() : stereo::aer::Tag{};
            const stereo::Fov& f = tag.view.fov;
            const uisplit::Camera camera{tag.world, ui::TangentsOf(f.angleLeft, f.angleRight, f.angleUp, f.angleDown)};
            crumb::At(crumb::Place::Hud);
            uisplit::OnPresent(buffer, queue, tag.native ? &camera : nullptr);
        }
        // The VR controllers' buttons in the game's own pictures (ui/IconSwap.h; off: one load).
        icons::OnPresent(buffer, queue);
        spectator::FrameBegins(queue);  // the window as the pilot sees it (off: one load)
        // Native stereo: it copies the left eye's image, replays the frame for the right eye (the back buffer
        // then holds the right eye's picture) and copies that.
        if (native) crumb::At(crumb::Place::RightEye);
        const bool nativeEyes = native && nsreplay::OnPresent(buffer, queue);
        crumb::At(crumb::Place::Copy);
        if (screen) framecopy::Submit(buffer, queue, nativeEyes ? nsreplay::GuardFrame() : 0);
        // The eye this image was drawn for, from the camera write's own record (xr/AerTag.h).
        if (eyes && !nativeEyes) stereo::gameeyes::Submit(buffer, queue, camwrite::TagCurrentPresent());
        // Last of all: every image for the headset is copied out, and nobody reads the window's picture any more.
        spectator::OnPresent(buffer, queue, nativeEyes ? nsreplay::GuardFrame() : 0);
        buffer->Release();
    }
}

HRESULT STDMETHODCALLTYPE HookPresent(IDXGISwapChain* self, UINT sync, UINT flags) {
    const auto call = WaitForTrampoline(g_present);
    PresentScope scope;
    if (PresentRecursing()) return S_OK;
    OnPresent(self, flags);
    // Frame pacing (render/FramePace.h, pace/PaceMath.h): one game frame for each headset frame. A frame is one
    // outermost Present that shows something; the hold comes after the game's own Present returned.
    const bool frame = t_presentDepth == 1 && !(flags & DXGI_PRESENT_TEST);
    if (frame) pace::FrameQueued(g_queue.load(std::memory_order_acquire));
    if (frame) longframe::Stamp(longframe::kOurs);
    if (frame) crumb::At(crumb::Place::GamePresent);
    const HRESULT hr = call(self, sync, flags);
    if (frame) crumb::At(crumb::Place::Pace);
    if (frame) longframe::Stamp(longframe::kPresent);
    if (frame) pace::HoldAfterPresent();
    if (frame) longframe::Stamp(longframe::kReleased);
    if (frame) crumb::At(crumb::Place::Game);
    return hr;
}

HRESULT STDMETHODCALLTYPE HookPresent1(IDXGISwapChain1* self, UINT sync, UINT flags,
                                       const DXGI_PRESENT_PARAMETERS* params) {
    const auto call = WaitForTrampoline(g_present1);
    PresentScope scope;
    if (PresentRecursing()) return S_OK;
    OnPresent(self, flags);
    const bool frame = t_presentDepth == 1 && !(flags & DXGI_PRESENT_TEST);
    if (frame) pace::FrameQueued(g_queue.load(std::memory_order_acquire));
    if (frame) longframe::Stamp(longframe::kOurs);
    if (frame) crumb::At(crumb::Place::GamePresent);
    const HRESULT hr = call(self, sync, flags, params);
    if (frame) crumb::At(crumb::Place::Pace);
    if (frame) longframe::Stamp(longframe::kPresent);
    if (frame) pace::HoldAfterPresent();
    if (frame) longframe::Stamp(longframe::kReleased);
    if (frame) crumb::At(crumb::Place::Game);
    return hr;
}

// The game's buffers go: the copies already queued on its queue are let finish first (the owner's
// earlier AC6 project drained its queues here). The XR queue only reads the mod's own slot
// textures, never the game's buffers, so it needs no wait. A resize is rare (a settings change).
void BeforeResize(UINT width, UINT height) {
    // The UI split's drain always runs: it also forgets the output's size (the UI target is learned again).
    const bool uiDrained = uisplit::Drain(500);
    const bool drained =
        framecopy::Drain(500) && stereo::gameeyes::Drain(500) && nsreplay::Drain(500) && spectator::Drain(500) && uiDrained;
    Log("present: the game resizes its swap chain to %ux%u%s", width, height,
        drained ? "" : " (the mod's last copy had not finished after 500 ms)");
}

// The buffers' size now (for the render size's log).
void MadeSize(IDXGISwapChain* swapchain, UINT* width, UINT* height) {
    DXGI_SWAP_CHAIN_DESC made{};
    *width = *height = 0;
    if (swapchain && SUCCEEDED(swapchain->GetDesc(&made))) {
        *width = made.BufferDesc.Width;
        *height = made.BufferDesc.Height;
    }
}

HRESULT STDMETHODCALLTYPE HookResizeBuffers(IDXGISwapChain* self, UINT count, UINT width, UINT height,
                                            DXGI_FORMAT format, UINT flags) {
    const auto call = WaitForTrampoline(g_resize);
    BeforeResize(width, height);
    UINT w = width, h = height;
    rendersize::SwapchainOverride(&w, &h);  // only with "swapchain" in rubiconvr_render_size.txt
    const HRESULT hr = call(self, count, w, h, format, flags);
    if (rendersize::Enabled()) {
        UINT mw = 0, mh = 0;
        MadeSize(self, &mw, &mh);
        rendersize::NoteSwapchain("ResizeBuffers", width, height, w, h, mw, mh);
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE HookResizeBuffers1(IDXGISwapChain3* self, UINT count, UINT width, UINT height,
                                             DXGI_FORMAT format, UINT flags, const UINT* nodeMasks,
                                             IUnknown* const* queues) {
    const auto call = WaitForTrampoline(g_resize1);
    BeforeResize(width, height);
    UINT w = width, h = height;
    rendersize::SwapchainOverride(&w, &h);
    const HRESULT hr = call(self, count, w, h, format, flags, nodeMasks, queues);
    if (rendersize::Enabled()) {
        UINT mw = 0, mh = 0;
        MadeSize(self, &mw, &mh);
        rendersize::NoteSwapchain("ResizeBuffers1", width, height, w, h, mw, mh);
    }
    return hr;
}

template <typename Fn>
void HookInline(SafetyHookInline& hook, std::atomic<Fn>& trampoline, void* target, void* detour, const char* what) {
    if (!TargetAllowed(target, what)) return;
    hook = safetyhook::create_inline(target, detour);
    if (hook) {
        trampoline.store(hook.original<Fn>(), std::memory_order_release);
        Log("hooks: %s inline-hooked at %p (dxgi.dll)", what, target);
    } else {
        Log("hooks: FAILED to hook %s at %p", what, target);
    }
}

// Every DXGI swap chain shares one implementation: hooked once, from the game's own swap chain (no
// probe swap chain is ever made).
void InstallSwapchainHooks(IDXGISwapChain* swapchain) {
    if (!swapchain || g_swapchainHooked.exchange(true)) return;
    void** vtable = *reinterpret_cast<void***>(swapchain);
    HookInline(g_presentHook, g_present, vtable[8], reinterpret_cast<void*>(&HookPresent), "Present");
    HookInline(g_resizeHook, g_resize, vtable[13], reinterpret_cast<void*>(&HookResizeBuffers), "ResizeBuffers");
    IDXGISwapChain1* swapchain1 = nullptr;
    if (SUCCEEDED(swapchain->QueryInterface(IID_PPV_ARGS(&swapchain1))) && swapchain1) {
        void* target = (*reinterpret_cast<void***>(swapchain1))[22];
        HookInline(g_present1Hook, g_present1, target, reinterpret_cast<void*>(&HookPresent1), "Present1");
        swapchain1->Release();
    }
    IDXGISwapChain3* swapchain3 = nullptr;
    if (SUCCEEDED(swapchain->QueryInterface(IID_PPV_ARGS(&swapchain3))) && swapchain3) {
        void* target = (*reinterpret_cast<void***>(swapchain3))[39];
        HookInline(g_resize1Hook, g_resize1, target, reinterpret_cast<void*>(&HookResizeBuffers1), "ResizeBuffers1");
        swapchain3->Release();
    }
}

// D3D12 swap chains are made from the queue they present on: that queue and its device are the
// ones the headset's session is bound to.
void RememberPresentQueue(IUnknown* deviceOrQueue) {
    ID3D12CommandQueue* queue = nullptr;
    if (!deviceOrQueue || FAILED(deviceOrQueue->QueryInterface(IID_PPV_ARGS(&queue))) || !queue) {
        Log("swapchain: made without a D3D12 queue (not D3D12?): not used");
        return;
    }
    const D3D12_COMMAND_QUEUE_DESC desc = queue->GetDesc();
    if (desc.Type != D3D12_COMMAND_LIST_TYPE_DIRECT) {
        Log("swapchain: its queue %p is not DIRECT (type %d): not used", static_cast<void*>(queue),
            static_cast<int>(desc.Type));
        queue->Release();
        return;
    }
    ID3D12Device* device = nullptr;
    if (FAILED(realdevice::Of(queue, &device)) || !device) {
        Log("swapchain: its queue %p gave no device: not used", static_cast<void*>(queue));
        queue->Release();
        return;
    }
    const LUID luid = device->GetAdapterLuid();
    // Both references are kept on purpose: the XR thread uses them until the game exits.
    ID3D12CommandQueue* old = g_queue.exchange(queue, std::memory_order_acq_rel);
    ID3D12Device* oldDevice = g_device.exchange(device, std::memory_order_acq_rel);
    Log("swapchain: present queue %p (DIRECT, priority %d), device %p on adapter LUID %08lX%08lX%s",
        static_cast<void*>(queue), desc.Priority, static_cast<void*>(device), static_cast<unsigned long>(luid.HighPart),
        static_cast<unsigned long>(luid.LowPart),
        old ? (oldDevice == device ? " (a new swap chain)" : " (a NEW DEVICE: the headset's session is on the old one)")
            : "");
    nsprobe::OnSwapchain(device, queue);  // M2 P1 (off: returns at once)
    camwrite::OnSwapchain(queue);         // M2 P2 (off: returns at once)
    uihooks::OnSwapchain(device);         // the VR UI split, late if D3D12CreateDevice was missed (off: returns)
}

HRESULT STDMETHODCALLTYPE HookCreateSwapChain(IDXGIFactory* self, IUnknown* device, DXGI_SWAP_CHAIN_DESC* desc,
                                              IDXGISwapChain** out) {
    // The render size (render/RenderSize.h): with "swapchain" in its switch, the buffers at its size;
    // the game's own description is left as it gave it.
    DXGI_SWAP_CHAIN_DESC local{};
    DXGI_SWAP_CHAIN_DESC* use = desc;
    if (desc) {
        local = *desc;
        if (rendersize::SwapchainOverride(&local.BufferDesc.Width, &local.BufferDesc.Height)) use = &local;
    }
    const HRESULT hr = g_createSwapChain(self, device, use, out);
    if (SUCCEEDED(hr) && out && *out && desc && rendersize::Enabled()) {
        UINT mw = 0, mh = 0;
        MadeSize(*out, &mw, &mh);
        rendersize::NoteSwapchain("CreateSwapChain", desc->BufferDesc.Width, desc->BufferDesc.Height,
                                  use->BufferDesc.Width, use->BufferDesc.Height, mw, mh);
    }
    if (SUCCEEDED(hr) && out && *out) {
        if (desc) {
            Log("swapchain: CreateSwapChain %ux%u format=%d buffers=%u effect=%d windowed=%d",
                desc->BufferDesc.Width, desc->BufferDesc.Height, static_cast<int>(desc->BufferDesc.Format),
                desc->BufferCount, static_cast<int>(desc->SwapEffect), desc->Windowed);
            g_windowed.store(desc->Windowed != FALSE, std::memory_order_relaxed);
            g_window.store(desc->OutputWindow, std::memory_order_release);
        }
        RememberPresentQueue(device);
        InstallSwapchainHooks(*out);
    }
    return hr;
}

void LogSwapchain(const char* how, const DXGI_SWAP_CHAIN_DESC1* desc) {
    if (!desc) return;
    Log("swapchain: %s %ux%u format=%d buffers=%u effect=%d flags=0x%X", how, desc->Width, desc->Height,
        static_cast<int>(desc->Format), desc->BufferCount, static_cast<int>(desc->SwapEffect), desc->Flags);
}

HRESULT STDMETHODCALLTYPE HookCreateSwapChainForHwnd(IDXGIFactory2* self, IUnknown* device, HWND hwnd,
                                                     const DXGI_SWAP_CHAIN_DESC1* desc,
                                                     const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen,
                                                     IDXGIOutput* restrictTo, IDXGISwapChain1** out) {
    const HRESULT hr = g_createSwapChainForHwnd(self, device, hwnd, desc, fullscreen, restrictTo, out);
    if (SUCCEEDED(hr) && out && *out) {
        LogSwapchain("CreateSwapChainForHwnd", desc);
        g_windowed.store(!fullscreen || fullscreen->Windowed != FALSE, std::memory_order_relaxed);
        g_window.store(hwnd, std::memory_order_release);
        RememberPresentQueue(device);
        InstallSwapchainHooks(*out);
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE HookCreateSwapChainForComposition(IDXGIFactory2* self, IUnknown* device,
                                                            const DXGI_SWAP_CHAIN_DESC1* desc,
                                                            IDXGIOutput* restrictTo, IDXGISwapChain1** out) {
    const HRESULT hr = g_createSwapChainForComposition(self, device, desc, restrictTo, out);
    if (SUCCEEDED(hr) && out && *out) {
        LogSwapchain("CreateSwapChainForComposition", desc);
        RememberPresentQueue(device);
        InstallSwapchainHooks(*out);
    }
    return hr;
}

bool PatchSlot(VTablePatch& patch, void** vtable, size_t index, void* detour, const char* what) {
    if (!TargetAllowed(&vtable[index], what)) return false;
    if (!patch.Install(vtable, index, detour)) {
        Log("hooks: FAILED to patch %s (factory vtable slot %zu)", what, index);
        return false;
    }
    return true;
}

}  // namespace

static bool InstallOnce();

bool Install() {
    // Once: the VR screen, the probe (flat mode) and the camera write (flat mode) may each ask.
    static std::atomic<int> once{0};
    int expected = 0;
    if (!once.compare_exchange_strong(expected, 1)) {
        while (once.load(std::memory_order_acquire) == 1) Sleep(1);
        return once.load(std::memory_order_acquire) == 2;
    }
    const bool ok = InstallOnce();
    once.store(ok ? 2 : 3, std::memory_order_release);
    return ok;
}

static bool InstallOnce() {
    // Windows' own dxgi.dll by its full path, loaded now if the game has not yet. Beside ReShade the game talks to a dxgi.dll of that name,
    // and that one hands on to this: here the queues and the swap chains are the real ones (docs/BESIDE-RESHADE.md).
    HMODULE dxgi = winmodule::Load(L"dxgi.dll");
    if (!dxgi) {
        Log("hooks: FATAL the system's dxgi.dll did not load (error %lu)", GetLastError());
        return false;
    }
    using PFN_CreateDXGIFactory2 = HRESULT(WINAPI*)(UINT, REFIID, void**);
    auto createFactory2 = reinterpret_cast<PFN_CreateDXGIFactory2>(GetProcAddress(dxgi, "CreateDXGIFactory2"));
    IDXGIFactory2* factory = nullptr;
    if (!createFactory2 || FAILED(createFactory2(0, IID_PPV_ARGS(&factory))) || !factory) {
        Log("hooks: FATAL no DXGI factory");
        return false;
    }
    // The factory's vtable is shared by every factory the game makes (it lives in dxgi.dll).
    void** vtable = *reinterpret_cast<void***>(factory);
    bool any = false;
    if (PatchSlot(g_factoryCreatePatch, vtable, 10, reinterpret_cast<void*>(&HookCreateSwapChain), "CreateSwapChain")) {
        g_createSwapChain = reinterpret_cast<PFN_CreateSwapChain>(g_factoryCreatePatch.original());
        any = true;
    }
    if (PatchSlot(g_factoryHwndPatch, vtable, 15, reinterpret_cast<void*>(&HookCreateSwapChainForHwnd),
                  "CreateSwapChainForHwnd")) {
        g_createSwapChainForHwnd = reinterpret_cast<PFN_CreateSwapChainForHwnd>(g_factoryHwndPatch.original());
        any = true;
    }
    if (PatchSlot(g_factoryCompositionPatch, vtable, 24, reinterpret_cast<void*>(&HookCreateSwapChainForComposition),
                  "CreateSwapChainForComposition")) {
        g_createSwapChainForComposition =
            reinterpret_cast<PFN_CreateSwapChainForComposition>(g_factoryCompositionPatch.original());
        any = true;
    }
    factory->Release();
    Log("hooks: DXGI factory's swap chain creation %s (slots 10/15/24, vtable %p in dxgi.dll); nothing in the "
        "game's exe is touched",
        any ? "patched" : "NOT patched", static_cast<void*>(vtable));
    return any;
}

ID3D12CommandQueue* Queue() { return g_queue.load(std::memory_order_acquire); }
ID3D12Device* Device() { return g_device.load(std::memory_order_acquire); }
bool SwapchainSeen() { return g_swapchainHooked.load(std::memory_order_acquire); }
HWND Window() { return g_window.load(std::memory_order_acquire); }
bool MadeWindowed() { return g_windowed.load(std::memory_order_relaxed); }

bool InPresent() { return t_presentDepth > 0; }

}  // namespace rv::presenthook
