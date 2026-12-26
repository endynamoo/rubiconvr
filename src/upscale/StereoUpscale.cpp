// Each eye's image upscaled on its way to the headset (upscale/StereoUpscale.h). Written new for Rubicon Eyes.
#include "upscale/StereoUpscale.h"
#include "common/Switches.h"

#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "common/Log.h"
#include "render/DepthProbe.h"
#include "render/FrameProbe.h"
#include "upscale/CalmPass.h"
#include "upscale/DlssMath.h"
#include "upscale/DlssStereo.h"
#include "upscale/EdgesPass.h"
#include "upscale/EyeTemporal.h"
#include "upscale/EyeUpscaler.h"
#include "upscale/FfxLoader.h"
#include "upscale/FitMath.h"
#include "upscale/MadeAside.h"
#include "upscale/SpatialPass.h"

namespace rv::upscale::eyes {
namespace {

using Microsoft::WRL::ComPtr;

constexpr int kEyes = 2;
constexpr uint64_t kLookMs = 1000;   // the switch file's time is looked at once a second
constexpr uint64_t kStatsMs = 1000;  // the per-second line
constexpr int kStampsPerList = 8;    // each eye's start and end, then each eye's calm pass's end and its edges' (with them only)
constexpr int kEyeStamps = 4;
constexpr int kEdgeStamps = 6;
constexpr int kCalmSrvs = 3;         // the image, the last result, this one's (for EASU)

// ---- Settings (the mod's thread at start, then the XR thread only) -------------------------------------
std::wstring g_path;
bool g_fileAtStart = false;
FILETIME g_fileTime{};
bool g_fileThere = false;
uint64_t g_lastLook = 0;
EyeOutSettings g_set;
std::string g_dllLoaded;  // the `dll` word when AMD's file was loaded

// Loaded once: at start with `fsr`, or on a thread of its own when it is chosen later (FfxLoader.h: slow, never on the XR thread). Lives as
// long as the process. Nobody but its loader looks at it before g_ffxState says kFfxDone.
FfxLoader& Ffx() {
    static FfxLoader* f = new FfxLoader;  // deliberately leaked: never freed under the loader lock
    return *f;
}
constexpr int kFfxNotAsked = 0, kFfxLoading = 1, kFfxDone = 2;
std::atomic<int> g_ffxState{kFfxNotAsked};
bool FfxLoaded() { return g_ffxState.load(std::memory_order_acquire) == kFfxDone && Ffx().Loaded(); }

// ---- The session (XR thread) ----------------------------------------------------------------------------
ID3D12Device* g_device = nullptr;
ID3D12CommandQueue* g_queue = nullptr;
ID3D12Fence* g_fence = nullptr;
uint64_t* g_fenceValue = nullptr;
HANDLE g_event = nullptr;
bool g_sessionOk = false;
SpatialPass g_pass;

CalmPass g_calmPass;

ComPtr<ID3D12DescriptorHeap> g_srvHeap;  // shader-visible: [list][eye][image, intermediate], then [list][eye][kCalmSrvs], [list][eye][EdgesPass::kSrvs]
ComPtr<ID3D12DescriptorHeap> g_rtvHeap;  // [eye] intermediates, then [list][eye] targets, then [eye][2] calm results
UINT g_srvStep = 0, g_rtvStep = 0;

struct EyeGpu {
    ComPtr<ID3D12Resource> mid;  // EASU's output / FSR's: the out size; rests in PIXEL_SHADER_RESOURCE
    uint32_t midW = 0, midH = 0;
    int64_t midFormat = 0;
    ComPtr<ID3D12Resource> fsrIn, fsrDepth, fsrMv;  // FSR's inputs at the largest kept part; NON_PIXEL_SHADER_RESOURCE
    uint32_t inW = 0, inH = 0;
    int64_t inFormat = 0;
};
EyeGpu g_eye[kEyes];

// The calm pass (`soften`, `steady`; CalmMath.h): its two results per eye, taking turns as the other's history. Both
// rest in PIXEL_SHADER_RESOURCE. The XR queue runs the lists in order, so the one read is always finished.
struct CalmEye {
    ComPtr<ID3D12Resource> tex[2];
    uint32_t w = 0, h = 0;
    int newest = 0;
    bool haveLast = false;
    calm::Shot last;
};
CalmEye g_calm[kEyes];
bool g_calmBroken = false;  // not made for these settings: without it until the file changes
bool g_calmOn = false;      // Prepare made it ready for this pair

// `edges`: SMAA on each eye's image before the rest (EdgesPass.h).
EdgesPass g_edgesPass;
bool g_edgesBroken = false;  // as g_calmBroken
bool g_edgesOn = false;      // as g_calmOn
bool g_edgesStandBy = false;  // ... for the pairs without a history only (as the log said last)

std::unique_ptr<EyeUpscaler> g_fsr;
MadeAside<EyeUpscaler> g_fsrMaker;  // while it is busy nothing else calls AMD's file
int g_fsrOdd = 0;                   // pairs in a row that the contexts there are do not fit
bool g_settling = false;            // the contexts or features for this pair are being made: spatial draws it
bool g_fsrBroken = false;    // the contexts were not made for these settings: spatial until the file changes
bool g_spatialBroken = false;
bool g_dlssBroken = false;   // the features were not made, or refused a frame: spatial until the file changes
bool g_history = false;      // Prepare made each eye's own history ready for this pair (EyeTemporal.h)
int64_t g_pairQpc = 0;       // when the last pair was recorded

// What Prepare made ready, used by Record.
EyeMode g_mode = EyeMode::Off;
bool g_rcas = false;
int64_t g_chainFormat = 0;
int64_t g_imageFormat = 0;
uint32_t g_outW = 0, g_outH = 0;  // the size the last pair was drawn at (HoldOut)

// GPU timestamps: [list][eye start, eye end].
ComPtr<ID3D12QueryHeap> g_queries;
ComPtr<ID3D12Resource> g_readback;
const uint64_t* g_stamps = nullptr;
bool g_stampPending[kListSlots] = {};
bool g_calmStamps[kListSlots] = {};
uint32_t g_edgeStamps[kListSlots] = {};  // a bit an eye
double g_ticksPerMs = 0;

// The per-second line.
uint64_t g_statsAt = 0;
uint64_t g_pairs = 0;
double g_gpuSum[kEyes] = {}, g_gpuMax[kEyes] = {};
uint64_t g_gpuN[kEyes] = {};
struct CalmStats {
    uint64_t images = 0, used = 0;  // eye images through the pass, with a history
    uint64_t resets[calm::kResets] = {};
    double turnSum = 0, turnMax = 0, travelSum = 0, travelMax = 0;  // the camera between two images of an eye
    double gpuSum = 0, gpuMax = 0;
    uint64_t gpuN = 0;
} g_calmStats;
double g_edgeSum = 0, g_edgeMax = 0;
uint64_t g_edgeN = 0;

// What drew a pair, whatever was chosen. Said in the log when it changes for good (kSteadyPairs): NoteWay.
enum class Way : int { None = 0, Spatial, FsrSingle, Fsr, DlssSingle, Dlss };
constexpr int kWays = 6;
constexpr int kSteadyPairs = 30;
constexpr int kOddPairs = 20;  // a cut scene's or a load's few whole pictures are not worth new contexts: spatial draws those
constexpr int kMostWayLines = 40;  // until the file changes
Way g_way = Way::None, g_wayNow = Way::None;
int g_wayRun = 0, g_wayLines = 0;
uint64_t g_wayPairs[kWays] = {};
const char* g_brokenWhy = "";              // why FSR or DLSS is given up until the file changes
FsrMode g_fsrNow = FsrMode::Auto;          // the mode the newest plan came to
DlssMode g_dlssNow = DlssMode::Auto;
EyePlan g_plan[kEyes];      // the newest pair's
EyePlan g_planLogged[kEyes];
stereo::Fov g_headset[kEyes];
bool g_haveHeadset[kEyes] = {};
bool g_loggedFormat = false, g_loggedPlan = false;

std::wstring Widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }

bool ReadText(const std::wstring& path, std::string* out) { return switches::Read(path, out); }

std::string Join(const std::vector<std::string>& v) {
    std::string s;
    for (const std::string& x : v) s += (s.empty() ? "" : ", ") + x;
    return s;
}

bool WaitIdle();

// With `dlss` in the file: can it draw, and if not, why. At the start of a session, and when the file changes.
void SayDlss() {
    if (g_set.mode != EyeMode::Dlss || !g_device) return;
    if (!dlss::path::Available()) {
        Log("upscale: `dlss` is not available: %s. `spatial` (EASU + RCAS) draws", dlss::path::Why().c_str());
    } else if (eyetemporal::Wanted()) {
        Log("upscale: `dlss` is ready on this card: it draws every pair that comes with both eyes' own depth and motion, `spatial` (EASU + "
            "RCAS) any other");
    } else if (g_set.dlssSingle) {
        Log("upscale: `dlss` draws on the finished images alone (dlss_single on): a test of the way through, not of the picture. "
            "It gets no depth and no motion, and starts anew every frame");
    } else {
        Log("upscale: `dlss` is ready on this card, but the file says `temporal off`: it builds its picture from several frames, with each "
            "eye's own depth and motion. `spatial` (EASU + RCAS) draws until then");
    }
}

constexpr const char* kSettling = "it is being made ready, which takes a few seconds the first time";
// Why what was chosen cannot run at all now ("": it can).
std::string WhyNot() {
    if (g_set.mode == EyeMode::Dlss) {
        if (!dlss::path::Available()) return dlss::path::Why();
        if (g_dlssBroken) return g_brokenWhy;
        if (g_settling) return kSettling;
        if (!eyetemporal::Wanted() && !g_set.dlssSingle) return g_set.temporal ? "each eye's own history could not be set up" : "the file says `temporal off`";
    } else if (g_set.mode == EyeMode::Fsr) {
        const int state = g_ffxState.load(std::memory_order_acquire);
        if (state != kFfxDone) return "AMD's file is being loaded";
        if (!Ffx().Loaded()) return Ffx().Failure();
        if (g_fsrBroken) return g_brokenWhy;
        if (g_settling) return kSettling;
    }
    return {};
}

// Pairs are counted by what drew them. A change that lasts is said once, in the one line the launcher shows (docs/UPSCALE.md "What draws"):
//   upscaling: standard draws
//   upscaling: fsr draws, FSR 4.1.2, Quality
//   upscaling: dlss draws, DLAA
//   upscaling: standard draws, not dlss: the graphics card is not NVIDIA's (vendor 0x1002)
//   upscaling: fsr draws, FSR 4.1.2, Quality, each picture by itself: the game's depth did not come with the images
void NoteWay(Way way) {
    ++g_wayPairs[static_cast<int>(way)];
    if (way != g_wayNow) {
        g_wayNow = way;
        g_wayRun = 0;
    }
    if (++g_wayRun != kSteadyPairs || way == g_way || g_wayLines >= kMostWayLines) return;
    g_way = way;
    ++g_wayLines;
    std::string line, why;
    if (way == Way::Spatial) {
        line = "standard draws";
        if (g_set.mode == EyeMode::Fsr || g_set.mode == EyeMode::Dlss) {
            why = WhyNot();
            if (why.empty()) why = eyetemporal::Missing();
            line += std::string(", not ") + EyeModeName(g_set.mode);
        }
    } else if (way == Way::Fsr || way == Way::FsrSingle) {
        std::string version = g_fsr && g_fsr->Provider(0)[0] ? g_fsr->Provider(0) : "?";
        version = version.substr(0, version.find(' '));  // "4.1.2 *": the star is AMD's mark for one from the driver
        line = "fsr draws, FSR " + version + ", " + FsrModeTitle(g_fsrNow);
    } else {
        line = std::string("dlss draws, ") + DlssModeTitle(g_dlssNow);
    }
    if (way == Way::FsrSingle || way == Way::DlssSingle) {
        line += ", each picture by itself";
        why = g_set.temporal ? eyetemporal::Missing() : "the file says so";
    }
    Log("upscaling: %s%s%s%s", line.c_str(), why.empty() ? "" : ": ", why.c_str(), g_wayLines == kMostWayLines ? " (not said again until the file changes)" : "");
}

// Reads the file and makes it the settings (an unreadable file keeps the old ones).
void ReadSettings(const char* why) {
    std::string text;
    if (!ReadText(g_path, &text)) {
        Log("upscale: rubiconvr_upscale.txt could not be read: the settings stay as they were");
        return;
    }
    const EyeOutParse r = ParseEyeOut(text);
    for (const std::string& e : r.errors) Log("upscale: %s: %s (ignored)", why, e.c_str());
    g_set = r.settings;
    g_fsrBroken = false;
    g_dlssBroken = false;
    g_spatialBroken = false;
    g_calmBroken = false;
    g_edgesBroken = false;
    g_loggedFormat = g_loggedPlan = false;
    char out[48];
    if (g_set.outW) snprintf(out, sizeof(out), "%ux%u", g_set.outW, g_set.outH);
    else snprintf(out, sizeof(out), "the headset's per-eye size");
    Log("upscale: %s: %s; sharpness %.2f%s; each eye's view drawn at %s; crop %s, margin %.1f deg%s%s (read: %s)", why,
        EyeModeName(g_set.mode), static_cast<double>(g_set.sharpness), g_set.sharpness > 0 ? "" : " (no RCAS)", out,
        g_set.crop ? "on" : "off", static_cast<double>(g_set.marginDeg), g_set.dll.empty() ? "" : "; dll ",
        g_set.dll.c_str(), r.notes.empty() ? "nothing" : Join(r.notes).c_str());
    if (g_set.temporal) Log("upscale: a picture with its own history is sharpened by %.2f", static_cast<double>(HistorySharpness(g_set)));
    if (g_set.mode == EyeMode::Fsr && g_set.fsrMode != FsrMode::Auto) Log("upscale: `fsr`: mode %s", FsrModeName(g_set.fsrMode));
    if (g_set.edges == Edges::Smaa)
        Log("upscale: edges: smaa, from a step of %.3f between two pixels", static_cast<double>(g_set.edgeStep));
    if (g_set.calm > 0 || g_set.soften > 0 || g_set.steady > 0)
        Log("upscale: calmer lines: calm %.2f%s, soften %.2f, steady %.2f (the travel judged at %.0f m)%s",
            static_cast<double>(g_set.calm), g_set.calm > 0 && !(g_set.sharpness > 0) ? " (nothing to do without sharpness)" : "",
            static_cast<double>(g_set.soften), static_cast<double>(g_set.steady), static_cast<double>(g_set.farM),
            g_set.mode == EyeMode::Spatial ? "" : "; they work with `spatial` only");
    if (g_set.mode == EyeMode::Dlss)
        Log("upscale: `dlss`: mode %s, preset %s%s%s%s", DlssModeName(g_set.dlssMode), DlssPresetName(g_set.dlssPreset),
            g_set.dlssSingle ? ", single frames as a test" : "", g_set.dlssFlipX ? ", jitter x flipped" : "",
            g_set.dlssFlipY ? ", jitter y flipped" : "");
    depthprobe::SetOn(g_set.depthProbe);
    frameprobe::SetOn(g_set.temporalProbe);
    eyetemporal::Configure(g_set);
    if (!eyetemporal::Wanted()) eyetemporal::Rest([] { WaitIdle(); });
    g_way = Way::None;
    g_wayRun = g_wayLines = 0;
    SayDlss();
}

void LoadFfx(const std::string& dll) {
    g_ffxState.store(kFfxLoading, std::memory_order_release);
    const std::wstring file = dll.empty() ? std::wstring(kFfxDllName) : Widen(dll);
    if (!Ffx().Load(OwnModuleDir(), file.c_str(), !dll.empty())) {
        Log("upscale: `fsr` without the FidelityFX API DLL (%s): spatial (EASU + RCAS) instead", Ffx().Failure());
    }
    g_ffxState.store(kFfxDone, std::memory_order_release);
}

// The mode that runs: `fsr` needs the DLL (loaded at start) and its contexts; `dlss` an NVIDIA card, its features and each
// eye's own history (`temporal on`, or the test word); else spatial.
EyeMode Effective() {
    EyeCan can;
    can.spatial = !g_spatialBroken;
    can.fsr = FfxLoaded() && !g_fsrBroken;
    can.dlss = !g_dlssBroken && (eyetemporal::Wanted() || g_set.dlssSingle) && dlss::path::Available();
    return EffectiveMode(g_set.mode, can);
}

bool WaitIdle() {
    if (!g_fence || !g_fenceValue) return true;
    const uint64_t v = *g_fenceValue;
    if (g_fence->GetCompletedValue() >= v) return true;
    g_fence->SetEventOnCompletion(v, g_event);
    WaitForSingleObject(g_event, 2000);
    return g_fence->GetCompletedValue() >= v;
}

D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    return b;
}

