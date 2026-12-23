// Native stereo: which constants the right eye's lists really read (src/nstereo/BoundPlaces.h,
// src/render/RootSignatures.h, docs/NATIVE-STEREO-RESEARCH.md 8u): a table's constant buffers from its root
// signature (serialized and read back with the D3D12 runtime, no device and no GPU), the ranges' look-ups, whose
// camera a place holds, the skipped places' text, and run53's page reuse played through: the wide scan skips and
// harms the game's next frame, the bound one does neither.
// Run: build\bin\bound_places_selftest.exe
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "nstereo/BoundPlaces.h"
#include "nstereo/EyeScan.h"
#include "render/RootSignatures.h"

using namespace rv::nstereo;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

bool Is(const TableLayout& t, std::vector<CbvSpan> want) {
    if (t.cbvs.size() != want.size()) return false;
    for (size_t i = 0; i < want.size(); ++i)
        if (t.cbvs[i].first != want[i].first || t.cbvs[i].count != want[i].count) return false;
    return true;
}

D3D12_DESCRIPTOR_RANGE1 Rng(D3D12_DESCRIPTOR_RANGE_TYPE type, UINT count, UINT reg, UINT offset) {
    D3D12_DESCRIPTOR_RANGE1 r{};
    r.RangeType = type;
    r.NumDescriptors = count;
    r.BaseShaderRegister = reg;
    r.OffsetInDescriptorsFromTableStart = offset;
    // The flags' default would promise the data is static: volatile, as an engine that rewrites its rings says.
    if (type != D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER) r.Flags = D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE;
    return r;
}

D3D12_ROOT_PARAMETER1 Table(const std::vector<D3D12_DESCRIPTOR_RANGE1>& r) {
    D3D12_ROOT_PARAMETER1 p{};
    p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    p.DescriptorTable.NumDescriptorRanges = static_cast<UINT>(r.size());
    p.DescriptorTable.pDescriptorRanges = r.data();
    return p;
}

// A camera's world (rows R, U, F, P): a yaw and a position.
EyeCamera Cam(float yaw, float x, float y, float z) {
    const float c = std::cos(yaw), s = std::sin(yaw);
    const float w[16] = {c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, x, y, z, 1};
    return MakeEyeCamera(w);
}
void View(const EyeCamera& c, float v[16]) {
    const float m[16] = {c.r[0], c.r[1], c.r[2], c.t[0], c.u[0], c.u[1], c.u[2], c.t[1],
                         c.f[0], c.f[1], c.f[2], c.t[2], 0,      0,      0,      1};
    std::memcpy(v, m, sizeof(m));
}

// ---- Run53's upload buffer, played through -----------------------------------------------------------------
// 4 KB pages, the lowest free one first. A page is free again once its frame's fence has passed: the replay of
// frame N-1 is done before Present N, so frame N+1 is written into N-1's pages right after Present N.

constexpr size_t kPage = 4096;
constexpr uint64_t kVa = 0x201310000ull;

struct Upload {
    std::vector<__m128> mem;
    explicit Upload(size_t pages) : mem(pages * kPage / 16) { std::memset(mem.data(), 0, pages * kPage); }
    uint8_t* Data() { return reinterpret_cast<uint8_t*>(mem.data()); }
};

// A page's constants for one camera: the position at +0x30 and the view after it (run10's main view block), and
// the same again in its upper half.
void Fill(Upload* u, size_t page, const EyeCamera& c) {
    for (size_t half = 0; half < 2; ++half) {
        uint8_t* at = u->Data() + page * kPage + half * 2048;
        std::memset(at, 0, 2048);
        const float pos[4] = {c.p[0], c.p[1], c.p[2], 1};
        std::memcpy(at + 0x30, pos, 16);
        float v[16];
        View(c, v);
        std::memcpy(at + 0x50, v, 64);
    }
}
bool Holds(Upload* u, size_t page, const EyeCamera& c) {
    Upload want(1);
    Fill(&want, 0, c);
    return std::memcmp(want.Data(), u->Data() + page * kPage, kPage) == 0;
}

