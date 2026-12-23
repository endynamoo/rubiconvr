// Slow things made on a thread of their own (src/upscale/MadeAside.h): the caller never waits, one job at a time, a job that does not end in time is left
// behind and nothing new begins before it is done; and a first picture on a queue of its own, on WARP. Run: build\bin\made_aside_selftest.exe
#include "test_gpu.h"

#include <cstdio>
#include <memory>

#include "upscale/EyeUpscaler.h"
#include "upscale/MadeAside.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using namespace rv::upscale;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
std::atomic<int> g_alive{0};
struct Thing {
    int n;
    explicit Thing(int v) : n(v) { ++g_alive; }
    ~Thing() { --g_alive; }
};
template <class T>
bool Until(T&& t) {
    for (int i = 0; i < 2000 && !t(); ++i) Sleep(2);
    return t();
}
}  // namespace

int main() {
    {
        MadeAside<Thing> m;
        Check(!m.Busy() && !m.Done(), "nothing yet");
        const ULONGLONG from = GetTickCount64();
        auto held = std::make_shared<Thing>(0);
        m.Start([held] {
            Sleep(200);
            return std::make_unique<Thing>(7);
        });
        held.reset();
        Check(m.Busy() && GetTickCount64() - from < 100, "a job of 200 ms: its caller goes on at once");
        Check(Until([&] { return m.Done(); }) && !m.Busy() && g_alive == 1, "done; what the job held is gone");
        const auto t = m.Take();
        Check(t && t->n == 7 && !m.Done() && !m.Busy(), "taken, once");
        m.Start([]() -> std::unique_ptr<Thing> { return nullptr; });
        Check(Until([&] { return m.Done(); }) && !m.Take(), "a job that could not: nothing");
        m.Start([] { return std::make_unique<Thing>(8); });
        Check(m.Drop(1000) && Until([] { return g_alive == 1; }) && !m.Busy() && !m.Done(), "dropped: waited for, and what it made goes");
        m.Start([] {
            Sleep(400);
            return std::make_unique<Thing>(9);
        });
        Check(!m.Drop(50) && m.Busy() && !m.Done(), "one that does not end in time: left behind, and still counted as busy");
        Check(Until([&] { return !m.Busy(); }), "... until it is done");
        m.Start([] { return std::make_unique<Thing>(10); });
        Check(Until([&] { return m.Done(); }) && m.Take()->n == 10, "then the next one");
    }
    Check(Until([] { return g_alive == 0; }), "nothing is left over");

    const bool debug = testgpu::EnableDebugLayer();
    testgpu::Gpu g;
    if (!testgpu::Open(g, true)) {
        std::printf("SKIP: no WARP device\n");
        return g_failures ? 1 : 0;
    }
    int eyes = 0;
    bool right = true;
    const auto draw = [&](int eye, const EyeInputs& in) -> uint32_t {
        right = right && eye == eyes++ && in.list && in.color && in.depth && in.motionVectors && in.output && in.render == Size{96, 64} && in.frame.gameReset &&
                in.output->GetDesc().Width == 144 && in.color->GetDesc().Format == DXGI_FORMAT_R8G8B8A8_UNORM && in.output->GetDesc().Format == DXGI_FORMAT_R10G10B10A2_UNORM;
        return 0;
    };
    Check(WarmUp(g.device, {96, 64}, {144, 96}, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM, draw) && eyes == 2 && right,
          "a first picture for each eye, of the real sizes and formats, on a queue of its own");
    Check(!WarmUp(g.device, {96, 64}, {144, 96}, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM, [](int, const EyeInputs&) { return 6u; }), "one that is refused: no");
    ID3D12Resource* t = nullptr;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = d.Height = 64;
    d.DepthOrArraySize = d.MipLevels = 1;
    d.Format = DXGI_FORMAT_R32_FLOAT;
    d.SampleDesc = {1, 0};
    Check(SUCCEEDED(MakeUncleared(g.device, d, D3D12_RESOURCE_STATE_COMMON, IID_PPV_ARGS(&t))) && t, "a texture that is not cleared");
    testgpu::Release(t);
    Check(!debug || testgpu::DebugErrors(g.device) == 0, "the debug layer has nothing to say");
    testgpu::Close(g);
    std::printf(g_failures ? "FAILED (%d failure(s))\n" : "all ok\n", g_failures);
    return g_failures ? 1 : 0;
}
