// Adapted from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author), src/xr/HeadTracking.cpp
// at commit 088f0ed6b: Check/ResultName, WaitForDevice, HeadsetQueue (the headset's own DIRECT queue at
// high priority), TryCreateSession/CreateSession (retried every 5 s), CreateSwapchain, PumpEvents and
// ThreadMain's frame loop. Rewritten for M1's one flat quad; Genkō's lessons kept:
// - docs/XR-ENDFRAME-STALL.md: one layer a frame (fewer layers keep xrEndFrame fast); the game's
//   thread never waits on the runtime; the headset's rate is never lowered or capped;
// - docs/VR-UI-SINGLE-QUAD.md, docs/HEADSET-RESOLUTION.md: one flat quad, sized from the headset.
// From the owner's earlier AC6 VR project (prior-work docs/PRIOR-WORK.md): enumerate the view
// configurations (Virtual Desktop offers stereo only), and watch for a stuck xrWaitFrame/xrEndFrame.
#include "xr/XrScreen.h"

#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#define XR_USE_GRAPHICS_API_D3D12
#define XR_USE_PLATFORM_WIN32
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "common/Crumb.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "director/DirectorLive.h"
#include "pace/HeadsetRate.h"
#include "platform/StartupWatch.h"
#include "render/CamWrite.h"
#include "render/FrameCopy.h"
#include "render/FramePace.h"
#include "render/FrameRing.h"
#include "render/PresentHook.h"
#include "spectator/Spectator.h"
#include "ui/UiPass.h"
#include "ui/UiSplit.h"
#include "xr/GameEyeSource.h"
#include "xr/PanelFollow.h"
#include "xr/ScreenMath.h"
#include "xr/XrExit.h"
#include "xr/XrAimDots.h"
#include "xr/XrBindings.h"
#include "xr/XrStereo.h"
#include "xr/XrInput.h"
#include "xr/XrUi.h"

namespace rv::xrscreen {
namespace {

using Microsoft::WRL::ComPtr;
namespace ring = rv::framering;

constexpr int kLists = 3;                 // the XR thread's command lists in flight
constexpr uint64_t kStatsMs = 5000;       // the rate line
constexpr uint64_t kStallMs = 1000;       // a stage this long is reported (the watchdog)

std::atomic<bool> g_running{false};
std::thread g_thread;
std::thread g_watchdog;
std::wstring g_exeDir;

// The watchdog's view of the XR loop (FrameRing.h Stalled).
std::atomic<int> g_stage{0};
std::atomic<uint64_t> g_stageSince{0};

void SetStage(ring::Stage s) {
    g_stageSince.store(GetTickCount64(), std::memory_order_relaxed);
    g_stage.store(static_cast<int>(s), std::memory_order_release);
    crumb::Headset(static_cast<uint32_t>(s), g_stageSince.load(std::memory_order_relaxed));
}

// ---- The session's objects (XR thread only) ---------------------------------------------------

XrInstance g_instance = XR_NULL_HANDLE;
XrSystemId g_system = XR_NULL_SYSTEM_ID;
XrSession g_session = XR_NULL_HANDLE;
// The session's newest state (XrSessionState; 0 before a session or after it is gone), for the
// background focus (platform/BackgroundFocus.h).
std::atomic<int> g_sessionState{0};
XrSpace g_space = XR_NULL_HANDLE;
XrSpace g_viewSpace = XR_NULL_HANDLE;  // the head (VIEW), to place the screen in front of it
// Where the screen hangs in LOCAL (xr/PanelFollow.h): placed in front of the head at the first image and
// on recentre (a snap); then a lazy follow: turned more than 30 deg away for 0.5 s, it glides round in
// front. rubiconvr_screen_fixed.txt next to the game: placed only (the follow is off).
panel::FloatingPanel g_screenPanel;
bool g_screenFixed = false;
bool g_cylinder = false;  // XR_KHR_composition_layer_cylinder enabled (the VR UI's curved HUD)
bool g_frameControllers = false;  // XR_VALVE_frame_controller_interaction enabled (xr/XrBindings.h kFrame)
XrTime g_panelTime = 0;                // the display time of the follow's last update (0: none yet)
panel::LogGate g_glideLog;
XrViewConfigurationType g_viewConfig = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
uint32_t g_eyeWidth = 0, g_eyeHeight = 0;
std::vector<int64_t> g_formats;

ID3D12Device* g_device = nullptr;  // the game's (not referenced here: the hook keeps it)
ComPtr<ID3D12CommandQueue> g_xrQueue;
ComPtr<ID3D12Fence> g_xrFence;
uint64_t g_xrValue = 0;
HANDLE g_fenceEvent = nullptr;
ComPtr<ID3D12CommandAllocator> g_allocators[kLists];
ComPtr<ID3D12GraphicsCommandList> g_lists[kLists];
uint64_t g_listFence[kLists] = {};
int g_nextList = 0;

XrSwapchain g_swapchain = XR_NULL_HANDLE;
std::vector<XrSwapchainImageD3D12KHR> g_images;
uint32_t g_swapW = 0, g_swapH = 0;
int64_t g_swapGameFormat = 0;
bool g_swapRefused = false;   // the runtime has no format for this game image: logged once
bool g_haveImage = false;     // an image was released into the swapchain (the quad can be shown)
uint64_t g_shownSeq = 0;

// M1 diagnostics (2026-12-21: the owner saw black with only the boundary on VDXR and SteamVR while
// the log showed frames submitted). rubiconvr_screen_test.txt next to the game paints the screen solid
// magenta instead of the game's image: magenta seen means the layer shows and the image is the
// problem; black means the layer itself isn't shown. And every 2 s the centre pixel of the game's
// image (RGBA) is read back and logged: a black image or an alpha of 0 shows there.
bool g_testSolid = false;
ComPtr<ID3D12DescriptorHeap> g_rtvHeap;
ComPtr<ID3D12Resource> g_readback;     // 256 bytes, one RGBA8 texel at offset 0
uint64_t g_probeValue = 0;             // the XR fence value of the pending read-back (0: none)
uint64_t g_nextProbeMs = 0;
int g_probesLeft = 10;                 // the first 20 s of a session (start-up); always with the test file

screen::HalfView g_view;      // both eyes' half-views, once located
float g_eyeTanL = 0.0f, g_eyeTanR = 0.0f;
screen::Quad g_quad;
bool g_quadSized = false;

const char* ResultName(XrResult r) {
    switch (r) {
        case XR_SUCCESS: return "XR_SUCCESS";
        case XR_TIMEOUT_EXPIRED: return "XR_TIMEOUT_EXPIRED";
        case XR_SESSION_LOSS_PENDING: return "XR_SESSION_LOSS_PENDING";
        case XR_ERROR_RUNTIME_UNAVAILABLE: return "XR_ERROR_RUNTIME_UNAVAILABLE";
        case XR_ERROR_RUNTIME_FAILURE: return "XR_ERROR_RUNTIME_FAILURE";
        case XR_ERROR_FORM_FACTOR_UNAVAILABLE: return "XR_ERROR_FORM_FACTOR_UNAVAILABLE";
        case XR_ERROR_EXTENSION_NOT_PRESENT: return "XR_ERROR_EXTENSION_NOT_PRESENT";
        case XR_ERROR_GRAPHICS_DEVICE_INVALID: return "XR_ERROR_GRAPHICS_DEVICE_INVALID";
        case XR_ERROR_SESSION_LOST: return "XR_ERROR_SESSION_LOST";
        case XR_ERROR_SESSION_NOT_RUNNING: return "XR_ERROR_SESSION_NOT_RUNNING";
        case XR_ERROR_INSTANCE_LOST: return "XR_ERROR_INSTANCE_LOST";
        case XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED: return "XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED";
        case XR_ERROR_GRAPHICS_REQUIREMENTS_CALL_MISSING: return "XR_ERROR_GRAPHICS_REQUIREMENTS_CALL_MISSING";
        case XR_ERROR_LIMIT_REACHED: return "XR_ERROR_LIMIT_REACHED";
        case XR_ERROR_VALIDATION_FAILURE: return "XR_ERROR_VALIDATION_FAILURE";
        case XR_ERROR_CALL_ORDER_INVALID: return "XR_ERROR_CALL_ORDER_INVALID";
        default: return "XR_ERROR_OTHER";
    }
}

bool Check(XrResult result, const char* what) {
    if (XR_SUCCEEDED(result)) return true;
    Log("xr: %s failed: %s (%d)", what, ResultName(result), static_cast<int>(result));
    return false;
}

const char* ViewConfigName(XrViewConfigurationType t) {
    switch (t) {
        case XR_VIEW_CONFIGURATION_TYPE_PRIMARY_MONO: return "mono";
        case XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO: return "stereo";
        default: return "other";
    }
}

// Waits for the XR queue's fence to reach `value` (the XR thread's own GPU work; bounded).
bool WaitXr(uint64_t value, DWORD ms) {
    if (!g_xrFence || g_xrFence->GetCompletedValue() >= value) return true;
    g_xrFence->SetEventOnCompletion(value, g_fenceEvent);
    WaitForSingleObject(g_fenceEvent, ms);
    return g_xrFence->GetCompletedValue() >= value;
}

// ---- The game's device and queue -------------------------------------------------------------

// Waits for the game's swap chain (its present queue and device; render/PresentHook.h). Polls,
// never blocks the game. Says so once if none comes in 30 s (the mod loaded too late?).
bool WaitForGame() {
    const uint64_t start = GetTickCount64();
    bool said = false;
    while (g_running.load(std::memory_order_relaxed) && !exiting::Leaving()) {
        if (presenthook::Queue() && presenthook::Device()) return true;
        if (!said && GetTickCount64() - start > 30000) {
            said = true;
            Log("xr: no D3D12 swap chain from the game after 30 s (was the mod loaded after the game made it? "
                "Start the game from the launcher)");
        }
        Sleep(100);
    }
    return false;
}

// The headset's own DIRECT queue at high priority on the game's device (Genkō 2026-12-09: on the
// game's queue the headset's copies waited behind every game frame already queued). The images it
// reads were finished on the game's queue before they are handed over (FrameRing.h).
bool MakeXrQueue(ID3D12Device* device) {
    D3D12_COMMAND_QUEUE_DESC desc{};
    desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    desc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH;
    HRESULT hr = device->CreateCommandQueue(&desc, IID_PPV_ARGS(&g_xrQueue));
    if (FAILED(hr)) {
        desc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
        hr = device->CreateCommandQueue(&desc, IID_PPV_ARGS(&g_xrQueue));
    }
    if (FAILED(hr)) {
        Log("xr: the headset's queue could not be made (0x%08X)", static_cast<unsigned>(hr));
        return false;
    }
    if (FAILED(hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_xrFence)))) {
        Log("xr: the headset's fence could not be made (0x%08X)", static_cast<unsigned>(hr));
        return false;
    }
    g_xrValue = 0;
    for (int i = 0; i < kLists; ++i) {
        if (FAILED(hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_allocators[i]))) ||
            FAILED(hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_allocators[i].Get(), nullptr,
                                                  IID_PPV_ARGS(&g_lists[i])))) {
            Log("xr: the headset's command lists could not be made (0x%08X)", static_cast<unsigned>(hr));
            return false;
        }
        g_lists[i]->Close();
        g_listFence[i] = 0;
    }
    Log("xr: the headset copies on its own queue %p (priority %d), not behind the game's frames",
        static_cast<void*>(g_xrQueue.Get()), desc.Priority);
    return true;
}

