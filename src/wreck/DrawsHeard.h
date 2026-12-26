#pragma once

// The enemies' draws (docs/WRECK.md): what the game's recording and submitting threads keep of them, and the small things every part of
// wreck/EnemyMesh.cpp uses. A part of that file, and included there alone.

#include <windows.h>
#include <d3d12.h>

#include <emmintrin.h>
#include <intrin.h>
#include <smmintrin.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <string>

#include "body/DrawHide.h"
#include "effect/PipelineBook.h"
#include "render/ListMirror.h"
#include "render/NsProbe.h"
#include "render/NsReplay.h"
#include "wreck/EnemyDraws.h"
#include "wreck/EnemyMesh.h"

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
constexpr int kMostWatched = 10;           // living enemies whose draws are written down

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
    bool predicated = false;  // the game's own condition is on
    uint16_t width = 0, height = 0;
};
struct ListState {
    std::atomic<void*> list{nullptr};
    uint32_t epoch = 0;  // of its last Reset seen while listening
    uint32_t last = 0;   // its newest note (a serial), 0: none
    uint32_t swap = 0;   // ... and its newest draw that was made ours
    Bound b;
};

// A mesh in one pipeline: where its bones are bound, and when it is looked at next. A place is a root and, for a table, a descriptor.
struct Site {
    std::atomic<uint64_t> id{0};
    std::atomic<uint32_t> due{0}, hotUntil{0}, born{0}, drawn{0};
    std::atomic<bool> main{false};       // the pass its mesh is drawn into with the most targets: the whole palette is read there
    std::atomic<uint8_t> notNow{0};      // of `places`, by bit: it holds the bones of the frame before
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
    bool all = false;                 // every draw of the enemies' in this frame was noted
    bool whole = false;               // its first blob is the whole palette
    DrawId id;
    uint64_t key = 0;
    Bound b;
    uint64_t earlyVa = 0;
    float early[12] = {};
    int first = 0, blobs = 0;
};
struct Haul {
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
        std::atomic<uint32_t> rows{0};    // how many of its palette its vertices name; 0: not known yet
    } hotKey[kHotKeys];               // the enemies' meshes: their draws in the other passes are looked at too
    Rec rec[kRecs];
    Haul take[2];
};
Store* g_store = nullptr;

std::atomic<bool> g_armed{false}, g_listen{false};
std::atomic<uint32_t> g_epoch{1}, g_frame{1}, g_serial{0};
std::atomic<bool> g_census{false};   // this frame every draw of the enemies' is noted
std::atomic<uint32_t> g_dyingSince{0xFFFFFFF0u};  // ... and every frame from this one on while a dead one is watched
std::atomic<int> g_looks{0}, g_hots{0};
std::atomic<PeopleFn> g_people{nullptr};
SRWLOCK g_takeLock = SRWLOCK_INIT;   // the submitting threads and Present; never held by our own thread
Haul* g_take = nullptr;              // being filled
Haul* g_job = nullptr;               // our thread's while g_jobBusy
std::atomic<bool> g_jobBusy{false};
std::atomic<ID3D12CommandQueue*> g_queue{nullptr};  // the one the enemies are drawn on (held)
MeshCopy* g_copy = nullptr;
HANDLE g_wake = nullptr;
HANDLE g_beat = nullptr;  // BreakUp.h's mover: each frame, while something is in pieces
std::wstring g_dir;
double g_ticksPerMs = 1;
int64_t g_startTicks = 0;
uint64_t g_startCycles = 0;

// What it costs, and what was lost.
std::atomic<uint64_t> g_calls{0}, g_callTicks{0}, g_eclTicks{0}, g_eclMost{0}, g_frames{0}, g_noted{0}, g_lost{0}, g_full{0};

// Milliseconds since `then`. Another thread may have noted its moment after this one looked at the clock: that is 0, not the end of time.
uint64_t Since(uint64_t now, uint64_t then) { return now > then ? now - then : 0; }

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
    // Full there: one that nobody has drawn for some twenty seconds gives way (a mission's scenery goes by for a quarter of an hour).
    const uint32_t frame = g_frame.load(std::memory_order_relaxed);
    at = static_cast<size_t>(id) & (kSites - 1);
    for (int i = 0; i < 32; ++i, at = (at + 1) & (kSites - 1)) {
        Site& s = g_store->site[at];
        const uint32_t drawn = s.drawn.load(std::memory_order_relaxed);
        uint64_t is = s.id.load(std::memory_order_acquire);
        if (!drawn || frame - drawn < 1500 || !s.id.compare_exchange_strong(is, id, std::memory_order_acq_rel)) continue;
        s.due = s.hotUntil = s.born = s.drawn = s.looking = 0;
        s.main = false;
        s.notNow = 0;
        s.places.store(0, std::memory_order_relaxed);
        return static_cast<int>(at);
    }
    return -1;
}

bool KeyHot(uint64_t key, uint32_t frame) {
    for (size_t i = 0, at = static_cast<size_t>(key >> 20) & (kHotKeys - 1); i < 8; ++i, at = (at + 1) & (kHotKeys - 1))
        if (g_store->hotKey[at].key.load(std::memory_order_relaxed) == key) return g_store->hotKey[at].until.load(std::memory_order_relaxed) > frame;
    return false;
}
uint32_t RowsOf(uint64_t key) {
    for (size_t i = 0, at = static_cast<size_t>(key >> 20) & (kHotKeys - 1); i < 8; ++i, at = (at + 1) & (kHotKeys - 1))
        if (g_store->hotKey[at].key.load(std::memory_order_relaxed) == key) return g_store->hotKey[at].rows.load(std::memory_order_relaxed);
    return 0;
}
void SetRows(uint64_t key, uint32_t rows) {
    for (size_t i = 0, at = static_cast<size_t>(key >> 20) & (kHotKeys - 1); i < 8; ++i, at = (at + 1) & (kHotKeys - 1))
        if (g_store->hotKey[at].key.load(std::memory_order_relaxed) == key) g_store->hotKey[at].rows.store(rows, std::memory_order_relaxed);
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
    g_store->hotKey[free_].rows.store(0, std::memory_order_relaxed);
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

}  // namespace
}  // namespace rv::wreck