struct Played {
    size_t planned = 0, skipped = 0;
    size_t rightEyeWrong = 0;  // pages of this frame the right eye read without its own values
    size_t nextWrong = 0;      // pages of the next frame that do not hold what the game wrote
};

// One frame as render/NsReplay.cpp runs it: the scan at the Present over `ranges`; the game writes its next frame
// into the free pages, some before the writes are due, some (`raced`) between a place's check and its write; the
// right eye reads; everything is put back. `raced` is where the old way loses the game's write.
Played PlayFrame(const std::vector<Range>& ranges, const std::vector<EyeCamera>& cams, int current,
                 const std::vector<size_t>& framePages, const std::vector<size_t>& freePages, bool raced) {
    Upload u(16);
    for (const size_t p : framePages) Fill(&u, p, cams[static_cast<size_t>(current)]);
    for (const size_t p : freePages) Fill(&u, p, cams[static_cast<size_t>(current) + 1]);  // the frame before's
    std::vector<Range> merged = MergeRanges(ranges, 64u << 10);
    std::vector<std::vector<__m128>> copies;
    std::vector<ScanRegion> regions;
    for (const Range& r : merged) {
        copies.emplace_back(r.size / 16);
        ScanRegion s;
        s.data = reinterpret_cast<uint8_t*>(copies.back().data());
        s.len = r.size;
        s.cpu = reinterpret_cast<uint64_t>(u.Data()) + (r.va - kVa);
        s.va = r.va;
        s.kinds = r.kinds;
        std::memcpy(s.data, reinterpret_cast<const void*>(s.cpu), s.len);
        regions.push_back(s);
    }
    const std::vector<uint8_t> sources(cams.size(), 0);
    ScanParams p;
    p.cams = cams.data();
    p.sources = sources.data();
    p.camCount = cams.size();
    p.current = current;
    p.shift = 0.06f;
    ScanPlan plan;
    PlanFrame(p, regions.data(), regions.size(), true, &plan);
    Played out;
    out.planned = plan.recs.size();
    // The game writes the next frame (a newer camera) into the free pages.
    const EyeCamera& next = cams[0];
    auto game = [&](size_t i) { Fill(&u, freePages[i], next); };
    const size_t early = raced ? 0 : freePages.size();
    for (size_t i = 0; i < early; ++i) game(i);
    std::vector<PatchRec> saved;
    for (const PatchRec& rec : plan.recs) {
        uint8_t* at = reinterpret_cast<uint8_t*>(rec.at);
        if (std::memcmp(at, rec.original, rec.size) != 0) {
            ++out.skipped;
            continue;
        }
        if (raced)  // the game's write of that page lands here, between our check and our write
            for (size_t i = early; i < freePages.size(); ++i)
                if ((rec.va - kVa) / kPage == freePages[i] && !Holds(&u, freePages[i], next)) game(i);
        std::memcpy(at, rec.patched, rec.size);
        saved.push_back(rec);
    }
    for (size_t i = early; i < freePages.size(); ++i)
        if (raced && Holds(&u, freePages[i], cams[static_cast<size_t>(current) + 1])) game(i);  // nobody touched it
    // The right eye reads this frame's pages.
    EyeCamera right = cams[static_cast<size_t>(current)];
    for (int i = 0; i < 3; ++i) right.p[i] += p.shift * right.r[i];
    for (const size_t page : framePages)
        for (size_t half = 0; half < 2; ++half) {
            const float* f = reinterpret_cast<const float*>(u.Data() + page * kPage + half * 2048);
            const bool ok = std::fabs(f[12] - right.p[0]) < 1e-3f && std::fabs(f[14] - right.p[2]) < 1e-3f &&
                            std::fabs(f[23] - (cams[static_cast<size_t>(current)].t[0] - p.shift)) < 1e-3f;
            if (!ok) ++out.rightEyeWrong;
        }
    for (auto it = saved.rbegin(); it != saved.rend(); ++it) {
        uint8_t* at = reinterpret_cast<uint8_t*>(it->at);
        if (std::memcmp(at, it->patched, it->size) == 0) std::memcpy(at, it->original, it->size);
    }
    for (const size_t page : freePages)
        if (!Holds(&u, page, next)) ++out.nextWrong;
    for (const size_t page : framePages)
        if (!Holds(&u, page, cams[static_cast<size_t>(current)])) ++out.nextWrong;  // put back
    return out;
}
}  // namespace