bool MakeTexture(DXGI_FORMAT format, uint32_t w, uint32_t h, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state,
                 ComPtr<ID3D12Resource>* out, const char* what) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = w;
    d.Height = h;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.Format = format;
    d.SampleDesc = {1, 0};
    d.Flags = flags;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    out->Reset();
    // Committed resources start zeroed: FSR's depth (0: far, reversed-Z) and vectors (0: no motion) stay so.
    const HRESULT hr = g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(out->GetAddressOf()));
    if (FAILED(hr)) {
        Log("upscale: the %s texture %ux%u (format %d) was not made (0x%08X)", what, w, h, static_cast<int>(format),
            static_cast<unsigned>(hr));
        out->Reset();
        return false;
    }
    return true;
}

D3D12_CPU_DESCRIPTOR_HANDLE SrvCpu(int list, int eye, int which) {
    D3D12_CPU_DESCRIPTOR_HANDLE h = g_srvHeap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>((list * kEyes + eye) * 2 + which) * g_srvStep;
    return h;
}
D3D12_GPU_DESCRIPTOR_HANDLE SrvGpu(int list, int eye, int which) {
    D3D12_GPU_DESCRIPTOR_HANDLE h = g_srvHeap->GetGPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<UINT64>((list * kEyes + eye) * 2 + which) * g_srvStep;
    return h;
}
D3D12_CPU_DESCRIPTOR_HANDLE RtvMid(int eye) {
    D3D12_CPU_DESCRIPTOR_HANDLE h = g_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(eye) * g_rtvStep;
    return h;
}
D3D12_CPU_DESCRIPTOR_HANDLE RtvTarget(int list, int eye) {
    D3D12_CPU_DESCRIPTOR_HANDLE h = g_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(kEyes + list * kEyes + eye) * g_rtvStep;
    return h;
}

