// The button icons on Direct3D's software device (src/ui/IconSwap.cpp, src/ui/IconProbe.cpp, docs/BUTTON-ICONS.md), with its debug layer. The
// test plays the game: it makes textures, fills them, draws a made-up menu from them, and tells the hooks' other end what it does. The
// pictures in these textures are made up here; nothing in this file is the game's.
//   1. Our pictures stand at the places in the table, in a menu and in play, and nothing round them changes; `off` brings every byte back.
//   2. A place with other bytes than expected is left alone; the game's writing and freeing of textures is followed.
//   3. What a draw shows from the replaced texture is our picture.
//   4. The probe brings home the textures, the draws and the bytes their places are worked out from.
// Run: build\bin\icon_swap_selftest.exe [folder for the probe's files, made if not there]
#include <windows.h>

#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#include "common/Log.h"
#include "effect/PipelineBook.h"
#include "render/ListMirror.h"
#include "ui/IconProbe.h"
#include "ui/IconSwap.h"
#include "ui/UiSplit.h"

using Microsoft::WRL::ComPtr;
namespace icons = rv::icons;
namespace art = rv::buttonart;
namespace lm = rv::listmirror;

// ---- What the rest of the mod does for them ---------------------------------------------------------------------------------------------------

namespace {
std::vector<std::string> g_log;
SRWLOCK g_logLock = SRWLOCK_INIT;
lm::TextureWritten g_written = nullptr;
lm::IconEvent g_event = nullptr;
int g_own = 0, g_owned = 0, g_failures = 0;
bool g_play = false, g_ui = false;
art::Family g_family = art::Family::Touch;
}  // namespace

namespace rv {
void Log(_Printf_format_string_ const char* format, ...) {
    char line[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    AcquireSRWLockExclusive(&g_logLock);
    g_log.push_back(line);
    ReleaseSRWLockExclusive(&g_logLock);
}
namespace listmirror {
void SetTextureWritten(TextureWritten fn) { g_written = fn; }
void SetIconEvent(IconEvent fn) { g_event = fn; }
OwnLists::OwnLists() { ++g_own, ++g_owned; }
OwnLists::~OwnLists() { --g_own; }
}  // namespace listmirror
namespace uisplit {
bool DrawsUi(const void*) { return g_ui; }
ID3D12Resource* OurTexture() { return nullptr; }
}  // namespace uisplit
namespace effect::book {
void SetWanted(bool) {}
bool Find(uint64_t, Page* out) {
    *out = Page{};
    out->vs = 0x1111, out->ps = 0x2222, out->blend = 1, out->elements = 2;
    strcpy_s(out->element[0].name, "POSITION"), out->element[0].format = 16;
    strcpy_s(out->element[1].name, "TEXCOORD"), out->element[1].format = 16, out->element[1].offset = 8;
    return true;
}
const char* BlendText(uint8_t) { return "x"; }
}  // namespace effect::book
}  // namespace rv

namespace {

void Check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    std::fflush(stdout);
    if (!ok) ++g_failures;
}
bool Logged(const char* part) {
    AcquireSRWLockShared(&g_logLock);
    const bool there = std::any_of(g_log.begin(), g_log.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
    ReleaseSRWLockShared(&g_logLock);
    return there;
}

// ---- The game -------------------------------------------------------------------------------------------------------------------------------------

constexpr UINT kW = 640, kH = 360;
struct Game {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue, copyQueue;
    ComPtr<ID3D12CommandAllocator> allocator, copyAllocator;
    ComPtr<ID3D12GraphicsCommandList> list, copyList;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12Resource> screen;
    uint64_t value = 0;
} g;

void Wait(ID3D12CommandQueue* q) {
    q->Signal(g.fence.Get(), ++g.value);
    if (g.fence->GetCompletedValue() < g.value) g.fence->SetEventOnCompletion(g.value, nullptr);
}
void Begin() {
    g.allocator->Reset();
    g.list->Reset(g.allocator.Get(), nullptr);
    if (g_event) g_event(g.list.Get(), lm::kIconReset, {});
}
void Run() {
    g.list->Close();
    ID3D12CommandList* lists[] = {g.list.Get()};
    g.queue->ExecuteCommandLists(1, lists);
    Wait(g.queue.Get());
}
void Turn(ID3D12GraphicsCommandList* list, ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to, bool tell = true) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
    list->ResourceBarrier(1, &b);
    if (tell) icons::OnBarrier(1, &b);
}

bool Open() {
    ComPtr<ID3D12Debug> debug;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> warp;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))) || FAILED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&g.device)))) return false;
    D3D12_COMMAND_QUEUE_DESC q{};
    bool ok = SUCCEEDED(g.device->CreateCommandQueue(&q, IID_PPV_ARGS(&g.queue)));
    q.Type = D3D12_COMMAND_LIST_TYPE_COPY;
    ok = ok && SUCCEEDED(g.device->CreateCommandQueue(&q, IID_PPV_ARGS(&g.copyQueue))) && SUCCEEDED(g.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g.fence))) &&
         SUCCEEDED(g.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g.allocator))) && SUCCEEDED(g.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COPY, IID_PPV_ARGS(&g.copyAllocator))) &&
         SUCCEEDED(g.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.allocator.Get(), nullptr, IID_PPV_ARGS(&g.list))) &&
         SUCCEEDED(g.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COPY, g.copyAllocator.Get(), nullptr, IID_PPV_ARGS(&g.copyList)));
    if (ok) g.list->Close(), g.copyList->Close();
    return ok;
}
int Errors() {
    ComPtr<ID3D12InfoQueue> q;
    if (FAILED(g.device->QueryInterface(IID_PPV_ARGS(&q)))) return -1;
    int errors = 0;
    for (UINT64 i = 0; i < q->GetNumStoredMessages(); ++i) {
        SIZE_T size = 0;
        q->GetMessage(i, nullptr, &size);
        std::vector<char> buf(size);
        auto* m = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
        if (FAILED(q->GetMessage(i, m, &size)) || (m->Severity != D3D12_MESSAGE_SEVERITY_ERROR && m->Severity != D3D12_MESSAGE_SEVERITY_CORRUPTION && m->Severity != D3D12_MESSAGE_SEVERITY_WARNING)) continue;
        if (errors++ < 6) std::printf("      D3D12 debug layer: %s\n", m->pDescription);
    }
    return errors;
}

