// The game's own sword effect (src/effect, docs/SWORD-EFFECT.md): the words, which pipelines stand out around an attack, what
// a number of an object is, where a buffer names a place, when the game cuts, a pipeline stream's walk; and the game's list of effects, on
// a fake memory laid out as 1.9.0.0 has it. Run: build\bin\sword_effect_selftest.exe
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "bridge/SfxObjects.h"
#include "bridge_fake.h"
#include "effect/DrawAgain.h"
#include "effect/EffectMath.h"
#include "effect/KeepAlive.h"
#include "effect/PipelineBook.h"

using namespace rv::effect;
namespace vrik = rv::vrik;
namespace camwrite = rv::camwrite;
using bridgetest::Check;
namespace br = rv::bridge;
namespace sfx = rv::bridge::sfx;
namespace at = rv::bridge::sfx::at;

namespace {

uint32_t Bits(float f) {
    uint32_t v;
    std::memcpy(&v, &f, 4);
    return v;
}

void TestWords() {
    Words w = ParseWords("");
    Check(!w.probe && !w.on && w.way == Way::Draws && w.size == 1, "words: an empty file asks for nothing");
    w = ParseWords("\xEF\xBB\xBFprobe\r\n# on\r\nway memory\r\nmove 0.5 -1 2\r\nturn 10 20 900\r\nsize 0\r\nlog\r\n");
    Check(w.probe && !w.on && w.log && w.way == Way::Memory, "words: a file with a mark in front, carriage returns and a comment");
    Check(w.move[0] == 0.5f && w.move[1] == -1 && w.move[2] == 2 && w.turn[2] == 360 && w.size == 0.05f, "words: numbers, held in their range");
    w = ParseWords("on\nprobe\noff\n");
    Check(!w.on && !w.probe, "words: off after the others is off");
    w = ParseWords("prob\nmove x y\n");
    const Words k = ParseWords("on\nway memory\nkeep library+0x34\nkeep child+90 1.5\nid 620000 7\nat 0.3\nhold 5\nkeep node+0x35\n");
    Check(k.keeps == 2 && k.keep[0].part == Part::Library && k.keep[0].off == 0x34 && !k.keep[0].given && k.keep[1].part == Part::Child && k.keep[1].off == 0x90 && k.keep[1].given &&
              k.keep[1].value == 1.5f && k.ids == 2 && k.id[1] == 7 && k.at == 0.3f && k.hold == 5 && k.unknown == "keep node+0x35",
          "words: what is to be kept, and a place that is none is named");
    for (const char* bad : {"keep", "keep library", "keep library+", "keep lib+0x10", "keep library+0x100", "keep library+0x10 x"})
        Check(ParseWords(bad).keeps == 0 && !ParseWords(bad).unknown.empty(), bad);
    Check(w.unknown == "prob" && w.move[0] == 0, "words: what is not known is named, what is no number changes nothing");
}

// A second at 120 a second with everything an attack is among: usual pipelines, one now and then, and the blade's.
void TestPresence() {
    auto usual = std::make_unique<Presence>(), blade = std::make_unique<Presence>(), busier = std::make_unique<Presence>(), earlier = std::make_unique<Presence>();
    const uint32_t cut = 5000;
    int usualRare = 0, bladeRare = 0, bladeDraws = 0;
    for (uint32_t f = cut - 1500; f <= cut + 130; ++f) {
        const int d = static_cast<int>(f - cut);
        for (int i = 0; i < 5; ++i) usualRare += usual->Draw(f) && f > cut - 700;
        for (int i = 0; i < (d > -20 && d < 40 ? 12 : 3); ++i) busier->Draw(f);
        if (d >= -30 && d <= 25)
            for (int i = 0; i < 2; ++i, ++bladeDraws) bladeRare += blade->Draw(f);
        if (d >= -200 && d <= 40 && d % 7 == 0) earlier->Draw(f);
    }
    Check(usualRare == 0, "presence: what draws every frame is not rare");
    Check(bladeRare == bladeDraws && bladeDraws == 112, "presence: every draw of a half-second effect is");
    const Around b = Look(*blade, cut, 120);
    Check(b.only && b.first == -30 && b.last == 25 && b.frames == 56 && b.gaps == 0 && b.most == 2, "around: the blade's draws, from when to when");
    const Around u = Look(*usual, cut, 120);
    Check(!u.only && !u.more, "around: a usual pipeline is not the attack's");
    const Around m = Look(*busier, cut, 120);
    Check(!m.only && m.more && m.most == 12 && std::fabs(m.before - 3) < 0.01f, "around: one that draws more in the attack");
    Check(!Look(*earlier, cut, 120).only, "around: one that drew before the attack is not only the attack's");
    Check(!usual->Draw(cut + 2000, cut + 2000), "presence: a pause in the counting makes no usual pipeline rare");
    // The counts are a ring: a frame of the same place three seconds before is not this one.
    Check(blade->In(cut - 30) == 2 && blade->In(cut - 30 + kFrames) == 0, "presence: an old frame's count is not taken for a new one's");
}

void TestPresenceTogether() {
    auto p = std::make_unique<Presence>();
    std::vector<std::thread> t;
    for (int i = 0; i < 6; ++i)
        t.emplace_back([&] {
            for (uint32_t f = 1; f <= 300; ++f)
                for (int k = 0; k < 7; ++k) p->Draw(9);
        });
    for (auto& x : t) x.join();
    Check(p->In(9) >= 0xFF0, "presence: six threads at once, and the count stops at its top without touching the frame");
    auto q = std::make_unique<Presence>();
    t.clear();
    for (int i = 0; i < 6; ++i)
        t.emplace_back([&] {
            for (int k = 0; k < 500; ++k) q->Draw(77);
        });
    for (auto& x : t) x.join();
    Check(q->In(77) == 3000, "presence: no draw is lost between six threads");
}

void TestFields() {
    constexpr int n = 60;
    float t[n];
    uint32_t clock[n], down[n], flag[n], still[n], moves[n], rises[n], count[n];
    for (int i = 0; i < n; ++i) {
        t[i] = i / 90.0f;
        clock[i] = Bits(0.2f + t[i]);
        down[i] = Bits(1.5f - t[i]);
        flag[i] = i < 40 ? 0x7Cu : 0x7Du;
        still[i] = Bits(4.0f);
        moves[i] = Bits(std::sin(t[i] * 20));
        rises[i] = Bits(t[i] * 5);
        count[i] = 0x80000000u + i;
    }
    Check(FieldOver(clock, t, n).what == Field::Clock, "field: seconds going up are a clock");
    const FieldLife d = FieldOver(down, t, n);
    Check(d.what == Field::Countdown && std::fabs(d.rate + 1) < 0.01, "field: seconds going down are a countdown");
    const FieldLife f = FieldOver(flag, t, n);
    Check(f.what == Field::Switch && !f.real && f.from == 0x7C && f.to == 0x7D && std::fabs(f.at - 40 / 90.0f) < 0.001f, "field: a flag that is set, and when");
    Check(FieldOver(still, t, n).what == Field::Still, "field: still");
    Check(FieldOver(moves, t, n).what == Field::Moves, "field: up and down");
    Check(FieldOver(rises, t, n).what == Field::Rises, "field: rising, but not by seconds");
    Check(FieldOver(count, t, n).what != Field::Clock, "field: a counter is no clock");
    Check(FieldOver(clock, t, 1).what == Field::Still, "field: one sample says nothing");
}

void TestNearest() {
    const V3 wrist{812.5f, 64.25f, -1033.0f};
    float b[64] = {};
    for (int i = 0; i < 64; ++i) b[i] = 0.01f * i;
    b[20] = 812.0f, b[21] = 64.0f, b[22] = -1033.0f;
    Hit h = Nearest(b, 64, wrist);
    Check(h.at == 80 && !h.matrix && std::fabs(h.off - 0.559f) < 0.01f, "nearest: three numbers in a row");
    float m[32] = {1, 0, 0, 812.5f, 0, 1, 0, 64.0f, 0, 0, 1, -1033.0f, 0, 0, 0, 1};
    h = Nearest(m, 32, wrist);
    Check(h.at == 0 && h.matrix && std::fabs(h.off - 0.25f) < 0.01f, "nearest: a matrix's last column");
    const float zero[16] = {};
    Check(Nearest(zero, 16, {0.1f, 0, 0}).at < 0, "nearest: an empty buffer names no place");
    Check(Nearest(zero, 2, wrist).at < 0, "nearest: too short a buffer");
}

void TestAttack() {
    AttackWatch w;
    Check(!w.Step(true, true, true, 1000), "attack: hot at the first look is no cut");
    w.Reset();
    int cuts = 0;
    float heat = 0;
    auto step = [&](float to, bool hot, bool read = true) {
        heat = to;
        cuts += w.Step(read, true, hot, heat);
    };
    for (int i = 0; i < 20; ++i) step(0, false);
    step(1000, true);
    Check(cuts == 1, "attack: the heat goes to full: the cut");
    for (int i = 0; i < 100; ++i) step(1000, true);
    for (int i = 0; i < 50; ++i) step(1000 - 10.0f * i, true);
    Check(cuts == 1, "attack: waiting and cooling are none");
    step(0, false, false);
    step(1000, true);
    Check(cuts == 2, "attack: a second cut while it cools is one more");
    AttackWatch gun;
    gun.Step(true, false, false, 0);
    Check(!gun.Step(true, false, true, 1000), "attack: a gun that overheats is none");
}

template <class T> struct alignas(void*) Sub {
    D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type;
    T v;
};
void TestStream() {
    static const uint8_t vs[32] = {'D', 'X', 'B', 'C', 1, 2, 3, 4, 5, 6, 7, 8}, ps[24] = {'D', 'X', 'B', 'C', 9, 9, 9, 9, 9, 9, 9, 9};
    const D3D12_INPUT_ELEMENT_DESC in[2] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                                            {"TEXCOORD", 1, DXGI_FORMAT_R16G16_FLOAT, 1, 12, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1}};
    struct {
        Sub<ID3D12RootSignature*> root{D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE, reinterpret_cast<ID3D12RootSignature*>(0x1230)};
        Sub<D3D12_SHADER_BYTECODE> vs{D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS, {}};
        Sub<D3D12_PRIMITIVE_TOPOLOGY_TYPE> top{D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PRIMITIVE_TOPOLOGY, D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE};
        Sub<D3D12_SHADER_BYTECODE> ps{D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS, {}};
        Sub<D3D12_BLEND_DESC> blend{D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_BLEND, {}};
        Sub<D3D12_DEPTH_STENCIL_DESC1> depth{D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL1, {}};
        Sub<D3D12_INPUT_LAYOUT_DESC> input{D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_INPUT_LAYOUT, {}};
        Sub<D3D12_RT_FORMAT_ARRAY> rt{D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS, {}};
        Sub<DXGI_FORMAT> ds{D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL_FORMAT, DXGI_FORMAT_D32_FLOAT};
        Sub<D3D12_PIPELINE_STATE_FLAGS> flags{D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_FLAGS, D3D12_PIPELINE_STATE_FLAG_NONE};
    } s;
    s.vs.v = {vs, sizeof(vs)};
    s.ps.v = {ps, sizeof(ps)};
    s.blend.v.RenderTarget[0] = {TRUE, FALSE, D3D12_BLEND_ONE, D3D12_BLEND_ONE, D3D12_BLEND_OP_ADD, D3D12_BLEND_ZERO, D3D12_BLEND_ONE, D3D12_BLEND_OP_ADD,
                                 D3D12_LOGIC_OP_NOOP, 7};
    s.depth.v.DepthEnable = TRUE;
    s.depth.v.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
    s.input.v = {in, 2};
    s.rt.v.NumRenderTargets = 2;
    s.rt.v.RTFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT;
    book::Page p;
    Check(book::ReadStream(&s, sizeof(s), &p), "stream: read to its end");
    Check(p.vs == 0x0807060504030201ull && p.vsBytes == 32 && p.ps == 0x0909090909090909ull && p.rootSig == 0x1230, "stream: the shaders' digests and the root signature");
    Check(p.blend && p.src == D3D12_BLEND_ONE && p.dst == D3D12_BLEND_ONE && p.mask == 7, "stream: additive blending");
    Check(p.depth && !p.depthWrite && p.depthFunc == D3D12_COMPARISON_FUNC_GREATER_EQUAL && p.dsv == DXGI_FORMAT_D32_FLOAT, "stream: tested against the depth, not written");
    Check(p.targets == 2 && p.rtv == DXGI_FORMAT_R16G16B16A16_FLOAT && p.topology == D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, "stream: the targets");
    Check(p.elements == 2 && !std::strcmp(p.element[1].name, "TEXCOORD") && p.element[1].slot == 1 && p.element[1].perInstance && p.element[1].offset == 12, "stream: the input");
    book::Page q;
    Check(!book::ReadStream(&s, sizeof(s.root) + 8, &q), "stream: cut off, and said so");
    s.top.type = static_cast<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE>(77);
    Check(!book::ReadStream(&s, sizeof(s), &q), "stream: a part not known ends it");
}

