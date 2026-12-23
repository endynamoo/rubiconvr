// NVIDIA NGX behind the table of upscale/DlssApi.h (docs/DLSS.md). Only in the add-on rubiconvr_dlss.dll (RUBICONVR_DLSS=ON), against NVIDIA's own
// headers and static library, which lie outside this repository (tools/fetch_dlss_sdk.ps1) and are under NVIDIA's licence.
// The calls and their order are the DLSS Programming Guide 310.6.0's (sections named), the parameters go through NVIDIA's
// own helpers (nvsdk_ngx_helpers.h). Written new for Rubicon Eyes.
#include "upscale/DlssNgx.h"

#ifndef RUBICONVR_DLSS
#error "DlssNgx.cpp is for the add-on (RUBICONVR_DLSS=ON)"
#endif

#include <nvsdk_ngx.h>
#include <nvsdk_ngx_helpers.h>

#include <atomic>
#include <cstring>

#include "common/Log.h"

namespace rv::upscale::dlss {
namespace {

// ---- upscale/DlssMath.h's numbers are the headers' ----------------------------------------------------------
static_assert(kNgxPerformance == NVSDK_NGX_PerfQuality_Value_MaxPerf);
static_assert(kNgxBalanced == NVSDK_NGX_PerfQuality_Value_Balanced);
static_assert(kNgxQuality == NVSDK_NGX_PerfQuality_Value_MaxQuality);
static_assert(kNgxDlaa == NVSDK_NGX_PerfQuality_Value_DLAA);
static_assert(kNgxIsHdr == NVSDK_NGX_DLSS_Feature_Flags_IsHDR);
static_assert(kNgxMvLowRes == NVSDK_NGX_DLSS_Feature_Flags_MVLowRes);
static_assert(kNgxMvJittered == NVSDK_NGX_DLSS_Feature_Flags_MVJittered);
static_assert(kNgxDepthInverted == NVSDK_NGX_DLSS_Feature_Flags_DepthInverted);
static_assert(kNgxAutoExposure == NVSDK_NGX_DLSS_Feature_Flags_AutoExposure);
static_assert(kDlssPresetDefault == NVSDK_NGX_DLSS_Hint_Render_Preset_Default);
static_assert(kDlssPresetJ == NVSDK_NGX_DLSS_Hint_Render_Preset_J);
static_assert(kDlssPresetK == NVSDK_NGX_DLSS_Hint_Render_Preset_K);
static_assert(kDlssPresetL == NVSDK_NGX_DLSS_Hint_Render_Preset_L);
static_assert(kDlssPresetM == NVSDK_NGX_DLSS_Hint_Render_Preset_M);
static_assert(kNgxSuccess == static_cast<uint32_t>(NVSDK_NGX_Result_Success));
static_assert(kNgxFail == static_cast<uint32_t>(NVSDK_NGX_Result_Fail));
static_assert(kNgxNotSupported == static_cast<uint32_t>(NVSDK_NGX_Result_FAIL_FeatureNotSupported));
static_assert(kNgxPlatformError == static_cast<uint32_t>(NVSDK_NGX_Result_FAIL_PlatformError));
static_assert(kNgxInvalidParameter == static_cast<uint32_t>(NVSDK_NGX_Result_FAIL_InvalidParameter));
static_assert(kNgxNotInitialized == static_cast<uint32_t>(NVSDK_NGX_Result_FAIL_NotInitialized));
static_assert(kNgxMissingInput == static_cast<uint32_t>(NVSDK_NGX_Result_FAIL_MissingInput));
static_assert(kNgxUnableToInitializeFeature == static_cast<uint32_t>(NVSDK_NGX_Result_FAIL_UnableToInitializeFeature));
static_assert(kNgxOutOfDate == static_cast<uint32_t>(NVSDK_NGX_Result_FAIL_OutOfDate));
static_assert(kNgxOutOfGpuMemory == static_cast<uint32_t>(NVSDK_NGX_Result_FAIL_OutOfGPUMemory));
static_assert(kNgxUnableToWrite == static_cast<uint32_t>(NVSDK_NGX_Result_FAIL_UnableToWriteToAppDataPath));
static_assert(kNgxDenied == static_cast<uint32_t>(NVSDK_NGX_Result_FAIL_Denied));
static_assert(kSupportCheckNotPresent == NVSDK_NGX_FeatureSupportResult_CheckNotPresent);
static_assert(kSupportDriver == NVSDK_NGX_FeatureSupportResult_DriverVersionUnsupported);
static_assert(kSupportAdapter == NVSDK_NGX_FeatureSupportResult_AdapterUnsupported);
static_assert(kSupportSystem == NVSDK_NGX_FeatureSupportResult_OSVersionBelowMinimumSupported);
static_assert(kSupportNotImplemented == NVSDK_NGX_FeatureSupportResult_NotImplemented);

// Ours for good (guide 5.2.1: a GUID-like text of the project's own; the driver knows the project by it).
constexpr const char* kProjectId = "e65db519-ef34-4103-bd25-b3ee2e2b0cce";
constexpr const char* kEngineVersion = "1.0";

// NGX's own words go to our log, and nowhere else (no files of its own). It may call from any thread; Log only queues the line.
constexpr uint32_t kMostLines = 60;
std::atomic<uint32_t> g_lines{0};
void NVSDK_CONV OnNgxLine(const char* message, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature) {
    if (!message) return;
    const uint32_t n = g_lines.fetch_add(1, std::memory_order_relaxed);
    if (n >= kMostLines) return;
    size_t length = strnlen(message, 400);
    while (length && (message[length - 1] == '\n' || message[length - 1] == '\r')) --length;
    Log("dlss: NGX: %.*s%s", static_cast<int>(length), message, n + 1 == kMostLines ? " (no more of its lines)" : "");
}

uint32_t Code(NVSDK_NGX_Result r) { return static_cast<uint32_t>(r); }

}  // namespace

namespace ngx {

uint32_t Create(NVSDK_NGX_Parameter* params, ID3D12GraphicsCommandList* list, const Feature& f, void** handle) {
    *handle = nullptr;
    if (!params) return kNgxNotInitialized;
    for (const char* hint : {NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality,
                             NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced,
                             NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance}) {
        params->Set(hint, f.preset);
    }
    // Give the video memory back at the release (3.14), or sizes that change would pile up.
    params->Set(NVSDK_NGX_Parameter_FreeMemOnReleaseFeature, 1);
    NVSDK_NGX_DLSS_Create_Params create{};
    create.Feature.InWidth = f.render.w;
    create.Feature.InHeight = f.render.h;
    create.Feature.InTargetWidth = f.out.w;
    create.Feature.InTargetHeight = f.out.h;
    create.Feature.InPerfQualityValue = static_cast<NVSDK_NGX_PerfQuality_Value>(f.quality);
    create.InFeatureCreateFlags = static_cast<int>(f.flags);
    create.InEnableOutputSubrects = false;
    NVSDK_NGX_Handle* made = nullptr;
    const uint32_t r = Code(NGX_D3D12_CREATE_DLSS_EXT(list, 1, 1, &made, params, &create));
    *handle = made;
    return r;
}

uint32_t Evaluate(NVSDK_NGX_Parameter* params, ID3D12GraphicsCommandList* list, void* handle, const Frame& f) {
    if (!params) return kNgxNotInitialized;
    NVSDK_NGX_D3D12_DLSS_Eval_Params e{};
    e.Feature.pInColor = f.color;
    e.Feature.pInOutput = f.output;
    e.pInDepth = f.depth;
    e.pInMotionVectors = f.motion;
    e.pInExposureTexture = f.exposure;
    e.InJitterOffsetX = f.jitter.x;
    e.InJitterOffsetY = f.jitter.y;
    e.InRenderSubrectDimensions.Width = f.render.w;
    e.InRenderSubrectDimensions.Height = f.render.h;
    e.InReset = f.reset ? 1 : 0;
    e.InMVScaleX = f.mvScale.x;  // 0: NVIDIA's helper makes it 1
    e.InMVScaleY = f.mvScale.y;
    e.InPreExposure = f.preExposure;
    e.InExposureScale = 1.0f;
    e.InFrameTimeDeltaInMsec = f.frameMs;
    return Code(NGX_D3D12_EVALUATE_DLSS_EXT(list, static_cast<NVSDK_NGX_Handle*>(handle), params, &e));
}

}  // namespace ngx

namespace {

class RealNgx final : public Api {
public:
    Requirements Ask(IDXGIAdapter* adapter, const Place& place) override {
        Requirements out;
        const wchar_t* paths[1] = {place.dll.c_str()};
        const NVSDK_NGX_FeatureCommonInfo info = Info(paths);
        NVSDK_NGX_FeatureDiscoveryInfo about{};
        about.SDKVersion = NVSDK_NGX_Version_API;
        about.FeatureID = NVSDK_NGX_Feature_SuperSampling;
        about.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
        about.Identifier.v.ProjectDesc.ProjectId = kProjectId;
        about.Identifier.v.ProjectDesc.EngineType = NVSDK_NGX_ENGINE_TYPE_CUSTOM;
        about.Identifier.v.ProjectDesc.EngineVersion = kEngineVersion;
        about.ApplicationDataPath = place.data.c_str();
        about.FeatureInfo = &info;
        NVSDK_NGX_FeatureRequirement need{};
        out.result = Code(NVSDK_NGX_D3D12_GetFeatureRequirements(adapter, &about, &need));
        out.support = static_cast<uint32_t>(need.FeatureSupported);
        out.leastSystem.assign(need.MinOSVersion, strnlen(need.MinOSVersion, sizeof(need.MinOSVersion)));
        return out;
    }

