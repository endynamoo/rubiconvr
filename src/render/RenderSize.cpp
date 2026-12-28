// The render size above the monitor's (render/RenderSize.h, docs/RENDER-SIZE.md). New for Rubicon
// Eyes; the hook guard and the trampoline wait follow render/PresentHook.cpp.
//
// What is hooked, inline, only with rubiconvr_render_size.txt:
// - dxgi.dll: IDXGIOutput::GetDesc (7), GetDisplayModeList (8), FindClosestMatchingMode (9),
//   IDXGIOutput1::GetDisplayModeList1 (19), FindClosestMatchingMode1 (20), IDXGIOutput6::GetDesc1 (27),
//   read from a real output's vtable (one class in dxgi.dll serves every output);
// - user32.dll: GetSystemMetrics and GetWindowRect (the latter only changes the desktop window's).
// Each lies only to calls whose return address is in armoredcore6.exe (unless "anycaller"): the
// OpenXR runtime, the overlays and the mod itself see the truth. Every other call passes through.
#include "render/RenderSize.h"

#include <windows.h>
#include <dxgi1_6.h>
#include <intrin.h>

#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

#include <safetyhook.hpp>

#include "common/Log.h"
#include "platform/WindowsModule.h"
#include "render/HookTarget.h"
#include "render/RenderSizeMath.h"

#pragma intrinsic(_ReturnAddress)