// ---- The session ------------------------------------------------------------------------------

bool TryCreateSession() {
    uint32_t count = 0;
    xrEnumerateInstanceExtensionProperties(nullptr, 0, &count, nullptr);
    std::vector<XrExtensionProperties> extensions(count, {XR_TYPE_EXTENSION_PROPERTIES});
    xrEnumerateInstanceExtensionProperties(nullptr, count, &count, extensions.data());
    bool d3d12 = false, cylinder = false, frameControllers = false;
    for (const XrExtensionProperties& e : extensions) {
        if (std::strcmp(e.extensionName, XR_KHR_D3D12_ENABLE_EXTENSION_NAME) == 0) d3d12 = true;
        if (std::strcmp(e.extensionName, XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME) == 0) cylinder = true;
        if (std::strcmp(e.extensionName, xrbindings::kFrameExtension) == 0) frameControllers = true;
    }
    if (!d3d12) {
        Log("xr: the runtime does not offer %s (or no runtime is there)", XR_KHR_D3D12_ENABLE_EXTENSION_NAME);
        return false;
    }
    const char* enabled[3] = {XR_KHR_D3D12_ENABLE_EXTENSION_NAME, nullptr, nullptr};
    uint32_t enabledCount = 1;
    // The VR UI's curved HUD (ui/HudCurve.h, docs/VR-UI.md 3b): the cylinder layer, enabled only when the runtime
    // offers it and rubiconvr_vr_ui.txt says `on` (nothing changes without the file); else the flat quad.
    g_cylinder = false;
    if (uisplit::Settings().mode == ui::Mode::On) {
        if (cylinder) {
            enabled[enabledCount++] = XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME;
            g_cylinder = true;
            Log("xr: the runtime offers %s: enabled for the VR UI's curved HUD",
                XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME);
        } else {
            Log("xr: the runtime does not offer %s: the VR UI's HUD stays a flat quad",
                XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME);
        }
    }
    // The Steam Frame's own controllers (xr/XrBindings.h kFrame): only SteamVR offers it.
    g_frameControllers = frameControllers;
    if (frameControllers) {
        enabled[enabledCount++] = xrbindings::kFrameExtension;
        Log("xr: the runtime offers %s: enabled", xrbindings::kFrameExtension);
    }
    XrInstanceCreateInfo createInfo{XR_TYPE_INSTANCE_CREATE_INFO};
    createInfo.enabledExtensionCount = enabledCount;
    createInfo.enabledExtensionNames = enabled;
    std::snprintf(createInfo.applicationInfo.applicationName, XR_MAX_APPLICATION_NAME_SIZE, "Rubicon Eyes");
    createInfo.applicationInfo.applicationVersion = 1;
    std::snprintf(createInfo.applicationInfo.engineName, XR_MAX_ENGINE_NAME_SIZE, "RubiconVR");
    createInfo.applicationInfo.engineVersion = 1;
    createInfo.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    if (!Check(xrCreateInstance(&createInfo, &g_instance), "xrCreateInstance")) return false;

    XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO};
    systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    if (!Check(xrGetSystem(g_instance, &systemInfo, &g_system), "xrGetSystem")) return false;
    {
        XrSystemProperties properties{XR_TYPE_SYSTEM_PROPERTIES};
        XrInstanceProperties instance{XR_TYPE_INSTANCE_PROPERTIES};
        xrGetSystemProperties(g_instance, g_system, &properties);
        xrGetInstanceProperties(g_instance, &instance);
        Log("xr: runtime %s %u.%u.%u, headset %s, up to %u layers a frame", instance.runtimeName,
            XR_VERSION_MAJOR(instance.runtimeVersion), XR_VERSION_MINOR(instance.runtimeVersion),
            XR_VERSION_PATCH(instance.runtimeVersion), properties.systemName,
            properties.graphicsProperties.maxLayerCount);
    }

    // The view configurations the runtime offers (Virtual Desktop offers stereo only): stereo
    // first, else mono. Their eye size is the headset's resolution for the quad's sizing.
    {
        uint32_t n = 0;
        if (!Check(xrEnumerateViewConfigurations(g_instance, g_system, 0, &n, nullptr), "xrEnumerateViewConfigurations"))
            return false;
        std::vector<XrViewConfigurationType> types(n);
        xrEnumerateViewConfigurations(g_instance, g_system, n, &n, types.data());
        bool stereo = false, mono = false;
        std::string names;
        for (XrViewConfigurationType t : types) {
            stereo |= t == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            mono |= t == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_MONO;
            names += std::string(names.empty() ? "" : ", ") + ViewConfigName(t) + "(" + std::to_string(t) + ")";
        }
        if (!stereo && !mono) {
            Log("xr: no stereo or mono view configuration (offered: %s)", names.c_str());
            return false;
        }
        g_viewConfig = stereo ? XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO : XR_VIEW_CONFIGURATION_TYPE_PRIMARY_MONO;
        uint32_t views = 0;
        xrEnumerateViewConfigurationViews(g_instance, g_system, g_viewConfig, 0, &views, nullptr);
        std::vector<XrViewConfigurationView> config(views, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
        if (!views || !Check(xrEnumerateViewConfigurationViews(g_instance, g_system, g_viewConfig, views, &views,
                                                               config.data()),
                             "xrEnumerateViewConfigurationViews")) {
            return false;
        }
        g_eyeWidth = config[0].recommendedImageRectWidth;
        g_eyeHeight = config[0].recommendedImageRectHeight;
        Log("xr: view configurations offered: %s; %s used, %u views, recommended eye %ux%u (most %ux%u)",
            names.c_str(), ViewConfigName(g_viewConfig), views, g_eyeWidth, g_eyeHeight,
            config[0].maxImageRectWidth, config[0].maxImageRectHeight);
    }

    if (!WaitForGame()) return false;
    g_device = presenthook::Device();
    ID3D12CommandQueue* gameQueue = presenthook::Queue();

    PFN_xrGetD3D12GraphicsRequirementsKHR getRequirements = nullptr;
    if (!Check(xrGetInstanceProcAddr(g_instance, "xrGetD3D12GraphicsRequirementsKHR",
                                     reinterpret_cast<PFN_xrVoidFunction*>(&getRequirements)),
               "xrGetInstanceProcAddr(xrGetD3D12GraphicsRequirementsKHR)")) {
        return false;
    }
    XrGraphicsRequirementsD3D12KHR requirements{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D12_KHR};
    if (!Check(getRequirements(g_instance, g_system, &requirements), "xrGetD3D12GraphicsRequirementsKHR")) return false;
    const LUID gameLuid = g_device->GetAdapterLuid();
    const bool sameAdapter = gameLuid.HighPart == requirements.adapterLuid.HighPart &&
                             gameLuid.LowPart == requirements.adapterLuid.LowPart;
    Log("xr: the headset wants adapter LUID %08lX%08lX (feature level 0x%X); the game renders on %08lX%08lX%s",
        static_cast<unsigned long>(requirements.adapterLuid.HighPart),
        static_cast<unsigned long>(requirements.adapterLuid.LowPart),
        static_cast<unsigned>(requirements.minFeatureLevel), static_cast<unsigned long>(gameLuid.HighPart),
        static_cast<unsigned long>(gameLuid.LowPart),
        sameAdapter ? " (the same)" : ": NOT the same GPU, the session will likely fail (set the game's GPU to the "
                                      "one the headset uses)");
    Log("xr: the game's device %p and present queue %p", static_cast<void*>(g_device), static_cast<void*>(gameQueue));

    if (!MakeXrQueue(g_device)) return false;
    framecopy::SetReadFence(g_xrFence.Get());

    XrGraphicsBindingD3D12KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D12_KHR};
    binding.device = g_device;
    binding.queue = g_xrQueue.Get();
    XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO};
    sessionInfo.next = &binding;
    sessionInfo.systemId = g_system;
    if (!Check(xrCreateSession(g_instance, &sessionInfo, &g_session), "xrCreateSession")) return false;

    // LOCAL: the headset's pose at the start (or the runtime's recentre) is the origin; the screen
    // hangs in front of it and stays put in the room.
    XrReferenceSpaceCreateInfo spaceInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    spaceInfo.poseInReferenceSpace = {{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}};
    if (!Check(xrCreateReferenceSpace(g_session, &spaceInfo, &g_space), "xrCreateReferenceSpace")) return false;
    // LOCAL's origin faces wherever the headset looked when the session began (behind the owner on the
    // first launch, who started the game facing the desk): the screen is placed in front of the head
    // instead, when the first image shows and after each recentre, then follows lazily (xr/PanelFollow.h).
    XrReferenceSpaceCreateInfo viewInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    viewInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    viewInfo.poseInReferenceSpace = {{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}};
    if (!Check(xrCreateReferenceSpace(g_session, &viewInfo, &g_viewSpace), "xrCreateReferenceSpace (view)")) return false;
    g_screenPanel.follow.Reset();
    g_panelTime = 0;

    uint32_t formats = 0;
    if (!Check(xrEnumerateSwapchainFormats(g_session, 0, &formats, nullptr), "xrEnumerateSwapchainFormats")) return false;
    g_formats.assign(formats, 0);
    xrEnumerateSwapchainFormats(g_session, formats, &formats, g_formats.data());
    std::string list;
    for (int64_t f : g_formats) list += (list.empty() ? "" : " ") + std::to_string(f);
    Log("xr: session made; swapchain formats offered (DXGI): %s", list.c_str());
    // The VR controls (xr/XrInput.h): attached once, before xrBeginSession. Without them the
    // screen still works.
    xrinput::Create(g_instance, g_session, g_frameControllers);
    // Native stereo's headset side (xr/XrStereo.h): the poses for the game's camera every frame; the
    // projection layer with rubiconvr_stereo_test.txt.
    xrstereo::SessionInfo stereoInfo;
    stereoInfo.session = g_session;
    stereoInfo.local = g_space;
    stereoInfo.view = g_viewSpace;
    stereoInfo.viewConfig = g_viewConfig;
    stereoInfo.recommendedW = g_eyeWidth;
    stereoInfo.recommendedH = g_eyeHeight;
    stereoInfo.formats = &g_formats;
    stereoInfo.device = g_device;
    stereoInfo.queue = g_xrQueue.Get();
    stereoInfo.fence = g_xrFence.Get();
    stereoInfo.fenceValue = &g_xrValue;
    xrstereo::Begin(stereoInfo);
    // The VR UI (xr/XrUi.h, docs/VR-UI.md): the game's HUD on its own flat quad, with `on` in rubiconvr_vr_ui.txt.
    xrui::SessionInfo uiInfo;
    uiInfo.session = g_session;
    uiInfo.local = g_space;
    uiInfo.view = g_viewSpace;
    uiInfo.formats = &g_formats;
    uiInfo.device = g_device;
    uiInfo.queue = g_xrQueue.Get();
    uiInfo.fence = g_xrFence.Get();
    uiInfo.fenceValue = &g_xrValue;
    uiInfo.pinned = g_screenFixed;
    uiInfo.cylinder = g_cylinder;
    xrui::Begin(uiInfo);
    // The aim dots (xr/XrAimDots.h, docs/HAND-RAY.md): with `on` in rubiconvr_aim_dots.txt.
    xraimdots::SessionInfo dotInfo;
    dotInfo.session = g_session;
    dotInfo.local = g_space;
    dotInfo.formats = &g_formats;
    dotInfo.device = g_device;
    dotInfo.queue = g_xrQueue.Get();
    dotInfo.fence = g_xrFence.Get();
    dotInfo.fenceValue = &g_xrValue;
    xraimdots::Begin(dotInfo);
    return true;
}

