// Manual reloads: the magazines drawn into a finished eye image (src/reload/MagDraw.h, MagShaders.h) on WARP, Windows'
// software Direct3D 12 device, the same on every PC. A made-up picture and a made-up scene's depth in the game's own
// format and convention, both eyes. Checks:
// - each eye has the magazine where its own camera puts it: the eyes' distance over the depth apart;
// - what stands behind the scene's depth is hidden, or faint with `mesh xray`; without a depth it is drawn;
// - the rest of the picture is untouched, and both textures are left in the state they came in;
// - the light around it is read back, and a magazine in a dark place is darker;
// - with the GPU behind nothing waits: the draw is refused;
// - the Direct3D 12 debug layer (when the PC has it) reports no error.
// SKIP (exit 0) without a Direct3D 12 WARP device. Run: build\bin\magazine_draw_selftest.exe [--png <folder>]
//   --gpu                  times it on this PC's own card
//   --items <file> <out>   draws what the file lists, on black and on white (<out>_black.png, <out>_white.png): from the two
//                          the drawing can be laid over any recorded frame. The file: `W H tanH tanV light`, then a line for
//                          each thing: shape layer, place (x right, y up, z ahead of the eye, metres), its z axis, its y
//                          axis, size, solid, glow
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "body/BodyPose.h"
#include "nstereo/PngWrite.h"
#include "reload/MagDraw.h"
#include "reload/MagMotion.h"
#include "reload/MagScene.h"

using Microsoft::WRL::ComPtr;
using namespace rv::reload;

namespace {

int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

UINT kW = 960, kH = 900;  // `--items` has its own
constexpr float kP00 = 0.95f, kP11 = 1.0f, kShift = 0.53f;
constexpr DXGI_FORMAT kFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr float kWall = 3.0f, kFar = 60.0f;  // the scene: a wall on the left half, the far distance on the right

struct Gpu {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12DescriptorHeap> rtv, dsv;
    ComPtr<ID3D12Resource> image, depth, back;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT print{};
    uint64_t value = 0;
};

bool Debug() {
    ComPtr<ID3D12Debug> d;
    if (FAILED(D3D12GetDebugInterface(IID_PPV_ARGS(&d)))) return false;
    d->EnableDebugLayer();
    return true;
}

int Errors(ID3D12Device* device) {
    ComPtr<ID3D12InfoQueue> q;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&q)))) return 0;
    int errors = 0;
    for (UINT64 i = 0; i < q->GetNumStoredMessages(); ++i) {
        SIZE_T size = 0;
        q->GetMessage(i, nullptr, &size);
        std::vector<char> buf(size);
        auto* m = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
        if (FAILED(q->GetMessage(i, m, &size))) continue;
        if (m->Severity != D3D12_MESSAGE_SEVERITY_ERROR && m->Severity != D3D12_MESSAGE_SEVERITY_CORRUPTION) continue;
        if (errors++ < 5) std::printf("      D3D12 debug layer: %s\n", m->pDescription);
    }
    return errors;
}

bool Texture(Gpu& g, DXGI_FORMAT f, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear,
             ComPtr<ID3D12Resource>* out) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = kW;
    d.Height = kH;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.Format = f;
    d.SampleDesc.Count = 1;
    d.Flags = flags;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    return SUCCEEDED(g.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state, clear, IID_PPV_ARGS(out->ReleaseAndGetAddressOf())));
}

