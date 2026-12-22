#pragma once

// Loads the FidelityFX API DLL from beside the mod (DESIGN.md 5d; docs/UPSCALE.md): AMD's signed
// amd_fidelityfx_dx12.dll (FidelityFX SDK 1.1.x, MIT), never compiled in, so it stays swappable: AMD's
// driver can upgrade a signed FSR 3.1 DLL to FSR 4 on an RX 9000, and a player may put another
// FidelityFX-API DLL in its place (we never ship or link one). The DLL is loaded by its full path only,
// never by a search. Its version and Authenticode signer are read and logged; an unsigned or
// unexpected DLL is logged, not refused (swappable on purpose). No DLL: FSR is off, one log line.
//
// Load() is slow (the signature check reads the file and may consult the system's catalogue cache;
// revocation is not checked online): call it from the mod's own thread, never the game's or XR's.
//
// Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author) called the game's own copy of the same
// DLL (1.0.1.41314) through its import table (src/render/UpscaleGame.cpp, test/beta 088f0ed6b); this
// loader is new, for a game that has no FSR of its own.

#include <windows.h>

#include <ffx_api/ffx_api.h>

#include <string>

namespace rv::upscale {

inline constexpr const wchar_t* kFfxDllName = L"amd_fidelityfx_dx12.dll";

struct FfxDllInfo {
    std::wstring path;
    unsigned version[4] = {};      // the file version (1.0.1.41314 for SDK 1.1.4's)
    std::string company;           // the version block's CompanyName
    std::string description;       // FileDescription
    bool signedByAnyone = false;   // an Authenticode signature that verifies
    std::string signer;            // its signer's name ("Advanced Micro Devices, Inc." expected)
    long trust = 0;                // WinVerifyTrust's result (0: valid)
    bool amdSigned = false;        // valid and signed by AMD
};

class FfxLoader {
public:
    FfxLoader() = default;
    ~FfxLoader() { Unload(); }
    FfxLoader(const FfxLoader&) = delete;
    FfxLoader& operator=(const FfxLoader&) = delete;

    // Loads <dir>\<file> (dir without a trailing slash). False when it is missing, will not load, or
    // lacks one of the five entry points; each case logged once with "fsr:".
    bool Load(const std::wstring& dir, const wchar_t* file = kFfxDllName);
    // Frees the DLL. Every context made through it must be destroyed first.
    void Unload();

    bool Loaded() const { return module_ != nullptr; }
    const FfxDllInfo& Info() const { return info_; }
    // Why the last Load() failed ("" after a success).
    const char* Failure() const { return failure_.c_str(); }

    PfnFfxCreateContext CreateContext = nullptr;
    PfnFfxDestroyContext DestroyContext = nullptr;
    PfnFfxConfigure Configure = nullptr;
    PfnFfxQuery Query = nullptr;
    PfnFfxDispatch Dispatch = nullptr;

private:
    HMODULE module_ = nullptr;
    FfxDllInfo info_;
    std::string failure_;
};

// The folder of the module this code is in (rubiconvr.asi in the game; the test's exe in a self-test),
// without a trailing slash.
std::wstring OwnModuleDir();

// Reads a file's version block and Authenticode signer (no loading). Also used by the self-test.
FfxDllInfo ReadDllInfo(const std::wstring& path);

}  // namespace rv::upscale