ComPtr<ID3D12Resource> Buffer(D3D12_HEAP_TYPE type, uint64_t bytes, const void* data = nullptr, bool tell = false) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = type;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes, d.Height = d.DepthOrArraySize = d.MipLevels = 1, d.SampleDesc.Count = 1, d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> r;
    const auto state = type == D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_GENERIC_READ;
    g.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&r));
    if (tell) icons::OnResource(r.Get(), static_cast<uint32_t>(state));
    if (data) {
        void* p = nullptr;
        r->Map(0, nullptr, &p);
        std::memcpy(p, data, static_cast<size_t>(bytes));
        r->Unmap(0, nullptr);
    }
    return r;
}
ComPtr<ID3D12Resource> Texture(UINT w, UINT h, DXGI_FORMAT f, D3D12_RESOURCE_STATES state, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = w, d.Height = h, d.DepthOrArraySize = 1, d.MipLevels = 1, d.Format = f, d.SampleDesc.Count = 1, d.Flags = flags;
    ComPtr<ID3D12Resource> r;
    D3D12_CLEAR_VALUE blue{f, {0, 0, 1, 1}};
    g.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state, flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET ? &blue : nullptr, IID_PPV_ARGS(&r));
    icons::OnResource(r.Get(), static_cast<uint32_t>(state));
    icons::OnResource(r.Get(), static_cast<uint32_t>(state));  // one call of the game's may come through two hooks
    return r;
}

struct Print {
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT at{};
    UINT rows = 0;
    UINT64 rowBytes = 0, total = 0;
};
Print PrintOf(ID3D12Resource* r) {
    Print p;
    const D3D12_RESOURCE_DESC d = r->GetDesc();
    g.device->GetCopyableFootprints(&d, 0, 1, 0, &p.at, &p.rows, &p.rowBytes, &p.total);
    return p;
}
D3D12_TEXTURE_COPY_LOCATION At(ID3D12Resource* r, const Print* p) {
    D3D12_TEXTURE_COPY_LOCATION l{};
    l.pResource = r;
    l.Type = p ? D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT : D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    if (p) l.PlacedFootprint = p->at;
    return l;
}
// The game's upload of a whole texture. Through its copy queue: no barrier at all, as the runtime allows.
void Fill(ID3D12Resource* r, const std::vector<uint8_t>& bytes, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to, bool copyQueue = false) {
    const Print p = PrintOf(r);
    std::vector<uint8_t> wide(static_cast<size_t>(p.total));
    for (UINT y = 0; y < p.rows; ++y) std::memcpy(&wide[static_cast<size_t>(y) * p.at.Footprint.RowPitch], &bytes[static_cast<size_t>(y * p.rowBytes)], static_cast<size_t>(p.rowBytes));
    const auto up = Buffer(D3D12_HEAP_TYPE_UPLOAD, p.total, wide.data());
    const auto a = At(r, nullptr), b = At(up.Get(), &p);
    if (copyQueue) {
        g.copyAllocator->Reset(), g.copyList->Reset(g.copyAllocator.Get(), nullptr);
        if (g_written) g_written(r);
        g.copyList->CopyTextureRegion(&a, 0, 0, 0, &b, nullptr);
        g.copyList->Close();
        ID3D12CommandList* lists[] = {g.copyList.Get()};
        g.copyQueue->ExecuteCommandLists(1, lists);
        Wait(g.copyQueue.Get());
        return;
    }
    Begin();
    if (from != D3D12_RESOURCE_STATE_COPY_DEST) Turn(g.list.Get(), r, from, D3D12_RESOURCE_STATE_COPY_DEST);
    if (g_written) g_written(r);
    g.list->CopyTextureRegion(&a, 0, 0, 0, &b, nullptr);
    if (to != D3D12_RESOURCE_STATE_COPY_DEST) Turn(g.list.Get(), r, D3D12_RESOURCE_STATE_COPY_DEST, to);
    Run();
}
// Mip 0 as it is now, tight. Behind the mod's back.
std::vector<uint8_t> Read(ID3D12Resource* r, D3D12_RESOURCE_STATES state) {
    const Print p = PrintOf(r);
    const auto back = Buffer(D3D12_HEAP_TYPE_READBACK, p.total);
    g.allocator->Reset(), g.list->Reset(g.allocator.Get(), nullptr);
    Turn(g.list.Get(), r, state, D3D12_RESOURCE_STATE_COPY_SOURCE, false);
    const auto a = At(back.Get(), &p), b = At(r, nullptr);
    g.list->CopyTextureRegion(&a, 0, 0, 0, &b, nullptr);
    Turn(g.list.Get(), r, D3D12_RESOURCE_STATE_COPY_SOURCE, state, false);
    Run();
    std::vector<uint8_t> out(static_cast<size_t>(p.rowBytes * p.rows));
    uint8_t* data = nullptr;
    back->Map(0, nullptr, reinterpret_cast<void**>(&data));
    for (UINT y = 0; y < p.rows; ++y) std::memcpy(&out[static_cast<size_t>(y * p.rowBytes)], data + static_cast<size_t>(y) * p.at.Footprint.RowPitch, static_cast<size_t>(p.rowBytes));
    back->Unmap(0, nullptr);
    return out;
}