    uint32_t Start(ID3D12Device* device, const Place& place) override {
        const wchar_t* paths[1] = {place.dll.c_str()};
        const NVSDK_NGX_FeatureCommonInfo info = Info(paths);
        return Code(NVSDK_NGX_D3D12_Init_with_ProjectID(kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, kEngineVersion,
                                                        place.data.c_str(), device, &info, NVSDK_NGX_Version_API));
    }

    // Guide 5.2.6, in its order. An old driver that has no GetCapabilityParameters answers "out of date": then DLSS is off
    // and the log says so, instead of the deprecated GetParameters.
    Capabilities Look() override {
        Capabilities c;
        if (!params_) {
            c.result = Code(NVSDK_NGX_D3D12_GetCapabilityParameters(&params_));
            if (Failed(c.result)) {
                params_ = nullptr;
                return c;
            }
        }
        c.result = kNgxSuccess;
        int needs = 0, available = 0, feature = static_cast<int>(kNgxSuccess);
        unsigned major = 0, minor = 0;
        if (NVSDK_NGX_SUCCEED(params_->Get(NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needs))) c.needsDriver = needs != 0;
        if (NVSDK_NGX_SUCCEED(params_->Get(NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMajor, &major))) c.driverMajor = major;
        if (NVSDK_NGX_SUCCEED(params_->Get(NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMinor, &minor))) c.driverMinor = minor;
        if (NVSDK_NGX_SUCCEED(params_->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &available))) c.available = available != 0;
        if (NVSDK_NGX_SUCCEED(params_->Get(NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult, &feature)))
            c.featureResult = static_cast<uint32_t>(feature);
        return c;
    }

