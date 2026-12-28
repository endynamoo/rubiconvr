// What the game's UI draws with: see ui/IconProbe.h. Nothing of the game's is written.
//
// The hooks only note: which texture or buffer each descriptor names (as render/Palette.cpp does for its buffers), which state a
// texture is in, and, in a frame that is looked at, what each draw into the UI's target has bound. The rest happens at the Present, where that
// frame's memory is still as its draws left it, and on a thread of our own.
#include "ui/IconProbe.h"

#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <unordered_map>
#include <vector>

#include "common/Exiting.h"
#include "common/Log.h"
#include "effect/PipelineBook.h"
#include "platform/RealDevice.h"
#include "render/ListMirror.h"
#include "ui/IconFind.h"
#include "ui/IconSwap.h"
#include "ui/UiSplit.h"

namespace rv::iconprobe {
namespace {

using Microsoft::WRL::ComPtr;

constexpr uint64_t kEvery = 8;               // Presents between two frames looked at
constexpr uint64_t kQuiet = 10;              // Presents after a texture's last write before it is read
constexpr int kReads = 3;                    // of one texture, when the game writes it again
constexpr uint64_t kMostTexture = 40ull << 20;
constexpr uint64_t kMostShotBytes = 16ull << 20;
constexpr uint64_t kWindow = 64ull << 10;    // of a vertex buffer longer than this
constexpr uint64_t kConstants = 2048;        // of a constant buffer bound by its address alone
constexpr int kMostShots = 160;
constexpr size_t kMostDraws = 1024;

struct Exclusive {
    explicit Exclusive(SRWLOCK* l) : lock(l) { AcquireSRWLockExclusive(l); }
    ~Exclusive() { ReleaseSRWLockExclusive(lock); }
    Exclusive(const Exclusive&) = delete;
    Exclusive& operator=(const Exclusive&) = delete;
    SRWLOCK* lock;
};
struct Shared {
    explicit Shared(SRWLOCK* l) : lock(l) { AcquireSRWLockShared(l); }
    ~Shared() { ReleaseSRWLockShared(lock); }
    Shared(const Shared&) = delete;
    Shared& operator=(const Shared&) = delete;
    SRWLOCK* lock;
};

// ---- Descriptors ---------------------------------------------------------------------------------------------------------------------------

enum Kind : uint32_t { kNothing = 0, kTexture, kBuffer, kConstantBuffer };
struct Desc {
    std::atomic<uint64_t> what;  // the resource, or a GPU address
    std::atomic<uint32_t> kind, more;  // `more`: the view's format, or a constant buffer's bytes
};
struct Heap {
    uint64_t cpu = 0, gpu = 0, bytes = 0;
    uint32_t inc = 0;
    Desc* d = nullptr;  // never freed: a thread may be reading it
};
SRWLOCK g_heapLock = SRWLOCK_INIT;
std::vector<Heap>* g_heaps = new std::vector<Heap>;  // leaked on purpose, as everything here (no work in DllMain)
std::atomic<uint32_t> g_heapTurn{0};

bool HeapOf(uint64_t handle, bool gpu, Heap* out) {
    thread_local Heap last[2];
    thread_local uint32_t turn = 0, next = 0;
    const uint32_t now = g_heapTurn.load(std::memory_order_acquire);
    if (turn != now) last[0] = last[1] = {}, turn = now;
    const auto in = [&](const Heap& h) {
        const uint64_t from = gpu ? h.gpu : h.cpu;
        return from && handle >= from && handle < from + h.bytes;
    };
    for (const Heap& h : last)
        if (in(h)) return *out = h, true;
    const Shared lock(&g_heapLock);
    for (const Heap& h : *g_heaps)
        if (in(h)) return last[next++ & 1] = h, *out = h, true;
    return false;
}

void SetDesc(uint64_t slot, uint64_t what, uint32_t kind, uint32_t more) {
    Heap h;
    if (!HeapOf(slot, false, &h)) return;
    Desc& d = h.d[(slot - h.cpu) / h.inc];
    d.what.store(what, std::memory_order_relaxed);
    d.kind.store(kind, std::memory_order_relaxed);
    d.more.store(more, std::memory_order_relaxed);
}

// ---- Root signatures: which descriptors of a table are read as textures and buffers ------------------------------------------------------------

struct Span {
    uint32_t first = 0, count = 0;
    bool constants = false;
};
struct Layout {
    std::vector<std::vector<Span>> params;  // by root parameter; empty: no table
};
SRWLOCK g_rootLock = SRWLOCK_INIT;
std::unordered_map<uint64_t, std::shared_ptr<const Layout>>* g_roots = new std::unordered_map<uint64_t, std::shared_ptr<const Layout>>;

// ---- The game's textures and buffers -------------------------------------------------------------------------------------------------------------

struct Tex {
    uint32_t id = 0;
    uint64_t serial = 0;
    uint32_t width = 0, height = 0, mips = 0, format = 0, flags = 0;
    icons::States state;
    uint32_t writes = 0;      // copies into it seen
    uint64_t writtenAt = 0;   // the Present count at the last one
    bool ui = false;          // a UI draw named it
    uint64_t firstMs = 0, lastMs = 0, draws = 0, frames = 0;
    int reads = 0;
    uint32_t readWrites = 0;
    bool reading = false;
    uint64_t hash = 0;
};
struct Buf {
    ID3D12Resource* r = nullptr;
    uint64_t serial = 0, bytes = 0;
};
SRWLOCK g_lock = SRWLOCK_INIT;
std::unordered_map<ID3D12Resource*, Tex>* g_tex = new std::unordered_map<ID3D12Resource*, Tex>;
std::map<uint64_t, Buf>* g_buf = new std::map<uint64_t, Buf>;  // by GPU address
uint64_t g_serial = 0;
uint32_t g_nextId = 0;
std::atomic<uint64_t> g_frame{0};

// Whether a texture may be one we follow: thousands of them, and every barrier asks.
constexpr uint32_t kFilterWords = 4096;
std::atomic<uint64_t> g_filter[kFilterWords];
uint32_t BitOf(const void* p) { return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p) * 0x9E3779B97F4A7C15ull >> 46); }
bool MayBe(const void* p) {
    const uint32_t b = BitOf(p);
    return g_filter[b >> 6].load(std::memory_order_relaxed) >> (b & 63) & 1;
}

void Gone(ID3D12Resource* r, uint64_t va, uint64_t serial) {
    const Exclusive lock(&g_lock);
    if (va) {
        const auto it = g_buf->find(va);
        if (it != g_buf->end() && it->second.serial == serial) g_buf->erase(it);
    } else if (const auto it = g_tex->find(r); it != g_tex->end() && it->second.serial == serial) {
        g_tex->erase(it);
    }
}

