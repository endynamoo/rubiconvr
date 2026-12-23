// Somebody else's DLL beside the mod (src/upscale/CheckedDll.h, FfxLoader.h, EyeUpscaler.h, src/common/Guarded.h, NoPaths.h): whose file it is, that
// nobody swaps it between the look and the load, that it is ours and not one of the same name, that a throw or a crash inside it ends in a code
// and not in the end of the game, and that no folder gets into the log. With a stand-in (tests/fake_ffx.cpp) for AMD's file; the real one is
// made to throw by fsr_dispatch_selftest. Needs no graphics card (WARP). Run: build\bin\checked_dll_selftest.exe
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

#include "common/Guarded.h"
#include "common/NoPaths.h"
#include "upscale/CheckedDll.h"
#include "upscale/EyeUpscaler.h"
#include "upscale/FfxLoader.h"
#include "upscale/StereoUpscaleMath.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using namespace rv;
using namespace rv::upscale;
using Microsoft::WRL::ComPtr;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
std::vector<std::string> g_log;
}  // namespace
namespace rv {
void Log(const char* fmt, ...) {
    char line[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    g_log.push_back(line);
}
}  // namespace rv

namespace {
bool Logged(const char* words) {
    for (const std::string& l : g_log)
        if (l.find(words) != std::string::npos) return true;
    return false;
}
bool Has(const std::string& s, const char* words) { return s.find(words) != std::string::npos; }

std::wstring g_dir;
std::wstring Folder(const wchar_t* name) {
    const std::wstring d = g_dir + L"\\" + name;
    CreateDirectoryW(d.c_str(), nullptr);
    return d;
}
bool Put(const std::wstring& from, const std::wstring& to) { return CopyFileW(from.c_str(), to.c_str(), TRUE) != 0; }

__declspec(noinline) int ReadNull() { return *reinterpret_cast<volatile int*>(static_cast<ULONG_PTR>(16)); }
struct Cleans {
    int* n;
    ~Cleans() { ++*n; }
};
}  // namespace

int main() {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    g_dir = std::wstring(temp) + L"rubiconvr_checked_dll_" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(g_dir.c_str(), nullptr);
    const std::wstring fake = OwnModuleDir() + L"\\fakes\\fake_ffx.dll";

    // --- No folder in the log ---
    Check(NoPaths("load C:\\Users\\Jane Doe\\AppData\\Local\\RubiconVR\\ngx\\nvngx_dlss.dll failed") == "load ...\\nvngx_dlss.dll failed", "a path keeps its last part");
    Check(NoPaths("\"D:/Games/Jane/x.dll\", then \\\\nas\\jane\\y.dll: no") == "\"...\\x.dll\", then ...\\y.dll: no", "both slashes, quotes, a share");
    Check(NoPaths("0xBAD00001 at 12:30, https://example.org/a and a/b") == "0xBAD00001 at 12:30, https://example.org/a and a/b", "other text stays");
    Check(NoPaths("C:\\") == "...\\" && NoPaths("").empty() && NoPaths("C:") == "C:", "the ends of a line");

    // --- A call that throws or crashes ---
    int cleaned = 0;
    DWORD code = 0;
    Check(Guarded([] {}, &code) == Threw::No && code == 0, "a call that returns");
    Check(Guarded([&] { Cleans c{&cleaned}; throw 1; }, &code) == Threw::Exception && code == 0xE06D7363 && cleaned == 1, "an int thrown, as AMD's file does: caught, its frame cleaned up");
    Check(Guarded([] { ReadNull(); }, &code) == Threw::Fault && code == EXCEPTION_ACCESS_VIOLATION, "a null pointer read: caught");
    Check(Guarded([] { OutputDebugStringA("checked_dll_selftest\n"); }) == Threw::No, "a line for a debugger goes on its way");

    // --- Whose file ---
    const std::wstring a = Folder(L"a"), b = Folder(L"b");
    if (!Put(fake, a + L"\\amd_fidelityfx_dx12.dll") || !Put(fake, b + L"\\amd_fidelityfx_dx12.dll")) {
        std::printf("FAIL: tests/fake_ffx.cpp's DLL is not at fakes\\fake_ffx.dll beside this program\n");
        return 1;
    }
    {
        CheckedDll d;
        DllRule rule;
        rule.signers = {"Advanced Micro Devices"};
        rule.sha256 = kFfxSha256;
        Check(!d.Check(a, L"nothing.dll", rule) && d.Why() == "nothing.dll is not beside the mod" && !d.Held(), "a file that is not there");
        Check(!d.Check(a, kFfxDllName, rule) && Has(d.Why(), "is not from Advanced Micro Devices, it has no signature") && !d.Held() && !d.Load(false) && !d.Module(),
              "an unsigned one under AMD's name: not loaded");
        const std::string hash = d.Info().sha256;
        Check(hash.size() == 64 && hash != kFfxSha256, "... its hash was looked at");
        rule.sha256 = hash;
        Check(d.Check(a, kFfxDllName, rule) && d.Held(), "the very file whose hash is known: taken without a signature");
        // While it is held nobody can put another one there.
        const std::wstring path = a + L"\\amd_fidelityfx_dx12.dll";
        HANDLE w = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        Check(w == INVALID_HANDLE_VALUE && !DeleteFileW(path.c_str()) && !MoveFileW(path.c_str(), (path + L".old").c_str()) &&
                  !MoveFileW(a.c_str(), (a + L"2").c_str()),
              "between the look and the load it cannot be written, deleted or renamed, nor its folder");
        // Another mod's file of the same name is in the process first.
        const HMODULE other = LoadLibraryW((b + L"\\amd_fidelityfx_dx12.dll").c_str());
        Check(other && !d.IsThis(other), "one of the same name from another folder is not it");
        Check(d.Load(false) && d.Module() && d.Module() != other, "... and is not what we get");
        Check(!d.Held() && d.Module(), "loaded: let go of");
        d.Free();
        FreeLibrary(other);
        // A valid signature, and whose.
        wchar_t system[MAX_PATH]{};
        GetSystemDirectoryW(system, MAX_PATH);
        DllRule windows;
        windows.signers = {"Microsoft Windows"};
        const bool ms = d.Check(system, L"ntdll.dll", windows);
        std::printf("      ntdll.dll: %s, signer \"%s\"\n", ms ? "trusted" : d.Why().c_str(), d.Info().signer.c_str());
        if (ms) {
            rule.sha256 = kFfxSha256;
            Check(!d.Check(system, L"ntdll.dll", rule) && Has(d.Why(), "is signed by Microsoft Windows, not by Advanced Micro Devices"), "a valid signature of somebody else: not taken");
            windows.signers = {"Microsoft"};
            Check(!d.Check(system, L"ntdll.dll", windows), "part of a name is not the name");
        }
    }

    // --- AMD's file through the loader ---
    {
        FfxLoader ffx;
        Check(!ffx.Load(a) && !ffx.Loaded() && Has(ffx.Failure(), "it has no signature"), "the default file must be AMD's");
        Check(ffx.Load(a, kFfxDllName, true) && ffx.Loaded() && !*ffx.Failure() && Logged("not AMD's, taken because the file names it"), "the player named it: taken, and the log says what it is");
        const HMODULE m = GetModuleHandleW((a + L"\\amd_fidelityfx_dx12.dll").c_str());
        const auto how = reinterpret_cast<void (*)(int)>(GetProcAddress(m, "fake_how"));
        const auto calls = reinterpret_cast<int (*)()>(GetProcAddress(m, "fake_calls"));
        ffxContext c = nullptr;
        Check(ffx.CreateContext(&c, nullptr) == 0 && c && ffx.Dispatch(&c, nullptr) == 0, "it answers");
        how(1);
        Check(ffx.CreateContext(&c, nullptr) == kFfxThrew && ffx.Dispatch(&c, nullptr) == kFfxThrew && ffx.Query(&c, nullptr) == kFfxThrew &&
                  ffx.Configure(&c, nullptr) == kFfxThrew && ffx.DestroyContext(&c) == kFfxThrew,
              "it throws an int from each of its five functions: a code");
        how(0);
        Check(ffx.Dispatch(&c, nullptr) == 0, "... and may be asked again");

        // The upscaler round it, on a device that can be taken away.
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter> warp;
        ComPtr<ID3D12Device> device;
        if (SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))) && SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))) &&
            SUCCEEDED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) {
            EyeUpscalerConfig k;
            k.eye = {256, 256};
            k.maxRender = {128, 128};
            k.shape = FinishedFrameShape(false);
            EyeUpscaler up(ffx);
            how(1);
            Check(!up.Create(device.Get(), k) && !up.Ready() && Logged("it threw an exception"), "a context that throws while it is made: none, and one line");
            how(0);
            Check(up.Create(device.Get(), k), "made when it does not");
            const auto texture = [&](uint32_t w, uint32_t h, DXGI_FORMAT f, D3D12_RESOURCE_FLAGS flags, UINT samples) {
                D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
                D3D12_RESOURCE_DESC d{};
                d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                d.Width = w;
                d.Height = h;
                d.DepthOrArraySize = d.MipLevels = 1;
                d.Format = f;
                d.SampleDesc = {samples, 0};
                d.Flags = flags;
                ComPtr<ID3D12Resource> t;
                device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&t));
                return t;
            };
            ComPtr<ID3D12CommandAllocator> alloc;
            ComPtr<ID3D12GraphicsCommandList> list;
            device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
            device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&list));
            const auto colour = texture(128, 128, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, 1),
                       four = texture(128, 128, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, 4),
                       depth = texture(128, 128, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_NONE, 1), tiny = texture(64, 64, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_NONE, 1),
                       mv = texture(128, 128, DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_FLAG_NONE, 1),
                       out = texture(256, 256, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, 1);
            EyeInputs in;
            in.list = list.Get();
            in.color = colour.Get();
            in.depth = depth.Get();
            in.motionVectors = mv.Get();
            in.output = out.Get();
            in.render = {128, 128};
            Check(colour && four && depth && mv && out && up.Dispatch(0, in) == 0, "good textures: drawn");
            int before = calls();
            in.color = four.Get();
            Check(up.Dispatch(0, in) == kFfxBadTexture && calls() == before, "a multisampled one: AMD's file is not even asked");
            in.color = colour.Get();
            in.depth = tiny.Get();
            Check(up.Dispatch(0, in) == kFfxBadTexture && calls() == before, "one smaller than what is to be read: the same");
            in.depth = depth.Get();
            in.output = colour.Get();
            Check(up.Dispatch(0, in) == kFfxBadTexture && calls() == before, "an output that is too small and cannot be written: the same");
            in.output = out.Get();
            EyeUpscalerConfig wide = k;
            wide.eye = {16385, 256};
            EyeUpscaler big(ffx);
            Check(!big.Create(device.Get(), wide) && calls() == before, "wider than 16384: no context asked for");
            how(1);
            Check(up.Dispatch(0, in) == kFfxThrew && !up.Ready(), "a dispatch that throws: a code, and these contexts are done with");
            how(0);
            Check(up.Create(device.Get(), k) && up.Dispatch(0, in) == 0, "... new ones work");
            ComPtr<ID3D12Device5> five;
            if (SUCCEEDED(device.As(&five))) {
                five->RemoveDevice();
                before = calls();
                Check(FAILED(device->GetDeviceRemovedReason()) && up.Dispatch(0, in) == kFfxNoDevice && calls() == before, "the device is gone (a driver that began anew): not asked to draw");
                EyeUpscaler again(ffx);
                Check(!again.Create(device.Get(), k) && calls() == before, "... nor to make anything");
            }
            how(2);
            up.Destroy();
            before = calls();
            Check(ffx.Dispatch(&c, nullptr) == kFfxFaulted && calls() == before, "it crashed once: never called again");
        } else {
            std::printf("SKIP: no WARP device\n");
        }
        ffx.Unload();
    }
    for (const std::string& l : g_log)
        if (Has(l, ":\\") || Has(l, "rubiconvr_checked_dll_")) Check(false, ("a folder in the log: " + l).c_str());
    Check(!g_log.empty(), "no folder in any line of the log");
    for (const std::string& l : g_log) std::printf("      log: %s\n", l.c_str());

    for (const std::wstring& d : {a, b}) {
        DeleteFileW((d + L"\\amd_fidelityfx_dx12.dll").c_str());
        RemoveDirectoryW(d.c_str());
    }
    RemoveDirectoryW(g_dir.c_str());
    std::printf(g_failures ? "FAILED (%d failure(s))\n" : "all ok\n", g_failures);
    return g_failures ? 1 : 0;
}