// ---- The game's list of effects ------------------------------------------------------------------------------------------

constexpr uint64_t kHeap = 0x2A000000000ull;
struct Game {
    bridgetest::FakeSpace space;
    br::Memory m;
    br::AddressTable t;
    static constexpr uint64_t kManager = kHeap + 0x1000, kHead = kHeap + 0x2000, kRoot = kHeap + 0x3000, kPlayer = kHeap + 0x4000;
    static constexpr uint64_t Node(int i) { return kHeap + 0x10000 + i * 0x40; }
    static constexpr uint64_t Ins(int i) { return kHeap + 0x20000 + i * 0x1000; }
    static constexpr uint64_t Notifier(int i) { return Ins(i) + 0x400; }
    static constexpr uint64_t Place(int i) { return Ins(i) + 0x600; }

    void Known(br::Addr a, uint32_t rva) {
        t.at[static_cast<int>(a)].state = br::AddrState::Ok;
        t.at[static_cast<int>(a)].rva = rva;
    }
    explicit Game(int effects) : m(&space, bridgetest::Ac6Layout()) {
        space.Add(kHeap, 0x100000, true, true, false);
        space.Add(br::kImageBase + br::rva1900::kSfxManager, 0x100, true, true, false);
        t.knownBuild = true;
        t.base = br::kImageBase;
        Known(br::Addr::SfxManager, br::rva1900::kSfxManager);
        Known(br::Addr::SfxSingleVtable, br::rva1900::kSfxSingleVtable);
        Known(br::Addr::SfxTraceVtable, br::rva1900::kSfxTraceVtable);
        Known(br::Addr::LocMatrixVtable, br::rva1900::kLocMatrixVtable);
        Known(br::Addr::LocChrMatrixVtable, br::rva1900::kLocChrMatrixVtable);
        space.Put<uint64_t>(br::kImageBase + br::rva1900::kSfxManager, kManager);
        space.Put<uint64_t>(kManager + at::kListHead, kHead);
        space.Put<uint64_t>(kManager + at::kListCount, effects);
        uint64_t before = kHead;
        for (int i = 0; i < effects; ++i) {
            space.Put<uint64_t>(before, Node(i));
            space.Put<uint64_t>(Node(i) + 8, before);
            space.Put<uint64_t>(Node(i) + 16, Ins(i));
            before = Node(i);
            const uint64_t e = Ins(i);
            space.Put<uint64_t>(e, br::kImageBase + (i % 2 ? br::rva1900::kSfxTraceVtable : br::rva1900::kSfxSingleVtable));
            space.Put<int>(e + at::kRefs, 2);
            space.Put<int>(e + at::kState, 1);
            space.Put<uint32_t>(e + at::kFlags, 0x7C);
            space.Put<int>(e + at::kId, 620000 + i);
            space.Put<uint64_t>(e + at::kNotifier, Notifier(i));
            space.Put<uint64_t>(Notifier(i) + at::kNotified, e);
            space.Put<uint64_t>(Notifier(i) + at::kParent, Notifier(i));
            space.Put<uint64_t>(Notifier(i) + at::kParent + 8, Place(i) + at::kChildren);
            space.Put<uint64_t>(Place(i), br::kImageBase + br::rva1900::kLocMatrixVtable);
            space.Put<uint64_t>(Place(i) + at::kChildren, Place(i));
            space.Put<uint64_t>(Place(i) + at::kParent, Place(i));
            space.Put<uint64_t>(Place(i) + at::kParent + 8, i == 0 ? kRoot + at::kChildren : 0);
        }
        space.Put<uint64_t>(before, kHead);
        space.Put<uint64_t>(kHead + 8, before);
        space.Put<uint64_t>(kRoot, br::kImageBase + 0x3A78B68);
        space.Put<uint64_t>(kRoot + at::kChildren, kRoot);
        space.Put<uint64_t>(kRoot + at::kParent, kRoot);
        // The player: its model's location is the root.
        space.Put<uint64_t>(kPlayer + at::kChrModel, kPlayer + 0x800);
        space.Put<uint64_t>(kPlayer + 0x800 + at::kModelLocation, kRoot);
    }
};