// Hung on a resource of the game's as private data: Direct3D lets go of it when the resource ends.
class Notice final : public IUnknown {
public:
    Notice(ID3D12Resource* r, uint64_t va, uint64_t serial) : r_(r), va_(va), serial_(serial) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (!out) return E_POINTER;
        *out = id == __uuidof(IUnknown) ? this : nullptr;
        if (*out) AddRef();
        return *out ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return refs_.fetch_add(1) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = refs_.fetch_sub(1) - 1;
        if (!left) {
            Gone(r_, va_, serial_);
            delete this;
        }
        return left;
    }

private:
    ~Notice() = default;
    std::atomic<ULONG> refs_{1};
    ID3D12Resource* r_;
    uint64_t va_, serial_;
};
// {6E1B2C3A-54D7-4E0F-9A61-2B8E7C10D9F4}
constexpr GUID kNotice = {0x6e1b2c3a, 0x54d7, 0x4e0f, {0x9a, 0x61, 0x2b, 0x8e, 0x7c, 0x10, 0xd9, 0xf4}};

// ---- What a list has bound, and its draws ----------------------------------------------------------------------------------------------------------

constexpr uint32_t kRoots = 16, kVertexSlots = 4;
struct Bound {
    void* list = nullptr;
    uint64_t pso = 0, root = 0;
    uint32_t topology = 0;
    uint64_t table[kRoots] = {}, cbv[kRoots] = {};
    D3D12_VERTEX_BUFFER_VIEW vb[kVertexSlots] = {};
    uint64_t ib = 0, ibBytes = 0;
    uint32_t ibFormat = 0;
};
struct Draw {
    Bound b;
    bool indexed = false;
    uint32_t count = 0, instances = 0, first = 0, firstInstance = 0;
    int32_t base = 0;
    // Filled at the Present:
    std::vector<uint32_t> tex;     // ids, in the tables' order
    std::vector<uint32_t> views;   // the views' formats
    std::vector<std::pair<uint32_t, std::pair<uint64_t, uint64_t>>> cbvs;  // root index (+ 100 x a table's slot + 100) -> address, bytes
};
std::atomic<bool> g_look{false};
SRWLOCK g_drawLock = SRWLOCK_INIT;
std::vector<Draw>* g_draws = new std::vector<Draw>;
std::atomic<uint64_t> g_indirect{0}, g_newBarriers{0};

void OnEvent(void* list, int kind, const listmirror::IconArgs& a) {
    if (kind == listmirror::kIconBarrier) {
        g_newBarriers.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (!g_look.load(std::memory_order_relaxed)) return;
    thread_local Bound b;
    if (b.list != list || kind == listmirror::kIconReset) b = Bound{list};
    switch (kind) {
        case listmirror::kIconReset:
        case listmirror::kIconPipeline: b.pso = a.a; break;
        case listmirror::kIconRootSig:
            if (b.root == a.a) break;
            b.root = a.a;
            std::fill(std::begin(b.table), std::end(b.table), uint64_t{0});
            std::fill(std::begin(b.cbv), std::end(b.cbv), uint64_t{0});
            break;
        case listmirror::kIconCbv:
            if (a.a < kRoots) b.cbv[a.a] = a.b;
            break;
        case listmirror::kIconTable:
            if (a.a < kRoots) b.table[a.a] = a.b;
            break;
        case listmirror::kIconVertexBuffers: {
            const auto* v = reinterpret_cast<const D3D12_VERTEX_BUFFER_VIEW*>(a.c);
            for (uint64_t i = 0; i < a.b && a.a + i < kVertexSlots; ++i) b.vb[a.a + i] = v ? v[i] : D3D12_VERTEX_BUFFER_VIEW{};
            break;
        }
        case listmirror::kIconIndexBuffer: b.ib = a.a, b.ibBytes = a.b, b.ibFormat = static_cast<uint32_t>(a.c); break;
        case listmirror::kIconTopology: b.topology = static_cast<uint32_t>(a.a); break;
        case listmirror::kIconIndirect:
            if (uisplit::DrawsUi(list)) g_indirect.fetch_add(1, std::memory_order_relaxed);
            break;
        case listmirror::kIconDraw:
        case listmirror::kIconDrawIndexed: {
            if (!uisplit::DrawsUi(list)) break;
            Draw d;
            d.b = b;
            d.indexed = kind == listmirror::kIconDrawIndexed;
            d.count = static_cast<uint32_t>(a.a);
            d.instances = static_cast<uint32_t>(a.b);
            d.first = static_cast<uint32_t>(a.c);
            d.base = static_cast<int32_t>(static_cast<int64_t>(a.d));
            d.firstInstance = static_cast<uint32_t>(a.e);
            const Exclusive lock(&g_drawLock);
            if (g_draws->size() < kMostDraws) g_draws->push_back(std::move(d));
            break;
        }
        default: break;
    }
}

// ---- What is read back, and the thread that writes it -------------------------------------------------------------------------------------------------

struct Picture {
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT at{};
    uint32_t width = 0, height = 0, format = 0;
};
struct Region {
    uint64_t va = 0, bytes = 0, at = 0;  // `at`: in the shot's file (~0: not to be had)
};
struct Job {
    uint64_t fence = 0;
    ComPtr<ID3D12Resource> back;
    uint64_t backBytes = 0;
    std::vector<ComPtr<ID3D12Resource>> held;  // the game's, until the copy has run
    // A texture:
    Tex tex;
    ID3D12Resource* key = nullptr;
    Picture whole;
    uint32_t rowBytes = 0, rows = 0;
    // A screen:
    int shot = -1;
    Picture screen, hud;  // width 0: none
    std::vector<Draw> draws;
    std::vector<Region> regions;
    uint64_t regionBytes = 0, ms = 0, frame = 0;
    bool play = false;
};

HANDLE g_wake = nullptr;
SRWLOCK g_jobLock = SRWLOCK_INIT;
std::deque<std::unique_ptr<Job>>* g_done = new std::deque<std::unique_ptr<Job>>;  // for the thread
std::vector<std::unique_ptr<Job>>* g_flying = new std::vector<std::unique_ptr<Job>>;  // the Present's own
// The big read-back buffers are used again: making one takes long enough to miss a frame.
constexpr uint64_t kPooled = 8ull << 20;
struct Spare {
    ComPtr<ID3D12Resource> buffer;
    uint64_t bytes = 0;
};
std::vector<Spare>* g_pool = new std::vector<Spare>;  // g_jobLock
std::wstring* g_dir = new std::wstring;   // with a backslash; empty: nothing is written
bool g_dump = false;
std::atomic<bool> g_shotAsked{false};
uint64_t g_startMs = 0;

void Append(const wchar_t* name, const std::string& text, const char* head = nullptr) {
    if (g_dir->empty()) return;
    const std::wstring path = *g_dir + name;
    const bool fresh = GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES;
    if (FILE* f = _wfopen(path.c_str(), L"ab")) {
        if (fresh && head) std::fputs(head, f);
        std::fwrite(text.data(), 1, text.size(), f);
        std::fclose(f);
    }
}
bool Write(const std::wstring& path, const void* a, size_t aBytes, const void* b, size_t bBytes) {
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) return false;
    const bool ok = std::fwrite(a, 1, aBytes, f) == aBytes && (!bBytes || std::fwrite(b, 1, bBytes, f) == bBytes);
    return std::fclose(f) == 0 && ok;
}

