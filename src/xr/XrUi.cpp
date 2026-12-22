// The VR UI's headset side (xr/XrUi.h, docs/VR-UI.md 3). The quad's rules are Genkō's (Genkō: Fallen Tsushima,
// endynamoo/tsushimavr, MIT, same author, origin/test/beta docs/VR-UI-SINGLE-QUAD.md: one flat quad, premultiplied
// BLEND_TEXTURE_SOURCE_ALPHA, sized from the headset, a filtered image rather than the game's full size); written
// here for Rubicon's ring (ui/UiSplit.h) and follow (xr/PanelFollow.h).
#include "xr/XrUi.h"

#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#define XR_USE_GRAPHICS_API_D3D12
#define XR_USE_PLATFORM_WIN32
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <cstring>
#include <utility>

#include "common/Log.h"
#include "ui/UiConvert.h"
#include "ui/UiMath.h"
#include "ui/UiSplit.h"
#include "xr/PanelFollow.h"

namespace rv::xrui {
namespace {

using Microsoft::WRL::ComPtr;

constexpr int kLists = 3;
constexpr uint64_t kStaleMs = 1000;  // no new UI image this long (the split stopped): the quad is hidden

SessionInfo g_info;
bool g_on = false;
HANDLE g_event = nullptr;

ui::Converter g_convert;
ComPtr<ID3D12DescriptorHeap> g_rtvHeap;  // one RTV a swapchain image
UINT g_rtvInc = 0;
ComPtr<ID3D12CommandAllocator> g_allocators[kLists];
ComPtr<ID3D12GraphicsCommandList> g_lists[kLists];
uint64_t g_listFence[kLists] = {};
int g_next = 0;
bool g_broken = false;  // the pipeline could not be made: logged once, the UI layer stays off

XrSwapchain g_swapchain = XR_NULL_HANDLE;
std::vector<XrSwapchainImageD3D12KHR> g_images;
uint32_t g_uiW = 0, g_uiH = 0;  // the UI image the swapchain was sized for
ui::HudQuad g_quad;
bool g_sizedWithView = false;
bool g_haveImage = false;
uint64_t g_shownSeq = 0;
uint64_t g_lastNewMs = 0;

panel::FloatingPanel g_panel;
XrTime g_panelTime = 0;
XrCompositionLayerQuad g_layer{XR_TYPE_COMPOSITION_LAYER_QUAD};

bool Check(XrResult r, const char* what) {
    if (XR_SUCCEEDED(r)) return true;
    Log("xr ui: %s failed (%d)", what, static_cast<int>(r));
    return false;
}

bool WaitXr(uint64_t value, DWORD ms) {
    if (!g_info.fence || g_info.fence->GetCompletedValue() >= value) return true;
    g_info.fence->SetEventOnCompletion(value, g_event);
    WaitForSingleObject(g_event, ms);
    return g_info.fence->GetCompletedValue() >= value;
}

// The swapchain's format: an _SRGB one first (the hardware encodes our linear output, the runtime decodes it);
// else plain RGBA8/BGRA8 (the runtime reads our linear output as it is).
int64_t PickFormat() {
    const int64_t wanted[] = {29, 91, 28, 87};
    for (int64_t w : wanted)
        for (int64_t f : *g_info.formats)
            if (f == w) return w;
    return 0;
}

// The converter (ui/UiConvert.h) for the swapchain's format, and the XR thread's command lists.
bool MakePipeline(int64_t rtvFormat) {
    if (g_broken) return false;
    if (!g_convert.Init(g_info.device, static_cast<DXGI_FORMAT>(rtvFormat), kLists)) {
        Log("xr ui: the UI converter failed: %s; the UI layer is off", g_convert.Error());
        g_broken = true;
        return false;
    }
    for (int i = 0; i < kLists; ++i) {
        if (g_lists[i]) continue;
        HRESULT hr = S_OK;
        if (FAILED(hr = g_info.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                              IID_PPV_ARGS(&g_allocators[i]))) ||
            FAILED(hr = g_info.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_allocators[i].Get(),
                                                         nullptr, IID_PPV_ARGS(&g_lists[i])))) {
            Log("xr ui: the UI command lists failed (0x%08X)", static_cast<unsigned>(hr));
            g_broken = true;
            return false;
        }
        g_lists[i]->Close();
        g_listFence[i] = 0;
    }
    return true;
}

void DestroySwapchain() {
    if (g_swapchain != XR_NULL_HANDLE) {
        WaitXr(*g_info.fenceValue, 1000);
        xrDestroySwapchain(g_swapchain);
        g_swapchain = XR_NULL_HANDLE;
    }
    g_images.clear();
    g_rtvHeap.Reset();
    g_haveImage = false;
    g_uiW = g_uiH = 0;
}