void TestList() {
    Game g(5);
    std::vector<uint64_t> seen;
    int count = 0;
    Check(sfx::ForEach(g.m, g.t, [&](uint64_t, uint64_t e) { seen.push_back(e); }, &count) && count == 5 && seen.size() == 5 && seen[4] == Game::Ins(4), "list: every effect once, in order");
    sfx::Sfx s;
    Check(sfx::Read(g.m, g.t, Game::Ins(0), &s) && s.id == 620000 && s.kind == sfx::Class::Single && s.state == 1 && s.steps == 2 && s.whole && s.matrixAt == Game::Place(0),
          "effect: its id, its class and what it hangs on");
    const sfx::Player p = sfx::ReadPlayer(g.m, Game::kPlayer);
    Check(p.root == Game::kRoot && sfx::HangsOn(s, p), "effect: it hangs on the AC");
    Check(sfx::Read(g.m, g.t, Game::Ins(1), &s) && s.kind == sfx::Class::Trace && !sfx::HangsOn(s, p), "effect: one that does not");
    // Changed under us.
    g.space.Put<uint64_t>(Game::Node(3) + 8, Game::Node(1));
    seen.clear();
    Check(!sfx::ForEach(g.m, g.t, [&](uint64_t, uint64_t e) { seen.push_back(e); }) && seen.size() == 3, "list: a node that does not point back ends the walk, and says so");
    g.space.Put<uint64_t>(Game::Notifier(2) + at::kNotified, 0);
    Check(!sfx::Read(g.m, g.t, Game::Ins(2), &s), "effect: one its notifier does not name is none");
    g.space.Put<uint64_t>(Game::Ins(4), br::kImageBase + 0x1000);
    Check(!sfx::Read(g.m, g.t, Game::Ins(4), &s), "effect: code is no class");
    // The two lists of effects started and forgotten.
    Game l(1);
    int met = 0, dead = 0;
    Check(!sfx::ForEachLoose(l.m, l.t, [&](int, uint64_t, uint64_t) { ++met; }) && !met, "loose: no list there, and said so");
    for (int k = 0; k < 2; ++k) {
        const uint64_t head = kHeap + 0x6000 + k * 0x400, a = head + 0x100, b = head + 0x200;
        l.space.Put<uint64_t>(Game::kManager + at::kLooseHead[k], head);
        l.space.Put<uint64_t>(Game::kManager + at::kLooseCount[k], 2);
        l.space.Put<uint64_t>(head, a);
        l.space.Put<uint64_t>(a, b);
        l.space.Put<uint64_t>(a + 8, head);
        l.space.Put<uint64_t>(a + at::kLooseLibrary, kHeap + 0x9000 + k * 0x100);
        l.space.Put<uint64_t>(b, head);
        l.space.Put<uint64_t>(b + 8, a);
    }
    Check(sfx::ForEachLoose(l.m, l.t, [&](int, uint64_t, uint64_t lib) { ++met, dead += !lib; }) && met == 4 && dead == 2, "loose: both lists, and the ended ones told");
    l.space.Put<uint64_t>(kHeap + 0x6000 + 0x200 + 8, 0);
    met = 0;
    Check(!sfx::ForEachLoose(l.m, l.t, [&](int, uint64_t, uint64_t) { ++met; }) && met == 3, "loose: one that breaks off leaves the other whole");
    Game empty(0);
    Check(sfx::ForEach(empty.m, empty.t, [](uint64_t, uint64_t) {}, &count) && count == 0, "list: an empty one is whole");
}