// Microsoft's documentation, "Programming Guide for DDS": the header, and the DX10 one after it.
void DdsHead(const Tex& t, uint32_t rowBytes, uint32_t rows, uint32_t (&h)[37]) {
    std::memset(h, 0, sizeof(h));
    const bool blocks = icons::FormatOf(t.format).block == 4;
    h[0] = 0x20534444, h[1] = 124, h[2] = 0x1007 | (blocks ? 0x80000 : 0x8);
    h[3] = t.height, h[4] = t.width, h[5] = blocks ? rowBytes * rows : rowBytes, h[7] = 1;
    h[19] = 32, h[20] = 4, h[21] = 0x30315844;  // "DX10"
    h[27] = 0x1000;
    uint32_t format = t.format;  // a reader wants a typed one
    switch (format) {
        case 27: format = 28; break;
        case 90: format = 87; break;
        case 70: case 73: case 76: case 79: case 82: case 94: case 97: ++format; break;
        default: break;
    }
    h[32] = format, h[33] = 3, h[35] = 1;
}

void WriteTexture(Job& j, const uint8_t* data) {
    const uint8_t* p = data + j.whole.at.Offset;
    const uint32_t pitch = j.whole.at.Footprint.RowPitch;
    const uint64_t hash = icons::HashRows(p, pitch, j.rowBytes, j.rows);
    const icons::Format f = icons::FormatOf(j.tex.format);
    {
        const Exclusive lock(&g_lock);
        const auto it = g_tex->find(j.key);
        if (it != g_tex->end() && it->second.serial == j.tex.serial) it->second.reading = false, it->second.hash = hash;
    }
    char name[96] = "";
    if (g_dump) {
        std::snprintf(name, sizeof(name), "tex_%04u_%ux%u_%s%s%.0d.dds", j.tex.id, j.tex.width, j.tex.height, f.name, j.tex.reads > 1 ? "_r" : "", j.tex.reads > 1 ? j.tex.reads : 0);
        uint32_t head[37];
        DdsHead(j.tex, j.rowBytes, j.rows, head);
        std::vector<uint8_t> tight(static_cast<size_t>(j.rowBytes) * j.rows);
        for (uint32_t y = 0; y < j.rows; ++y) std::memcpy(&tight[static_cast<size_t>(y) * j.rowBytes], p + static_cast<size_t>(y) * pitch, j.rowBytes);
        if (!Write(*g_dir + std::wstring(name, name + std::strlen(name)), head, sizeof(head), tight.data(), tight.size())) std::strcat(name, " NOT WRITTEN");
    }
    char line[320];
    std::snprintf(line, sizeof(line), "%u,%u,%u,%u,%s,%u,0x%X,0x%X,%llu,%u,%d,%016llx,%s\n", j.tex.id, j.tex.width, j.tex.height, j.tex.mips, f.name, j.tex.format, j.tex.flags,
                  j.tex.state.Last(), static_cast<unsigned long long>(j.tex.firstMs), j.tex.writes, j.tex.reads, static_cast<unsigned long long>(hash), name);
    Append(L"textures.csv", line, "id,width,height,mips,format,dxgi,flags,state,first_ms,writes,read,hash,file\n");
    Log("icons: probe: the UI draws with texture %u: %ux%u %s (%u), %u mips, state 0x%X, %u writes seen, bytes %016llx", j.tex.id, j.tex.width, j.tex.height, f.name, j.tex.format, j.tex.mips,
        j.tex.state.Last(), j.tex.writes, static_cast<unsigned long long>(hash));
}

bool WriteBmp(const std::wstring& path, const Picture& pic, const uint8_t* data) {
    const uint32_t row = (pic.width * 3 + 3) & ~3u;
    std::vector<uint8_t> out(static_cast<size_t>(row) * pic.height);
    const uint8_t* const p = data + pic.at.Offset;
    const uint8_t family = icons::FormatOf(pic.format).family;
    for (uint32_t y = 0; y < pic.height; ++y) {
        const uint8_t* s = p + static_cast<size_t>(y) * pic.at.Footprint.RowPitch;
        uint8_t* d = &out[static_cast<size_t>(pic.height - 1 - y) * row];
        for (uint32_t x = 0; x < pic.width; ++x, s += 4, d += 3) {
            if (family == 13) {  // ten bits a channel
                uint32_t v;
                std::memcpy(&v, s, 4);
                d[2] = static_cast<uint8_t>(v >> 2), d[1] = static_cast<uint8_t>(v >> 12), d[0] = static_cast<uint8_t>(v >> 22);
            } else {
                const bool bgr = family == 2;
                d[0] = s[bgr ? 0 : 2], d[1] = s[1], d[2] = s[bgr ? 2 : 0];
            }
        }
    }
    uint8_t head[54] = {'B', 'M'};
    const auto put = [&](size_t at, uint32_t v) { std::memcpy(head + at, &v, 4); };
    put(2, static_cast<uint32_t>(sizeof(head) + out.size())), put(10, sizeof(head)), put(14, 40), put(18, pic.width), put(22, pic.height);
    put(26, 1 | 24 << 16), put(34, static_cast<uint32_t>(out.size()));
    return Write(path, head, sizeof(head), out.data(), out.size());
}

std::string Where(const std::vector<Region>& all, uint64_t va, uint64_t bytes) {
    for (const Region& r : all) {
        if (r.at == ~0ull || va < r.va || va >= r.va + r.bytes) continue;
        char t[64];
        std::snprintf(t, sizeof(t), "%llu:%llu", static_cast<unsigned long long>(r.at + (va - r.va)), static_cast<unsigned long long>(std::min(bytes, r.va + r.bytes - va)));
        return t;
    }
    return "-";
}

