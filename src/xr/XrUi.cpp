// The VR UI's headset side (xr/XrUi.h, docs/VR-UI.md 3). The quad's rules are Genkō's (Genkō: Fallen Tsushima,
// endynamoo/tsushimavr, MIT, same author, origin/test/beta docs/VR-UI-SINGLE-QUAD.md: one flat quad, premultiplied
// BLEND_TEXTURE_SOURCE_ALPHA, sized from the headset, a filtered image rather than the game's full size); written
// here for Rubicon's ring (ui/UiSplit.h) and follow (xr/PanelFollow.h).
#include "xr/XrUi.h"
#include "common/Switches.h"

#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#define XR_USE_GRAPHICS_API_D3D12
#define XR_USE_PLATFORM_WIN32
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>

#include "common/Log.h"
#include "ui/HudCurve.h"
#include "ui/UiConvert.h"
#include "ui/UiMath.h"
#include "ui/UiSplit.h"
#include "xr/PanelFollow.h"
#include "xr/StereoPose.h"
#include "xr/XrReticle.h"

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
int64_t g_format = 0;           // the swapchain's format

// The layout: the curved HUD (a cylinder) or the flat quad, from the switch's layout words (re-read live).
struct Layout {
    bool curved = false;
    ui::HudQuad quad;
    ui::HudCylinder cyl;
    float tiltDeg = 0.0f;
    float distanceM = 0.0f;  // the follow's: the radius, or the quad's distance
    uint32_t pxW = 0, pxH = 0;
};
Layout g_layout;
ui::Config g_live;              // the switch's layout words as last read (the split's words stay uisplit's)
bool g_layoutDirty = false;     // the words changed: laid out again with the next UI image
FILETIME g_cfgTime{};
uint64_t g_cfgCheckMs = 0;
bool g_sizedWithView = false;
bool g_haveImage = false;
uint64_t g_shownSeq = 0;
uint64_t g_lastNewMs = 0;

panel::FloatingPanel g_panel;
XrTime g_panelTime = 0;
XrCompositionLayerQuad g_layer{XR_TYPE_COMPOSITION_LAYER_QUAD};
XrCompositionLayerCylinderKHR g_cylLayer{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};
bool g_loggedLayer = false;

// The reticle's own layer (ui/ReticleSplit.h): the last image drawn has the reticle cut out of the panel and on that layer.
ui::HeadGate g_gate;
bool g_cut = false;
bool g_cutShown = false;     // this frame
bool g_cutLogged = false;    // what the log said last
bool g_restOnHead = false;   // the reticle at rest is in the part that was cut out
ui::HeadView g_headView;
uint32_t g_headPx = 0;       // the width of its image
stereo::Quat g_head;         // where the head points as this frame is shown (LOCAL)
uint64_t g_cutLoggedMs = 0;
stereo::SeqBox<ui::HudPlace> g_place;  // for HudPlaceNow; the XR thread writes it
constexpr uint64_t kPlaceMaxAgeMs = 250;

// The layer goes to the headset at `pose` this frame. (No frame says it does not: the place grows old.)
void PublishPlace(const ui::LayerPose& pose) {
    ui::HudPlace h;
    h.shown = 1;
    h.curved = g_layout.curved ? 1u : 0u;
    h.pose = pose;
    h.radiusM = g_layout.cyl.radiusM;
    h.angleDeg = g_layout.cyl.angleDeg;
    h.widthM = g_layout.quad.widthM;
    h.heightM = g_layout.curved ? g_layout.cyl.heightM : g_layout.quad.heightM;
    h.headLocked = g_cut && g_restOnHead ? 1u : 0u;
    h.head = {g_head.x, g_head.y, g_head.z, g_head.w};
    h.reticle = g_headView;
    h.tickMs = GetTickCount64();
    g_place.Write(h);
}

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

