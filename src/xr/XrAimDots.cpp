// The aim dots' headset side (xr/XrAimDots.h). One small swapchain holds both marks and both lines at every strength; it is drawn once
// (and again when their colours change) and shown from then on: a swapchain's last released image stays the one
// submitted (OpenXR 1.0, 10.1).
#include "xr/XrAimDots.h"

#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#define XR_USE_GRAPHICS_API_D3D12
#define XR_USE_PLATFORM_WIN32
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <algorithm>
#include <cstdio>
#include <string>

#include "aim/AimDots.h"
#include "aim/HandRayStore.h"
#include "common/Log.h"
#include "render/CamWrite.h"
#include "xr/StereoPose.h"
#include "xr/XrStereo.h"

namespace rv::xraimdots {
namespace {

using Microsoft::WRL::ComPtr;

constexpr UINT kWidth = aim::kAtlasW, kHeight = aim::kAtlasH;
constexpr UINT kPitch = (kWidth * 4 + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) / D3D12_TEXTURE_DATA_PITCH_ALIGNMENT *
                        D3D12_TEXTURE_DATA_PITCH_ALIGNMENT;

SessionInfo g_info;
HANDLE g_event = nullptr;
aim::DotConfig g_config;
FILETIME g_fileTime{};
bool g_hadFile = false;
uint64_t g_checkMs = 0;

XrSwapchain g_swapchain = XR_NULL_HANDLE;
std::vector<XrSwapchainImageD3D12KHR> g_images;
int64_t g_format = 0;
ComPtr<ID3D12Resource> g_upload;
ComPtr<ID3D12CommandAllocator> g_allocator;
ComPtr<ID3D12GraphicsCommandList> g_list;
uint64_t g_drawnFence = 0;
bool g_drawn = false;        // the swapchain holds the marks in g_drawnColour
uint32_t g_drawnColour[2] = {};
bool g_broken = false;       // logged once: no dots this session

XrCompositionLayerQuad g_layers[kMostLayers];
bool g_logged[2] = {};

bool WaitXr(uint64_t value, DWORD ms) {
    if (!g_info.fence || g_info.fence->GetCompletedValue() >= value) return true;
    g_info.fence->SetEventOnCompletion(value, g_event);
    WaitForSingleObject(g_event, ms);
    return g_info.fence->GetCompletedValue() >= value;
}

bool Broken(const char* what, long code) {
    Log("aim dots: %s failed (0x%08lX): no aim dots this session", what, static_cast<unsigned long>(code));
    g_broken = true;
    return false;
}

const std::wstring& FilePath() {
    static const std::wstring path = [] {
        wchar_t exe[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring p = exe;
        const size_t slash = p.find_last_of(L"\\/");
        p.resize(slash == std::wstring::npos ? 0 : slash + 1);
        return p + aim::kDotsFile;
    }();
    return path;
}

// Once a second, and only when the file changed.
void Reload(uint64_t nowMs) {
    if (g_checkMs && nowMs - g_checkMs < 1000) return;
    g_checkMs = nowMs;
    WIN32_FILE_ATTRIBUTE_DATA d{};
    const bool has = GetFileAttributesExW(FilePath().c_str(), GetFileExInfoStandard, &d) != 0;
    if (has == g_hadFile && (!has || CompareFileTime(&d.ftLastWriteTime, &g_fileTime) == 0)) return;
    g_hadFile = has;
    g_fileTime = d.ftLastWriteTime;
    aim::DotParse p;
    if (has) {
        FILE* f = _wfopen(FilePath().c_str(), L"rb");
        if (!f) {
            g_fileTime = {};  // being saved: again in a second
            return;
        }
        char buf[1024];
        const size_t n = fread(buf, 1, sizeof(buf), f);
        fclose(f);
        p = aim::ParseDots(std::string_view(buf, n));
    }
    g_config = p.config;
    Log("aim dots: %ls %s: %s, a dot %s, %.2f deg across, %.0f m along each barrel, a line of %.0f m from the muzzle at %.0f %%, drawn %s after its solve, "
        "fading from %.0f to %.0f deg off the look, on blades %s, colours %06X (left, a ring) and %06X (right, a dot)%s%s",
        aim::kDotsFile, has ? "read" : "is gone", g_config.on ? "on" : "off", g_config.dot ? "on" : "off",
        static_cast<double>(g_config.sizeDeg), static_cast<double>(g_config.distanceM), static_cast<double>(g_config.lineM),
        static_cast<double>(g_config.bright) * 100, g_config.late < 0 ? "as late as the arm" : g_config.late == 0 ? "0 frames" : g_config.late == 1 ? "1 frame" : "2 frames",
        static_cast<double>(g_config.fadeFromDeg), static_cast<double>(g_config.fadeToDeg), g_config.blades ? "too" : "not",
        g_config.colour[0], g_config.colour[1], p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str());
}

bool MakeSwapchain() {
    // An _SRGB format first (the runtime decodes it), then plain ones (read as linear): as xr/XrUi.cpp.
    for (int64_t want : {29, 91, 28, 87}) {
        if (std::find(g_info.formats->begin(), g_info.formats->end(), want) == g_info.formats->end()) continue;
        g_format = want;
        break;
    }
    if (!g_format) return Broken("finding an RGBA8 or BGRA8 swapchain format", 0);
    XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    info.format = g_format;
    info.sampleCount = 1;
    info.width = kWidth;
    info.height = kHeight;
    info.faceCount = info.arraySize = info.mipCount = 1;
    XrResult r = xrCreateSwapchain(g_info.session, &info, &g_swapchain);
    if (XR_FAILED(r)) {
        g_swapchain = XR_NULL_HANDLE;
        return Broken("xrCreateSwapchain", r);
    }
    uint32_t count = 0;
    xrEnumerateSwapchainImages(g_swapchain, 0, &count, nullptr);
    g_images.assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR});
    r = xrEnumerateSwapchainImages(g_swapchain, count, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(g_images.data()));
    if (XR_FAILED(r) || !count) return Broken("xrEnumerateSwapchainImages", r);

    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = static_cast<UINT64>(kPitch) * kHeight;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc = {1, 0};
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    HRESULT hr = g_info.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                        nullptr, IID_PPV_ARGS(&g_upload));
    if (SUCCEEDED(hr)) hr = g_info.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_allocator));
    if (SUCCEEDED(hr))
        hr = g_info.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_allocator.Get(), nullptr, IID_PPV_ARGS(&g_list));
    if (FAILED(hr)) return Broken("making the marks' buffer and list", hr);
    g_list->Close();
    return true;
}