void WriteShot(Job& j, const uint8_t* data) {
    char base[32], t[256];
    std::snprintf(base, sizeof(base), "shot_%03d", j.shot);
    const std::wstring stem = *g_dir + std::wstring(base, base + std::strlen(base));
    if (j.screen.width) WriteBmp(stem + L"_back.bmp", j.screen, data);
    if (j.hud.width) WriteBmp(stem + L"_hud.bmp", j.hud, data);
    Write(stem + L".bin", data, static_cast<size_t>(j.regionBytes), nullptr, 0);
    // One line a draw. Places in the .bin are "from:bytes".
    std::string out = "order,list,pso,vs,ps,blend,topology,layout,textures,views,tables,constants,vertices,indices,indexed,count,instances,first,base,first_instance\n";
    std::vector<void*> lists;
    std::set<uint32_t> used;
    int order = 0;
    for (const Draw& d : j.draws) {
        size_t l = static_cast<size_t>(std::find(lists.begin(), lists.end(), d.b.list) - lists.begin());
        if (l == lists.size()) lists.push_back(d.b.list);
        effect::book::Page page;
        const bool known = effect::book::Find(d.b.pso, &page);
        std::snprintf(t, sizeof(t), "%d,%zu,%llx,%016llx,%016llx,", order++, l, static_cast<unsigned long long>(d.b.pso), static_cast<unsigned long long>(page.vs), static_cast<unsigned long long>(page.ps));
        out += t;
        if (known) out += page.blend ? std::string(effect::book::BlendText(page.src)) + "/" + effect::book::BlendText(page.dst) + "/" + effect::book::BlendText(page.srcA) + "/" + effect::book::BlendText(page.dstA) : "none";
        out += "," + std::to_string(d.b.topology) + ",";
        for (int e = 0; known && e < std::min<int>(page.elements, 8); ++e) {
            const auto& x = page.element[e];
            std::snprintf(t, sizeof(t), "%s%s%u@%u.%u:%u", e ? "|" : "", x.name, x.index, x.slot, x.offset, x.format);
            out += t;
        }
        out += ",";
        for (size_t i = 0; i < d.tex.size(); ++i) out += (i ? "|" : "") + std::to_string(d.tex[i]), used.insert(d.tex[i]);
        out += ",";
        for (size_t i = 0; i < d.views.size(); ++i) out += (i ? "|" : "") + std::to_string(d.views[i]);
        out += ",";
        bool any = false;
        for (uint32_t i = 0; i < kRoots; ++i) {
            if (!d.b.table[i]) continue;
            std::snprintf(t, sizeof(t), "%s%u=%llx", any ? "|" : "", i, static_cast<unsigned long long>(d.b.table[i]));
            out += t;
            any = true;
        }
        out += ",";
        for (size_t i = 0; i < d.cbvs.size(); ++i) out += (i ? "|" : "") + std::to_string(d.cbvs[i].first) + "=" + Where(j.regions, d.cbvs[i].second.first, d.cbvs[i].second.second);
        out += ",";
        any = false;
        for (uint32_t i = 0; i < kVertexSlots; ++i) {
            const auto& v = d.b.vb[i];
            if (!v.BufferLocation) continue;
            const uint64_t from = v.SizeInBytes > kWindow && d.base > 0 ? static_cast<uint64_t>(d.base) * v.StrideInBytes : 0;
            std::snprintf(t, sizeof(t), "%s%u=%s/%u+%llu", any ? "|" : "", i, Where(j.regions, v.BufferLocation + from, v.SizeInBytes - from).c_str(), v.StrideInBytes, static_cast<unsigned long long>(from));
            out += t;
            any = true;
        }
        out += ",";
        if (d.indexed && d.b.ib) {
            const uint32_t size = d.b.ibFormat == DXGI_FORMAT_R32_UINT ? 4 : 2;
            out += Where(j.regions, d.b.ib + static_cast<uint64_t>(d.first) * size, static_cast<uint64_t>(d.count) * size) + "/" + std::to_string(size);
        }
        std::snprintf(t, sizeof(t), ",%d,%u,%u,%u,%d,%u\n", d.indexed ? 1 : 0, d.count, d.instances, d.first, d.base, d.firstInstance);
        out += t;
    }
    Write(stem + L"_draws.csv", out.data(), out.size(), nullptr, 0);
    std::string ids;
    for (const uint32_t id : used) ids += (ids.empty() ? "" : "|") + std::to_string(id);
    std::snprintf(t, sizeof(t), "%d,%llu,%llu,%d,%d,%zu,", j.shot, static_cast<unsigned long long>(j.ms), static_cast<unsigned long long>(j.frame), j.play ? 1 : 0, j.hud.width ? 1 : 0, j.draws.size());
    Append(L"shots.csv", t + ids + "\n", "shot,ms,frame,play,split,draws,textures\n");
    Log("icons: probe: screen %d: %zu UI draws with %zu textures, %s", j.shot, j.draws.size(), used.size(), j.play ? "in play" : "not in play");
}

void WriteUsage() {
    if (g_dir->empty()) return;
    std::string out = "id,width,height,format,flags,draws,frames,first_ms,last_ms,hash\n";
    {
        const Shared lock(&g_lock);
        for (const auto& [r, t] : *g_tex) {
            if (!t.ui) continue;
            char line[200];
            std::snprintf(line, sizeof(line), "%u,%u,%u,%s,0x%X,%llu,%llu,%llu,%llu,%016llx\n", t.id, t.width, t.height, icons::FormatOf(t.format).name, t.flags, static_cast<unsigned long long>(t.draws),
                          static_cast<unsigned long long>(t.frames), static_cast<unsigned long long>(t.firstMs), static_cast<unsigned long long>(t.lastMs), static_cast<unsigned long long>(t.hash));
            out += line;
        }
    }
    Write(*g_dir + L"usage.csv", out.data(), out.size(), nullptr, 0);
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("icons probe");
    uint64_t usageAt = GetTickCount64();
    while (!exiting::Leaving()) {
        WaitForSingleObject(g_wake, 1000);
        for (;;) {
            std::unique_ptr<Job> job;
            {
                const Exclusive lock(&g_jobLock);
                if (g_done->empty()) break;
                job = std::move(g_done->front());
                g_done->pop_front();
            }
            const uint8_t* data = nullptr;
            if (FAILED(job->back->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint8_t**>(&data)))) || !data) continue;
            if (job->shot >= 0) WriteShot(*job, data);
            else WriteTexture(*job, data);
            const D3D12_RANGE none{0, 0};
            job->back->Unmap(0, &none);
            const Exclusive lock(&g_jobLock);
            if (job->backBytes >= kPooled && g_pool->size() < 3) g_pool->push_back({std::move(job->back), job->backBytes});
        }
        if (GetTickCount64() - usageAt >= 5000) {
            usageAt = GetTickCount64();
            WriteUsage();
        }
    }
    return 0;
}