void DestroySwapchain() {
    if (g_swapchain != XR_NULL_HANDLE) {
        WaitXr(g_xrValue, 1000);
        xrDestroySwapchain(g_swapchain);
        g_swapchain = XR_NULL_HANDLE;
    }
    g_images.clear();
    g_swapW = g_swapH = 0;
    g_swapGameFormat = 0;
    g_haveImage = false;
}

// Everything the session made, so the next attempt starts clean (no leaked instances when the
// headset is away).
void DestroySession() {
    framecopy::SetWanted(false);
    xraimdots::End();
    xrui::End();
    xrstereo::End();
    DestroySwapchain();
    WaitXr(g_xrValue, 1000);
    framecopy::SetReadFence(nullptr);
    xrinput::Destroy();
    if (g_viewSpace != XR_NULL_HANDLE) xrDestroySpace(g_viewSpace);
    g_viewSpace = XR_NULL_HANDLE;
    if (g_space != XR_NULL_HANDLE) xrDestroySpace(g_space);
    g_space = XR_NULL_HANDLE;
    if (g_session != XR_NULL_HANDLE) xrDestroySession(g_session);
    g_session = XR_NULL_HANDLE;
    g_sessionState.store(0, std::memory_order_relaxed);
    crumb::HeadsetState(0);
    if (g_instance != XR_NULL_HANDLE) xrDestroyInstance(g_instance);
    g_instance = XR_NULL_HANDLE;
    g_system = XR_NULL_SYSTEM_ID;
    for (int i = 0; i < kLists; ++i) {
        g_lists[i].Reset();
        g_allocators[i].Reset();
    }
    g_xrFence.Reset();
    g_xrQueue.Reset();
    g_quadSized = false;
    g_view = {};
    g_shownSeq = 0;
}

