// `cut` (docs/GPU-COST.md): what an eye never sees of the image is not drawn. The sums (src/nstereo/EyeCut.h), then the real
// list mirror (src/render/ListMirror.cpp) on Direct3D's software device: the game's list must fill exactly the left eye's
// part, its mirror exactly the right's, and nothing else may change.
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <utility>
#include <vector>

#include "nstereo/EyeCut.h"
#include "nstereo/ListNotes.h"
#include "render/ListMirror.h"

using Microsoft::WRL::ComPtr;
using namespace rv::nstereo;

namespace {

int g_failed = 0, g_checks = 0;
void Check(bool ok, const char* what) {
    ++g_checks;
    if (ok) return;
    ++g_failed;
    std::printf("FAIL: %s\n", what);
}
bool Is(const CutRect& r, int l, int t, int rr, int b) { return r.left == l && r.top == t && r.right == rr && r.bottom == b; }

void Sums() {
    // A Quest 3 at 2560x1440 with `fit width` (run 77): 2082 of 2560 columns, the left eye the left ones, the right the right.
    const KeptPart kept[2] = {{0, 0, 2082, 1440, 2560, 1440}, {478, 0, 2082, 1440, 2560, 1440}};
    const EyeCut c = MakeCut(kept, 48);
    Check(c.On() && Is(c.eye[0], 0, 0, 2130, 1440) && Is(c.eye[1], 430, 0, 2560, 1440), "the eyes' parts with a border of 48");
    Check(c.Spared(0) > 0.167 && c.Spared(0) < 0.169 && c.Spared(1) == c.Spared(0), "16.8 % spared");
    Check(Is(MakeCut(kept, 0).eye[0], 0, 0, 2082, 1440), "no border: the part itself");
    Check(!MakeCut(kept, 1024).On(), "a border over the whole image: off");
    const KeptPart whole[2] = {{0, 0, 2560, 1440, 2560, 1440}, {0, 0, 2560, 1440, 2560, 1440}};
    Check(!MakeCut(whole, 0).On(), "nothing to spare: off");
    KeptPart odd[2] = {kept[0], kept[1]};
    odd[1].imgW = 1920;
    Check(!MakeCut(odd, 48).On(), "two sizes: off");
    odd[1] = {600, 0, 2082, 1440, 2560, 1440};
    Check(!MakeCut(odd, 48).On(), "a part outside the image: off");
    odd[1] = {};
    Check(!MakeCut(odd, 48).On(), "nothing kept: off");
    const KeptPart rows[2] = {{0, 100, 2560, 1000, 2560, 1440}, {0, 100, 2560, 1000, 2560, 1440}};
    Check(Is(MakeCut(rows, 48).eye[1], 0, 52, 2560, 1148), "rows as well as columns");
    Check(Is(Intersect({0, 0, 10, 10}, {20, 0, 30, 10}), 0, 0, 0, 0), "apart: an empty scissor Direct3D takes");

    // The HUD's lists (`hudonce`), and a list's targets for `gputime`'s log.
    ListNotes n;
    Check(!n.HudOnly(), "a list that draws nothing is not the HUD's");
    n.uiPasses = 2;
    Check(n.HudOnly(), "only the HUD's texture: the HUD's");
    n.counts.indirect = 1;
    Check(!n.HudOnly(), "... with a bundle: not looked into, so not");
    n.counts.indirect = 0;
    n.otherWork = 1;
    Check(!n.HudOnly(), "... with other work: not");
    for (int i = 0; i < 3; ++i) n.Draws(2560, 1440, 26, true, false);
    n.Draws(2560, 1440, 26, true, true);
    Check(n.drawn.size() == 2 && n.drawn[0].times == 3 && n.drawn[1].times == 1, "the same target counted, another listed");
    n.Begin();
    Check(!n.uiPasses && !n.otherWork && n.drawn.empty(), "a new recording starts from nothing");

    CutState s;
    const CutRect full{0, 0, 2560, 1440};
    CutRect out[CutState::kMost];
    s.Reset(EyeCut{});
    Check(!s.Scissors(1, &full) && !s.Targets(true), "off: the game's own calls pass");
    s.Reset(c);
    Check(!s.Scissors(1, &full), "no screen-sized target yet: as asked");
    Check(s.Targets(true) && s.Count() == 1, "a screen-sized target: set again");
    s.Out(0, out);
    Check(Is(out[0], 0, 0, 2130, 1440), "the left eye's");
    s.Out(1, out);
    Check(Is(out[0], 430, 0, 2560, 1440), "the right eye's");
    Check(!s.Targets(true), "another one like it: nothing to do");
    Check(s.Targets(false), "a smaller target: set again");
    s.Out(1, out);
    Check(Is(out[0], 0, 0, 2560, 1440), "... as the game asked");
    s.Targets(true);
    const CutRect two[2] = {{0, 0, 100, 100}, {2400, 0, 2500, 100}};
    Check(s.Scissors(2, two) && s.Count() == 2, "two scissors");
    s.Out(0, out);
    Check(Is(out[0], 0, 0, 100, 100) && out[1].Empty(), "one within, one wholly outside the left eye's part");
    s.Forget();
    Check(!s.Targets(false) && !s.Targets(true), "after ClearState there are none to set");
}

constexpr UINT kW = 256, kH = 144;
std::map<uint64_t, std::pair<UINT, UINT>> g_sizes;
bool SizeOf(uint64_t handle, uint32_t* w, uint32_t* h) {
    const auto it = g_sizes.find(handle);
    if (it == g_sizes.end()) return false;
    *w = it->second.first;
    *h = it->second.second;
    return true;
}
uint64_t g_from = 0, g_to = 0;  // the VR UI's split, in small: a bind of the one goes to the other
bool Redirect(void*, unsigned n, const uint64_t* rtvs, bool, uint64_t, uint64_t* out) {
    if (!n || !g_from || rtvs[0] != g_from) return false;
    *out = g_to;
    return true;
}
// What the notes are told (`hudonce` tells the HUD's lists by it): binds of the HUD's texture, other binds, other work.
int g_uiBinds = 0, g_binds = 0;
uint32_t g_otherWork = 0;
const RootLayout* NoLayout(uint64_t) { return nullptr; }
void Begun(void*) { g_uiBinds = g_binds = 0; }
void Targets(void*, ListNotes*, unsigned, uint64_t, uint64_t, bool ui) { ++(ui ? g_uiBinds : g_binds); }
void Closed(const ListNotes& n) { g_otherWork = n.otherWork; }
const rv::listmirror::NoteHooks kHooks{&NoLayout, &Begun, &Targets, &Closed};
void Cleared(void*, uint64_t, const float*, unsigned) {}
void Drawn(void*) {}

struct Rig {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12CommandAllocator> alloc, readAlloc;
    ComPtr<ID3D12GraphicsCommandList> list, read;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pipe;
    ComPtr<ID3D12DescriptorHeap> rtvs;
    ComPtr<ID3D12Resource> target[3], back[3];  // the screen, half of it, the HUD's own (the screen's size)
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT print[3]{};
    D3D12_CPU_DESCRIPTOR_HANDLE rtv[3]{};
    UINT w[3] = {kW, kW / 2, kW}, h[3] = {kH, kH / 2, kH};
    uint64_t value = 0;

