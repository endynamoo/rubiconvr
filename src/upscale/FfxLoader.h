#pragma once

// Loads the FidelityFX API DLL from beside the mod (DESIGN.md 5d; docs/UPSCALE.md): AMD's signed
// amd_fidelityfx_dx12.dll (FidelityFX SDK 1.1.x, MIT), never compiled in, so it stays swappable: AMD's
// driver can upgrade a signed FSR 3.1 DLL to FSR 4 on an RX 9000, and a player may name another
// FidelityFX-API DLL with the `dll` word (we never ship or link one).
//
// Whose file it is (upscale/CheckedDll.h): the default one must be AMD's, by its signature or by the hash of the one we ship; anything else
// under that name is not loaded. One that the player named is loaded whatever it is, and the log says what it is.
//
// Every call into it is guarded (common/Guarded.h): AMD's code throws a C++ int when Direct3D refuses it something, which would end the game.
//
// Load() is slow (the signature check reads the file; revocation is not checked online): call it from the mod's own thread, never
// the game's or XR's.
//
// Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author) called the game's own copy of the same
// DLL (1.0.1.41314) through its import table (src/render/UpscaleGame.cpp, test/beta 088f0ed6b); this
// loader is new, for a game that has no FSR of its own.

#include <windows.h>

#include <ffx_api/ffx_api.h>

#include <atomic>
#include <string>

#include "upscale/CheckedDll.h"

namespace rv::upscale {

inline constexpr const wchar_t* kFfxDllName = L"amd_fidelityfx_dx12.dll";
// FidelityFX SDK v1.1.4's, the one a release brings (docs/UPSCALE.md "Release"; .github/workflows/release.yml).
inline constexpr const char* kFfxSha256 = "12a5081257ec95b0b53ad51b4a87fb3c03f97fe0bbb59f9496968f8d50ef93a6";
DllRule FfxRule(bool named);

// Our own codes beside AMD's (ffxReturnCode_t: 0 to 6), from the guarded calls and from EyeUpscaler.
inline constexpr uint32_t kFfxThrew = 0xF0000001u;        // it threw; it may be used again, with new contexts
inline constexpr uint32_t kFfxFaulted = 0xF0000002u;      // it crashed inside: never called again in this run
inline constexpr uint32_t kFfxNoDevice = 0xF0000003u;     // Direct3D's device is gone: not asked
inline constexpr uint32_t kFfxBadTexture = 0xF0000004u;   // a texture it would throw at: not asked
const char* FfxCodeText(uint32_t code);

class FfxLoader {
public:
    FfxLoader() = default;
    ~FfxLoader() { Unload(); }
    FfxLoader(const FfxLoader&) = delete;
    FfxLoader& operator=(const FfxLoader&) = delete;

    // Loads <dir>\<file> (dir without a trailing slash). `named`: the player asked for this very file. False when it is missing, not to be
    // trusted, will not load, or lacks one of the five entry points; each case logged once with "fsr:", without the folder.
    bool Load(const std::wstring& dir, const wchar_t* file = kFfxDllName, bool named = false);
    // Frees the DLL. Every context made through it must be destroyed first.
    void Unload();

    bool Loaded() const { return dll_.Module() != nullptr; }
    const DllInfo& Info() const { return dll_.Info(); }
    // Why the last Load() failed ("" after a success).
    const char* Failure() const { return failure_.c_str(); }

    // AMD's five functions, guarded: AMD's code, or kFfxThrew and kFfxFaulted.
    uint32_t CreateContext(ffxContext* context, ffxCreateContextDescHeader* desc) const;
    uint32_t DestroyContext(ffxContext* context) const;
    uint32_t Configure(ffxContext* context, const ffxConfigureDescHeader* desc) const;
    uint32_t Query(ffxContext* context, ffxQueryDescHeader* desc) const;
    uint32_t Dispatch(ffxContext* context, const ffxDispatchDescHeader* desc) const;

private:
    template <class Call>
    uint32_t Safely(Call&& call) const;

    CheckedDll dll_;
    std::string failure_;
    PfnFfxCreateContext create_ = nullptr;
    PfnFfxDestroyContext destroy_ = nullptr;
    PfnFfxConfigure configure_ = nullptr;
    PfnFfxQuery query_ = nullptr;
    PfnFfxDispatch dispatch_ = nullptr;
    mutable std::atomic<bool> dead_{false};
};

}  // namespace rv::upscale
