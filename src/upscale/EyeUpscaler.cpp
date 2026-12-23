// FSR per eye: two FidelityFX upscale contexts (upscale/EyeUpscaler.h).
#include "upscale/EyeUpscaler.h"

#include <ffx_api/dx12/ffx_api_dx12.h>
#include <ffx_api/ffx_upscale.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "common/Log.h"

namespace rv::upscale {
namespace {

std::atomic<uint64_t> g_msgErrors{0};
std::atomic<uint64_t> g_msgWarnings{0};
std::atomic<uint32_t> g_msgLogged{0};
constexpr uint32_t kMsgLogMost = 20;  // then counted only

// AMD's runtime messages (with FFX_UPSCALE_ENABLE_DEBUG_CHECKING). May come from the render thread:
// Log only queues the line, never writes or waits.
void OnFfxMessage(uint32_t type, const wchar_t* message) {
    (type == FFX_API_MESSAGE_TYPE_ERROR ? g_msgErrors : g_msgWarnings).fetch_add(1, std::memory_order_relaxed);
    if (g_msgLogged.fetch_add(1, std::memory_order_relaxed) >= kMsgLogMost) return;
    char text[320]{};
    if (message) WideCharToMultiByte(CP_UTF8, 0, message, -1, text, sizeof(text) - 1, nullptr, nullptr);
    Log("fsr: AMD's runtime %s: %s", type == FFX_API_MESSAGE_TYPE_ERROR ? "ERROR" : "warning", text);
}

// A null texture gives an empty resource (an optional input left out).
FfxApiResource Res(ID3D12Resource* r, uint32_t state) { return ffxApiGetResourceDX12(r, state); }

const char* EyeName(int eye) { return eye ? "right" : "left"; }

// A texture AMD's code can take: it throws at a multisampled one, and reads past the end of one that is too small.
bool Takes(ID3D12Resource* r, Size least, bool written = false) {
    if (!r) return false;
    const D3D12_RESOURCE_DESC d = r->GetDesc();
    return d.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && d.SampleDesc.Count == 1 && d.DepthOrArraySize == 1 && d.Width >= least.w &&
           d.Height >= least.h && d.Width <= kMaxSide && d.Height <= kMaxSide && !(d.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) &&
           (!written || (d.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS));
}

}  // namespace

uint64_t EyeUpscaler::MessageErrors() { return g_msgErrors.load(std::memory_order_relaxed); }
uint64_t EyeUpscaler::MessageWarnings() { return g_msgWarnings.load(std::memory_order_relaxed); }

uint64_t EyeUpscaler::Fsr4Provider() {
    if (!config_.preferFsr4 || !ffx_.Loaded()) return 0;
    uint64_t count = 0;
    ffxQueryDescGetVersions q{};
    q.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
    q.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    q.device = device_;
    q.outputCount = &count;
    uint32_t r = ffx_.Query(nullptr, &q.header);
    if (r != FFX_API_RETURN_OK || count == 0) {
        Log("fsr: the upscaler providers could not be listed (%s, %llu): the DLL's default", FfxCodeText(r),
            static_cast<unsigned long long>(count));
        return 0;
    }
    constexpr uint64_t kMost = 16;
    uint64_t ids[kMost]{};
    const char* names[kMost]{};
    if (count > kMost) count = kMost;
    q.versionIds = ids;
    q.versionNames = names;
    r = ffx_.Query(nullptr, &q.header);
    if (r != FFX_API_RETURN_OK) {
        Log("fsr: the upscaler providers could not be listed (%s): the DLL's default", FfxCodeText(r));
        return 0;
    }
    std::string list;
    for (uint64_t i = 0; i < count; ++i) {
        char one[96];
        snprintf(one, sizeof(one), "%s%s (0x%llX)", i ? ", " : "", names[i] ? names[i] : "?",
                 static_cast<unsigned long long>(ids[i]));
        list += one;
    }
    const int pick = PickFsr4(names, count);
    Log("fsr: upscaler providers offered: %s; %s", list.c_str(),
        pick >= 0 ? "the FSR 4 one is asked for" : "no FSR 4 among them (not an RX 9000, or AMD's driver does not offer it): the DLL's default");
    return pick >= 0 ? ids[pick] : 0;
}

bool EyeUpscaler::MakeContext(int eye, uint64_t providerOverride) {
    ffxCreateBackendDX12Desc backend{};
    backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
    backend.device = device_;
    ffxCreateContextDescUpscale create{};
    create.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    create.header.pNext = &backend.header;
    create.flags = CreateFlags(config_.shape);
    create.maxRenderSize = {render_.w, render_.h};
    create.maxUpscaleSize = {config_.eye.w, config_.eye.h};
    create.fpMessage = config_.shape.debugChecking ? &OnFfxMessage : nullptr;
    ffxOverrideVersion version{};
    if (providerOverride) {
        version.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
        version.header.pNext = &backend.header;
        version.versionId = providerOverride;
        create.header.pNext = &version.header;
    }
    ffxContext context = nullptr;
    uint32_t made = ffx_.CreateContext(&context, &create.header);
    if (providerOverride && (made != FFX_API_RETURN_OK || !context)) {
        Log("fsr: the %s eye's FSR 4 context was not made (%s): the DLL's default instead", EyeName(eye), FfxCodeText(made));
        context = nullptr;
        create.header.pNext = &backend.header;
        made = ffx_.CreateContext(&context, &create.header);
    }
    if (made != FFX_API_RETURN_OK || !context) {
        Log("fsr: the %s eye's context was NOT made (%u, %s): eye %ux%u, render up to %ux%u, flags 0x%X", EyeName(eye), made,
            FfxCodeText(made), config_.eye.w, config_.eye.h, render_.w, render_.h, create.flags);
        return false;
    }
    context_[eye] = context;
    ffxQueryGetProviderVersion query{};
    query.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    if (ffx_.Query(&context_[eye], &query.header) == FFX_API_RETURN_OK && query.versionName) {
        strncpy_s(provider_[eye], query.versionName, _TRUNCATE);
        providerId_[eye] = query.versionId;
    }
    Log("fsr: the %s eye's context made: %s (provider 0x%llX)%s, eye %ux%u, render up to %ux%u (%s), flags 0x%X",
        EyeName(eye), provider_[eye][0] ? provider_[eye] : "?", static_cast<unsigned long long>(providerId_[eye]),
        provider_[eye][0] == '4' ? ": FSR 4 from AMD's driver" : "", config_.eye.w, config_.eye.h, render_.w,
        render_.h, PresetName(config_.preset), create.flags);
    return true;
}

bool EyeUpscaler::Create(ID3D12Device* device, const EyeUpscalerConfig& config) {
    Destroy();
    config_ = config;
    device_ = device;
    if (!ffx_.Loaded() || !device) {
        Log("fsr: per eye off: %s", !ffx_.Loaded() ? "the FidelityFX API DLL is not loaded" : "no D3D12 device");
        return false;
    }
    if (const HRESULT gone = device->GetDeviceRemovedReason(); FAILED(gone)) {  // AMD's code would crash on it
        Log("fsr: per eye off: %s (0x%08X)", FfxCodeText(kFfxNoDevice), static_cast<unsigned>(gone));
        return false;
    }
    if (!UsableEye(config.eye)) {
        Log("fsr: per eye off: the eye size %ux%u is not usable", config.eye.w, config.eye.h);
        return false;
    }
    render_ = config.maxRender.w && config.maxRender.h ? config.maxRender : RenderSize(config.eye, config.preset);
    if (render_.w < kMinSide || render_.h < kMinSide || render_.w > config.eye.w || render_.h > config.eye.h) {
        Log("fsr: per eye off: the render size %ux%u (%s of %ux%u) is too small or larger than the eye", render_.w,
            render_.h, config.maxRender.w ? "given" : PresetName(config.preset), config.eye.w, config.eye.h);
        return false;
    }
    phases_ = JitterPhaseCount(render_.w, config.eye.w);
    const uint64_t fsr4 = Fsr4Provider();
    for (int eye = 0; eye < kEyes; ++eye) {
        if (!MakeContext(eye, fsr4)) {
            Destroy();
            return false;
        }
        clock_[eye].Fresh();
    }
    ready_ = true;
    Log("fsr: per eye ready: two contexts, %ux%u from up to %ux%u (%s, %.2fx), %d jitter phases", config.eye.w,
        config.eye.h, render_.w, render_.h, config.maxRender.w ? "size given" : PresetName(config.preset),
        static_cast<double>(config.eye.w) / static_cast<double>(render_.w), phases_);
    return true;
}

bool EyeUpscaler::Resize(const EyeUpscalerConfig& config) {
    if (ready_ && config.eye == config_.eye && config.preset == config_.preset && config.maxRender == config_.maxRender &&
        CreateFlags(config.shape) == CreateFlags(config_.shape) && config.preferFsr4 == config_.preferFsr4) {
        return true;
    }
    Log("fsr: per eye made again: eye %ux%u %s (was %ux%u %s)", config.eye.w, config.eye.h, PresetName(config.preset),
        config_.eye.w, config_.eye.h, PresetName(config_.preset));
    return Create(device_, config);
}

void EyeUpscaler::Destroy() {
    for (int eye = 0; eye < kEyes; ++eye) {
        if (context_[eye]) ffx_.DestroyContext(&context_[eye]);
        context_[eye] = nullptr;
        provider_[eye][0] = 0;
        providerId_[eye] = 0;
    }
    ready_ = false;
}

uint32_t EyeUpscaler::Dispatch(int eye, const EyeInputs& in) {
    eye &= 1;
    if (!ready_ || !context_[eye]) return FFX_API_RETURN_ERROR;
    if (!in.list || !in.color || !in.depth || !in.motionVectors || !in.output || in.render.w == 0 ||
        in.render.h == 0 || in.render.w > render_.w || in.render.h > render_.h) {
        failed_[eye].fetch_add(1, std::memory_order_relaxed);
        lastError_[eye].store(FFX_API_RETURN_ERROR_PARAMETER, std::memory_order_relaxed);
        return FFX_API_RETURN_ERROR_PARAMETER;
    }
    // What would make AMD's code throw or crash, asked first (docs/UPSCALE.md "When AMD's file throws").
    const auto no = [&](uint32_t code) {
        failed_[eye].fetch_add(1, std::memory_order_relaxed);
        lastError_[eye].store(code, std::memory_order_relaxed);
        return code;
    };
    if (FAILED(device_->GetDeviceRemovedReason())) return no(kFfxNoDevice);
    if (!Takes(in.color, in.render) || !Takes(in.depth, in.render) || !Takes(in.motionVectors, in.render) || !Takes(in.output, config_.eye, true) ||
        (in.exposure && !Takes(in.exposure, {1, 1})) || (in.reactive && !Takes(in.reactive, in.render)) ||
        (in.transparency && !Takes(in.transparency, in.render)))
        return no(kFfxBadTexture);
    const EyeFrame frame = clock_[eye].Next(in.frame);
    const Planes planes = DispatchPlanes(in.nearM, in.farM, config_.shape.reversedZ, config_.shape.infiniteFar);

    ffxDispatchDescUpscale d{};
    d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    d.commandList = in.list;
    d.color = Res(in.color, in.inputState);
    d.depth = Res(in.depth, in.inputState);
    d.motionVectors = Res(in.motionVectors, in.inputState);
    d.exposure = Res(in.exposure, in.inputState);
    d.reactive = Res(in.reactive, in.inputState);
    d.transparencyAndComposition = Res(in.transparency, in.inputState);
    d.output = Res(in.output, in.outputState);
    d.jitterOffset = {in.jitter.x, in.jitter.y};
    d.motionVectorScale = {in.mvScale.x, in.mvScale.y};
    d.renderSize = {in.render.w, in.render.h};
    d.upscaleSize = {config_.eye.w, config_.eye.h};
    d.enableSharpening = in.sharpen;
    d.sharpness = in.sharpness;
    d.frameTimeDelta = frame.frameMs;
    d.preExposure = in.preExposure > 0.0f ? in.preExposure : 1.0f;
    d.reset = frame.reset;
    d.cameraNear = planes.cameraNear;
    d.cameraFar = planes.cameraFar;
    d.cameraFovAngleVertical = in.fovYRad;
    d.viewSpaceToMetersFactor = in.viewToMeters;
    d.flags = in.dispatchFlags;
    const uint32_t r = ffx_.Dispatch(&context_[eye], &d.header);
    if (r == kFfxThrew || r == kFfxFaulted) ready_ = false;  // these contexts are done with: Create makes new ones, if it is asked again

    dispatches_[eye].fetch_add(1, std::memory_order_relaxed);
    if (frame.reset) {
        resets_[eye].fetch_add(1, std::memory_order_relaxed);
        lastWhy_[eye].store(frame.why, std::memory_order_relaxed);
    }
    if (r != FFX_API_RETURN_OK) {
        failed_[eye].fetch_add(1, std::memory_order_relaxed);
        lastError_[eye].store(r, std::memory_order_relaxed);
    }
    lastFrameMs_[eye].store(frame.frameMs, std::memory_order_relaxed);
    lastJitterX_[eye].store(in.jitter.x, std::memory_order_relaxed);
    lastJitterY_[eye].store(in.jitter.y, std::memory_order_relaxed);
    return r;
}

EyeStats EyeUpscaler::Stats(int eye) const {
    eye &= 1;
    EyeStats s;
    s.dispatches = dispatches_[eye].load(std::memory_order_relaxed);
    s.resets = resets_[eye].load(std::memory_order_relaxed);
    s.failed = failed_[eye].load(std::memory_order_relaxed);
    s.lastError = lastError_[eye].load(std::memory_order_relaxed);
    s.lastWhy = lastWhy_[eye].load(std::memory_order_relaxed);
    s.lastFrameMs = lastFrameMs_[eye].load(std::memory_order_relaxed);
    s.lastJitter = {lastJitterX_[eye].load(std::memory_order_relaxed), lastJitterY_[eye].load(std::memory_order_relaxed)};
    return s;
}

}  // namespace rv::upscale