// The swapchain at the HUD's size; made again when the UI's size changes or the headset's view becomes known.
bool EnsureSwapchain(uint32_t uiW, uint32_t uiH, const screen::HalfView& view, uint32_t eyeW, float tanL, float tanR) {
    const bool viewKnown = view.tanH > 0.0f && eyeW > 0;
    if (g_swapchain != XR_NULL_HANDLE && g_uiW == uiW && g_uiH == uiH && (g_sizedWithView || !viewKnown)) return true;
    DestroySwapchain();
    ui::HudSettings s;
    const ui::Config& c = uisplit::Settings();
    if (c.widthDeg > 0.0f) s.widthDeg = c.widthDeg;
    if (c.distanceM > 0.0f) s.distanceM = c.distanceM;
    g_quad = ui::SizeHud(uiW, uiH, view, eyeW, tanL, tanR, s);
    g_sizedWithView = viewKnown;
    const int64_t format = PickFormat();
    if (!format) {
        Log("xr ui: the runtime offers no RGBA8/BGRA8 swapchain format: the UI layer is off");
        g_broken = true;
        return false;
    }
    if (!MakePipeline(format)) return false;
    XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    info.format = format;
    info.sampleCount = 1;
    info.width = g_quad.pxW;
    info.height = g_quad.pxH;
    info.faceCount = 1;
    info.arraySize = 1;
    info.mipCount = 1;
    if (!Check(xrCreateSwapchain(g_info.session, &info, &g_swapchain), "xrCreateSwapchain")) {
        g_swapchain = XR_NULL_HANDLE;
        g_broken = true;
        return false;
    }
    uint32_t count = 0;
    xrEnumerateSwapchainImages(g_swapchain, 0, &count, nullptr);
    g_images.assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR});
    if (!count || !Check(xrEnumerateSwapchainImages(g_swapchain, count, &count,
                                                    reinterpret_cast<XrSwapchainImageBaseHeader*>(g_images.data())),
                         "xrEnumerateSwapchainImages")) {
        DestroySwapchain();
        return false;
    }
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = count;
    if (FAILED(g_info.device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&g_rtvHeap)))) {
        DestroySwapchain();
        return false;
    }
    g_rtvInc = g_info.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    for (uint32_t i = 0; i < count; ++i) {
        D3D12_RENDER_TARGET_VIEW_DESC rv{};
        rv.Format = static_cast<DXGI_FORMAT>(format);
        rv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        D3D12_CPU_DESCRIPTOR_HANDLE h = g_rtvHeap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(i) * g_rtvInc;
        g_info.device->CreateRenderTargetView(g_images[i].texture, &rv, h);
    }
    g_uiW = uiW;
    g_uiH = uiH;
    const float ppt = ui::EyePixelsPerTangent(eyeW, tanL, tanR);
    Log("xr ui: the HUD quad %.2f x %.2f m at %.1f m (%.1f x %.1f deg, corners %.1f deg out%s%s); its image %ux%u "
        "(format %lld) from the game's %ux%u UI, at the eyes' %.0f px a tangent%s",
        static_cast<double>(g_quad.widthM), static_cast<double>(g_quad.heightM), static_cast<double>(g_quad.distanceM),
        static_cast<double>(g_quad.widthDeg), static_cast<double>(g_quad.heightDeg),
        static_cast<double>(g_quad.cornerDeg), g_quad.cornerLimited ? ", held to 35 deg corners" : "",
        g_quad.fovLimited ? ", narrowed to the headset's view" : "", g_quad.pxW, g_quad.pxH,
        static_cast<long long>(format), uiW, uiH, static_cast<double>(ppt),
        viewKnown ? "" : " (the headset's view not known yet: sized again once it is)");
    return true;
}

// The newest UI image into the swapchain. False: none new, or it could not be drawn.
bool DrawNewest(const screen::HalfView& view, uint32_t eyeW, float tanL, float tanR) {
    uisplit::Image image;
    if (!uisplit::TakeNewest(g_shownSeq, &image)) return false;
    const int li = g_next;
    bool ok = WaitXr(g_listFence[li], 1000) && EnsureSwapchain(image.width, image.height, view, eyeW, tanL, tanR);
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
        uisplit::DoneReading(image.slot, 0);
        return false;
    }
    g_next = (g_next + 1) % kLists;
    ID3D12GraphicsCommandList* list = g_lists[li].Get();
    g_allocators[li]->Reset();
    list->Reset(g_allocators[li].Get(), nullptr);
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = image.texture;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;  // slots pass between the queues in COMMON
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    list->ResourceBarrier(1, &b);
    // Swapchain images come and go in RENDER_TARGET (XR_KHR_D3D12_enable): drawn into as they are.
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = g_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<SIZE_T>(index) * g_rtvInc;
    g_convert.Record(list, image.texture, ui::SampledFormat(image.texture->GetDesc().Format, image.format), rtv,
                     g_quad.pxW, g_quad.pxH, uisplit::Settings().alpha, li);
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    list->ResourceBarrier(1, &b);
    const HRESULT hr = list->Close();
    if (SUCCEEDED(hr)) {
        ID3D12CommandList* lists[] = {list};
        g_info.queue->ExecuteCommandLists(1, lists);
    } else {
        static bool logged = false;
        if (!logged) {
            logged = true;
            Log("xr ui: the UI layer's list did not close (0x%08X)", static_cast<unsigned>(hr));
        }
    }
    g_info.queue->Signal(g_info.fence, ++*g_info.fenceValue);
    g_listFence[li] = *g_info.fenceValue;
    uisplit::DoneReading(image.slot, *g_info.fenceValue);
    XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    Check(xrReleaseSwapchainImage(g_swapchain, &release), "xrReleaseSwapchainImage");
    if (FAILED(hr)) return false;
    g_shownSeq = image.sequence;
    if (!g_haveImage) Log("xr ui: the game's UI is on its own quad in the headset");
    g_haveImage = true;
    return true;
}

