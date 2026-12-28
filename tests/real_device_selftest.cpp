// The device below a wrapper (src/platform/RealDevice.h) and Windows' own copies of a file (src/platform/WindowsModule.h), on Direct3D's
// software device: a wrapper of ours stands in front of it as ReShade's does, and a texture answers with the wrapper.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "platform/RealDevice.h"
#include "platform/WindowsModule.h"

using Microsoft::WRL::ComPtr;
using namespace rv;

namespace {

int g_failed = 0, g_checks = 0;
void Check(bool ok, const char* what) {
    ++g_checks;
    if (ok) return;
    ++g_failed;
    std::printf("FAIL: %s\n", what);
}

constexpr size_t kGetDevice = 7;      // ID3D12DeviceChild::GetDevice
constexpr size_t kCreateFence = 36;   // ID3D12Device::CreateFence
constexpr size_t kSlots = 44;

ULONG References(IUnknown* o) {
    o->AddRef();
    return o->Release();
}

// An object of ours in front of a real one: only the few methods the test needs, everything else would end the test.
struct Wrapper {
    void** vtable;
    IUnknown* inner;
    ID3D12Device* answers;   // what a wrapped texture says its device is
    ULONG refs;
    int fences;
};
HRESULT STDMETHODCALLTYPE WQuery(Wrapper* w, REFIID, void** out) { *out = w; ++w->refs; return S_OK; }
ULONG STDMETHODCALLTYPE WAddRef(Wrapper* w) { return ++w->refs; }
ULONG STDMETHODCALLTYPE WRelease(Wrapper* w) { return --w->refs; }
HRESULT STDMETHODCALLTYPE WFence(Wrapper* w, UINT64 v, D3D12_FENCE_FLAGS f, REFIID id, void** out) {
    ++w->fences;
    return static_cast<ID3D12Device*>(w->inner)->CreateFence(v, f, id, out);   // not wrapped, as in ReShade
}
HRESULT STDMETHODCALLTYPE WNoFence(Wrapper*, UINT64, D3D12_FENCE_FLAGS, REFIID, void**) { return E_FAIL; }
HRESULT STDMETHODCALLTYPE WGetDevice(Wrapper* w, REFIID, void** out) {
    if (!w->answers) return E_NOINTERFACE;
    w->answers->AddRef();
    *out = w->answers;
    return S_OK;
}
void* g_deviceTable[kSlots]{};
void* g_childTable[kSlots]{};
void* g_brokenTable[kSlots]{};
void Tables() {
    for (void** t : {g_deviceTable, g_childTable, g_brokenTable}) {
        t[0] = reinterpret_cast<void*>(&WQuery);
        t[1] = reinterpret_cast<void*>(&WAddRef);
        t[2] = reinterpret_cast<void*>(&WRelease);
    }
    g_deviceTable[kCreateFence] = reinterpret_cast<void*>(&WFence);
    g_brokenTable[kCreateFence] = reinterpret_cast<void*>(&WNoFence);
    g_childTable[kGetDevice] = reinterpret_cast<void*>(&WGetDevice);
}

ComPtr<ID3D12Device> SoftwareDevice() {
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<ID3D12Device> device;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) && SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))))
        D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device));
    return device;
}