// The layout for a UI image: the cylinder when the runtime has the layer and `curve` is on (the default), else the
// flat quad. Both take `scale` and `tilt`.
Layout MakeLayout(uint32_t uiW, uint32_t uiH, const screen::HalfView& view, uint32_t eyeW, float tanL, float tanR) {
    const ui::Config& c = g_live;
    Layout l;
    l.curved = g_info.cylinder && c.curve;
    const float scale = c.scale > 0.0f ? c.scale : 1.0f;
    if (l.curved) {
        ui::CurveSettings s;
        if (c.radiusM > 0.0f) s.radiusM = c.radiusM;
        if (c.angleDeg > 0.0f) s.angleDeg = c.angleDeg;
        if (c.tiltSet) s.tiltDeg = c.tiltDeg;
        s.scale = scale;
        l.cyl = ui::SizeCylinder(uiW, uiH, view, eyeW, tanL, tanR, s);
        l.tiltDeg = l.cyl.tiltDeg;
        l.distanceM = l.cyl.radiusM;
        l.pxW = l.cyl.pxW;
        l.pxH = l.cyl.pxH;
    } else {
        ui::HudSettings s;
        s.widthDeg = (c.widthDeg > 0.0f ? c.widthDeg : s.widthDeg) * scale;  // then held to 35 deg corners
        if (c.distanceM > 0.0f) s.distanceM = c.distanceM;
        l.quad = ui::SizeHud(uiW, uiH, view, eyeW, tanL, tanR, s);
        l.tiltDeg = c.tiltSet ? c.tiltDeg : ui::CurveSettings{}.tiltDeg;
        l.distanceM = l.quad.distanceM;
        l.pxW = l.quad.pxW;
        l.pxH = l.quad.pxH;
    }
    return l;
}

void LogLayout(uint32_t uiW, uint32_t uiH, float ppt, bool viewKnown, bool kept) {
    const char* later = viewKnown ? "" : " (the headset's view not known yet: sized again once it is)";
    const char* swap = kept ? ", the same swapchain" : "";
    if (g_layout.curved) {
        const ui::HudCylinder& c = g_layout.cyl;
        Log("xr ui: the HUD on a cylinder round the head: %.1f deg of arc at %.2f m (%.2f m of arc x %.2f m, %.1f deg "
            "tall), tilted %.1f deg down (top row %+.1f deg, bottom %+.1f deg, corners %.1f deg out)%s%s%s; its image "
            "%ux%u (format %lld) from the game's %ux%u UI, at the eyes' %.0f px a tangent%s%s",
            static_cast<double>(c.angleDeg), static_cast<double>(c.radiusM), static_cast<double>(c.arcM),
            static_cast<double>(c.heightM), static_cast<double>(c.heightDeg), static_cast<double>(c.tiltDeg),
            static_cast<double>(c.topDeg), static_cast<double>(c.bottomDeg), static_cast<double>(c.cornerDeg),
            c.asked ? ", the angle asked" : (c.densityLimited ? ", 1:1 with the eyes' pixels" : ""),
            c.fovLimited ? ", narrowed to the headset's view" : "", c.sourceLimited ? ", the UI's own width" : "",
            g_layout.pxW, g_layout.pxH, static_cast<long long>(g_format), uiW, uiH, static_cast<double>(ppt), later,
            swap);
        return;
    }
    const ui::HudQuad& q = g_layout.quad;
    Log("xr ui: the HUD quad %.2f x %.2f m at %.1f m (%.1f x %.1f deg, corners %.1f deg out%s%s), tilted %.1f deg "
        "down%s; its image %ux%u (format %lld) from the game's %ux%u UI, at the eyes' %.0f px a tangent%s%s",
        static_cast<double>(q.widthM), static_cast<double>(q.heightM), static_cast<double>(q.distanceM),
        static_cast<double>(q.widthDeg), static_cast<double>(q.heightDeg), static_cast<double>(q.cornerDeg),
        q.cornerLimited ? ", held to 35 deg corners" : "", q.fovLimited ? ", narrowed to the headset's view" : "",
        static_cast<double>(g_layout.tiltDeg),
        g_info.cylinder ? " (`curve off`)" : " (the runtime has no cylinder layer)", g_layout.pxW, g_layout.pxH,
        static_cast<long long>(g_format), uiW, uiH, static_cast<double>(ppt), later, swap);
}

