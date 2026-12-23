// Native stereo's headset side: see xr/XrStereo.h. The projection layer, its per-eye swapchains and
// the copy follow Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
// src/xr/HeadTracking.cpp (its projection layer: two XrCompositionLayerProjectionView, each with the
// view located for the frame) and docs/NATIVE-STEREO.md B12-C (images keyed by frame id, the pose an
// image was rendered with submitted with it), rewritten here around an eye source (EyeSource.h).
#include "xr/XrStereo.h"
#include "common/Switches.h"

#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#define XR_USE_GRAPHICS_API_D3D12
#define XR_USE_PLATFORM_WIN32
#include <openxr/openxr_platform.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>

#include "camwrite/StereoConfig.h"
#include "common/Log.h"
#include "director/DirectorLive.h"
#include "flicker/FlickerMeter.h"
#include "render/FramePace.h"
#include "upscale/StereoUpscale.h"
#include "ui/UiSplit.h"
#include "xr/GameEyeSource.h"
#include "xr/PanelFollow.h"
#include "xr/ScreenMath.h"
#include "xr/StereoKeying.h"
#include "xr/StereoMath.h"
#include "xr/StereoTestSource.h"

namespace rv::xrstereo {
namespace {

using Microsoft::WRL::ComPtr;
using stereo::EyeView;

constexpr int kLists = 3;
static_assert(kLists == upscale::eyes::kListSlots, "the upscaler keeps one set of descriptors and timestamps per list");
constexpr uint64_t kStatsMs = 5000;

bool g_testOn = false;
bool g_gameOn = false;  // rubiconvr_stereo.txt: the game's own images (M2 P3, alternate-eye rendering)
bool g_fixed = false;  // rubiconvr_screen_fixed.txt: the test wall stays where it is placed
stereo::SeqBox<stereo::HeadSnapshot> g_pose;

SessionInfo g_info;
bool g_active = false;      // the session has the stereo path (switch on, stereo views)
int g_scale = stereo::kScaleDefault;
stereo::EyeSize g_size;
uint64_t g_frameId = 0;
bool g_poseLogged = false;

std::unique_ptr<stereo::EyeSource> g_source;

struct EyeChain {
    XrSwapchain chain = XR_NULL_HANDLE;
    std::vector<XrSwapchainImageD3D12KHR> images;
};
EyeChain g_chains[2];
int64_t g_chainFormat = 0;      // the swapchains' (runtime) format
int64_t g_chainGameFormat = 0;  // the image format they were made for
uint32_t g_chainW = 0, g_chainH = 0;  // their size: the eye size (test pattern) or the game image's (P3)
bool g_chainRefused = false;

ComPtr<ID3D12CommandAllocator> g_allocators[kLists];
ComPtr<ID3D12GraphicsCommandList> g_lists[kLists];
uint64_t g_listFence[kLists] = {};
int g_nextList = 0;
HANDLE g_event = nullptr;

stereo::EyePair g_shown;   // the pair in the swapchains (its views are what the layer submits)
XrCompositionLayerProjectionView g_projViews[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},
                                                   {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
XrCompositionLayerProjection g_layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
bool g_firstShown = false;
stereo::PairHold g_hold;    // the last pair stays up, or M1's flat screen shows (xr/PairHold.h)
stereo::PairCounts g_held;  // this second's headset frames (the log)
uint64_t g_heldAt = 0;
bool g_live = false;        // the layer has a pair to show (not stale), whether or not this frame renders
bool g_newPair = false;     // this headset frame put a new pair in the swapchains
int64_t g_newPairAge = -1;  // ... drawn with the pose published this many headset frames ago (-1: not known)
uint64_t g_shownHeadFrame = 0;  // the shown pair's headset frame of that pose (0: not known)
uint64_t g_shownGameFrame = 0;  // ... and its game frame

uint64_t g_statsAt = 0, g_pairs = 0, g_layers = 0, g_maxAge = 0, g_untracked = 0;

bool Ok(XrResult r, const char* what) {
    if (XR_SUCCEEDED(r)) return true;
    Log("xr stereo: %s failed (%d)", what, static_cast<int>(r));
    return false;
}

bool WaitFence(uint64_t value, DWORD ms) {
    if (!g_info.fence || g_info.fence->GetCompletedValue() >= value) return true;
    g_info.fence->SetEventOnCompletion(value, g_event);
    WaitForSingleObject(g_event, ms);
    return g_info.fence->GetCompletedValue() >= value;
}

stereo::Pose ToPose(const XrPosef& p) {
    return {{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w}, {p.position.x, p.position.y, p.position.z}};
}
XrPosef ToXr(const stereo::Pose& p) { return {{p.q.x, p.q.y, p.q.z, p.q.w}, {p.p.x, p.p.y, p.p.z}}; }
stereo::Fov ToFov(const XrFovf& f) { return {f.angleLeft, f.angleRight, f.angleUp, f.angleDown}; }
XrFovf ToXr(const stereo::Fov& f) { return {f.angleLeft, f.angleRight, f.angleUp, f.angleDown}; }

int ReadScale() {
    wchar_t dir[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH)) return stereo::kScaleDefault;
    const std::wstring path = std::wstring(dir) + L"\\RubiconVR\\launcher.ini";
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return stereo::kScaleDefault;
    std::string text;
    char buf[1024];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0 && text.size() < 65536) text.append(buf, n);
    std::fclose(f);
    return stereo::ScaleFromIni(text);
}

void DestroyChains() {
    for (EyeChain& c : g_chains) {
        if (c.chain != XR_NULL_HANDLE) xrDestroySwapchain(c.chain);
        c.chain = XR_NULL_HANDLE;
        c.images.clear();
    }
    g_chainFormat = 0;
    g_chainW = g_chainH = 0;
    g_shown = {};
    g_shownHeadFrame = 0;
    g_shownGameFrame = 0;
}

// Two swapchains of `w` x `h` (the per-eye size for the test pattern, the game image's for the game's
// images), in the image's family (sRGB first: ScreenMath ChooseFormat).
bool EnsureChains(int64_t gameFormat, uint32_t w, uint32_t h) {
    if (g_chains[0].chain != XR_NULL_HANDLE && g_chainGameFormat == gameFormat && g_chainW == w && g_chainH == h)
        return true;
    if (g_chainRefused && g_chainGameFormat == gameFormat && g_chainW == w && g_chainH == h) return false;
    if (!w || !h) return false;
    WaitFence(*g_info.fenceValue, 1000);
    DestroyChains();
    g_chainGameFormat = gameFormat;
    g_chainW = w;
    g_chainH = h;
    g_chainRefused = true;
    const screen::FormatPick pick = screen::ChooseFormat(gameFormat, g_info.formats->data(),
                                                         static_cast<uint32_t>(g_info.formats->size()));
    if (!pick.format) {
        Log("xr stereo: the runtime offers no swapchain format for image format %lld: the stereo layer is off, "
            "M1's screen shows instead", static_cast<long long>(gameFormat));
        return false;
    }
    for (int e = 0; e < 2; ++e) {
        XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        info.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
        if (flicker::Asked()) info.usageFlags |= XR_SWAPCHAIN_USAGE_SAMPLED_BIT;  // the flicker meter reads them
        info.format = pick.format;
        info.sampleCount = 1;
        info.width = w;
        info.height = h;
        info.faceCount = 1;
        info.arraySize = 1;
        info.mipCount = 1;
        EyeChain& c = g_chains[e];
        if (!Ok(xrCreateSwapchain(g_info.session, &info, &c.chain), "xrCreateSwapchain (eye)")) {
            c.chain = XR_NULL_HANDLE;
            DestroyChains();
            Log("xr stereo: the stereo layer is off, M1's screen shows instead");
            return false;
        }
        uint32_t count = 0;
        xrEnumerateSwapchainImages(c.chain, 0, &count, nullptr);
        c.images.assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR});
        if (!count || !Ok(xrEnumerateSwapchainImages(c.chain, count, &count,
                                                     reinterpret_cast<XrSwapchainImageBaseHeader*>(c.images.data())),
                          "xrEnumerateSwapchainImages (eye)")) {
            DestroyChains();
            return false;
        }
    }
    g_chainFormat = pick.format;
    g_chainW = w;
    g_chainH = h;
    g_chainRefused = false;
    Log("xr stereo: two eye swapchains %ux%u format %lld (the image's %lld), %zu images each%s", w, h,
        static_cast<long long>(pick.format), static_cast<long long>(gameFormat),
        g_chains[0].images.size(), pick.washedOut ? "; read as linear, may look washed out" : "");
    return true;
}