D3D12_CPU_DESCRIPTOR_HANDLE CalmSrvCpu(int list, int eye, int which) {
    D3D12_CPU_DESCRIPTOR_HANDLE h = g_srvHeap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(kListSlots * kEyes * 2 + (list * kEyes + eye) * kCalmSrvs + which) * g_srvStep;
    return h;
}
D3D12_GPU_DESCRIPTOR_HANDLE CalmSrvGpu(int list, int eye, int which) {
    D3D12_GPU_DESCRIPTOR_HANDLE h = g_srvHeap->GetGPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<UINT64>(kListSlots * kEyes * 2 + (list * kEyes + eye) * kCalmSrvs + which) * g_srvStep;
    return h;
}
D3D12_CPU_DESCRIPTOR_HANDLE RtvCalm(int eye, int which) {
    D3D12_CPU_DESCRIPTOR_HANDLE h = g_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(kEyes + kListSlots * kEyes + eye * 2 + which) * g_rtvStep;
    return h;
}

SIZE_T EdgeSrvAt(int list, int eye) {
    return static_cast<SIZE_T>(kListSlots * kEyes * (2 + kCalmSrvs) + (list * kEyes + eye) * EdgesPass::kSrvs) * g_srvStep;
}

const char* EyeName(int e) { return e ? "right" : "left"; }

// The edges pass's work textures, for the larger of the two eyes' areas. False: without it, logged once until the file changes.
// `standBy`: an upscaler with a history draws, which wants the raw image; the pass is there for the pairs that come without one.
bool PrepareEdges(const EyePlan plans[2], int64_t imageFormat, bool standBy) {
    if (g_set.edges == Edges::Off || g_edgesBroken) return false;
    const EdgeArea a = EdgeAreaOf(plans[0]), b = EdgeAreaOf(plans[1]);
    const uint32_t w = a.w > b.w ? a.w : b.w, h = a.h > b.h ? a.h : b.h;
    const DXGI_FORMAT format = static_cast<DXGI_FORMAT>(IntermediateFormat(imageFormat));
    const bool fits = g_edgesPass.Fits(w, h, format);
    if (fits && standBy == g_edgesStandBy) return true;
    if (!fits) WaitIdle();
    if (fits || (g_edgesPass.Init(g_device) && g_edgesPass.Make(w, h, format))) {
        g_edgesStandBy = standBy;
        if (standBy)
            Log("upscale: edges: smaa is ready, %ux%u of %ux%u, for the images without a history; one with a history goes in as the game drew it", w, h,
                plans[0].imgW, plans[0].imgH);
        else
            Log("upscale: edges: smaa runs on each eye's image, %ux%u of %ux%u, before the upscale", w, h, plans[0].imgW, plans[0].imgH);
        return true;
    }
    g_edgesPass.Release();
    g_edgesBroken = true;
    Log("upscale: edges: the pass could not be set up (%ux%u): the edges stay as they are until the file changes", w, h);
    return false;
}

// One eye's edges: `image` (in PIXEL_SHADER_RESOURCE) smoothed into g_edgesPass's result, with the pass's timestamp. True: `on` is the plan
// on that result, `from` its descriptor. False (Prepare made room for these very plans, so never): both stay as they were.
bool RecordEdges(ID3D12GraphicsCommandList* list, int li, int e, ID3D12Resource* image, const EyePlan& p, EyePlan* on,
                 D3D12_GPU_DESCRIPTOR_HANDLE* from) {
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = g_srvHeap->GetCPUDescriptorHandleForHeapStart();
    D3D12_GPU_DESCRIPTOR_HANDLE gpu = g_srvHeap->GetGPUDescriptorHandleForHeapStart();
    cpu.ptr += EdgeSrvAt(li, e);
    gpu.ptr += EdgeSrvAt(li, e);
    const bool done = g_edgesPass.Record(list, image, p, g_set.edgeStep, g_imageFormat == kFmtRgba16Float, cpu, gpu, g_srvStep);
    list->EndQuery(g_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, static_cast<UINT>(li * kStampsPerList + kEdgeStamps + e));
    g_edgeStamps[li] |= 1u << e;
    if (!done) return false;
    *on = OnArea(p, EdgeAreaOf(p));
    *from = EdgesPass::ResultSrv(gpu, g_srvStep);
    return true;
}

// The calm pass's textures, big enough for both kept parts (rounded up, so a kept part that grows by a pixel does
// not make them again). False: logged, without it until the file changes.
bool PrepareCalm(const EyePlan plans[2]) {
    if (!(g_set.soften > 0) && !(g_set.steady > 0)) return false;
    if (g_calmBroken) return false;
    const uint32_t w = ((plans[0].srcW > plans[1].srcW ? plans[0].srcW : plans[1].srcW) + 63) & ~63u;
    const uint32_t h = ((plans[0].srcH > plans[1].srcH ? plans[0].srcH : plans[1].srcH) + 63) & ~63u;
    bool ok = g_calmPass.Init(g_device);
    for (int e = 0; e < kEyes && ok; ++e) {
        CalmEye& c = g_calm[e];
        const bool fits = c.tex[0] && c.tex[1] && c.w >= plans[e].srcW && c.h >= plans[e].srcH;
        if (fits && c.w <= w * 2 && c.h <= h * 2) continue;
        WaitIdle();
        c = CalmEye{};
        for (int i = 0; i < 2 && ok; ++i) {
            ok = MakeTexture(kCalmFormat, w, h, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                             &c.tex[i], "calm");
            if (ok) g_device->CreateRenderTargetView(c.tex[i].Get(), nullptr, RtvCalm(e, i));
        }
        c.w = ok ? w : 0;
        c.h = ok ? h : 0;
    }
    if (ok) return true;
    WaitIdle();
    for (CalmEye& c : g_calm) c = CalmEye{};
    g_calmBroken = true;
    Log("upscale: calmer lines: the pass could not be set up (%ux%u): without soften and steady until the file changes", w, h);
    return false;
}