// The quad's swapchain, at the game image's own size and in its format family: the image is
// copied, not drawn (no shader in M1). Made again when the game's image changes.
bool EnsureSwapchain(const framecopy::Image& image) {
    if (g_swapchain != XR_NULL_HANDLE &&
        !screen::NeedNewSwapchain(g_swapW, g_swapH, g_swapGameFormat, image.width, image.height, image.format)) {
        return true;
    }
    if (g_swapRefused && g_swapGameFormat == image.format && g_swapW == image.width && g_swapH == image.height) {
        return false;
    }
    DestroySwapchain();
    g_swapW = image.width;
    g_swapH = image.height;
    g_swapGameFormat = image.format;
    const screen::FormatPick pick =
        screen::ChooseFormat(image.format, g_formats.data(), static_cast<uint32_t>(g_formats.size()));
    if (!pick.format) {
        g_swapRefused = true;
        Log("xr: the runtime offers no swapchain format the game's image (format %lld) copies into: nothing shown",
            static_cast<long long>(image.format));
        return false;
    }
    g_swapRefused = false;
    XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    info.format = pick.format;
    info.sampleCount = 1;
    info.width = image.width;
    info.height = image.height;
    info.faceCount = 1;
    info.arraySize = 1;
    info.mipCount = 1;
    if (!Check(xrCreateSwapchain(g_session, &info, &g_swapchain), "xrCreateSwapchain")) {
        g_swapchain = XR_NULL_HANDLE;
        g_swapRefused = true;
        return false;
    }
    uint32_t count = 0;
    xrEnumerateSwapchainImages(g_swapchain, 0, &count, nullptr);
    g_images.assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR});
    if (!count || !Check(xrEnumerateSwapchainImages(g_swapchain, count, &count,
                                                    reinterpret_cast<XrSwapchainImageBaseHeader*>(g_images.data())),
                         "xrEnumerateSwapchainImages")) {
        DestroySwapchain();
        g_swapW = image.width;
        g_swapH = image.height;
        g_swapGameFormat = image.format;
        g_swapRefused = true;
        return false;
    }
    Log("xr: screen swapchain %ux%u format=%lld (the game's %lld), %u images%s", image.width, image.height,
        static_cast<long long>(pick.format), static_cast<long long>(image.format), count,
        pick.washedOut ? "; the runtime reads it as linear, so the picture may look washed out" : "");
    g_quadSized = false;  // the shape may have changed
    return true;
}

void SizeQuad() {
    if (g_quadSized || !g_swapW || g_view.tanH <= 0.0f) return;
    g_quad = screen::Size(g_swapW, g_swapH, g_view);
    g_quadSized = true;
    const float ppd = screen::EyePixelsPerDegree(g_eyeWidth, g_eyeTanL, g_eyeTanR);
    Log("xr: screen %.2f x %.2f m at %.1f m (%.1f x %.1f deg%s); the headset shows %.1f px/deg in the middle, "
        "the game image gives %.1f; a game width of about %u px would match the headset 1:1",
        g_quad.widthM, g_quad.heightM, g_quad.distanceM, g_quad.widthDeg, g_quad.heightDeg,
        g_quad.fovLimited ? ", narrowed to the headset's view" : ", corners within 35 deg", ppd,
        g_quad.widthDeg > 0.0f ? static_cast<float>(g_swapW) / g_quad.widthDeg : 0.0f,
        screen::MatchingGameWidth(g_quad, g_eyeWidth, g_eyeTanL, g_eyeTanR));
}

// The views' field of view, once (for the quad's size).
void LocateViewsOnce(XrTime time) {
    if (g_view.tanH > 0.0f) return;
    XrViewLocateInfo info{XR_TYPE_VIEW_LOCATE_INFO};
    info.viewConfigurationType = g_viewConfig;
    info.displayTime = time;
    info.space = g_space;
    XrViewState state{XR_TYPE_VIEW_STATE};
    XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    uint32_t count = 0;
    if (XR_FAILED(xrLocateViews(g_session, &info, &state, 2, &count, views)) || !count) return;
    const XrFovf& a = views[0].fov;
    const XrFovf& b = views[count > 1 ? 1 : 0].fov;
    if (a.angleRight - a.angleLeft <= 0.0f) return;
    const float left[4] = {a.angleLeft, a.angleRight, a.angleUp, a.angleDown};
    const float right[4] = {b.angleLeft, b.angleRight, b.angleUp, b.angleDown};
    g_view = screen::Narrowest(left, right);
    g_eyeTanL = std::tan(-a.angleLeft);
    g_eyeTanR = std::tan(a.angleRight);
    Log("xr: view 0 fov (rad) L %.3f R %.3f U %.3f D %.3f; both eyes see tan %.3f across, %.3f up and down",
        a.angleLeft, a.angleRight, a.angleUp, a.angleDown, g_view.tanH, g_view.tanV);
}