    void Wait() {
        queue->Signal(fence.Get(), ++value);
        HANDLE e = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        fence->SetEventOnCompletion(value, e);
        WaitForSingleObject(e, 60000);
        CloseHandle(e);
    }
    bool MakeList(ComPtr<ID3D12CommandAllocator>& a, ComPtr<ID3D12GraphicsCommandList>& l) {
        return SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a))) &&
               SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, a.Get(), nullptr, IID_PPV_ARGS(&l))) &&
               SUCCEEDED(l->Close());
    }
    bool Open() {
        // Without the debug layer: with it the lists' methods are the layer's own, not the runtime's the mirror hooks.
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter> warp;
        D3D12_COMMAND_QUEUE_DESC qd{};
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))) ||
            FAILED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) ||
            FAILED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue))) ||
            FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))))
            return false;
        static const char kCode[] =
            "float4 VS(uint i : SV_VertexID) : SV_Position { return float4(i == 1 ? 3 : -1, i == 2 ? 3 : -1, 0, 1); }"
            "float4 PS() : SV_Target { return 1; }";
        ComPtr<ID3DBlob> vs, ps, rs, err;
        if (FAILED(D3DCompile(kCode, sizeof(kCode) - 1, nullptr, nullptr, nullptr, "VS", "vs_5_0", 0, 0, &vs, &err)) ||
            FAILED(D3DCompile(kCode, sizeof(kCode) - 1, nullptr, nullptr, nullptr, "PS", "ps_5_0", 0, 0, &ps, &err)))
            return false;
        D3D12_ROOT_SIGNATURE_DESC rd{};
        if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &rs, &err)) ||
            FAILED(device->CreateRootSignature(0, rs->GetBufferPointer(), rs->GetBufferSize(), IID_PPV_ARGS(&root))))
            return false;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
        p.pRootSignature = root.Get();
        p.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        p.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        p.BlendState.RenderTarget[0].RenderTargetWriteMask = 15;
        p.SampleMask = ~0u;
        p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        p.NumRenderTargets = 1;
        p.RTVFormats[0] = DXGI_FORMAT_R8_UNORM;
        p.SampleDesc.Count = 1;
        if (FAILED(device->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&pipe)))) return false;
        D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 3, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        if (FAILED(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvs)))) return false;
        for (int i = 0; i < 3; ++i) {
            D3D12_RESOURCE_DESC d{};
            d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            d.Width = w[i];
            d.Height = h[i];
            d.DepthOrArraySize = 1;
            d.MipLevels = 1;
            d.Format = DXGI_FORMAT_R8_UNORM;
            d.SampleDesc.Count = 1;
            d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
                                                       IID_PPV_ARGS(&target[i]))))
                return false;
            UINT64 total = 0;
            device->GetCopyableFootprints(&d, 0, 1, 0, &print[i], nullptr, nullptr, &total);
            D3D12_RESOURCE_DESC b{};
            b.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            b.Width = total;
            b.Height = 1;
            b.DepthOrArraySize = 1;
            b.MipLevels = 1;
            b.SampleDesc.Count = 1;
            b.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            heap.Type = D3D12_HEAP_TYPE_READBACK;
            if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &b, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                       IID_PPV_ARGS(&back[i]))))
                return false;
            rtv[i] = rtvs->GetCPUDescriptorHandleForHeapStart();
            rtv[i].ptr += static_cast<SIZE_T>(i) * device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
            device->CreateRenderTargetView(target[i].Get(), nullptr, rtv[i]);
            g_sizes[rtv[i].ptr] = {w[i], h[i]};
        }
        return MakeList(alloc, list) && MakeList(readAlloc, read);
    }
    void Setup() {
        list->SetGraphicsRootSignature(root.Get());
        list->SetPipelineState(pipe.Get());
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    }
    // A new recording, every target cleared to black.
    void Begin() {
        alloc->Reset();
        list->Reset(alloc.Get(), nullptr);
        Setup();
        const float zero[4] = {};
        for (int i = 0; i < 3; ++i) list->ClearRenderTargetView(rtv[i], zero, 0, nullptr);
    }
    void To(int i) {
        list->OMSetRenderTargets(1, &rtv[i], FALSE, nullptr);
        const D3D12_VIEWPORT v{0, 0, static_cast<float>(w[i]), static_cast<float>(h[i]), 0, 1};
        list->RSSetViewports(1, &v);
    }
    void Scissor(LONG l, LONG t, LONG r, LONG b) {
        const D3D12_RECT s{l, t, r, b};
        list->RSSetScissorRects(1, &s);
    }
    void Draw() { list->DrawInstanced(3, 1, 0, 0); }
    void Run(ID3D12CommandList* l) {
        queue->ExecuteCommandLists(1, &l);
        Wait();
    }
    // Whether target i is white exactly within the rectangle and black outside it.
    bool White(int i, int l, int t, int r, int b) {
        const rv::listmirror::OwnLists own;
        readAlloc->Reset();
        read->Reset(readAlloc.Get(), nullptr);
        auto turn = [&](D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
            D3D12_RESOURCE_BARRIER x{};
            x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            x.Transition = {target[i].Get(), 0, from, to};
            read->ResourceBarrier(1, &x);
        };
        turn(D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION to{}, from{};
        to.pResource = back[i].Get();
        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint = print[i];
        from.pResource = target[i].Get();
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        read->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        turn(D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        read->Close();
        Run(read.Get());
        void* p = nullptr;
        if (FAILED(back[i]->Map(0, nullptr, &p))) return false;
        int wrong = 0;
        for (int y = 0; y < static_cast<int>(h[i]); ++y)
            for (int x = 0; x < static_cast<int>(w[i]); ++x) {
                const bool in = x >= l && x < r && y >= t && y < b;
                wrong += static_cast<const uint8_t*>(p)[y * print[i].Footprint.RowPitch + x] != (in ? 255 : 0);
            }
        back[i]->Unmap(0, nullptr);
        if (wrong) std::printf("      target %d: %d pixels are not as they must be\n", i, wrong);
        return !wrong;
    }
};

void Mirrored() {
    Rig g;
    if (!g.Open()) {
        std::printf("FAIL: no software device\n");
        ++g_failed;
        return;
    }
    namespace lm = rv::listmirror;
    Check(lm::Install(g.device.Get()), "the list methods are hooked");
    lm::SetTargetHooks(&Redirect, &Cleared, &Drawn);
    lm::SetNoteHooks(&kHooks);
    lm::SetOn(true);
    const KeptPart kept[2] = {{0, 0, 200, kH, kW, kH}, {56, 0, 200, kH, kW, kH}};
    lm::SetCut(MakeCut(kept, 8), &SizeOf);  // columns 0..208 and 48..256

    // Runs the game's list and looks, then its mirror, and looks again.
    auto both = [&](const char* what, auto left, auto right) {
        Check(SUCCEEDED(g.list->Close()), what);
        void* m = lm::Take(g.list.Get());
        Check(m != nullptr, "the list has its mirror");
        g.Run(g.list.Get());
        Check(left(), what);
        if (!m) return;
        g.Run(static_cast<ID3D12CommandList*>(m));
        Check(right(), what);
        lm::Release(&m, 1, g.fence.Get(), g.value);
    };
    const int W = kW, H = kH;

    g.Begin();
    g.To(0);
    g.Scissor(0, 0, W, H);
    g.Draw();
    both("a list no frame has had yet is drawn whole", [&] { return g.White(0, 0, 0, W, H); }, [&] { return g.White(0, 0, 0, W, H); });

    g.Begin();
    g.To(0);
    g.Scissor(0, 0, W, H);
    g.Draw();
    both("each eye its own part", [&] { return g.White(0, 0, 0, 208, H); }, [&] { return g.White(0, 48, 0, W, H); });

    // Scissors first, targets after; a smaller target whole; and back to the screen without new scissors.
    g.Begin();
    g.Scissor(0, 0, W, H);
    g.To(1);
    g.Draw();
    g.To(0);
    g.Draw();
    both("the scissors before the targets", [&] { return g.White(0, 0, 0, 208, H) && g.White(1, 0, 0, W / 2, H / 2); },
         [&] { return g.White(0, 48, 0, W, H) && g.White(1, 0, 0, W / 2, H / 2); });
    g.Begin();
    g.To(0);
    g.Scissor(0, 0, W, H);
    g.To(1);
    g.Draw();
    both("from the screen to a smaller target: whole again", [&] { return g.White(1, 0, 0, W / 2, H / 2) && g.White(0, 0, 0, 0, 0); },
         [&] { return g.White(1, 0, 0, W / 2, H / 2) && g.White(0, 0, 0, 0, 0); });

    // The game's own small scissor: kept, and cut where it reaches out of the eye's part.
    g.Begin();
    g.To(0);
    g.Scissor(20, 10, 240, 50);
    g.Draw();
    both("the game's own scissor", [&] { return g.White(0, 20, 10, 208, 50); }, [&] { return g.White(0, 48, 10, 240, 50); });
    g.Begin();
    g.To(0);
    g.Scissor(220, 0, 250, H);
    g.Draw();
    both("one the left eye never sees", [&] { return g.White(0, 0, 0, 0, 0); }, [&] { return g.White(0, 220, 0, 250, H); });

    // The VR UI's split: the HUD goes to its own texture, of the screen's size, and must stay whole.
    g_from = g.rtv[0].ptr;
    g_to = g.rtv[2].ptr;
    g.Begin();
    g.To(0);
    g.Scissor(0, 0, W, H);
    g.Draw();
    Check(g_uiBinds == 1 && !g_binds, "a bind of the HUD's texture is told as one");
    both("the HUD's own texture is drawn whole", [&] { return !g_otherWork && g.White(2, 0, 0, W, H) && g.White(0, 0, 0, 0, 0); },
         [&] { return g.White(2, 0, 0, W, H); });
    g_from = 0;

    // What `hudonce` must not take for the HUD's: a picture copied; an upload is.
    g.Begin();
    g.To(1);
    Check(g_binds == 1 && !g_uiBinds, "another bind is told as itself");
    auto turn = [&](int i, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition = {g.target[i].Get(), 0, from, to};
        g.list->ResourceBarrier(1, &b);
    };
    turn(0, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
    turn(2, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION to{}, from{};
    to.pResource = g.target[2].Get();
    from.pResource = g.target[0].Get();
    to.Type = from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    g.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    g.list->CopyResource(g.target[2].Get(), g.target[0].Get());
    turn(0, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    turn(2, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_RENDER_TARGET);
    both("a list with copies", [&] { return g_otherWork == 2 && g.White(2, 0, 0, 0, 0); }, [&] { return g.White(2, 0, 0, 0, 0); });

    // ClearState: no scissors, no targets; what follows is cut again.
    g.Begin();
    g.To(0);
    g.Scissor(0, 0, W, H);
    g.list->ClearState(nullptr);
    g.Setup();
    g.To(0);
    g.Scissor(0, 0, W, H);
    g.Draw();
    both("after ClearState", [&] { return g.White(0, 0, 0, 208, H); }, [&] { return g.White(0, 48, 0, W, H); });

    // Turned off while a list is recorded: that list stays cut to its end, the next is whole.
    g.Begin();
    lm::SetCut(EyeCut{}, &SizeOf);
    g.To(0);
    g.Scissor(0, 0, W, H);
    g.Draw();
    both("a recording keeps the cut it began with", [&] { return g.White(0, 0, 0, 208, H); }, [&] { return g.White(0, 48, 0, W, H); });
    g.Begin();
    g.To(0);
    g.Scissor(0, 0, W, H);
    g.Draw();
    both("off: whole images", [&] { return g.White(0, 0, 0, W, H); }, [&] { return g.White(0, 0, 0, W, H); });

    Check(g.device->GetDeviceRemovedReason() == S_OK, "the device is still there");
    lm::SetOn(false);
}

}  // namespace

int main() {
    Sums();
    Mirrored();
    std::printf("%s: %d of %d checks passed\n", g_failed ? "FAILED" : "ok", g_checks - g_failed, g_checks);
    return g_failed ? 1 : 0;
}