// Both marks into the upload buffer, as the swapchain's format wants them.
bool FillUpload() {
    uint8_t* rows = nullptr;
    const D3D12_RANGE none{};
    if (FAILED(g_upload->Map(0, &none, reinterpret_cast<void**>(&rows)))) return false;
    const bool srgb = g_format == 29 || g_format == 91, bgra = g_format == 87 || g_format == 91;
    auto byte = [](float v) { return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    for (UINT y = 0; y < kHeight; ++y) {
        for (UINT x = 0; x < kWidth; ++x) {
            const aim::Texel t = aim::AtlasTexel(static_cast<int>(x), static_cast<int>(y), g_config.colour);
            const float c[3] = {srgb ? aim::ToSrgb(t.r) : t.r, srgb ? aim::ToSrgb(t.g) : t.g, srgb ? aim::ToSrgb(t.b) : t.b};
            uint8_t* p = rows + static_cast<size_t>(y) * kPitch + static_cast<size_t>(x) * 4;
            p[bgra ? 2 : 0] = byte(c[0]);
            p[1] = byte(c[1]);
            p[bgra ? 0 : 2] = byte(c[2]);
            p[3] = byte(t.a);
        }
    }
    g_upload->Unmap(0, nullptr);
    return true;
}

bool DrawMarks() {
    if (g_drawn && g_drawnColour[0] == g_config.colour[0] && g_drawnColour[1] == g_config.colour[1]) return true;
    if (g_swapchain == XR_NULL_HANDLE && !MakeSwapchain()) return false;
    if (!WaitXr(g_drawnFence, 100)) return g_drawn;  // the last drawing still runs: next headset frame
    if (!FillUpload()) return Broken("mapping the marks' buffer", 0);
    uint32_t index = 0;
    XrResult r = xrAcquireSwapchainImage(g_swapchain, nullptr, &index);
    if (XR_FAILED(r)) return Broken("xrAcquireSwapchainImage", r);
    XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wait.timeout = XR_INFINITE_DURATION;
    r = xrWaitSwapchainImage(g_swapchain, &wait);
    if (XR_FAILED(r)) return Broken("xrWaitSwapchainImage", r);
    HRESULT hr = g_allocator->Reset();
    if (SUCCEEDED(hr)) hr = g_list->Reset(g_allocator.Get(), nullptr);
    if (SUCCEEDED(hr)) {
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = g_images[index].texture;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;  // as images come and go (XR_KHR_D3D12_enable)
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        g_list->ResourceBarrier(1, &b);
        D3D12_TEXTURE_COPY_LOCATION to{}, from{};
        to.pResource = g_images[index].texture;
        to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        from.pResource = g_upload.Get();
        from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        from.PlacedFootprint.Footprint = {static_cast<DXGI_FORMAT>(g_format), kWidth, kHeight, 1, kPitch};
        g_list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
        g_list->ResourceBarrier(1, &b);
        hr = g_list->Close();
    }
    if (SUCCEEDED(hr)) {
        ID3D12CommandList* lists[] = {g_list.Get()};
        g_info.queue->ExecuteCommandLists(1, lists);
        g_info.queue->Signal(g_info.fence, ++*g_info.fenceValue);
        g_drawnFence = *g_info.fenceValue;
    }
    XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    r = xrReleaseSwapchainImage(g_swapchain, &release);
    if (FAILED(hr)) return Broken("drawing the marks", hr);
    if (XR_FAILED(r)) return Broken("xrReleaseSwapchainImage", r);
    g_drawnColour[0] = g_config.colour[0];
    g_drawnColour[1] = g_config.colour[1];
    g_drawn = true;
    return true;
}

}  // namespace