// The newest game image into the swapchain, on the headset's queue. False: no new image (the quad
// keeps the last one) or it could not be copied.
bool CopyNewest() {
    framecopy::Image image;
    if (!framecopy::TakeNewest(g_shownSeq, &image)) return false;
    // The next command list, once the GPU is done with it (the XR thread's own work, bounded).
    const int li = g_nextList;
    bool ok = WaitXr(g_listFence[li], 1000);
    if (ok) ok = EnsureSwapchain(image);
    uint32_t index = 0;
    if (ok) ok = Check(xrAcquireSwapchainImage(g_swapchain, nullptr, &index), "xrAcquireSwapchainImage");
    if (ok) {
        XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wait.timeout = XR_INFINITE_DURATION;
        if (!Check(xrWaitSwapchainImage(g_swapchain, &wait), "xrWaitSwapchainImage")) {
            DestroySwapchain();  // an acquired, unwaited image cannot be released: start over
            ok = false;
        }
    }
    if (!ok) {
        framecopy::DoneReading(image.slot, 0);
        return false;
    }
    g_nextList = (g_nextList + 1) % kLists;
    ID3D12GraphicsCommandList* list = g_lists[li].Get();
    g_allocators[li]->Reset();
    list->Reset(g_allocators[li].Get(), nullptr);
    ID3D12Resource* target = g_images[index].texture;
    D3D12_RESOURCE_BARRIER b[2]{};
    for (auto& x : b) {
        x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        x.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    }
    // Swapchain images come and go in RENDER_TARGET (XR_KHR_D3D12_enable); the slot passes
    // between the queues in COMMON.
    b[0].Transition.pResource = target;
    b[0].Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    b[0].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
    b[1].Transition.pResource = image.texture;
    b[1].Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
    b[1].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    list->ResourceBarrier(2, b);
    D3D12_TEXTURE_COPY_LOCATION to{};
    to.pResource = target;
    to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION from{};
    from.pResource = image.texture;
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_BOX box{0, 0, 0, image.width, image.height, 1};
    list->CopyTextureRegion(&to, 0, 0, 0, &from, &box);
    // Diagnostics: a finished read-back is logged; a new one is queued every 2 s (the slot is in
    // COPY_SOURCE here).
    if (g_probeValue && g_xrFence->GetCompletedValue() >= g_probeValue) {
        uint8_t* px = nullptr;
        const D3D12_RANGE readRange{0, 4};
        if (SUCCEEDED(g_readback->Map(0, &readRange, reinterpret_cast<void**>(&px))) && px) {
            Log("xr: diagnostics: the game image's centre pixel (format %lld) reads R %u G %u B %u A %u",
                static_cast<long long>(image.format), static_cast<unsigned>(px[0]), static_cast<unsigned>(px[1]),
                static_cast<unsigned>(px[2]), static_cast<unsigned>(px[3]));
            const D3D12_RANGE none{0, 0};
            g_readback->Unmap(0, &none);
        }
        g_probeValue = 0;
    }
    const uint64_t nowMs = GetTickCount64();
    bool probeQueued = false;
    if (!g_probeValue && nowMs >= g_nextProbeMs && g_device && (g_probesLeft > 0 || g_testSolid)) {
        --g_probesLeft;
        g_nextProbeMs = nowMs + 2000;
        if (!g_readback) {
            D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            desc.Width = 256;
            desc.Height = 1;
            desc.DepthOrArraySize = 1;
            desc.MipLevels = 1;
            desc.SampleDesc.Count = 1;
            desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            if (FAILED(g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                         D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                         IID_PPV_ARGS(&g_readback)))) {
                g_readback.Reset();
            }
        }
        if (g_readback && image.width && image.height) {
            D3D12_TEXTURE_COPY_LOCATION dst{};
            dst.pResource = g_readback.Get();
            dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            dst.PlacedFootprint.Offset = 0;
            dst.PlacedFootprint.Footprint.Format = static_cast<DXGI_FORMAT>(image.format);
            dst.PlacedFootprint.Footprint.Width = 1;
            dst.PlacedFootprint.Footprint.Height = 1;
            dst.PlacedFootprint.Footprint.Depth = 1;
            dst.PlacedFootprint.Footprint.RowPitch = 256;
            D3D12_BOX centre{image.width / 2, image.height / 2, 0, image.width / 2 + 1, image.height / 2 + 1, 1};
            list->CopyTextureRegion(&dst, 0, 0, 0, &from, &centre);
            probeQueued = true;
        }
    }
    for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
    list->ResourceBarrier(2, b);
    if (g_testSolid && g_device) {
        if (!g_rtvHeap) {
            D3D12_DESCRIPTOR_HEAP_DESC hd{};
            hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            hd.NumDescriptors = 1;
            if (FAILED(g_device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&g_rtvHeap)))) g_rtvHeap.Reset();
        }
        if (g_rtvHeap) {
            D3D12_RENDER_TARGET_VIEW_DESC rv{};
            rv.Format = static_cast<DXGI_FORMAT>(screen::ChooseFormat(image.format, g_formats.data(),
                                                                      static_cast<uint32_t>(g_formats.size())).format);
            rv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            const D3D12_CPU_DESCRIPTOR_HANDLE h = g_rtvHeap->GetCPUDescriptorHandleForHeapStart();
            g_device->CreateRenderTargetView(target, &rv, h);
            const float magenta[4] = {1.0f, 0.0f, 1.0f, 1.0f};
            list->ClearRenderTargetView(h, magenta, 0, nullptr);
        }
    }
    const HRESULT hr = list->Close();
    if (SUCCEEDED(hr)) {
        ID3D12CommandList* lists[] = {list};
        g_xrQueue->ExecuteCommandLists(1, lists);
    } else {
        static bool logged = false;
        if (!logged) {
            logged = true;
            Log("xr: the screen copy's list did not close (0x%08X)", static_cast<unsigned>(hr));
        }
    }
    g_xrQueue->Signal(g_xrFence.Get(), ++g_xrValue);
    g_listFence[li] = g_xrValue;
    if (probeQueued) g_probeValue = g_xrValue;
    framecopy::DoneReading(image.slot, g_xrValue);
    XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    Check(xrReleaseSwapchainImage(g_swapchain, &release), "xrReleaseSwapchainImage");
    if (FAILED(hr)) return false;
    g_shownSeq = image.sequence;
    g_haveImage = true;
    return true;
}

// Session state changes; false when the session is gone (exiting or lost: made again).
bool PumpEvents(bool& running) {
    XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
    bool alive = true;
    while (xrPollEvent(g_instance, &event) == XR_SUCCESS) {
        if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            const auto* changed = reinterpret_cast<XrEventDataSessionStateChanged*>(&event);
            static const char* const kStates[] = {"unknown", "idle", "ready", "synchronized", "visible",
                                                  "focused", "stopping", "loss pending", "exiting"};
            const int s = static_cast<int>(changed->state);
            Log("xr: the session is now %s", s >= 0 && s <= 8 ? kStates[s] : "?");
            g_sessionState.store(s, std::memory_order_relaxed);
            crumb::HeadsetState(static_cast<uint32_t>(s));
            switch (changed->state) {
                case XR_SESSION_STATE_READY: {
                    if (exiting::Leaving()) break;  // the game is closing: not begun again
                    XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO};
                    begin.primaryViewConfigurationType = g_viewConfig;
                    if (Check(xrBeginSession(g_session, &begin), "xrBeginSession")) {
                        running = true;
                        framecopy::SetWanted(true);
                        Log("xr: session running: the game's image goes to the screen");
                    }
                    break;
                }
                case XR_SESSION_STATE_STOPPING:
                    framecopy::SetWanted(false);
                    xrEndSession(g_session);
                    running = false;
                    break;
                case XR_SESSION_STATE_EXITING:
                case XR_SESSION_STATE_LOSS_PENDING:
                    framecopy::SetWanted(false);
                    running = false;
                    alive = false;
                    break;
                default:
                    break;
            }
        } else if (event.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
            // The player recentred (e.g. holding the Quest's menu button): put the screen (and the stereo
            // test wall) in front again, at once.
            Log("xr: the headset was recentred: the screen will be placed in front of the head again");
            g_screenPanel.follow.Recentre();
            xrstereo::Recentred();
            // --- Room scale ---: back at the AC's eyes, facing its front: the camera takes the head's reference
            // again once the poses are in the new space, and the room recentres with it.
            camwrite::RecentreHead(reinterpret_cast<const XrEventDataReferenceSpaceChangePending&>(event).changeTime);
            xrui::Recentred();
        } else if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
            Log("xr: the runtime is going away (instance loss pending)");
            running = false;
            alive = false;
        }
        event = {XR_TYPE_EVENT_DATA_BUFFER};
    }
    return alive;
}