void Devices() {
    ComPtr<ID3D12Device> real = SoftwareDevice();
    if (!real) {
        std::printf("no software device: the device checks are skipped\n");
        return;
    }
    // Nothing wraps: the same device, and one reference more for the caller.
    ID3D12Device* below = nullptr;
    Check(realdevice::Below(real.Get(), &below) == S_OK && below == real.Get(), "without a wrapper the same device comes back");
    if (below) below->Release();
    const ULONG settled = References(real.Get());
    for (int i = 0; i < 3; ++i) {
        realdevice::Below(real.Get(), &below);
        Check(below == real.Get(), "and again");
        if (below) below->Release();
    }
    Check(References(real.Get()) == settled, "asking again holds nothing");

    // A wrapper in front of it.
    Wrapper front{g_deviceTable, real.Get(), nullptr, 1, 0};
    auto* wrapped = reinterpret_cast<ID3D12Device*>(&front);
    below = nullptr;
    Check(realdevice::Below(wrapped, &below) == S_OK && below == real.Get(), "the device below a wrapper");
    if (below) below->Release();
    const int fences = front.fences;
    for (int i = 0; i < 5; ++i) {
        realdevice::Below(wrapped, &below);
        if (below) below->Release();
    }
    Check(fences == 1 && front.fences == 1, "found out once, then known");
    Check(realdevice::Below(real.Get(), &below) == S_OK && below == real.Get(), "the real one is known by then too");
    if (below) below->Release();

    // A texture that answers with the wrapper.
    Wrapper texture{g_childTable, nullptr, wrapped, 1, 0};
    auto* child = reinterpret_cast<ID3D12DeviceChild*>(&texture);
    ComPtr<ID3D12Device> device;
    const ULONG before = front.refs;
    Check(SUCCEEDED(realdevice::Of(child, &device)) && device.Get() == real.Get(), "a wrapped texture's real device");
    Check(front.refs == before, "the wrapper gets its reference back");
    texture.answers = nullptr;
    Check(FAILED(realdevice::Of(child, device.ReleaseAndGetAddressOf())) && !device, "no device: a failure, and nothing in the pointer");

    // A real child, through a smart pointer as everywhere in the mod.
    ComPtr<ID3D12Fence> fence;
    real->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    Check(SUCCEEDED(realdevice::Of(fence, &device)) && device.Get() == real.Get(), "a real child");

    // What cannot be found out stays as it is given.
    Wrapper broken{g_brokenTable, real.Get(), nullptr, 1, 0};
    auto* odd = reinterpret_cast<ID3D12Device*>(&broken);
    Check(realdevice::Below(odd, &below) == S_OK && below == odd && broken.refs == 2, "a device that makes no fence comes back itself");
    Check(realdevice::Below(nullptr, &below) == E_INVALIDARG && !below, "no device");
    Check(realdevice::Below(real.Get(), nullptr) == E_POINTER, "no place for the answer");
    Check(realdevice::Of(static_cast<ID3D12DeviceChild*>(nullptr), &below) == E_INVALIDARG, "no child");
}

void Modules() {
    const HMODULE dxgi = winmodule::Load(L"dxgi.dll");
    Check(dxgi != nullptr, "Windows' dxgi.dll");
    Check(winmodule::FromWindows(reinterpret_cast<const void*>(GetProcAddress(dxgi, "CreateDXGIFactory2"))), "its code comes from Windows' folder");
    Check(!winmodule::FromWindows(reinterpret_cast<const void*>(&Modules)), "ours does not");
    int local = 0;
    Check(!winmodule::FromWindows(&local) && !winmodule::FromWindows(nullptr), "nor what is in no module");
    Check(winmodule::Load(L"no-such-file-of-windows.dll") == nullptr, "a file Windows has not");

    // A file of the same name that is loaded already must not be taken for it: any DLL of ours called version.dll stands in for ReShade.
    wchar_t folder[MAX_PATH]{}, copy[MAX_PATH]{}, from[MAX_PATH]{};
    GetTempPathW(MAX_PATH, folder);
    swprintf_s(copy, L"%lsrv-real-device-%lu", folder, GetCurrentProcessId());
    CreateDirectoryW(copy, nullptr);
    wcscat_s(copy, L"\\version.dll");
    GetSystemDirectoryW(from, MAX_PATH);
    wcscat_s(from, L"\\version.dll");
    if (!GetModuleHandleW(L"version.dll") && CopyFileW(from, copy, FALSE)) {
        const HMODULE theirs = LoadLibraryExW(copy, nullptr, 0);
        const HMODULE ours = winmodule::Load(L"version.dll");
        Check(theirs && ours && theirs != ours, "Windows' file although one of the same name is loaded");
        if (theirs && ours) {
            Check(!winmodule::FromWindows(reinterpret_cast<const void*>(theirs)) && winmodule::FromWindows(reinterpret_cast<const void*>(ours)), "and the two are told apart");
        }
        if (theirs) FreeLibrary(theirs);
        DeleteFileW(copy);
    } else {
        std::printf("version.dll is loaded already: the check of two files with one name is skipped\n");
    }
    *wcsrchr(copy, L'\\') = L'\0';
    RemoveDirectoryW(copy);
}

}  // namespace

int main() {
    Tables();
    Devices();
    Modules();
    std::printf("real_device_selftest: %d checks, %d failure(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
