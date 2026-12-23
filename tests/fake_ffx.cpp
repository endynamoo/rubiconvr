// A stand-in for AMD's FidelityFX API DLL (tests/checked_dll_selftest.cpp): it answers "done", throws an int as AMD's does when Direct3D refuses it
// something, or reads through a null pointer. Unsigned, and nobody's. Never shipped.
#include <ffx_api/ffx_api.h>

#include <windows.h>

namespace {
int g_how = 0, g_calls = 0;

ffxReturnCode_t Answer() {
    ++g_calls;
    if (g_how == 1) throw 1;
    if (g_how == 2) return static_cast<ffxReturnCode_t>(*reinterpret_cast<volatile int*>(static_cast<ULONG_PTR>(8)));
    return FFX_API_RETURN_OK;
}
}  // namespace

extern "C" {
__declspec(dllexport) void fake_how(int how) { g_how = how; }
__declspec(dllexport) int fake_calls() { return g_calls; }
__declspec(dllexport) ffxReturnCode_t ffxCreateContext(ffxContext* context, ffxCreateContextDescHeader*, const ffxAllocationCallbacks*) {
    const ffxReturnCode_t r = Answer();
    *context = &g_how;
    return r;
}
__declspec(dllexport) ffxReturnCode_t ffxDestroyContext(ffxContext*, const ffxAllocationCallbacks*) { return Answer(); }
__declspec(dllexport) ffxReturnCode_t ffxConfigure(ffxContext*, const ffxConfigureDescHeader*) { return Answer(); }
__declspec(dllexport) ffxReturnCode_t ffxQuery(ffxContext*, ffxQueryDescHeader*) { return Answer(); }
__declspec(dllexport) ffxReturnCode_t ffxDispatch(ffxContext*, const ffxDispatchDescHeader*) { return Answer(); }
}
