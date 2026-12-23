// Each eye's temporal inputs on the headset's queue (upscale/EyeTemporal.h). Written new for Rubicon Eyes.
#include "upscale/EyeTemporal.h"

#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <string>

#include "common/Log.h"
#include "upscale/MadeAside.h"
#include "upscale/TemporalPass.h"
#include "xr/EyeInputsLive.h"

namespace rv::upscale::eyetemporal {
namespace {

using Microsoft::WRL::ComPtr;
using temporal::Reset;

constexpr int kEyes = 2;
constexpr D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

bool g_on = false, g_jitter = false, g_mask = false;
bool g_broken = false;  // not made for these settings: today's path until the file changes
bool g_ready = false;   // Prepare made this pair's

ID3D12Device* g_device = nullptr;
TemporalPass g_pass;
ComPtr<ID3D12DescriptorHeap> g_heap;  // shader-visible: [list][eye][TemporalPass::kDescriptors]
UINT g_step = 0;

struct Eye {
    ComPtr<ID3D12Resource> colour[2], depth[2], mv, mask;  // all rest in NON_PIXEL_SHADER_RESOURCE
    int turn = 0;                                          // the one this image goes into
    bool haveLast = false;
    temporal::Shot last, now;
};
Eye g_eye[kEyes];
uint32_t g_w = 0, g_h = 0;
int64_t g_format = 0;
bool g_pairOk = false;
Reset g_why = Reset::First;  // both eyes start again together
const char* g_missing = "";

constexpr int kJitterAfter = 30;   // pairs in a row with all inputs before a jitter is asked for
constexpr int kJitterGivenUp = 90;  // pairs in a row not drawn with the one asked for
int g_run = 0, g_strange = 0;
bool g_jitterOff = false;  // given up until the file changes

struct Counted {
    uint64_t pairs = 0, used = 0, resets[temporal::kResets] = {}, noDepth = 0, notRead = 0, noCamera = 0, noBody = 0;
    uint64_t ours[4] = {};  // by eyeinputs::Board::Whose, of the pairs while a jitter is wanted
    uint64_t gameJitter = 0;
    Jitter asked, strange;  // the last pair not drawn as asked: what was, and what its projection holds
    double jitterMost = 0;
    temporal::DepthLens lens;
} g_count;

D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
    return b;
}

bool Make(DXGI_FORMAT format, uint32_t w, uint32_t h, bool uav, ComPtr<ID3D12Resource>* out) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = w;
    d.Height = h;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.Format = format;
    d.SampleDesc = {1, 0};
    d.Flags = uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
    out->Reset();
    return SUCCEEDED(MakeUncleared(g_device, d, kRead, IID_PPV_ARGS(out->GetAddressOf())));  // each is written before it is read (`history`)
}

void Drop() {
    for (Eye& e : g_eye) e = Eye{};
    g_w = g_h = 0;
    g_format = 0;
}

void Srv(ID3D12Resource* r, DXGI_FORMAT f, D3D12_CPU_DESCRIPTOR_HANDLE at) {
    D3D12_SHADER_RESOURCE_VIEW_DESC v{};
    v.Format = f;
    v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    v.Texture2D.MipLevels = 1;
    g_device->CreateShaderResourceView(r, &v, at);
}

}  // namespace

void Compile() { TemporalPass::Compile(); }

void Configure(const EyeOutSettings& s) {
    const bool on = s.temporal && (s.mode == EyeMode::Fsr || s.mode == EyeMode::Dlss);
    if (on != g_on || (on && (s.temporalJitter != g_jitter || s.temporalMask != g_mask)))
        Log("upscale: each eye's own history %s%s%s", on ? "ON (temporal): its depth, its vectors against its own last image" : "off",
            on ? (s.temporalJitter ? "; jitter on (the camera's lens shift)" : "; no jitter of ours") : "", on && s.temporalMask ? "; mask on" : "");
    if (s.temporal && !on && s.mode != EyeMode::Off) Log("upscale: `temporal on` works with `fsr` and `dlss` only");
    if (s.temporalJitter && !on) Log("upscale: `jitter on` does nothing without `temporal on` and `fsr` or `dlss`");
    g_run = g_strange = 0;
    g_jitterOff = false;
    eyeinputs::Live().NoteShift(0);
    g_on = on;
    g_jitter = s.temporalJitter;
    g_mask = s.temporalMask;
    g_broken = false;
    if (!on) eyeinputs::Live().Stop();
}