// One eye's calm pass into the eye's next result. `read` (in PIXEL_SHADER_RESOURCE): the eye's image, or its edges' result, and `on` the
// plan on it. The descriptor EASU reads.
D3D12_GPU_DESCRIPTOR_HANDLE RecordCalm(ID3D12GraphicsCommandList* list, int li, int e, const stereo::EyeImage& eye, const EyePlan& p,
                                       ID3D12Resource* read, const EyePlan& on) {
    CalmEye& c = g_calm[e];
    const calm::Shot now = calm::ShotOf(eye.haveCamera ? eye.camera : nullptr, eye.view.fov, p, eye.format, GetTickCount64());
    CalmStats& st = g_calmStats;
    ++st.images;
    bool history = false;
    if (g_set.steady > 0) {
        const calm::Reset why = calm::Judge(c.haveLast ? &c.last : nullptr, now);
        ++st.resets[static_cast<int>(why)];
        history = why == calm::Reset::None;
        if (history) {
            ++st.used;
            const double turn = calm::TurnDeg(c.last, now), travel = calm::TravelM(c.last, now);
            st.turnSum += turn;
            st.travelSum += travel;
            if (turn > st.turnMax) st.turnMax = turn;
            if (travel > st.travelMax) st.travelMax = travel;
        }
    }
    const int next = 1 - c.newest;
    D3D12_SHADER_RESOURCE_VIEW_DESC none{};  // no history: a view of nothing (reads as 0; the shader does not read it)
    none.Format = kCalmFormat;
    none.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    none.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    none.Texture2D.MipLevels = 1;
    g_device->CreateShaderResourceView(read, nullptr, CalmSrvCpu(li, e, 0));
    g_device->CreateShaderResourceView(history ? c.tex[c.newest].Get() : nullptr, history ? nullptr : &none, CalmSrvCpu(li, e, 1));
    g_device->CreateShaderResourceView(c.tex[next].Get(), nullptr, CalmSrvCpu(li, e, 2));
    D3D12_RESOURCE_BARRIER b =
        Transition(c.tex[next].Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    list->ResourceBarrier(1, &b);
    calm::CalmConstants k = calm::MakeCalm(now, history ? &c.last : nullptr, g_set.steady, g_set.soften, g_set.farM, c.w, c.h);
    calm::ReadFrom(&k, on);
    g_calmPass.Draw(list, CalmSrvGpu(li, e, 0), RtvCalm(e, next), p.srcW, p.srcH, k);
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    list->ResourceBarrier(1, &b);
    c.newest = next;
    c.last = now;
    c.haveLast = g_set.steady > 0;
    return CalmSrvGpu(li, e, 2);
}

// The same plan for the log: a kept part that moved or grew by a pixel or two (a field of view's last bit) is
// not logged again; a new output or image size is.
bool SamePlan(const EyePlan& a, const EyePlan& b) {
    auto close = [](uint32_t x, uint32_t y) { return (x > y ? x - y : y - x) <= 2; };
    return a.ok == b.ok && close(a.srcX, b.srcX) && close(a.srcY, b.srcY) && close(a.srcW, b.srcW) && close(a.srcH, b.srcH) &&
           a.outW == b.outW && a.outH == b.outH && a.imgW == b.imgW && a.imgH == b.imgH;
}

void LogPlan(const EyePlan p[2]) {
    for (int e = 0; e < kEyes; ++e) {
        const double deg = 180.0 / 3.14159265358979;
        Log("upscale: the %s eye keeps %ux%u of the game's %ux%u at (%u, %u)%s, drawn at %ux%u (x%.2f across, x%.2f "
            "up-down), covering %.1f/%.1f/%.1f/%.1f deg (left/right/up/down)",
            EyeName(e), p[e].srcW, p[e].srcH, p[e].imgW, p[e].imgH, p[e].srcX, p[e].srcY,
            p[e].cropped ? "" : " (the whole image)", p[e].outW, p[e].outH, ScaleX(p[e]), ScaleY(p[e]),
            p[e].fov.angleLeft * deg, p[e].fov.angleRight * deg, p[e].fov.angleUp * deg, p[e].fov.angleDown * deg);
    }
}

void StatsLine(uint64_t now) {
    const double s = static_cast<double>(now - g_statsAt) / 1000.0;
    if (g_pairs && s > 0) {
        char mode[256];
        const auto drawn = [](Way w) { return static_cast<unsigned long long>(g_wayPairs[static_cast<int>(w)]); };
        if (g_mode == EyeMode::Dlss) {
            snprintf(mode, sizeof(mode), "dlss (%s; %llu pairs with their history, %llu by themselves, %llu by spatial)", dlss::path::Stats().c_str(),
                     drawn(Way::Dlss), drawn(Way::DlssSingle), drawn(Way::Spatial));
        } else if (g_mode == EyeMode::Fsr && g_fsr) {
            const EyeStats a = g_fsr->Stats(0), b = g_fsr->Stats(1);
            snprintf(mode, sizeof(mode), "fsr (FidelityFX %s / %s, %llu pairs with their history, %llu single-frame: %llu dispatches, %llu failed)",
                     g_fsr->Provider(0)[0] ? g_fsr->Provider(0) : "?", g_fsr->Provider(1)[0] ? g_fsr->Provider(1) : "?", drawn(Way::Fsr),
                     drawn(Way::FsrSingle), static_cast<unsigned long long>(a.dispatches + b.dispatches),
                     static_cast<unsigned long long>(a.failed + b.failed));
        } else if (g_rcas) {
            const int n = snprintf(mode, sizeof(mode), "spatial (EASU + RCAS, sharpness %.2f", static_cast<double>(g_set.sharpness));
            if (g_set.calm > 0) snprintf(mode + n, sizeof(mode) - n, ", calm %.2f)", static_cast<double>(g_set.calm));
            else snprintf(mode + n, sizeof(mode) - n, ")");
        } else {
            snprintf(mode, sizeof(mode), "spatial (EASU, no sharpening)");
        }
        char edges[80] = "";
        if (g_edgeN)
            snprintf(edges, sizeof(edges), "; of that edges (smaa %.3f) %.3f avg %.3f max", static_cast<double>(g_set.edgeStep),
                     g_edgeSum / static_cast<double>(g_edgeN), g_edgeMax);
        auto avg = [](int e) { return g_gpuN[e] ? g_gpuSum[e] / static_cast<double>(g_gpuN[e]) : 0.0; };
        Log("upscale: per second: %s; %.1f pairs; in %ux%u of %ux%u -> out %ux%u per eye (x%.2f); GPU ms per eye: "
            "left %.3f avg %.3f max, right %.3f avg %.3f max (%llu/%llu timed)%s",
            mode, static_cast<double>(g_pairs) / s, g_plan[0].srcW, g_plan[0].srcH, g_plan[0].imgW, g_plan[0].imgH,
            g_plan[0].outW, g_plan[0].outH, ScaleX(g_plan[0]), avg(0), g_gpuMax[0], avg(1), g_gpuMax[1],
            static_cast<unsigned long long>(g_gpuN[0]), static_cast<unsigned long long>(g_gpuN[1]), edges);
        const CalmStats& c = g_calmStats;
        if (c.images) {
            auto resets = [&](calm::Reset r) { return static_cast<unsigned long long>(c.resets[static_cast<int>(r)]); };
            const double used = c.used ? static_cast<double>(c.used) : 1.0;
            Log("upscale: calmer lines: per second: soften %.2f, steady %.2f; history in %llu of %llu eye images; new starts: "
                "%llu first, %llu no camera, %llu image changed, %llu gap, %llu jump; the camera between two images: turned "
                "%.2f deg avg %.2f max, travelled %.2f m avg %.2f max; GPU ms per eye %.3f avg %.3f max",
                static_cast<double>(g_set.soften), static_cast<double>(g_set.steady), static_cast<unsigned long long>(c.used),
                static_cast<unsigned long long>(c.images), resets(calm::Reset::First), resets(calm::Reset::NoCamera),
                resets(calm::Reset::Changed), resets(calm::Reset::Gap), resets(calm::Reset::Jump), c.turnSum / used, c.turnMax,
                c.travelSum / used, c.travelMax, c.gpuN ? c.gpuSum / static_cast<double>(c.gpuN) : 0.0, c.gpuMax);
        }
    }
    eyetemporal::Stats(s);
    g_statsAt = now;
    g_pairs = 0;
    g_calmStats = CalmStats{};
    g_edgeSum = g_edgeMax = 0;
    g_edgeN = 0;
    for (uint64_t& n : g_wayPairs) n = 0;
    for (int e = 0; e < kEyes; ++e) {
        g_gpuSum[e] = g_gpuMax[e] = 0;
        g_gpuN[e] = 0;
    }
}

void ReleaseSession() {
    if (!g_fsrMaker.Drop(g_fsrMaker.kMostWaitMs)) Log("upscale: FSR's contexts were still being made at the end of the session: left to end by themselves");
    g_fsr.reset();
    g_fsrOdd = 0;
    g_settling = false;
    eyetemporal::Release();
    dlss::path::End();
    for (EyeGpu& e : g_eye) e = EyeGpu{};
    for (CalmEye& c : g_calm) c = CalmEye{};
    g_calmOn = false;
    g_history = false;
    g_pairQpc = 0;
    g_way = g_wayNow = Way::None;
    g_wayRun = 0;
    g_pass.Release();
    g_calmPass.Release();
    g_edgesPass.Release();
    g_edgesOn = false;
    if (g_readback && g_stamps) g_readback->Unmap(0, nullptr);
    g_stamps = nullptr;
    g_readback.Reset();
    g_queries.Reset();
    g_srvHeap.Reset();
    g_rtvHeap.Reset();
    for (bool& p : g_stampPending) p = false;
    for (bool& p : g_calmStamps) p = false;
    for (uint32_t& p : g_edgeStamps) p = 0;
    g_sessionOk = false;
    g_mode = EyeMode::Off;
    g_outW = g_outH = 0;
}

}  // namespace