bool MakeLists() {
    for (int i = 0; i < kLists; ++i) {
        HRESULT hr = g_info.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_allocators[i]));
        if (SUCCEEDED(hr))
            hr = g_info.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_allocators[i].Get(), nullptr,
                                                  IID_PPV_ARGS(&g_lists[i]));
        if (FAILED(hr)) {
            Log("xr stereo: no command list (0x%08X): the stereo layer is off", static_cast<unsigned>(hr));
            return false;
        }
        g_lists[i]->Close();
        g_listFence[i] = 0;
    }
    return true;
}

// Both eyes (LOCAL) and the head (VIEW in LOCAL) at `time`. Returns whether a view came back at all; `valid`:
// both eyes' poses are tracked.
bool LocateAt(XrTime time, EyeView out[2], stereo::Pose* head, bool* headValid, bool* valid) {
    XrViewLocateInfo info{XR_TYPE_VIEW_LOCATE_INFO};
    info.viewConfigurationType = g_info.viewConfig;
    info.displayTime = time;
    info.space = g_info.local;
    XrViewState state{XR_TYPE_VIEW_STATE};
    XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    uint32_t count = 0;
    if (XR_FAILED(xrLocateViews(g_info.session, &info, &state, 2, &count, views)) || count < 1) return false;
    const XrView& r = views[count > 1 ? 1 : 0];
    out[0] = {ToPose(views[0].pose), ToFov(views[0].fov)};
    out[1] = {ToPose(r.pose), ToFov(r.fov)};
    *valid = (state.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT) &&
             (state.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) && count == 2;
    *headValid = false;
    if (g_info.view != XR_NULL_HANDLE) {
        XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
        if (XR_SUCCEEDED(xrLocateSpace(g_info.view, g_info.local, time, &loc)) &&
            (loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) &&
            (loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) {
            *head = ToPose(loc.pose);
            *headValid = true;
        }
    }
    return true;
}

// Locates both eyes and the head for this frame and publishes them. Returns whether both eyes'
// poses are valid. `out` is always this headset frame's own views.
//
// What the game's camera gets (the snapshot): with the frame pacing locked (render/FramePace.h), the image the
// game draws from this snapshot reaches the headset a known number of headset frames later (the engine's
// pipeline, measured from the pairs shown: pace::PoseAheadFrames); the poses are then located for THAT frame's
// display time, this frame's + that many periods, so each game frame is drawn with the pose predicted for the
// headset frame that shows it. The image is submitted with the pose it was drawn with, as always
// (StereoKeying.h). Not locked, or `ahead off` in rubiconvr_pace.txt: this frame's own time, as before.
bool LocateAndPublish(const XrFrameState& frame, EyeView out[2]) {
    stereo::Pose head;
    bool headValid = false, valid = false;
    if (!LocateAt(frame.predictedDisplayTime, out, &head, &headValid, &valid)) return false;
    EyeView game[2] = {out[0], out[1]};
    stereo::Pose gameHead = head;
    bool gameHeadValid = headValid;
    XrTime gameTime = frame.predictedDisplayTime;
    const int ahead = frame.predictedDisplayPeriod > 0 ? pace::PoseAheadFrames() : 0;
    if (ahead > 0 && valid) {
        EyeView later[2];
        stereo::Pose laterHead;
        bool laterHeadValid = false, laterValid = false;
        const XrTime t = frame.predictedDisplayTime + ahead * frame.predictedDisplayPeriod;
        if (LocateAt(t, later, &laterHead, &laterHeadValid, &laterValid) && laterValid) {
            game[0] = later[0];
            game[1] = later[1];
            gameHead = laterHead;
            gameHeadValid = laterHeadValid;
            gameTime = t;
        }
    }
    const stereo::HeadSnapshot snap = stereo::MakeSnapshot(g_frameId, gameTime, frame.predictedDisplayPeriod, game[0],
                                                           game[1], gameHead, gameHeadValid, valid, g_size);
    g_pose.Write(snap);
    if (valid && !g_poseLogged) {
        g_poseLogged = true;
        Log("xr stereo: poses published for the game's camera: IPD %.1f mm; eye offsets in the head (mm) L %.1f %.1f "
            "%.1f, R %.1f %.1f %.1f; fov (deg) L %.1f/%.1f/%.1f/%.1f R %.1f/%.1f/%.1f/%.1f (left/right/up/down); "
            "eye size %ux%u (recommended %ux%u x %d%%)",
            snap.ipdM * 1000.0, snap.eyeOffset[0].x * 1000.0, snap.eyeOffset[0].y * 1000.0, snap.eyeOffset[0].z * 1000.0,
            snap.eyeOffset[1].x * 1000.0, snap.eyeOffset[1].y * 1000.0, snap.eyeOffset[1].z * 1000.0,
            out[0].fov.angleLeft / screen::kDeg, out[0].fov.angleRight / screen::kDeg, out[0].fov.angleUp / screen::kDeg,
            out[0].fov.angleDown / screen::kDeg, out[1].fov.angleLeft / screen::kDeg, out[1].fov.angleRight / screen::kDeg,
            out[1].fov.angleUp / screen::kDeg, out[1].fov.angleDown / screen::kDeg, g_size.width, g_size.height,
            g_info.recommendedW, g_info.recommendedH, g_scale);
    }
    return valid;
}

// Copies the source's pair into the two swapchains on `list`. Returns false (nothing acquired) when
// a swapchain image could not be had.
bool AcquireBoth(uint32_t index[2]) {
    for (int e = 0; e < 2; ++e) {
        if (!Ok(xrAcquireSwapchainImage(g_chains[e].chain, nullptr, &index[e]), "xrAcquireSwapchainImage (eye)")) {
            if (e == 1) {
                // eye 0 is acquired: it must be waited and released before the next acquire
                XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
                wait.timeout = XR_INFINITE_DURATION;
                xrWaitSwapchainImage(g_chains[0].chain, &wait);
                XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                xrReleaseSwapchainImage(g_chains[0].chain, &release);
            }
            return false;
        }
    }
    for (int e = 0; e < 2; ++e) {
        XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wait.timeout = XR_INFINITE_DURATION;
        if (!Ok(xrWaitSwapchainImage(g_chains[e].chain, &wait), "xrWaitSwapchainImage (eye)")) {
            // An acquired, unwaited image cannot be released: start over with new swapchains.
            WaitFence(*g_info.fenceValue, 1000);
            DestroyChains();
            g_chainGameFormat = -1;
            return false;
        }
    }
    return true;
}

void RecordCopy(ID3D12GraphicsCommandList* list, const stereo::EyeImage pair[2], const uint32_t index[2]) {
    D3D12_RESOURCE_BARRIER b[4]{};
    for (int e = 0; e < 2; ++e) {
        for (int k = 0; k < 2; ++k) {
            D3D12_RESOURCE_BARRIER& x = b[e * 2 + k];
            x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            x.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        }
        // Swapchain images come and go in RENDER_TARGET (XR_KHR_D3D12_enable); eye images in COMMON.
        b[e * 2].Transition.pResource = g_chains[e].images[index[e]].texture;
        b[e * 2].Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b[e * 2].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        b[e * 2 + 1].Transition.pResource = pair[e].texture;
        b[e * 2 + 1].Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
        b[e * 2 + 1].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    }
    list->ResourceBarrier(4, b);
    for (int e = 0; e < 2; ++e) {
        D3D12_TEXTURE_COPY_LOCATION to{};
        to.pResource = g_chains[e].images[index[e]].texture;
        to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION from{};
        from.pResource = pair[e].texture;
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        const UINT w = (std::min)(pair[e].width, g_chainW), h = (std::min)(pair[e].height, g_chainH);
        D3D12_BOX box{0, 0, 0, w, h, 1};
        list->CopyTextureRegion(&to, 0, 0, 0, &from, &box);
    }
    for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
    list->ResourceBarrier(4, b);
}

// The flicker meter's look at the pair just put into the swapchains (flicker/FlickerMeter.h; nothing without its file).
void MeasureFlicker(ID3D12GraphicsCommandList* list, int li, const stereo::EyeImage pair[2], const upscale::EyePlan plans[2],
                    bool upscaled, const uint32_t index[2]) {
    if (!flicker::meter::Busy()) return;
    flicker::EyeSource src[2];
    flicker::PairInfo info;
    info.gameFrame = pair[0].gameFrame;
    info.headFrame = g_frameId;
    info.haveCamera = pair[0].haveCamera;  // the camera of the pose it is shown with
    for (int i = 0; i < 16; ++i) info.world[i] = pair[0].camera[i];
    for (int e = 0; e < 2; ++e) {
        src[e] = {g_chains[e].images[index[e]].texture, D3D12_RESOURCE_STATE_RENDER_TARGET, g_chainFormat, g_chainW, g_chainH,
                  0, 0, g_chainW, g_chainH};
        const upscale::Tan4 t = upscale::TanOf(upscaled ? plans[e].fov : pair[e].view.fov);
        info.view[e] = {static_cast<float>(t.l), static_cast<float>(t.r), static_cast<float>(t.u), static_cast<float>(t.d)};
    }
    flicker::meter::Record(list, li, src, info);
}

}  // namespace