void Begin(const SessionInfo& info) {
    g_info = info;
    g_broken = !(info.device && info.queue && info.fence && info.fenceValue && info.formats);
    if (!g_event) g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_checkMs = 0;
    g_logged[0] = g_logged[1] = false;
}

int Frame(bool show, uint64_t shownHeadFrame, uint64_t shownGameFrame, const XrCompositionLayerBaseHeader* out[kMostLayers]) {
    if (g_broken) return 0;
    Reload(GetTickCount64());
    if (!g_config.on || !show) return 0;
    stereo::HeadSnapshot head;
    if (!xrstereo::ReadPose(&head) || !head.valid || !DrawMarks()) return 0;
    int count = 0;
    for (int hand = 0; hand < 2; ++hand) {
        aim::ViewRay ray;
        if (!aim::ViewRayFor(hand, shownHeadFrame, shownGameFrame, &ray, g_config.late) || (ray.blade && !g_config.blades)) continue;
        const float raised = aim::Raised(ray, head.head, g_config);  // 0: the gun hangs down, or points far off to the side
        const int lineLevel = aim::LevelFor(raised * g_config.bright), dotLevel = aim::LevelFor(raised);
        auto add = [&](int cell, int level, const stereo::Pose& pose, float w, float h) {
            XrCompositionLayerQuad& q = g_layers[count];
            q = XrCompositionLayerQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
            q.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;  // premultiplied
            q.space = g_info.local;
            q.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
            q.subImage.swapchain = g_swapchain;
            q.subImage.imageRect = {{cell * aim::kMarkPx, level * aim::kMarkPx}, {aim::kMarkPx, aim::kMarkPx}};
            q.pose = XrPosef{{pose.q.x, pose.q.y, pose.q.z, pose.q.w}, {pose.p.x, pose.p.y, pose.p.z}};
            q.size = {w, h};
            out[count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&q);
        };
        if (g_config.lineM > 0 && lineLevel >= 0) {
            const aim::LinePlace l = aim::PlaceLine(ray, head.head, g_config.lineM, camwrite::EyeScale());
            if (l.lengthM > 0 && std::isfinite(l.widthM)) add(2 + hand, lineLevel, l.pose, l.widthM, l.lengthM);
        }
        if (!g_config.dot || dotLevel < 0) continue;
        float metres = g_config.distanceM;
        const bool hit = aim::HitDistance(hand, &metres);
        const aim::DotPlace d = aim::PlaceDot(ray, head.head, metres, camwrite::EyeScale(), g_config.sizeDeg);
        if (!(d.sizeM > 0) || !std::isfinite(d.sizeM)) continue;
        add(hand, dotLevel, d.pose, d.sizeM, d.sizeM);
        if (!g_logged[hand]) {
            g_logged[hand] = true;
            Log("aim dots: the %s gun's mark shows at (%.1f, %.1f, %.1f) in LOCAL, %.1f m from the head (%s %.0f m along the "
                "barrel; %.2f AC metres to one of the player's)",
                hand == 0 ? "left" : "right", static_cast<double>(d.pose.p.x), static_cast<double>(d.pose.p.y),
                static_cast<double>(d.pose.p.z), static_cast<double>(d.distanceM), hit ? "the ray's hit," : "fixed,",
                static_cast<double>(metres), static_cast<double>(camwrite::EyeScale()));
        }
    }
    return count;
}

void End() {
    if (g_swapchain != XR_NULL_HANDLE) {
        WaitXr(*g_info.fenceValue, 1000);
        xrDestroySwapchain(g_swapchain);
        g_swapchain = XR_NULL_HANDLE;
    }
    g_images.clear();
    g_upload.Reset();
    g_list.Reset();
    g_allocator.Reset();
    g_format = 0;
    g_drawn = false;
    g_drawnFence = 0;
    g_broken = true;  // until the next Begin
}

}  // namespace rv::xraimdots