// ---- The Present ------------------------------------------------------------------------------------------------------------------------------------

struct Recorder {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    uint64_t busyUntil = 0;
};
Recorder* g_recorders = new Recorder[3];
ComPtr<ID3D12Fence>* g_fence = new ComPtr<ID3D12Fence>;
uint64_t g_value = 0;

void Turn(ID3D12GraphicsCommandList* list, ID3D12Resource* r, uint32_t from, uint32_t to) {
    if (from == to || (from & to) == to) return;
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {r, 0, static_cast<D3D12_RESOURCE_STATES>(from), static_cast<D3D12_RESOURCE_STATES>(to)};
    list->ResourceBarrier(1, &b);
}
void CopyOut(ID3D12GraphicsCommandList* list, ID3D12Resource* from, uint32_t state, ID3D12Resource* back, const Picture& to) {
    D3D12_TEXTURE_COPY_LOCATION a{}, b{};
    a.pResource = back;
    a.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    a.PlacedFootprint = to.at;
    b.pResource = from;
    b.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    Turn(list, from, state, icons::kCopySource);
    list->CopyTextureRegion(&a, 0, 0, 0, &b, nullptr);
    if ((state & icons::kCopySource) == 0) {
        D3D12_RESOURCE_BARRIER t{};
        t.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        t.Transition = {from, 0, D3D12_RESOURCE_STATE_COPY_SOURCE, static_cast<D3D12_RESOURCE_STATES>(state)};
        list->ResourceBarrier(1, &t);
    }
}

bool ReadBack(ID3D12Device* device, uint64_t bytes, Job* job) {
    if (bytes >= kPooled) {
        const Exclusive lock(&g_jobLock);
        for (size_t i = 0; i < g_pool->size(); ++i) {
            if ((*g_pool)[i].bytes < bytes) continue;
            job->back = std::move((*g_pool)[i].buffer);
            job->backBytes = (*g_pool)[i].bytes;
            g_pool->erase(g_pool->begin() + static_cast<ptrdiff_t>(i));
            return true;
        }
        bytes += bytes / 4;  // room for the next screen's draws
    }
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = d.DepthOrArraySize = d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    job->backBytes = bytes;
    return SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(job->back.ReleaseAndGetAddressOf())));
}

// One list, filled by `fill`, queued with the job.
template <typename Fill>
bool Send(ID3D12Device* device, ID3D12CommandQueue* queue, std::unique_ptr<Job> job, Fill&& fill) {
    if (!*g_fence && FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(g_fence->GetAddressOf())))) return false;
    Recorder* r = nullptr;
    for (int i = 0; i < 3 && !r; ++i)
        if (g_recorders[i].busyUntil <= (*g_fence)->GetCompletedValue()) r = &g_recorders[i];
    if (!r) return false;
    if (!r->allocator && FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&r->allocator)))) return false;
    if (!r->list) {
        if (FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, r->allocator.Get(), nullptr, IID_PPV_ARGS(&r->list)))) return false;
        r->list->Close();
    }
    if (FAILED(r->allocator->Reset()) || FAILED(r->list->Reset(r->allocator.Get(), nullptr))) return false;
    fill(r->list.Get(), *job);
    if (FAILED(r->list->Close())) return false;
    ID3D12CommandList* lists[] = {r->list.Get()};
    queue->ExecuteCommandLists(1, lists);
    queue->Signal(g_fence->Get(), ++g_value);
    r->busyUntil = job->fence = g_value;
    g_flying->push_back(std::move(job));
    return true;
}

// The draws' tables, as they stand now: which textures they name. Under the lock of the textures.
void Resolve(Draw& d, uint64_t ms, std::set<uint32_t>* used, std::vector<ID3D12Resource*>* fresh) {
    std::shared_ptr<const Layout> layout;
    {
        const Shared lock(&g_rootLock);
        if (const auto it = g_roots->find(d.b.root); it != g_roots->end()) layout = it->second;
    }
    static const std::vector<Span> kGuess = {{0, 4, false}};  // a signature that was not seen
    for (uint32_t p = 0; p < kRoots; ++p) {
        if (d.b.cbv[p]) d.cbvs.push_back({p, {d.b.cbv[p], kConstants}});
        Heap h;
        if (!d.b.table[p] || !HeapOf(d.b.table[p], true, &h)) continue;
        const uint64_t from = (d.b.table[p] - h.gpu) / h.inc, most = h.bytes / h.inc;
        const std::vector<Span>& spans = layout ? (p < layout->params.size() ? layout->params[p] : kGuess) : kGuess;
        for (const Span& s : spans) {
            for (uint32_t k = 0; k < std::min(s.count, 16u) && from + s.first + k < most; ++k) {
                const Desc& x = h.d[from + s.first + k];
                const uint32_t kind = x.kind.load(std::memory_order_relaxed), more = x.more.load(std::memory_order_relaxed);
                const uint64_t what = x.what.load(std::memory_order_relaxed);
                if (kind == kConstantBuffer) d.cbvs.push_back({100 + p + 100 * (s.first + k), {what, std::min<uint64_t>(more, kWindow)}});
                if (kind != kTexture) continue;
                auto* const r = reinterpret_cast<ID3D12Resource*>(what);
                const auto it = g_tex->find(r);
                if (it == g_tex->end()) continue;  // gone, or made before the probe: a descriptor nobody reads any more
                Tex& t = it->second;
                if (!t.ui) t.ui = true, t.firstMs = ms;
                t.lastMs = ms;
                ++t.draws;
                if (used->insert(t.id).second) ++t.frames;
                d.tex.push_back(t.id);
                d.views.push_back(more);
                const bool readable = !(t.flags & (D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS));
                if (readable && !t.reading && (!t.reads || (t.reads < kReads && t.writes != t.readWrites)) && g_frame.load(std::memory_order_relaxed) >= t.writtenAt + kQuiet) fresh->push_back(r);
            }
        }
    }
}

