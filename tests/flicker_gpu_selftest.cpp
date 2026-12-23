// The flicker meter on a GPU (src/flicker/FlickerGpu.h, FlickerMeter.h), on WARP (Windows' software D3D12 device):
// - an eye image shrunk to 80 x 80 cells keeps its colours (read through an _SRGB view and stored as shown), each part
//   where it was; the timestamps come back; without a free place a pair is refused, never waited for; three pairs at a
//   quarter size can be fetched for a picture;
// - the whole meter as the headset's thread drives it, three lists in flight: a switch file in a folder of its own,
//   120 pairs of which one has a wrong right eye: the log says one flicker, the right eye only, no known cause, and the
//   picture is there; then the file goes and the meter is off;
// - the D3D12 debug layer (when the PC has it) reports no error.
// SKIP (exit 0) without a D3D12 WARP device. Run: build\bin\flicker_gpu_selftest.exe
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "common/Exiting.h"
#include "flicker/FlickerGpu.h"
#include "flicker/FlickerMeter.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

namespace {
std::mutex g_linesMutex;
std::vector<std::string> g_lines;
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
}  // namespace

// The log's stand-in.
namespace rv {
void Log(_Printf_format_string_ const char* fmt, ...) {
    char line[2048];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    std::lock_guard lock(g_linesMutex);
    g_lines.emplace_back(line);
    std::printf("      | %s\n", line);
}
}  // namespace rv

using Microsoft::WRL::ComPtr;
using namespace rv::flicker;

namespace {

constexpr uint32_t kEyeW = 672, kEyeH = 720;
constexpr DXGI_FORMAT kShownFormat = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;

bool Logged(const char* text) {
    std::lock_guard lock(g_linesMutex);
    for (const std::string& l : g_lines)
        if (l.find(text) != std::string::npos) return true;
    return false;
}

struct Gpu {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> fence;
    uint64_t value = 0;
    HANDLE event = nullptr;
    ComPtr<ID3D12CommandAllocator> alloc[3];
    ComPtr<ID3D12GraphicsCommandList> list[3];
    uint64_t done[3] = {};
    int next = 0;
    ComPtr<ID3D12Resource> eye[2];  // as a runtime's swapchain images: typeless, in RENDER_TARGET
    ComPtr<ID3D12DescriptorHeap> rtv;
    UINT step = 0;

    uint32_t w = kEyeW, h = kEyeH;

    // `real`: the PC's own graphics card and no debug layer, for the cost.
    bool Open(bool real = false) {
        ComPtr<ID3D12Debug> debug;
        if (real) std::printf("      (the PC's own graphics card)\n");
        else if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
        else std::printf("      (no D3D12 debug layer on this PC)\n");
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter> warp;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || FAILED(real ? factory->EnumAdapters(0, &warp) : factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))) ||
            FAILED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))))
            return false;
        D3D12_COMMAND_QUEUE_DESC qd{};
        qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH;
        D3D12_DESCRIPTOR_HEAP_DESC rd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        if (FAILED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue))) || FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))) ||
            FAILED(device->CreateDescriptorHeap(&rd, IID_PPV_ARGS(&rtv))))
            return false;
        event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        for (int i = 0; i < 3; ++i) {
            if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc[i]))) ||
                FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc[i].Get(), nullptr, IID_PPV_ARGS(&list[i]))))
                return false;
            list[i]->Close();
        }
        for (int e = 0; e < 2; ++e) {
            D3D12_RESOURCE_DESC d{};
            d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            d.Width = w;
            d.Height = h;
            d.DepthOrArraySize = 1;
            d.MipLevels = 1;
            d.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
            d.SampleDesc = {1, 0};
            d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&eye[e]))))
                return false;
            D3D12_RENDER_TARGET_VIEW_DESC v{};
            v.Format = DXGI_FORMAT_R8G8B8A8_UNORM;  // cleared to what is stored
            v.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            device->CreateRenderTargetView(eye[e].Get(), &v, Rtv(e));
        }
        return true;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE Rtv(int e) const {
        D3D12_CPU_DESCRIPTOR_HANDLE h = rtv->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(e) * step;
        return h;
    }
    void Wait(uint64_t v) {
        if (fence->GetCompletedValue() >= v) return;
        fence->SetEventOnCompletion(v, event);
        WaitForSingleObject(event, 30000);
    }
    int Begin() {
        const int li = next;
        next = (next + 1) % 3;
        Wait(done[li]);
        alloc[li]->Reset();
        list[li]->Reset(alloc[li].Get(), nullptr);
        return li;
    }
    void Fill(int li, int e, int r, int g, int b, const D3D12_RECT* rect = nullptr) {
        const float c[4] = {static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f, static_cast<float>(b) / 255.0f, 1.0f};
        list[li]->ClearRenderTargetView(Rtv(e), c, rect ? 1 : 0, rect);
    }
    uint64_t Submit(int li) {
        if (FAILED(list[li]->Close())) Check(false, "the list closes");
        ID3D12CommandList* lists[] = {list[li].Get()};
        queue->ExecuteCommandLists(1, lists);
        queue->Signal(fence.Get(), ++value);
        return done[li] = value;
    }
    EyeSource Source(int e) const {
        EyeSource s;
        s.texture = eye[e].Get();
        s.state = D3D12_RESOURCE_STATE_RENDER_TARGET;
        s.format = kShownFormat;
        s.width = s.w = w;
        s.height = s.h = h;
        return s;
    }
    uint64_t Errors() const {
        ComPtr<ID3D12InfoQueue> q;
        if (FAILED(device.As(&q))) return 0;
        uint64_t errors = 0;
        for (UINT64 i = 0; i < q->GetNumStoredMessages(); ++i) {
            SIZE_T size = 0;
            q->GetMessage(i, nullptr, &size);
            std::vector<char> buf(size);
            auto* m = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
            if (FAILED(q->GetMessage(i, m, &size)) || m->Severity > D3D12_MESSAGE_SEVERITY_ERROR) continue;
            if (errors++ < 8) std::printf("      D3D12 debug layer: %s\n", m->pDescription);
        }
        return errors;
    }
};