void Configure(const std::wstring& exeDir) {
    g_path = exeDir + kUpscaleFile;
    WIN32_FILE_ATTRIBUTE_DATA a{};
    g_fileAtStart = switches::Attributes(g_path, &a);
    if (!g_fileAtStart) {
        Log("upscale: %ls is not next to the game: each eye's image goes to the headset as it is (no upscaling)",
            kUpscaleFile);
        return;
    }
    g_fileThere = true;
    g_fileTime = a.ftLastWriteTime;
    ReadSettings("rubiconvr_upscale.txt");
    SpatialPass::Compile();
    eyetemporal::Compile();
    CalmPass::Compile();  // now, whatever the file says: its words are read live (a failure: without it, logged)
    EdgesPass::Compile();  // the same
    if (g_set.mode == EyeMode::Fsr && g_ffxState.load(std::memory_order_acquire) == kFfxNotAsked) {
        g_dllLoaded = g_set.dll;
        LoadFfx(g_set.dll);
    }
    if (g_set.mode == EyeMode::Dlss) dlss::path::Find();
}

void Begin(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Fence* fence, uint64_t* fenceValue) {
    ReleaseSession();
    if (!g_fileAtStart || !device || !queue || !fence || !fenceValue) return;
    g_device = device;
    g_queue = queue;
    g_fence = fence;
    g_fenceValue = fenceValue;
    if (!g_event) g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_statsAt = GetTickCount64();
    if (!SpatialPass::Compiled()) {
        Log("upscale: off for this session: the spatial shaders did not compile");
        return;
    }
    HRESULT hr = S_OK;
    D3D12_DESCRIPTOR_HEAP_DESC srv{};
    srv.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srv.NumDescriptors = kListSlots * kEyes * (2 + kCalmSrvs + EdgesPass::kSrvs);
    srv.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    D3D12_DESCRIPTOR_HEAP_DESC rtv{};
    rtv.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtv.NumDescriptors = kEyes + kListSlots * kEyes + kEyes * 2;
    D3D12_QUERY_HEAP_DESC q{};
    q.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    q.Count = kListSlots * kStampsPerList;
    D3D12_RESOURCE_DESC rb{};
    rb.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rb.Width = sizeof(uint64_t) * kListSlots * kStampsPerList;
    rb.Height = 1;
    rb.DepthOrArraySize = 1;
    rb.MipLevels = 1;
    rb.SampleDesc = {1, 0};
    rb.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    void* mapped = nullptr;
    UINT64 freq = 0;
    if (FAILED(hr = device->CreateDescriptorHeap(&srv, IID_PPV_ARGS(&g_srvHeap))) ||
        FAILED(hr = device->CreateDescriptorHeap(&rtv, IID_PPV_ARGS(&g_rtvHeap))) ||
        FAILED(hr = device->CreateQueryHeap(&q, IID_PPV_ARGS(&g_queries))) ||
        FAILED(hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &rb, D3D12_RESOURCE_STATE_COPY_DEST,
                                                    nullptr, IID_PPV_ARGS(&g_readback))) ||
        FAILED(hr = g_readback->Map(0, nullptr, &mapped)) || !g_pass.Init(device)) {
        Log("upscale: off for this session: its GPU objects were not made (0x%08X)", static_cast<unsigned>(hr));
        ReleaseSession();
        return;
    }
    g_stamps = static_cast<const uint64_t*>(mapped);
    g_ticksPerMs = SUCCEEDED(queue->GetTimestampFrequency(&freq)) && freq ? static_cast<double>(freq) / 1000.0 : 0.0;
    g_srvStep = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    g_rtvStep = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    g_sessionOk = true;
    if (g_set.mode == EyeMode::Dlss) dlss::path::Begin(device);
    SayDlss();
    Log("upscale: ready on the headset's queue (%s now; rubiconvr_upscale.txt is read again when it changes)%s",
        EyeModeName(g_set.mode), g_ticksPerMs > 0 ? "" : "; no GPU timestamps on this queue");
}

void End() {
    WaitIdle();
    ReleaseSession();
    g_device = nullptr;
    g_queue = nullptr;
    g_fence = nullptr;
    g_fenceValue = nullptr;
}

namespace {
// Each eye's kept part and its image's size, for other threads: x, y, w, h and the image's w, h (a side is at most 16384).
std::atomic<uint64_t> g_keptPart[kEyes]{}, g_keptOf[kEyes]{};
std::atomic<uint64_t> g_keptAtMs{0};  // 0: the whole images
}  // namespace

void NoteKept(const EyePlan* plans) {
    if (!plans) {
        g_keptAtMs.store(0, std::memory_order_release);
        return;
    }
    for (int e = 0; e < kEyes; ++e) {
        const EyePlan& p = plans[e];
        g_keptPart[e].store(static_cast<uint64_t>(p.srcX) << 48 | static_cast<uint64_t>(p.srcY) << 32 |
                                static_cast<uint64_t>(p.srcW) << 16 | p.srcH, std::memory_order_relaxed);
        g_keptOf[e].store(static_cast<uint64_t>(p.imgW) << 32 | p.imgH, std::memory_order_relaxed);
    }
    g_keptAtMs.store(GetTickCount64(), std::memory_order_release);
}

bool Kept(uint64_t maxAgeMs, nstereo::KeptPart out[2]) {
    const uint64_t at = g_keptAtMs.load(std::memory_order_acquire);
    if (!at || GetTickCount64() - at > maxAgeMs) return false;
    for (int e = 0; e < kEyes; ++e) {
        const uint64_t part = g_keptPart[e].load(std::memory_order_relaxed), of = g_keptOf[e].load(std::memory_order_relaxed);
        out[e] = {static_cast<uint32_t>(part >> 48), static_cast<uint32_t>(part >> 32 & 0xFFFF), static_cast<uint32_t>(part >> 16 & 0xFFFF),
                  static_cast<uint32_t>(part & 0xFFFF), static_cast<uint32_t>(of >> 32), static_cast<uint32_t>(of & 0xFFFFFFFF)};
    }
    return true;
}

void Poll() {
    if (!g_fileAtStart) return;
    const uint64_t now = GetTickCount64();
    if (now - g_lastLook >= kLookMs) {
        g_lastLook = now;
        WIN32_FILE_ATTRIBUTE_DATA a{};
        const bool there = switches::Attributes(g_path, &a);
        if (!there && g_fileThere) {
            g_fileThere = false;
            g_set = EyeOutSettings{};
            depthprobe::SetOn(false);
            frameprobe::SetOn(false);
            eyetemporal::Configure(g_set);
            Log("upscale: rubiconvr_upscale.txt was removed: off (each eye's image as it is)");
        } else if (there && (!g_fileThere || CompareFileTime(&a.ftLastWriteTime, &g_fileTime) != 0)) {
            g_fileThere = true;
            g_fileTime = a.ftLastWriteTime;
            ReadSettings("rubiconvr_upscale.txt changed");
            if (g_set.mode == EyeMode::Fsr && g_ffxState.load(std::memory_order_acquire) == kFfxNotAsked) {
                Log("upscale: `fsr` chosen while the game runs: its file is loaded now, `spatial` draws until it is there");
                g_ffxState.store(kFfxLoading, std::memory_order_release);
                g_dllLoaded = g_set.dll;
                std::thread(LoadFfx, g_set.dll).detach();
            } else if (g_set.mode == EyeMode::Fsr && g_set.dll != g_dllLoaded) {
                Log("upscale: `dll` changes at the next start; the DLL that is loaded stays");
            }
        }
    }
    if (now - g_statsAt >= kStatsMs) StatsLine(now);
}

