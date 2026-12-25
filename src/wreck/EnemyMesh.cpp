// The enemies' draws: see wreck/EnemyMesh.h and docs/WRECK.md. Written for this mod.
//
// Threads:
// - The game's recording threads run OnEvent (render/ListMirror.h): what each list has bound, and of a few draws a frame a note in a ring. No
//   lock but at a list's first draw into a target, no allocation, no log. While no enemy is near it returns at once.
// - The game's submitting thread runs OnEcl: of the noted draws in the lists it submits, the first bytes of the constants they read are taken
//   out of upload memory. By then the game has written them, and it has not built over them yet.
// - Our own thread, once a frame: who is where, whose the matrices are, the stories, the log.
#include "wreck/EnemyMesh.h"

#include <emmintrin.h>
#include <intrin.h>
#include <smmintrin.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>

#include "body/DrawHide.h"
#include "bridge/Bridge.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "common/Switches.h"
#include "effect/PipelineBook.h"
#include "nstereo/BoundPlaces.h"
#include "render/ListMirror.h"
#include "render/NsProbe.h"
#include "render/NsReplay.h"

namespace rv::wreck {
namespace {

namespace lm = listmirror;
namespace book = effect::book;
using namespace draws;
using drawhide::Pass;

constexpr int kRoots = 32;                 // root parameters kept
constexpr int kLists = 2048;               // a power of two
constexpr uint32_t kSites = 32768;         // a power of two
constexpr uint32_t kRecs = 4096;           // a power of two: some four frames of notes
constexpr uint32_t kHotKeys = 1024;        // a power of two
constexpr int kLooksAFrame = 64;           // draws not known to be an enemy's looked at in a frame
constexpr int kHotsAFrame = 700;           // ... and draws of the enemies'
constexpr uint32_t kOfOneSite = 4;         // draws of one mesh looked at in one frame: the player's AC may have the same part, and be drawn first
constexpr size_t kDataBytes = 256u << 10;  // of constants taken in a frame
constexpr uint32_t kFirstBytes = 256;      // of each constant buffer of a draw not known yet
constexpr uint32_t kFewBytes = 144;        // three matrices: enough to say whose it is
constexpr uint32_t kOneBytes = 48;         // ... and of the other places
constexpr uint32_t kWholeBytes = 12u << 10;
constexpr uint32_t kHotFrames = 240;       // a draw is an enemy's for so long after it was last seen to be
constexpr int kMostWatched = 6;            // living enemies whose draws are written down

enum RootKind : uint8_t { kNone, kCbv, kSrv, kTable };

struct DrawId {
    uint64_t ib = 0;
    uint32_t count = 0, first = 0;
    int32_t base = 0;
};
uint64_t Mix(uint64_t x) {
    x ^= x >> 31;
    x *= 0xBF58476D1CE4E5B9ull;
    x ^= x >> 29;
    x *= 0x94D049BB133111EBull;
    x ^= x >> 32;
    return x ? x : 1;
}
uint64_t MeshKey(const DrawId& d) { return Mix(drawhide::KeyId(d.ib, d.count, d.first) ^ static_cast<uint32_t>(d.base) * 0x9E3779B97F4A7C15ull); }

// What a list has bound for its next draw.
struct Bound {
    uint64_t pso = 0, rootSig = 0, ib = 0;
    uint32_t ibBytes = 0, ibFormat = 0, rtv = 0;
    D3D12_VERTEX_BUFFER_VIEW vb[kSlots]{};
    uint64_t root[kRoots]{};
    uint8_t kind[kRoots]{};
    uint8_t topology = 0, targets = 0;
    Pass pass = Pass::Unknown;
    uint16_t width = 0, height = 0;
};
struct ListState {
    std::atomic<void*> list{nullptr};
    uint32_t epoch = 0;  // of its last Reset seen while listening
    uint32_t last = 0;   // its newest note (a serial), 0: none
    Bound b;
};

// A mesh in one pipeline: where its bones are bound, and when it is looked at next. A place is a root and, for a table, a descriptor.
struct Site {
    std::atomic<uint64_t> id{0};
    std::atomic<uint32_t> due{0}, hotUntil{0}, born{0}, drawn{0}, wholeDue{0};
    std::atomic<uint32_t> looking{0};           // the frame it is looked at in ...
    std::atomic<uint16_t> count{0}, before{0};  // ... of its draws in this frame and in the last: a few, not always the same ones
    std::atomic<uint64_t> places{0};  // up to three, 16 bits each, the bones' own first
};
constexpr uint16_t PlaceCode(bool table, int root, int desc) { return static_cast<uint16_t>(0x8000 | (table ? 0x4000 : 0) | root << 8 | (desc & 255)); }
constexpr bool IsTable(uint16_t p) { return p & 0x4000; }
constexpr int RootOf(uint16_t p) { return p >> 8 & 31; }
constexpr int DescOf(uint16_t p) { return p & 255; }

struct Rec {
    std::atomic<uint32_t> serial{0};  // 0: being written
    uint32_t next = 0;                // the note before it of the same list
    void* list = nullptr;
    uint32_t frame = 0, instances = 0;
    int site = 0;
    bool hot = false;
    DrawId id;
    uint64_t key = 0;
    Bound b;
    uint64_t earlyVa = 0;             // where the bones were bound as the draw was recorded, and their first bytes then
    float early[12] = {};
};

struct Blob {
    uint16_t place = 0;
    bool reachable = false;           // in memory the processor can read
    uint32_t bytes = 0, got = 0, at = 0;  // the buffer's (0: not known), what was taken, and where it is in `data`
    uint64_t va = 0;
};
struct Seen {
    uint32_t frame = 0, instances = 0;
    int site = 0;
    bool hot = false;
    DrawId id;
    uint64_t key = 0;
    Bound b;
    uint64_t earlyVa = 0;
    float early[12] = {};
    int first = 0, blobs = 0;
};
struct Take {
    static constexpr int kSeen = 1024, kBlobs = 6144;
    int seen = 0, blobs = 0;
    size_t used = 0;
    Seen s[kSeen];
    Blob b[kBlobs];
    alignas(16) uint8_t data[kDataBytes];
    void Clear() { seen = blobs = 0, used = 0; }
};

struct Store {
    ListState list[kLists];
    Site site[kSites];
    struct {
        std::atomic<uint64_t> key{0};
        std::atomic<uint32_t> until{0};
    } hotKey[kHotKeys];               // the enemies' meshes: their draws in the other passes are looked at too
    Rec rec[kRecs];
    Take take[2];
};
Store* g_store = nullptr;

std::atomic<bool> g_armed{false}, g_listen{false};
std::atomic<uint32_t> g_epoch{1}, g_frame{1}, g_serial{0};
std::atomic<bool> g_census{false};   // this frame every draw of the enemies' is noted
std::atomic<bool> g_dying{false};    // ... and every frame while a dead one is watched
std::atomic<int> g_looks{0}, g_hots{0};
std::atomic<PeopleFn> g_people{nullptr};
SRWLOCK g_takeLock = SRWLOCK_INIT;   // the submitting threads and Present; never held by our own thread
Take* g_take = nullptr;              // being filled
Take* g_job = nullptr;               // our thread's while g_jobBusy
std::atomic<bool> g_jobBusy{false};
std::atomic<ID3D12CommandQueue*> g_queue{nullptr};  // the one the enemies are drawn on (held)
MeshCopy* g_copy = nullptr;
HANDLE g_wake = nullptr;
std::wstring g_dir;
double g_ticksPerMs = 1;
int64_t g_startTicks = 0;
uint64_t g_startCycles = 0;

// What it costs, and what was lost.
std::atomic<uint64_t> g_calls{0}, g_callTicks{0}, g_eclTicks{0}, g_eclMost{0}, g_frames{0}, g_noted{0}, g_lost{0}, g_full{0};

int64_t Ticks() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
void Raise(std::atomic<uint64_t>& a, uint64_t v) {
    uint64_t was = a.load(std::memory_order_relaxed);
    while (v > was && !a.compare_exchange_weak(was, v, std::memory_order_relaxed)) {}
}

// Upload memory is written past the caches: read with streaming loads. Guarded: the game may free a buffer.
bool StreamRead(void* dst, const uint8_t* src, size_t n) {  // both on 16 bytes, `n` too
    __try {
        auto* d = static_cast<__m128i*>(dst);
        auto* s = reinterpret_cast<__m128i*>(const_cast<uint8_t*>(src));
        for (size_t i = 0; i < n / 16; ++i) _mm_store_si128(d + i, _mm_stream_load_si128(s + i));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

// ---- The recording threads ------------------------------------------------------------------------------------------------

thread_local ListState* t_list = nullptr;
thread_local uint32_t t_sample = 0;

ListState* ListOf(void* list, bool make) {
    if (t_list && t_list->list.load(std::memory_order_relaxed) == list) return t_list;
    size_t at = static_cast<size_t>(Mix(reinterpret_cast<uint64_t>(list))) & (kLists - 1);
    for (int i = 0; i < 64; ++i, at = (at + 1) & (kLists - 1)) {
        void* is = g_store->list[at].list.load(std::memory_order_acquire);
        if (!is && !make) return nullptr;
        if (!is && g_store->list[at].list.compare_exchange_strong(is, list, std::memory_order_acq_rel)) is = list;
        if (is == list) return t_list = &g_store->list[at];
    }
    return nullptr;
}
int SiteOf(uint64_t id) {
    size_t at = static_cast<size_t>(id) & (kSites - 1);
    for (int i = 0; i < 32; ++i, at = (at + 1) & (kSites - 1)) {
        uint64_t is = g_store->site[at].id.load(std::memory_order_acquire);
        if (!is && g_store->site[at].id.compare_exchange_strong(is, id, std::memory_order_acq_rel)) is = id;
        if (is == id) return static_cast<int>(at);
    }
    return -1;
}

bool KeyHot(uint64_t key, uint32_t frame) {
    for (size_t i = 0, at = static_cast<size_t>(key >> 20) & (kHotKeys - 1); i < 8; ++i, at = (at + 1) & (kHotKeys - 1))
        if (g_store->hotKey[at].key.load(std::memory_order_relaxed) == key) return g_store->hotKey[at].until.load(std::memory_order_relaxed) > frame;
    return false;
}
void MakeKeyHot(uint64_t key, uint32_t frame) {  // our own thread only
    size_t free_ = kHotKeys;
    for (size_t i = 0, at = static_cast<size_t>(key >> 20) & (kHotKeys - 1); i < 8; ++i, at = (at + 1) & (kHotKeys - 1)) {
        auto& h = g_store->hotKey[at];
        if (h.key.load(std::memory_order_relaxed) == key) return h.until.store(frame + kHotFrames, std::memory_order_relaxed);
        if (free_ == kHotKeys && h.until.load(std::memory_order_relaxed) <= frame) free_ = at;
    }
    if (free_ == kHotKeys) return;
    g_store->hotKey[free_].until.store(0, std::memory_order_relaxed);
    g_store->hotKey[free_].key.store(key, std::memory_order_relaxed);
    g_store->hotKey[free_].until.store(frame + kHotFrames, std::memory_order_relaxed);
}

// The buffer at a place of a draw. False: none there.
bool BufferAt(const Bound& b, uint16_t place, uint64_t* va, uint32_t* bytes) {
    const int r = RootOf(place);
    *bytes = 0;
    if (IsTable(place)) return b.kind[r] == kTable && b.root[r] && nsreplay::TableCbv(b.root[r], static_cast<unsigned>(DescOf(place)), va, bytes) && *va;
    *va = b.root[r];
    return (b.kind[r] == kCbv || b.kind[r] == kSrv) && *va;
}

void Drew(ListState* l, const lm::IconArgs& a) {
    const Bound& b = l->b;
    if (!b.ib) return;
    const DrawId id{b.ib, static_cast<uint32_t>(a.a), static_cast<uint32_t>(a.c), static_cast<int32_t>(static_cast<int64_t>(a.d))};
    const uint64_t key = MeshKey(id);
    const int at = SiteOf(Mix(key ^ b.rootSig ^ (b.pso << 1)));
    if (at < 0) {
        g_full.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    Site& s = g_store->site[at];
    const uint32_t frame = g_frame.load(std::memory_order_relaxed), drawn = s.drawn.load(std::memory_order_relaxed);
    if (drawn != frame) {
        s.drawn.store(frame, std::memory_order_relaxed);
        s.before.store(s.count.exchange(0, std::memory_order_relaxed), std::memory_order_relaxed);
        if (!drawn || frame - drawn > 60) {  // new, or not drawn for a second
            s.born.store(frame, std::memory_order_relaxed);
            s.due.store(0, std::memory_order_relaxed);
        }
    }
    const uint32_t nth = s.count.fetch_add(1, std::memory_order_relaxed);
    const bool hot = s.hotUntil.load(std::memory_order_relaxed) > frame;
    if (hot) {
        if (!g_census.load(std::memory_order_relaxed) || g_hots.fetch_sub(1, std::memory_order_relaxed) <= 0) return;
    } else {
        if (s.looking.load(std::memory_order_relaxed) != frame) {
            if (s.due.load(std::memory_order_relaxed) > frame) return;
            // A mesh is first looked at where the picture is drawn; its other passes only once it is known to be an enemy's.
            if ((b.pass != Pass::View || !b.targets) && !KeyHot(key, frame)) return s.due.store(frame + 20, std::memory_order_relaxed);
            if (g_looks.load(std::memory_order_relaxed) <= 0) return;
            s.looking.store(frame, std::memory_order_relaxed);
            s.due.store(frame + 30, std::memory_order_relaxed);  // our thread sets the real one
        }
        const uint32_t many = s.before.load(std::memory_order_relaxed), from = many > kOfOneSite ? frame * 7919u % (many - kOfOneSite + 1) : 0;
        if (nth < from || nth >= from + kOfOneSite || g_looks.fetch_sub(1, std::memory_order_relaxed) <= 0) return;
    }
    uint32_t serial = g_serial.fetch_add(1, std::memory_order_relaxed) + 1;
    if (!serial) serial = g_serial.fetch_add(1, std::memory_order_relaxed) + 1;
    Rec& r = g_store->rec[serial & (kRecs - 1)];
    r.serial.store(0, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    r.next = l->last;
    r.list = l->list.load(std::memory_order_relaxed);
    r.frame = frame;
    r.instances = static_cast<uint32_t>(a.b);
    r.site = at;
    r.hot = hot;
    r.id = id;
    r.key = key;
    r.b = b;
    r.earlyVa = 0;
    if (hot) {  // are the bones already there as the draw is recorded?
        uint64_t va = 0;
        uint32_t bytes = 0;
        uint8_t* cpu = nullptr;
        size_t avail = 0;
        alignas(16) float f[12];
        const uint16_t place = static_cast<uint16_t>(s.places.load(std::memory_order_relaxed));
        if (place && BufferAt(b, place, &va, &bytes) && !(va & 15) && nsprobe::UploadCpu(va, &cpu, &avail) && avail >= sizeof(f) && StreamRead(f, cpu, sizeof(f))) {
            r.earlyVa = va;
            std::memcpy(r.early, f, sizeof(f));
        }
    }
    l->last = serial;
    r.serial.store(serial, std::memory_order_release);
    g_noted.fetch_add(1, std::memory_order_relaxed);
}

void Note(void* list, int kind, const lm::IconArgs& a) {
    ListState* l = ListOf(list, kind == lm::kWreckReset);
    if (!l) return;
    const uint32_t epoch = g_epoch.load(std::memory_order_relaxed);
    if (kind == lm::kWreckReset) {
        l->b = Bound{};
        l->b.pso = a.a;
        l->last = 0;
        l->epoch = epoch;
        return;
    }
    if (l->epoch != epoch) return;  // it began before we listened: what it has bound is not known
    Bound& b = l->b;
    auto root = [&](RootKind k) {
        if (a.a >= kRoots) return;
        b.root[a.a] = a.b;
        b.kind[a.a] = k;
    };
    switch (kind) {
        case lm::kWreckPipeline: b.pso = a.a; break;
        case lm::kWreckRootSig:
            if (b.rootSig == a.a) break;  // the same one again: what is bound stays
            b.rootSig = a.a;
            std::memset(b.kind, 0, sizeof(b.kind));
            break;
        case lm::kWreckCbv: root(kCbv); break;
        case lm::kWreckSrv: root(kSrv); break;
        case lm::kWreckTable: root(kTable); break;
        case lm::kWreckTopology: b.topology = static_cast<uint8_t>(a.a); break;
        case lm::kWreckIndexBuffer:
            b.ib = a.a;
            b.ibBytes = static_cast<uint32_t>(a.b);
            b.ibFormat = static_cast<uint32_t>(a.c);
            break;
        case lm::kWreckVertexBuffers: {
            const auto* views = reinterpret_cast<const D3D12_VERTEX_BUFFER_VIEW*>(a.c);
            for (uint64_t i = 0; i < a.b && a.a + i < kSlots; ++i) b.vb[a.a + i] = views ? views[i] : D3D12_VERTEX_BUFFER_VIEW{};
            break;
        }
        case lm::kWreckTargets: {
            nsprobe::TargetLook depth, colour;
            const bool known = a.c && nsprobe::LookAtTarget(a.c, &depth), has = a.b && nsprobe::LookAtTarget(a.b, &colour);
            uint32_t sw = 0, sh = 0;
            nsreplay::ScreenSize(&sw, &sh);
            b.pass = drawhide::ClassifyPass(static_cast<unsigned>(a.a), a.c != 0, known, depth.width, depth.height, sw, sh);
            b.targets = static_cast<uint8_t>(a.a);
            b.rtv = has ? static_cast<uint32_t>(colour.format) : 0;
            b.width = static_cast<uint16_t>(known ? depth.width : colour.width);
            b.height = static_cast<uint16_t>(known ? depth.height : colour.height);
            break;
        }
        case lm::kWreckDrawIndexed: Drew(l, a); break;
        default: break;
    }
}

bool OnEvent(void* list, int kind, const lm::IconArgs& a) {
    if (!g_listen.load(std::memory_order_acquire)) return false;
    if (++t_sample < 1021) {
        Note(list, kind, a);
        return false;
    }
    t_sample = 0;  // what it costs, by every 1021st call, on the processor's own clock (as render/ListMirror.cpp)
    const uint64_t t0 = __rdtsc();
    Note(list, kind, a);
    g_callTicks.fetch_add((__rdtsc() - t0) * 1021, std::memory_order_relaxed);
    g_calls.fetch_add(1021, std::memory_order_relaxed);
    return false;
}

// ---- The submitting threads --------------------------------------------------------------------------------------------------

// One buffer of a draw into the take. False: no room.
bool Grab(Take& t, uint16_t place, uint64_t va, uint32_t bytes, uint32_t most) {
    if (t.blobs >= Take::kBlobs) return false;
    Blob& b = t.b[t.blobs];
    b = Blob{};
    b.place = place;
    b.va = va;
    b.bytes = bytes;
    uint8_t* cpu = nullptr;
    size_t avail = 0;
    if (nsprobe::UploadCpu(va, &cpu, &avail) && cpu && !(reinterpret_cast<uintptr_t>(cpu) & 15)) {
        b.reachable = true;
        size_t n = std::min<size_t>(avail, most);
        if (bytes) n = std::min<size_t>(n, bytes);
        n &= ~size_t{15};
        if (t.used + n > kDataBytes) return false;
        if (n && StreamRead(t.data + t.used, cpu, n)) {
            b.at = static_cast<uint32_t>(t.used);
            b.got = static_cast<uint32_t>(n);
            t.used += n;
        }
    }
    ++t.blobs;
    return true;
}

void GrabDraw(Take& t, const Rec& r) {
    if (t.seen >= Take::kSeen) return void(g_lost.fetch_add(1, std::memory_order_relaxed));
    Seen& s = t.s[t.seen];
    s.frame = r.frame;
    s.instances = r.instances;
    s.site = r.site;
    s.hot = r.hot;
    s.id = r.id;
    s.key = r.key;
    s.b = r.b;
    s.earlyVa = r.earlyVa;
    std::memcpy(s.early, r.early, sizeof(s.early));
    s.first = t.blobs;
    const size_t used = t.used;
    Site& site = g_store->site[r.site];
    const uint64_t places = site.places.load(std::memory_order_relaxed);
    bool room = true;
    if (places) {
        const bool whole = r.hot && site.wholeDue.load(std::memory_order_relaxed) <= r.frame;
        if (whole) site.wholeDue.store(r.frame + 90, std::memory_order_relaxed);
        for (int i = 0; i < 3 && room; ++i) {
            const uint16_t place = static_cast<uint16_t>(places >> i * 16);
            uint64_t va = 0;
            uint32_t bytes = 0;
            if (place && BufferAt(s.b, place, &va, &bytes)) room = Grab(t, place, va, bytes, i ? kOneBytes : whole ? kWholeBytes : kFewBytes);
        }
    } else {
        const nstereo::RootLayout* layout = nsreplay::RootLayoutOf(s.b.rootSig);
        for (int i = 0; i < kRoots && room; ++i) {
            if (s.b.kind[i] == kCbv || s.b.kind[i] == kSrv) {
                if (s.b.root[i]) room = Grab(t, PlaceCode(false, i, 0), s.b.root[i], 0, kFirstBytes);
            } else if (s.b.kind[i] == kTable && layout && static_cast<size_t>(i) < layout->params.size()) {
                nstereo::ForEachTableCbv(&layout->params[static_cast<size_t>(i)], [&](uint32_t k) {
                    const uint16_t place = PlaceCode(true, i, static_cast<int>(k));
                    uint64_t va = 0;
                    uint32_t bytes = 0;
                    if (room && k < 256 && BufferAt(s.b, place, &va, &bytes)) room = Grab(t, place, va, bytes, kFirstBytes);
                });
            }
        }
    }
    if (!room) {  // the next frames have their turn
        t.blobs = s.first;
        t.used = used;
        site.due.store(r.frame + 2, std::memory_order_relaxed);
        g_lost.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    s.blobs = t.blobs - s.first;
    ++t.seen;
}

// Whether the copy that is ready is of what this draw reads.
bool IsWanted(const Rec& r) {
    const MeshCopy::Want& w = g_copy->Wanted();
    if (r.key != w.key || !(MeshCopy::Buffer{r.b.ib, r.b.ibBytes} == w.part[0])) return false;
    for (int i = 0; i < kSlots; ++i)
        if (w.part[1 + i].va && !(MeshCopy::Buffer{r.b.vb[i].BufferLocation, r.b.vb[i].SizeInBytes} == w.part[1 + i])) return false;
    return true;
}

// ---- Our thread: whose, and the stories -----------------------------------------------------------------------------------------

std::string HexOf(uint64_t v) {
    char t[24];
    std::snprintf(t, sizeof(t), "%llX", static_cast<unsigned long long>(v));
    return t;
}
std::string PlaceText(uint16_t p) {
    char t[48];
    if (IsTable(p)) std::snprintf(t, sizeof(t), "root table %d, descriptor %d", RootOf(p), DescOf(p));
    else std::snprintf(t, sizeof(t), "root buffer %d", RootOf(p));
    return t;
}

struct PassSeen {
    Pass pass = Pass::Unknown;
    uint8_t targets = 0;
    uint32_t rtv = 0;
    uint16_t width = 0, height = 0;
    uint64_t pso = 0, sig = 0;
    uint32_t draws = 0;
    bool Same(const Bound& b) const { return pass == b.pass && targets == b.targets && rtv == b.rtv && width == b.width && height == b.height && pso == b.pso; }
};
struct Spot {
    uint16_t place = 0;
    uint32_t bytes = 0, looks = 0;
    Form form = Form::T34;
    int entries = 0;
    float nearest = 0, middle = 0;
    uint32_t before = 0, notBefore = 0;  // it held what the bones' own place held in the frame before
};
enum class Copied : uint8_t { No, Asked, Yes, Failed };
struct MeshStory {
    uint64_t key = 0;
    DrawId id;
    Bound b;                      // of the pass with the most targets
    uint32_t instances = 0, looks = 0;
    std::vector<PassSeen> passes;
    std::vector<Spot> spots;      // the bones' own first
    uint32_t same = 0, other = 0, moved = 0;  // as it was recorded the bones were there already, were something else, were bound somewhere else
    float with = 0;               // metres its enemy went with it
    std::vector<M34> palette;     // the newest whole one
    V3 feet;                      // ... and where its enemy stood
    Copied copied = Copied::No;
    uint32_t askedAt = 0;
    int tries = 0;
};
struct KindStory {
    Char kind;
    std::vector<MeshStory> mesh;
    uint32_t enemyFrames = 0, drawn = 0;
    uint64_t firstMs = 0;
    size_t said = 0;              // meshes named in the log so far
    int times = 0;
    std::vector<uint64_t> enemies;
};
// One mesh of one enemy, from frame to frame.
struct Track {
    V3 from;
    uint32_t frame = 0, frameBefore = 0;
    float first[12] = {}, firstBefore[12] = {};
};
struct Life {
    uint64_t key = 0;
    int mesh = -1;                // its number in the kind; -1: new at the place
    DrawId id;
    uint64_t firstMs = 0, lastMs = 0, otherPsoMs = 0;
    uint32_t born = 0, draws = 0, frames = 0, lastFrame = 0;
    uint32_t passes = 0;          // bit by Pass
    int entries = 0;
    V3 at0, at;
    float turned = 0;             // degrees, the most
    M34 m0;
    uint32_t stride = 0;
};
struct DeathStory {
    Person who;
    size_t kind = 0;
    V3 at0;
    float drawsBefore = 0;
    uint32_t bornAfter = 0;       // draws first made after this frame are new
    uint64_t goneMs = 0, lastMs = 0;
    std::vector<Life> lives;
};

class Study {
public:
    Words words;

    void Forget() {
        people_.clear();
        kinds_.clear();
        deaths_.clear();
        tracks_.clear();
        frames_.clear();
    }
    bool Dying() const { return !deaths_.empty(); }
    int Watched() const { return watched_; }
    int Kinds() const { return static_cast<int>(kinds_.size()); }
    uint64_t looked = 0, withBytes = 0, theirs = 0;  // draws looked at, those with constants that could be read, those of a watched enemy

    void People(const std::vector<Person>& now, uint64_t nowMs) {
        // Who died since the last look, and who is worth writing down: the nearest few.
        for (const Person& p : now) {
            if (!p.deadMs || std::any_of(deaths_.begin(), deaths_.end(), [&](const DeathStory& d) { return d.who.c.handle == p.c.handle && d.who.deadMs == p.deadMs; })) continue;
            if (std::find(told_.begin(), told_.end(), p.c.handle) != told_.end() || p.away > words.range || nowMs - p.deadMs > 1000) continue;
            Died(p);
        }
        for (DeathStory& d : deaths_)
            for (const Person& p : now)
                if (p.c.handle == d.who.c.handle) {
                    if (!d.goneMs) d.goneMs = p.goneMs;
                    if (!p.goneMs) d.who.c.at = p.c.at;
                }
        if (now.empty()) told_.clear();  // another sortie may use the same handles again
        people_ = now;
        std::vector<std::pair<float, uint64_t>> near_;
        for (const Person& p : people_)
            if (!p.c.mine && !p.deadMs && !p.goneMs && p.away <= words.range) near_.push_back({p.away, p.c.handle});
        std::sort(near_.begin(), near_.end());
        if (near_.size() > kMostWatched) near_.resize(kMostWatched);
        live_.clear();
        for (const auto& n : near_) live_.push_back(n.second);
        watched_ = static_cast<int>(near_.size());
        chars_.clear();
        for (const Person& p : people_) chars_.push_back(p.c);
        for (const DeathStory& d : deaths_) {  // it left the world, its draws may go on
            bool in = false;
            for (Char& c : chars_)
                if (c.handle == d.who.c.handle) c = d.who.c, in = true;
            if (!in) chars_.push_back(d.who.c);
        }
    }

    void Job(const Take& t, uint64_t nowMs) {
        for (int i = 0; i < t.seen; ++i) One(t, t.s[i], nowMs);
        if (tracks_.size() > 4096) tracks_.clear();
    }

    // The log, and what is over.
    void Tell(uint64_t nowMs) {
        for (size_t i = 0; i < kinds_.size(); ++i) {
            KindStory& k = kinds_[i];
            if (k.times < 4 && k.mesh.size() > k.said && nowMs - k.firstMs > 3000 && k.enemyFrames >= 24 && nowMs - saidMs_ > 500) SayKind(i, nowMs);
        }
        for (size_t i = 0; i < deaths_.size();) {
            const DeathStory& d = deaths_[i];
            const uint64_t age = nowMs - d.who.deadMs;
            if (age > 20000 || (age > 7000 && nowMs - d.lastMs > 3000)) {
                SayDeath(d);
                deaths_.erase(deaths_.begin() + static_cast<ptrdiff_t>(i));
            } else {
                ++i;
            }
        }
    }

    // The next mesh to copy: of a kind already named. nullptr: none.
    MeshStory* NextToCopy(uint32_t frame, int* kind, int* number) {
        for (size_t i = 0; i < kinds_.size(); ++i)
            for (size_t m = 0; m < kinds_[i].said && m < kinds_[i].mesh.size(); ++m) {
                MeshStory& s = kinds_[i].mesh[m];
                if (s.copied != Copied::No || s.palette.empty() || s.tries >= 5 || (s.askedAt && frame - s.askedAt < 90)) continue;
                *kind = static_cast<int>(i) + 1;
                *number = static_cast<int>(m) + 1;
                return &s;
            }
        return nullptr;
    }
    MeshStory* Find(uint64_t key, int* kind, int* number) {
        for (size_t i = 0; i < kinds_.size(); ++i)
            for (size_t m = 0; m < kinds_[i].mesh.size(); ++m)
                if (kinds_[i].mesh[m].key == key && kinds_[i].mesh[m].copied == Copied::Asked) {
                    *kind = static_cast<int>(i) + 1;
                    *number = static_cast<int>(m) + 1;
                    return &kinds_[i].mesh[m];
                }
        return nullptr;
    }
    const Char* KindOf(int kind) const { return &kinds_[static_cast<size_t>(kind) - 1].kind; }

private:
    struct Hit {
        const Blob* blob = nullptr;
        MatrixRun run;
        Whose w;
        M34 first;
        size_t count = 0;
    };

    size_t KindIndex(const Person& p, uint64_t nowMs) {
        for (size_t i = 0; i < kinds_.size(); ++i) {
            const Char& c = kinds_[i].kind;
            if (c.classRva == p.c.classRva && c.apMost == p.c.apMost && c.radius == p.c.radius && c.height == p.c.height) return i;
        }
        if (kinds_.size() >= 24) return ~size_t{0};
        KindStory k;
        k.kind = p.c;
        k.firstMs = nowMs;
        kinds_.push_back(std::move(k));
        return kinds_.size() - 1;
    }

    void One(const Take& t, const Seen& s, uint64_t nowMs) {
        Site& site = g_store->site[s.site];
        Hit hit[6];
        int hits = 0;
        bool read = false;
        for (int i = 0; i < s.blobs && hits < 6; ++i) {
            const Blob& b = t.b[s.first + i];
            if (b.got < 48) continue;
            read = true;
            const float* f = reinterpret_cast<const float*>(t.data + b.at);
            const size_t n = b.got / 4;
            for (size_t at = 0; at + 12 <= std::min<size_t>(n, kFirstBytes / 4); at += 4) {
                const MatrixRun run = RunAt(f, n, at);
                if (!run.count) continue;
                LoadRun(f, n, run, &matrices_);
                const Whose w = WhoseAre(matrices_.data(), static_cast<int>(matrices_.size()), chars_.data(), static_cast<int>(chars_.size()));
                if (w.who >= 0) {
                    hit[hits++] = {&b, run, w, matrices_[0], matrices_.size()};
                    break;
                }
                at += static_cast<size_t>(run.count) * static_cast<size_t>(StrideOf(run.form)) - 4;
            }
        }
        ++looked;
        if (read) ++withBytes;
        if (!hits) {
            const bool known = site.places.load(std::memory_order_relaxed) != 0;
            if (known && read && s.hot && ++misses_[s.site] >= 8) {  // its bones are not there any more: looked for anew
                site.places.store(0, std::memory_order_relaxed);
                site.hotUntil.store(0, std::memory_order_relaxed);
                misses_.erase(s.site);
            }
            if (!s.hot) site.due.store(s.frame + (deaths_.empty() ? 90 : 45) + (static_cast<uint32_t>(s.site) & 31), std::memory_order_relaxed);
            return;
        }
        if (s.hot) misses_.erase(s.site);
        // The eye's own matrices are in the scene's constants, near the player: they are no draw's, when something else is.
        if (std::any_of(hit, hit + hits, [&](const Hit& h) { return !chars_[static_cast<size_t>(h.w.who)].mine; }))
            hits = static_cast<int>(std::remove_if(hit, hit + hits, [&](const Hit& h) { return chars_[static_cast<size_t>(h.w.who)].mine && h.count < 3; }) - hit);
        // The bones' own place: where it was, else the longest run, of equals the first.
        int best = 0;
        const uint16_t own = static_cast<uint16_t>(site.places.load(std::memory_order_relaxed));
        for (int i = 1; i < hits; ++i) {
            const bool isOwn = own && hit[i].blob->place == own, bestOwn = own && hit[best].blob->place == own;
            if (isOwn || (!bestOwn && hit[i].blob->got > 0 && Longer(hit[i], hit[best]))) best = i;
        }
        std::swap(hit[0], hit[best]);
        const Char& c = chars_[static_cast<size_t>(hit[0].w.who)];
        const bool living = std::find(live_.begin(), live_.end(), c.handle) != live_.end();
        DeathStory* death = nullptr;
        for (DeathStory& d : deaths_)
            if (d.who.c.handle == c.handle) death = &d;
        if (c.mine || (!living && !death)) {
            site.due.store(s.frame + 60 + (static_cast<uint32_t>(s.site) & 31), std::memory_order_relaxed);
            if (!s.hot) return;
        } else {
            uint64_t places = 0;
            for (int i = 0; i < hits && i < 3; ++i) places |= static_cast<uint64_t>(hit[i].blob->place) << i * 16;
            if (!own) site.places.store(places, std::memory_order_relaxed);
            site.hotUntil.store(s.frame + kHotFrames, std::memory_order_relaxed);
            MakeKeyHot(s.key, s.frame);
        }
        if (living || death) ++theirs;
        if (living) Living(t, s, hit, hits, c, nowMs);
        else if (death) Dead(s, hit, *death, nowMs);
    }
    static bool Longer(const Hit& a, const Hit& b) {
        const uint32_t x = std::max(a.blob->bytes, 1u), y = std::max(b.blob->bytes, 1u);
        return a.count != b.count ? a.count > b.count : x > y;
    }

    MeshStory* MeshOf(KindStory& k, const Seen& s) {
        for (MeshStory& m : k.mesh)
            if (m.key == s.key) return &m;
        if (k.mesh.size() >= 64) return nullptr;
        MeshStory m;
        m.key = s.key;
        m.id = s.id;
        m.b = s.b;
        k.mesh.push_back(std::move(m));
        return &k.mesh.back();
    }

    void Living(const Take& t, const Seen& s, const Hit* hit, int hits, const Char& c, uint64_t nowMs) {
        const Person* who = nullptr;
        for (const Person& p : people_)
            if (p.c.handle == c.handle) who = &p;
        const size_t ki = who ? KindIndex(*who, nowMs) : ~size_t{0};
        if (ki == ~size_t{0}) return;
        KindStory& k = kinds_[ki];
        MeshStory* m = MeshOf(k, s);
        if (!m) return;
        ++m->looks;
        m->instances = std::max(m->instances, s.instances);
        if (s.hot && nowMs - k.firstMs > 1000) {  // (a frame in which all of them are noted, their other passes too by then)
            uint32_t& last = frames_[c.handle];
            if (last != s.frame) last = s.frame, ++k.enemyFrames;
            ++k.drawn;
        }
        if (std::find(k.enemies.begin(), k.enemies.end(), c.handle) == k.enemies.end() && k.enemies.size() < 256) k.enemies.push_back(c.handle);
        PassSeen* ps = nullptr;
        for (PassSeen& p : m->passes)
            if (p.Same(s.b)) ps = &p;
        if (!ps && m->passes.size() < 16) {
            m->passes.push_back({s.b.pass, s.b.targets, s.b.rtv, s.b.width, s.b.height, s.b.pso, s.b.rootSig, 0});
            ps = &m->passes.back();
        }
        if (ps && s.hot) ++ps->draws;
        if (s.b.targets > m->b.targets) m->b = s.b;
        Track& track = tracks_[c.handle ^ Mix(s.key)];
        float first[12];
        std::memcpy(first, t.data + hit[0].blob->at + hit[0].run.off, sizeof(first));
        if (!track.frame) track.from = c.at;
        if (track.frame != s.frame) {
            track.frameBefore = track.frame;
            std::memcpy(track.firstBefore, track.first, sizeof(first));
            track.frame = s.frame;
            std::memcpy(track.first, first, sizeof(first));
        }
        m->with = std::max(m->with, VLen(VSub(c.at, track.from)));
        for (int i = 0; i < hits; ++i) {
            Spot* spot = nullptr;
            for (Spot& x : m->spots)
                if (x.place == hit[i].blob->place) spot = &x;
            if (!spot) {
                if (m->spots.size() >= 6) continue;
                m->spots.push_back({hit[i].blob->place, hit[i].blob->bytes, 0, hit[i].run.form, 0, hit[i].w.nearest, hit[i].w.middle, 0, 0});
                spot = &m->spots.back();
            }
            ++spot->looks;
            if (static_cast<int>(hit[i].count) >= spot->entries) {
                spot->entries = static_cast<int>(hit[i].count);
                spot->form = hit[i].run.form;
                spot->nearest = hit[i].w.nearest;
                spot->middle = hit[i].w.middle;
            }
            if (i > 0 && track.frameBefore + 1 == s.frame && std::memcmp(track.first, track.firstBefore, sizeof(first)) != 0) {
                const bool was = std::memcmp(t.data + hit[i].blob->at + hit[i].run.off, track.firstBefore, sizeof(first)) == 0;
                ++(was ? spot->before : spot->notBefore);
            }
        }
        if (s.earlyVa) {
            if (s.earlyVa != hit[0].blob->va) ++m->moved;
            else ++(std::memcmp(s.early, t.data + hit[0].blob->at, sizeof(s.early)) == 0 ? m->same : m->other);
        }
        // A whole palette: what the copied mesh is held against.
        if (hit[0].blob->got > kFirstBytes || (hit[0].blob->bytes && hit[0].blob->got >= std::min(hit[0].blob->bytes, kWholeBytes))) {
            LoadRun(reinterpret_cast<const float*>(t.data + hit[0].blob->at), hit[0].blob->got / 4, hit[0].run, &m->palette);
            m->feet = c.at;
        }
    }

    void Died(const Person& p) {
        const size_t ki = KindIndex(p, p.deadMs);
        if (ki == ~size_t{0} || deaths_.size() >= 6) return;
        told_.push_back(p.c.handle);
        if (told_.size() > 64) told_.erase(told_.begin());
        KindStory& k = kinds_[ki];
        DeathStory d;
        d.who = p;
        d.kind = ki;
        d.at0 = p.c.at;
        d.bornAfter = g_frame.load(std::memory_order_relaxed);
        d.lastMs = p.deadMs;
        d.drawsBefore = k.enemyFrames ? static_cast<float>(k.drawn) / static_cast<float>(k.enemyFrames) : 0;
        deaths_.push_back(std::move(d));
        Log("wreck: DEATH of %08X (kind %zu, class +0x%X, %zu meshes known, %.0f draws a frame), %.0f m off at (%.1f, %.1f, %.1f): its draws are watched", static_cast<unsigned>(p.c.handle),
            ki + 1, p.c.classRva, k.mesh.size(), deaths_.back().drawsBefore, p.away, p.c.at.x, p.c.at.y, p.c.at.z);
    }

    void Dead(const Seen& s, const Hit* hit, DeathStory& d, uint64_t nowMs) {
        KindStory& k = kinds_[d.kind];
        int mesh = -1;
        for (size_t i = 0; i < k.mesh.size(); ++i)
            if (k.mesh[i].key == s.key) mesh = static_cast<int>(i);
        const uint32_t born = g_store->site[s.site].born.load(std::memory_order_relaxed);
        if (mesh < 0 && born <= d.bornAfter) return;  // it was drawn before the death already: something that stands there
        Life* l = nullptr;
        for (Life& x : d.lives)
            if (x.key == s.key) l = &x;
        const M34& m = hit[0].first;
        if (!l) {
            if (d.lives.size() >= 96) return;
            Life n;
            n.key = s.key;
            n.mesh = mesh;
            n.id = s.id;
            n.firstMs = nowMs;
            n.born = born;
            n.at0 = VPlace(m);
            n.m0 = m;
            n.stride = s.b.vb[0].StrideInBytes;
            d.lives.push_back(n);
            l = &d.lives.back();
        }
        l->lastMs = d.lastMs = nowMs;
        ++l->draws;
        if (l->lastFrame != s.frame) l->lastFrame = s.frame, ++l->frames;
        l->passes |= 1u << static_cast<int>(s.b.pass);
        l->entries = std::max(l->entries, static_cast<int>(hit[0].count));
        l->at = VPlace(m);
        float trace = 0, a = 0, b = 0;
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) trace += m.m[r][c] * l->m0.m[r][c], a += m.m[r][c] * m.m[r][c], b += l->m0.m[r][c] * l->m0.m[r][c];
        if (a > 0 && b > 0) l->turned = std::max(l->turned, std::acos(std::clamp((trace * 3 / std::sqrt(a * b) - 1) / 2, -1.0f, 1.0f)) * 57.29578f);
        if (mesh >= 0 && !l->otherPsoMs) {
            bool knownPso = k.mesh[static_cast<size_t>(mesh)].passes.size() >= 16;
            for (const PassSeen& p : k.mesh[static_cast<size_t>(mesh)].passes) knownPso |= p.pso == s.b.pso;
            if (!knownPso) l->otherPsoMs = nowMs;
        }
        if (d.goneMs && mesh >= 0) d.who.c.at = VPlace(m);  // nobody else says where it is now
    }

    // ---- The log ----

    static std::string LayoutText(uint64_t pso, bool* readable) {
        book::Page page;
        VertexForm form;
        *readable = false;
        if (!book::Find(pso, &page)) return "its pipeline was not seen being made";
        std::string text;
        InputElement e[16];
        const int n = Elements(page, e);
        *readable = FormOf(e, n, &form);
        for (int i = 0; i < n; ++i) {
            char t[64];
            const FormatInfo f = InfoOf(e[i].format);
            std::snprintf(t, sizeof(t), "%s%s%u %s%s @%u:%u%s", i ? ", " : "", e[i].name, e[i].index, f.text, f.lanes ? "" : ("format " + std::to_string(e[i].format)).c_str(), e[i].slot, e[i].offset,
                          e[i].perInstance ? " (per instance)" : "");
            text += t;
        }
        return text.empty() ? "no vertex input at all" : text;
    }

public:
    static int Elements(const book::Page& page, InputElement (&e)[16]) {
        const int n = std::min<int>(page.elements, 16);
        for (int i = 0; i < n; ++i) e[i] = {page.element[i].name, page.element[i].index, page.element[i].slot, page.element[i].offset, page.element[i].format, page.element[i].perInstance != 0};
        FillOffsets(e, n);
        return n;
    }

private:
    static const char* MemoryText(uint64_t va) {
        uint8_t* cpu = nullptr;
        size_t avail = 0;
        return !va ? "none" : nsprobe::UploadCpu(va, &cpu, &avail) ? "upload memory" : "the card's own memory";
    }

    void SayKind(size_t index, uint64_t nowMs) {
        KindStory& k = kinds_[index];
        saidMs_ = nowMs;
        ++k.times;
        Log("wreck: KIND %zu: class +0x%X, AP %d, %.1f m wide, %.1f m high: %zu meshes%s, %.1f draws a frame (%zu enemies, %u frames)", index + 1, k.kind.classRva, k.kind.apMost,
            k.kind.radius * 2, k.kind.height, k.mesh.size(), k.said ? " by now" : "", k.enemyFrames ? static_cast<float>(k.drawn) / static_cast<float>(k.enemyFrames) : 0.0f, k.enemies.size(),
            k.enemyFrames);
        std::string layoutBefore;
        for (size_t i = k.said; i < k.mesh.size(); ++i) {
            const MeshStory& m = k.mesh[i];
            const Bound& b = m.b;
            Log("wreck:   %zu.%zu: IB %s count %u first %u base %d, %s, %s, %u instance%s; IB in %s (%u bytes), VB in %s (%u bytes, stride %u%s); its enemy went %.0f m with it", index + 1,
                i + 1, HexOf(m.id.ib).c_str(), m.id.count, m.id.first, m.id.base, b.ibFormat == DXGI_FORMAT_R16_UINT ? "16 bit" : b.ibFormat == DXGI_FORMAT_R32_UINT ? "32 bit" : "format ?",
                b.topology == D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST ? "triangles" : b.topology == D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP ? "a strip" : "topology ?", m.instances, m.instances == 1 ? "" : "s",
                MemoryText(b.ib), b.ibBytes, MemoryText(b.vb[0].BufferLocation), b.vb[0].SizeInBytes, b.vb[0].StrideInBytes,
                b.vb[1].BufferLocation ? (", slot 1 stride " + std::to_string(b.vb[1].StrideInBytes) + (b.vb[2].BufferLocation ? ", slot 2 stride " + std::to_string(b.vb[2].StrideInBytes) : "")).c_str() : "",
                m.with);
            std::string bones;
            for (const Spot& s : m.spots) {
                char t[200];
                std::snprintf(t, sizeof(t), "%s%s (%u bytes): %d x %s, %.1f to %.1f m from its feet", bones.empty() ? "" : "; ", PlaceText(s.place).c_str(), s.bytes, s.entries, FormText(s.form), s.nearest,
                              s.middle);
                bones += t;
                if (s.before + s.notBefore) bones += " (the frame before's in " + std::to_string(s.before) + " of " + std::to_string(s.before + s.notBefore) + ")";
            }
            Log("wreck:     bones: %s. As the draw was recorded they were there in %u, not yet in %u, bound elsewhere in %u", bones.c_str(), m.same, m.other, m.moved);
            std::string passes;
            for (const PassSeen& p : m.passes) {
                book::Page page;
                const bool found = book::Find(p.pso, &page);
                char t[160];
                std::snprintf(t, sizeof(t), "%s%s %u target%s (format %u) %ux%u x%u vs %08X ps %08X", passes.empty() ? "" : "; ", drawhide::PassText(p.pass), p.targets, p.targets == 1 ? "" : "s", p.rtv,
                              p.width, p.height, p.draws, found ? static_cast<unsigned>(page.vs) : 0u, found ? static_cast<unsigned>(page.ps) : 0u);
                passes += t;
            }
            Log("wreck:     passes: %s", passes.c_str());
            bool readable = false;
            const std::string layout = LayoutText(b.pso, &readable);
            Log("wreck:     vertex: %s%s", layout == layoutBefore ? "as the one before" : layout.c_str(), readable ? "" : " (NOT one that can be read)");
            layoutBefore = layout;
        }
        k.said = k.mesh.size();
    }

    void SayDeath(const DeathStory& d) {
        const auto at = [&](uint64_t ms) { return static_cast<double>(static_cast<int64_t>(ms - d.who.deadMs)) / 1000.0; };
        std::string gone = "its character is still in the world";
        if (d.goneMs) {
            char t[64];
            std::snprintf(t, sizeof(t), "its character left the world at %+.2f s", at(d.goneMs));
            gone = t;
        }
        Log("wreck: AFTER THE DEATH of %08X (kind %zu): %s", static_cast<unsigned>(d.who.c.handle), d.kind + 1, gone.c_str());
        // Its own meshes, those that ended together in one line.
        std::vector<const Life*> own, fresh;
        for (const Life& l : d.lives) (l.mesh >= 0 ? own : fresh).push_back(&l);
        std::sort(own.begin(), own.end(), [](const Life* a, const Life* b) { return a->lastMs != b->lastMs ? a->lastMs < b->lastMs : a->mesh < b->mesh; });
        for (size_t i = 0; i < own.size();) {
            std::string names;
            size_t j = i;
            float gone_ = 0, turned = 0;
            uint64_t other = 0;
            for (; j < own.size() && own[j]->lastMs - own[i]->lastMs < 60; ++j) {
                names += (names.empty() ? "" : " ") + std::to_string(d.kind + 1) + "." + std::to_string(own[j]->mesh + 1);
                gone_ = std::max(gone_, VLen(VSub(own[j]->at, own[j]->at0)));
                turned = std::max(turned, own[j]->turned);
                if (own[j]->otherPsoMs && (!other || own[j]->otherPsoMs < other)) other = own[j]->otherPsoMs;
            }
            char t[96] = "";
            if (other) std::snprintf(t, sizeof(t), ", with a pipeline not seen before from %+.2f s", at(other));
            Log("wreck:   drawn till %+.2f s: %s (went %.1f m, turned %.0f degrees%s)", at(own[j - 1]->lastMs), names.c_str(), gone_, turned, t);
            i = j;
        }
        if (own.empty()) Log("wreck:   none of its known meshes was seen again after it died");
        std::sort(fresh.begin(), fresh.end(), [](const Life* a, const Life* b) { return a->draws > b->draws; });
        for (size_t i = 0; i < fresh.size() && i < 8; ++i) {
            const Life& l = *fresh[i];
            Log("wreck:   NEW at its place: IB %s count %u first %u base %d, stride %u, %d matri%s, in the%s%s%s, %+.2f to %+.2f s (%u frames, %u draws), %.1f m from where it died, went %.1f m, turned %.0f degrees",
                HexOf(l.id.ib).c_str(), l.id.count, l.id.first, l.id.base, l.stride, l.entries, l.entries == 1 ? "x" : "ces", l.passes & 1u << static_cast<int>(Pass::View) ? " view" : "",
                l.passes & 1u << static_cast<int>(Pass::Shadow) ? " shadows" : "", l.passes & (1u << static_cast<int>(Pass::Flat) | 1u << static_cast<int>(Pass::Unknown)) ? " others" : "", at(l.firstMs),
                at(l.lastMs), l.frames, l.draws, VLen(VSub(l.at0, d.at0)), VLen(VSub(l.at, l.at0)), l.turned);
        }
        if (fresh.size() > 8) Log("wreck:   ... and %zu more new ones", fresh.size() - 8);
        if (fresh.empty()) Log("wreck:   nothing new was drawn at its place with a matrix of its own");
    }

    std::vector<Person> people_;
    std::vector<Char> chars_;
    std::vector<uint64_t> live_, told_;
    std::vector<KindStory> kinds_;
    std::vector<DeathStory> deaths_;
    std::unordered_map<uint64_t, Track> tracks_;
    std::unordered_map<uint64_t, uint32_t> frames_;
    std::unordered_map<int, int> misses_;
    std::vector<M34> matrices_;
    int watched_ = 0;
    uint64_t saidMs_ = 0;
};

// ---- Our thread: the copies --------------------------------------------------------------------------------------------------------

void ReadCopy(Study& study) {
    int kind = 0, number = 0;
    MeshStory* m = study.Find(g_copy->Wanted().key, &kind, &number);
    if (!m) return;
    m->copied = Copied::Failed;
    const MeshCopy::Want& w = g_copy->Wanted();
    book::Page page;
    InputElement e[16];
    VertexForm form;
    if (!book::Find(m->b.pso, &page) || !FormOf(e, Study::Elements(page, e), &form)) return;
    MeshBytes b;
    b.indexSize = m->b.ibFormat == DXGI_FORMAT_R32_UINT ? 4 : 2;
    const uint64_t skip = static_cast<uint64_t>(m->id.first) * b.indexSize;
    if (skip < w.part[0].bytes) {
        b.index = g_copy->Bytes(0) + skip;
        b.indexBytes = w.part[0].bytes - static_cast<size_t>(skip);
    }
    b.count = m->id.count;
    b.base = m->id.base;
    b.strip = m->b.topology == D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
    for (int i = 0; i < kSlots; ++i) {
        if (!w.part[1 + i].va) continue;
        b.vertex[i] = g_copy->Bytes(1 + i);
        b.vertexBytes[i] = w.part[1 + i].bytes;
        b.stride[i] = m->b.vb[i].StrideInBytes;
    }
    Part part;
    MeshFacts f;
    part.key = m->key;
    const int64_t t0 = Ticks();
    if (!Decode(b, form, &part, &f)) {
        const uint32_t* raw = reinterpret_cast<const uint32_t*>(b.vertex[0]);
        Log("wreck: COPIED %d.%d, but it does not decode (%u indices, base %d; the first vertex' words: %08X %08X %08X %08X)", kind, number, b.count, b.base, raw ? raw[0] : 0, raw ? raw[1] : 0, raw ? raw[2] : 0,
            raw ? raw[3] : 0);
        return;
    }
    const double ms = static_cast<double>(Ticks() - t0) / g_ticksPerMs;
    m->copied = Copied::Yes;
    part.palette = m->palette;
    // Where the palette puts it: about its enemy's feet, as high as its enemy is.
    V3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    for (size_t i = 0; i < part.bind.size(); ++i) {
        const V3 p = VSub(Skinned(part, i), m->feet);
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    Log("wreck: COPIED %d.%d: %u vertices, %u triangles (%u left out), numbers %u..%u; bind box (%.2f, %.2f, %.2f) to (%.2f, %.2f, %.2f); bones to %d of %zu, weights whole in %.1f %%, one bone in %.0f %%; "
        "drawn from its feet (%.1f, %.1f, %.1f) to (%.1f, %.1f, %.1f), it is %.1f m high; %.1f ms to read",
        kind, number, f.vertices, f.triangles, f.dropped, f.least, f.most, f.low.x, f.low.y, f.low.z, f.high.x, f.high.y, f.high.z, f.mostJoint, part.palette.size(),
        100.0 * f.wholeWeights / std::max(f.vertices, 1u), 100.0 * f.rigid / std::max(f.vertices, 1u), lo.x, lo.y, lo.z, hi.x, hi.y, hi.z, study.KindOf(kind)->height, ms);
}

void StepCopy(Study& study, uint32_t frame, bool wanted) {
    static uint32_t readyAt = 0;
    static bool broken = false;
    if (broken) return;
    switch (g_copy->Now()) {
        case MeshCopy::State::Idle: {
            ID3D12CommandQueue* q = g_queue.load(std::memory_order_acquire);
            int kind = 0, number = 0;
            MeshStory* m = wanted && q ? study.NextToCopy(frame, &kind, &number) : nullptr;
            if (!m) return;
            m->askedAt = frame;
            ++m->tries;
            MeshCopy::Want w;
            w.key = m->key;
            w.part[0] = {m->b.ib, m->b.ibBytes};
            book::Page page;
            InputElement e[16];
            VertexForm form;
            const bool readable = book::Find(m->b.pso, &page) && FormOf(e, Study::Elements(page, e), &form);
            for (const Lane& l : {form.place, form.joints[0], form.joints[1], form.weights[0], form.weights[1]})
                if (l.there) w.part[1 + l.slot] = {m->b.vb[l.slot].BufferLocation, m->b.vb[l.slot].SizeInBytes};
            const char* why = "its vertices cannot be read";
            ID3D12Device* device = nullptr;
            if (readable && SUCCEEDED(q->GetDevice(IID_PPV_ARGS(&device))) && device && g_copy->Prepare(device, w, &why)) {
                m->copied = Copied::Asked;
                readyAt = frame;
            } else {
                m->copied = Copied::Failed;
                Log("wreck: %d.%d is not copied: %s", kind, number, why);
            }
            if (device) device->Release();
            return;
        }
        case MeshCopy::State::Ready:
            if (frame - readyAt > 120 && g_copy->GiveUp()) {  // it is not drawn any more: another time
                int kind = 0, number = 0;
                if (MeshStory* m = study.Find(g_copy->Wanted().key, &kind, &number)) m->copied = Copied::No;
            }
            return;
        case MeshCopy::State::Flying: {
            const int landed = g_copy->Landed();
            if (landed < 0) broken = true;
            if (landed <= 0) return;
            ReadCopy(study);
            g_copy->Done();
            return;
        }
        default: return;
    }
}

// ---- Our thread ---------------------------------------------------------------------------------------------------------------------

void BridgePeople(uint64_t nowMs, float range, std::vector<Person>* out) {
    // Our own look at the game's memory: many small reads, which would push the others' regions out of the shared cache.
    static bridge::Memory m(&bridge::ProcessSpace(), bridge::Mem().Image());
    static Roster roster;
    *out = roster.Step(m, bridge::Table(), nowMs, range);
}

void Listen(bool on) {
    if (on == g_listen.load(std::memory_order_relaxed)) return;
    if (on) g_epoch.fetch_add(1, std::memory_order_acq_rel);  // what the lists have bound so far is not known
    g_listen.store(on, std::memory_order_release);
}

void Main() {
    const exiting::ThreadScope scope("enemy draws");
    auto study = std::make_unique<Study>();
    std::vector<Person> people;
    std::string text;
    bool had = false;
    uint64_t filed = 0, looked = 0, costed = GetTickCount64(), nobody = 0;
    double workMs = 0, workMost = 0;
    uint64_t jobs = 0;
    while (exiting::Now() != exiting::Phase::Leaving) {
        WaitForSingleObject(g_wake, 100);
        if (exiting::Quiet()) {  // the game closes
            Listen(false);
            continue;
        }
        const uint64_t now = GetTickCount64();
        if (now - filed >= 250) {
            filed = now;
            std::string t;
            const bool there = switches::Read(g_dir + kFile, &t);
            if (there != had || t != text) {
                had = there;
                text = t;
                const Words w = there ? ParseWords(t) : Words{};
                study->words = w;
                if (!w.probe) study->Forget();
                Log("wreck: %s%s%s%s", !w.probe ? "off" : w.copy ? "the probe is ON, and copies each kind's meshes out once" : "the probe is ON, read-only", w.unknown.empty() ? "" : "; not understood: ",
                    w.unknown.c_str(), w.probe ? "" : " (nothing is listened to)");
            }
        }
        if (!study->words.probe) {
            Listen(false);
            continue;
        }
        const bool listening = g_listen.load(std::memory_order_relaxed);
        const int64_t t0 = Ticks();
        if (listening || now - looked >= 100) {
            looked = now;
            const PeopleFn fn = g_people.load(std::memory_order_acquire);
            (fn ? fn : &BridgePeople)(now, study->words.range, &people);
            study->People(people, now);
            if (study->Watched() || study->Dying()) nobody = now;
            // The gate: an enemy near or just dead, and two seconds more.
            Listen(!people.empty() && now - nobody < 2000);
        }
        g_dying.store(study->Dying(), std::memory_order_relaxed);
        if (g_jobBusy.load(std::memory_order_acquire)) {
            study->Job(*g_job, now);
            g_job->Clear();
            g_jobBusy.store(false, std::memory_order_release);
            ++jobs;
        }
        study->Tell(now);
        StepCopy(*study, g_frame.load(std::memory_order_relaxed), study->words.copy);
        if (listening) {
            const double ms = static_cast<double>(Ticks() - t0) / g_ticksPerMs;
            workMs += ms;
            workMost = std::max(workMost, ms);
        }
        if (now - costed >= 30000) {
            costed = now;
            const uint64_t calls = g_calls.exchange(0), ticks = g_callTicks.exchange(0), ecl = g_eclTicks.exchange(0), most = g_eclMost.exchange(0), frames = g_frames.exchange(0), noted = g_noted.exchange(0),
                           lost = g_lost.exchange(0), full = g_full.exchange(0);
            const double cyclesPerMs = std::max(1.0, static_cast<double>(__rdtsc() - g_startCycles) / (static_cast<double>(Ticks() - g_startTicks) / g_ticksPerMs));
            if (frames > 60) {
                const double f = static_cast<double>(frames);
                Log("wreck: cost a frame: %.3f ms on the recording threads together (%.0f calls), %.3f ms at the submits (at most %.2f), %.3f ms on our own thread (at most %.2f); %.0f draws noted a frame, %llu lost, "
                    "%llu without a place in the table; of %llu looked at %llu had constants to read and %llu were an enemy's; %d enemies near, %d kinds",
                    static_cast<double>(ticks) / cyclesPerMs / f, static_cast<double>(calls) / f, static_cast<double>(ecl) / g_ticksPerMs / f, static_cast<double>(most) / g_ticksPerMs, workMs / f, workMost,
                    static_cast<double>(noted) / f, static_cast<unsigned long long>(lost), static_cast<unsigned long long>(full), static_cast<unsigned long long>(study->looked), static_cast<unsigned long long>(study->withBytes),
                    static_cast<unsigned long long>(study->theirs), study->Watched(), study->Kinds());
            }
            study->looked = study->withBytes = study->theirs = 0;
            if (full && !study->Dying()) {  // past sorties' draws have filled it
                Listen(false);
                Sleep(50);
                for (Site& s : g_store->site) {
                    s.id.store(0, std::memory_order_relaxed);
                    s.due = s.hotUntil = s.born = s.drawn = s.wholeDue = s.looking = 0;
                    s.places.store(0, std::memory_order_relaxed);
                }
            }
            workMs = workMost = 0;
        }
    }
    g_listen.store(false, std::memory_order_release);
}

}  // namespace

bool Armed() { return g_armed.load(std::memory_order_acquire); }
void SetPeople(PeopleFn fn) { g_people.store(fn, std::memory_order_release); }

void Start() {
    if (Armed()) return;
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_dir = path;
    if (const size_t slash = g_dir.find_last_of(L"\\/"); slash != std::wstring::npos) g_dir.resize(slash + 1);
    std::string text;
    if (!switches::Read(g_dir + kFile, &text)) return;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_ticksPerMs = static_cast<double>(f.QuadPart) / 1000.0;
    g_startTicks = Ticks();
    g_startCycles = __rdtsc();
    g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_wake) return;
    g_store = new Store;    // never freed: the game's threads may be in it at the end
    g_copy = new MeshCopy;
    g_take = &g_store->take[0];
    g_job = &g_store->take[1];
    book::SetWanted(true);
    lm::SetWreckEvent(&OnEvent);
    g_armed.store(true, std::memory_order_release);
    Log("wreck: %ls is there: the enemies' draws can be looked at (needs native stereo's hooks: rubiconvr_native.txt)", kFile);
    std::thread([] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        Main();
    }).detach();
}

void OnPresent() {
    if (!Armed()) return;
    const uint32_t frame = g_frame.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (g_listen.load(std::memory_order_relaxed)) {
        g_frames.fetch_add(1, std::memory_order_relaxed);
        g_census.store(g_dying.load(std::memory_order_relaxed) || (frame & 15) < 3, std::memory_order_relaxed);
        g_looks.store(kLooksAFrame, std::memory_order_relaxed);
        g_hots.store(kHotsAFrame, std::memory_order_relaxed);
        if (!g_jobBusy.load(std::memory_order_acquire)) {
            AcquireSRWLockExclusive(&g_takeLock);
            const bool some = g_take->seen > 0;
            if (some) std::swap(g_take, g_job);
            ReleaseSRWLockExclusive(&g_takeLock);
            if (some) g_jobBusy.store(true, std::memory_order_release);
        }
    } else if (frame & 7) {
        return;
    }
    SetEvent(g_wake);
}

void OnEcl(ID3D12CommandQueue* queue, unsigned n, ID3D12CommandList* const* lists, SubmitFn submit, SignalFn signal) {
    if (!g_listen.load(std::memory_order_acquire) || !lists || !n) return;
    const uint32_t epoch = g_epoch.load(std::memory_order_relaxed);
    const int64_t t0 = Ticks();
    bool any = false, copy = false;
    const uint32_t turn = g_copy->Turn();
    const bool ready = g_copy->Now() == MeshCopy::State::Ready;
    for (unsigned i = 0; i < n; ++i) {
        ListState* l = lists[i] ? ListOf(lists[i], false) : nullptr;
        if (!l || l->epoch != epoch || !l->last) continue;
        uint32_t serial = l->last;
        l->last = 0;
        if (!any) AcquireSRWLockExclusive(&g_takeLock);
        any = true;
        while (serial) {
            const Rec& r = g_store->rec[serial & (kRecs - 1)];
            if (r.serial.load(std::memory_order_acquire) != serial || r.list != lists[i]) break;  // built over since
            const uint32_t next = r.next;
            if (ready && !copy) copy = IsWanted(r);
            GrabDraw(*g_take, r);
            serial = next;
        }
    }
    if (!any) return;
    ReleaseSRWLockExclusive(&g_takeLock);
    if (!g_queue.load(std::memory_order_relaxed) && queue) {
        queue->AddRef();
        ID3D12CommandQueue* none = nullptr;
        if (!g_queue.compare_exchange_strong(none, queue, std::memory_order_acq_rel)) queue->Release();
    }
    // In front of the lists that draw it: until they are done the game keeps the buffers.
    if (copy && queue == g_queue.load(std::memory_order_relaxed)) g_copy->Submit(queue, turn, submit, signal);
    const uint64_t took = static_cast<uint64_t>(Ticks() - t0);
    g_eclTicks.fetch_add(took, std::memory_order_relaxed);
    Raise(g_eclMost, took);
}

}  // namespace rv::wreck