    Range Sizes(Size out, uint32_t quality) override {
        Range r;
        r.result = kNgxNotInitialized;
        if (!params_) return r;
        unsigned bw = 0, bh = 0, mw = 0, mh = 0, lw = 0, lh = 0;
        float sharpness = 0.0f;  // deprecated (3.11): not used
        r.result = Code(NGX_DLSS_GET_OPTIMAL_SETTINGS(params_, out.w, out.h, static_cast<NVSDK_NGX_PerfQuality_Value>(quality), &bw,
                                                      &bh, &mw, &mh, &lw, &lh, &sharpness));
        if (Failed(r.result)) return r;
        r.best = {bw, bh};
        r.most = {mw, mh};
        r.least = {lw, lh};
        return r;
    }

    uint32_t Create(ID3D12GraphicsCommandList* list, const Feature& f, void** handle) override {
        return ngx::Create(params_, list, f, handle);
    }
    uint32_t Evaluate(ID3D12GraphicsCommandList* list, void* handle, const Frame& f) override {
        return ngx::Evaluate(params_, list, handle, f);
    }

    uint32_t Release(void* handle) override { return Code(NVSDK_NGX_D3D12_ReleaseFeature(static_cast<NVSDK_NGX_Handle*>(handle))); }

    uint64_t Memory() override {
        unsigned long long bytes = 0;
        if (!params_ || NVSDK_NGX_FAILED(NGX_DLSS_GET_STATS(params_, &bytes))) return 0;
        return bytes;
    }

    void Stop(ID3D12Device* device) override {
        if (params_) NVSDK_NGX_D3D12_DestroyParameters(params_);
        params_ = nullptr;
        const uint32_t r = Code(NVSDK_NGX_D3D12_Shutdown1(device));
        if (Failed(r)) Log("dlss: NGX did not shut down (0x%08X, %s)", r, ResultName(r));
    }

private:
    // `paths` must outlive the call it is for.
    static NVSDK_NGX_FeatureCommonInfo Info(const wchar_t* const (&paths)[1]) {
        NVSDK_NGX_FeatureCommonInfo info{};
        info.PathListInfo.Path = paths;
        info.PathListInfo.Length = 1;
        info.LoggingInfo.LoggingCallback = &OnNgxLine;
        info.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_ON;
        info.LoggingInfo.DisableOtherLoggingSinks = true;
        return info;
    }

    NVSDK_NGX_Parameter* params_ = nullptr;  // the capability parameters, used for everything (5.2.6: "can also be used in the same ways")
};

}  // namespace

Api* NgxApi() {
    static RealNgx* const ngx = new RealNgx;  // never freed: no NGX call while the process ends
    return ngx;
}

}  // namespace rv::upscale::dlss