bool On() { return g_sessionOk && g_fileThere && Effective() != EyeMode::Off; }

namespace {
std::atomic<float> g_sideLimit{0};  // SetSideLimit
}  // namespace
void SetSideLimit(float radians) { g_sideLimit.store(radians, std::memory_order_release); }

bool Plan(const stereo::EyeImage pair[2], const stereo::Fov headset[2], uint32_t eyeW, uint32_t eyeH, EyePlan out[2]) {
    if (!On()) return false;
    if (pair[0].format != pair[1].format || !UpscalableImage(pair[0].format)) {
        if (!g_loggedFormat) {
            g_loggedFormat = true;
            Log("upscale: the eye images are in format %lld/%lld, not one the passes read as stored: shown as they are",
                static_cast<long long>(pair[0].format), static_cast<long long>(pair[1].format));
        }
        return false;
    }
    const float sideLimit = g_sideLimit.load(std::memory_order_acquire);
    for (int e = 0; e < kEyes; ++e) {
        // A frame without tracking keeps the eye's last view (the headset's field of view does not change).
        if (ValidFov(headset[e])) {
            g_headset[e] = headset[e];
            g_haveHeadset[e] = true;
        }
        if (!g_haveHeadset[e]) return false;
        out[e] = PlanEye(pair[e].width, pair[e].height, pair[e].view.fov, g_headset[e], eyeW, eyeH, g_set, sideLimit);
    }
    if (!UnifyOut(out)) {
        if (!g_loggedPlan) {
            g_loggedPlan = true;
            Log("upscale: no plan for images %ux%u (their field of view or the headset's is not usable): shown as they are",
                pair[0].width, pair[0].height);
        }
        return false;
    }
    const EyeMode mode = Effective();
    if (mode == EyeMode::Dlss) {
        g_dlssNow = dlss::Fit(g_set.dlssMode, g_outW, g_outH, out);
    } else if (mode == EyeMode::Fsr && g_set.fsrMode != FsrMode::Auto) {
        g_fsrNow = g_set.fsrMode;
        FitStretch(Stretch(g_set.fsrMode), g_outW, g_outH, out);
    } else {
        g_fsrNow = NearestFsr(WantedStretch(out));
        HoldOut(g_outW, g_outH, out);
    }
    return true;
}

namespace {

// FSR's two contexts for `c`, made aside with their first picture. NotYet: they are on their way (or something else is), and nothing here waits.
Got GetFsr(const EyeUpscalerConfig& c, int64_t colourFormat, int64_t outFormat) {
    if (g_fsrMaker.Busy()) return Got::NotYet;
    if (g_fsrMaker.Done()) {
        g_fsr = g_fsrMaker.Take();
        if (!g_fsr) return Got::No;
    }
    const bool ready = g_fsr && g_fsr->Ready();
    if (ready && g_fsr->Config().eye == c.eye && g_fsr->Config().maxRender == c.maxRender && CreateFlags(g_fsr->Config().shape) == CreateFlags(c.shape)) {
        g_fsrOdd = 0;
        return Got::Yes;
    }
    if (ready && ++g_fsrOdd < kOddPairs) return Got::NotYet;
    g_fsrOdd = 0;
    WaitIdle();  // the card is done with the old ones; the job takes them away
    std::shared_ptr<EyeUpscaler> old = std::move(g_fsr);
    // Moved in: the last hand on the old ones must be the job's, or this thread would call AMD's file while the job does.
    g_fsrMaker.Start([device = g_device, c, colourFormat, outFormat, old = std::move(old)]() mutable -> std::unique_ptr<EyeUpscaler> {
        const ULONGLONG from = GetTickCount64();
        old.reset();
        auto made = std::make_unique<EyeUpscaler>(Ffx());
        if (!made->Create(device, c)) return nullptr;
        const ULONGLONG contexts = GetTickCount64();
        uint32_t code = 0;
        if (!WarmUp(device, c.maxRender, c.eye, colourFormat, outFormat, [&](int eye, const EyeInputs& in) { return code = made->Dispatch(eye, in); })) {
            Log("upscale: FSR's first picture, drawn aside, did not come out (%s)", code ? FfxCodeText(code) : "Direct3D said no, or it took too long");
            return nullptr;
        }
        Log("upscale: FSR is ready: contexts in %llu ms, the first picture in %llu ms, both aside", contexts - from, GetTickCount64() - contexts);
        return made;
    });
    return Got::NotYet;
}

}  // namespace

bool Settling() { return g_settling; }

bool Prepare(const EyePlan plans[2], int64_t imageFormat, int64_t chainFormat) {
    if (!On()) return false;
    const bool loading = g_set.mode == EyeMode::Fsr && g_ffxState.load(std::memory_order_acquire) == kFfxLoading;  // before Effective looks
    EyeMode mode = Effective();
    g_edgesOn = PrepareEdges(plans, imageFormat, mode == EyeMode::Dlss || (mode == EyeMode::Fsr && eyetemporal::Wanted()));
    const uint32_t outW = plans[0].outW, outH = plans[0].outH;
    const DXGI_FORMAT chain = static_cast<DXGI_FORMAT>(chainFormat);
    const int64_t midFormat = IntermediateFormat(imageFormat);
    const DXGI_FORMAT mid = static_cast<DXGI_FORMAT>(midFormat);
    const bool rcas = RcasSharp(g_set.sharpness) > 0.0f, historyRcas = RcasSharp(HistorySharpness(g_set)) > 0.0f;

    auto ensureMid = [&]() {
        bool ok = true;
        for (int e = 0; e < kEyes && ok; ++e) {
            EyeGpu& g = g_eye[e];
            if (g.mid && g.midW == outW && g.midH == outH && g.midFormat == midFormat) continue;
            WaitIdle();
            ok = MakeTexture(mid, outW, outH, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                             D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &g.mid, "intermediate");
            g.midW = ok ? outW : 0;
            g.midH = ok ? outH : 0;
            g.midFormat = ok ? midFormat : 0;
            if (ok) g_device->CreateRenderTargetView(g.mid.Get(), nullptr, RtvMid(e));
        }
        return ok;
    };

    const auto idle = [] { WaitIdle(); };
    g_history = false;
    g_settling = loading;
    if (mode == EyeMode::Fsr || mode == EyeMode::Dlss) {
        const bool byDlss = mode == EyeMode::Dlss;
        // The inputs at the larger kept part of the two eyes, FSR's contexts or DLSS's features at the out size.
        Size render{plans[0].srcW > plans[1].srcW ? plans[0].srcW : plans[1].srcW,
                    plans[0].srcH > plans[1].srcH ? plans[0].srcH : plans[1].srcH};
        // Each eye's own history. How many places the jitter has: AMD's rule for FSR, NVIDIA's for DLSS (at least 16, also at 1:1).
        const int32_t phases = byDlss ? dlss::Phases(static_cast<double>(outW) / render.w) : JitterPhaseCount(render.w, outW);
        g_history = eyetemporal::Prepare(g_device, render, imageFormat, phases, idle);
        const bool byItself = !byDlss || g_set.dlssSingle;  // an image without a history: the upscaler takes it alone, else spatial does
        InputShape shape = FinishedFrameShape(imageFormat == kFmtRgba16Float);  // the game's finished frame
        shape.infiniteFar = !g_history;  // with a history the game's own depth goes in, which has a far plane
        const int64_t inFormat = g_edgesOn ? midFormat : imageFormat;  // the edges' result has the intermediate's format
        // COPY after FSR; RCAS after DLSS, which does not sharpen; the spatial passes for an eye that comes back without a picture.
        bool ok = (g_history || byItself) && ensureMid() && g_pass.Ready(SpatialKind::Copy, chain) &&
                  g_pass.Ready(SpatialKind::Easu, rcas ? mid : chain) && ((!rcas && !historyRcas) || g_pass.Ready(SpatialKind::Rcas, chain));
        for (int e = 0; e < kEyes && ok && byItself; ++e) {
            EyeGpu& g = g_eye[e];
            if (g.fsrIn && g.inW == render.w && g.inH == render.h && g.inFormat == inFormat) continue;
            WaitIdle();
            const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            ok = MakeTexture(static_cast<DXGI_FORMAT>(inFormat), render.w, render.h, D3D12_RESOURCE_FLAG_NONE, read,
                             &g.fsrIn, "FSR colour") &&
                 MakeTexture(DXGI_FORMAT_R32_FLOAT, render.w, render.h, D3D12_RESOURCE_FLAG_NONE, read, &g.fsrDepth,
                             "FSR depth") &&
                 MakeTexture(DXGI_FORMAT_R16G16_FLOAT, render.w, render.h, D3D12_RESOURCE_FLAG_NONE, read, &g.fsrMv,
                             "FSR vectors");
            g.inW = ok ? render.w : 0;
            g.inH = ok ? render.h : 0;
            g.inFormat = ok ? inFormat : 0;
        }
        Got got = Got::No;
        if (ok && byDlss) {
            got = dlss::path::Get({outW, outH}, render, shape, g_set.dlssMode, g_set.dlssPreset, inFormat, midFormat, idle);
        } else if (ok) {
            EyeUpscalerConfig c;
            c.eye = {outW, outH};
            c.maxRender = render;
            c.shape = shape;
            c.preferFsr4 = true;
            got = GetFsr(c, inFormat, midFormat);
        }
        ok = got != Got::No;
        if (got == Got::NotYet) {  // spatial draws this pair; the history's textures and the game's depth are there when it is their turn
            g_settling = true;
            g_history = false;
            mode = EyeMode::Spatial;
        }
        if (!ok) {
            (byDlss ? g_dlssBroken : g_fsrBroken) = true;
            g_brokenWhy = "it could not be set up";
            Log("upscale: `%s` could not be set up for %ux%u from %ux%u: spatial (EASU + RCAS) instead until the file "
                "changes", EyeModeName(mode), outW, outH, plans[0].srcW, plans[0].srcH);
            mode = EyeMode::Spatial;
            g_history = false;
        }
    }
    if (mode == EyeMode::Spatial) {
        if (!g_settling) eyetemporal::Rest(idle);
        bool ok = rcas ? (ensureMid() && g_pass.Ready(SpatialKind::Easu, mid) && g_pass.Ready(SpatialKind::Rcas, chain))
                       : g_pass.Ready(SpatialKind::Easu, chain);
        if (!ok) {
            g_spatialBroken = true;
            Log("upscale: the spatial passes could not be set up (swapchain format %lld): off until the file changes",
                static_cast<long long>(chainFormat));
            return false;
        }
    }
    g_calmOn = mode == EyeMode::Spatial && PrepareCalm(plans);
    if (!g_calmOn)
        for (CalmEye& c : g_calm) c.haveLast = false;
    g_mode = mode;
    g_rcas = rcas;
    g_chainFormat = chainFormat;
    g_imageFormat = imageFormat;
    g_outW = outW;
    g_outH = outH;
    bool changed = false;
    for (int e = 0; e < kEyes; ++e) changed |= !SamePlan(plans[e], g_planLogged[e]);
    if (changed) {
        LogPlan(plans);
        g_planLogged[0] = plans[0];
        g_planLogged[1] = plans[1];
    }
    return true;
}