namespace rv::rendersize {
namespace {

using PFN_GetDesc = HRESULT(STDMETHODCALLTYPE*)(IDXGIOutput*, DXGI_OUTPUT_DESC*);
using PFN_GetDesc1 = HRESULT(STDMETHODCALLTYPE*)(IDXGIOutput6*, DXGI_OUTPUT_DESC1*);
using PFN_GetModes = HRESULT(STDMETHODCALLTYPE*)(IDXGIOutput*, DXGI_FORMAT, UINT, UINT*, DXGI_MODE_DESC*);
using PFN_GetModes1 = HRESULT(STDMETHODCALLTYPE*)(IDXGIOutput1*, DXGI_FORMAT, UINT, UINT*, DXGI_MODE_DESC1*);
using PFN_Closest = HRESULT(STDMETHODCALLTYPE*)(IDXGIOutput*, const DXGI_MODE_DESC*, DXGI_MODE_DESC*, IUnknown*);
using PFN_Closest1 = HRESULT(STDMETHODCALLTYPE*)(IDXGIOutput1*, const DXGI_MODE_DESC1*, DXGI_MODE_DESC1*, IUnknown*);
using PFN_GetSystemMetrics = int(WINAPI*)(int);
using PFN_GetWindowRect = BOOL(WINAPI*)(HWND, LPRECT);

std::atomic<bool> g_enabled{false};
Config g_config;
std::vector<res::Size> g_targets;  // written once in Start, before g_enabled
res::Size g_bounds;
uintptr_t g_exeBase = 0;
size_t g_exeSize = 0;
HWND g_desktop = nullptr;
int g_realScreen[2] = {0, 0};  // SM_CXSCREEN, SM_CYSCREEN before any hook

template <typename Fn>
struct Hook {
    SafetyHookInline hook;
    std::atomic<Fn> fn{nullptr};
};
Hook<PFN_GetDesc> g_getDesc;
Hook<PFN_GetDesc1> g_getDesc1;
Hook<PFN_GetModes> g_getModes;
Hook<PFN_GetModes1> g_getModes1;
Hook<PFN_Closest> g_closest;
Hook<PFN_Closest1> g_closest1;
Hook<PFN_GetSystemMetrics> g_metrics;
Hook<PFN_GetWindowRect> g_windowRect;
std::vector<void*> g_hooked;  // targets, so one function is never hooked twice

// What the game asked, for the log.
enum Counter { kCDesc, kCDesc1, kCModes, kCModes1, kCClosest, kCClosest1, kCMetrics, kCDesktopRect, kCOther, kCCount };
std::atomic<uint64_t> g_counts[kCCount]{};
std::atomic<uint64_t> g_metricLies{0};
std::atomic<uint32_t> g_metricLogged{0};  // bit per metric index < 32 logged once (indices 59..79: bit index-48)
thread_local int t_inside = 0;

struct Inside {
    Inside() { ++t_inside; }
    ~Inside() { --t_inside; }
};

template <typename Fn> Fn Wait(const std::atomic<Fn>& slot) {
    Fn f = slot.load(std::memory_order_acquire);
    while (!f) {
        YieldProcessor();
        f = slot.load(std::memory_order_acquire);
    }
    return f;
}

// Whether the call comes from the game's own code (or "anycaller"), not from inside our own lie.
bool ForGame(void* returnAddress) {
    if (!g_enabled.load(std::memory_order_acquire) || t_inside) return false;
    if (g_config.anyCaller) return true;
    const bool game = hooktarget::InsideImage(reinterpret_cast<uintptr_t>(returnAddress), g_exeBase, g_exeSize);
    if (!game) g_counts[kCOther].fetch_add(1, std::memory_order_relaxed);
    return game;
}

bool Lying(uint32_t lie) { return (g_config.lies & lie) != 0; }

// ---- DXGI ------------------------------------------------------------------------------------

Mode ToMode(const DXGI_MODE_DESC& d) {
    Mode m;
    m.width = d.Width;
    m.height = d.Height;
    m.refreshNum = d.RefreshRate.Numerator;
    m.refreshDen = d.RefreshRate.Denominator;
    m.format = static_cast<int>(d.Format);
    m.scanline = static_cast<int>(d.ScanlineOrdering);
    m.scaling = static_cast<int>(d.Scaling);
    return m;
}
Mode ToMode(const DXGI_MODE_DESC1& d) {
    Mode m;
    m.width = d.Width;
    m.height = d.Height;
    m.refreshNum = d.RefreshRate.Numerator;
    m.refreshDen = d.RefreshRate.Denominator;
    m.format = static_cast<int>(d.Format);
    m.scanline = static_cast<int>(d.ScanlineOrdering);
    m.scaling = static_cast<int>(d.Scaling);
    return m;
}
void FromMode(const Mode& m, DXGI_MODE_DESC* d) {
    d->Width = m.width;
    d->Height = m.height;
    d->RefreshRate.Numerator = m.refreshNum;
    d->RefreshRate.Denominator = m.refreshDen;
    d->Format = static_cast<DXGI_FORMAT>(m.format);
    d->ScanlineOrdering = static_cast<DXGI_MODE_SCANLINE_ORDER>(m.scanline);
    d->Scaling = static_cast<DXGI_MODE_SCALING>(m.scaling);
}
void FromMode(const Mode& m, DXGI_MODE_DESC1* d) {
    DXGI_MODE_DESC plain{};
    FromMode(m, &plain);
    d->Width = plain.Width;
    d->Height = plain.Height;
    d->RefreshRate = plain.RefreshRate;
    d->Format = plain.Format;
    d->ScanlineOrdering = plain.ScanlineOrdering;
    d->Scaling = plain.Scaling;
    d->Stereo = FALSE;
}

// GetDisplayModeList(1): the real list (read whole, retried if it changes under us), the targets
// added, then DXGI's two-call contract (no array: the count; a short array: filled, MORE_DATA).
template <typename Self, typename Desc, typename Fn>
HRESULT ModeList(Fn call, Self* self, DXGI_FORMAT format, UINT flags, UINT* num, Desc* desc, Counter counter) {
    g_counts[counter].fetch_add(1, std::memory_order_relaxed);
    std::vector<Desc> real;
    HRESULT hr = S_OK;
    {
        Inside inside;
        for (int attempt = 0; attempt < 4; ++attempt) {
            UINT n = 0;
            hr = call(self, format, flags, &n, nullptr);
            if (FAILED(hr) || n == 0) break;
            real.assign(n, Desc{});
            hr = call(self, format, flags, &n, real.data());
            if (hr == DXGI_ERROR_MORE_DATA) continue;
            real.resize(SUCCEEDED(hr) ? n : 0);
            break;
        }
    }
    if (FAILED(hr) || real.empty()) return call(self, format, flags, num, desc);
    std::vector<Mode> modes;
    for (const Desc& d : real) modes.push_back(ToMode(d));
    const std::vector<Mode> merged = AddModes(modes, g_targets);
    static std::atomic<int> logged{0};
    if (merged.size() != modes.size() && logged.fetch_add(1) < 4) {
        const Mode& top = merged.back();
        Log("render size: the game asked for the display modes (format %d, flags 0x%X): %zu real, largest real "
            "%ux%u; told %zu, largest %ux%u at %.2f Hz",
            static_cast<int>(format), flags, modes.size(), modes.back().width, modes.back().height, merged.size(),
            top.width, top.height, Hz(top));
    }
    const UINT total = static_cast<UINT>(merged.size());
    if (!desc) {
        *num = total;
        return S_OK;
    }
    const UINT room = *num;
    const UINT copied = room < total ? room : total;
    for (UINT i = 0; i < copied; ++i) FromMode(merged[i], &desc[i]);
    *num = copied;
    return copied < total ? DXGI_ERROR_MORE_DATA : S_OK;
}

HRESULT STDMETHODCALLTYPE HkGetModes(IDXGIOutput* self, DXGI_FORMAT format, UINT flags, UINT* num, DXGI_MODE_DESC* desc) {
    const auto call = Wait(g_getModes.fn);
    if (!num || !Lying(kLieModes) || !ForGame(_ReturnAddress())) return call(self, format, flags, num, desc);
    return ModeList(call, self, format, flags, num, desc, kCModes);
}

HRESULT STDMETHODCALLTYPE HkGetModes1(IDXGIOutput1* self, DXGI_FORMAT format, UINT flags, UINT* num,
                                      DXGI_MODE_DESC1* desc) {
    const auto call = Wait(g_getModes1.fn);
    if (!num || !Lying(kLieModes) || !ForGame(_ReturnAddress())) return call(self, format, flags, num, desc);
    return ModeList(call, self, format, flags, num, desc, kCModes1);
}

template <typename Desc>
void FixClosestAnswer(const Desc* asked, Desc* answer, const char* what) {
    if (!asked || !answer) return;
    Mode m = ToMode(*answer);
    if (!FixClosest(asked->Width, asked->Height, g_targets, &m)) return;
    answer->Width = m.width;
    answer->Height = m.height;
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 4) {
        Log("render size: the game asked %s for %ux%u: told %ux%u at %.2f Hz", what, asked->Width, asked->Height,
            m.width, m.height, Hz(m));
    }
}

HRESULT STDMETHODCALLTYPE HkClosest(IDXGIOutput* self, const DXGI_MODE_DESC* asked, DXGI_MODE_DESC* answer,
                                    IUnknown* device) {
    const auto call = Wait(g_closest.fn);
    const bool lie = Lying(kLieModes) && ForGame(_ReturnAddress());
    HRESULT hr;
    {
        Inside inside;
        hr = call(self, asked, answer, device);
    }
    if (lie) {
        g_counts[kCClosest].fetch_add(1, std::memory_order_relaxed);
        if (SUCCEEDED(hr)) FixClosestAnswer(asked, answer, "FindClosestMatchingMode");
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE HkClosest1(IDXGIOutput1* self, const DXGI_MODE_DESC1* asked, DXGI_MODE_DESC1* answer,
                                     IUnknown* device) {
    const auto call = Wait(g_closest1.fn);
    const bool lie = Lying(kLieModes) && ForGame(_ReturnAddress());
    HRESULT hr;
    {
        Inside inside;
        hr = call(self, asked, answer, device);
    }
    if (lie) {
        g_counts[kCClosest1].fetch_add(1, std::memory_order_relaxed);
        if (SUCCEEDED(hr)) FixClosestAnswer(asked, answer, "FindClosestMatchingMode1");
    }
    return hr;
}

void GrowRect(RECT* r, const char* what) {
    const Rect was{r->left, r->top, r->right, r->bottom};
    const Rect now = GrowDesktop(was, g_bounds);
    if (now.right == was.right && now.bottom == was.bottom) return;
    r->right = now.right;
    r->bottom = now.bottom;
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 6) {
        Log("render size: the game asked %s: desktop %ldx%ld, told %ldx%ld", what, was.right - was.left,
            was.bottom - was.top, now.right - now.left, now.bottom - now.top);
    }
}

HRESULT STDMETHODCALLTYPE HkGetDesc(IDXGIOutput* self, DXGI_OUTPUT_DESC* desc) {
    const auto call = Wait(g_getDesc.fn);
    const bool lie = Lying(kLieDesktop) && ForGame(_ReturnAddress());
    HRESULT hr;
    {
        Inside inside;
        hr = call(self, desc);
    }
    if (lie && desc && SUCCEEDED(hr)) {
        g_counts[kCDesc].fetch_add(1, std::memory_order_relaxed);
        GrowRect(&desc->DesktopCoordinates, "IDXGIOutput::GetDesc");
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE HkGetDesc1(IDXGIOutput6* self, DXGI_OUTPUT_DESC1* desc) {
    const auto call = Wait(g_getDesc1.fn);
    const bool lie = Lying(kLieDesktop) && ForGame(_ReturnAddress());
    HRESULT hr;
    {
        Inside inside;
        hr = call(self, desc);
    }
    if (lie && desc && SUCCEEDED(hr)) {
        g_counts[kCDesc1].fetch_add(1, std::memory_order_relaxed);
        GrowRect(&desc->DesktopCoordinates, "IDXGIOutput6::GetDesc1");
    }
    return hr;
}

// ---- user32 ----------------------------------------------------------------------------------

int WINAPI HkGetSystemMetrics(int index) {
    const auto call = Wait(g_metrics.fn);
    const int real = call(index);
    bool isWidth = false;
    if (!Lying(kLieMetrics) || !ScreenMetric(index, &isWidth) || !ForGame(_ReturnAddress())) return real;
    g_counts[kCMetrics].fetch_add(1, std::memory_order_relaxed);
    const int told = GrowMetric(index, real, g_realScreen[isWidth ? 0 : 1], g_bounds);
    if (told != real) g_metricLies.fetch_add(1, std::memory_order_relaxed);
    const int bit = index < 32 ? index : index - 48;  // 0,1,16,17 and 59..62,78,79 -> 11..14,30,31
    if (bit >= 0 && bit < 32 && !(g_metricLogged.fetch_or(1u << bit) & (1u << bit))) {
        Inside inside;
        Log("render size: the game asked GetSystemMetrics(%d): real %d, told %d", index, real, told);
    }
    return told;
}

BOOL WINAPI HkGetWindowRect(HWND window, LPRECT rect) {
    const auto call = Wait(g_windowRect.fn);
    const BOOL ok = call(window, rect);
    if (!ok || !rect || window != g_desktop || !Lying(kLieDesktop) || !ForGame(_ReturnAddress())) return ok;
    g_counts[kCDesktopRect].fetch_add(1, std::memory_order_relaxed);
    Inside inside;
    GrowRect(rect, "the desktop window's GetWindowRect");
    return ok;
}

// ---- Installing ------------------------------------------------------------------------------

bool ModuleName(const void* address, char* name, size_t size) {
    HMODULE m = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(address), &m) ||
        !m) {
        if (size) name[0] = '\0';
        return false;
    }
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(m, path, MAX_PATH);
    char narrow[MAX_PATH * 4]{};
    WideCharToMultiByte(CP_UTF8, 0, path, -1, narrow, sizeof(narrow), nullptr, nullptr);
    strncpy_s(name, size, hooktarget::BaseName(narrow), _TRUNCATE);
    return true;
}

template <typename Fn>
bool Install(Hook<Fn>& h, void* target, void* detour, const char* what) {
    char name[MAX_PATH]{};
    const bool inModule = target && ModuleName(target, name, sizeof(name));
    if (!target || hooktarget::InsideImage(reinterpret_cast<uintptr_t>(target), g_exeBase, g_exeSize) || !inModule ||
        !hooktarget::AllowedDisplayModule(name, winmodule::FromWindows(target))) {
        Log("render size: %s at %p is in %s: NOT hooked (only dxgi.dll and user32.dll; never the game's exe)", what,
            target, inModule ? name : "no module");
        return false;
    }
    for (void* t : g_hooked) {
        if (t == target) {
            Log("render size: %s at %p is a function already hooked: skipped", what, target);
            return false;
        }
    }
    h.hook = safetyhook::create_inline(target, detour);
    if (!h.hook) {
        Log("render size: FAILED to hook %s at %p (%s)", what, target, name);
        return false;
    }
    h.fn.store(h.hook.template original<Fn>(), std::memory_order_release);
    g_hooked.push_back(target);
    Log("render size: %s hooked at %p (%s)", what, target, name);
    return true;
}

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) dir.resize(slash + 1);
    return dir;
}