// Native stereo's switch is there (read at start: the layer's source is chosen once; `replay` and `eyes` change
// live, and the layer shows only while pairs come, the flat screen otherwise).
bool NativeEyes(const std::wstring& exeDir) {
    return switches::There(exeDir + camwrite::kNativeFile);
}

void Configure(const std::wstring& exeDir) {
    g_testOn = GetFileAttributesW((exeDir + kStereoTestFile).c_str()) != INVALID_FILE_ATTRIBUTES;
    g_gameOn = GetFileAttributesW((exeDir + camwrite::kStereoFile).c_str()) != INVALID_FILE_ATTRIBUTES;
    if (NativeEyes(exeDir)) {
        g_gameOn = true;
        g_testOn = false;
        Log("xr stereo: %ls: NATIVE STEREO on a projection layer while `eyes` is on (both eyes from the same game "
            "frame: the left drawn by the game, the right by the replay); the flat screen whenever no pairs come",
            camwrite::kNativeFile);
    } else if (g_gameOn) {
        Log("xr stereo: %ls: the GAME in stereo (alternate-eye rendering, a developer path: frame N the left eye, "
            "N+1 the right) on a projection layer; M1's screen shows whenever no new eye images come (menus, loading)%s",
            camwrite::kStereoFile, g_testOn ? "; the test pattern file is ignored" : "");
        g_testOn = false;
    } else if (g_testOn) {
        Log("xr stereo: %ls: the stereo test pattern on a projection layer replaces the VR screen", kStereoTestFile);
    }
    g_fixed = GetFileAttributesW((exeDir + panel::kScreenFixedFile).c_str()) != INVALID_FILE_ATTRIBUTES;
    // Each eye's image upscaled to the headset's per-eye size on its way in (rubiconvr_upscale.txt; the game's
    // images only, not the test pattern).
    if (g_gameOn) upscale::eyes::Configure(exeDir);
    if (g_gameOn) flicker::meter::Configure(exeDir);
}