void SwapchainRefused(uint32_t w, uint32_t h) {
    if (g_fsrBroken && g_dlssBroken && g_spatialBroken) return;
    g_fsrBroken = g_dlssBroken = g_spatialBroken = true;
    g_brokenWhy = "the headset's software made no images of that size";
    Log("upscale: the runtime made no %ux%u eye swapchains: off (each eye's image as it is) until "
        "rubiconvr_upscale.txt changes (a smaller `out`, `crop on` or a smaller `margin`)", w, h);
}

namespace {

// One eye by `spatial`: edges, calmer lines, EASU, RCAS, each if it is on, from the game's image into the swapchain's.
void RecordSpatial(ID3D12GraphicsCommandList* list, int li, int e, const stereo::EyeImage& eye, const EyePlan& p) {
    const bool srgb = SrgbTarget(g_chainFormat);
    const DXGI_FORMAT chain = static_cast<DXGI_FORMAT>(g_chainFormat), mid = static_cast<DXGI_FORMAT>(IntermediateFormat(g_imageFormat));
    ID3D12Resource* image = eye.texture;
    const uint32_t w = p.outW, h = p.outH;
    g_device->CreateShaderResourceView(image, nullptr, SrvCpu(li, e, 0));
    D3D12_RESOURCE_BARRIER read = Transition(image, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    list->ResourceBarrier(1, &read);
    // What EASU reads: the game's image, the edges' result, or the kept part after the calm pass.
    D3D12_GPU_DESCRIPTOR_HANDLE from = SrvGpu(li, e, 0);
    EyePlan plan = p;
    const bool edged = g_edgesOn && RecordEdges(list, li, e, image, p, &plan, &from);
    if (g_calmOn) {
        from = RecordCalm(list, li, e, eye, p, edged ? g_edgesPass.Result() : image, plan);
        plan = KeptAsImage(plan);
        list->EndQuery(g_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, static_cast<UINT>(li * kStampsPerList + kEyeStamps + e));
    }
    if (g_rcas) {
        EyeGpu& g = g_eye[e];
        D3D12_RESOURCE_BARRIER toRt =
            Transition(g.mid.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        list->ResourceBarrier(1, &toRt);
        g_pass.Draw(list, SpatialKind::Easu, mid, from, RtvMid(e), w, h, MakeConstants(plan, g_set.sharpness, false));
        std::swap(toRt.Transition.StateBefore, toRt.Transition.StateAfter);
        list->ResourceBarrier(1, &toRt);
        g_device->CreateShaderResourceView(g.mid.Get(), nullptr, SrvCpu(li, e, 1));
        g_pass.Draw(list, SpatialKind::Rcas, chain, SrvGpu(li, e, 1), RtvTarget(li, e), w, h,
                    MakeConstants(plan, g_set.sharpness, srgb, g_set.calm));
    } else {
        g_pass.Draw(list, SpatialKind::Easu, chain, from, RtvTarget(li, e), w, h, MakeConstants(plan, 0.0f, srgb));
    }
    std::swap(read.Transition.StateBefore, read.Transition.StateAfter);
    list->ResourceBarrier(1, &read);
}

// The kept part of an eye's image copied into `to` (in NON_PIXEL_SHADER_RESOURCE, and left so): as the game drew it, or (`edges`) from the
// edges' result.
void CopyKept(ID3D12GraphicsCommandList* list, int li, int e, ID3D12Resource* image, const EyePlan& p, bool edges, ID3D12Resource* to) {
    ID3D12Resource* give = image;
    EyePlan on = p;
    D3D12_RESOURCE_STATES rest = D3D12_RESOURCE_STATE_COMMON;
    if (edges) {
        D3D12_RESOURCE_BARRIER look = Transition(image, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        list->ResourceBarrier(1, &look);
        D3D12_GPU_DESCRIPTOR_HANDLE unused{};
        RecordEdges(list, li, e, image, p, &on, &unused);
        std::swap(look.Transition.StateBefore, look.Transition.StateAfter);
        list->ResourceBarrier(1, &look);
        give = g_edgesPass.Result();
        rest = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    }
    D3D12_RESOURCE_BARRIER b[2] = {Transition(give, rest, D3D12_RESOURCE_STATE_COPY_SOURCE),
                                   Transition(to, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST)};
    list->ResourceBarrier(2, b);
    D3D12_TEXTURE_COPY_LOCATION dst{};
    dst.pResource = to;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION src{};
    src.pResource = give;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    const D3D12_BOX box{on.srcX, on.srcY, 0, on.srcX + on.srcW, on.srcY + on.srcH, 1};
    list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
    for (D3D12_RESOURCE_BARRIER& t : b) std::swap(t.Transition.StateBefore, t.Transition.StateAfter);
    list->ResourceBarrier(2, b);
}

// One eye by FSR or DLSS: with its own history (`history`: EyeTemporal has all it needs), or the image by itself. `frameMs`: since the last
// pair. False: there is nothing to show (refused, said once; or DLSS's first picture), and the caller draws it by `spatial`.
bool RecordUpscaled(ID3D12GraphicsCommandList* list, int li, int e, const stereo::EyeImage& eye, const EyePlan& p, bool history, float frameMs) {
    const bool byDlss = g_mode == EyeMode::Dlss;
    const bool floatImage = g_imageFormat == kFmtRgba16Float;
    EyeGpu& g = g_eye[e];
    ID3D12DescriptorHeap* heaps[] = {g_srvHeap.Get()};
    EyeInputs x;
    x.list = list;
    // With a history the image goes in raw: the edges pass would smooth away what the jitter shows, a new way every frame.
    x.color = history ? eyetemporal::Colour(e) : g.fsrIn.Get();
    CopyKept(list, li, e, eye.texture, p, g_edgesOn && !history, x.color);
    x.depth = g.fsrDepth.Get();
    x.motionVectors = g.fsrMv.Get();
    x.output = g.mid.Get();
    x.render = {p.srcW, p.srcH};
    x.jitter = {};
    x.mvScale = {};
    x.nearM = 0.1f;
    x.farM = g_history ? 10000.0f : 0.0f;  // as the contexts were made (Prepare): with a far plane, or without
    x.fovYRad = p.fov.angleUp - p.fov.angleDown;
    const float sharpness = history ? HistorySharpness(g_set) : g_set.sharpness;
    x.sharpen = RcasSharp(sharpness) > 0.0f;
    x.sharpness = sharpness;
    x.dispatchFlags = FinishedFrameDispatchFlags(floatImage);
    // By itself: no depth, no motion vectors, every frame a fresh history.
    x.frame.gameReset = true;
    x.frame.nowMs = GetTickCount64();
    bool have = !history;
    if (history) {
        // ... or with its own: Fill puts all of it in place of the empty ones, and says itself when it must start anew.
        have = eyetemporal::Fill(list, li, e, eye, &x);
        x.frame.gameFrameMs = frameMs;
    }
    if (byDlss && g_set.dlssFlipX) x.jitter.x = -x.jitter.x;
    if (byDlss && g_set.dlssFlipY) x.jitter.y = -x.jitter.y;
    uint32_t code = 0;
    if (have) {
        D3D12_RESOURCE_BARRIER out = Transition(g.mid.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list->ResourceBarrier(1, &out);
        code = byDlss ? dlss::path::Dispatch(e, x) : g_fsr->Dispatch(e, x);
        std::swap(out.Transition.StateBefore, out.Transition.StateAfter);
        list->ResourceBarrier(1, &out);
    }
    list->SetDescriptorHeaps(1, heaps);  // Fill, FSR and NGX bind their own (SpatialPass::Draw sets all the rest again)
    if (code != 0 && byDlss && !g_dlssBroken) {
        g_dlssBroken = true;
        g_brokenWhy = "DLSS refused a frame";
        Log("upscale: DLSS refused the %s eye's frame (%s): spatial draws it, and from the next pair on, until the file changes", EyeName(e),
            dlss::path::Refusal(e).c_str());
    } else if (code != 0 && !byDlss && !g_fsrBroken) {
        g_fsrBroken = true;
        g_brokenWhy = "FSR refused a frame";
        Log("upscale: FSR refused the %s eye's dispatch (code %u, %s): spatial draws it, and from the next pair on, until the file changes",
            EyeName(e), code, FfxCodeText(code));
    }
    if (!have || code != 0 || (byDlss && !dlss::path::Show(e))) return false;
    const bool sharpen = byDlss && x.sharpen;  // FSR has sharpened already
    g_device->CreateShaderResourceView(g.mid.Get(), nullptr, SrvCpu(li, e, 1));
    g_pass.Draw(list, sharpen ? SpatialKind::Rcas : SpatialKind::Copy, static_cast<DXGI_FORMAT>(g_chainFormat), SrvGpu(li, e, 1),
                RtvTarget(li, e), p.outW, p.outH, MakeConstants(p, sharpen ? sharpness : 0.0f, SrgbTarget(g_chainFormat)));
    return true;
}

// Milliseconds since the last pair was recorded, 0 (not known) for the first one. GetTickCount64 goes in steps of 16.
float SinceLastPair() {
    LARGE_INTEGER now{}, hz{};
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&hz);
    const int64_t last = std::exchange(g_pairQpc, now.QuadPart);
    return last && hz.QuadPart ? static_cast<float>(1000.0 * static_cast<double>(now.QuadPart - last) / static_cast<double>(hz.QuadPart)) : 0.0f;
}

}  // namespace

void Record(ID3D12GraphicsCommandList* list, int listIndex, const stereo::EyeImage pair[2], const EyePlan plans[2],
            ID3D12Resource* const target[2]) {
    if (!list || listIndex < 0 || listIndex >= kListSlots) return;
    const int li = listIndex;
    ID3D12DescriptorHeap* heaps[] = {g_srvHeap.Get()};
    const float frameMs = SinceLastPair();
    // Both eyes go one way. Without a history for this pair: FSR takes the images by themselves, and so does DLSS when it is told to try
    // (dlss_single); else spatial.
    const bool upscaler = g_mode == EyeMode::Fsr || g_mode == EyeMode::Dlss;
    const bool history = upscaler && g_history && eyetemporal::Pair(pair, plans, plans[0].outW, plans[0].outH);
    const bool byUpscaler = history || g_mode == EyeMode::Fsr || (g_mode == EyeMode::Dlss && g_set.dlssSingle);
    bool shown = byUpscaler;
    g_edgeStamps[li] = 0;
    for (int e = 0; e < kEyes; ++e) {
        g_plan[e] = plans[e];
        list->EndQuery(g_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, static_cast<UINT>(li * kStampsPerList + e * 2));
        D3D12_RENDER_TARGET_VIEW_DESC rtv{};
        rtv.Format = static_cast<DXGI_FORMAT>(g_chainFormat);
        rtv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        g_device->CreateRenderTargetView(target[e], &rtv, RtvTarget(li, e));
        list->SetDescriptorHeaps(1, heaps);
        if (!byUpscaler || !RecordUpscaled(list, li, e, pair[e], plans[e], history, frameMs)) {
            shown = false;
            RecordSpatial(list, li, e, pair[e], plans[e]);
        }
        list->EndQuery(g_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, static_cast<UINT>(li * kStampsPerList + e * 2 + 1));
    }
    const bool byDlss = g_mode == EyeMode::Dlss;
    NoteWay(!shown ? Way::Spatial : byDlss ? (history ? Way::Dlss : Way::DlssSingle) : (history ? Way::Fsr : Way::FsrSingle));
    list->ResolveQueryData(g_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, static_cast<UINT>(li * kStampsPerList),
                           g_calmOn ? kEdgeStamps : kEyeStamps, g_readback.Get(), sizeof(uint64_t) * li * kStampsPerList);
    for (int e = 0; e < kEyes; ++e)
        if (g_edgeStamps[li] & (1u << e))
            list->ResolveQueryData(g_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, static_cast<UINT>(li * kStampsPerList + kEdgeStamps + e), 1,
                                   g_readback.Get(), sizeof(uint64_t) * (li * kStampsPerList + kEdgeStamps + e));
    g_stampPending[li] = true;
    g_calmStamps[li] = g_calmOn;
    ++g_pairs;
}

void ListDone(int listIndex) {
    if (listIndex < 0 || listIndex >= kListSlots || !g_stampPending[listIndex]) return;
    g_stampPending[listIndex] = false;
    if (!g_stamps || g_ticksPerMs <= 0) return;
    const uint64_t* t = g_stamps + listIndex * kStampsPerList;
    for (int e = 0; e < kEyes; ++e) {
        const uint64_t a = t[e * 2], b = t[e * 2 + 1];
        if (b < a) continue;
        const double ms = static_cast<double>(b - a) / g_ticksPerMs;
        if (ms > 1000.0) continue;  // not a real pair of stamps
        g_gpuSum[e] += ms;
        if (ms > g_gpuMax[e]) g_gpuMax[e] = ms;
        ++g_gpuN[e];
        uint64_t before = a;  // the calm pass's start: the eye's, or the end of its edges
        if ((g_edgeStamps[listIndex] & (1u << e)) && t[kEdgeStamps + e] >= a) {
            before = t[kEdgeStamps + e];
            const double edgeMs = static_cast<double>(before - a) / g_ticksPerMs;
            g_edgeSum += edgeMs;
            if (edgeMs > g_edgeMax) g_edgeMax = edgeMs;
            ++g_edgeN;
        }
        if (!g_calmStamps[listIndex] || t[kEyeStamps + e] < before) continue;
        const double calmMs = static_cast<double>(t[kEyeStamps + e] - before) / g_ticksPerMs;
        g_calmStats.gpuSum += calmMs;
        if (calmMs > g_calmStats.gpuMax) g_calmStats.gpuMax = calmMs;
        ++g_calmStats.gpuN;
    }
}

}  // namespace rv::upscale::eyes