// The swapchain at the HUD's size; made again when the UI's size changes or the headset's view becomes known, or
// the layout words change its size (else only the layout changes).
bool EnsureSwapchain(uint32_t uiW, uint32_t uiH, const screen::HalfView& view, uint32_t eyeW, float tanL, float tanR) {
    const bool viewKnown = view.tanH > 0.0f && eyeW > 0;
    if (g_swapchain != XR_NULL_HANDLE && g_uiW == uiW && g_uiH == uiH && (g_sizedWithView || !viewKnown) &&
        !g_layoutDirty) {
        return true;
    }
    const Layout next = MakeLayout(uiW, uiH, view, eyeW, tanL, tanR);
    g_layoutDirty = false;
    g_sizedWithView = viewKnown;
    const float ppt = ui::EyePixelsPerTangent(eyeW, tanL, tanR);
    if (g_swapchain != XR_NULL_HANDLE && g_uiW == uiW && g_uiH == uiH && next.pxW == g_layout.pxW &&
        next.pxH == g_layout.pxH) {
        g_layout = next;  // the same image size: only the layer's place and shape change
        LogLayout(uiW, uiH, ppt, viewKnown, true);
        return true;
    }
    DestroySwapchain();
    g_layout = next;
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
    info.width = g_layout.pxW;
    info.height = g_layout.pxH;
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
    g_format = format;
    LogLayout(uiW, uiH, ppt, viewKnown, false);
    return true;
}

// The reticle's part of an image, on its way to its own layer.
struct HeadPart {
    ui::Mask mask;
    ui::HeadView at;
    ui::PxRect rect;
    uint32_t w = 0, h = 0;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
};

// False: it stays on the panel.
bool BeginHead(const uisplit::Image& image, float pixelsPerTangent, HeadPart* p) {
    const ui::ReticleConfig& c = g_live.reticle;
    p->mask = ui::MakeMask(c, image.width, image.height, image.lock);
    p->at = {image.view, c.scale};
    const uint32_t want = ui::HeadPixels(p->at, image.width, pixelsPerTangent);
    // A lens that changes a little does not make the swapchain anew.
    if (!g_headPx || g_headPx > image.width || want > g_headPx + g_headPx / 8 || want < g_headPx - g_headPx / 8) g_headPx = want;
    p->w = g_headPx;
    p->h = static_cast<uint32_t>(static_cast<float>(p->w) * static_cast<float>(image.height) / static_cast<float>(image.width) + 0.5f);
    p->rect = ui::HeadBounds(p->mask, p->w, p->h);
    return p->rect.w > 0 && p->rect.h > 0 && xrreticle::Acquire(p->w, p->h, g_format, &p->rtv);
}

void LogCut(bool cut, const HeadPart& p, const uisplit::Image& image) {
    const uint64_t now = GetTickCount64();
    if (cut == g_cutLogged || now - g_cutLoggedMs < 1000) return;
    g_cutLogged = cut;
    g_cutLoggedMs = now;
    if (!cut) {
        Log("xr ui: the reticle is on the panel again (%s)", image.scene ? "not in play" : "the game draws no scene: a menu");
        return;
    }
    const ui::ReticleConfig& c = g_live.reticle;
    Log("xr ui: the reticle is on its own layer, locked to the head: the picture's %.3f x %.3f tangents x %.2f at %.0f m, seen %+.1f "
        "deg over straight ahead; region %.3f %.3f %.3f %.3f, messages %.3f %.3f %.3f %.3f and hints %.3f %.3f %.3f %.3f to the panel, follow %s; %dx%d of %ux%u px",
        static_cast<double>(image.view.r - image.view.l), static_cast<double>(image.view.t - image.view.b), static_cast<double>(c.scale),
        static_cast<double>(c.distanceM), static_cast<double>(std::atan(p.at.Y(ui::kReticleRestV)) / ui::kDeg),
        static_cast<double>(c.region.l), static_cast<double>(c.region.t), static_cast<double>(c.region.r), static_cast<double>(c.region.b),
        static_cast<double>(c.messages.l), static_cast<double>(c.messages.t), static_cast<double>(c.messages.r),
        static_cast<double>(c.messages.b), static_cast<double>(c.hints.l), static_cast<double>(c.hints.t), static_cast<double>(c.hints.r),
        static_cast<double>(c.hints.b), c.follow ? "on" : "off", p.rect.w, p.rect.h, p.w, p.h);
}