void UpdatePanel(XrTime displayTime) {
    XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
    if (XR_FAILED(xrLocateSpace(g_info.view, g_info.local, displayTime, &head)) ||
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
    g_panel.follow.distanceM = g_quad.distanceM;
    g_panel.follow.dropM = 0.0f;  // its middle on the horizon (Genkō VR-UI-SINGLE-QUAD 4.4)
    g_panel.follow.pinned = g_info.pinned;
    g_panel.widthM = g_quad.widthM;
    g_panel.heightM = g_quad.heightM;
    if (g_panel.Update(at, dt) == panel::Event::Placed) {
        Log("xr ui: the HUD is placed %.1f m in front of the head, its middle at the eyes' height%s",
            static_cast<double>(g_quad.distanceM), g_info.pinned ? " (it stays there)" : " (it follows as the screen does)");
    }
}

}  // namespace

void Begin(const SessionInfo& info) {
    g_info = info;
    g_on = uisplit::Settings().mode == ui::Mode::On && info.device && info.queue && info.fence && info.fenceValue &&
           info.formats;
    if (!g_on) return;
    if (!g_event) g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_panel.follow.Reset();
    g_panelTime = 0;
    g_shownSeq = 0;
    g_lastNewMs = 0;
    g_sizedWithView = false;
    uisplit::SetReadFence(info.fence);
    Log("xr ui: the VR UI is on: the game's HUD goes on its own flat quad (%s alpha)",
        uisplit::Settings().alpha == ui::AlphaMode::Transmittance ? "transmittance" : "coverage");
}

const XrCompositionLayerBaseHeader* Frame(const XrFrameState& frame, const screen::HalfView& view, uint32_t eyeW,
                                          float tanL, float tanR, bool split) {
    if (!g_on) return nullptr;
    if (!split) {
        uisplit::SetWanted(false);  // the game's image keeps its UI (the theater screen)
        return nullptr;
    }
    // The split runs only while this layer can show the UI (refreshed each headset frame; ui/UiSplit.cpp lets it
    // lapse after 0.5 s without one, so a paused headset gives the monitor its HUD back).
    uisplit::SetWanted(!g_broken);  // never take the UI off the image when it cannot be shown here
    if (g_broken) return nullptr;
    const uint64_t now = GetTickCount64();
    if (DrawNewest(view, eyeW, tanL, tanR)) g_lastNewMs = now;
    if (!g_haveImage || g_swapchain == XR_NULL_HANDLE) return nullptr;
    UpdatePanel(frame.predictedDisplayTime);
    if (!frame.shouldRender || now - g_lastNewMs > kStaleMs || !g_panel.Placed()) return nullptr;
    const panel::PanelPose p = g_panel.Pose();
    g_layer = XrCompositionLayerQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    g_layer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;  // premultiplied (no UNPREMULTIPLIED bit)
    g_layer.space = g_info.local;
    g_layer.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    g_layer.subImage.swapchain = g_swapchain;
    g_layer.subImage.imageRect = {{0, 0}, {static_cast<int32_t>(g_quad.pxW), static_cast<int32_t>(g_quad.pxH)}};
    g_layer.subImage.imageArrayIndex = 0;
    g_layer.pose = XrPosef{{p.qx, p.qy, p.qz, p.qw}, {p.px, p.py, p.pz}};
    g_layer.size = {g_quad.widthM, g_quad.heightM};
    return reinterpret_cast<const XrCompositionLayerBaseHeader*>(&g_layer);
}

void End() {
    uisplit::SetWanted(false);
    if (!g_on) return;
    if (g_info.fenceValue) WaitXr(*g_info.fenceValue, 1000);
    DestroySwapchain();
    for (int i = 0; i < kLists; ++i) {
        g_lists[i].Reset();
        g_allocators[i].Reset();
        g_listFence[i] = 0;
    }
    g_convert.Reset();
    uisplit::SetReadFence(nullptr);
    g_on = false;
}

void Recentred() { g_panel.follow.Recentre(); }

}  // namespace rv::xrui