bool Open(Gpu& g, bool warpOnly = true) {
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> warp;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) ||
        FAILED(warpOnly ? factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)) : factory->EnumAdapters(0, &warp)) ||
        FAILED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&g.device))))
        return false;
    D3D12_COMMAND_QUEUE_DESC qd{};
    D3D12_DESCRIPTOR_HEAP_DESC rd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    D3D12_DESCRIPTOR_HEAP_DESC dd{D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    if (FAILED(g.device->CreateCommandQueue(&qd, IID_PPV_ARGS(&g.queue))) ||
        FAILED(g.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g.allocator))) ||
        FAILED(g.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.allocator.Get(), nullptr, IID_PPV_ARGS(&g.list))) ||
        FAILED(g.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g.fence))) ||
        FAILED(g.device->CreateDescriptorHeap(&rd, IID_PPV_ARGS(&g.rtv))) || FAILED(g.device->CreateDescriptorHeap(&dd, IID_PPV_ARGS(&g.dsv))))
        return false;
    g.list->Close();
    D3D12_CLEAR_VALUE zero{};
    zero.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    // The depth as the game has it: typeless, 32 bits of depth and a stencil.
    if (!Texture(g, kFormat, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT, nullptr, &g.image) ||
        !Texture(g, DXGI_FORMAT_R32G8X24_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE, &zero, &g.depth))
        return false;
    g.device->CreateRenderTargetView(g.image.Get(), nullptr, g.rtv->GetCPUDescriptorHandleForHeapStart());
    D3D12_DEPTH_STENCIL_VIEW_DESC vd{};
    vd.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    vd.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    g.device->CreateDepthStencilView(g.depth.Get(), &vd, g.dsv->GetCPUDescriptorHandleForHeapStart());
    const D3D12_RESOURCE_DESC id = g.image->GetDesc();
    UINT64 total = 0;
    g.device->GetCopyableFootprints(&id, 0, 1, 0, &g.print, nullptr, nullptr, &total);
    D3D12_RESOURCE_DESC bd{};
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bd.Width = total;
    bd.Height = 1;
    bd.DepthOrArraySize = 1;
    bd.MipLevels = 1;
    bd.SampleDesc.Count = 1;
    bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    return SUCCEEDED(g.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                       IID_PPV_ARGS(&g.back)));
}

void Run(Gpu& g) {
    g.list->Close();
    ID3D12CommandList* lists[] = {g.list.Get()};
    g.queue->ExecuteCommandLists(1, lists);
    g.queue->Signal(g.fence.Get(), ++g.value);
    HANDLE e = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g.fence->SetEventOnCompletion(g.value, e);
    WaitForSingleObject(e, 30000);
    CloseHandle(e);
}
void Begin(Gpu& g) {
    g.allocator->Reset();
    g.list->Reset(g.allocator.Get(), nullptr);
}
void Turn(Gpu& g, ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
    g.list->ResourceBarrier(1, &b);
}

// The game's picture before ours: two flat colours, and the scene's depth. The textures end as at a Present.
void Paint(Gpu& g, float left, float right, const DepthLens& lens) {
    Begin(g);
    Turn(g, g.image.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = g.rtv->GetCPUDescriptorHandleForHeapStart(), dsv = g.dsv->GetCPUDescriptorHandleForHeapStart();
    const D3D12_RECT half{0, 0, static_cast<LONG>(kW / 2), static_cast<LONG>(kH)};
    const float a[4] = {right, right, right, 1}, b[4] = {left, left, left, 1};
    g.list->ClearRenderTargetView(rtv, a, 0, nullptr);
    g.list->ClearRenderTargetView(rtv, b, 1, &half);
    g.list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, DepthOf(lens, kFar), 0, 0, nullptr);
    g.list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, DepthOf(lens, kWall), 0, 1, &half);
    Turn(g, g.image.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    Run(g);
}

