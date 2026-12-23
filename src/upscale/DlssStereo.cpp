// DLSS in the stereo path (upscale/DlssStereo.h). Written new for Rubicon Eyes; nothing of NVIDIA's is in here.
#include "upscale/DlssStereo.h"

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <cstdio>
#include <memory>
#include <utility>

#include "common/Log.h"
#include "upscale/DlssEyes.h"
#include "upscale/DlssLoad.h"
#include "upscale/CheckedDll.h"

namespace rv::upscale::dlss::path {
namespace {

using Microsoft::WRL::ComPtr;

// Find's answers, written on the mod's thread before the XR thread begins a session.
bool g_looked = false;
File g_file;
// Never freed: NVIDIA's library has threads and memory of its own, and a call into it may come late. It lives as long as the process.
Addon& TheAddon() {
    static Addon* a = new Addon;
    return *a;
}
CheckedDll g_dll;  // NVIDIA's file, held from the look on: NGX loads it later, and it is to be the one that was looked at
std::wstring g_dir;

// The XR thread's.
std::unique_ptr<Runtime> g_runtime;
std::unique_ptr<Eyes> g_eyes;
ID3D12Device* g_device = nullptr;
MadeAside<Eyes> g_maker;
int g_odd = 0;  // pairs in a row that the features there are do not fit
constexpr int kOddPairs = 20;

// %LOCALAPPDATA%\RubiconVR\ngx, made if it is not there; "" when it cannot be. The guide (3.19) wants a folder that can be
// written to and warns that NGX fails without a word when it cannot; it names %LOCALAPPDATA% as a good place.
std::wstring DataFolder() {
    wchar_t base[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    if (!n || n >= MAX_PATH) return {};
    std::wstring dir = std::wstring(base) + L"\\RubiconVR";
    for (const wchar_t* const sub : {L"", L"\\ngx"}) {
        dir += sub;
        if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return {};
    }
    const DWORD a = GetFileAttributesW(dir.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) ? dir : std::wstring();
}

EyesConfig ConfigOf(Size out, Size render, const InputShape& shape, DlssMode mode, uint32_t preset) {
    EyesConfig c;
    c.eye = out;
    c.render = render;
    c.shape = shape;
    c.mode = mode;
    c.preset = preset;
    return c;
}

}  // namespace

void Find() {
    g_looked = true;
    g_dir = OwnModuleDir();
    g_file = File{};
    DllRule rule;
    rule.signers = {"NVIDIA Corporation"};
    rule.sha256 = kDlssSha256;
    g_file.theirs = g_dll.Check(g_dir, kDlssDllName, rule);
    g_file.there = !g_dll.Missing();
    g_file.version = g_dll.Info().Version();
    if (!g_file.theirs && g_file.there) Log("dlss: %s", g_dll.Why().c_str());  // Begin says the rest
    if (TheAddon().Check(g_dir, RV_DLSS_ADDON_SHA256, VersionOfThis()))
        Log("dlss: the add-on is beside the mod: version %s, table %u%s", TheAddon().Info().Version().c_str(), kAddonVersion,
            *RV_DLSS_ADDON_SHA256 ? ", the one of this release" : " (this build was not told its hash)");
}

void Begin(ID3D12Device* device) {
    End();
    if (!g_looked || !device) return;
    g_device = device;
    Adapter card;
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter1> adapter;
    DXGI_ADAPTER_DESC1 about{};
    if (SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))) &&
        SUCCEEDED(factory->EnumAdapterByLuid(device->GetAdapterLuid(), IID_PPV_ARGS(&adapter))) &&
        SUCCEEDED(adapter->GetDesc1(&about))) {
        card.adapter = adapter.Get();
        card.found = true;
        card.vendor = about.VendorId;
    }
    Place place;
    place.dll = g_dir;
    // Made only where it will be used: nothing is left on a PC without DLSS.
    AddonState addon;
    addon.there = !TheAddon().Missing();
    if (card.vendor == kVendorNvidia) {
        addon.good = TheAddon().Open();
        if (addon.good && g_file.theirs) place.data = DataFolder();
    }
    addon.why = TheAddon().Why();
    g_runtime = std::make_unique<Runtime>(addon.good ? &TheAddon() : nullptr);
    g_runtime->Start(device, card, addon, place, g_file);
}