void Present() { icons::OnPresent(g.screen.Get(), g.queue.Get()); }
// Presents until `done`, some hundreds at most: our thread works beside them.
template <typename F>
bool Until(F&& done) {
    for (int i = 0; i < 1500; ++i) {
        Present();
        Wait(g.queue.Get());
        if (done()) return true;
        Sleep(1);
    }
    return false;
}

// ---- A made-up sheet: noise, with the places' numbers taken from it -------------------------------------------------------------------------------

struct Sheet {
    UINT w, h;
    DXGI_FORMAT format;
    icons::Format f;
    std::vector<uint8_t> bytes;
    icons::Atlas atlas;
};
std::vector<uint8_t> Blocks(const Sheet& s, const icons::Rect& whole) {
    const size_t row = s.w / s.f.block * static_cast<size_t>(s.f.bytes), n = whole.w / s.f.block * static_cast<size_t>(s.f.bytes);
    std::vector<uint8_t> out;
    for (uint32_t y = 0; y < whole.h / s.f.block; ++y) {
        const auto from = s.bytes.begin() + static_cast<ptrdiff_t>((whole.y / s.f.block + y) * row + whole.x / s.f.block * s.f.bytes);
        out.insert(out.end(), from, from + static_cast<ptrdiff_t>(n));
    }
    return out;
}
Sheet MakeSheet(UINT w, UINT h, DXGI_FORMAT format, uint32_t seed, const std::vector<icons::Place>& places) {
    Sheet s{w, h, format, icons::FormatOf(format), {}, {w, h, static_cast<uint32_t>(format), places}};
    s.bytes.resize(static_cast<size_t>(w / s.f.block) * (h / s.f.block) * s.f.bytes);
    for (uint8_t& b : s.bytes) seed = seed * 1664525 + 1013904223, b = static_cast<uint8_t>(seed >> 24);
    for (icons::Place& p : s.atlas.places) {
        const auto b = Blocks(s, icons::Whole(p.at, s.f.block));
        if (!p.hash) p.hash = icons::Hash(b.data(), b.size());
    }
    return s;
}
constexpr uint64_t kWrong = 0xBADBADBADull;  // the number of a place whose bytes are not the ones expected
// The sheet as it should be now: ours at every place that has one, the game's everywhere else. `ours`: how many.
std::vector<uint8_t> Wanted(const Sheet& s, art::Context context, art::Family family, int* ours = nullptr) {
    std::vector<uint8_t> all = s.bytes;
    const size_t row = s.w / s.f.block * static_cast<size_t>(s.f.bytes);
    for (const icons::Place& p : s.atlas.places) {
        if (p.hash == kWrong) continue;
        const auto c = p.side == icons::Side::Menu ? art::Context::Menu : p.side == icons::Side::Play ? art::Context::Play : context;
        const auto b = icons::Paint(p, static_cast<uint32_t>(s.format), c, family);
        if (b.empty()) continue;
        if (ours) ++*ours;
        const icons::Rect whole = icons::Whole(p.at, s.f.block);
        const size_t line = whole.w / s.f.block * static_cast<size_t>(s.f.bytes);
        for (uint32_t y = 0; y < whole.h / s.f.block; ++y) std::memcpy(&all[(whole.y / s.f.block + y) * row + whole.x / s.f.block * static_cast<size_t>(s.f.bytes)], &b[y * line], line);
    }
    return all;
}

using art::Button;
constexpr auto kShader = static_cast<D3D12_RESOURCE_STATES>(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

struct Ended final : IUnknown {  // tells when a resource of the game's is really freed
    std::atomic<ULONG> refs{1};
    std::atomic<bool>* flag;
    explicit Ended(std::atomic<bool>* f) : flag(f) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** o) override {
        *o = this;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --refs;
        if (!n) {
            *flag = true;
            delete this;
        }
        return n;
    }
};
void Watch(ID3D12Resource* r, std::atomic<bool>* flag) {
    static const GUID id = {0x1234, 1, 2, {3, 4, 5, 6, 7, 8, 9, 10}};
    auto* e = new Ended(flag);
    r->SetPrivateDataInterface(id, e);
    e->Release();
}

Sheet Main() {
    return MakeSheet(512, 256, DXGI_FORMAT_BC7_UNORM, 7,
                     {{Button::A, {8, 8, 48, 48}}, {Button::B, {64, 8, 48, 48}}, {Button::X, {121, 10, 45, 43}}, {Button::View, {176, 8, 48, 48}},
                      {Button::LT, {232, 8, 64, 48}, kWrong}, {Button::B, {304, 8, 48, 48}, 0, icons::Side::Menu}, {Button::LStick, {360, 8, 96, 96}, 0, icons::Side::Auto, true}});
}

