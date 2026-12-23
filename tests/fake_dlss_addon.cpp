// A stand-in for rubiconvr_dlss.dll (tests/dlss_addon_selftest.cpp), with nothing of NVIDIA's in it. What it does wrong is told by the environment
// variable RV_FAKE_DLSS: "" works, "old" is of another version, "size" gives a table of another size, "start" throws when it is started, "make"
// when a feature is made, "draw" reads through a null pointer while it draws, "load" does so while it is loaded. Never shipped.
#include "upscale/DlssAddon.h"

#include <windows.h>

#include <cstring>

using namespace rv::upscale;
using namespace rv::upscale::dlss;

namespace {
bool Is(const char* how) {
    char v[16]{};
    GetEnvironmentVariableA("RV_FAKE_DLSS", v, sizeof(v));
    return std::strcmp(v, how) == 0;
}
int ReadNull() { return *reinterpret_cast<volatile int*>(static_cast<ULONG_PTR>(24)); }

void(__cdecl* g_line)(const char*) = nullptr;
int g_features = 0, g_calls = 0;

void __cdecl SetLog(void(__cdecl* line)(const char*)) { g_line = line; }
void __cdecl Ask(IDXGIAdapter*, const AddonPlace* place, AddonRequirements* out) {
    ++g_calls;
    out->result = place && place->dll && *place->dll ? kNgxSuccess : kNgxFail;
    out->support = 0;
    strcpy_s(out->leastSystem, "10.0.10240");
}
uint32_t __cdecl Start(ID3D12Device*, const AddonPlace*) {
    ++g_calls;
    if (Is("start")) throw 1;
    if (g_line) g_line("a line with C:\\Users\\Jane Doe\\AppData\\Local\\RubiconVR\\ngx\\x.log in it");
    return kNgxSuccess;
}
void __cdecl Look(Capabilities* out) {
    ++g_calls;
    *out = {};
    out->result = kNgxSuccess;
    out->available = true;
}
void __cdecl Sizes(Size out, uint32_t, Range* r) {
    ++g_calls;
    *r = {};
    r->result = kNgxSuccess;
    r->best = r->least = {out.w / 2, out.h / 2};
    r->most = out;
}
uint32_t __cdecl Create(ID3D12GraphicsCommandList*, const Feature*, void** handle) {
    ++g_calls;
    if (Is("make")) throw 1;
    *handle = reinterpret_cast<void*>(static_cast<ULONG_PTR>(0x100 + ++g_features));
    return kNgxSuccess;
}
uint32_t __cdecl Evaluate(ID3D12GraphicsCommandList*, void* handle, const Frame* f) {
    ++g_calls;
    if (Is("draw")) return static_cast<uint32_t>(ReadNull());
    return handle && f->color && f->render.w ? kNgxSuccess : kNgxInvalidParameter;
}
uint32_t __cdecl Release(void*) {
    ++g_calls;
    --g_features;
    return kNgxSuccess;
}
uint64_t __cdecl Memory() { return 123u << 20; }
void __cdecl Stop(ID3D12Device*) { ++g_calls; }

AddonTable g_table{kAddonVersion, sizeof(AddonTable), &SetLog, &Ask, &Start, &Look, &Sizes, &Create, &Evaluate, &Release, &Memory, &Stop};
}  // namespace

extern "C" __declspec(dllexport) int __cdecl fake_calls() { return g_calls; }
extern "C" __declspec(dllexport) const AddonTable* __cdecl rubiconvr_dlss_table(uint32_t version) {
    if (Is("old") || version != kAddonVersion) return nullptr;
    if (Is("size")) g_table.size = sizeof(AddonTable) - 8;
    return &g_table;
}

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, void*) {
    if (reason == DLL_PROCESS_ATTACH && Is("load")) return ReadNull() != 0;
    return TRUE;
}
