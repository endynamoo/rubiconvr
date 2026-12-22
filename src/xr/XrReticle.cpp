// The reticle's own layer (xr/XrReticle.h, docs/VR-UI.md 3c).
#include "xr/XrReticle.h"

#include <windows.h>
#include <wrl/client.h>

#define XR_USE_GRAPHICS_API_D3D12
#define XR_USE_PLATFORM_WIN32
#include <openxr/openxr_platform.h>

#include <vector>

#include "common/Log.h"

namespace rv::xrreticle {
namespace {

using Microsoft::WRL::ComPtr;

xrui::SessionInfo g_info;
HANDLE g_event = nullptr;
XrSwapchain g_swapchain = XR_NULL_HANDLE;
std::vector<XrSwapchainImageD3D12KHR> g_images;
ComPtr<ID3D12DescriptorHeap> g_rtvs;
UINT g_step = 0;
uint32_t g_w = 0, g_h = 0;
int64_t g_format = 0;
bool g_broken = false;  // logged once: no layer this session
bool g_drawn = false;
XrCompositionLayerQuad g_layer{XR_TYPE_COMPOSITION_LAYER_QUAD};

bool Check(XrResult r, const char* what) {
    if (XR_SUCCEEDED(r)) return true;
    if (!g_broken) Log("xr ui: the reticle's layer: %s failed (%d): the reticle stays on the panel", what, static_cast<int>(r));
    g_broken = true;
    return false;
}

void Destroy() {
    g_drawn = false;
    if (g_swapchain != XR_NULL_HANDLE) {
        const uint64_t last = *g_info.fenceValue;
        if (g_info.fence->GetCompletedValue() < last) {
            g_info.fence->SetEventOnCompletion(last, g_event);
            WaitForSingleObject(g_event, 1000);
        }
        xrDestroySwapchain(g_swapchain);
        g_swapchain = XR_NULL_HANDLE;
    }
    g_images.clear();
    g_rtvs.Reset();
    g_w = g_h = 0;
}

bool Make(uint32_t w, uint32_t h, int64_t format) {
    Destroy();
    XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    info.format = format;
    info.sampleCount = 1;
    info.width = w;
    info.height = h;
    info.faceCount = 1;
    info.arraySize = 1;
    info.mipCount = 1;
    if (!Check(xrCreateSwapchain(g_info.session, &info, &g_swapchain), "xrCreateSwapchain")) {
        g_swapchain = XR_NULL_HANDLE;
        return false;
    }
    uint32_t count = 0;
    xrEnumerateSwapchainImages(g_swapchain, 0, &count, nullptr);
    g_images.assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR});
    if (!Check(count ? xrEnumerateSwapchainImages(g_swapchain, count, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(g_images.data()))
                     : XR_ERROR_RUNTIME_FAILURE,
               "xrEnumerateSwapchainImages"))
        return false;
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = count;
    if (!Check(SUCCEEDED(g_info.device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&g_rtvs))) ? XR_SUCCESS : XR_ERROR_RUNTIME_FAILURE,
               "CreateDescriptorHeap"))
        return false;
    g_step = g_info.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    for (uint32_t i = 0; i < count; ++i) {
        D3D12_RENDER_TARGET_VIEW_DESC rv{};
        rv.Format = static_cast<DXGI_FORMAT>(format);
        rv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        D3D12_CPU_DESCRIPTOR_HANDLE at = g_rtvs->GetCPUDescriptorHandleForHeapStart();
        at.ptr += static_cast<SIZE_T>(i) * g_step;
        g_info.device->CreateRenderTargetView(g_images[i].texture, &rv, at);
    }
    g_w = w;
    g_h = h;
    g_format = format;
    return true;
}

}  // namespace

void Begin(const xrui::SessionInfo& info) {
    g_info = info;
    if (!g_event) g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_broken = false;
    g_drawn = false;
}

bool Acquire(uint32_t w, uint32_t h, int64_t format, D3D12_CPU_DESCRIPTOR_HANDLE* rtv) {
    if (g_broken || !w || !h) return false;
    if ((g_swapchain == XR_NULL_HANDLE || g_w != w || g_h != h || g_format != format) && !Make(w, h, format)) return false;
    uint32_t index = 0;
    if (!Check(xrAcquireSwapchainImage(g_swapchain, nullptr, &index), "xrAcquireSwapchainImage")) return false;
    XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wait.timeout = XR_INFINITE_DURATION;
    if (!Check(xrWaitSwapchainImage(g_swapchain, &wait), "xrWaitSwapchainImage")) return false;
    *rtv = g_rtvs->GetCPUDescriptorHandleForHeapStart();
    rtv->ptr += static_cast<SIZE_T>(index) * g_step;
    return true;
}

void Release(bool drawn, const ui::PxRect& shown, const ui::HeadView& at, float distanceM) {
    XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    g_drawn = Check(xrReleaseSwapchainImage(g_swapchain, &release), "xrReleaseSwapchainImage") && drawn;
    if (!g_drawn) return;
    const ui::HeadQuad q = ui::PlaceHead(at, shown, g_w, g_h, distanceM);
    g_layer = XrCompositionLayerQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    g_layer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;  // premultiplied, as the panel
    g_layer.space = g_info.view;
    g_layer.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    g_layer.subImage = {g_swapchain, {{shown.x, shown.y}, {shown.w, shown.h}}, 0};
    g_layer.pose = XrPosef{{0, 0, 0, 1}, {q.x, q.y, q.z}};
    g_layer.size = {q.widthM, q.heightM};
}

const XrCompositionLayerBaseHeader* Layer() {
    return g_drawn && !g_broken ? reinterpret_cast<const XrCompositionLayerBaseHeader*>(&g_layer) : nullptr;
}

void End() {
    if (g_info.session != XR_NULL_HANDLE) Destroy();
    g_info = {};
}

}  // namespace rv::xrreticle