void ReadTexture(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* r) {
    auto job = std::make_unique<Job>();
    {
        const Exclusive lock(&g_lock);
        const auto it = g_tex->find(r);
        if (it == g_tex->end()) return;
        Tex& t = it->second;
        ++t.reads;
        t.readWrites = t.writes;
        t.reading = true;
        job->tex = t;
        job->key = r;
        job->held.push_back(r);  // it stands in this frame's UI draws: the game holds it too
    }
    const auto fail = [&] {  // counted as read: not asked for again
        const Exclusive lock(&g_lock);
        const auto it = g_tex->find(r);
        if (it != g_tex->end() && it->second.serial == job->tex.serial) it->second.reading = false;
    };
    const D3D12_RESOURCE_DESC d = r->GetDesc();
    UINT rows = 0;
    UINT64 rowBytes = 0, total = 0;
    device->GetCopyableFootprints(&d, 0, 1, 0, &job->whole.at, &rows, &rowBytes, &total);
    job->rowBytes = static_cast<uint32_t>(rowBytes), job->rows = rows;
    if (d.SampleDesc.Count != 1 || total > kMostTexture || !ReadBack(device, total, job.get())) {
        Log("icons: probe: texture %u, %ux%u %s, is not read (%llu bytes, %u samples)", job->tex.id, job->tex.width, job->tex.height, icons::FormatOf(job->tex.format).name, static_cast<unsigned long long>(total), d.SampleDesc.Count);
        fail();
        return;
    }
    const uint32_t state = job->tex.state.Resting();
    ID3D12Resource* const back = job->back.Get();
    const Picture whole = job->whole;
    auto* const raw = job.get();
    const Tex tex = raw->tex;
    if (!Send(device, queue, std::move(job), [&](ID3D12GraphicsCommandList* list, Job&) { CopyOut(list, r, state, back, whole); })) {
        const Exclusive lock(&g_lock);
        const auto it = g_tex->find(r);
        if (it != g_tex->end() && it->second.serial == tex.serial) it->second.reading = false, --it->second.reads;  // later
    }
}

void AddRegion(std::vector<Region>* all, uint64_t va, uint64_t bytes) {
    if (!va || !bytes) return;
    for (Region& r : *all)
        if (va >= r.va && va <= r.va + r.bytes && r.bytes < (1u << 20)) {  // the same, or straight on
            r.bytes = std::max(r.bytes, va + bytes - r.va);
            return;
        }
    all->push_back({va, bytes, ~0ull});
}

bool TakeShot(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* backbuffer, std::vector<Draw> draws, int number) {
    auto job = std::make_unique<Job>();
    job->shot = number;
    job->ms = GetTickCount64() - g_startMs;
    job->frame = g_frame.load(std::memory_order_relaxed);
    job->play = icons::PlayNow();
    for (const Draw& d : draws) {
        for (const auto& c : d.cbvs) AddRegion(&job->regions, c.second.first, c.second.second);
        for (const auto& v : d.b.vb) {
            if (!v.BufferLocation) continue;
            const uint64_t from = v.SizeInBytes > kWindow && d.base > 0 ? static_cast<uint64_t>(d.base) * v.StrideInBytes : 0;
            if (from < v.SizeInBytes) AddRegion(&job->regions, v.BufferLocation + from, std::min<uint64_t>(v.SizeInBytes - from, kWindow));
        }
        const uint32_t size = d.b.ibFormat == DXGI_FORMAT_R32_UINT ? 4 : 2;
        if (d.indexed && d.b.ib && static_cast<uint64_t>(d.first) * size < d.b.ibBytes) AddRegion(&job->regions, d.b.ib + static_cast<uint64_t>(d.first) * size, static_cast<uint64_t>(d.count) * size);
    }
    struct From {
        ID3D12Resource* r;
        uint64_t offset;
    };
    std::vector<From> from(job->regions.size());
    uint64_t at = 0;
    {
        const Exclusive lock(&g_lock);
        for (size_t i = 0; i < job->regions.size(); ++i) {
            Region& r = job->regions[i];
            auto it = g_buf->upper_bound(r.va);
            if (it == g_buf->begin()) continue;
            --it;
            const uint64_t offset = r.va - it->first;
            if (offset >= it->second.bytes) continue;
            r.bytes = std::min(r.bytes, it->second.bytes - offset);
            if (at + r.bytes > kMostShotBytes) continue;
            r.at = at;
            at += (r.bytes + 15) & ~15ull;
            from[i] = {it->second.r, offset};
            job->held.push_back(it->second.r);  // this frame's draws use it: the game holds it too
        }
    }
    job->regionBytes = at;
    ComPtr<ID3D12Resource> hud;
    hud.Attach(uisplit::OurTexture());
    const auto picture = [&](ID3D12Resource* r, Picture* out) {
        if (!r) return;
        const D3D12_RESOURCE_DESC d = r->GetDesc();
        const uint8_t family = icons::FormatOf(static_cast<uint32_t>(d.Format)).family;
        if ((family != 1 && family != 2 && family != 13) || d.SampleDesc.Count != 1) return;
        UINT64 total = 0;
        at = (at + 511) & ~511ull;
        device->GetCopyableFootprints(&d, 0, 1, at, &out->at, nullptr, nullptr, &total);
        at += total;
        out->width = static_cast<uint32_t>(d.Width), out->height = d.Height, out->format = static_cast<uint32_t>(d.Format);
    };
    picture(backbuffer, &job->screen);
    picture(hud.Get(), &job->hud);
    if (!at || !ReadBack(device, at, job.get())) return false;
    job->draws = std::move(draws);
    if (hud) job->held.push_back(hud);
    return Send(device, queue, std::move(job), [&](ID3D12GraphicsCommandList* list, Job& j) {
        for (size_t i = 0; i < j.regions.size(); ++i)
            if (from[i].r) list->CopyBufferRegion(j.back.Get(), j.regions[i].at, from[i].r, from[i].offset, j.regions[i].bytes);
        if (j.screen.width) CopyOut(list, backbuffer, D3D12_RESOURCE_STATE_PRESENT, j.back.Get(), j.screen);
        if (j.hud.width) CopyOut(list, hud.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, j.back.Get(), j.hud);
    });
}

}  // namespace