bool Near(int a, int b, int by) { return std::abs(a - b) <= by; }

// `flicker_gpu_selftest cost [w h]`: what a pair costs this PC's graphics card, by its own clock, at the headset's size.
int Cost(uint32_t w, uint32_t h) {
    Gpu g;
    g.w = w;
    g.h = h;
    UINT64 ticks = 0;
    std::string why;
    if (!g.Open(true) || FAILED(g.queue->GetTimestampFrequency(&ticks))) return 1;
    for (const bool pictures : {false, true}) {
        std::unique_ptr<FlickerGpu> gpu(FlickerGpu::Make(g.device.Get(), w, h, pictures, static_cast<double>(ticks) / 1000.0, &why));
        if (!gpu) {
            std::printf("%s\n", why.c_str());
            return 1;
        }
        std::vector<double> ms;
        double cpu = 0;
        for (int i = 0; i < 400; ++i) {
            const int li = g.Begin();
            for (int e = 0; e < 2; ++e) g.Fill(li, e, i % 200, 100, 120);
            const EyeSource src[2] = {g.Source(0), g.Source(1)};
            PairInfo info;
            info.seq = static_cast<uint64_t>(i) + 1;
            LARGE_INTEGER a, b, f;
            QueryPerformanceFrequency(&f);
            QueryPerformanceCounter(&a);
            const bool in = gpu->Record(g.list[li].Get(), li, src, info);
            QueryPerformanceCounter(&b);
            cpu += static_cast<double>(b.QuadPart - a.QuadPart) * 1e6 / static_cast<double>(f.QuadPart);
            const uint64_t v = g.Submit(li);
            if (in) gpu->Queued(v, true, 0);
            g.Wait(v);
            FlickerGpu::Done d;
            while (gpu->Oldest(v, &d)) {
                if (i >= 100 && d.gpuMs >= 0) ms.push_back(d.gpuMs);
                gpu->Free();
            }
            Sleep(2);
        }
        std::sort(ms.begin(), ms.end());
        if (ms.empty()) return 1;
        std::printf("%u x %u an eye, %s: %zu pairs, GPU %.4f ms a pair in the middle, %.4f for the slowest tenth; %.0f us to record\n", w, h,
                    pictures ? "with the pictures kept" : "nothing kept", ms.size(), ms[ms.size() / 2], ms[ms.size() * 9 / 10], cpu / 400);
        g.Wait(g.value);
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "cost") == 0)
        return Cost(argc > 3 ? static_cast<uint32_t>(std::atoi(argv[2])) : 3151, argc > 3 ? static_cast<uint32_t>(std::atoi(argv[3])) : 2161);
    Gpu g;
    if (!g.Open()) {
        std::printf("SKIP: no D3D12 WARP device\n");
        return 0;
    }

    // ---- The GPU's part alone ----
    std::string why;
    std::unique_ptr<FlickerGpu> gpu(FlickerGpu::Make(g.device.Get(), kEyeW, kEyeH, true, 1000.0, &why));
    if (!gpu) std::printf("      %s\n", why.c_str());
    Check(gpu != nullptr, "the shaders compile and the objects are made");
    if (!gpu) return 1;
    Check(gpu->QuarterW() == kEyeW / 4 && gpu->QuarterH() == kEyeH / 4 && gpu->Fits(kEyeW + 3, kEyeH) && !gpu->Fits(kEyeW * 2, kEyeH),
          "a quarter of the image's size; an image a few pixels larger still fits");
    {
        const EyeSource src[2] = {g.Source(0), g.Source(1)};
        // The left eye: 128, 64, 200 with its lower right quarter 10, 250, 30; the right one all 60, 60, 60.
        const D3D12_RECT corner{kEyeW / 2, kEyeH / 2, kEyeW, kEyeH};
        PairInfo info;
        info.seq = 1;
        info.gameFrame = 77;
        int li = g.Begin();
        g.Fill(li, 0, 128, 64, 200);
        g.Fill(li, 0, 10, 250, 30, &corner);
        g.Fill(li, 1, 60, 60, 60);
        const bool recorded = gpu->Record(g.list[li].Get(), li, src, info);
        const uint64_t v = g.Submit(li);
        FlickerGpu::Done d;
        if (recorded) gpu->Queued(v, true, 5.0f);
        const bool early = gpu->Oldest(v - 1, &d);
        g.Wait(v);
        const bool got = gpu->Oldest(v, &d);
        Check(recorded && !early && got && d.info.gameFrame == 77 && d.gpuMs >= 0, "a pair measured and read back, with its frame's number and GPU time");
        if (got) {
            auto at = [&](int e, int x, int y) { return d.eye[e] + static_cast<size_t>(y) * d.pitch + x * 4; };
            const uint8_t *a = at(0, 5, 5), *b = at(0, 75, 75), *c = at(0, 75, 5), *r = at(1, 40, 40);
            std::printf("      left %d %d %d, its corner %d %d %d; right %d %d %d\n", a[0], a[1], a[2], b[0], b[1], b[2], r[0], r[1], r[2]);
            Check(Near(a[0], 128, 1) && Near(a[1], 64, 1) && Near(a[2], 200, 1) && Near(c[0], 128, 1), "colours as shown, through an _SRGB view");
            Check(Near(b[0], 10, 1) && Near(b[1], 250, 1) && Near(b[2], 30, 1), "the lower right part is at the lower right");
            Check(Near(r[0], 60, 1) && Near(r[1], 60, 1), "the right eye's image is the right one's");
            Check(Near(at(0, 39, 60)[0], 128, 1) && Near(at(0, 40, 60)[0], 10, 1), "the edge between the 40th cell and the next is sharp");
            gpu->Free();
        }
        // The same with only a part of the image: the corner alone.
        EyeSource part[2] = {src[0], src[1]};
        part[0].x = kEyeW / 2;
        part[0].y = kEyeH / 2;
        part[0].w = kEyeW / 2;
        part[0].h = kEyeH / 2;
        info.seq = 2;
        li = g.Begin();
        gpu->Record(g.list[li].Get(), li, part, info);
        const uint64_t v2 = g.Submit(li);
        gpu->Queued(v2, true, 5.0f);
        g.Wait(v2);
        const bool got2 = gpu->Oldest(v2, &d);
        Check(got2 && Near(d.eye[0][1], 250, 1) && Near(d.eye[0][d.pitch * 79 + 79 * 4 + 1], 250, 1), "a part of an image: that part only");
        if (got2) gpu->Free();
        // Nobody reads: refused when all places are taken, never waited for.
        int taken = 0;
        uint64_t last = 0;
        for (int i = 0; i < FlickerGpu::kReads + 2; ++i) {
            info.seq = static_cast<uint64_t>(10 + i);
            li = g.Begin();
            g.Fill(li, 0, 10 * i, 0, 0);
            const bool in = gpu->Record(g.list[li].Get(), li, src, info);
            last = g.Submit(li);
            if (in) gpu->Queued(last, true, 1.0f);
            taken += in;
        }
        g.Wait(last);
        Check(taken == FlickerGpu::kReads, "with nobody reading, the seventeenth pair is refused");
        std::vector<uint8_t> image[6];
        const uint64_t want[3] = {12, 13, 14}, gone[3] = {1, 2, 10};
        const bool pulled = gpu->Pull(want, last, image, &why);
        Check(pulled && image[0].size() == static_cast<size_t>(gpu->QuarterW()) * gpu->QuarterH() * 4 && Near(image[0][0], 20, 1) &&
                  Near(image[2][0], 30, 1) && Near(image[4][0], 40, 1) && Near(image[1][0], 60, 1),
              "three pairs fetched at a quarter size");
        Check(!gpu->Pull(gone, last, image, &why), "pairs long gone: refused");
        int read = 0;
        while (gpu->Oldest(last, &d)) {
            gpu->Free();
            ++read;
        }
        Check(read == FlickerGpu::kReads, "all of them are read in the end");
    }
    gpu.reset();

    // ---- The whole meter ----
    wchar_t temp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, temp);
    const std::filesystem::path dir = std::filesystem::path(temp) / ("rubiconvr_flicker_test_" + std::to_string(GetCurrentProcessId()) + "_" + std::to_string(GetTickCount64()));
    std::filesystem::create_directories(dir);
    const std::filesystem::path file = dir / kFlickerFile;
    std::ofstream(file) << "snap 2 list\n";
    meter::Configure(dir.wstring() + L"\\");
    meter::Begin(g.device.Get(), g.queue.Get(), g.fence.Get());
    for (int i = 0; i < 100 && !Asked(); ++i) Sleep(20);
    Check(Asked(), "the switch file turns it on");
    constexpr int kFrames = 260, kBad = 200;
    for (int i = 0; i < kFrames; ++i) {
        const uint64_t frame = static_cast<uint64_t>(1000 + i);
        g_notes.Open(frame, kNoteArms, nullptr, 0);
        const int li = g.Begin();
        for (int e = 0; e < 2; ++e) {
            g.Fill(li, e, 90, 100, 120);
            for (int k = 0; k < 6; ++k) {
                const D3D12_RECT r{40 + k * 100, 100, 90 + k * 100, 400};
                g.Fill(li, e, 40 + k * 30, 60, 80, &r);
            }
            const LONG side = i == kBad && e == 1 ? 170 : 0;
            const D3D12_RECT arm{360 + side, 470, 500 + side, 700};
            g.Fill(li, e, 220, 200, 90, &arm);
        }
        const EyeSource src[2] = {g.Source(0), g.Source(1)};
        PairInfo info;
        info.gameFrame = frame;
        info.headFrame = static_cast<uint64_t>(7000 + i);
        info.view[0] = info.view[1] = {-1.1f, 1.1f, 0.966f, -1.428f};  // both eyes are filled alike, so they look the same way
        meter::Record(g.list[li].Get(), li, src, info);
        const uint64_t v = g.Submit(li);
        meter::Queued(v, true);
        Sleep(8);
    }
    for (int i = 0; i < 200 && !Logged("flicker: picture"); ++i) Sleep(20);
    Check(Logged("measuring eye images of 672 x 720"), "it says what it measures");
    // That line comes once a second, the picture may be there before it (GitHub's machine, 2026-12-22).
    const char* const second = "FLICKER in 1: left eye only 0, right eye only 1, both 0; NO KNOWN CAUSE 1";
    for (int i = 0; i < 200 && !Logged(second); ++i) Sleep(20);
    Check(Logged(second), "the log's second: one flicker, the right eye only, no known cause");
    Check(Logged("game frame 1200: right eye only"), "`list`: that frame by its number");
    Check(Logged("the meter's own cost a pair"), "its own cost is in the log");
    Check(Logged("the two eyes agree") && !Logged("LEFT AND RIGHT DIFFER"), "eyes filled alike: they agree");
    int pictures = 0;
    bool png = false;
    std::error_code ec;
    for (const auto& f : std::filesystem::directory_iterator(dir / L"rubiconvr_flicker", ec)) {
        ++pictures;
        std::ifstream in(f.path(), std::ios::binary);
        char head[24] = {};
        in.read(head, sizeof(head));
        auto be = [&](int at) {
            return static_cast<uint32_t>(static_cast<uint8_t>(head[at])) << 24 | static_cast<uint32_t>(static_cast<uint8_t>(head[at + 1])) << 16 |
                   static_cast<uint32_t>(static_cast<uint8_t>(head[at + 2])) << 8 | static_cast<uint8_t>(head[at + 3]);
        };
        png = std::memcmp(head, "\x89PNG", 4) == 0 && be(16) == kEyeW / 4 * 3 + 16 && be(20) == kEyeH / 4 * 2 + 8 &&
              f.path().filename().wstring().find(L"_f1200_right-eye-only_no-known-cause.png") != std::wstring::npos;
    }
    Check(pictures == 1 && png, "one picture, named by its frame, eye and cause, three pairs wide and two eyes high");

    meter::End();
    std::filesystem::remove(file, ec);
    for (int i = 0; i < 100 && Asked(); ++i) Sleep(20);
    Check(!Asked() && Logged("flicker: off"), "the file gone: off");
    // A new session with the file back: a new object for it.
    std::ofstream(file) << "jumps list\n";
    meter::Begin(g.device.Get(), g.queue.Get(), g.fence.Get());
    for (int i = 0; i < 100 && !Asked(); ++i) Sleep(20);
    {
        std::lock_guard lock(g_linesMutex);
        g_lines.clear();
    }
    for (int i = 0; i < 100 && !Logged("measuring eye images"); ++i) {
        const int li = g.Begin();
        const EyeSource src[2] = {g.Source(0), g.Source(1)};
        meter::Record(g.list[li].Get(), li, src, PairInfo{});
        meter::Queued(g.Submit(li), true);
        Sleep(20);
    }
    Check(Logged("measuring eye images") && Logged("nothing is kept"), "a new session, without `snap`: measuring again");
    // `jumps`: the same picture all the time and the same pose, but one pair (90) with a pose turned 1.5 deg to the side.
    for (int i = 0; i < 120; ++i) {
        const int li = g.Begin();
        for (int e = 0; e < 2; ++e) {
            g.Fill(li, e, 60, 60, 60);
            for (int k = 0; k < 42; ++k) {  // blocks all over it
                const LONG x = 20 + k % 7 * 95 + k / 7 * 7, y = 20 + k / 7 * 118 + k % 7 * 5;
                const D3D12_RECT r{x, y, x + 40 + k % 3 * 10, y + 50};
                g.Fill(li, e, 110 + k * 3, 110 + k * 3, 90, &r);
            }
        }
        const EyeSource src[2] = {g.Source(0), g.Source(1)};
        PairInfo info;
        info.gameFrame = static_cast<uint64_t>(3000 + i);
        info.headFrame = static_cast<uint64_t>(9000 + i);
        info.view[0] = info.view[1] = {-1.1f, 1.1f, 0.966f, -1.428f};
        info.haveCamera = true;
        const float yaw = i == 90 ? 0.02618f : 0.0f;
        const float world[16] = {std::cos(yaw), 0, -std::sin(yaw), 0, 0, 1, 0, 0, std::sin(yaw), 0, std::cos(yaw), 0, 5, 9, 5, 1};
        std::copy(std::begin(world), std::end(world), std::begin(info.world));
        g_notes.Open(info.gameFrame, i == 90 ? kNoteRelabelled : 0, nullptr, 0);
        meter::Record(g.list[li].Get(), li, src, info);
        meter::Queued(g.Submit(li), true);
        Sleep(8);
    }
    const char* const jump = "THERE AND BACK for one pair in 1 (both eyes 1, left only 0, right only 0)";
    for (int i = 0; i < 200 && !Logged(jump); ++i) Sleep(20);
    Check(Logged(jump) && Logged("jump: game frame 3090: the whole picture 1."), "`jumps`: one pair with a pose 1.5 deg to the side, in the second's line and by its number");
    Check(Logged("shown with the pose of another frame's camera") && !Logged("jump: game frame 3091"), "... with what the guard noted about it, and nothing about the way back");
    meter::End();
    g.Wait(g.value);
    rv::exiting::OnExitCalled();
    for (int i = 0; i < 100 && rv::exiting::Count().workers; ++i) Sleep(20);
    Check(rv::exiting::Count().workers == 0, "its thread ends when the mod leaves");
    Check(g.Errors() == 0, "the D3D12 debug layer has nothing to say");
    std::filesystem::remove(file, ec);
    for (const auto& f : std::filesystem::directory_iterator(dir / L"rubiconvr_flicker", ec)) std::filesystem::remove(f.path(), ec);
    std::filesystem::remove(dir / L"rubiconvr_flicker", ec);
    std::filesystem::remove(dir, ec);

    std::printf("%s (%d failure(s))\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures ? 1 : 0;
}
