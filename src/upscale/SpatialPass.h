#pragma once

// The spatial upscaler's GPU side (docs/UPSCALE.md "In the stereo path"): the shaders of
// upscale/SpatialShaders.h (EASU, RCAS, COPY), compiled at run time with the system's d3dcompiler_47.dll
// (System32 only, never a search: a game folder's copy is not used), one root signature (eleven root
// constants at b0, one SRV at t0) and one pipeline per pass and target format, made on first use.
//
// Threads: Compile() needs no device and may run on any thread (the mod's, at start); Init, Ready and
// Release on the thread that records (the XR thread). Draw only records into the caller's list: no
// allocation, no logging, no waiting. The caller sets the shader-visible descriptor heap that holds the
// SRV before Draw.

#include <d3d12.h>

#include <cstdint>

#include "upscale/StereoUpscaleMath.h"

namespace rv::upscale {

enum class SpatialKind : int { Easu = 0, Rcas = 1, Copy = 2 };
inline constexpr int kSpatialKinds = 3;

class SpatialPass {
public:
    SpatialPass() = default;
    ~SpatialPass() { Release(); }
    SpatialPass(const SpatialPass&) = delete;
    SpatialPass& operator=(const SpatialPass&) = delete;

    // Compiles the four shaders (once; true after a success). Logged with "upscale:".
    static bool Compile();
    static bool Compiled();
    // The compiler's message of the last failure ("" otherwise).
    static const char* CompileError();

    // The root signature on `device` (Compile first). False: logged.
    bool Init(ID3D12Device* device);
    void Release();
    bool Initialised() const { return root_ != nullptr; }

    // The pipeline for `kind` writing `rtvFormat`, made now if it isn't yet. False: logged once.
    bool Ready(SpatialKind kind, DXGI_FORMAT rtvFormat);

    // One full-screen triangle into `rtv` (w x h), reading the SRV at `srv`. False (nothing recorded)
    // when that pipeline isn't Ready.
    bool Draw(ID3D12GraphicsCommandList* list, SpatialKind kind, DXGI_FORMAT rtvFormat, D3D12_GPU_DESCRIPTOR_HANDLE srv,
              D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t w, uint32_t h, const SpatialConstants& constants);

private:
    static constexpr int kMostFormats = 6;
    struct Pipe {
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
        ID3D12PipelineState* pso = nullptr;
        bool failed = false;
    };
    Pipe* Find(SpatialKind kind, DXGI_FORMAT format);

    ID3D12Device* device_ = nullptr;
    ID3D12RootSignature* root_ = nullptr;
    Pipe pipes_[kSpatialKinds][kMostFormats] = {};
};

}  // namespace rv::upscale
