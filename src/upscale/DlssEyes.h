#pragma once

// DLSS per eye (docs/DLSS.md), the same shape as FSR's EyeUpscaler: two features, one per eye, each with its own history
// (DLSS Programming Guide 3.17: "separate instances ... for each eye"), fed with the same EyeInputs. NGX itself is behind
// the table of upscale/DlssApi.h.
//
//   Runtime  is DLSS there at all? Asked in an order that never calls NGX on a PC without an NVIDIA card or without
//            nvngx_dlss.dll. One line in the log says why not.
//   Eyes     the two features, and one upscale of one eye.
//
// Threads: everything on the XR thread, since NGX is not thread safe. Runtime::Start and Eyes::Create may take long and log:
// never per frame. Dispatch only records into the caller's list: no log line, no waiting.
//
// After Dispatch the caller sets its own descriptor heaps, root signature, pipeline and root arguments again: NGX changes
// them (guide 5.4). SpatialPass::Draw sets everything but the heaps.

#include <atomic>
#include <cstdint>
#include <string>

#include "upscale/DlssApi.h"
#include "upscale/DlssMath.h"
#include "upscale/EyeUpscaler.h"

namespace rv::upscale::dlss {

// What is known about nvngx_dlss.dll before NGX is asked (the signature is read on the mod's thread: slow).
struct File {
    bool there = false;
    bool theirs = false;   // a valid signature by NVIDIA
    std::string version;   // for the log
};

// Our add-on, as far as it got (upscale/DlssLoad.h).
struct AddonState {
    bool there = false;
    bool good = false;    // the right version, loaded, its table taken
    std::string why;      // if not
};

// The headset device's graphics card.
struct Adapter {
    IDXGIAdapter* adapter = nullptr;  // not owned; may be null in a test
    bool found = false;
    uint32_t vendor = 0;
};

class Runtime {
public:
    explicit Runtime(Api* api) : api_(api) {}  // null: no add-on
    ~Runtime() { Stop(); }
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    // Asks, and starts NGX if nothing speaks against it. Logged once, with how long it took.
    bool Start(ID3D12Device* device, const Adapter& card, const AddonState& addon, const Place& place, const File& file);
    // The features must be gone. Leaves State as it was at the last Start.
    void Stop();

    bool Ready() const { return started_ && why_ == Why::Ready; }
    Why State() const { return why_; }
    std::string Text() const { return WhyText(why_, facts_); }
    const Facts& What() const { return facts_; }
    Api* Ngx() const { return started_ ? api_ : nullptr; }

private:
    bool Settle();

    Api* api_ = nullptr;
    ID3D12Device* device_ = nullptr;
    bool started_ = false;
    Facts facts_;
    Why why_ = Why::NotStarted;
};

struct EyesConfig {
    Size eye;                 // the output, each eye
    Size render;              // this session's render size (it may change within the mode's range without a new feature)
    InputShape shape;         // of the colour, depth and vectors that will come
    DlssMode mode = DlssMode::Quality;
    uint32_t preset = kDlssPresetK;
};

class Eyes {
public:
    explicit Eyes(Runtime& runtime) : runtime_(runtime) {}
    ~Eyes() { Destroy(); }
    Eyes(const Eyes&) = delete;
    Eyes& operator=(const Eyes&) = delete;

    // Makes both features, recording into `list`, which must be executed before the first Dispatch's. False (logged): none
    // is kept. The GPU must be done with the features there were.
    bool Create(ID3D12GraphicsCommandList* list, const EyesConfig& config);
    // Would Create make the same two features again? A render size within the mode's range is the same.
    bool Same(const EyesConfig& config) const;
    void Destroy();  // the GPU idle

    bool Ready() const { return ready_; }
    DlssMode Mode() const { return mode_; }  // the one the size was accepted for
    const EyesConfig& Config() const { return config_; }
    const Range& Sizes() const { return range_; }

    // Records one eye's upscale into in.list. 0: recorded, as EyeUpscaler::Dispatch; else NGX's code, or kNgxInvalidParameter
    // when the inputs are not what the guide asks for (LastBad says what), and nothing was recorded.
    uint32_t Dispatch(int eye, const EyeInputs& in);
    // Is the eye's picture fit to show? Not the very first after Create: it is said to come out half black at times, so
    // the caller draws that one another way.
    bool Show(int eye) const { return done_[eye & 1] > 1; }

    EyeStats Stats(int eye) const;
    BadInput LastBad(int eye) const { return static_cast<BadInput>(lastBad_[eye & 1].load(std::memory_order_relaxed)); }

private:
    Runtime& runtime_;
    EyesConfig config_;
    DlssMode mode_ = DlssMode::Quality;
    Range range_;
    bool ready_ = false;
    void* feature_[kEyes] = {};
    uint64_t done_[kEyes] = {};
    EyeClock clock_[kEyes];
    std::atomic<uint64_t> dispatches_[kEyes] = {};
    std::atomic<uint64_t> resets_[kEyes] = {};
    std::atomic<uint64_t> failed_[kEyes] = {};
    std::atomic<uint32_t> lastError_[kEyes] = {};
    std::atomic<uint32_t> lastWhy_[kEyes] = {};
    std::atomic<uint32_t> lastBad_[kEyes] = {};
    std::atomic<float> lastFrameMs_[kEyes] = {};
    std::atomic<float> lastJitterX_[kEyes] = {};
    std::atomic<float> lastJitterY_[kEyes] = {};
};

}  // namespace rv::upscale::dlss