// ---- Way A: held --------------------------------------------------------------------------------------------------------

// Game's effect 0 with a library instance: a root node, a child, one beside it, one below it.
struct Living : Game {
    static constexpr uint64_t kLib = kHeap + 0x40000, kRootNode = kHeap + 0x41000, kChild = kHeap + 0x42000, kSecond = kHeap + 0x43000, kThird = kHeap + 0x44000;
    Living() : Game(3) {
        space.Put<uint64_t>(Ins(0) + at::kLibrary, kLib);
        space.Put<uint64_t>(kLib + keep::kLibraryNode, kRootNode);
        space.Put<uint64_t>(kRootNode + keep::kNodeChild, kChild);
        space.Put<uint64_t>(kChild + keep::kNodeParent, kRootNode);
        space.Put<uint64_t>(kChild + keep::kNodeNext, kSecond);
        space.Put<uint64_t>(kSecond + keep::kNodeParent, kRootNode);
        space.Put<uint64_t>(kChild + keep::kNodeChild, kThird);
        space.Put<uint64_t>(kThird + keep::kNodeParent, kChild);
        space.Put<float>(kLib + 0x34, 0.25f);
        space.Put<float>(kThird + 0x90, 0.5f);
    }
    template <class T> T Get(uint64_t a) {
        T v{};
        m.Read(static_cast<uintptr_t>(a), &v);
        return v;
    }
    sfx::Player Who() { return sfx::ReadPlayer(m, kPlayer); }
};