void Recentred() {
    if (g_source) g_source->Recentre();
}

bool TestOn() { return g_testOn; }
bool GameOn() { return g_gameOn; }
bool Active() { return g_active; }
bool Live() { return g_active && g_live; }
bool NewPairThisFrame() { return g_newPair; }
int64_t NewPairPoseAge() { return g_newPairAge; }
uint64_t ShownHeadFrame() { return g_shownHeadFrame; }
uint64_t ShownGameFrame() { return g_shownGameFrame; }

bool ReadPose(stereo::HeadSnapshot* out) { return g_pose.Read(out); }

void Begin(const SessionInfo& info) {
    g_info = info;
    g_frameId = 0;
    g_poseLogged = false;
    g_active = false;
    g_firstShown = false;
    g_live = false;
    g_hold = {};
    g_held = {};
    g_heldAt = 0;
    g_shown = {};
    g_shownHeadFrame = 0;
    g_shownGameFrame = 0;
    g_chainGameFormat = 0;
    g_chainRefused = false;
    g_scale = ReadScale();
    g_size = stereo::PerEyeSize(info.recommendedW, info.recommendedH, g_scale);
    if (!g_event) g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_testOn && !g_gameOn) return;
    if (info.viewConfig != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO || !g_size.width) {
        Log("xr stereo: the runtime has no stereo view configuration (or no eye size): the stereo layer is off, "
            "M1's screen shows instead");
        return;
    }
    if (!info.device || !info.queue || !info.fence || !info.fenceValue || !info.formats || !MakeLists()) return;
    if (g_gameOn) {
        g_source = stereo::gameeyes::MakeSource();
        stereo::gameeyes::SetReadFence(info.fence);
        stereo::gameeyes::SetWanted(true);
        upscale::eyes::Begin(info.device, info.queue, info.fence, info.fenceValue);
        flicker::meter::Begin(info.device, info.queue, info.fence);
    } else {
        g_source = stereo::MakeTestPatternSource(g_fixed);
    }
    g_active = true;
    g_statsAt = GetTickCount64();
    g_pairs = g_layers = g_maxAge = g_untracked = 0;
    Log("xr stereo: on, source \"%s\": eye %ux%u = recommended %ux%u x %d%% (launcher.ini scale); one projection "
        "layer in LOCAL, each eye with the view its image was rendered with",
        g_source->Name(), g_size.width, g_size.height, info.recommendedW, info.recommendedH, g_scale);
}