// The newest UI image into the swapchain, and the reticle's part into its own. False: none new, or it could not be drawn.
bool DrawNewest(const screen::HalfView& view, uint32_t eyeW, float tanL, float tanR, bool play) {
    uisplit::Image image;
    if (!uisplit::TakeNewest(g_shownSeq, &image)) return false;
    const bool wantCut = g_gate.Image(play && g_live.reticle.head && image.view.Known(), image.scene);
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
    const DXGI_FORMAT sampled = ui::SampledFormat(image.texture->GetDesc().Format, image.format);
    const ui::AlphaMode alpha = uisplit::Settings().alpha;
    HeadPart part;
    const bool cut = wantCut && BeginHead(image, ui::EyePixelsPerTangent(eyeW, tanL, tanR), &part);
    g_convert.Record(list, image.texture, sampled, rtv, g_layout.pxW, g_layout.pxH, alpha, li,
                     cut ? ui::Part::Panel : ui::Part::Whole, part.mask);
    if (cut) g_convert.Record(list, image.texture, sampled, part.rtv, part.w, part.h, alpha, li, ui::Part::Head, part.mask, &part.rect);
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
    if (cut) xrreticle::Release(SUCCEEDED(hr), part.rect, part.at, g_live.reticle.distanceM);
    if (FAILED(hr)) return false;
    LogCut(cut, part, image);
    g_cut = cut;
    g_headView = part.at;
    g_restOnHead = cut && ui::HeadShare(part.mask, ui::kReticleRestU, ui::kReticleRestV) > 0.5f;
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
    g_head = {h.orientation.x, h.orientation.y, h.orientation.z, h.orientation.w};
    const panel::Head at = panel::HeadFromPose(h.position.x, h.position.y, h.position.z, h.orientation.x,
                                               h.orientation.y, h.orientation.z, h.orientation.w);
    const float dt = (g_panelTime && displayTime > g_panelTime)
                         ? static_cast<float>(static_cast<double>(displayTime - g_panelTime) * 1e-9)
                         : 0.0f;
    g_panelTime = displayTime;
    g_panel.follow.distanceM = g_layout.distanceM;
    g_panel.follow.dropM = 0.0f;  // the turning point at the eyes' height; the tilt lowers the HUD (ui/HudCurve.h)
    g_panel.follow.pinned = g_info.pinned;
    g_panel.widthM = g_layout.curved ? g_layout.cyl.arcM : g_layout.quad.widthM;
    g_panel.heightM = g_layout.curved ? g_layout.cyl.heightM : g_layout.quad.heightM;
    if (g_panel.Update(at, dt) == panel::Event::Placed) {
        Log("xr ui: the HUD is placed %.1f m in front of the head, its middle %.1f deg below the eyes' height%s",
            static_cast<double>(g_layout.distanceM), static_cast<double>(g_layout.tiltDeg),
            g_info.pinned ? " (it stays there)" : " (it follows as the screen does)");
    }
}

