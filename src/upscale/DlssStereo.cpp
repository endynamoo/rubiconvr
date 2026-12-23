// DLSS in the stereo path (upscale/DlssStereo.h). Written new for Rubicon Eyes; nothing of NVIDIA's is in here.
#include "upscale/DlssStereo.h"

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <cstdio>
#include <memory>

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
ID3D12CommandQueue* g_queue = nullptr;
ComPtr<ID3D12CommandAllocator> g_allocator;  // the last Make's, kept until the GPU is known to be idle again
ComPtr<ID3D12GraphicsCommandList> g_list;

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

void Begin(ID3D12Device* device, ID3D12CommandQueue* queue) {
    End();
    if (!g_looked || !device || !queue) return;
    g_device = device;
    g_queue = queue;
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
    g_eyes = std::make_unique<Eyes>(*g_runtime);
}

void End() {
    g_eyes.reset();  // the features before NGX
    g_list.Reset();
    g_allocator.Reset();
    g_runtime.reset();
    g_device = nullptr;
    g_queue = nullptr;
}

bool Available() { return g_runtime && g_eyes && g_runtime->Ready(); }

std::string Why() { return g_runtime ? g_runtime->Text() : WhyText(dlss::Why::NotStarted, Facts{}); }

bool Fits(Size out, Size render, const InputShape& shape, DlssMode mode, uint32_t preset) {
    return g_eyes && g_eyes->Same(ConfigOf(out, render, shape, mode, preset));
}

bool Make(Size out, Size render, const InputShape& shape, DlssMode mode, uint32_t preset) {
    if (!Available()) return false;
    g_eyes->Destroy();
    g_list.Reset();
    g_allocator.Reset();
    const D3D12_COMMAND_LIST_TYPE type = g_queue->GetDesc().Type;
    HRESULT hr = g_device->CreateCommandAllocator(type, IID_PPV_ARGS(&g_allocator));
    if (SUCCEEDED(hr)) hr = g_device->CreateCommandList(0, type, g_allocator.Get(), nullptr, IID_PPV_ARGS(&g_list));
    if (FAILED(hr)) {
        Log("dlss: no command list to make the features on (0x%08X)", static_cast<unsigned>(hr));
        return false;
    }
    if (!g_eyes->Create(g_list.Get(), ConfigOf(out, render, shape, mode, preset))) return false;  // never executed
    hr = g_list->Close();
    if (FAILED(hr)) {
        Log("dlss: the features' command list did not close (0x%08X)", static_cast<unsigned>(hr));
        g_eyes->Destroy();
        return false;
    }
    ID3D12CommandList* lists[] = {g_list.Get()};
    g_queue->ExecuteCommandLists(1, lists);
    // NGX takes the newest of what is beside us and what NVIDIA's driver has fetched: worth knowing when a picture is odd.
    if (const HMODULE used = GetModuleHandleW(kDlssDllName); used && !g_dll.IsThis(used)) Log("dlss: NGX uses another nvngx_dlss.dll than the one beside the mod");
    return true;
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