// The whole file (at most 1 MB); empty when missing. `found` tells an empty file from none.
std::string ReadFileBytes(const std::wstring& path, bool* found) {
    *found = false;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};
    *found = true;
    std::string bytes;
    char buf[8192];
    DWORD got = 0;
    while (ReadFile(f, buf, sizeof(buf), &got, nullptr) && got && bytes.size() < (1u << 20)) bytes.append(buf, got);
    CloseHandle(f);
    return bytes;
}

std::wstring GraphicsConfigPath() {
    wchar_t appData[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
    if (!n || n >= MAX_PATH) return {};
    return std::wstring(appData) + L"\\ArmoredCore6\\GraphicsConfig.xml";
}

// A real output (the first adapter that has one), for its vtable.
IDXGIOutput* FirstOutput(HMODULE dxgi) {
    using PFN_CreateFactory1 = HRESULT(WINAPI*)(REFIID, void**);
    auto create = reinterpret_cast<PFN_CreateFactory1>(GetProcAddress(dxgi, "CreateDXGIFactory1"));
    IDXGIFactory1* factory = nullptr;
    if (!create || FAILED(create(IID_PPV_ARGS(&factory))) || !factory) return nullptr;
    IDXGIOutput* output = nullptr;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; !output && factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        if (!adapter) continue;
        if (FAILED(adapter->EnumOutputs(0, &output))) output = nullptr;
        adapter->Release();
        adapter = nullptr;
    }
    factory->Release();
    return output;
}