bool Wanted() { return g_on && !g_broken; }

void Rest(void (*idle)()) {
    if (g_ready) eyeinputs::Live().Stop();
    g_ready = g_pairOk = false;
    g_run = 0;
    if (!g_w) return;
    idle();
    Drop();
}

bool Prepare(ID3D12Device* device, Size render, int64_t format, int32_t phases, void (*idle)()) {
    if (!Wanted() || !device) {
        Rest(idle);
        return false;
    }
    g_ready = false;
    g_device = device;
    bool ok = g_pass.Init(device);
    if (ok && !g_heap) {
        const D3D12_DESCRIPTOR_HEAP_DESC d{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kLists * kEyes * TemporalPass::kDescriptors,
                                           D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        ok = SUCCEEDED(device->CreateDescriptorHeap(&d, IID_PPV_ARGS(&g_heap)));
        g_step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    }
    if (ok && (g_w != render.w || g_h != render.h || g_format != format)) {
        idle();
        Drop();
        for (Eye& e : g_eye) {
            for (int i = 0; i < 2 && ok; ++i)
                ok = Make(static_cast<DXGI_FORMAT>(format), render.w, render.h, false, &e.colour[i]) && Make(kTemporalDepthFormat, render.w, render.h, true, &e.depth[i]);
            ok = ok && Make(kTemporalMvFormat, render.w, render.h, true, &e.mv) && Make(kTemporalMaskFormat, render.w, render.h, true, &e.mask);
        }
        if (ok) {
            g_w = render.w;
            g_h = render.h;
            g_format = format;
            Log("upscale: each eye's own history: textures of %ux%u made, %.0f MB", g_w, g_h,
                kEyes * static_cast<double>(g_w) * g_h * (2 * (format == kFmtRgba16Float ? 8 : 4) + 2 * 4 + 4 + 1) / (1024.0 * 1024.0));
        }
    }
    if (!ok) {
        idle();
        Drop();
        g_broken = true;
        eyeinputs::Live().Stop();
        Log("upscale: each eye's own history could not be set up (%ux%u): without it until the file changes", render.w, render.h);
        return false;
    }
    eyeinputs::Live().Want(true, g_jitter && !g_jitterOff && g_run >= kJitterAfter, phases, GetTickCount64());
    g_ready = true;
    return true;
}

namespace {

// The jitter a pair is told to be drawn with: what the frame's own constants show, if it is ours. Any other offset in the projection is the
// game's own anti-aliasing's (Antialiasing HIGH), which has taken it out of the picture again before we get it: then none is told.
Jitter Told(uint64_t frame, const Jitter& drawn, uint64_t nowMs) {
    using Whose = eyeinputs::Board::Whose;
    const Whose whose = eyeinputs::Live().WhoseJitter(frame, drawn, nowMs);
    if (eyeinputs::Live().WantsJitter()) {
        ++g_count.ours[static_cast<int>(whose)];
        g_strange = whose == Whose::No ? g_strange + 1 : 0;
        if (whose == Whose::No) {
            eyeinputs::Live().JitterFor(frame, &g_count.asked);
            g_count.strange = drawn;
        }
        const bool refused = eyeinputs::Live().Shift() == 2;
        if (refused || g_strange >= kJitterGivenUp) {
            g_jitterOff = true;
            Log("upscale: `jitter on` is given up until the file changes: %s. The last one: asked for %+.3f, %+.3f px, drawn with %+.3f, %+.3f. "
                "The history goes on without it",
                refused ? "what is at the camera's lens shift is none, and nothing was written there"
                        : "the frames are not drawn with the offset asked for (docs/EYE-TEMPORAL.md \"The jitter\")",
                static_cast<double>(g_count.asked.x), static_cast<double>(g_count.asked.y), static_cast<double>(drawn.x), static_cast<double>(drawn.y));
        }
    } else if (whose == Whose::No && !temporal::SameJitter({}, drawn, 0.05f)) {
        ++g_count.gameJitter;
    }
    return whose == Whose::No ? Jitter{} : drawn;
}

}  // namespace

bool Pair(const stereo::EyeImage pair[2], const EyePlan plans[2], uint32_t outW, uint32_t outH) {
    g_pairOk = false;
    if (!g_ready) {
        g_missing = "it could not be set up";
        return false;
    }
    ++g_count.pairs;
    // What both images were drawn with, as native stereo's worker read it out of the frame's own constants.
    eyeinputs::Drawn drawn;
    const uint64_t now = GetTickCount64();
    const bool same = pair[0].gameFrame == pair[1].gameFrame;
    const bool read = same && eyeinputs::Live().Find(pair[0].gameFrame, &drawn);
    const bool depths = pair[0].depth && pair[1].depth;
    const bool fit = plans[0].srcW <= g_w && plans[0].srcH <= g_h && plans[1].srcW <= g_w && plans[1].srcH <= g_h;
    bool cameras = true;
    for (int e = 0; e < kEyes; ++e) {
        g_eye[e].now.s = calm::ShotOf(pair[e].haveCamera ? pair[e].camera : nullptr, pair[e].view.fov, plans[e], pair[e].format, now);
        cameras = cameras && g_eye[e].now.s.cam.ok;
    }
    if (!depths) ++g_count.noDepth;
    if (!read) ++g_count.notRead;
    if (!cameras) ++g_count.noCamera;
    g_missing = !same      ? "the two eyes' images are not of one game frame (alternate-eye rendering)"
                : !depths  ? "the game's depth did not come with the images (`temporal probe` says why)"
                : !read    ? "the lens the frame was drawn with was not read from its constants"
                : !cameras ? "the camera the frame was drawn from is not known"
                : !fit     ? "the kept part is larger than its textures"
                           : "";
    if (*g_missing) {
        for (Eye& e : g_eye) e.haveLast = false;  // without a history for this pair; the next one starts again
        g_run = 0;                                // ... and without a jitter until they come steadily again
        return false;
    }
    if (g_run < kJitterAfter) ++g_run;
    const Jitter told = Told(pair[0].gameFrame, drawn.jitter, now);
    Reset why = Reset::None;
    for (int e = 0; e < kEyes; ++e) {
        temporal::Shot& s = g_eye[e].now;
        s.jitter = told;
        s.lens = drawn.lens;
        s.body = pair[e].haveBody ? calm::CameraOf(pair[e].body) : calm::Camera{};
        s.outW = outW;
        s.outH = outH;
        s.frame = pair[e].gameFrame;
        const Reset r = temporal::Judge(g_eye[e].haveLast ? &g_eye[e].last : nullptr, s);
        if (r != Reset::None && why == Reset::None) why = r;
    }
    g_why = why;
    ++g_count.resets[static_cast<int>(why)];
    ++g_count.used;
    if (!pair[0].haveBody) ++g_count.noBody;
    g_count.lens = drawn.lens;
    g_count.jitterMost = std::max<double>(g_count.jitterMost, std::max(std::fabs(told.x), std::fabs(told.y)));
    g_pairOk = true;
    return true;
}

const char* Missing() { return g_missing; }

ID3D12Resource* Colour(int eye) { return g_ready ? g_eye[eye & 1].colour[g_eye[eye & 1].turn].Get() : nullptr; }

bool Fill(ID3D12GraphicsCommandList* list, int listIndex, int eye, const stereo::EyeImage& image, EyeInputs* x) {
    if (!g_ready || !g_pairOk || !list || listIndex < 0 || listIndex >= kLists) return false;
    Eye& e = g_eye[eye & 1];
    const int now = e.turn, was = 1 - e.turn;
    const bool history = g_why == Reset::None;
    const UINT at = static_cast<UINT>((listIndex * kEyes + (eye & 1)) * TemporalPass::kDescriptors);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = g_heap->GetCPUDescriptorHandleForHeapStart();
    D3D12_GPU_DESCRIPTOR_HANDLE gpu = g_heap->GetGPUDescriptorHandleForHeapStart();
    cpu.ptr += static_cast<SIZE_T>(at) * g_step;
    gpu.ptr += static_cast<UINT64>(at) * g_step;
    const auto next = [&] {
        const D3D12_CPU_DESCRIPTOR_HANDLE h = cpu;
        cpu.ptr += g_step;
        return h;
    };
    const DXGI_FORMAT colour = static_cast<DXGI_FORMAT>(g_format);
    Srv(image.depth, DXGI_FORMAT_R32_FLOAT, next());
    Srv(history ? e.depth[was].Get() : nullptr, DXGI_FORMAT_R32_FLOAT, next());
    Srv(e.colour[now].Get(), colour, next());
    Srv(history ? e.colour[was].Get() : nullptr, colour, next());
    g_device->CreateUnorderedAccessView(e.mv.Get(), nullptr, nullptr, next());
    g_device->CreateUnorderedAccessView(e.mask.Get(), nullptr, nullptr, next());
    g_device->CreateUnorderedAccessView(e.depth[now].Get(), nullptr, nullptr, next());
    D3D12_RESOURCE_BARRIER b[4] = {Transition(image.depth, D3D12_RESOURCE_STATE_COMMON, kRead), Transition(e.mv.Get(), kRead, kWrite),
                                   Transition(e.mask.Get(), kRead, kWrite), Transition(e.depth[now].Get(), kRead, kWrite)};
    list->ResourceBarrier(4, b);
    ID3D12DescriptorHeap* heaps[] = {g_heap.Get()};
    list->SetDescriptorHeaps(1, heaps);
    const bool ran = g_pass.Run(list, gpu, temporal::Make(e.now, history ? &e.last : nullptr, g_mask));
    for (D3D12_RESOURCE_BARRIER& t : b) std::swap(t.Transition.StateBefore, t.Transition.StateAfter);
    list->ResourceBarrier(4, b);
    if (!ran) {
        e.haveLast = false;
        return false;
    }
    x->color = e.colour[now].Get();
    x->depth = e.depth[now].Get();
    x->motionVectors = e.mv.Get();
    x->reactive = g_mask ? e.mask.Get() : nullptr;
    x->jitter = e.now.jitter;
    x->mvScale = {1.0f, 1.0f};
    temporal::PlanesOf(e.now.lens, &x->nearM, &x->farM);
    x->frame.gameReset = !history;
    x->frame.ownPrevious = true;
    e.last = e.now;
    e.haveLast = true;
    e.turn = was;
    return true;
}

void Stats(double seconds) {
    if (!g_count.pairs || seconds <= 0) {
        g_count = Counted{};
        return;
    }
    const Counted& c = g_count;
    const auto r = [&](Reset w) { return static_cast<unsigned long long>(c.resets[static_cast<int>(w)]); };
    float nearM = 0, farM = 0;
    if (c.lens.Ok()) temporal::PlanesOf(c.lens, &nearM, &farM);
    const int shift = eyeinputs::Live().Shift();
    using Whose = eyeinputs::Board::Whose;
    const auto o = [&](Whose w) { return static_cast<unsigned long long>(c.ours[static_cast<int>(w)]); };
    Log("upscale: temporal: per second: %.1f pairs, %.1f with a history or a fresh start (without: %llu for want of a depth, %llu of the lens, %llu of the "
        "camera); new starts: %llu first, %llu changed, %llu gap, %llu jump, %llu order; drawn with near %.2f far %.0f m; jitter told up to %.2f px "
        "(drawn as asked %llu, as the frame before's %llu, with a sign turned %llu, NOT as asked %llu; with the game's own, none told, %llu; our lens "
        "shift: %s); %llu without the AC's place",
        static_cast<double>(c.pairs) / seconds, static_cast<double>(c.used) / seconds, static_cast<unsigned long long>(c.noDepth),
        static_cast<unsigned long long>(c.notRead), static_cast<unsigned long long>(c.noCamera), r(Reset::First), r(Reset::Changed), r(Reset::Gap),
        r(Reset::Jump), r(Reset::Order), static_cast<double>(nearM), static_cast<double>(farM), c.jitterMost, o(Whose::Asked), o(Whose::Other),
        o(Whose::Turned), o(Whose::No), static_cast<unsigned long long>(c.gameJitter),
        !g_jitter      ? "off"
        : shift == 2   ? "REFUSED, what is there is no lens shift"
        : g_jitterOff  ? "given up"
        : shift == 1   ? "written"
                       : "not written yet",
        static_cast<unsigned long long>(c.noBody));
    if (o(Whose::No))
        Log("upscale: temporal: the last pair not drawn as asked: asked for %+.3f, %+.3f px, drawn with %+.3f, %+.3f",
            static_cast<double>(c.asked.x), static_cast<double>(c.asked.y), static_cast<double>(c.strange.x), static_cast<double>(c.strange.y));
    g_count = Counted{};
}

void Release() {
    eyeinputs::Live().Stop();
    Drop();
    g_heap.Reset();
    g_pass.Release();
    g_device = nullptr;
    g_ready = g_pairOk = false;
}

}  // namespace rv::upscale::eyetemporal
