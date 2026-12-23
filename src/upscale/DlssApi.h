#pragma once

// What the mod asks of NVIDIA's NGX, as a table of calls without a single NVIDIA type (docs/DLSS.md). The real one is
// upscale/DlssNgx.cpp, in the add-on rubiconvr_dlss.dll alone; the mod reaches it through upscale/DlssLoad.h. The self-tests put a
// stand-in in its place, so everything around it (upscale/DlssEyes.h) is run on a PC without an NVIDIA card. A stand-in shows
// that we ask rightly, never what DLSS answers.
//
// The plain structs below cross from the mod to the add-on as they are: a change in one of them is a new kAddonVersion (DlssAddon.h).
//
// NGX is not thread safe (DLSS Programming Guide 310.6.0, 5.2.4): one thread at a time, for us the XR thread.

#include <d3d12.h>
#include <dxgi.h>

#include <cstdint>
#include <string>

#include "upscale/DlssMath.h"

namespace rv::upscale::dlss {

// Where things are, whole paths without a last slash.
struct Place {
    std::wstring dll;   // the folder nvngx_dlss.dll is in: the mod's own
    std::wstring data;  // a folder NGX may write to (guide 3.19)
};

struct Requirements {
    uint32_t result = kNgxFail;
    uint32_t support = 0;     // kSupport* bits; 0: supported
    std::string leastSystem;  // Windows' version
};

struct Capabilities {
    uint32_t result = kNgxFail;
    bool needsDriver = false;
    uint32_t driverMajor = 0, driverMinor = 0;
    bool available = false;
    uint32_t featureResult = kNgxSuccess;
};

struct Feature {
    Size render;             // what NGX itself calls the best for the mode (guide 3.2.2: "passed exactly as given")
    Size out;
    uint32_t quality = 0;    // NgxQuality
    uint32_t flags = 0;      // FeatureFlags
    uint32_t preset = 0;     // for every mode's hint; fixed for the feature's life (3.12)
};

struct Frame {
    ID3D12Resource* color = nullptr;
    ID3D12Resource* depth = nullptr;
    ID3D12Resource* motion = nullptr;
    ID3D12Resource* exposure = nullptr;  // null: the feature's auto exposure
    ID3D12Resource* output = nullptr;
    Size render;
    Jitter jitter;
    MvScale mvScale;
    bool reset = false;
    float preExposure = 1.0f;
    float frameMs = 0.0f;
};

// Every uint32_t it answers with is one of NGX's results (kNgxSuccess is 1, not 0).
class Api {
public:
    virtual ~Api() = default;
    // Before Start: is DLSS possible on this card, driver and Windows?
    virtual Requirements Ask(IDXGIAdapter* adapter, const Place& place) = 0;
    virtual uint32_t Start(ID3D12Device* device, const Place& place) = 0;
    // After Start, once: the answers that settle it.
    virtual Capabilities Look() = 0;
    // The render sizes a mode takes for an output size.
    virtual Range Sizes(Size out, uint32_t quality) = 0;
    // Records into `list` (which must run before the first Evaluate of it).
    virtual uint32_t Create(ID3D12GraphicsCommandList* list, const Feature& feature, void** handle) = 0;
    // Changes the list's descriptor heaps, root signature and pipeline (guide 5.4): the caller sets its own again.
    virtual uint32_t Evaluate(ID3D12GraphicsCommandList* list, void* handle, const Frame& frame) = 0;
    // With the GPU done with every list that used it (guide 5.5).
    virtual uint32_t Release(void* handle) = 0;
    // Video memory of every feature together, bytes; 0: not known.
    virtual uint64_t Memory() = 0;
    // After every feature's release (guide 5.6).
    virtual void Stop(ID3D12Device* device) = 0;
};

// The real one, inside the add-on.
Api* NgxApi();

}  // namespace rv::upscale::dlss