void InstallDxgi() {
    HMODULE dxgi = winmodule::Load(L"dxgi.dll");
    IDXGIOutput* output = dxgi ? FirstOutput(dxgi) : nullptr;
    if (!output) {
        Log("render size: no DXGI output to read the methods from: display modes and desktop NOT hooked");
        return;
    }
    DXGI_OUTPUT_DESC desc{};
    if (SUCCEEDED(output->GetDesc(&desc))) {
        const RECT& r = desc.DesktopCoordinates;
        Log("render size: the first output %ls: desktop %ldx%ld at (%ld, %ld)", desc.DeviceName, r.right - r.left,
            r.bottom - r.top, r.left, r.top);
    }
    void** vt = *reinterpret_cast<void***>(output);
    if (Lying(kLieDesktop)) Install(g_getDesc, vt[7], reinterpret_cast<void*>(&HkGetDesc), "IDXGIOutput::GetDesc");
    if (Lying(kLieModes)) {
        Install(g_getModes, vt[8], reinterpret_cast<void*>(&HkGetModes), "IDXGIOutput::GetDisplayModeList");
        Install(g_closest, vt[9], reinterpret_cast<void*>(&HkClosest), "IDXGIOutput::FindClosestMatchingMode");
    }
    IDXGIOutput1* output1 = nullptr;
    if (Lying(kLieModes) && SUCCEEDED(output->QueryInterface(IID_PPV_ARGS(&output1))) && output1) {
        void** vt1 = *reinterpret_cast<void***>(output1);
        Install(g_getModes1, vt1[19], reinterpret_cast<void*>(&HkGetModes1), "IDXGIOutput1::GetDisplayModeList1");
        Install(g_closest1, vt1[20], reinterpret_cast<void*>(&HkClosest1), "IDXGIOutput1::FindClosestMatchingMode1");
        output1->Release();
    }
    IDXGIOutput6* output6 = nullptr;
    if (Lying(kLieDesktop) && SUCCEEDED(output->QueryInterface(IID_PPV_ARGS(&output6))) && output6) {
        void** vt6 = *reinterpret_cast<void***>(output6);
        Install(g_getDesc1, vt6[27], reinterpret_cast<void*>(&HkGetDesc1), "IDXGIOutput6::GetDesc1");
        output6->Release();
    }
    output->Release();
}