int main() {
    // ---- A table's constant buffers -------------------------------------------------------------------------
    {
        TableLayout t;
        TableBuilder b(&t);
        b.Range(true, 2, kToTheEnd);
        b.Range(false, 5, kToTheEnd);
        b.Range(true, 3, kToTheEnd);
        Check(Is(t, {{0, 2}, {7, 3}}), "appended ranges: 2 CBVs, 5 SRVs, 3 CBVs -> descriptors 0-1 and 7-9");
        Check(t.size == 10, "... ten descriptors in all");
        TableLayout u;
        TableBuilder c(&u);
        c.Range(true, 2, 0);
        c.Range(true, 4, kToTheEnd);
        c.Range(true, 1, 20);
        Check(Is(u, {{0, 6}, {20, 1}}), "a range that goes on where the last ended is one span; an explicit offset");
        Check(u.size == 21, "... its size to the last one's end");
        TableLayout v;
        TableBuilder d(&v);
        d.Range(false, 1, kToTheEnd);
        d.Range(true, kToTheEnd, kToTheEnd);
        d.Range(true, 1, kToTheEnd);
        Check(Is(v, {{1, kMostTableCbvs}}), "an unbounded range is cut, and nothing can be appended to it");
        Check(v.size == kToTheEnd, "... and has no size");
        TableLayout e;
        TableBuilder s(&e);
        s.Range(false, 16, 0);
        Check(e.cbvs.empty() && e.size == 16, "a table of textures has no constant buffers, but a size");
        std::vector<uint32_t> seen;
        ForEachTableCbv(&t, [&](uint32_t k) { seen.push_back(k); });
        Check(seen == std::vector<uint32_t>({0, 1, 7, 8, 9}), "each of its constant buffers once");
        seen.clear();
        ForEachTableCbv(nullptr, [&](uint32_t k) { seen.push_back(k); });
        Check(seen.size() == kUnknownTableSlots && seen.front() == 0 && seen.back() == kUnknownTableSlots - 1,
              "no root signature known: the first 16 descriptors");
    }
    // ---- A real root signature, through the runtime's serializer ---------------------------------------------
    {
        const std::vector<D3D12_DESCRIPTOR_RANGE1> cbvs = {Rng(D3D12_DESCRIPTOR_RANGE_TYPE_CBV, 14, 0, kToTheEnd)};
        const std::vector<D3D12_DESCRIPTOR_RANGE1> srvs = {Rng(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 32, 0, kToTheEnd)};
        const std::vector<D3D12_DESCRIPTOR_RANGE1> mixed = {Rng(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3, 40, kToTheEnd),
                                                            Rng(D3D12_DESCRIPTOR_RANGE_TYPE_CBV, 2, 20, kToTheEnd),
                                                            Rng(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, kToTheEnd),
                                                            Rng(D3D12_DESCRIPTOR_RANGE_TYPE_CBV, 1, 30, 24)};
        const std::vector<D3D12_DESCRIPTOR_RANGE1> samplers = {Rng(D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 8, 0, kToTheEnd)};
        std::vector<D3D12_ROOT_PARAMETER1> params = {Table(cbvs), Table(srvs), Table(mixed), Table(samplers)};
        D3D12_ROOT_PARAMETER1 root{};
        root.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        root.Descriptor.ShaderRegister = 50;
        params.insert(params.begin() + 1, root);
        D3D12_VERSIONED_ROOT_SIGNATURE_DESC desc{};
        desc.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
        desc.Desc_1_1.NumParameters = static_cast<UINT>(params.size());
        desc.Desc_1_1.pParameters = params.data();
        Microsoft::WRL::ComPtr<ID3DBlob> blob, error;
        const HRESULT hr = D3D12SerializeVersionedRootSignature(&desc, &blob, &error);
        if (FAILED(hr)) std::printf("      0x%08lX %s\n", static_cast<unsigned long>(hr), error ? static_cast<const char*>(error->GetBufferPointer()) : "");
        RootLayout l;
        const bool read = SUCCEEDED(hr) && rv::rootsig::Read(blob->GetBufferPointer(), blob->GetBufferSize(), &l);
        Check(read && l.params.size() == 5, "a serialized 1.1 root signature reads back: 5 parameters");
        Check(read && Is(l.params[0], {{0, 14}}) && l.params[1].cbvs.empty() && l.params[2].cbvs.empty() &&
                  Is(l.params[3], {{3, 2}, {24, 1}}) && l.params[4].cbvs.empty(),
              "its tables: 14 CBVs; a root CBV and a texture table none; CBVs at 3-4 and 24; samplers none");
        // Version 1.0, as older engines make them.
        D3D12_DESCRIPTOR_RANGE r0{};
        r0.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
        r0.NumDescriptors = 4;
        r0.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
        D3D12_ROOT_PARAMETER p0{};
        p0.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p0.DescriptorTable.NumDescriptorRanges = 1;
        p0.DescriptorTable.pDescriptorRanges = &r0;
        D3D12_ROOT_SIGNATURE_DESC d0{};
        d0.NumParameters = 1;
        d0.pParameters = &p0;
        Microsoft::WRL::ComPtr<ID3DBlob> blob0;
        RootLayout l0;
        Check(SUCCEEDED(D3D12SerializeRootSignature(&d0, D3D_ROOT_SIGNATURE_VERSION_1_0, &blob0, nullptr)) &&
                  rv::rootsig::Read(blob0->GetBufferPointer(), blob0->GetBufferSize(), &l0) && l0.params.size() == 1 &&
                  Is(l0.params[0], {{0, 4}}),
              "a 1.0 root signature too");
        const char junk[32] = "not a root signature";
        Check(!rv::rootsig::Read(junk, sizeof(junk), &l) && l.params.empty() && !rv::rootsig::Read(nullptr, 0, &l),
              "other bytes: not read, unknown");
    }
    // ---- Ranges ---------------------------------------------------------------------------------------------
    {
        const std::vector<Range> m = MergeRanges({{0x1000, 0x100}, {0x1100, 0x100}, {0x3000, 0x800}});
        Check(m.size() == 2, "two merged ranges");
        Check(Overlaps(m, 0x1000, 16) && Overlaps(m, 0x11F0, 16) && !Overlaps(m, 0x1200, 16) && Overlaps(m, 0x11F0, 64) &&
                  !Overlaps(m, 0x0FC0, 64) && Overlaps(m, 0x0FD0, 64) && Overlaps(m, 0x2FF0, 32) && !Overlaps(m, 0x3800, 64) &&
                  !Overlaps({}, 0x1000, 64),
              "a place in, over an edge of, and outside the ranges");
        Check(Inside(m, 0x1000, 0x200) && !Inside(m, 0x1000, 0x210) && !Inside(m, 0x0FF0, 0x20) && Inside(m, 0x37C0, 0x40) &&
                  !Inside({}, 1, 1),
              "a place wholly inside one");
    }
    // ---- Whose camera ------------------------------------------------------------------------------------------
    const std::vector<EyeCamera> cams = {Cam(0.52f, 10.4f, 5, -20.1f), Cam(0.51f, 10.2f, 5, -20.2f), Cam(0.50f, 10.0f, 5, -20.3f),
                                         Cam(0.49f, 9.8f, 5, -20.4f)};
    {
        float v[16];
        View(cams[2], v);
        const auto who = [&](const float* f, uint32_t size) {
            return WhoseValue(reinterpret_cast<const uint8_t*>(f), size, cams.data(), cams.size(), 2);
        };
        Check(who(v, 64) == Whose::This, "this frame's view");
        View(cams[0], v);
        Check(who(v, 64) == Whose::Newer, "the next frames' view");
        View(cams[3], v);
        Check(who(v, 64) == Whose::Older, "the frame before's view");
        const float none[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
        Check(who(none, 64) == Whose::None && who(cams[2].p, 12) == Whose::None, "other data, or too few bytes: nobody's");
        const float pos[4] = {cams[3].p[0], cams[3].p[1], cams[3].p[2], 1};
        Check(who(pos, 16) == Whose::Older, "a bare position");
        const std::vector<EyeCamera> still = {cams[2], cams[2], cams[2]};
        View(cams[2], v);
        Check(WhoseValue(reinterpret_cast<const uint8_t*>(v), 64, still.data(), 3, 1) == Whose::This,
              "a still head: every camera is this frame's");
    }
    // ---- The skipped places' text ------------------------------------------------------------------------------
    {
        SkipBook book;
        Check(book.Take().empty(), "nothing skipped: no text");
        SkipNote a;
        a.va = 0x201312030ull;
        a.from = kFromTable | kFromScene;
        a.kind = kPosition;
        a.was = Whose::Older;
        a.now = Whose::Newer;
        a.descriptorAge = 5;
        SkipNote b = a;
        b.va = 0x201322050ull;
        b.from = kFromCopySrc;
        b.kind = kView3;
        b.descriptorAge = -1;
        book.Frame({a, b}, 0.5, 2.5);
        book.Frame({a}, 0.7, 2.7);
        book.Frame({}, 0.5, 2.5);
        book.Frame({a}, 0.6, 2.6);
        Check(book.Count() == 4, "four places in three frames");
        SkipBook cut = book.Cut();  // the log's thread takes the second, the worker's goes on
        const std::string t = cut.Take();
        book.Frame({a}, 0.6, 2.6);
        Check(book.Count() == 1 && book.Take().find("1 at the same address as in the frame before") != std::string::npos,
              "a second cut off: the next one is empty, and still knows the frame before");
        std::printf("      %s\n", t.c_str());
        auto has = [&](const char* s) { return t.find(s) != std::string::npos; };
        Check(has("4 places in 3 frames") && has("between 0.60 and 2.60 ms") && has("table CBV 3") && has("copy source 1") &&
                  has("position 3") && has("view (3 rows) 1") && has("3 through a descriptor written more than a frame ago"),
              "how many, when, how bound, which kinds, old descriptors");
        Check(has("an older 4; now they hold this frame's 0, a newer 4") && has("1 at the same address as in the frame before"),
              "whose they were and are; the same place in the next frame (a frame without any in between: not)");
        Check(has("0x201310000 (+0x2030..+0x2030) x3") && has("0x201320000 (+0x2050..+0x2050) x1"), "the 64 KB pages, most first");
        Check(t.size() < 1500 && book.Take().empty(), "it fits a log line; taken once");
    }
    // ---- Run53's page reuse, played through ----------------------------------------------------------------------
    {
        const std::vector<size_t> frame = {2, 3, 7}, freed = {4, 5, 6};
        std::vector<Range> bound, wide;
        for (const size_t p : frame) bound.push_back({kVa + p * kPage, kPage, kFromTable});
        wide = bound;
        for (const size_t p : freed) wide.push_back({kVa + p * kPage, kPage, kFromLearned});
        const Played was = PlayFrame(wide, cams, 2, frame, freed, false);
        Check(was.planned == 24 && was.skipped == 12 && was.rightEyeWrong == 0 && was.nextWrong == 0,
              "as before: the freed pages' 12 places are planned, and skipped once the game has written them; the right "
              "eye's own were all written");
        const Played race = PlayFrame(wide, cams, 2, frame, freed, true);
        std::printf("      raced: %zu planned, %zu skipped, %zu of the next frame's pages damaged\n", race.planned, race.skipped,
                    race.nextWrong);
        Check(race.nextWrong > 0, "as before, the game writing at the same moment: its next frame's constants are lost");
        for (const bool raced : {false, true}) {
            const Played now = PlayFrame(bound, cams, 2, frame, freed, raced);
            Check(now.planned == 12 && now.skipped == 0 && now.rightEyeWrong == 0 && now.nextWrong == 0,
                  raced ? "only what the lists bind, at the same moment: nothing skipped, nothing of the game's touched"
                        : "only what the lists bind: nothing skipped, the right eye's constants all written");
        }
    }
    std::printf(g_failures ? "\n%d check(s) FAILED\n" : "\nall checks passed\n", g_failures);
    return g_failures ? 1 : 0;
}