void TestHold() {
    const Keep what[2] = {{Part::Library, 0x34}, {Part::Third, 0x90}};
    {
        Living g;
        keep::Holder h;
        Check(h.Take(g.m, g.t, g.Who(), Game::Ins(0), what, 2, true) && h.Count() == 2, "hold: taken, both numbers found, one three nodes down");
        for (int i = 1; i <= 50; ++i) {  // the game's clocks go on, ours go back
            g.space.Put<float>(Living::kLib + 0x34, 0.25f + i * 0.01f);
            g.space.Put<float>(Living::kThird + 0x90, 0.5f + i * 0.01f);
            if (h.Step(g.m, g.t, g.Who(), true) != keep::Doubt::None) break;
        }
        Check(g.Get<float>(Living::kLib + 0x34) == 0.25f && g.Get<float>(Living::kThird + 0x90) == 0.5f && h.Writes() == 100, "hold: it does not age");
        g.space.Put<uint32_t>(Game::Ins(0) + at::kFlags, 0x7D);
        Check(h.Step(g.m, g.t, g.Who(), true) == keep::Doubt::None && g.Get<uint32_t>(Game::Ins(0) + at::kFlags) == 0x7C && h.Stops() == 1, "hold: told to end, taken back, the other flags as they were");
    }
    // Every doubt lets go, and writes nothing.
    struct Case {
        const char* name;
        keep::Doubt want;
        void (*change)(Living&);
        bool listed;
    };
    const Case cases[] = {
        {"hold: not in the list any more", keep::Doubt::NotListed, [](Living&) {}, false},
        {"hold: the library let it go", keep::Doubt::LibraryGone, [](Living& g) { g.space.Put<uint64_t>(Game::Ins(0) + at::kLibrary, 0); }, true},
        {"hold: another instance in its handle", keep::Doubt::Another, [](Living& g) { g.space.Put<uint64_t>(Game::Ins(0) + at::kLibrary, Living::kLib + 0x800); }, true},
        {"hold: another effect at its place", keep::Doubt::Another, [](Living& g) { g.space.Put<int>(Game::Ins(0) + at::kId, 5); }, true},
        {"hold: the game ends it", keep::Doubt::Ending, [](Living& g) { g.space.Put<int>(Game::Ins(0) + at::kState, 2); }, true},
        {"hold: killed", keep::Doubt::Ending, [](Living& g) { g.space.Put<uint32_t>(Game::Ins(0) + at::kFlags, 0x7E); }, true},
        {"hold: freed, its class gone", keep::Doubt::Gone, [](Living& g) { g.space.Put<uint64_t>(Game::Ins(0), 0xDDDDDDDDDDDDDDDDull); }, true},
        {"hold: it hangs on something else", keep::Doubt::NotThePlayers, [](Living& g) { g.space.Put<uint64_t>(Game::Place(0) + at::kParent + 8, 0); }, true},
        {"hold: a node that does not name its parent", keep::Doubt::Refused, [](Living& g) { g.space.Put<uint64_t>(Living::kChild + keep::kNodeParent, 0); }, true},
    };
    for (const Case& c : cases) {
        Living g;
        keep::Holder h;
        h.Take(g.m, g.t, g.Who(), Game::Ins(0), what + 1, 1, true);
        g.space.Put<float>(Living::kThird + 0x90, 9.0f);
        c.change(g);
        const keep::Doubt d = h.Step(g.m, g.t, g.Who(), c.listed);
        Check(d == c.want && !h.Holding() && g.Get<float>(Living::kThird + 0x90) == 9.0f && h.Writes() == 0, c.name);
    }
    // What may never be written.
    Living g;
    keep::Holder h;
    const Keep bad[4] = {{Part::Library, 0x70}, {Part::Library, 0x74}, {Part::Effect, 0x78}, {Part::Effect, 0x08}};
    Check(!h.Take(g.m, g.t, g.Who(), Game::Ins(0), bad, 4, true), "hold: no pointer, no half of one, no count");
    Check(!h.Take(g.m, g.t, g.Who(), Game::Ins(1), what, 2, true), "hold: not one that is not the player's");
    g.space.Add(0x3F800000, 0x1000, true, true, false);
    g.space.Put<float>(Living::kLib + 0x38, 1.0f);  // 0x3F800000: and there is something at that address
    const Keep low{Part::Library, 0x38};
    Check(!h.Take(g.m, g.t, g.Who(), Game::Ins(0), &low, 1, true), "hold: what may be a low address is left alone");
    const Keep given{Part::Library, 0x34, true, 0.125f};
    Check(h.Take(g.m, g.t, g.Who(), Game::Ins(0), &given, 1, true) && h.Step(g.m, g.t, g.Who(), true) == keep::Doubt::None && g.Get<float>(Living::kLib + 0x34) == 0.125f, "hold: the file's own number");
}