// The switch's layout words, live (once a second, only when the file changed): the next UI image is laid out
// again with them. The split's own words (on / off / watch, coverage) are read once at start.
void ReloadLive(uint64_t nowMs) {
    if (nowMs - g_cfgCheckMs < 1000) return;
    g_cfgCheckMs = nowMs;
    const std::wstring& path = uisplit::ConfigPath();
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (path.empty() || !switches::Attributes(path, &d)) return;
    if (CompareFileTime(&d.ftLastWriteTime, &g_cfgTime) == 0) return;
    g_cfgTime = d.ftLastWriteTime;
    std::string text;
    if (!switches::Read(path, &text)) {
        g_cfgTime = {};  // being saved: again in a second
        return;
    }
    const ui::Config c = ui::ParseConfig(text, true);
    if (c.curve == g_live.curve && c.radiusM == g_live.radiusM && c.angleDeg == g_live.angleDeg &&
        c.scale == g_live.scale && c.tiltSet == g_live.tiltSet && c.tiltDeg == g_live.tiltDeg &&
        c.widthDeg == g_live.widthDeg && c.distanceM == g_live.distanceM && c.reticle == g_live.reticle) {
        return;
    }
    if (!(c.reticle == g_live.reticle)) {
        g_live.reticle = c.reticle;
        g_cutLogged = false;  // said again, with the new words
        g_cutLoggedMs = 0;
        Log("xr ui: the reticle goes on %s", c.reticle.head ? "its own layer in play" : "the panel (`reticle panel`)");
    }
    g_live.curve = c.curve;
    g_live.radiusM = c.radiusM;
    g_live.angleDeg = c.angleDeg;
    g_live.scale = c.scale;
    g_live.tiltSet = c.tiltSet;
    g_live.tiltDeg = c.tiltDeg;
    g_live.widthDeg = c.widthDeg;
    g_live.distanceM = c.distanceM;
    g_layoutDirty = true;
    Log("xr ui: %ls changed: curve %s, radius %.2f, angle %.1f, scale %.2f, tilt %s%.1f, size %.1f, distance %.2f "
        "(0: the default); the HUD is laid out again",
        ui::kVrUiFile, c.curve ? "on" : "off", static_cast<double>(c.radiusM), static_cast<double>(c.angleDeg),
        static_cast<double>(c.scale), c.tiltSet ? "" : "(default) ", static_cast<double>(c.tiltDeg),
        static_cast<double>(c.widthDeg), static_cast<double>(c.distanceM));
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
    g_live = uisplit::Settings();
    g_layoutDirty = false;
    g_loggedLayer = false;
    g_gate = {};
    g_cut = g_cutShown = g_cutLogged = false;
    g_headPx = 0;
    xrreticle::Begin(info);
    g_cfgCheckMs = GetTickCount64();
    {
        WIN32_FILE_ATTRIBUTE_DATA d{};
        const std::wstring& path = uisplit::ConfigPath();
        if (!path.empty() && switches::Attributes(path, &d)) g_cfgTime = d.ftLastWriteTime;
    }
    uisplit::SetReadFence(info.fence);
    const char* shape = !g_live.curve ? "a flat quad (`curve off`)"
                        : info.cylinder ? "a cylinder round the head (XR_KHR_composition_layer_cylinder)"
                                        : "a flat quad (the runtime has no cylinder layer)";
    Log("xr ui: the VR UI is on: the game's HUD goes on %s (%s alpha), the reticle on %s; the layout words are read live", shape,
        uisplit::Settings().alpha == ui::AlphaMode::Transmittance ? "transmittance" : "coverage",
        g_live.reticle.head ? "a layer of its own in play, locked to the head" : "the same (`reticle panel`)");
}