void End() {
    const bool done = g_maker.Drop(g_maker.kMostWaitMs);
    g_eyes.reset();  // the features before NGX
    g_odd = 0;
    if (done) {
        g_runtime.reset();
    } else {  // the job still works with it: NGX stays as it is, and is not started again
        Log("dlss: its features were still being made at the end of the session: left to end by themselves, no DLSS until the game is started again");
        g_runtime.release();
        g_looked = false;
    }
    g_device = nullptr;
}

bool Available() { return g_runtime && g_runtime->Ready(); }

std::string Why() { return g_runtime ? g_runtime->Text() : WhyText(dlss::Why::NotStarted, Facts{}); }

namespace {

// The job: the old features go, two new ones are made and run once, all on a queue of its own.
std::unique_ptr<Eyes> MakeEyes(Runtime& runtime, ID3D12Device* device, std::shared_ptr<Eyes> old, const EyesConfig& c, int64_t colourFormat, int64_t outFormat) {
    const ULONGLONG from = GetTickCount64();
    old.reset();
    auto made = std::make_unique<Eyes>(runtime);
    if (!RunAside(device, [&](ID3D12GraphicsCommandList* list) { return made->Create(list, c); })) {
        Log("dlss: the features could not be made aside");
        return nullptr;
    }
    const ULONGLONG features = GetTickCount64();
    uint32_t code = 0;
    if (!WarmUp(device, c.render, c.eye, colourFormat, outFormat, [&](int eye, const EyeInputs& in) { return code = made->Dispatch(eye, in); })) {
        Log("dlss: the first picture, drawn aside, did not come out (0x%08X, %s)", code, code ? ResultName(code) : "Direct3D said no, or it took too long");
        return nullptr;
    }
    // NGX takes the newest of what is beside us and what NVIDIA's driver has fetched: worth knowing when a picture is odd.
    if (const HMODULE used = GetModuleHandleW(kDlssDllName); used && !g_dll.IsThis(used)) Log("dlss: NGX uses another nvngx_dlss.dll than the one beside the mod");
    Log("dlss: ready: features in %llu ms, the first picture in %llu ms, both aside", features - from, GetTickCount64() - features);
    return made;
}

}  // namespace

Got Get(Size out, Size render, const InputShape& shape, DlssMode mode, uint32_t preset, int64_t colourFormat, int64_t outFormat, void (*idle)()) {
    if (!Available()) return Got::No;
    if (g_maker.Busy()) return Got::NotYet;
    if (g_maker.Done()) {
        g_eyes = g_maker.Take();
        if (!g_eyes) return Got::No;
    }
    const EyesConfig c = ConfigOf(out, render, shape, mode, preset);
    if (g_eyes && g_eyes->Same(c)) {
        g_odd = 0;
        return Got::Yes;
    }
    if (g_eyes && g_eyes->Ready() && ++g_odd < kOddPairs) return Got::NotYet;  // a few odd pictures are not worth new features
    g_odd = 0;
    if (idle) idle();
    std::shared_ptr<Eyes> old = std::move(g_eyes);
    g_maker.Start([&runtime = *g_runtime, device = g_device, old = std::move(old), c, colourFormat, outFormat]() mutable { return MakeEyes(runtime, device, std::move(old), c, colourFormat, outFormat); });
    return Got::NotYet;
}

uint32_t Dispatch(int eye, const EyeInputs& in) { return g_eyes ? g_eyes->Dispatch(eye, in) : kNgxNotInitialized; }

bool Show(int eye) { return g_eyes && g_eyes->Show(eye); }

std::string Refusal(int eye) {
    if (!g_eyes) return {};
    const uint32_t code = g_eyes->Stats(eye).lastError;
    char b[200];
    const char* const bad = BadInputText(g_eyes->LastBad(eye));
    snprintf(b, sizeof(b), "0x%08X, %s%s%s", code, ResultName(code), *bad ? ": " : "", bad);
    return b;
}

std::string Stats() {
    if (!g_eyes || !g_eyes->Ready()) return {};
    const EyeStats a = g_eyes->Stats(0), b = g_eyes->Stats(1);
    char s[160];
    snprintf(s, sizeof(s), "%s, preset %s: %llu dispatches, %llu new starts, %llu failed", DlssModeName(g_eyes->Mode()),
             DlssPresetName(g_eyes->Config().preset), static_cast<unsigned long long>(a.dispatches + b.dispatches),
             static_cast<unsigned long long>(a.resets + b.resets), static_cast<unsigned long long>(a.failed + b.failed));
    return s;
}

}  // namespace rv::upscale::dlss::path
