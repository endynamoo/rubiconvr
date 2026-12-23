// The spectator view at work (src/spectator/Spectator.cpp, docs/VR-UI.md 8): Presents as render/PresentHook.cpp and render/NsReplay.cpp make them,
// headset frames as xr/XrScreen.cpp tells of them, on Windows' software device with Direct3D's debug layer. Both eyes' pictures are plain colours
// that say which frame they are of, so a look at the window says what it shows:
// off; on; the display's image of the same frame; the other eye; a picture the camera guard keeps back; the pause menu; menus on their screen and
// straight in the window; the headset off; another size and another queue; off again, and everything freed. Run:
//   build\bin\spectator_live_selftest.exe
#include "gpu_bench.h"

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

#include "render/CamWrite.h"
#include "render/ListMirror.h"
#include "spectator/Spectator.h"
#include "ui/HudCurve.h"
#include "ui/UiSplit.h"
#include "xr/GameEyeSource.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using namespace rv;
using bench::ComPtr;

// ---- What the rest of the mod answers ---------------------------------------------------------------------------------
namespace {
SRWLOCK g_logLock = SRWLOCK_INIT;
std::vector<std::string> g_log;
uisplit::Image g_ui;       // the display's image of this Present
ui::Config g_uiConfig;
uint64_t g_withheld = 0;   // the game frame the camera guard keeps back
int g_ownLists = 0;
}  // namespace

namespace rv {
void Log(const char* fmt, ...) {
    char line[2048];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    AcquireSRWLockExclusive(&g_logLock);
    g_log.push_back(line);
    ReleaseSRWLockExclusive(&g_logLock);
}
namespace camwrite {
float EyeScale() { return 8.19f; }
}  // namespace camwrite
namespace listmirror {
OwnLists::OwnLists() { ++g_ownLists; }
OwnLists::~OwnLists() { --g_ownLists; }
}  // namespace listmirror
namespace uisplit {
bool FrameImage(Image* out) {
    *out = g_ui;
    return g_ui.texture != nullptr;
}
const ui::Config& Settings() { return g_uiConfig; }
}  // namespace uisplit
namespace stereo::gameeyes {
bool MayShow(aer::Tag* tag) { return !g_withheld || tag->frame != g_withheld; }
}  // namespace stereo::gameeyes
}  // namespace rv

namespace {

int g_failures = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}
bool Logged(const char* words) {
    AcquireSRWLockShared(&g_logLock);
    bool found = false;
    for (const std::string& s : g_log) found = found || s.find(words) != std::string::npos;
    ReleaseSRWLockShared(&g_logLock);
    return found;
}

// The headset's thread: the only one that notes its frames, whatever the Presents do.
SRWLOCK g_layersLock = SRWLOCK_INIT;
spectator::Layers g_layers;
bool g_headset = false;
std::atomic<uint32_t> g_beats{0};
DWORD WINAPI Headset(void*) {
    for (;; Sleep(2)) {
        AcquireSRWLockShared(&g_layersLock);
        spectator::Layers l = g_layers;
        const bool there = g_headset;
        ReleaseSRWLockShared(&g_layersLock);
        l.tickMs = GetTickCount64();
        if (there && spectator::Wanted()) spectator::NoteHeadsetFrame(l);
        g_beats.fetch_add(1);
    }
}

struct Rgb {
    int r = 0, g = 0, b = 0;
    bool Near(const Rgb& o) const { return std::abs(r - o.r) <= 2 && std::abs(g - o.g) <= 2 && std::abs(b - o.b) <= 2; }
    std::string Text() const { return std::to_string(r) + " " + std::to_string(g) + " " + std::to_string(b); }
};
Rgb Right(uint64_t frame) { return {40 + int(frame % 40) * 5, 60, 10}; }
Rgb Left(uint64_t frame) { return {10, 60, 40 + int(frame % 40) * 5}; }
Rgb Menu(uint64_t frame) { return {90, 40 + int(frame % 40) * 5, 90}; }
Rgb Panel(uint64_t frame) { return {5, 200, 40 + int(frame % 40) * 5}; }