const XrCompositionLayerBaseHeader* Frame(const XrFrameState& frame, const screen::HalfView& view, uint32_t eyeW,
                                          float tanL, float tanR, bool split, bool play) {
    g_cutShown = false;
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
    ReloadLive(now);
    if (DrawNewest(view, eyeW, tanL, tanR, play)) g_lastNewMs = now;
    if (!g_haveImage || g_swapchain == XR_NULL_HANDLE) return nullptr;
    UpdatePanel(frame.predictedDisplayTime);
    if (!frame.shouldRender || now - g_lastNewMs > kStaleMs || !g_panel.Placed()) return nullptr;
    g_cutShown = g_cut;  // both or none: the panel's image has a hole where the reticle was
    const panel::PanelFollow& f = g_panel.follow;
    const XrSwapchainSubImage sub{
        g_swapchain, {{0, 0}, {static_cast<int32_t>(g_layout.pxW), static_cast<int32_t>(g_layout.pxH)}}, 0};
    if (g_layout.curved) {
        // XR_KHR_composition_layer_cylinder: the pose is the cylinder's centre (the head's turning point), its axis
        // the pose's +Y, the visible section centred on its -Z (ui/HudCurve.h CylinderPose).
        const ui::LayerPose p = ui::CylinderPose(f.ox, f.oy, f.oz, f.yaw, g_layout.tiltDeg);
        g_cylLayer = XrCompositionLayerCylinderKHR{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};
        g_cylLayer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;  // premultiplied
        g_cylLayer.space = g_info.local;
        g_cylLayer.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        g_cylLayer.subImage = sub;
        g_cylLayer.pose = XrPosef{{p.q.x, p.q.y, p.q.z, p.q.w}, {p.px, p.py, p.pz}};
        g_cylLayer.radius = g_layout.cyl.radiusM;
        g_cylLayer.centralAngle = g_layout.cyl.angleDeg * ui::curve::kDeg;
        g_cylLayer.aspectRatio = g_layout.cyl.aspectRatio;
        if (!g_loggedLayer) {
            g_loggedLayer = true;
            Log("xr ui: the HUD is a cylinder layer: centre (%.2f, %.2f, %.2f), radius %.2f m, central angle %.3f rad, "
                "aspect %.3f; if it shows behind you or inside out, the runtime reads the pose another way",
                static_cast<double>(p.px), static_cast<double>(p.py), static_cast<double>(p.pz),
                static_cast<double>(g_cylLayer.radius), static_cast<double>(g_cylLayer.centralAngle),
                static_cast<double>(g_cylLayer.aspectRatio));
        }
        PublishPlace(p);
        return reinterpret_cast<const XrCompositionLayerBaseHeader*>(&g_cylLayer);
    }
    const ui::LayerPose p = ui::QuadPose(f.ox, f.oy, f.oz, f.yaw, g_layout.tiltDeg, g_layout.distanceM);
    g_layer = XrCompositionLayerQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    g_layer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;  // premultiplied (no UNPREMULTIPLIED bit)
    g_layer.space = g_info.local;
    g_layer.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    g_layer.subImage = sub;
    g_layer.pose = XrPosef{{p.q.x, p.q.y, p.q.z, p.q.w}, {p.px, p.py, p.pz}};
    g_layer.size = {g_layout.quad.widthM, g_layout.quad.heightM};
    PublishPlace(p);
    return reinterpret_cast<const XrCompositionLayerBaseHeader*>(&g_layer);
}

bool Curved() { return g_live.curve; }

const XrCompositionLayerBaseHeader* ReticleLayer() { return g_cutShown ? xrreticle::Layer() : nullptr; }

bool ReticleCut(ui::ReticleConfig* words) {
    *words = g_live.reticle;
    return ReticleLayer() != nullptr;
}

void End() {
    uisplit::SetWanted(false);
    if (!g_on) return;
    if (g_info.fenceValue) WaitXr(*g_info.fenceValue, 1000);
    xrreticle::End();
    g_cut = g_cutShown = false;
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

bool HudPlaceNow(ui::HudPlace* out) {
    return g_place.Read(out) && out->shown && GetTickCount64() - out->tickMs <= kPlaceMaxAgeMs;
}

}  // namespace rv::xrui