void Start(const std::wstring& dir) {
    const icons::Settings s = icons::Now();
    if (!s.probe) return;
    g_dump = s.dump;
    g_startMs = GetTickCount64();
    if (g_dump) {
        std::wstring folder = dir + L"rubiconvr_icons";
        if (!s.folder.empty()) {
            const int n = MultiByteToWideChar(CP_UTF8, 0, s.folder.c_str(), -1, nullptr, 0);
            std::wstring w(static_cast<size_t>(n > 0 ? n : 1), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, s.folder.c_str(), -1, w.data(), n);
            w.resize(wcslen(w.c_str()));
            if (!w.empty()) folder = w;
        }
        while (!folder.empty() && (folder.back() == L'\\' || folder.back() == L'/')) folder.pop_back();
        CreateDirectoryW(folder.c_str(), nullptr);
        SYSTEMTIME t{};
        GetLocalTime(&t);
        wchar_t name[40];
        swprintf_s(name, L"\\%04d%02d%02d_%02d%02d%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        folder += name;
        if (CreateDirectoryW(folder.c_str(), nullptr)) *g_dir = folder + L"\\";
        Log("icons: probe: %s %ls", g_dir->empty() ? "NOTHING IS WRITTEN: cannot make the folder" : "what the UI draws with goes to", folder.c_str());
        if (g_dir->empty()) g_dump = false;
    }
    effect::book::SetWanted(true);  // the pipelines' vertex layouts, noted as they are made
    g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    listmirror::SetIconEvent(&OnEvent);
    g_on.store(true, std::memory_order_release);
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) {
        SetThreadPriority(t, THREAD_PRIORITY_LOWEST);
        CloseHandle(t);
    }
}

void OnFileSaved() { g_shotAsked.store(true, std::memory_order_release); }

void HeapMade(ID3D12DescriptorHeap* heap, const D3D12_DESCRIPTOR_HEAP_DESC& desc, unsigned increment) {
    if (!heap || !desc.NumDescriptors || !increment) return;
    Heap h;
    h.cpu = heap->GetCPUDescriptorHandleForHeapStart().ptr;
    if (desc.Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE) h.gpu = heap->GetGPUDescriptorHandleForHeapStart().ptr;
    h.inc = increment;
    h.bytes = static_cast<uint64_t>(desc.NumDescriptors) * increment;
    h.d = static_cast<Desc*>(std::calloc(desc.NumDescriptors, sizeof(Desc)));
    if (!h.d) return;
    const Exclusive lock(&g_heapLock);
    std::erase_if(*g_heaps, [&](const Heap& o) { return o.cpu < h.cpu + h.bytes && h.cpu < o.cpu + o.bytes; });
    g_heaps->push_back(h);
    g_heapTurn.fetch_add(1, std::memory_order_acq_rel);
}

void SrvMade(ID3D12Resource* resource, const D3D12_SHADER_RESOURCE_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE slot) {
    if (icons::Ours::Here()) return;
    if (!resource || (desc && desc->ViewDimension != D3D12_SRV_DIMENSION_TEXTURE2D && desc->ViewDimension != D3D12_SRV_DIMENSION_TEXTURE2DARRAY)) {
        SetDesc(slot.ptr, 0, kNothing, 0);
        return;
    }
    SetDesc(slot.ptr, reinterpret_cast<uint64_t>(resource), kTexture, desc ? static_cast<uint32_t>(desc->Format) : 0);
}

void CbvMade(const D3D12_CONSTANT_BUFFER_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE slot) {
    SetDesc(slot.ptr, desc ? desc->BufferLocation : 0, desc ? kConstantBuffer : kNothing, desc ? desc->SizeInBytes : 0);
}

void Copied(unsigned n, D3D12_CPU_DESCRIPTOR_HANDLE dst, D3D12_CPU_DESCRIPTOR_HANDLE src) {
    Heap to, from;
    if (!n || !HeapOf(dst.ptr, false, &to)) return;
    const bool known = HeapOf(src.ptr, false, &from);
    const uint64_t d0 = (dst.ptr - to.cpu) / to.inc, dn = to.bytes / to.inc;
    const uint64_t s0 = known ? (src.ptr - from.cpu) / from.inc : 0, sn = known ? from.bytes / from.inc : 0;
    for (unsigned i = 0; i < n && d0 + i < dn; ++i) {
        Desc& d = to.d[d0 + i];
        const Desc* s = s0 + i < sn ? &from.d[s0 + i] : nullptr;
        d.what.store(s ? s->what.load(std::memory_order_relaxed) : 0, std::memory_order_relaxed);
        d.kind.store(s ? s->kind.load(std::memory_order_relaxed) : 0, std::memory_order_relaxed);
        d.more.store(s ? s->more.load(std::memory_order_relaxed) : 0, std::memory_order_relaxed);
    }
}

void RootSignatureMade(ID3D12RootSignature* rs, const void* blob, size_t bytes) {
    ComPtr<ID3D12VersionedRootSignatureDeserializer> reader;
    const D3D12_VERSIONED_ROOT_SIGNATURE_DESC* d = nullptr;
    if (!rs || !blob || FAILED(D3D12CreateVersionedRootSignatureDeserializer(blob, bytes, IID_PPV_ARGS(&reader))) || !reader ||
        FAILED(reader->GetRootSignatureDescAtVersion(D3D_ROOT_SIGNATURE_VERSION_1_1, &d)) || !d)
        return;
    auto layout = std::make_shared<Layout>();
    layout->params.resize(d->Desc_1_1.NumParameters);
    for (UINT i = 0; i < d->Desc_1_1.NumParameters; ++i) {
        const D3D12_ROOT_PARAMETER1& p = d->Desc_1_1.pParameters[i];
        if (p.ParameterType != D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE) continue;
        uint32_t next = 0;
        for (UINT r = 0; r < p.DescriptorTable.NumDescriptorRanges; ++r) {
            const D3D12_DESCRIPTOR_RANGE1& x = p.DescriptorTable.pDescriptorRanges[r];
            const uint32_t first = x.OffsetInDescriptorsFromTableStart == D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND ? next : x.OffsetInDescriptorsFromTableStart;
            const uint32_t count = std::min<UINT>(x.NumDescriptors, 1u << 20);
            next = first + count;
            if (x.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_SRV || x.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_CBV)
                layout->params[i].push_back({first, count, x.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_CBV});
        }
    }
    const Exclusive lock(&g_rootLock);
    (*g_roots)[reinterpret_cast<uint64_t>(rs)] = std::move(layout);
}