struct Game {
    bench::Gpu gpu;
    ComPtr<ID3D12CommandQueue> queue;  // the window's
    ComPtr<ID3D12Resource> window, display;
    uint32_t w = 0, h = 0;
    uint64_t frame = 0;
    int64_t time = 5'000'000'000;
    bool headset = true, eyes = true, draws = true;  // the headset shows something, the eyes; the game draws its scene

    bool Size(uint32_t width, uint32_t height) {
        w = width, h = height;
        window = gpu.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, w, h, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        display = gpu.Texture(DXGI_FORMAT_R8G8B8A8_TYPELESS, w, h, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET);
        return window && display;
    }
    void Fill(ID3D12Resource* r, D3D12_RESOURCE_STATES state, Rgb c) {
        std::vector<uint8_t> px(size_t(w) * h * 4, 255);
        for (size_t i = 0; i < px.size(); i += 4) px[i] = uint8_t(c.r), px[i + 1] = uint8_t(c.g), px[i + 2] = uint8_t(c.b);
        gpu.Upload(r, px.data(), state);
    }
    // The display: an opaque box at its lower left, else nothing.
    void FillDisplay(Rgb c) {
        std::vector<uint8_t> px(size_t(w) * h * 4, 0);
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x) {
                uint8_t* p = &px[(size_t(y) * w + x) * 4];
                const bool box = x < w / 4 && y > h * 4 / 5;
                p[3] = box ? 0 : 255;
                if (box) p[0] = uint8_t(c.r), p[1] = uint8_t(c.g), p[2] = uint8_t(c.b);
            }
        gpu.Upload(display.Get(), px.data(), D3D12_RESOURCE_STATE_RENDER_TARGET);
    }

    // One headset frame and the Present of the picture drawn for it. What the window then shows.
    std::vector<uint8_t> Present() {
        ++frame;
        time += 13'888'889;
        spectator::Layers l;
        l.tickMs = GetTickCount64();
        l.head.frameId = 1000 + frame;
        l.head.displayTime = time;
        for (int e = 0; e < 2; ++e) {
            l.head.eye[e].pose.p.x = e ? 0.03f : -0.03f;
            l.head.eye[e].fov = {(e ? -40 : -54) * spectator::kRad, (e ? 54 : 40) * spectator::kRad, 44 * spectator::kRad, -55 * spectator::kRad};
        }
        l.eyes = eyes;
        l.hud = eyes;
        l.place.shown = l.place.curved = 1;
        l.place.radiusM = 1.4f, l.place.angleDeg = 60, l.place.heightM = 0.82f;
        l.screen.curved = true;
        l.screen.radiusM = 2.5f, l.screen.angleRad = 1.09f, l.screen.heightM = 1.54f;
        // The headset's thread has it now, and says it again and again as long as it shows something.
        AcquireSRWLockExclusive(&g_layersLock);
        g_layers = l;
        g_headset = headset;
        ReleaseSRWLockExclusive(&g_layersLock);
        const uint32_t beat = g_beats.load();
        while (g_beats.load() - beat < 2) Sleep(1);

        g_ui = {};
        if (eyes) {
            FillDisplay(Panel(frame));
            g_ui.texture = display.Get();
            g_ui.width = w, g_ui.height = h;
            g_ui.format = DXGI_FORMAT_R8G8B8A8_UNORM;
        }
        spectator::FrameBegins(queue.Get());
        uint64_t guard = 0;
        if (eyes && draws) {
            stereo::aer::Tag tag;
            tag.status = stereo::aer::TagStatus::Ok;
            tag.frame = guard = frame;
            tag.headFrame = 1000 + frame;
            tag.native = true;
            for (int e = 0; e < 2; ++e) {
                tag.eye = e;
                tag.view = {l.head.eye[e].pose, {-57.93f * spectator::kRad, 57.93f * spectator::kRad, 41.93f * spectator::kRad, -41.93f * spectator::kRad}};
                Fill(window.Get(), D3D12_RESOURCE_STATE_PRESENT, e ? Right(frame) : Left(frame));
                spectator::TakeEye(window.Get(), queue.Get(), tag);
                Settle();
            }
        } else {
            Fill(window.Get(), D3D12_RESOURCE_STATE_PRESENT, Menu(frame));
        }
        spectator::OnPresent(window.Get(), queue.Get(), guard);
        Settle();
        return gpu.Read(window.Get(), D3D12_RESOURCE_STATE_PRESENT);
    }
    // The bench's own list runs on another queue: the game's finishes first.
    void Settle() {
        queue->Signal(gate.Get(), ++gateValue);
        if (gate->GetCompletedValue() < gateValue) {
            gate->SetEventOnCompletion(gateValue, gpu.event);
            WaitForSingleObject(gpu.event, 60000);
        }
    }
    ComPtr<ID3D12Fence> gate;
    uint64_t gateValue = 0;

    Rgb At(const std::vector<uint8_t>& px, double u, double v) const {
        if (px.empty()) return {-1, -1, -1};
        const uint8_t* p = &px[(size_t(v * h) * w + size_t(u * w)) * 4];
        return {p[0], p[1], p[2]};
    }
};