void InstallUser32() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (!user32) user32 = LoadLibraryExW(L"user32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!user32) {
        Log("render size: user32.dll is not loaded: metrics and the desktop window NOT hooked");
        return;
    }
    if (Lying(kLieMetrics)) {
        Install(g_metrics, reinterpret_cast<void*>(GetProcAddress(user32, "GetSystemMetrics")),
                reinterpret_cast<void*>(&HkGetSystemMetrics), "GetSystemMetrics");
    }
    if (Lying(kLieDesktop)) {
        Install(g_windowRect, reinterpret_cast<void*>(GetProcAddress(user32, "GetWindowRect")),
                reinterpret_cast<void*>(&HkGetWindowRect), "GetWindowRect (the desktop window's only)");
    }
}

std::atomic<bool> g_summaryDone{false};
std::atomic<uint64_t> g_firstPresentTick{0};

void Summary(const char* when) {
    auto c = [](Counter k) { return static_cast<unsigned long long>(g_counts[k].load(std::memory_order_relaxed)); };
    Log("render size: %s: the game asked GetDesc %llu, GetDesc1 %llu, GetDisplayModeList %llu, GetDisplayModeList1 "
        "%llu, FindClosestMatchingMode %llu/%llu, GetSystemMetrics (screen sizes) %llu (%llu answered larger), the "
        "desktop window's rect %llu; calls from outside the game's code (told the truth) %llu",
        when, c(kCDesc), c(kCDesc1), c(kCModes), c(kCModes1), c(kCClosest), c(kCClosest1), c(kCMetrics),
        static_cast<unsigned long long>(g_metricLies.load()), c(kCDesktopRect), c(kCOther));
}

}  // namespace