// The screen's place this headset frame (xr/PanelFollow.h): the head (VIEW in LOCAL) at the frame's
// display time drives the follow. Logs the placement and each glide's start and end (rate-limited).
void UpdateScreenPanel(XrTime displayTime) {
    if (g_viewSpace == XR_NULL_HANDLE) return;
    XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
    if (XR_FAILED(xrLocateSpace(g_viewSpace, g_space, displayTime, &head)) ||
        !(head.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) ||
        !(head.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) {
        return;
    }
    const XrPosef& h = head.pose;
    const panel::Head at = panel::HeadFromPose(h.position.x, h.position.y, h.position.z, h.orientation.x,
                                               h.orientation.y, h.orientation.z, h.orientation.w);
    const float dt = (g_panelTime && displayTime > g_panelTime)
                         ? static_cast<float>(static_cast<double>(displayTime - g_panelTime) * 1e-9)
                         : 0.0f;
    g_panelTime = displayTime;
    panel::PanelFollow& f = g_screenPanel.follow;
    f.distanceM = g_quad.distanceM;
    f.pinned = g_screenFixed;
    g_screenPanel.widthM = g_quad.widthM;
    g_screenPanel.heightM = g_quad.heightM;
    const panel::Event e = g_screenPanel.Update(at, dt);
    if (e == panel::Event::Placed) {
        const panel::PanelPose p = g_screenPanel.Pose();
        Log("xr: the screen is placed %.1f m in front of the head (at %.2f %.2f %.2f, yaw %.0f deg)%s",
            static_cast<double>(f.distanceM), static_cast<double>(p.px), static_cast<double>(p.py),
            static_cast<double>(p.pz), static_cast<double>(f.yaw / panel::kDeg),
            g_screenFixed ? "; it stays there (rubiconvr_screen_fixed.txt)" : "");
    } else if (e == panel::Event::GlideStart || e == panel::Event::GlideEnd) {
        if (g_glideLog.Allow(static_cast<double>(GetTickCount64()) * 1e-3)) {
            const int held = g_glideLog.TakeHeld();
            if (e == panel::Event::GlideStart) {
                Log("xr: the head turned %.0f deg away from the screen: it glides round in front (%d line(s) held)",
                    static_cast<double>(f.glideFromDeg), held);
            } else {
                Log("xr: the screen is in front again: %.0f deg in %.2f s, %.1f deg off (glide %d; %d line(s) held)",
                    static_cast<double>(f.glideFromDeg), static_cast<double>(f.glideS),
                    static_cast<double>(f.glideEndDeg), f.glidesDone, held);
            }
        }
    }
}

// The screen of menus and scenes as submitted, for the window's copy of what the headset shows (spectator/Spectator.h).
spectator::Shape SpectatorScreen(bool bent, const XrCompositionLayerCylinderKHR& c, const XrCompositionLayerQuad& q) {
    const XrPosef& at = bent ? c.pose : q.pose;
    spectator::Shape s;
    s.pose = {{at.orientation.x, at.orientation.y, at.orientation.z, at.orientation.w}, {at.position.x, at.position.y, at.position.z}};
    s.curved = bent;
    s.widthM = q.size.width;
    s.heightM = bent ? c.radius * c.centralAngle / c.aspectRatio : q.size.height;
    s.radiusM = bent ? c.radius : 0;
    s.angleRad = bent ? c.centralAngle : 0;
    return s;
}

// A headset frame with nothing in it: the frame loop goes on until the runtime lets the session end.
void EmptyFrame() {
    SetStage(ring::Stage::WaitFrame);
    XrFrameState frameState{XR_TYPE_FRAME_STATE};
    XrFrameWaitInfo waitInfo{XR_TYPE_FRAME_WAIT_INFO};
    XrFrameBeginInfo beginInfo{XR_TYPE_FRAME_BEGIN_INFO};
    if (XR_SUCCEEDED(xrWaitFrame(g_session, &waitInfo, &frameState)) && XR_SUCCEEDED(xrBeginFrame(g_session, &beginInfo))) {
        SetStage(ring::Stage::EndFrame);
        XrFrameEndInfo endInfo{XR_TYPE_FRAME_END_INFO};
        endInfo.displayTime = frameState.predictedDisplayTime;
        endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        xrEndFrame(g_session, &endInfo);
    } else {
        Sleep(5);
    }
    SetStage(ring::Stage::Idle);
}

// One session, from its start to its end. Returns when it ends or the mod stops.
void RunSession() {
    xrexit::Plan leave;  // how a running session is left when the game closes (xr/XrExit.h)
    bool running = false;
    bool firstShown = false;
    double loggedHz = 0.0;
    pace::HeadsetRate rate;  // what the headset really does (run80: 72 Hz where the runtime said 120)
    uint64_t statsAt = GetTickCount64();
    uint64_t frames = 0, newImages = 0, layersShown = 0, longestWaitUs = 0, longestEndUs = 0;
    framecopy::Stats statsBefore = framecopy::GetStats();
    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    auto nowUs = [&] {
        LARGE_INTEGER t{};
        QueryPerformanceCounter(&t);
        return static_cast<uint64_t>(t.QuadPart * 1000000 / freq.QuadPart);
    };
    while (g_running.load(std::memory_order_relaxed)) {
        SetStage(ring::Stage::Events);
        if (!PumpEvents(running)) break;
        const xrexit::Step step = leave.Next(exiting::Leaving(), running, GetTickCount64());
        if (step == xrexit::Step::Destroy) break;
        if (step == xrexit::Step::Request) {
            framecopy::SetWanted(false);
            pace::HeadsetStopped();
            Log("xr: the game is closing: the headset's session is asked to end");
            if (!Check(xrRequestExitSession(g_session), "xrRequestExitSession")) leave.Refused();
            continue;
        }
        if (step == xrexit::Step::Empty) {
            EmptyFrame();
            continue;
        }
        if (!running) {
            SetStage(ring::Stage::Idle);
            pace::HeadsetStopped();  // the game is not held while no headset frames come
            Sleep(10);
            continue;
        }
        // The headset's rate: xrWaitFrame paces this loop. Nothing here waits on the game.
        SetStage(ring::Stage::WaitFrame);
        XrFrameState frameState{XR_TYPE_FRAME_STATE};
        XrFrameWaitInfo waitInfo{XR_TYPE_FRAME_WAIT_INFO};
        uint64_t t0 = nowUs();
        if (XR_FAILED(xrWaitFrame(g_session, &waitInfo, &frameState))) {
            SetStage(ring::Stage::Idle);
            Sleep(10);
            continue;
        }
        const uint64_t woke = nowUs();
        longestWaitUs = (std::max)(longestWaitUs, woke - t0);
        // From here on everybody has the measured period: the pacing's grid, the head's and the hands' prediction.
        const XrDuration claimed = frameState.predictedDisplayPeriod;
        frameState.predictedDisplayPeriod = rate.Step(static_cast<int64_t>(woke) * 1000, claimed);
        // The VR controls, once a headset frame (xr/XrInput.h): published for the input hooks.
        xrinput::Sync(g_session);
        // The hands' grip and aim poses for the VRIK body (only while it asks: xrinput::WantHands), for the moment the
        // image the game draws from them lights up (xr/HandLead.h).
        const int handsAhead = frameState.predictedDisplayPeriod > 0 ? pace::PoseAheadFrames() : 0;
        xrinput::LocateHands(g_space, g_viewSpace, frameState.predictedDisplayTime, frameState.predictedDisplayPeriod, handsAhead);
        if (frameState.predictedDisplayPeriod > 0) {
            const double hz = 1e9 / static_cast<double>(frameState.predictedDisplayPeriod);
            if (hz - loggedHz > 0.5 || loggedHz - hz > 0.5) {
                Log("xr: the headset runs at %.1f Hz (%s; the runtime says %.1f); the game is paced to it", hz,
                    rate.Differs() ? "MEASURED from its frames" : rate.MeasuredNs() ? "measured, as the runtime says" : "the runtime's word, not measured yet",
                    claimed > 0 ? 1e9 / static_cast<double>(claimed) : 0.0);
                loggedHz = hz;
            }
        }
        SetStage(ring::Stage::BeginFrame);
        XrFrameBeginInfo beginInfo{XR_TYPE_FRAME_BEGIN_INFO};
        if (XR_FAILED(xrBeginFrame(g_session, &beginInfo))) {
            SetStage(ring::Stage::Idle);
            continue;
        }
        SetStage(ring::Stage::Copy);
        // Frame pacing (render/FramePace.h): this is the moment the game's frame must be finished by.
        const pace::PickStamp pick = pace::Pick();
        const bool newScreen = CopyNewest();
        if (newScreen) ++newImages;
        LocateViewsOnce(frameState.predictedDisplayTime);
        SizeQuad();
        // With the stereo path on (rubiconvr_stereo_test.txt), its projection layer replaces the quad.
        const XrCompositionLayerBaseHeader* stereoLayer = xrstereo::Frame(frameState, g_swapGameFormat);

        // The game's UI on its own quad (xr/XrUi.h; nullptr unless rubiconvr_vr_ui.txt says `on`). M1's screen alone:
        // always split (the test). With the stereo layer: split only while it shows the eyes' images, so menus, the
        // garage and loads keep their HUD on the theater screen (ui/UiPass.h SplitWanted).
        const bool uiSplit = ui::SplitWanted(xrstereo::Active(), xrstereo::Live());
        // In play (not its pause menu, not a scene) the reticle has a layer of its own, and the aim dots show.
        const bool play = frameState.shouldRender && stereoLayer && xrstereo::Live() && camwrite::AcEyesOn() &&
                          !stereo::gameeyes::SceneStill();
        const XrCompositionLayerBaseHeader* uiLayer =
            xrui::Frame(frameState, g_view, g_eyeWidth, g_eyeTanL, g_eyeTanR, uiSplit, play);

        // One layer: the flat screen (docs/XR-ENDFRAME-STALL.md: fewer layers, a faster xrEndFrame); with the VR
        // UI, its quad above it.
        XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
        XrCompositionLayerCylinderKHR curved{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};
        const XrCompositionLayerBaseHeader* layers[3 + xraimdots::kMostLayers] = {};
        uint32_t layerCount = 0;
        {
            // The director gave the view to the game: the theater screen comes up where the player looks now.
            static uint32_t theaters = 0;
            const uint32_t n = director::Theaters();
            if (n != theaters && !g_screenFixed) g_screenPanel.follow.Recentre();
            theaters = n;
        }
        if (g_haveImage) UpdateScreenPanel(frameState.predictedDisplayTime);
        if (frameState.shouldRender && stereoLayer) {
            layers[0] = stereoLayer;
            layerCount = 1;
        } else if (frameState.shouldRender && g_haveImage && g_quadSized) {
            quad.layerFlags = 0;  // opaque: the game's alpha is not a mask
            quad.space = g_space;
            quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
            quad.subImage.swapchain = g_swapchain;
            quad.subImage.imageRect = {{0, 0}, {static_cast<int32_t>(g_swapW), static_cast<int32_t>(g_swapH)}};
            quad.subImage.imageArrayIndex = 0;
            if (g_screenPanel.Placed()) {
                const panel::PanelPose p = g_screenPanel.Pose();
                quad.pose = XrPosef{{p.qx, p.qy, p.qz, p.qw}, {p.px, p.py, p.pz}};
            } else {
                quad.pose = XrPosef{{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, -g_quad.distanceM}};
            }
            quad.size = {g_quad.widthM, g_quad.heightM};
            layers[0] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
            // Bent round the player, as the HUD is (`curve off` in rubiconvr_vr_ui.txt flattens both).
            const XrPosef& at = quad.pose;
            const screen::CurvedScreen bent =
                g_cylinder && xrui::Curved()
                    ? screen::CurveScreen(g_quad.widthM, g_quad.heightM, g_quad.distanceM, at.position.x, at.position.y, at.position.z,
                                          at.orientation.x, at.orientation.y, at.orientation.z, at.orientation.w)
                    : screen::CurvedScreen{};
            if (bent.ok) {
                curved.layerFlags = 0;
                curved.space = g_space;
                curved.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                curved.subImage = quad.subImage;
                curved.pose = XrPosef{at.orientation, {bent.cx, bent.cy, bent.cz}};
                curved.radius = bent.radiusM;
                curved.centralAngle = bent.angleRad;
                curved.aspectRatio = bent.aspect;
                layers[0] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&curved);
            }
            static int shape = -1;
            if (shape != (bent.ok ? 1 : 0)) {
                shape = bent.ok ? 1 : 0;
                Log("xr: the screen of menus and scenes is %s", bent.ok ? "bent round the player (a cylinder layer)" : "flat");
            }
            layerCount = 1;
        }
        const uint32_t baseLayers = layerCount;
        {
            // What this headset frame got from the game, for the pacing's grid and its line.
            pace::HeadsetFrameInfo paced;
            paced.pick = pick;
            paced.periodNs = frameState.predictedDisplayPeriod;
            paced.showing = baseLayers > 0;
            const bool stereoShown = baseLayers > 0 && layers[0] == stereoLayer && stereoLayer;
            paced.newImage = stereoShown ? xrstereo::NewPairThisFrame() : newScreen;
            paced.poseAgeFrames = stereoShown ? xrstereo::NewPairPoseAge() : -1;
            pace::HeadsetFrame(paced);
        }
        // The aim dots, over the eyes and under the HUD: only while the eyes show the game in play (not its pause menu).
        {
            const XrCompositionLayerBaseHeader* dots[xraimdots::kMostLayers] = {};
            const int n = xraimdots::Frame(play, xrstereo::ShownHeadFrame(), xrstereo::ShownGameFrame(), dots);
            for (int i = 0; i < n; ++i) layers[layerCount++] = dots[i];
        }
        if (frameState.shouldRender && uiLayer) {
            if (const XrCompositionLayerBaseHeader* reticle = xrui::ReticleLayer()) layers[layerCount++] = reticle;
            layers[layerCount++] = uiLayer;
        }
        // The same for the game's window (spectator/Spectator.h; off: one load): where this frame's layers are.
        if (spectator::Wanted() && baseLayers) {
            spectator::Layers seen;
            if (xrstereo::ReadPose(&seen.head) && seen.head.valid) {
                seen.tickMs = GetTickCount64();
                seen.eyes = stereoLayer && layers[0] == stereoLayer ? 1u : 0u;
                if (!seen.eyes) seen.screen = SpectatorScreen(layers[0] == reinterpret_cast<const XrCompositionLayerBaseHeader*>(&curved), curved, quad);
                seen.hud = uiLayer && xrui::HudPlaceNow(&seen.place) ? 1u : 0u;
                seen.cut = seen.hud && xrui::ReticleCut(&seen.reticle) ? 1u : 0u;
                seen.marks = xraimdots::Shows(&seen.dots) && play ? 1u : 0u;
                spectator::NoteHeadsetFrame(seen);
            }
        }
        SetStage(ring::Stage::EndFrame);
        XrFrameEndInfo endInfo{XR_TYPE_FRAME_END_INFO};
        endInfo.displayTime = frameState.predictedDisplayTime;
        endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        endInfo.layerCount = layerCount;
        endInfo.layers = layers;
        t0 = nowUs();
        const XrResult end = xrEndFrame(g_session, &endInfo);
        longestEndUs = (std::max)(longestEndUs, nowUs() - t0);
        SetStage(ring::Stage::Idle);
        if (XR_FAILED(end)) {
            static int logged = 0;
            if (logged++ < 5) Check(end, "xrEndFrame");
        }
        ++frames;
        layersShown += baseLayers;
        crumb::HeadsetFrame(baseLayers > 0);
        if (baseLayers && !firstShown) {
            firstShown = true;
            Log("xr: the game's first image is on the screen in the headset");
            startupwatch::MarkShown();
        }
        const uint64_t nowMs = GetTickCount64();
        if (ring::Due(nowMs, statsAt, kStatsMs)) {
            const uint64_t ms = nowMs - statsAt;
            const framecopy::Stats st = framecopy::GetStats();
            Log("xr: per second: %.1f headset frames, %.1f with the screen, %.1f new game images (the rest repeat the "
                "last); game %.1f presents, %.1f copied, %.1f skipped; longest xrWaitFrame %.1f ms, xrEndFrame %.1f ms",
                ring::PerSecond(frames, ms), ring::PerSecond(layersShown, ms), ring::PerSecond(newImages, ms),
                ring::PerSecond(st.presents - statsBefore.presents, ms), ring::PerSecond(st.copied - statsBefore.copied, ms),
                ring::PerSecond(st.skipped - statsBefore.skipped, ms), static_cast<double>(longestWaitUs) / 1000.0,
                static_cast<double>(longestEndUs) / 1000.0);
            statsBefore = st;
            statsAt = nowMs;
            frames = newImages = layersShown = longestWaitUs = longestEndUs = 0;
        }
    }
    if (running && g_session != XR_NULL_HANDLE) {
        framecopy::SetWanted(false);
        xrEndSession(g_session);
    }
    pace::HeadsetStopped();
    SetStage(ring::Stage::Idle);
}