std::wstring g_folder;
void Words(const std::string& text) {
    HANDLE f = CreateFileW((g_folder + spectator::kFile).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD n = 0;
    WriteFile(f, text.data(), static_cast<DWORD>(text.size()), &n, nullptr);
    CloseHandle(f);
}
// Presents until `done`, some seconds at most.
template <class F>
bool Until(Game& g, F&& done, int ms = 90000) {  // a busy PC: it once took 7 s to make a pipeline
    const ULONGLONG t0 = GetTickCount64();
    while (GetTickCount64() - t0 < ULONGLONG(ms)) {
        if (done(g.Present())) return true;
        Sleep(5);
    }
    return false;
}

// The display's box in the window: 24 degrees left of the middle and 14 under it on its cylinder.
constexpr double kBoxU = 0.5 - 0.5 * 0.445, kBoxV = 0.5 + 0.5 * 0.27 / 0.5625;

void Run() {
    Game g;
    if (!g.gpu.Open(true, true)) {
        std::printf("SKIP: no software device\n");
        return;
    }
    D3D12_COMMAND_QUEUE_DESC qd{};
    g.gpu.device->CreateCommandQueue(&qd, IID_PPV_ARGS(&g.queue));
    g.gpu.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g.gate));
    if (!g.Size(320, 180)) return Check(false, "a window");
    Words("off\n");
    CloseHandle(CreateThread(nullptr, 0, Headset, nullptr, 0, nullptr));
    spectator::Start();
    Sleep(400);
    std::vector<uint8_t> px = g.Present();
    Check(!spectator::Wanted() && g.At(px, 0.5, 0.5).Near(Right(g.frame)) && g.At(px, kBoxU, kBoxV).Near(Right(g.frame)), "off: the window is the game's own");

    Words("on\nedges off\n");
    const auto theDisplay = [&](const std::vector<uint8_t>& p) { return g.At(p, kBoxU, kBoxV).Near(Panel(g.frame - 1)); };
    Check(Until(g, theDisplay), "on: after a moment the window has the display");
    px = g.Present();
    Check(g.At(px, 0.5, 0.5).Near(Right(g.frame - 1)) && g.At(px, 0.01, 0.01).Near(Right(g.frame - 1)) && g.At(px, 0.99, 0.99).Near(Right(g.frame - 1)),
          "... over the right eye's picture of the Present before, to the window's corners: " + g.At(px, 0.5, 0.5).Text());
    Check(g.At(px, kBoxU, kBoxV).Near(Panel(g.frame - 1)), "... the display of that same frame: " + g.At(px, kBoxU, kBoxV).Text());
    Check(Logged("the window shows what the right eye sees: 90.0 x 58.7"), "the log says so");

    g_withheld = g.frame + 1;
    g.Present();
    px = g.Present();
    Check(g.At(px, 0.5, 0.5).Near(Right(g.frame - 2)) && g.At(px, kBoxU, kBoxV).Near(Panel(g.frame - 2)), "a picture kept back from the headset never shows: the one before stays, with its display");
    px = g.Present();
    Check(g.At(px, 0.5, 0.5).Near(Right(g.frame - 1)), "... and the next one comes");
    g_withheld = 0;

    // The pause menu: the game draws no scene, the display (the menu) goes on.
    g.draws = false;
    const uint64_t last = g.frame;
    bool stands = true;
    for (int i = 0; i < 12; ++i, Sleep(20)) {
        px = g.Present();
        if (i) stands = stands && g.At(px, 0.5, 0.5).Near(Right(last)) && g.At(px, kBoxU, kBoxV).Near(Panel(g.frame - 1));
    }
    Check(stands, "a pause: the last picture stands and the menu on the panel goes on");
    // It comes up on the menus' screen for a moment, as the split starts late, then on the panel.
    g.eyes = false;
    g.Present(), g.Present();
    g.eyes = true;
    px = g.Present();
    px = g.Present();
    Check(g.At(px, 0.5, 0.5).Near(Right(last)), "the screen in between does not wipe the eye's last picture");
    g.draws = true;
    g.Present();
    px = g.Present();
    Check(g.At(px, 0.5, 0.5).Near(Right(g.frame - 1)), "play goes on");

    Words("on\nedges off\nleft\n");
    Check(Until(g, [&](const auto& p) { return g.At(p, 0.5, 0.5).Near(Left(g.frame - 1)); }), "left: the left eye's");
    Words("on\nhud off\n");
    Check(Until(g, [&](const auto& p) { return g.At(p, kBoxU, kBoxV).Near(Right(g.frame - 1)); }), "hud off, and the edges smoothed: the picture alone");

    g.eyes = false;
    g.Present(), g.Present();
    px = g.Present();
    Check(g.At(px, 0.5, 0.5).Near(Menu(g.frame - 1)) && g.At(px, 0.02, 0.5).Near({0, 0, 0}) && g.At(px, 0.5, 0.05).Near({0, 0, 0}), "a menu: on its screen, the dark round it: " + g.At(px, 0.5, 0.5).Text());
    Words("on\nmenus window\n");
    Check(Until(g, [&](const auto& p) { return g.At(p, 0.02, 0.5).Near(Menu(g.frame)); }), "menus window: the game's own picture");
    Words("on\n");
    Check(Until(g, [&](const auto& p) { return g.At(p, 0.02, 0.5).Near({0, 0, 0}); }), "... and back on the screen");

    g.headset = false;
    Check(Until(g, [&](const auto& p) { return g.At(p, 0.02, 0.5).Near(Menu(g.frame)) && Logged("the headset shows nothing"); }), "the headset is taken off: the game's own picture");
    g.headset = g.eyes = true;
    Check(Until(g, theDisplay), "and put on again");

    Check(spectator::Drain(500), "the game changes its window's size: our lists are done");
    g.Size(480, 200);
    px = g.Present();
    Check(g.At(px, 0.5, 0.5).Near(Right(g.frame)), "another size: the game's own picture until we are ready");
    Check(Until(g, [&](const auto& p) { return g.At(p, 0.5, 0.5).Near(Right(g.frame - 1)); }), "... then ours");
    ComPtr<ID3D12CommandQueue> old = g.queue;
    g.gpu.device->CreateCommandQueue(&qd, IID_PPV_ARGS(g.queue.ReleaseAndGetAddressOf()));
    g.Present();
    Check(Until(g, [&](const auto& p) { return g.At(p, 0.5, 0.5).Near(Right(g.frame - 1)); }), "another queue: the same");

    Words("off\n");
    Check(Until(g, [&](const auto& p) { return g.At(p, 0.5, 0.5).Near(Right(g.frame)) && Logged("its textures are freed"); }), "off: the game's own picture, and everything is freed");
    Check(g_ownLists == 0 && g.gpu.Errors() == 0, "Direct3D's debug layer has nothing to say");
}

}  // namespace

int main() {
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    g_folder = exe;
    g_folder.resize(g_folder.find_last_of(L"\\/") + 1);
    SetEnvironmentVariableW(L"LOCALAPPDATA", (g_folder + L"no-such-folder").c_str());  // not this PC's launcher.ini
    Run();
    DeleteFileW((g_folder + spectator::kFile).c_str());
    if (g_failures)
        for (const std::string& s : g_log) std::printf("      log: %s\n", s.c_str());
    std::printf("spectator_live_selftest: %d failure(s)\n", g_failures);
    std::fflush(stdout);
    ExitProcess(g_failures ? 1 : 0);  // the view's own thread still looks at its file
}