const XrCompositionLayerBaseHeader* Frame(const XrFrameState& frame, int64_t gameFormat) {
    ++g_frameId;
    g_newPair = false;
    g_newPairAge = -1;
    EyeView views[2];
    const bool tracked = LocateAndPublish(frame, views);
    if (!g_active) return nullptr;
    if (!tracked) ++g_untracked;
    if (g_gameOn) upscale::eyes::Poll();

    const int64_t testFormat = gameFormat ? gameFormat : screen::kRgba8Unorm;
    if (frame.shouldRender && (g_gameOn || EnsureChains(testFormat, g_size.width, g_size.height))) {
        const int li = g_nextList;
        if (WaitFence(g_listFence[li], 1000)) {
            upscale::eyes::ListDone(li);
            g_nextList = (g_nextList + 1) % kLists;
            ID3D12GraphicsCommandList* list = g_lists[li].Get();
            g_allocators[li]->Reset();
            list->Reset(g_allocators[li].Get(), nullptr);
            if (tracked) {
                stereo::EyeFrameRequest req;
                req.frameId = g_frameId;
                req.displayTime = frame.predictedDisplayTime;
                req.eye[0] = views[0];
                req.eye[1] = views[1];
                req.width = g_size.width;
                req.height = g_size.height;
                req.format = testFormat;
                g_source->Request(req, {g_info.device, list});
            }
            stereo::EyeImage pair[2];
            uint32_t index[2] = {};
            bool newPair = g_source->NewestPair(g_shown.frameId, pair);
            upscale::EyePlan plans[2];
            bool upscaled = false;
            if (newPair) {
                // The game's images: the swapchains at the image's own size (each eye's FOV says what it covers),
                // or, upscaled (rubiconvr_upscale.txt, upscale/StereoUpscale.h), at the size each eye's own part of
                // its image is drawn at for the headset.
                const stereo::Fov headset[2] = {views[0].fov, views[1].fov};
                upscaled = g_gameOn && upscale::eyes::Plan(pair, headset, g_size.width, g_size.height, plans);
                bool chains = EnsureChains(pair[0].format, upscaled ? plans[0].outW : pair[0].width,
                                           upscaled ? plans[0].outH : pair[0].height);
                if (upscaled && !chains) upscale::eyes::SwapchainRefused(plans[0].outW, plans[0].outH);
                if (upscaled && (!chains || !upscale::eyes::Prepare(plans, pair[0].format, g_chainFormat))) {
                    upscaled = false;  // logged: this pair as it is (and the next, until the file changes)
                    chains = EnsureChains(pair[0].format, pair[0].width, pair[0].height);
                }
                if (!chains || !AcquireBoth(index)) {
                    g_source->DoneReading(pair, 0);  // not read: the slots are free again
                    newPair = false;
                }
            }
            if (newPair && upscaled) {
                // Per eye on this (the XR, high-priority) queue: EASU + RCAS or FSR, straight into the swapchain image.
                ID3D12Resource* targets[2] = {g_chains[0].images[index[0]].texture, g_chains[1].images[index[1]].texture};
                upscale::eyes::Record(list, li, pair, plans, targets);
            } else if (newPair) {
                RecordCopy(list, pair, index);
            }
            if (newPair && g_gameOn) upscale::eyes::NoteKept(upscaled ? plans : nullptr);
            if (newPair && g_gameOn) MeasureFlicker(list, li, pair, plans, upscaled, index);
            const HRESULT hr = list->Close();
            if (SUCCEEDED(hr)) {
                ID3D12CommandList* lists[] = {list};
                g_info.queue->ExecuteCommandLists(1, lists);
            }
            g_info.queue->Signal(g_info.fence, ++*g_info.fenceValue);
            g_listFence[li] = *g_info.fenceValue;
            flicker::meter::Queued(g_listFence[li], SUCCEEDED(hr));
            if (newPair) {
                g_source->DoneReading(pair, *g_info.fenceValue);
                for (int e = 0; e < 2; ++e) {
                    XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                    Ok(xrReleaseSwapchainImage(g_chains[e].chain, &release), "xrReleaseSwapchainImage (eye)");
                }
                if (SUCCEEDED(hr)) {
                    g_shown.frameId = pair[0].frameId;
                    for (int e = 0; e < 2; ++e) {
                        g_shown.eye[e].frameId = pair[e].frameId;
                        g_shown.eye[e].view = pair[e].view;
                        // Upscaled: the layer is told the angles of the part kept (the image's pose).
                        if (upscaled) g_shown.eye[e].view.fov = plans[e].fov;
                        g_shown.eye[e].slot = pair[e].slot;
                    }
                    ++g_pairs;
                    g_newPair = true;
                    g_shownHeadFrame = pair[0].headFrame;
                    g_shownGameFrame = pair[0].gameFrame;
                    if (pair[0].headFrame && pair[0].headFrame <= g_frameId)
                        g_newPairAge = static_cast<int64_t>(g_frameId - pair[0].headFrame);
                } else {
                    Log("xr stereo: the copy's list did not close (0x%08X)", static_cast<unsigned>(hr));
                }
            }
        }
    }

    const uint64_t now = GetTickCount64();
    const uint64_t age = stereo::PairAge(g_frameId, g_shown.frameId);
    if (!g_gameOn && g_shown.frameId && age > g_maxAge) g_maxAge = age;  // the game's pairs log their own age
    const XrCompositionLayerBaseHeader* out = nullptr;
    // A game-fed source that went quiet: in play the last pair stays up for a while (a slow stretch), else no layer, so
    // M1's flat screen shows (xr/PairHold.h); said in the log each time it changes, never silently.
    // The game paused (it draws no scene) with its HUD on a panel of its own: the last pair stays, the menu is on the
    // panel. With the HUD still in the picture the flat screen shows it, as in any menu.
    // `Splitting`: the menu really goes to the panel now (not only asked for: the UI target may not be known, or the
    // split's safety net has switched it off).
    stereo::PairHold::In in;
    in.nowMs = now;
    in.newPair = g_newPair;
    in.havePair = g_shown.frameId != 0;
    in.paused = g_gameOn && stereo::gameeyes::SceneStill();
    in.panel = in.paused && uisplit::Splitting();
    in.theater = g_gameOn && director::Theater();
    in.everCamera = g_gameOn && stereo::gameeyes::CameraLostMs(&in.cameraLostMs);
    in.staleMs = g_source ? g_source->StaleAfterMs() : 0;
    in.playMs = stereo::gameeyes::PlayHoldMs();
    const stereo::PairHold::Flat flat = g_hold.Frame(in);
    if (g_hold.Changed() && in.staleMs) {
        if (flat != stereo::PairHold::Flat::No) {
            Log("xr stereo: no new eye images for %llu ms (%s): the flat screen shows until they come back",
                static_cast<unsigned long long>(g_hold.AgeMs()), stereo::PairHold::Name(flat));
        } else {
            Log("xr stereo: eye images again: the stereo layer is back");
        }
    }
    g_held.Add(flat, g_newPair, g_hold.AgeMs());
    if (now - g_heldAt >= 1000) {
        static bool lastFlat = false;  // a menu or a load: said once, not every second
        const bool allFlat = g_held.flat == g_held.frames;
        if (g_heldAt && in.staleMs && !(allFlat && lastFlat))
            Log("xr stereo: pairs: %u headset frames: %u with a new pair, %u kept the last one (the oldest %llu ms), %u on "
                "the flat screen%s%s",
                g_held.frames, g_held.fresh, g_held.kept, static_cast<unsigned long long>(g_held.oldestMs), g_held.flat,
                g_held.flat ? ": " : "", g_held.flat ? stereo::PairHold::Name(g_held.Mostly()) : "");
        lastFlat = allFlat;
        g_held = {};
        g_heldAt = now;
    }
    g_live = g_shown.frameId && flat == stereo::PairHold::Flat::No && g_chains[0].chain != XR_NULL_HANDLE;
    if (frame.shouldRender && g_live) {
        for (int e = 0; e < 2; ++e) {
            // The view this eye's image was rendered with, not this frame's (StereoKeying.h).
            const EyeView v = stereo::ViewToSubmit(g_shown, e, views[e]);
            XrCompositionLayerProjectionView& pv = g_projViews[e];
            pv = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
            pv.pose = ToXr(v.pose);
            pv.fov = ToXr(v.fov);
            pv.subImage.swapchain = g_chains[e].chain;
            pv.subImage.imageRect = {{0, 0}, {static_cast<int32_t>(g_chainW), static_cast<int32_t>(g_chainH)}};
            pv.subImage.imageArrayIndex = 0;
        }
        g_layer = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        g_layer.layerFlags = 0;  // opaque
        g_layer.space = g_info.local;
        g_layer.viewCount = 2;
        g_layer.views = g_projViews;
        out = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&g_layer);
        ++g_layers;
        if (!g_firstShown) {
            g_firstShown = true;
            Log("xr stereo: the first stereo pair is in the headset (frame %llu)",
                static_cast<unsigned long long>(g_shown.frameId));
        }
    }
    if (now - g_statsAt >= kStatsMs) {
        const double s = static_cast<double>(now - g_statsAt) / 1000.0;
        stereo::HeadSnapshot snap;
        const bool have = g_pose.Read(&snap);
        Log("xr stereo: per second: %.1f new pairs, %.1f projection layers; oldest pair shown %llu frames old; "
            "%llu frames untracked; IPD %.1f mm",
            g_pairs / s, g_layers / s, static_cast<unsigned long long>(g_maxAge),
            static_cast<unsigned long long>(g_untracked), have ? snap.ipdM * 1000.0 : 0.0);
        g_statsAt = now;
        g_pairs = g_layers = g_maxAge = g_untracked = 0;
    }
    return out;
}

void End() {
    if (g_info.fenceValue) WaitFence(*g_info.fenceValue, 1000);
    if (g_gameOn) {
        stereo::gameeyes::SetWanted(false);
        stereo::gameeyes::SetReadFence(nullptr);
        upscale::eyes::End();
        flicker::meter::End();
    }
    DestroyChains();
    if (g_source) {
        g_source->Release();
        g_source.reset();
    }
    for (int i = 0; i < kLists; ++i) {
        g_lists[i].Reset();
        g_allocators[i].Reset();
        g_listFence[i] = 0;
    }
    if (g_active) Log("xr stereo: off (the session ends)");
    g_active = false;
    g_live = false;
    g_info = {};
}

}  // namespace rv::xrstereo
