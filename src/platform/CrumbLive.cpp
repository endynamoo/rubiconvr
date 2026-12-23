// The breadcrumb at work in the mod (platform/CrumbLive.h).
#include "platform/CrumbLive.h"

#include <windows.h>

#include <d3d12.h>

#include <cstdio>

#include "common/Crumb.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "director/Director.h"
#include "render/FrameRing.h"
#include "render/PresentHook.h"

namespace rv::crumb {
namespace {

constexpr uint64_t kQuietMs = 2000;  // no frame for this long: a line in the log

const char* Why(HRESULT r) {
    switch (static_cast<uint32_t>(r)) {
        case 0x887A0005: return "DEVICE_REMOVED";
        case 0x887A0006: return "DEVICE_HUNG";
        case 0x887A0007: return "DEVICE_RESET";
        case 0x887A0020: return "DRIVER_INTERNAL_ERROR";
        default: return "?";
    }
}

DWORD WINAPI WatchThread(void*) {
    const exiting::ThreadScope scope("breadcrumb");
    uint64_t saidFor = 0;  // the last frame's tick when the quiet was logged
    bool lost = false;
    while (!exiting::Leaving()) {
        Sleep(500);
        if (HWND w = presenthook::Window()) Window(reinterpret_cast<uint64_t>(w));
        if (!exiting::Quiet()) CloseRefused();  // the game went on after all
        const uint64_t frameAt = Here().frameAt.load(std::memory_order_relaxed), now = GetTickCount64();
        if (!frameAt || exiting::Quiet() || now < frameAt + kQuietMs) {
            if (saidFor && frameAt != saidFor && now < frameAt + kQuietMs) {
                Log("crumb: frames come again");
                saidFor = 0;
            }
            continue;
        }
        ID3D12Device* device = presenthook::Device();
        const HRESULT why = device ? device->GetDeviceRemovedReason() : S_OK;
        if (FAILED(why) && !lost) {
            lost = true;
            DeviceLost(static_cast<uint32_t>(why));
            Log("crumb: the GRAPHICS CARD GAVE UP: 0x%08X, %s", static_cast<unsigned>(why), Why(why));
            LogFlush();
        }
        if (saidFor == frameAt) continue;
        saidFor = frameAt;
        const uint32_t place = Here().place.load(std::memory_order_relaxed);
        const uint32_t scene = Here().scene.load(std::memory_order_relaxed);
        const uint32_t stage = Here().xrStage.load(std::memory_order_relaxed);
        Log("crumb: NO FRAME from the game for %llu ms: it stands in %s; the right eye's thread %s; the headset's thread in %s; the "
            "game was in %s; the graphics card %s",
            static_cast<unsigned long long>(now - frameAt), PlaceName(place),
            Here().eyeBusy.load(std::memory_order_relaxed) ? "at work" : "waiting",
            framering::StageName(static_cast<framering::Stage>(stage)), director::StateName(static_cast<director::State>(scene)),
            FAILED(why) ? "gave up" : "answers");
        LogFlush();
    }
    return 0;
}

}  // namespace

void Attach() {
    const DWORD pid = GetCurrentProcessId();
    wchar_t name[64];
    swprintf_s(name, L"Local\\RubiconVR_crumb_%lu", pid);
    HANDLE section = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, name);
    if (!section) {
        Log("crumb: no watcher outside (error %lu): how this run ends is only in this log", GetLastError());
        return;
    }
    auto* box = static_cast<Box*>(MapViewOfFile(section, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(Box)));
    const DWORD error = GetLastError();
    CloseHandle(section);  // the view keeps it
    if (!box) {
        Log("crumb: the watcher's memory could not be opened (error %lu)", error);
        return;
    }
    Use(box, pid);
    Log("crumb: the launcher watches this run from outside");
}

void FrameNow() {
    static const int64_t perSecond = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f.QuadPart ? f.QuadPart : 1;
    }();
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    const int64_t us = t.QuadPart / perSecond * 1000000 + t.QuadPart % perSecond * 1000000 / perSecond;
    Frame(GetTickCount64(), static_cast<uint64_t>(us));
}

void StartWatch() {
    if (HANDLE t = CreateThread(nullptr, 64 * 1024, WatchThread, nullptr, 0, nullptr)) CloseHandle(t);
}

}  // namespace rv::crumb