void TestLesson() {
    keep::Lesson l;
    const Keep first[3] = {{Part::Library, 0x34}, {Part::Node, 0x90}, {Part::Child, 0x10}}, second[2] = {{Part::Child, 0x10}, {Part::Library, 0x34}};
    l.Life(first, 3);
    Check(l.n == 3 && l.lives == 1, "lesson: the first life's clocks");
    l.Life(second, 2);
    Check(l.n == 2 && l.keep[0].part == Part::Library && l.keep[1].part == Part::Child, "lesson: only what was one in both");
    l.Life(nullptr, 0);
    Check(l.n == 0 && l.lives == 3, "lesson: a life without any leaves none");
}

// ---- Way B: drawn again -------------------------------------------------------------------------------------------------

void TestRebind() {
    Bound caught, beside;
    caught.pso = 0x100, caught.rootSig = beside.rootSig = 0x900, beside.pso = 0x200;
    caught.kind[0] = beside.kind[0] = 'c', caught.root[0] = beside.root[0] = 0x5000;  // the camera
    caught.kind[1] = beside.kind[1] = 'c', caught.root[1] = 0x6000, beside.root[1] = 0x6100;  // its own numbers
    caught.kind[2] = beside.kind[2] = 't', caught.root[2] = beside.root[2] = 0x7000;  // the frame's textures
    caught.kind[3] = 't', caught.root[3] = 0x8000;                                      // its own
    const uint32_t shared = again::SharedRoots(caught, beside);
    Check(shared == 0b101, "again: what the draw before it had as well is the frame's");
    Bound now = beside, out;
    now.root[0] = 0x5A00, now.root[1] = 0x6A00, now.root[2] = 0x7A00, now.rt = 77;
    Check(again::Rebind(caught, shared, 0x200, now, &out) && out.pso == 0x100 && out.root[0] == 0x5A00 && out.root[1] == 0x6000 && out.root[2] == 0x7A00 && out.root[3] == 0x8000 && out.rt == 77,
          "again: this frame's camera and target, its own numbers and textures");
    Check(!again::Rebind(caught, shared, 0x201, now, &out), "again: another neighbour, no draw");
    Check(!again::Rebind(caught, 0, 0x200, now, &out), "again: nothing in common, no draw");
    now.rootSig = 0x901;
    Check(!again::Rebind(caught, shared, 0x200, now, &out), "again: another signature, no draw");
    Bound other = beside;
    other.rootSig = 0x901;
    Check(again::SharedRoots(caught, other) == 0, "again: the same addresses under another signature are nothing in common");
}