// The picture as it is, also a check that it was left in PRESENT.
std::vector<uint8_t> Read(Gpu& g) {
    Begin(g);
    Turn(g, g.image.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION to{}, from{};
    to.pResource = g.back.Get();
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint = g.print;
    from.pResource = g.image.Get();
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    g.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    Turn(g, g.image.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
    Run(g);
    std::vector<uint8_t> out(static_cast<size_t>(kW) * kH * 4);
    uint8_t* p = nullptr;
    g.back->Map(0, nullptr, reinterpret_cast<void**>(&p));
    for (UINT y = 0; y < kH; ++y)
        std::memcpy(out.data() + static_cast<size_t>(y) * kW * 4, p + g.print.Offset + static_cast<size_t>(y) * g.print.Footprint.RowPitch, kW * 4);
    g.back->Unmap(0, nullptr);
    return out;
}

// The pixels that are not the two flat colours: how many, their middle, how bright, and how many on the left half.
struct Changed {
    int n = 0, left = 0;
    double x = 0, y = 0, bright = 0, most = 0;
};
Changed Compare(const std::vector<uint8_t>& before, const std::vector<uint8_t>& after) {
    Changed c;
    for (UINT y = 0; y < kH; ++y) {
        for (UINT x = 0; x < kW; ++x) {
            const size_t i = (static_cast<size_t>(y) * kW + x) * 4;
            const int d = std::max({std::abs(before[i] - after[i]), std::abs(before[i + 1] - after[i + 1]), std::abs(before[i + 2] - after[i + 2])});
            c.most = std::max(c.most, static_cast<double>(d));
            if (d < 3) continue;
            ++c.n;
            if (x < kW / 2) ++c.left;
            c.x += x;
            c.y += y;
            c.bright += (after[i] + after[i + 1] + after[i + 2]) / 3.0;
        }
    }
    if (c.n) {
        c.x /= c.n;
        c.y /= c.n;
        c.bright /= c.n;
    }
    return c;
}

DrawItem ItemAt(Shape s, V3 at, float turn = 0.5f, int light = 0) {
    DrawItem d;
    d.shape = s;
    d.at.ok = true;
    d.at.pos = at;
    d.at.z = {0, 1, 0};
    d.at.y = {std::sin(turn), 0, std::cos(turn)};
    d.at = Straight(d.at);
    d.light = light;
    return d;
}

void Write(const std::string& path, const std::vector<uint8_t>& rgba) {
    std::vector<uint8_t> solid = rgba;
    for (size_t i = 3; i < solid.size(); i += 4) solid[i] = 255;
    const std::string png = rv::nstereo::EncodePng(kW, kH, [&](uint32_t y) { return solid.data() + static_cast<size_t>(y) * kW * 4; });
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") || !f) {
        std::printf("      could not write %s\n", path.c_str());
        return;
    }
    std::fwrite(png.data(), 1, png.size(), f);
    std::fclose(f);
    std::printf("      wrote %s\n", path.c_str());
}

// `--items`.
int Items(Gpu& g, FILE* list, const std::string& to, float tanH, float tanV, float light) {
    std::vector<DrawItem> items;
    int shape = 0, layer = 0;
    V3 p, z, y;
    float size = 1, solid = 1, glow = 0;
    while (fscanf_s(list, "%d %d %f %f %f %f %f %f %f %f %f %f %f %f", &shape, &layer, &p.x, &p.y, &p.z, &z.x, &z.y, &z.z, &y.x, &y.y, &y.z, &size, &solid,
                    &glow) == 14) {
        DrawItem d;
        d.shape = static_cast<Shape>(shape);
        d.layer = static_cast<Layer>(layer);
        d.at.ok = true;
        d.at.pos = p;
        d.at.z = z;
        d.at.y = y;
        d.at = Straight(d.at);
        d.scale = V3{size, size, size};
        d.solid = solid;
        d.glow = glow;
        if (d.shape == Shape::Plate) {  // the rifle's part, as the scene draws it
            Xf eye;
            eye.r0 = {1, 0, 0};
            eye.r1 = {0, 1, 0};
            eye.r2 = {0, 0, 1};
            DrawItem part[kPlateItems];
            const int n = PlateItems(d.at, PlateSize(kPartBoxes[0].box), solid, glow, eye, part);
            items.insert(items.end(), part, part + n);
            continue;
        }
        items.push_back(d);
    }
    Painter painter;
    if (items.empty() || !painter.Make(g.device.Get(), kFormat, kW, kH)) return 1;
    const float world[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    std::array<V3, kRing> rgb;
    std::array<bool, kRing> have;
    have.fill(true);
    rgb.fill(V3{light, light, light * 1.05f});
    Light lights[kMostLights];
    for (Light& l : lights) l = LightOf(rgb, have);
    for (int white = 0; white < 2; ++white) {
        const float back = static_cast<float>(white);
        Paint(g, back, back, LensFrom(-0.00001f, 0.1f));
        EyeImage e;
        e.image = g.image.Get();
        e.eye = MakeEye(world, 0, 1 / tanH, 1 / tanV);
        const bool ok = painter.Draw(g.queue.Get(), e, items.data(), static_cast<int>(items.size()), lights, kMostLights);
        painter.WaitIdle(60000);
        if (!ok) return 1;
        Write(to + (white ? "_white.png" : "_black.png"), Read(g));
    }
    return 0;
}

// `--gpu`: what the hips' magazines cost on this PC's own card, both in sight, against one in the hand.
int Cost() {
    kW = 2560;
    kH = 1440;
    Gpu g;
    Painter painter;
    if (!Open(g, false) || !painter.Make(g.device.Get(), kFormat, kW, kH)) return 1;
    const float world[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const DepthLens lens = LensFrom(-0.00001f, 0.1f);
    Paint(g, 0.3f, 0.3f, lens);
    std::vector<DrawItem> hand = {ItemAt(Shape::Box, {0.4f, 0, 3})}, hips, part(kPlateItems);
    Xf eye;
    eye.r0 = {1, 0, 0};
    eye.r1 = {0, 1, 0};
    eye.r2 = {0, 0, 1};
    PlateItems(Straight(Place{true, {0.5f, -0.3f, 2.2f}, {}, {-0.2f, 0.1f, 1}, {0, 1, 0}}), PlateSize(kPartBoxes[0].box), 1, 0.8f, eye, part.data());
    for (const float x : {-1.8f, 1.8f}) {
        for (const Layer l : {Layer::Glow, Layer::Itself, Layer::Outline}) {
            DrawItem d = ItemAt(l == Layer::Glow ? Shape::Halo : Shape::Box, {x, 0, 3.4f}, 0.5f, kLightShown);
            if (l == Layer::Glow) {
                d.at = Straight(Place{true, {x, -0.6f, 3.4f}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}});
                d.scale = {kRackHalo, kRackHalo, kRackHalo};
            }
            d.layer = l;
            d.glow = 0.7f;
            d.hidden = kRackHidden;
            hips.push_back(d);
        }
    }
    Light lights[kMostLights];
    for (const auto* items : {&hand, &hips, &part}) {
        double us = 0, ms = 0;
        const int n = 400;
        for (int i = 0; i < n; ++i) {
            EyeImage e;
            e.image = g.image.Get();
            e.eye = MakeEye(world, 0, 1 / 1.597f, 1 / 0.898f);
            e.lens = lens;
            e.depth = g.depth.Get();
            e.depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
            e.readLight = i % 2 == 0;
            e.timed = true;
            LARGE_INTEGER a, b, f;
            QueryPerformanceFrequency(&f);
            QueryPerformanceCounter(&a);
            painter.Draw(g.queue.Get(), e, items->data(), static_cast<int>(items->size()), lights, kMostLights);
            QueryPerformanceCounter(&b);
            us += static_cast<double>(b.QuadPart - a.QuadPart) * 1e6 / static_cast<double>(f.QuadPart);
            painter.WaitIdle(1000);
            Patches p;
            painter.TakePatches(&p);
            ms = painter.GpuMs();
        }
        std::printf("%s: %.0f us of the CPU an eye, GPU %.3f ms an eye (%ux%u)\n", items == &hand ? "one in the hand" : items == &hips ? "both hips glowing" : "a part to press", us / n, ms, kW, kH);
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    FILE* list = nullptr;
    float tanH = 1, tanV = 1, light = 0.4f;
    if (argc == 4 && std::string(argv[1]) == "--items") {
        if (fopen_s(&list, argv[2], "r") || !list || fscanf_s(list, "%u %u %f %f %f", &kW, &kH, &tanH, &tanV, &light) != 5) return 2;
        Gpu g;
        const int failed = Open(g) ? Items(g, list, argv[3], tanH, tanV, light) : 1;
        std::fclose(list);
        return failed;
    }
    if (argc == 2 && std::string(argv[1]) == "--gpu") return Cost();
    std::string folder;
    for (int i = 1; i + 1 < argc; ++i)
        if (std::string(argv[i]) == "--png") folder = argv[i + 1];
    const bool debug = Debug();
    Gpu g;
    if (!Open(g)) {
        std::printf("SKIP: no Direct3D 12 WARP device here\n");
        return 0;
    }
    std::printf("the debug layer is %s\n", debug ? "on" : "not on this PC");

    Painter painter;
    const bool made = painter.Make(g.device.Get(), kFormat, kW, kH);
    Check(made, "the shaders compile and everything is made");
    if (!made) return 1;
    Check(painter.Fits(kFormat, kW, kH) && !painter.Fits(kFormat, kW, kH + 1) && painter.Room(Painter::kSlots), "made for this picture, all slots free");

    const DepthLens lens = LensFrom(-0.00001f, 0.1f);  // near 0.1 m, far 10 km: as with the head file's `near`
    const float world[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 100, 20, 50, 1};
    const V3 cam{100, 20, 50};
    auto picture = [&](bool right, bool withDepth) {
        EyeImage e;
        e.image = g.image.Get();
        e.eye = MakeEye(world, right ? kShift : 0.0f, kP00, kP11);
        e.lens = lens;
        e.depth = withDepth ? g.depth.Get() : nullptr;
        e.depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        e.readLight = !right;
        e.timed = true;
        return e;
    };
    Light lights[kMostLights];
    auto shot = [&](const EyeImage& e, const std::vector<DrawItem>& items, float left, float right) {
        Paint(g, left, right, lens);
        const std::vector<uint8_t> before = Read(g);
        const bool ok = painter.Draw(g.queue.Get(), e, items.data(), static_cast<int>(items.size()), lights, kMostLights);
        if (!ok) std::printf("      not drawn: %s\n", painter.Why());
        painter.WaitIdle(30000);
        return Compare(before, Read(g));
    };

    // One box, 5 m ahead and to the right, in front of the far distance: in both eyes.
    const V3 where = cam + V3{1.6f, 0.5f, 5.0f};
    const std::vector<DrawItem> one = {ItemAt(Shape::Box, where)};
    const Changed l = shot(picture(false, true), one, 0.4f, 0.4f), r = shot(picture(true, true), one, 0.4f, 0.4f);
    const double apart = kShift * kP00 / 5.0 * 0.5 * kW;
    std::printf("      left %d pixels at %.1f, %.1f; right %d at %.1f, %.1f; apart %.1f, expected %.1f\n", l.n, l.x, l.y, r.n, r.x, r.y, l.x - r.x, apart);
    Check(l.n > 2000 && r.n > 2000 && std::fabs(l.x - r.x - apart) < 2.5 && std::fabs(l.y - r.y) < 2.5, "both eyes: the same thing, apart by its depth");
    const double middle = (1.6 * kP00 / 5 * 0.5 + 0.5) * kW;
    Check(std::fabs(l.x - middle) < 12 && l.left == 0, "... where the left camera puts it");
    Patches p;
    Check(painter.TakePatches(&p) && p.lights >= 1 && std::count(p.have[0].begin(), p.have[0].end(), true) == kRing &&
              std::fabs(p.rgb[0][0].x - 0.4f) < 0.01f && std::fabs(p.rgb[0][3].z - 0.4f) < 0.01f && !painter.TakePatches(&p),
          "the picture around it was read back, once");
    Check(painter.GpuMs() > 0, "the timers work");

    // The same box behind the wall, before it, and across its edge.
    const std::vector<DrawItem> behind = {ItemAt(Shape::Box, cam + V3{-1.6f, 0.5f, 5.0f})};
    Check(shot(picture(false, true), behind, 0.4f, 0.4f).n == 0, "behind the wall: hidden");
    const std::vector<DrawItem> before = {ItemAt(Shape::Box, cam + V3{-0.7f, 0.5f, 2.2f})};
    Check(shot(picture(false, true), before, 0.4f, 0.4f).n > 5000, "before the wall: whole");
    const Changed edge = shot(picture(false, true), {ItemAt(Shape::Drum, cam + V3{0, 0.7f, 5.0f})}, 0.4f, 0.4f);
    Check(edge.n > 1500 && edge.left < edge.n / 50, "across the wall's edge: cut at the edge");
    EyeImage xray = picture(false, true);
    xray.hidden = 0.25f;
    const Changed faint = shot(xray, behind, 0.4f, 0.4f), open = shot(picture(false, false), behind, 0.4f, 0.4f);
    Check(faint.n > 1500 && open.n > 1500 && faint.most < open.most * 0.6, "`mesh xray`: faint through the wall; `mesh nodepth`: whole");
    EyeImage readable = picture(false, true);
    Begin(g);
    Turn(g, g.depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Run(g);
    readable.depthState = D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    Check(painter.Draw(g.queue.Get(), readable, one.data(), 1, lights, kMostLights) && painter.WaitIdle(30000), "a depth that can be read already");
    Begin(g);
    Turn(g, g.depth.Get(), D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    Run(g);

    // Lit by what is around it.
    std::array<V3, kRing> rgb;
    std::array<bool, kRing> have;
    have.fill(true);
    rgb.fill({0.08f, 0.08f, 0.08f});
    lights[0] = LightOf(rgb, have);
    const Changed dark = shot(picture(false, true), one, 0.6f, 0.6f);
    rgb.fill({0.7f, 0.7f, 0.7f});
    lights[0] = LightOf(rgb, have);
    const Changed bright = shot(picture(false, true), one, 0.0f, 0.0f);
    std::printf("      its brightness in the dark %.0f, in the light %.0f of 255\n", dark.bright, bright.bright);
    Check(dark.bright * 1.8 < bright.bright && bright.bright < 230, "dark in the dark, bright in the light");

    // Fading and sparks.
    std::vector<DrawItem> fading = one;
    fading[0].solid = 0.2f;
    Check(shot(picture(false, true), fading, 0.9f, 0.9f).most < shot(picture(false, true), one, 0.9f, 0.9f).most * 0.35, "a fading one is faint");
    DrawItem spark = ItemAt(Shape::Spark, where);
    spark.scale = {0.05f, 0.05f, 0.4f};
    spark.shines = 3;
    const Changed s = shot(picture(false, true), {spark}, 0.1f, 0.1f);
    Check(s.n > 20 && s.bright > 120, "a spark shines by itself");

    // At a hip: the outline and the glow round it, found in the dark, and through what hides it.
    rgb.fill({0.05f, 0.05f, 0.05f});
    for (Light& k : lights) k = LightOf(rgb, have);
    auto hip = [&](V3 at, float glow) {
        std::vector<DrawItem> v(3, ItemAt(Shape::Box, at));
        v[0] = ItemAt(Shape::Halo, at + V3{0, -0.6f, 0}, 0);
        v[0].at = Straight(Place{true, at + V3{0, -0.6f, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}});
        v[0].scale = {kRackHalo, kRackHalo, kRackHalo};
        v[0].layer = Layer::Glow;
        v[2].layer = Layer::Outline;
        for (DrawItem& d : v) d.glow = glow, d.hidden = kRackHidden;
        return v;
    };
    const std::vector<DrawItem> alone = {hip(where, 0)[1]};
    const Changed plain = shot(picture(false, true), alone, 0.05f, 0.05f), dim = shot(picture(false, true), hip(where, 0.5f), 0.05f, 0.05f),
                  full = shot(picture(false, true), hip(where, 1), 0.05f, 0.05f), under = shot(picture(false, true), hip(cam + V3{-1.6f, 0.5f, 5.0f}, 1), 0.05f, 0.05f);
    std::printf("      in the dark: plain %.0f of 255 over %d pixels, glowing half %.0f over %d, whole %.0f over %d; behind the wall %.0f over %d\n", plain.bright, plain.n,
                dim.bright, dim.n, full.bright, full.n, under.bright, under.n);
    Check(full.most > 200 && full.n > plain.n * 2 && full.bright > dim.bright && dim.bright * dim.n > 1.5 * plain.bright * plain.n, "at a hip: glows in the dark, round it too");
    Check(under.n > plain.n && under.most > 60 && under.most < full.most * 0.8, "... and is still found behind the AC's own body, fainter");

    // A weapon's own part: an outline and a glow round it, and the game's picture of it left as it is.
    {
        const Place at{true, cam + V3{0, 0.2f, 4.0f}, {0, 0, -1}, {1, 0, 0}, {0, -1, 0}};
        const V3 size{0.34f, 2.0f, 0.27f};
        Xf eye;
        eye.r0 = {1, 0, 0};
        eye.r1 = {0, 1, 0};
        eye.r2 = {0, 0, 1};
        eye.t = cam;
        std::vector<DrawItem> part(kPlateItems);
        const int n = PlateItems(Straight(at), size, 1, 1, eye, part.data());
        Paint(g, 0.2f, 0.2f, lens);
        const std::vector<uint8_t> was = Read(g);
        painter.Draw(g.queue.Get(), picture(false, true), part.data(), n, lights, kMostLights);
        painter.WaitIdle(30000);
        const std::vector<uint8_t> now = Read(g);
        // How much redder the pixel is that shows this place, metres from the plate's middle at its own distance.
        auto redder = [&](float x, float y) {
            const V3 p = at.pos - cam + V3{x, y, 0};
            const int px = static_cast<int>((p.x * kP00 / p.z * 0.5f + 0.5f) * kW), py = static_cast<int>((0.5f - p.y * kP11 / p.z * 0.5f) * kH);
            const size_t k = (static_cast<size_t>(py) * kW + px) * 4;
            return static_cast<int>(now[k]) - was[k];
        };
        const float top = 0.135f * 4.0f / (4.0f - 0.17f);  // its near face looks larger
        const int inside = std::abs(redder(0, 0)) + std::abs(redder(-0.8f, 0.05f)) + std::abs(redder(0.8f, -0.05f)), line = redder(0, top + kPartLine * 0.4f),
                  beside = redder(0, 0.25f), end = redder(1.2f, 0), off = redder(0, 0.7f);
        std::printf("      a part to press: %d of 255 redder inside, %d its outline, %d beside it, %d past its end, %d further off\n", inside, line, beside, end, off);
        Check(n == kPlateItems && inside == 0 && line > 150 && beside > 15 && end > 5 && beside < line && off == 0, "a part to press: outlined, glowing round it, nothing over it");
    }

    // The GPU behind: nobody waits.
    ComPtr<ID3D12Fence> gate;
    g.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate));
    Paint(g, 0.4f, 0.4f, lens);
    g.queue->Wait(gate.Get(), 1);
    int drawn = 0;
    for (int i = 0; i < Painter::kSlots + 2; ++i) drawn += painter.Draw(g.queue.Get(), picture(i % 2 == 1, true), one.data(), 1, lights, kMostLights);
    const bool room = painter.Room(2), idle = painter.WaitIdle(10);
    gate->Signal(1);
    Check(drawn == Painter::kSlots && !room && !idle && painter.WaitIdle(30000) && painter.Room(2), "the GPU behind: refused, never waited for");

    // All shapes, for looking at.
    if (!folder.empty()) {
        rgb.fill({0.42f, 0.44f, 0.5f});
        rgb[0] = rgb[1] = {0.75f, 0.7f, 0.6f};
        for (Light& k : lights) k = LightOf(rgb, have);
        std::vector<DrawItem> all;
        const Shape shapes[] = {Shape::Box, Shape::Short, Shape::Drum, Shape::Shell};
        for (int i = 0; i < 4; ++i) all.push_back(ItemAt(shapes[i], cam + V3{-1.65f + 1.1f * static_cast<float>(i), 0.75f, 3.4f}, 0.9f));
        for (int i = 0; i < 4; ++i) all.push_back(ItemAt(shapes[i], cam + V3{-1.3f + 1.1f * static_cast<float>(i), -0.35f, 2.9f}, 2.4f));
        for (int e = 0; e < 2; ++e) {
            Paint(g, 0.38f, 0.45f, lens);
            painter.Draw(g.queue.Get(), picture(e == 1, true), all.data(), static_cast<int>(all.size()), lights, kMostLights);
            painter.WaitIdle(30000);
            Write(folder + (e ? "/magazines_right.png" : "/magazines_left.png"), Read(g));
        }
    }

    painter.Release();
    Check(!painter.Made() && SUCCEEDED(g.device->GetDeviceRemovedReason()), "let go of cleanly");
    Check(Errors(g.device.Get()) == 0, debug ? "the debug layer reports no error" : "no debug layer: nothing reported");
    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