bool Enabled() { return g_enabled.load(std::memory_order_acquire); }

void Start() {
    static std::once_flag once;
    std::call_once(once, [] {
        const std::wstring dir = ExeDir();
        bool found = false;
        const std::string text = ReadFileBytes(dir + kSwitchFile, &found);
        if (!found) {
            Log("render size: off (%ls is not next to the game): the game keeps the monitor's size cap", kSwitchFile);
            return;
        }
        const ParseResult parsed = Parse(text);
        for (const std::string& e : parsed.errors) Log("render size: %ls %s (ignored)", kSwitchFile, e.c_str());
        g_config = parsed.config;
        const std::wstring xmlPath = GraphicsConfigPath();
        bool xmlFound = false;
        const std::string xml = xmlPath.empty() ? std::string() : ReadFileBytes(xmlPath, &xmlFound);
        const std::vector<res::Size> configured = ConfiguredSizes(xml);
        g_targets = Targets(g_config, configured);
        g_bounds = Bounds(g_targets);
        std::string sizes;
        for (const res::Size& s : g_targets) sizes += " " + std::to_string(s.width) + "x" + std::to_string(s.height);
        Log("render size: ON (%ls): sizes%s (%s); lies:%s%s%s%s; swap chain %s; %s", kSwitchFile,
            sizes.empty() ? " none" : sizes.c_str(),
            g_config.size.Valid() ? "the switch's size" : xmlFound ? "from GraphicsConfig.xml" : "GraphicsConfig.xml not found",
            Lying(kLieModes) ? " display modes" : "", Lying(kLieDesktop) ? " desktop" : "",
            Lying(kLieMetrics) ? " metrics" : "", g_config.lies ? "" : " none",
            g_config.swapchain ? "forced to the largest size" : "as the game asks",
            g_config.anyCaller ? "to every caller" : "to the game's own code only");
        if (g_targets.empty()) {
            Log("render size: no size to advertise: nothing hooked");
            return;
        }
        g_exeBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_exeBase);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(g_exeBase + dos->e_lfanew);
        g_exeSize = nt->OptionalHeader.SizeOfImage;
        g_desktop = GetDesktopWindow();
        g_realScreen[0] = GetSystemMetrics(SM_CXSCREEN);
        g_realScreen[1] = GetSystemMetrics(SM_CYSCREEN);
        Log("render size: the monitor is %dx%d; the game will be told at least %dx%d", g_realScreen[0], g_realScreen[1],
            g_bounds.width, g_bounds.height);
        // On before the hooks: a hook only lies once its trampoline is published, and every lie
        // reads the state written above.
        g_enabled.store(true, std::memory_order_release);
        InstallDxgi();
        InstallUser32();
    });
}

bool SwapchainOverride(UINT* width, UINT* height) {
    if (!Enabled() || !g_config.swapchain || !width || !height) return false;
    const res::Size want = SwapchainSize(g_targets);
    if (!want.Valid() || (*width == static_cast<UINT>(want.width) && *height == static_cast<UINT>(want.height))) {
        return false;
    }
    *width = static_cast<UINT>(want.width);
    *height = static_cast<UINT>(want.height);
    return true;
}

void NoteSwapchain(const char* how, UINT gameWidth, UINT gameHeight, UINT askedWidth, UINT askedHeight, UINT madeWidth,
                   UINT madeHeight) {
    if (!Enabled()) return;
    const res::Size want = SwapchainSize(g_targets);
    const bool reached = madeWidth == static_cast<UINT>(want.width) && madeHeight == static_cast<UINT>(want.height);
    Log("render size: %s: the game asked %ux%u, DXGI was asked %ux%u, made %ux%u (%s %dx%d)", how, gameWidth,
        gameHeight, askedWidth, askedHeight, madeWidth, madeHeight, reached ? "the size we want," : "NOT the size we want,",
        want.width, want.height);
    Summary("so far");
}

void OnPresent() {
    if (!Enabled() || g_summaryDone.load(std::memory_order_relaxed)) return;
    const uint64_t now = GetTickCount64();
    uint64_t first = g_firstPresentTick.load(std::memory_order_relaxed);
    if (!first) {
        g_firstPresentTick.compare_exchange_strong(first, now);
        return;
    }
    if (now - first < 30000 || g_summaryDone.exchange(true)) return;
    Summary("30 s after the first frame");
}

}  // namespace rv::rendersize