void ThreadMain() {
    // The game's exit waits for this one longest (platform/CleanExit.cpp): a session still alive when the process
    // ends is destroyed by the headset runtime's own DLL exit, after its library is gone: the crash at every close.
    const exiting::ThreadScope scope("xr", exiting::Kind::Headset);
    g_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    uint32_t attempt = 0;
    while (g_running.load(std::memory_order_relaxed) && !exiting::Leaving()) {
        if (TryCreateSession()) {
            attempt = 0;
            RunSession();
            Log("xr: the session ended");
        } else {
            ++attempt;
            if (attempt == 1 || attempt % 12 == 0) {
                Log("xr: no session (is the headset on and its runtime running?); trying again every 5 s (attempt %u)",
                    attempt);
            }
        }
        DestroySession();
        for (int i = 0; i < 50 && g_running.load(std::memory_order_relaxed) && !exiting::Leaving(); ++i) Sleep(100);
    }
    if (exiting::Leaving()) Log("xr: the headset's session and instance are gone: the XR thread ends");
}

// A stage of the XR loop that runs too long is logged once, and its end (the owner's earlier AC6
// project: "no present for 3172 ms - stuck in stage 'xrEndFrame'" before a crash). Read only.
void WatchdogMain() {
    const exiting::ThreadScope scope("xr watchdog");
    int reported = -1;
    uint64_t reportedSince = 0;
    while (g_running.load(std::memory_order_relaxed) && !exiting::Leaving()) {
        Sleep(250);
        const auto stage = static_cast<ring::Stage>(g_stage.load(std::memory_order_acquire));
        const uint64_t since = g_stageSince.load(std::memory_order_relaxed);
        const uint64_t now = GetTickCount64();
        if (reported >= 0 && (static_cast<int>(stage) != reported || since != reportedSince)) {
            Log("xr: watchdog: %s returned after about %llu ms", ring::StageName(static_cast<ring::Stage>(reported)),
                static_cast<unsigned long long>(now - reportedSince));
            reported = -1;
        }
        if (reported < 0 && ring::Stalled(stage, now, since, kStallMs)) {
            reported = static_cast<int>(stage);
            reportedSince = since;
            Log("xr: watchdog: stuck in %s for %llu ms (the game keeps running: its presents do not wait on the headset)",
                ring::StageName(stage), static_cast<unsigned long long>(now - since));
            LogFlush();
        }
    }
}

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) dir.resize(slash + 1);
    return dir;
}

}  // namespace

