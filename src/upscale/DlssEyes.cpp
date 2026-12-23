// DLSS per eye: is it there, and the two features (upscale/DlssEyes.h). Written new for Rubicon Eyes from NVIDIA's DLSS
// Programming Guide 310.6.0; no NVIDIA code here.
#include "upscale/DlssEyes.h"

#include <windows.h>

#include "common/Log.h"

namespace rv::upscale::dlss {
namespace {

const char* EyeName(int eye) { return eye ? "right" : "left"; }

}  // namespace

// ---- Runtime ------------------------------------------------------------------------------------------------

bool Runtime::Settle() {
    why_ = Judge(facts_);
    return why_ == Why::Ready || why_ == Why::NotStarted;  // NotStarted: nothing against it so far
}

bool Runtime::Start(ID3D12Device* device, const Adapter& card, const AddonState& addon, const Place& place, const File& file) {
    Stop();
    const ULONGLONG from = GetTickCount64();
    facts_ = Facts{};
    facts_.addon = addon.there;
    facts_.addonGood = addon.good && api_ != nullptr;
    facts_.addonWhy = addon.why;
    facts_.adapter = device && card.found;
    facts_.vendor = card.vendor;
    facts_.file = file.there;
    facts_.fileTheirs = file.theirs;
    facts_.folder = !place.data.empty();
    // Nothing of NGX is called before these: a PC without an NVIDIA card never touches it.
    if (Settle()) {
        const Requirements r = api_->Ask(card.adapter, place);
        facts_.asked = true;
        facts_.askResult = r.result;
        facts_.support = r.support;
        facts_.leastSystem = r.leastSystem;
    }
    if (Settle()) {
        facts_.inited = true;
        facts_.initResult = api_->Start(device, place);
        started_ = !Failed(facts_.initResult);
        device_ = started_ ? device : nullptr;
    }
    if (Settle()) {
        const Capabilities c = api_->Look();
        facts_.caps = true;
        facts_.capsResult = c.result;
        facts_.needsDriver = c.needsDriver;
        facts_.driverMajor = c.driverMajor;
        facts_.driverMinor = c.driverMinor;
        facts_.available = c.available;
        facts_.featureResult = c.featureResult;
    }
    Settle();
    const unsigned long long ms = GetTickCount64() - from;
    if (why_ != Why::Ready) {
        Stop();
        Log("dlss: not available: %s; `spatial` draws instead (asked in %llu ms)", Text().c_str(), ms);
        return false;
    }
    Log("dlss: available: nvngx_dlss.dll %s, NGX started in %llu ms", file.version.empty() ? "?" : file.version.c_str(), ms);
    return true;
}

void Runtime::Stop() {
    if (started_) api_->Stop(device_);
    started_ = false;
    device_ = nullptr;
}

// ---- Eyes -----------------------------------------------------------------------------------------------------

bool Eyes::Same(const EyesConfig& c) const {
    return ready_ && c.eye == config_.eye && c.mode == config_.mode && c.preset == config_.preset &&
           FeatureFlags(c.shape) == FeatureFlags(config_.shape) && Within(range_, c.render);
}

bool Eyes::Create(ID3D12GraphicsCommandList* list, const EyesConfig& config) {
    Destroy();
    config_ = config;
    Api* const ngx = runtime_.Ready() ? runtime_.Ngx() : nullptr;
    if (!ngx || !list) {
        Log("dlss: no features: %s", ngx ? "no command list" : runtime_.Text().c_str());
        return false;
    }
    if (config.eye.w < kLeastOutW || config.eye.h < kLeastOutH || config.eye.w > kMaxSide || config.eye.h > kMaxSide ||
        !config.render.w || !config.render.h || config.render.w > config.eye.w || config.render.h > config.eye.h) {
        Log("dlss: no features: %ux%u to %ux%u is not a size it can do", config.render.w, config.render.h, config.eye.w,
            config.eye.h);
        return false;
    }
    if (!ShapeAllowed(config.shape)) {
        Log("dlss: no features: the colour is said to be neither HDR nor perceptual (sRGB-like), and DLSS takes no linear one "
            "without the HDR flag");
        return false;
    }
    // The wished mode, else the nearest that takes this render size.
    DlssMode order[4];
    TryOrder(config.mode, order);
    bool found = false;
    for (const DlssMode m : order) {
        const Range r = ngx->Sizes(config.eye, NgxQuality(m));
        if (Failed(r.result)) {
            Log("dlss: %s: NGX gave no sizes for %ux%u (0x%08X, %s)", DlssModeName(m), config.eye.w, config.eye.h, r.result,
                ResultName(r.result));
            continue;
        }
        if (!Within(r, config.render)) {
            Log("dlss: %s takes %ux%u to %ux%u for %ux%u: not our %ux%u", DlssModeName(m), r.least.w, r.least.h, r.most.w,
                r.most.h, config.eye.w, config.eye.h, config.render.w, config.render.h);
            continue;
        }
        mode_ = m;
        range_ = r;
        found = true;
        break;
    }
    if (!found) {
        Log("dlss: no features: no mode takes %ux%u to %ux%u", config.render.w, config.render.h, config.eye.w, config.eye.h);
        return false;
    }
    Feature f;
    f.render = range_.best;
    f.out = config.eye;
    f.quality = NgxQuality(mode_);
    f.flags = FeatureFlags(config.shape);
    f.preset = config.preset;
    for (int eye = 0; eye < kEyes; ++eye) {
        void* handle = nullptr;
        const uint32_t r = ngx->Create(list, f, &handle);
        if (Failed(r) || !handle) {
            Log("dlss: the %s eye's feature was not made (0x%08X, %s): %ux%u to %ux%u, %s, preset %s, flags 0x%X", EyeName(eye), r,
                ResultName(r), f.render.w, f.render.h, f.out.w, f.out.h, DlssModeName(mode_), DlssPresetName(f.preset), f.flags);
            Destroy();
            return false;
        }
        feature_[eye] = handle;
        clock_[eye].Fresh();
        done_[eye] = 0;
    }
    ready_ = true;
    Log("dlss: two features made, one per eye: %s%s, preset %s, %ux%u to %ux%u (it takes %ux%u to %ux%u), %s, %s, flags 0x%X; "
        "%llu MB of video memory",
        DlssModeName(mode_), mode_ == config.mode ? "" : " (the mode asked for does not take this size)", DlssPresetName(f.preset),
        config.render.w, config.render.h, f.out.w, f.out.h, range_.least.w, range_.least.h, range_.most.w, range_.most.h,
        config.shape.hdr ? "HDR colour" : "finished (sRGB) colour", config.shape.autoExposure ? "auto exposure" : "the game's exposure",
        f.flags, static_cast<unsigned long long>(ngx->Memory() >> 20));
    return true;
}

void Eyes::Destroy() {
    Api* const ngx = runtime_.Ngx();
    for (int eye = 0; eye < kEyes; ++eye) {
        if (feature_[eye] && ngx) {
            const uint32_t r = ngx->Release(feature_[eye]);
            if (Failed(r)) Log("dlss: the %s eye's feature was not released (0x%08X, %s)", EyeName(eye), r, ResultName(r));
        }
        feature_[eye] = nullptr;
        done_[eye] = 0;
    }
    ready_ = false;
    range_ = Range{};
}

uint32_t Eyes::Dispatch(int eye, const EyeInputs& in) {
    eye &= 1;
    Api* const ngx = runtime_.Ngx();
    if (!ready_ || !ngx || !feature_[eye]) return kNgxNotInitialized;
    const bool autoExposure = config_.shape.autoExposure;
    InputLook look;
    look.list = in.list != nullptr;
    look.color = in.color != nullptr;
    look.depth = in.depth != nullptr;
    look.motion = in.motionVectors != nullptr;
    look.output = in.output != nullptr;
    look.exposure = in.exposure != nullptr;
    look.inputState = in.inputState;
    look.outputState = in.outputState;
    look.render = in.render;
    look.out = config_.eye;
    look.jitter = in.jitter;
    look.mvScale = in.mvScale;
    look.autoExposure = autoExposure;
    const BadInput bad = LookAtInputs(look, range_);
    if (bad != BadInput::None) {
        lastBad_[eye].store(static_cast<uint32_t>(bad), std::memory_order_relaxed);
        failed_[eye].fetch_add(1, std::memory_order_relaxed);
        lastError_[eye].store(kNgxInvalidParameter, std::memory_order_relaxed);
        return kNgxInvalidParameter;
    }
    const EyeFrame frame = clock_[eye].Next(in.frame);
    Frame f;
    f.color = in.color;
    f.depth = in.depth;
    f.motion = in.motionVectors;
    f.exposure = autoExposure ? nullptr : in.exposure;
    f.output = in.output;
    f.render = in.render;
    f.jitter = in.jitter;
    f.mvScale = in.mvScale;
    f.reset = frame.reset;
    f.preExposure = in.preExposure > 0.0f ? in.preExposure : 1.0f;
    f.frameMs = frame.frameMs;
    // in.reactive and in.transparency stay unused: such a mask is not to be given to the models of today (guide 3.15).
    const uint32_t r = ngx->Evaluate(in.list, feature_[eye], f);

    dispatches_[eye].fetch_add(1, std::memory_order_relaxed);
    if (frame.reset) {
        resets_[eye].fetch_add(1, std::memory_order_relaxed);
        lastWhy_[eye].store(frame.why, std::memory_order_relaxed);
    }
    lastFrameMs_[eye].store(frame.frameMs, std::memory_order_relaxed);
    lastJitterX_[eye].store(in.jitter.x, std::memory_order_relaxed);
    lastJitterY_[eye].store(in.jitter.y, std::memory_order_relaxed);
    if (Failed(r)) {
        clock_[eye].Fresh();  // this image is not in its history
        lastBad_[eye].store(0, std::memory_order_relaxed);
        failed_[eye].fetch_add(1, std::memory_order_relaxed);
        lastError_[eye].store(r, std::memory_order_relaxed);
        return r;
    }
    ++done_[eye];
    return 0;
}

EyeStats Eyes::Stats(int eye) const {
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

}  // namespace rv::upscale::dlss
