// The FidelityFX API DLL from beside the mod (upscale/FfxLoader.h). Written new for Rubicon Eyes.
#include "upscale/FfxLoader.h"

#include "common/Guarded.h"
#include "common/Log.h"

namespace rv::upscale {
namespace {

std::string NameOf(const wchar_t* file) {
    std::string s;
    for (const wchar_t* c = file; *c; ++c) s.push_back(*c < 128 ? static_cast<char>(*c) : '?');
    return s;
}

}  // namespace

DllRule FfxRule(bool named) {
    DllRule r;
    r.signers = {"Advanced Micro Devices", "Advanced Micro Devices, Inc."};
    r.sha256 = kFfxSha256;
    r.any = named;
    return r;
}

const char* FfxCodeText(uint32_t code) {
    switch (code) {
        case 0: return "done";
        case 1: return "an error";
        case 2: return "an unknown request";
        case 3: return "a runtime error";
        case 4: return "no provider";
        case 5: return "no memory left";
        case 6: return "a parameter it does not take";
        case kFfxThrew: return "it threw an exception";
        case kFfxFaulted: return "it crashed inside and is not called again";
        case kFfxNoDevice: return "Direct3D's device is gone";
        case kFfxBadTexture: return "a texture it cannot take";
    }
    return "another code";
}

bool FfxLoader::Load(const std::wstring& dir, const wchar_t* file, bool named) {
    if (Loaded()) return true;
    failure_.clear();
    const std::wstring what = file && *file ? file : kFfxDllName;
    const std::string name = NameOf(what.c_str());
    if (!dll_.Check(dir, what, FfxRule(named))) {
        failure_ = dll_.Why();
        Log("fsr: off: %s (FSR per eye needs AMD's FidelityFX API DLL)", failure_.c_str());
        return false;
    }
    const DllInfo& i = dll_.Info();
    Log("fsr: %s: version %s, %s, %s; %s%s%s%s", name.c_str(), i.Version().c_str(), i.company.empty() ? "no company" : i.company.c_str(),
        i.description.empty() ? "no description" : i.description.c_str(), i.signedByAnyone ? "signed by " : "no valid signature",
        i.signedByAnyone ? i.signer.c_str() : "", i.sha256.empty() ? "" : ", but the very file we ship",
        named && !Trusted(i, FfxRule(false)) ? ": not AMD's, taken because the file names it (`dll`); AMD's driver upgrade to FSR 4 needs AMD's" : "");
    // Its own dependencies are Windows' (a file the player named may have some beside it).
    bool loaded = false;
    if (Guarded([&] { loaded = dll_.Load(named); }) != Threw::No) loaded = false;
    if (!loaded) {
        failure_ = name + ": " + (dll_.Why().empty() ? std::string("it crashed while it was loaded") : dll_.Why());
        Log("fsr: off: %s", failure_.c_str());
        dll_.Free();
        return false;
    }
    const HMODULE m = dll_.Module();
    create_ = reinterpret_cast<PfnFfxCreateContext>(GetProcAddress(m, "ffxCreateContext"));
    destroy_ = reinterpret_cast<PfnFfxDestroyContext>(GetProcAddress(m, "ffxDestroyContext"));
    configure_ = reinterpret_cast<PfnFfxConfigure>(GetProcAddress(m, "ffxConfigure"));
    query_ = reinterpret_cast<PfnFfxQuery>(GetProcAddress(m, "ffxQuery"));
    dispatch_ = reinterpret_cast<PfnFfxDispatch>(GetProcAddress(m, "ffxDispatch"));
    if (!create_ || !destroy_ || !configure_ || !query_ || !dispatch_) {
        failure_ = name + " lacks a FidelityFX API entry point";
        Log("fsr: off: %s (create %d, destroy %d, configure %d, query %d, dispatch %d)", failure_.c_str(), create_ != nullptr, destroy_ != nullptr,
            configure_ != nullptr, query_ != nullptr, dispatch_ != nullptr);
        Unload();
        return false;
    }
    dead_ = false;
    Log("fsr: the FidelityFX API is loaded from beside the mod");
    return true;
}

void FfxLoader::Unload() {
    dll_.Free();
    create_ = nullptr;
    destroy_ = nullptr;
    configure_ = nullptr;
    query_ = nullptr;
    dispatch_ = nullptr;
}

template <class Call>
uint32_t FfxLoader::Safely(Call&& call) const {
    if (!Loaded()) return FFX_API_RETURN_ERROR;
    if (dead_.load(std::memory_order_acquire)) return kFfxFaulted;
    uint32_t code = kFfxThrew;
    switch (Guarded([&] { code = static_cast<uint32_t>(call()); })) {
        case Threw::No: return code;
        case Threw::Exception: return kFfxThrew;
        case Threw::Fault: break;
    }
    dead_.store(true, std::memory_order_release);
    return kFfxFaulted;
}

uint32_t FfxLoader::CreateContext(ffxContext* context, ffxCreateContextDescHeader* desc) const {
    return Safely([&] { return create_(context, desc, nullptr); });
}
uint32_t FfxLoader::DestroyContext(ffxContext* context) const {
    return Safely([&] { return destroy_(context, nullptr); });
}
uint32_t FfxLoader::Configure(ffxContext* context, const ffxConfigureDescHeader* desc) const {
    return Safely([&] { return configure_(context, desc); });
}
uint32_t FfxLoader::Query(ffxContext* context, ffxQueryDescHeader* desc) const {
    return Safely([&] { return query_(context, desc); });
}
uint32_t FfxLoader::Dispatch(ffxContext* context, const ffxDispatchDescHeader* desc) const {
    return Safely([&] { return dispatch_(context, desc); });
}

}  // namespace rv::upscale