void Swap() {
    const Sheet bc7 = Main();
    const Sheet rgba = MakeSheet(300, 200, DXGI_FORMAT_R8G8B8A8_UNORM, 8, {{Button::Y, {3, 5, 31, 33}}, {Button::X, {40, 5, 32, 32}}});
    const Sheet bc3 = MakeSheet(256, 256, DXGI_FORMAT_BC3_UNORM_SRGB, 9, {{Button::RB, {16, 16, 64, 32}}});
    icons::Settings set;
    set.on = true;
    set.atlases = {bc7.atlas, rgba.atlas, bc3.atlas};
    {
        auto early = Texture(bc7.w, bc7.h, bc7.format, D3D12_RESOURCE_STATE_COMMON);
        Present();
        Check(!icons::Armed() && !icons::GetStats().textures && !g_owned && !g_event && !g_written, "without the file: nothing is followed, held or recorded");
    }
    icons::SetSources([] { return g_play; }, [] { return g_family; });
    icons::StartWith(set);

    // Three ways a game brings a texture up: barriers; the copy queue without any; made in a read state and turned for the copy.
    auto a = Texture(bc7.w, bc7.h, DXGI_FORMAT_BC7_TYPELESS, D3D12_RESOURCE_STATE_COPY_DEST);
    auto b = Texture(rgba.w, rgba.h, rgba.format, D3D12_RESOURCE_STATE_COMMON);
    auto c = Texture(bc3.w, bc3.h, bc3.format, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    auto other = Texture(128, 128, bc3.format, D3D12_RESOURCE_STATE_COMMON);
    auto target = Texture(rgba.w, rgba.h, rgba.format, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    Check(icons::GetStats().textures == 3, "of five textures the three in the table are followed, once each");
    Fill(a.Get(), bc7.bytes, D3D12_RESOURCE_STATE_COPY_DEST, kShader);
    Fill(b.Get(), rgba.bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COMMON, true);
    Fill(c.Get(), bc3.bytes, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    for (int i = 0; i < 5; ++i) Present();
    Check(!icons::GetStats().copies, "nothing is read in the frames right after an upload");
    int ours = 0;
    auto wantA = Wanted(bc7, art::Context::Menu, g_family, &ours);
    const auto wantB = Wanted(rgba, art::Context::Menu, g_family, &ours), wantC = Wanted(bc3, art::Context::Menu, g_family, &ours);
    const bool there = Until([&] { return icons::GetStats().shown == static_cast<uint32_t>(ours); });
    icons::Stats s = icons::GetStats();
    char line[200];
    std::snprintf(line, sizeof(line), "in a menu: %u of the 10 places known, %u with a picture of ours (wanted %d), %llu lists", s.known, s.shown, ours, static_cast<unsigned long long>(s.copies));
    Check(there && s.known == 9, line);
    Check(Read(a.Get(), kShader) == wantA, "BC7: ours at the places, every other block as the game made it; the place with other bytes and View untouched");
    Check(Read(b.Get(), D3D12_RESOURCE_STATE_COMMON) == wantB, "RGBA8, from the copy queue");
    Check(Read(c.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) == wantC, "BC3");

    g_play = true;
    const uint64_t before = icons::GetStats().copies;
    Present();
    Wait(g.queue.Get());
    s = icons::GetStats();
    Check(s.copies == before + 1, "play begins: one list");
    Check(Read(a.Get(), kShader) == Wanted(bc7, art::Context::Play, g_family) && Read(b.Get(), D3D12_RESOURCE_STATE_COMMON) == Wanted(rgba, art::Context::Play, g_family), "... and at that Present B and X are play's; the one marked `menu` is not");
    Check(wantA != Wanted(bc7, art::Context::Play, g_family), "... which is another picture than a menu's");

    LARGE_INTEGER t0, t1, hz;
    QueryPerformanceFrequency(&hz);
    QueryPerformanceCounter(&t0);
    for (int i = 0; i < 20000; ++i) Present();
    QueryPerformanceCounter(&t1);
    const double us = static_cast<double>(t1.QuadPart - t0.QuadPart) * 1e6 / static_cast<double>(hz.QuadPart) / 20000;
    std::snprintf(line, sizeof(line), "20000 frames in which nothing changes: no list, %.2f microseconds each (debug layer on)", us);
    Check(icons::GetStats().copies == s.copies && us < 50, line);
    D3D12_RESOURCE_BARRIER bar{};
    bar.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    bar.Transition = {other.Get(), 0, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST};
    QueryPerformanceCounter(&t0);
    for (int i = 0; i < 1000000; ++i) icons::OnBarrier(1, &bar);
    QueryPerformanceCounter(&t1);
    const double ns = static_cast<double>(t1.QuadPart - t0.QuadPart) * 1e9 / static_cast<double>(hz.QuadPart) / 1e6;
    std::snprintf(line, sizeof(line), "a barrier of another texture: %.1f ns", ns);
    Check(ns < 1000, line);

    g_family = art::Family::Index;
    wantA = Wanted(bc7, art::Context::Play, g_family);
    Check(wantA != Wanted(bc7, art::Context::Play, art::Family::Touch) && Until([&] { return Read(a.Get(), kShader) == wantA; }), "other controllers in the hands: their pictures");
    Check(Until([&] { return Read(b.Get(), D3D12_RESOURCE_STATE_COMMON) == Wanted(rgba, art::Context::Play, g_family); }), "... in every texture");
    Check(Until([&] { return Read(c.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) == Wanted(bc3, art::Context::Play, g_family); }), "... and in this one, whose picture may be the same");

    icons::Settings off = set;
    off.on = false;
    icons::Use(off);
    Present();
    Wait(g.queue.Get());
    Check(Read(a.Get(), kShader) == bc7.bytes && Read(b.Get(), D3D12_RESOURCE_STATE_COMMON) == rgba.bytes && Read(c.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) == bc3.bytes, "off: every byte of the game's is back");
    set.side = icons::Side::Menu;
    icons::Use(set);
    Present();
    Wait(g.queue.Get());
    Check(Read(a.Get(), kShader) == Wanted(bc7, art::Context::Menu, g_family), "on with the word menu: a menu's meaning in play too, at the next Present");
    set.side = icons::Side::Auto;
    icons::Use(set);

    // The game loads its texture again, then another one's picture into it, then its own again.
    g_play = false;
    Fill(a.Get(), bc7.bytes, kShader, kShader);
    Check(Read(a.Get(), kShader) == bc7.bytes, "the game writes the texture again");
    wantA = Wanted(bc7, art::Context::Menu, g_family);
    Check(Until([&] { return Read(a.Get(), kShader) == wantA; }), "... and ours come back");
    const Sheet others = MakeSheet(512, 256, DXGI_FORMAT_BC7_UNORM, 77, {});
    Fill(a.Get(), others.bytes, kShader, kShader);
    for (int i = 0; i < 60; ++i) Present(), Wait(g.queue.Get()), Sleep(2);
    Check(Read(a.Get(), kShader) == others.bytes, "another picture of the same size in it: left alone");
    Fill(a.Get(), bc7.bytes, kShader, kShader);
    Check(Until([&] { return Read(a.Get(), kShader) == wantA; }), "its own again: ours again");

    // Freed: we hold it, and let go at the next Present after the game did.
    std::atomic<bool> ended{false};
    Watch(a.Get(), &ended);
    a.Reset();
    Check(!ended, "the game lets go of a texture: it is still alive");
    Until([&] { return ended.load(); });
    Check(ended && icons::GetStats().textures == 2, "... and freed within a few Presents");
    a = Texture(bc7.w, bc7.h, bc7.format, D3D12_RESOURCE_STATE_COPY_DEST);
    Fill(a.Get(), bc7.bytes, D3D12_RESOURCE_STATE_COPY_DEST, kShader);
    Check(Until([&] { return Read(a.Get(), kShader) == wantA; }), "loaded anew: ours in the new one");
    // Never seen written (a hook missed it): looked at after a while all the same.
    b.Reset();
    b = Texture(rgba.w, rgba.h, rgba.format, D3D12_RESOURCE_STATE_COMMON);
    const auto keep = g_written;
    g_written = nullptr;
    Fill(b.Get(), rgba.bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COMMON, true);
    g_written = keep;
    Check(Until([&] { return Read(b.Get(), D3D12_RESOURCE_STATE_COMMON) == Wanted(rgba, art::Context::Menu, g_family); }), "a texture whose filling was not seen");
    // Freed at every stage of ours.
    for (int i = 0; i < 40; ++i) {
        auto t = Texture(bc3.w, bc3.h, bc3.format, D3D12_RESOURCE_STATE_COPY_DEST);
        Fill(t.Get(), bc3.bytes, D3D12_RESOURCE_STATE_COPY_DEST, kShader);
        for (int k = 0; k < 6 + i % 7; ++k) Present();
        Wait(g.queue.Get());
    }
    Check(Until([&] { return icons::GetStats().textures == 3; }), "forty textures freed at every stage: none is held on to");
    Check(g_owned && !g_own, "our lists are recorded inside listmirror::OwnLists");
    g_family = art::Family::Touch;
}

// ---- A made-up menu, drawn ---------------------------------------------------------------------------------------------------------------------------

struct Vertex {
    float x, y, u, v;
};
struct Menu {
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pso;
    ComPtr<ID3D12DescriptorHeap> heap, rtv;
    ComPtr<ID3D12Resource> vb, ib, cb;
    UINT inc = 0;
} m;

bool OpenMenu() {
    g.screen = Texture(kW, kH, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    HMODULE dll = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto compile = dll ? reinterpret_cast<pD3DCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
    if (!compile) return false;
    const char* hlsl =
        "cbuffer C : register(b0) { float4 tint; }  Texture2D t : register(t0); SamplerState s : register(s0);\n"
        "void vs(float2 p : POSITION, float2 u : TEXCOORD, out float4 o : SV_Position, out float2 uv : TEXCOORD) { o = float4(p, 0, 1); uv = u; }\n"
        "float4 ps(float4 o : SV_Position, float2 uv : TEXCOORD) : SV_Target { return t.Sample(s, uv) * tint; }\n";
    ComPtr<ID3DBlob> vs, ps, sig, err;
    if (FAILED(compile(hlsl, std::strlen(hlsl), nullptr, nullptr, nullptr, "vs", "vs_5_0", 0, 0, &vs, &err)) || FAILED(compile(hlsl, std::strlen(hlsl), nullptr, nullptr, nullptr, "ps", "ps_5_0", 0, 0, &ps, &err))) return false;
    // The texture stands second in its table, as an engine's own layout might have it.
    const D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 1};
    D3D12_ROOT_PARAMETER p[2]{};
    p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    p[1].DescriptorTable = {1, &range};
    D3D12_STATIC_SAMPLER_DESC smp{};
    smp.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
    smp.AddressU = smp.AddressV = smp.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    smp.MaxLOD = 100;
    const D3D12_ROOT_SIGNATURE_DESC rd{2, p, 1, &smp, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
    if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err)) || FAILED(g.device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&m.root)))) return false;
    rv::iconprobe::OnRootSignature(m.root.Get(), sig->GetBufferPointer(), sig->GetBufferSize());
    const D3D12_INPUT_ELEMENT_DESC in[] = {{"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}, {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = m.root.Get();
    pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()}, pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    pd.BlendState.RenderTarget[0] = {TRUE, FALSE, D3D12_BLEND_SRC_ALPHA, D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_OP_ADD, D3D12_BLEND_ONE, D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_OP_ADD, D3D12_LOGIC_OP_NOOP, 15};
    pd.SampleMask = ~0u;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID, pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.InputLayout = {in, 2};
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1, pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM, pd.SampleDesc.Count = 1;
    if (FAILED(g.device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&m.pso)))) return false;
    D3D12_DESCRIPTOR_HEAP_DESC h{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 16, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    g.device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&m.heap));
    m.inc = g.device->GetDescriptorHandleIncrementSize(h.Type);
    rv::iconprobe::OnHeap(m.heap.Get(), h, m.inc);
    h = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    g.device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&m.rtv));
    g.device->CreateRenderTargetView(g.screen.Get(), nullptr, m.rtv->GetCPUDescriptorHandleForHeapStart());
    const uint16_t quad[6] = {0, 1, 2, 2, 1, 3};
    m.ib = Buffer(D3D12_HEAP_TYPE_UPLOAD, sizeof(quad), quad, true);
    const std::vector<float> tint(1024, 1.0f);
    m.cb = Buffer(D3D12_HEAP_TYPE_UPLOAD, tint.size() * 4, tint.data(), true);
    m.vb = Buffer(D3D12_HEAP_TYPE_UPLOAD, 65536, nullptr, true);
    return true;
}
D3D12_CPU_DESCRIPTOR_HANDLE Slot(UINT slot) {
    D3D12_CPU_DESCRIPTOR_HANDLE h = m.heap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(slot) * m.inc;
    return h;
}
void View(ID3D12Resource* r, DXGI_FORMAT f, UINT slot, bool tell = true) {
    D3D12_SHADER_RESOURCE_VIEW_DESC d{};
    d.Format = f, d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D, d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING, d.Texture2D.MipLevels = 1;
    g.device->CreateShaderResourceView(r, &d, Slot(slot));
    if (tell) rv::iconprobe::OnSrv(r, &d, Slot(slot));
}

