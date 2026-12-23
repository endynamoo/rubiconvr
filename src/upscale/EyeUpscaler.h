#pragma once

// FSR per eye (DESIGN.md 5d; docs/UPSCALE.md): two FidelityFX upscale contexts, one per eye, each with
// its own history, at the headset's per-eye size (2688 x 2880 on a Quest 3 at Virtual Desktop Ultra),
// fed from a smaller render by a preset (Quality: 1792 x 1920). The pure rules are in UpscaleMath.h.
//
// Ported from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author) at test/beta 088f0ed6b:
// a context per eye so no eye's history holds the other's image (docs/UPSCALE.md "FSR 4 per eye";
// bout 244's doubled picture with one context), FSR 4 asked for by its provider id when AMD's driver
// offers one (src/render/FsrFrameGenGame.cpp Fsr4Provider, there for frame generation), each context's
// provider logged, and the reset and frame-time rules (UpscaleMath.h EyeClock). Genkō twinned the
// game's own context; AC6 has none, so here both are ours.
//
// Threads: Create, Resize and Destroy log and may allocate; call them from the render setup, with the
// GPU done with every earlier dispatch (wait for the queue's fence first: FSR frees its resources at
// once). Dispatch records into the caller's command list, never logs, never waits: safe on the render
// thread. Stats() is read by the caller's 10 s log line.

#include <d3d12.h>

#include <atomic>
#include <cstdint>

#include "upscale/FfxLoader.h"
#include "upscale/UpscaleMath.h"

namespace rv::upscale {

struct EyeUpscalerConfig {
    Size eye;                          // the headset's per-eye size (the launcher's headset resolution)
    Preset preset = Preset::Quality;
    InputShape shape;
    bool preferFsr4 = true;            // ask for AMD's FSR 4 provider when the DLL offers one
    Size maxRender;                    // the largest render size, when not the preset's (0: the preset's)
};

// One eye's inputs for one dispatch. Textures in the FidelityFX states named (FfxApiResourceState);
// colour, depth and vectors at the render size, output at the eye size with UAV allowed.
struct EyeInputs {
    ID3D12GraphicsCommandList* list = nullptr;
    ID3D12Resource* color = nullptr;
    ID3D12Resource* depth = nullptr;          // D32_FLOAT or D32_FLOAT_S8X24 (AC6's; FSR reads the depth)
    ID3D12Resource* motionVectors = nullptr;  // R16G16_FLOAT or similar
    ID3D12Resource* exposure = nullptr;       // optional 1x1 (with autoExposure off)
    ID3D12Resource* reactive = nullptr;       // optional
    ID3D12Resource* transparency = nullptr;   // optional (transparency and composition)
    ID3D12Resource* output = nullptr;
    uint32_t inputState = 1u << 2;            // FFX_API_RESOURCE_STATE_COMPUTE_READ
    uint32_t outputState = 1u << 1;           // FFX_API_RESOURCE_STATE_UNORDERED_ACCESS
    Size render;                              // this frame's render size (at most the context's)
    Jitter jitter;                            // render pixels, as put into this eye's projection
    MvScale mvScale;                          // UpscaleMath MotionVectorScale
    float nearM = 0.1f;                       // the eye camera's near plane
    float farM = 0.0f;                        // 0: infinite
    float fovYRad = 1.6f;                     // the eye's vertical field of view (up + down)
    float preExposure = 1.0f;
    float viewToMeters = 1.0f;                // AC6's units are metres (to confirm live)
    bool sharpen = false;
    float sharpness = 0.0f;
    uint32_t dispatchFlags = 0;               // UpscaleMath kDispatch* (the colour's encoding)
    EyeFrameIn frame;                         // reset inputs and the frame time
};

struct EyeStats {
    uint64_t dispatches = 0;
    uint64_t resets = 0;
    uint64_t failed = 0;
    uint32_t lastError = 0;
    uint32_t lastWhy = 0;   // ResetWhy of the last reset
    float lastFrameMs = 0.0f;
    Jitter lastJitter;
};

class EyeUpscaler {
public:
    explicit EyeUpscaler(const FfxLoader& ffx) : ffx_(ffx) {}
    ~EyeUpscaler() { Destroy(); }
    EyeUpscaler(const EyeUpscaler&) = delete;
    EyeUpscaler& operator=(const EyeUpscaler&) = delete;

    // Makes both contexts. False (logged) when the DLL is not loaded, the size is unusable or a
    // context was not made; then none is kept.
    bool Create(ID3D12Device* device, const EyeUpscalerConfig& config);
    // Makes them again if the eye size, preset or flags changed (GPU idle first). True when ready.
    bool Resize(const EyeUpscalerConfig& config);
    void Destroy();

    bool Ready() const { return ready_; }
    const EyeUpscalerConfig& Config() const { return config_; }
    Size Render() const { return render_; }
    int32_t PhaseCount() const { return phases_; }
    // The jitter for an eye's n-th frame (each eye walks the whole sequence).
    Jitter JitterFor(int64_t frameIndex) const { return JitterOffset(frameIndex, phases_); }
    // The provider each context runs ("3.1.4", "4.1.2", ...; "" before Create).
    const char* Provider(int eye) const { return provider_[eye & 1]; }
    uint64_t ProviderId(int eye) const { return providerId_[eye & 1]; }

    // Records one eye's upscale into in.list. Returns the FidelityFX code (0: recorded), or one of our own (FfxLoader.h FfxCodeText): the
    // device is gone, a texture it would throw at, it threw. After a throw Ready() is false until Create makes new contexts.
    uint32_t Dispatch(int eye, const EyeInputs& in);

    EyeStats Stats(int eye) const;
    // AMD's runtime messages so far (with shape.debugChecking): errors and warnings.
    static uint64_t MessageErrors();
    static uint64_t MessageWarnings();

private:
    bool MakeContext(int eye, uint64_t providerOverride);
    uint64_t Fsr4Provider();

    const FfxLoader& ffx_;
    ID3D12Device* device_ = nullptr;
    EyeUpscalerConfig config_;
    Size render_;
    int32_t phases_ = 1;
    bool ready_ = false;
    void* context_[kEyes] = {};
    char provider_[kEyes][32] = {};
    uint64_t providerId_[kEyes] = {};
    EyeClock clock_[kEyes];
    std::atomic<uint64_t> dispatches_[kEyes] = {};
    std::atomic<uint64_t> resets_[kEyes] = {};
    std::atomic<uint64_t> failed_[kEyes] = {};
    std::atomic<uint32_t> lastError_[kEyes] = {};
    std::atomic<uint32_t> lastWhy_[kEyes] = {};
    std::atomic<float> lastFrameMs_[kEyes] = {};
    std::atomic<float> lastJitterX_[kEyes] = {};
    std::atomic<float> lastJitterY_[kEyes] = {};
};

}  // namespace rv::upscale