int SessionState() { return g_sessionState.load(std::memory_order_relaxed); }

bool Start() {
    if (g_running.load()) return true;
    g_exeDir = ExeDir();
    xrstereo::Configure(g_exeDir);
    g_screenFixed = GetFileAttributesW((g_exeDir + panel::kScreenFixedFile).c_str()) != INVALID_FILE_ATTRIBUTES;
    if (g_screenFixed) {
        Log("xr: %ls is next to the game: the screen stays where it is placed (no follow)", panel::kScreenFixedFile);
    } else {
        Log("xr: the screen follows lazily: turned more than 30 deg away for 0.5 s, it glides round in front (%ls "
            "next to the game keeps it fixed)", panel::kScreenFixedFile);
    }
    g_testSolid = GetFileAttributesW((g_exeDir + L"rubiconvr_screen_test.txt").c_str()) != INVALID_FILE_ATTRIBUTES;
    if (g_testSolid) Log("xr: diagnostics: rubiconvr_screen_test.txt: the screen is painted solid magenta, not the game's image");
    if (GetFileAttributesW((g_exeDir + kFlatFile).c_str()) != INVALID_FILE_ATTRIBUTES) {
        Log("xr: %ls is next to the game: the VR screen is off, nothing is hooked, the game plays flat", kFlatFile);
        return false;
    }
    if (!presenthook::Install()) {
        Log("xr: the DXGI hooks failed: the VR screen is off");
        return false;
    }
    pace::Start(g_exeDir);  // rubiconvr_pace.txt: one game frame for each headset frame (never in flat mode)
    g_running.store(true);
    g_thread = std::thread(ThreadMain);
    g_watchdog = std::thread(WatchdogMain);
    Log("xr: the XR thread started (%ls next to the game turns the VR screen off)", kFlatFile);
    return true;
}

void Stop() {
    if (!g_running.exchange(false)) return;
    framecopy::SetWanted(false);
    if (g_thread.joinable()) g_thread.join();
    if (g_watchdog.joinable()) g_watchdog.join();
}

}  // namespace rv::xrscreen