void TestCarry() {
    // Caught 3 km out with the forearm turned; 40 frames later at 200 m/s, turned otherwise.
    const auto turned = [](float x, float y, float z) { return vrik::QMul(vrik::AxisAngle({0, 1, 0}, y), vrik::QMul(vrik::AxisAngle({1, 0, 0}, x), vrik::AxisAngle({0, 0, 1}, z))); };
    const again::Fore then{turned(0.3f, 1.2f, -0.4f), {3100.0f, 80.0f, -2900.0f}}, now{turned(-0.8f, 2.9f, 0.7f), {3166.7f, 84.0f, -2895.0f}};
    const float none[3] = {};
    const V3 own{0.4f, -0.1f, 5.0f};  // the blade's tip, from the wrist, along the forearm's axes
    const V3 was = then.at + vrik::Rot(then.q, own);
    const auto close = [](V3 a, V3 b, float within) { return camwrite::Len(a - b) < within; };
    again::Shift s = again::Carry(then, now, none, none, 1);
    Check(close(s.Point(was), now.at + vrik::Rot(now.q, own), 0.0015f) && close(s.Point(then.at), now.at, 0.0001f), "carry: the blade stands on the forearm as it did, to a millimetre and a half 4 km out");
    s = again::Carry(then, now, none, none, 2);
    Check(close(s.Point(was), now.at + vrik::Rot(now.q, own * 2.0f), 0.02f) && close(s.Point(then.at), now.at, 0.02f), "carry: twice the size, from the wrist");
    const float move[3] = {0, 0, 1.5f}, turn[3] = {90, 0, 0};
    s = again::Carry(then, now, move, turn, 1);
    Check(close(s.Point(was), now.at + vrik::Rot(now.q, V3{0.4f, -5.0f, -0.1f + 1.5f}), 0.01f), "carry: turned and moved along the forearm's own axes");
    // The same through vertices and through a matrix.
    s = again::Carry(then, now, none, none, 1);
    struct Vertex {
        float place[3];
        uint32_t colour;
        float normal[3];
    } v[3];
    for (Vertex& x : v) x = {{was.x, was.y, was.z}, 0xAABBCCDD, {0, 1, 0}};
    Check(again::MoveVertices(reinterpret_cast<uint8_t*>(v), sizeof(v), sizeof(Vertex), 0, s, false) && again::MoveVertices(reinterpret_cast<uint8_t*>(v), sizeof(v), sizeof(Vertex), 16, s, true),
          "carry: vertices");
    Check(close({v[2].place[0], v[2].place[1], v[2].place[2]}, s.Point(was), 1e-3f) && v[2].colour == 0xAABBCCDD && close({v[2].normal[0], v[2].normal[1], v[2].normal[2]}, s.Way({0, 1, 0}), 1e-5f),
          "carry: places moved, directions turned, the rest left");
    Check(!again::MoveVertices(reinterpret_cast<uint8_t*>(v), sizeof(v), sizeof(Vertex), 20, s, false), "carry: a place that does not fit its vertex");
    float m[12] = {1, 0, 0, was.x, 0, 1, 0, was.y, 0, 0, 1, was.z};
    again::MoveMatrix(m, s);
    const V3 p{0.5f, 0.25f, -1}, through{m[0] * p.x + m[1] * p.y + m[2] * p.z + m[3], m[4] * p.x + m[5] * p.y + m[6] * p.z + m[7], m[8] * p.x + m[9] * p.y + m[10] * p.z + m[11]};
    Check(close(through, s.Point(was + p), 0.01f), "carry: a matrix");
    std::string order;
    for (int i = 0; i < 9; ++i) order += static_cast<char>('0' + again::LoopAt(i / 60.0 + 1e-4, 4, 60));
    Check(order == "012321012" && again::LoopAt(5, 1, 60) == 0 && again::LoopAt(-1, 4, 60) == 0, "loop: up and down again");
}

}  // namespace

int main() {
    TestWords();
    TestPresence();
    TestPresenceTogether();
    TestFields();
    TestNearest();
    TestAttack();
    TestStream();
    TestList();
    TestHold();
    TestLesson();
    TestRebind();
    TestCarry();
    std::printf("%d failure(s)\n", bridgetest::g_failures);
    return bridgetest::g_failures ? 1 : 0;
}