struct Quad {
    float x, y;          // on the screen, in pixels
    icons::Rect from;    // in the texture
    UINT w, h, slot;     // the texture's size, and its view's
};
// One frame of the menu: every quad with its own table and constants, as the game's UI was seen to draw.
void DrawMenu(const std::vector<Quad>& quads) {
    std::vector<Vertex> v;
    for (const Quad& q : quads)
        for (int k = 0; k < 4; ++k) {
            const uint32_t dx = k & 1 ? q.from.w : 0, dy = k & 2 ? q.from.h : 0;
            v.push_back({(q.x + static_cast<float>(dx)) / (kW / 2.0f) - 1, 1 - (q.y + static_cast<float>(dy)) / (kH / 2.0f), static_cast<float>(q.from.x + dx) / static_cast<float>(q.w), static_cast<float>(q.from.y + dy) / static_cast<float>(q.h)});
        }
    void* p = nullptr;
    m.vb->Map(0, nullptr, &p);
    std::memcpy(p, v.data(), v.size() * sizeof(Vertex));
    m.vb->Unmap(0, nullptr);
    ID3D12GraphicsCommandList* const l = g.list.Get();
    const auto tell = [&](int kind, const lm::IconArgs& a) {
        if (g_event) g_event(l, kind, a);
    };
    Begin();
    Turn(l, g.screen.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = m.rtv->GetCPUDescriptorHandleForHeapStart();
    const float blue[4] = {0, 0, 1, 1};
    l->ClearRenderTargetView(rtv, blue, 0, nullptr);
    l->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    g_ui = true;
    const D3D12_VIEWPORT vp{0, 0, static_cast<float>(kW), static_cast<float>(kH), 0, 1};
    const D3D12_RECT sc{0, 0, static_cast<LONG>(kW), static_cast<LONG>(kH)};
    l->RSSetViewports(1, &vp), l->RSSetScissorRects(1, &sc);
    ID3D12DescriptorHeap* heaps[] = {m.heap.Get()};
    l->SetDescriptorHeaps(1, heaps);
    l->SetGraphicsRootSignature(m.root.Get());
    tell(lm::kIconRootSig, {reinterpret_cast<uint64_t>(m.root.Get())});
    l->SetPipelineState(m.pso.Get());
    tell(lm::kIconPipeline, {reinterpret_cast<uint64_t>(m.pso.Get())});
    l->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    tell(lm::kIconTopology, {static_cast<uint64_t>(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST)});
    const D3D12_VERTEX_BUFFER_VIEW vv{m.vb->GetGPUVirtualAddress(), 65536, sizeof(Vertex)};
    l->IASetVertexBuffers(0, 1, &vv);
    tell(lm::kIconVertexBuffers, {0, 1, reinterpret_cast<uint64_t>(&vv)});
    const D3D12_INDEX_BUFFER_VIEW iv{m.ib->GetGPUVirtualAddress(), 12, DXGI_FORMAT_R16_UINT};
    l->IASetIndexBuffer(&iv);
    tell(lm::kIconIndexBuffer, {iv.BufferLocation, iv.SizeInBytes, static_cast<uint64_t>(iv.Format)});
    for (size_t i = 0; i < quads.size(); ++i) {
        D3D12_GPU_DESCRIPTOR_HANDLE t = m.heap->GetGPUDescriptorHandleForHeapStart();
        t.ptr += static_cast<UINT64>(quads[i].slot - 1) * m.inc;
        l->SetGraphicsRootDescriptorTable(1, t);
        tell(lm::kIconTable, {1, t.ptr});
        const uint64_t cb = m.cb->GetGPUVirtualAddress() + 256 * (i % 4);
        l->SetGraphicsRootConstantBufferView(0, cb);
        tell(lm::kIconCbv, {0, cb});
        l->DrawIndexedInstanced(6, 1, 0, static_cast<INT>(i * 4), 0);
        tell(lm::kIconDrawIndexed, {6, 1, 0, i * 4, 0});
    }
    g_ui = false;
    Turn(l, g.screen.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    Run();
}

std::string TextOf(const std::wstring& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
std::vector<std::string> Split(const std::string& s, char by) {
    std::vector<std::string> out;
    std::stringstream in(s);
    for (std::string x; std::getline(in, x, by);) out.push_back(x);
    return out;
}

// What the eye gets: our picture on blue, through Direct3D's own reading of the blocks.
void Drawn() {
    const Sheet sheet = Main();
    auto tex = Texture(sheet.w, sheet.h, sheet.format, D3D12_RESOURCE_STATE_COPY_DEST);
    Fill(tex.Get(), sheet.bytes, D3D12_RESOURCE_STATE_COPY_DEST, kShader);
    int ours = 0;
    (void)Wanted(sheet, art::Context::Menu, art::Family::Touch, &ours);
    Check(Until([&] { return icons::GetStats().shown == static_cast<uint32_t>(ours); }), "swap and probe together");
    View(tex.Get(), sheet.format, 3);
    const icons::Place& p = sheet.atlas.places[1];  // B
    const auto off = [&](art::Context c) {
        std::vector<uint8_t> px(static_cast<size_t>(p.at.w) * p.at.h * 4);
        art::Render(p.button, c, art::Family::Touch, static_cast<int>(p.at.w), static_cast<int>(p.at.h), px.data(), static_cast<size_t>(p.at.w) * 4, true);
        const auto all = Read(g.screen.Get(), D3D12_RESOURCE_STATE_PRESENT);
        double sum = 0;
        for (UINT y = 0; y < p.at.h; ++y)
            for (UINT x = 0; x < p.at.w; ++x)
                for (size_t k = 0; k < 3; ++k) {
                    const uint8_t* s = &px[(static_cast<size_t>(y) * p.at.w + x) * 4];
                    const double behind = k == 2 ? 255 : 0, is = all[((static_cast<size_t>(y) + 100) * kW + x + 200) * 4 + k], should = s[k] * s[3] / 255.0 + behind * (255 - s[3]) / 255.0;
                    sum += (is - should) * (is - should);
                }
        return std::sqrt(sum / (p.at.w * p.at.h * 3.0));
    };
    char line[160];
    for (const bool play : {false, true}) {
        g_play = play;
        Present();
        DrawMenu({{200, 100, p.at, sheet.w, sheet.h, 3}});
        const double right = off(play ? art::Context::Play : art::Context::Menu), other = off(play ? art::Context::Menu : art::Context::Play);
        std::snprintf(line, sizeof(line), "a draw of B %s: %.1f of 255 from our picture, %.1f from the other meaning's", play ? "in play" : "in a menu", right, other);
        Check(right < 6 && other > 3 * right, line);
    }
    g_play = false;
}

void Probe(const std::wstring& dir) {
    const Sheet one = MakeSheet(256, 128, DXGI_FORMAT_BC7_UNORM, 21, {}), two = MakeSheet(64, 64, DXGI_FORMAT_R8G8B8A8_UNORM, 22, {});
    auto a = Texture(one.w, one.h, one.format, D3D12_RESOURCE_STATE_COPY_DEST), b = Texture(two.w, two.h, two.format, D3D12_RESOURCE_STATE_COMMON);
    auto unused = Texture(32, 32, two.format, D3D12_RESOURCE_STATE_COMMON);
    Fill(a.Get(), one.bytes, D3D12_RESOURCE_STATE_COPY_DEST, kShader);
    Fill(b.Get(), two.bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COMMON, true);
    View(a.Get(), one.format, 5), View(b.Get(), two.format, 6), View(unused.Get(), two.format, 7);
    // The second one's view comes by a copy, as engines fill their heaps.
    View(b.Get(), two.format, 9, false);
    rv::iconprobe::OnCopyDescriptor(1, Slot(9), Slot(6));
    const std::vector<Quad> menu = {{20, 20, {16, 32, 48, 48}, one.w, one.h, 5}, {90, 20, {0, 0, 64, 64}, two.w, two.h, 9}, {200, 50, {64, 0, 32, 32}, one.w, one.h, 5}};
    std::wstring run;
    WIN32_FIND_DATAW f;
    if (const HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &f); h != INVALID_HANDLE_VALUE) {
        do
            if (f.cFileName[0] != L'.' && (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) run = std::max(run, dir + L"\\" + f.cFileName + L"\\");
        while (FindNextFileW(h, &f));
        FindClose(h);
    }
    Check(!run.empty(), "the probe made a folder of its own for this run");
    const auto lines = [&](const wchar_t* name) { return Split(TextOf(run + name), '\n'); };
    for (int i = 0; i < 900 && (lines(L"shots.csv").size() < 2 || lines(L"textures.csv").size() < 3); ++i) DrawMenu(menu), Present(), Sleep(2);
    const auto tex = lines(L"textures.csv");
    Check(tex.size() == 3, "two textures came home, the one never drawn with did not");
    int right = 0;
    std::string idA, idB;
    for (size_t i = 1; i < tex.size(); ++i) {
        const auto c = Split(tex[i], ',');
        if (c.size() < 13) continue;
        const Sheet& s = c[1] == "256" ? one : two;
        (c[1] == "256" ? idA : idB) = c[0];
        char hash[20];
        std::snprintf(hash, sizeof(hash), "%016llx", static_cast<unsigned long long>(icons::Hash(s.bytes.data(), s.bytes.size())));
        const std::string dds = TextOf(run + std::wstring(c[12].begin(), c[12].end()));
        uint32_t head[37] = {};
        if (dds.size() > sizeof(head)) std::memcpy(head, dds.data(), sizeof(head));
        right += c[11] == hash && dds.size() == sizeof(head) + s.bytes.size() && !std::memcmp(dds.data() + sizeof(head), s.bytes.data(), s.bytes.size()) && head[4] == s.w && head[3] == s.h && head[32] == static_cast<uint32_t>(s.format) &&
                 c[9] == "1";
    }
    Check(right == 2, "... each byte for byte in a DDS file, with its number, and the one write seen");
    const auto shot = lines(L"shot_000_draws.csv");
    const std::string bin = TextOf(run + L"shot_000.bin");
    Check(shot.size() == 4 && !bin.empty(), "the menu's three draws, in their order");
    right = 0;
    for (size_t i = 1; i < shot.size() && i <= menu.size(); ++i) {
        const auto c = Split(shot[i], ',');
        if (c.size() < 20) continue;
        const Quad& q = menu[i - 1];
        // The texture, and its rectangle worked out from the bytes brought home: vertices "0=from:bytes/stride+skipped", indices "from:bytes/size".
        unsigned long long vFrom = 0, vBytes = 0, skipped = 0, iFrom = 0, iBytes = 0;
        unsigned stride = 0, size = 0;
        const bool parsed = std::sscanf(c[12].c_str(), "0=%llu:%llu/%u+%llu", &vFrom, &vBytes, &stride, &skipped) == 4 && std::sscanf(c[13].c_str(), "%llu:%llu/%u", &iFrom, &iBytes, &size) == 3;
        if (!parsed || c[8] != (q.w == one.w ? idA : idB) || stride != sizeof(Vertex) || size != 2 || iBytes != 12 || iFrom + 12 > bin.size()) continue;
        uint16_t index[6];
        std::memcpy(index, bin.data() + iFrom, 12);
        float u0 = 9, v1 = -9, x0 = 9;
        for (const uint16_t k : index) {
            Vertex v;
            const unsigned long long at = vFrom + (static_cast<unsigned long long>(k) + static_cast<unsigned long long>(std::stoi(c[18]))) * stride - skipped;
            if (at + sizeof(v) > bin.size()) break;
            std::memcpy(&v, bin.data() + at, sizeof(v));
            u0 = std::min(u0, v.u), v1 = std::max(v1, v.v), x0 = std::min(x0, v.x);
        }
        right += std::fabs(u0 * static_cast<float>(q.w) - static_cast<float>(q.from.x)) < 0.01f && std::fabs(v1 * static_cast<float>(q.h) - static_cast<float>(q.from.y + q.from.h)) < 0.01f && std::fabs((x0 + 1) * kW / 2 - q.x) < 0.01f &&
                 c[11].find(':') != std::string::npos && c[7] == "POSITION0@0.0:16|TEXCOORD0@0.8:16";
    }
    Check(right == 3, "... and from their bytes the texture, the rectangle in it and the place on the screen of each");
    const std::string bmp = TextOf(run + L"shot_000_back.bmp");
    Check(bmp.size() == 54 + (kW * 3 + 3) / 4 * 4 * kH && static_cast<uint8_t>(bmp[54]) == 255 && !bmp[56], "the screen as a picture, blue at its corner");
    // Another menu: another screen, once.
    const std::vector<Quad> second = {{20, 20, {16, 32, 48, 48}, one.w, one.h, 5}};
    for (int i = 0; i < 900 && lines(L"shots.csv").size() < 3; ++i) DrawMenu(second), Present(), Sleep(2);
    const size_t n = lines(L"shots.csv").size();
    for (int i = 0; i < 100; ++i) DrawMenu(second), Present();
    Sleep(50);
    Check(n == 3 && lines(L"shots.csv").size() == 3, "other textures on the screen: one more screen, and no more after it");
    rv::iconprobe::OnFileSaved();
    for (int i = 0; i < 900 && lines(L"shots.csv").size() < 4; ++i) DrawMenu(second), Present(), Sleep(2);
    Check(lines(L"shots.csv").size() == 4, "the file saved: one more");
    // A menu out of the same textures, held for three seconds: the garage and the assembly may be two such.
    const std::vector<Quad> third = {second[0], {90, 20, {64, 0, 32, 32}, one.w, one.h, 5}};
    const ULONGLONG from = GetTickCount64();
    while (GetTickCount64() - from < 3000 && lines(L"shots.csv").size() < 5) DrawMenu(third), Present(), Sleep(2);
    char took[120];
    std::snprintf(took, sizeof(took), "another menu of the same textures, held for three seconds: a screen of its own, after %.1f s", static_cast<double>(GetTickCount64() - from) / 1000);
    Check(lines(L"shots.csv").size() == 5 && lines(L"shot_003_draws.csv").size() == 3, took);
    std::atomic<bool> ended{false};
    Watch(a.Get(), &ended);
    for (int i = 0; i < 20 && !ended; ++i) {
        if (i == 5) a.Reset();
        Present();
        Wait(g.queue.Get());
    }
    Check(ended, "the probe holds nothing of the game's");
    std::printf("      the probe's files: %ls\n", run.c_str());
}

}  // namespace

int main(int argc, char** argv) {
    if (!Open()) {
        std::printf("SKIP: no software Direct3D 12 device\n");
        return 0;
    }
    Swap();
    rv::iconprobe::Start(L"");
    Check(!rv::iconprobe::On() && !g_event, "no probe without its word");
    icons::Settings set;
    set.probe = set.dump = true;
    char temp[MAX_PATH];
    GetTempPathA(MAX_PATH, temp);
    set.folder = argc > 1 ? argv[1] : std::string(temp) + "rubiconvr_icon_selftest_" + std::to_string(GetCurrentProcessId());
    icons::Use(set);
    rv::iconprobe::Start(L"");
    Check(rv::iconprobe::On() && g_event && Logged("what the UI draws with goes to"), "probe dump: on");
    if (!OpenMenu()) {
        std::printf("FAIL: the menu's pipeline\n");
        return 1;
    }
    Probe(std::wstring(set.folder.begin(), set.folder.end()));
    set.on = true;
    icons::Use(set);
    Drawn();
    const int errors = Errors();
    Check(errors <= 0, errors < 0 ? "(no debug layer here)" : "Direct3D's debug layer: no error, no warning");
    if (g_failures)
        for (const std::string& l : g_log) std::printf("      log: %s\n", l.c_str());
    if (argc < 2 && !g_failures) {  // nobody asked to look at them
        std::error_code ignored;
        std::filesystem::remove_all(set.folder, ignored);
    }
    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    std::fflush(stdout);
    TerminateProcess(GetCurrentProcess(), g_failures ? 1 : 0);  // the probe's thread is still in its loop
}