void ResourceMade(ID3D12Resource* r, uint32_t state) {
    const D3D12_RESOURCE_DESC d = r->GetDesc();
    const bool buffer = d.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER;
    if (!buffer && d.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D) return;
    const uint64_t va = buffer ? r->GetGPUVirtualAddress() : 0;
    if (buffer && !va) return;
    uint64_t serial = 0;
    {
        const Exclusive lock(&g_lock);
        if (buffer ? g_buf->count(va) && (*g_buf)[va].r == r : g_tex->count(r) != 0) return;  // one call through two hooks
        serial = ++g_serial;
        if (buffer) {
            (*g_buf)[va] = {r, serial, d.Width};
        } else {
            Tex t;
            t.id = ++g_nextId;
            t.serial = serial;
            t.width = static_cast<uint32_t>(d.Width), t.height = d.Height, t.mips = d.MipLevels, t.format = static_cast<uint32_t>(d.Format), t.flags = static_cast<uint32_t>(d.Flags);
            t.state = icons::States(state);
            t.writtenAt = g_frame.load(std::memory_order_relaxed);
            (*g_tex)[r] = t;
            if (!(d.Flags & (D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS))) {
                const uint32_t b = BitOf(r);
                g_filter[b >> 6].fetch_or(1ull << (b & 63), std::memory_order_relaxed);
            }
        }
    }
    auto* notice = new Notice(r, va, serial);
    r->SetPrivateDataInterface(kNotice, notice);
    notice->Release();
}

void Barriers(UINT n, const D3D12_RESOURCE_BARRIER* b) {
    for (UINT i = 0; i < n; ++i) {
        if (b[i].Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION || (b[i].Flags & D3D12_RESOURCE_BARRIER_FLAG_BEGIN_ONLY) || !MayBe(b[i].Transition.pResource)) continue;
        const auto& t = b[i].Transition;
        const Exclusive lock(&g_lock);
        if (const auto it = g_tex->find(t.pResource); it != g_tex->end()) it->second.state.Set(t.Subresource, static_cast<uint32_t>(t.StateAfter));
    }
}

void TextureWritten(void* texture) {
    if (!MayBe(texture)) return;
    const Exclusive lock(&g_lock);
    if (const auto it = g_tex->find(static_cast<ID3D12Resource*>(texture)); it != g_tex->end()) {
        ++it->second.writes;
        it->second.writtenAt = g_frame.load(std::memory_order_relaxed);
    }
}

void Present(ID3D12Resource* backbuffer, ID3D12CommandQueue* queue) {
    const uint64_t frame = g_frame.fetch_add(1, std::memory_order_relaxed) + 1;
    const icons::Ours ours;
    const listmirror::OwnLists own;
    // What has arrived goes to the thread.
    if (*g_fence && !g_flying->empty()) {
        const uint64_t done = (*g_fence)->GetCompletedValue();
        std::vector<std::unique_ptr<Job>> here;
        for (size_t i = 0; i < g_flying->size();) {
            if ((*g_flying)[i]->fence > done) {
                ++i;
                continue;
            }
            here.push_back(std::move((*g_flying)[i]));
            g_flying->erase(g_flying->begin() + static_cast<ptrdiff_t>(i));
        }
        for (auto& j : here) j->held.clear();
        if (!here.empty()) {
            const Exclusive lock(&g_jobLock);
            for (auto& j : here) g_done->push_back(std::move(j));
            SetEvent(g_wake);
        }
    }
    const bool looked = g_look.exchange(frame % kEvery == 0, std::memory_order_acq_rel);
    if (!looked) return;
    std::vector<Draw> draws;
    {
        const Exclusive lock(&g_drawLock);
        draws.swap(*g_draws);
    }
    ComPtr<ID3D12Device> device;
    const uint64_t ms = GetTickCount64() - g_startMs;
    static uint64_t heardMs = 0;
    if (!draws.empty()) heardMs = ms;
    if (ms - heardMs >= 30000) {
        heardMs = ms;
        Log("icons: probe: no draw of the UI in the last 30 s (it needs native stereo and the VR UI: rubiconvr_native.txt, rubiconvr_vr_ui.txt)");
    }
    if (draws.empty() || FAILED(realdevice::Of(queue, &device))) return;
    std::set<uint32_t> used;
    std::vector<ID3D12Resource*> fresh;
    {
        const Exclusive lock(&g_lock);
        for (Draw& d : draws) Resolve(d, ms, &used, &fresh);
    }
    if (!fresh.empty() && g_flying->size() < 3) ReadTexture(device.Get(), queue, fresh.front());

    // A screen: when the UI draws with a set of textures not seen before, two looks in a row; when its draws are others than on the last
    // screen, once they stand still (a menu held for three seconds is caught), or after a while when they never do; and whenever the file is saved.
    static std::set<uint64_t> seen;
    static uint64_t before = 0, lastMs = 0, drawnBefore = 0, drawnLast = 0;
    static int shots = 0;
    uint64_t drawn = icons::kHashStart;
    for (const Draw& d : draws) {
        drawn = icons::Hash(reinterpret_cast<const uint8_t*>(&d.count), sizeof(d.count), drawn);
        for (const uint32_t id : d.tex) drawn = icons::Hash(reinterpret_cast<const uint8_t*>(&id), sizeof(id), drawn);
    }
    const bool still = drawn == drawnBefore;
    drawnBefore = drawn;
    uint64_t set = icons::kHashStart;
    for (const uint32_t id : used) set = icons::Hash(reinterpret_cast<const uint8_t*>(&id), sizeof(id), set);
    const bool steady = set == before;
    before = set;
    const bool asked = g_shotAsked.load(std::memory_order_acquire);
    const bool wanted = asked || (steady && !seen.count(set) && ms - lastMs >= 1000) || (drawn != drawnLast && ((still && ms - lastMs >= 1500) || ms - lastMs >= (icons::PlayNow() ? 6000u : 3000u)));
    static uint64_t toldMs = 0;
    if (ms - toldMs >= 5000) {
        toldMs = ms;
        const Shared lock(&g_lock);
        size_t ui = 0;
        for (const auto& [r, t] : *g_tex) ui += t.ui;
        Log("icons: probe: %zu UI draws in this frame with %zu textures; %zu of the game's %zu textures seen in the UI so far, %d screens; %llu indirect UI draws, %llu barriers of the newer kind", draws.size(),
            used.size(), ui, g_tex->size(), shots, static_cast<unsigned long long>(g_indirect.load()), static_cast<unsigned long long>(g_newBarriers.load()));
    }
    if (!g_dump || !wanted || shots >= kMostShots || g_flying->size() >= 3) return;
    if (!TakeShot(device.Get(), queue, backbuffer, std::move(draws), shots)) return;
    ++shots;
    seen.insert(set);
    lastMs = ms;
    drawnLast = drawn;
    if (asked) g_shotAsked.store(false, std::memory_order_release);
}

}  // namespace rv::iconprobe
