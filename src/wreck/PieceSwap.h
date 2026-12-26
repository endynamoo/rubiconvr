#pragma once

// An enemy in pieces, in the game's own draws (docs/WRECK.md "Drawn in pieces"): what is shown, a draw made ours as it is recorded, the rows
// written at the submit. The game's threads run this. A part of wreck/EnemyMesh.cpp, and included there alone.

#include <windows.h>
#include <d3d12.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <vector>

#include "wreck/DrawsHeard.h"
#include "wreck/PieceMesh.h"
#include "wreck/WreckPass.h"
#include "xr/StereoPose.h"

namespace rv::wreck {
namespace {

// ---- An enemy in pieces: what the recording and the submitting threads read ----------------------------------------------------
//
// A Scene never changes once it is there; a new one takes its place, and the old one stays until no list can name it any more.

constexpr uint32_t kSwaps = 4096;       // a power of two: draws made ours, some frames of them
constexpr uint32_t kWrittenAt = 1024;   // a power of two: palettes written, some frames of them
constexpr uint32_t kConditions = 8192;  // eight bytes each, a power of two
constexpr uint32_t kNever = 0xFFFFFFF0u;
constexpr int kLivesFor = 8;             // looks: some tenth of a second

// The bones of one palette of its body: which of its rows are whose, and what goes into them.
struct Group {
    std::vector<RowOf> row;
    std::vector<M34> frozen;          // by row: the bone at the death, from Live::origin
    int rows = 0;                     // written: up to the last one in use
    std::vector<float> now, before;   // `rows` x 12, for this frame and the last (g_swapLock)
    std::atomic<float> at[3];         // where the game's own first row was last: the body goes on moving under its pieces
    V3 fromFeet;                      // ... and from the body's feet, as it was taken
    V3 At() const { return {at[0].load(std::memory_order_relaxed), at[1].load(std::memory_order_relaxed), at[2].load(std::memory_order_relaxed)}; }
    void Put(V3 p) {
        at[0].store(p.x, std::memory_order_relaxed), at[1].store(p.y, std::memory_order_relaxed), at[2].store(p.z, std::memory_order_relaxed);
    }
};
struct Live;
struct SwapMesh {
    uint64_t key = 0;
    Live* live = nullptr;
    int group = 0;
    bool there = false;                  // false: a mesh that could not be read, too small to matter: it is left out
    D3D12_VERTEX_BUFFER_VIEW game[kSlots]{}, ours[kSlots]{};
    D3D12_INDEX_BUFFER_VIEW ib{};
    uint32_t count = 0;
    uint8_t targets = 1;                 // of the pass it is drawn into the picture with
};
struct Live {
    uint64_t handle = 0;
    V3 origin;
    int pieces = 0;
    std::vector<std::unique_ptr<Group>> group;
    std::vector<SwapMesh> mesh;
    Microsoft::WRL::ComPtr<ID3D12Resource> buffer;
    SRWLOCK motionLock = SRWLOCK_INIT;
    std::vector<Rigid> motion;
    std::atomic<uint64_t> movedMs{0}, drawnMs{0};
    uint64_t shownMs = 0;                // (with `lives`, our own threads' only)
    bool dead = false;                   // its character was seen dead ...
    int lives = 0;                       // ... and since then so many looks in a row with AP
    std::atomic<uint32_t> from{kNever};  // the first frame whose draws are ours
    std::atomic<uint32_t> frames{0}, drawnFrame{0};
    std::atomic<uint32_t> viewFrame{0};  // the last frame in which the game's picture itself had it, not only a shadow
    // For our own painter (WreckPass.h), on the Present thread:
    WreckShot shot;
    std::vector<M34> placed, placedBefore;  // each piece for the coming frame, and for the one that has just ended
    std::vector<V3> spot;                   // the middles of the largest pieces, as at the death
    std::vector<int> spotOf;
    std::atomic<float> age{0};
    bool measured = false;                  // shot.colour is the game's
    std::atomic<bool> hidden{false};     // nothing of it is drawn any more
};
struct Scene {
    std::vector<SwapMesh> mesh;          // those of one key one behind the other
    std::vector<std::shared_ptr<Live>> live;
    std::array<uint16_t, 512> first{};   // by the key's low bits, open addressing: 1 + its place in `mesh`; 0: none
    void Index() {
        std::stable_sort(mesh.begin(), mesh.end(), [](const SwapMesh& a, const SwapMesh& b) { return a.key < b.key; });
        first.fill(0);
        for (size_t i = 0; i < mesh.size(); ++i) {
            if (i && mesh[i].key == mesh[i - 1].key) continue;
            size_t at = mesh[i].key & 511;
            while (first[at]) at = (at + 1) & 511;
            first[at] = static_cast<uint16_t>(i + 1);
        }
    }
    int Find(uint64_t key) const {
        for (size_t at = key & 511; first[at]; at = (at + 1) & 511)
            if (mesh[first[at] - 1u].key == key) return first[at] - 1;
        return -1;
    }
    bool Has(uint64_t key) const { return Find(key) >= 0; }
};
std::atomic<const Scene*> g_scene{nullptr};
std::atomic<bool> g_atSubmit{false};      // the bones are not there yet as a draw is recorded: told at the submit
SRWLOCK g_swapLock = SRWLOCK_INIT;        // the rows and what was written where: the submitting threads and Present

// A draw that was made ours, for the submit.
struct SwapNote {
    std::atomic<uint32_t> serial{0};
    uint32_t next = 0;
    void* list = nullptr;
    const SwapMesh* mesh = nullptr;
    Live* live = nullptr;
    Group* group = nullptr;
    uint64_t own = 0, before = 0;         // where its bones stand, and those of the frame before (0: not read)
    uint32_t ownBytes = 0, beforeBytes = 0;
    uint64_t ownRoot = 0, beforeRoot = 0;  // the tables they are named by and their places: told at the submit, they are looked up again there
    uint16_t ownPlace = 0, beforePlace = 0;
    bool view = false;                    // in the picture itself
    int game = -1, ours = -1;             // the conditions of the game's draw and of ours; -1: it was told as it was recorded
};
SwapNote g_swap[kSwaps];
std::atomic<uint32_t> g_swapSerial{0};

// What was written where, for a frame or two: a palette written by us no longer says whose it is.
struct WrittenAt {
    std::atomic<uint64_t> va{0};
    std::atomic<uint32_t> frame{0};
    std::atomic<Group*> group{nullptr};
    std::atomic<bool> old{false};         // the frame before's bones
    std::atomic<uint64_t> print{0};       // of the first row that stood there then
};
uint64_t PrintOf(const float* row) {
    uint64_t v[6], h = 0x9E3779B97F4A7C15ull;
    std::memcpy(v, row, sizeof(v));
    for (const uint64_t x : v) h = Mix(h ^ x);
    return h | 1;
}
uint64_t PrintAt(uint64_t va) {  // 0: it cannot be read
    alignas(16) float f[12];
    uint8_t* cpu = nullptr;
    size_t avail = 0;
    return !(va & 15) && nsprobe::UploadCpu(va, &cpu, &avail) && avail >= 48 && !(reinterpret_cast<uintptr_t>(cpu) & 15) && StreamRead(f, cpu, 48) ? PrintOf(f) : 0;
}
WrittenAt g_written[kWrittenAt];
const WrittenAt* WrittenThere(uint64_t va, uint32_t frame) {  // in this frame or the last
    for (size_t i = 0, at = static_cast<size_t>(Mix(va)) & (kWrittenAt - 1); i < 16; ++i, at = (at + 1) & (kWrittenAt - 1)) {
        const WrittenAt& w = g_written[at];
        // (Or the next one's: a Present may lie between this thread's look at the count and now.)
        if (w.va.load(std::memory_order_acquire) == va && frame + 1 - w.frame.load(std::memory_order_relaxed) <= 2) return &w;
    }
    return nullptr;
}
// ... and what we wrote is still there. The game builds its palettes in the same memory over and over: what was ours in the last frame may be another
// enemy's by now, and one in pieces whose character had left the world went on taking the draws of the living.
const WrittenAt* OursThere(uint64_t va, uint32_t frame) {
    const WrittenAt* w = WrittenThere(va, frame);
    return w && (w->frame.load(std::memory_order_relaxed) == frame || PrintAt(va) == w->print.load(std::memory_order_relaxed)) ? w : nullptr;
}
void NoteWritten(uint64_t va, uint32_t frame, Group* group, bool old, uint64_t print) {  // g_swapLock held
    WrittenAt* free_ = nullptr;
    for (size_t i = 0, at = static_cast<size_t>(Mix(va)) & (kWrittenAt - 1); i < 16; ++i, at = (at + 1) & (kWrittenAt - 1)) {
        WrittenAt& w = g_written[at];
        const bool same = w.va.load(std::memory_order_relaxed) == va;
        if (!same && (free_ || frame - w.frame.load(std::memory_order_relaxed) <= 2)) continue;
        free_ = &w;
        if (same) break;
    }
    if (!free_) return;
    free_->va.store(0, std::memory_order_release);
    free_->frame.store(frame, std::memory_order_relaxed);
    free_->group.store(group, std::memory_order_relaxed);
    free_->old.store(old, std::memory_order_relaxed);
    free_->print.store(print, std::memory_order_relaxed);
    free_->va.store(va, std::memory_order_release);
}

// The conditions of way (b): eight bytes each in upload memory; 0: the card leaves the draw out.
ID3D12Resource* g_conditions = nullptr;   // made once, never freed
std::atomic<uint64_t*> g_conditionAt{nullptr};
std::atomic<uint32_t> g_conditionNext{0};
int Condition(bool draw) {
    const uint32_t i = g_conditionNext.fetch_add(1, std::memory_order_relaxed) & (kConditions - 1);
    _mm_stream_si64(reinterpret_cast<long long*>(g_conditionAt.load(std::memory_order_relaxed) + i), draw ? 1 : 0);
    return static_cast<int>(i);
}

// Everybody in the world, for the threads that record: their places (our own thread writes them once a frame).
struct Chars {
    int n = 0;
    Char c[40];
};
stereo::SeqBox<Chars> g_chars;

// The first rows at `va`, as the game has them now. How many; 0: none.
int ReadRows(uint64_t va, uint32_t bytes, M34* rows, int most) {
    uint8_t* cpu = nullptr;
    size_t avail = 0;
    alignas(16) float f[12 * 4];
    most = std::min(most, 4);
    size_t n = static_cast<size_t>(most) * 48;
    if (bytes) n = std::min<size_t>(n, bytes);
    if ((va & 15) || !nsprobe::UploadCpu(va, &cpu, &avail) || (reinterpret_cast<uintptr_t>(cpu) & 15)) return 0;
    n = std::min(n, avail) / 48 * 48;
    if (!n || !StreamRead(f, cpu, n)) return 0;
    int k = 0;
    while (k < static_cast<int>(n / 48) && LoadMatrix(f + k * 12, Form::T34, &rows[k])) ++k;
    return k;
}

// Which of the bodies shown with this mesh a draw is of, by the bones the game has for it. -1: none, another enemy's.
//
// A body goes on where it was in the last frame. That alone is not enough: who is where lags a frame behind the draws, so one that had just come
// beside a dead one was taken for it, and stayed so for good, as from then on it was "where it was". So a claim has to be possible (the character
// stands within its own height of there), and must not be better explained by somebody who lives.
int WhichOf(const Scene& scene, int first, uint64_t key, const M34* rows, int n) {
    if (n < 1) return -1;
    const V3 at = VPlace(rows[0]);
    Chars all;
    const bool know = g_chars.Read(&all);
    auto charOf = [&](uint64_t handle) {
        for (int i = 0; know && i < all.n; ++i)
            if (all.c[i].handle == handle) return i;
        return -1;
    };
    auto groupOf = [&](size_t i) -> const Group& { return *scene.mesh[i].live->group[static_cast<size_t>(scene.mesh[i].group)]; };
    // How far these bones are from where that body's stood when it was taken, as its character stands now. Under 0: it has none any more.
    auto astray = [&](size_t i, int c) { return c < 0 ? -1.0f : VLen(VSub(at, VAdd(all.c[c].at, groupOf(i).fromFeet))); };
    int best = -1, bestChar = -1;
    float off = 1e9f;
    for (size_t i = static_cast<size_t>(first); i < scene.mesh.size() && scene.mesh[i].key == key; ++i) {
        const int c = charOf(scene.mesh[i].live->handle);
        if (c >= 0 && astray(i, c) > std::max(3.0f, all.c[c].height)) continue;
        const float d = VLen(VSub(at, groupOf(i).At()));
        if (d < off) off = d, best = static_cast<int>(i), bestChar = c;
    }
    if (best < 0) return -1;
    if (off > 0.5f) {  // it went far since it was taken or since the last frame, or it is one beside it: who is where says it
        if (!know) return -1;
        const Whose w = WhoseAre(rows, n, all.c, all.n);
        if (w.who < 0) return -1;
        best = -1, off = 1e9f;
        for (size_t i = static_cast<size_t>(first); i < scene.mesh.size() && scene.mesh[i].key == key; ++i) {
            if (scene.mesh[i].live->handle != all.c[w.who].handle) continue;
            const float d = astray(i, w.who);
            if (d < off && d <= std::max(3.0f, all.c[w.who].height)) off = d, best = static_cast<int>(i), bestChar = w.who;
        }
        if (best < 0) return -1;
    }
    const SwapMesh& m = scene.mesh[static_cast<size_t>(best)];
    if (const float d = astray(static_cast<size_t>(best), bestChar); d < 0 || d > 0.5f) {  // it lies elsewhere than it stood: is it one who stands there?
        const V3 from = groupOf(static_cast<size_t>(best)).fromFeet;
        const float side = std::hypot(from.x, from.z);
        for (int i = 0; know && i < all.n; ++i) {
            const Char& c = all.c[i];
            if (c.dead || c.mine || c.handle == m.live->handle) continue;
            if (std::hypot(std::hypot(at.x - c.at.x, at.z - c.at.z) - side, at.y - c.at.y - from.y) < 0.35f) return -1;
        }
    }
    if (m.there) m.live->group[static_cast<size_t>(m.group)]->Put(at);  // (one that could not be read has no bones of its own here)
    return best;
}

// Whether the vertices bound are the ones the pieces were made of: a pass may read others.
bool SameVertices(const Bound& b, const SwapMesh& m) {
    for (int i = 0; i < kSlots; ++i)
        if (m.game[i].BufferLocation && (b.vb[i].BufferLocation != m.game[i].BufferLocation || b.vb[i].StrideInBytes != m.game[i].StrideInBytes)) return false;
    return true;
}
void RecordOurs(ID3D12GraphicsCommandList* list, const Bound& b, const SwapMesh& m, uint32_t instances, uint32_t firstInstance) {
    for (UINT i = 0; i < kSlots; ++i)
        if (m.ours[i].BufferLocation) list->IASetVertexBuffers(i, 1, &m.ours[i]);
    list->IASetIndexBuffer(&m.ib);
    if (b.topology != D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST) list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->DrawIndexedInstanced(m.count, instances, 0, 0, firstInstance);
}
void PutBack(ID3D12GraphicsCommandList* list, const Bound& b, const SwapMesh& m) {
    for (UINT i = 0; i < kSlots; ++i)
        if (m.ours[i].BufferLocation) list->IASetVertexBuffers(i, 1, &b.vb[i]);
    const D3D12_INDEX_BUFFER_VIEW ib{b.ib, b.ibBytes, static_cast<DXGI_FORMAT>(b.ibFormat)};
    list->IASetIndexBuffer(&ib);
    if (b.topology != D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST) list->IASetPrimitiveTopology(static_cast<D3D_PRIMITIVE_TOPOLOGY>(b.topology));
}

std::atomic<uint64_t> g_swapped{0}, g_leftOut{0}, g_rowsWritten{0}, g_unknownSite{0}, g_noRoom{0};
std::atomic<uint64_t> g_swapTicks{0}, g_writeTicks{0}, g_makeTicks{0};  // as they are recorded, at the submits, at Present
struct Timed {
    std::atomic<uint64_t>& sum;
    const int64_t t0 = Ticks();
    ~Timed() { sum.fetch_add(static_cast<uint64_t>(Ticks() - t0), std::memory_order_relaxed); }
};

void AddSwap(ListState* l, void* list, const SwapMesh& m, uint64_t own, uint32_t ownBytes, uint64_t before, uint32_t beforeBytes, uint16_t ownPlace, uint16_t beforePlace, int game, int ours) {
    uint32_t serial = g_swapSerial.fetch_add(1, std::memory_order_relaxed) + 1;
    if (!serial) serial = g_swapSerial.fetch_add(1, std::memory_order_relaxed) + 1;
    SwapNote& s = g_swap[serial & (kSwaps - 1)];
    s.serial.store(0, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    s.next = l->swap;
    s.list = list;
    s.mesh = &m;
    s.live = m.live;
    s.group = m.live->group[static_cast<size_t>(m.group)].get();
    s.own = own, s.ownBytes = ownBytes;
    s.before = before, s.beforeBytes = beforeBytes;
    s.ownPlace = IsTable(ownPlace) ? ownPlace : 0, s.ownRoot = l->b.root[RootOf(ownPlace)];
    s.beforePlace = IsTable(beforePlace) ? beforePlace : 0, s.beforeRoot = l->b.root[RootOf(beforePlace)];
    s.game = game, s.ours = ours;
    s.view = l->b.pass == Pass::View && l->b.targets >= m.targets;
    s.serial.store(serial, std::memory_order_release);
    l->swap = serial;
}

// A draw with a mesh that an enemy in pieces has. True: it was that enemy's, and is ours now, or (way b) both are recorded and the submit
// chooses. False: the game's own draw stays.
bool Swap(ListState* l, const lm::IconArgs& a, uint64_t key, int site, const Scene& scene) {
    const Bound& b = l->b;
    const int first = scene.Find(key);
    const uint32_t frame = g_frame.load(std::memory_order_relaxed);
    bool begun = false;
    for (size_t i = static_cast<size_t>(first); i < scene.mesh.size() && scene.mesh[i].key == key; ++i) begun |= frame >= scene.mesh[i].live->from.load(std::memory_order_acquire) && scene.mesh[i].live->from.load(std::memory_order_relaxed) != kNever;
    if (!begun || b.predicated) return false;
    const Timed timed{g_swapTicks};
    const Site& s = g_store->site[site];
    const uint64_t places = s.places.load(std::memory_order_relaxed);
    if (!places) {  // this pass was never looked at: it is now, and next time it is known
        g_unknownSite.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    uint64_t own = 0, before = 0;
    uint32_t ownBytes = 0, beforeBytes = 0;
    const uint16_t ownPlace = static_cast<uint16_t>(places);
    uint16_t beforePlace = 0;
    const bool atSubmit = g_atSubmit.load(std::memory_order_relaxed);
    if (!BufferAt(b, ownPlace, &own, &ownBytes) && !(atSubmit && IsTable(ownPlace) && b.kind[RootOf(ownPlace)] == kTable)) return false;
    const uint8_t old = s.notNow.load(std::memory_order_relaxed);
    for (int i = 1; i < 3; ++i)
        if (old & 1u << i && (BufferAt(b, static_cast<uint16_t>(places >> i * 16), &before, &beforeBytes) || atSubmit)) beforePlace = static_cast<uint16_t>(places >> i * 16);
    uint8_t* cpu = nullptr;
    size_t avail = 0;
    if (!atSubmit && !nsprobe::UploadCpu(own, &cpu, &avail)) return false;  // its bones cannot be written: the game's
    auto* list = static_cast<ID3D12GraphicsCommandList*>(l->list.load(std::memory_order_relaxed));
    const uint32_t instances = static_cast<uint32_t>(a.b), firstInstance = static_cast<uint32_t>(a.e);
    auto can = [&](const SwapMesh& m) {  // else that pass is without it
        const Group& g = *m.live->group[static_cast<size_t>(m.group)];
        const bool ok = m.there && m.count && !m.live->hidden.load(std::memory_order_relaxed) && SameVertices(b, m) && (atSubmit || std::min<size_t>(ownBytes ? ownBytes : avail, avail) >= static_cast<size_t>(g.rows) * 48);
        if (!ok) g_leftOut.fetch_add(1, std::memory_order_relaxed);
        return ok;
    };

    if (!atSubmit) {
        // (a) The bones are there: whose they are can be seen now.
        int which = -1;
        if (const WrittenAt* w = OursThere(own, frame)) {
            const Group* g = w->group.load(std::memory_order_relaxed);
            for (size_t i = static_cast<size_t>(first); i < scene.mesh.size() && scene.mesh[i].key == key; ++i)
                if (scene.mesh[i].live->group[static_cast<size_t>(scene.mesh[i].group)].get() == g) which = static_cast<int>(i);
        } else {
            M34 rows[4];
            which = WhichOf(scene, first, key, rows, ReadRows(own, ownBytes, rows, 3));
        }
        if (which < 0) return false;
        const SwapMesh& m = scene.mesh[static_cast<size_t>(which)];
        if (frame < m.live->from.load(std::memory_order_relaxed)) return false;
        if (can(m)) {
            const lm::PassOn on;
            RecordOurs(list, b, m, instances, firstInstance);
            PutBack(list, b, m);
            AddSwap(l, list, m, own, ownBytes, before, beforeBytes, ownPlace, beforePlace, -1, -1);
        }
        g_swapped.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    // (b) They come later: the game's draw and one of each enemy it may be, each under a condition that the submit sets. Until then the game's.
    if (!g_conditionAt.load(std::memory_order_acquire)) return false;
    const lm::PassOn on;
    const int game = Condition(true);
    list->SetPredication(g_conditions, static_cast<UINT64>(game) * 8, D3D12_PREDICATION_OP_EQUAL_ZERO);
    list->DrawIndexedInstanced(static_cast<UINT>(a.a), instances, static_cast<UINT>(a.c), static_cast<INT>(static_cast<int64_t>(a.d)), firstInstance);
    const SwapMesh* changed = nullptr;
    for (size_t i = static_cast<size_t>(first); i < scene.mesh.size() && scene.mesh[i].key == key; ++i) {
        const SwapMesh& m = scene.mesh[i];
        if (frame < m.live->from.load(std::memory_order_relaxed)) continue;
        int ours = -1;
        if (can(m)) {
            ours = Condition(false);
            list->SetPredication(g_conditions, static_cast<UINT64>(ours) * 8, D3D12_PREDICATION_OP_EQUAL_ZERO);
            RecordOurs(list, b, m, instances, firstInstance);
            changed = &m;
        }
        AddSwap(l, list, m, own, ownBytes, before, beforeBytes, ownPlace, beforePlace, game, ours);
    }
    list->SetPredication(nullptr, 0, D3D12_PREDICATION_OP_EQUAL_ZERO);
    if (changed) PutBack(list, b, *changed);
    g_swapped.fetch_add(1, std::memory_order_relaxed);
    return true;
}

bool TryWrite(uint8_t* to, const void* from, size_t n) {
    __try {
        std::memcpy(to, from, n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}
// `fresh`: only the rows that the game's own vertices do not name.
void WriteRows(uint64_t va, uint32_t bytes, const std::vector<float>& rows, Group* g, bool old, uint32_t frame, bool fresh = false) {
    uint8_t* cpu = nullptr;
    size_t avail = 0;
    const size_t n = rows.size() * 4;
    if (!n || !nsprobe::UploadCpu(va, &cpu, &avail) || avail < n || (bytes && bytes < n)) return void(g_noRoom.fetch_add(1, std::memory_order_relaxed));
    if (fresh) {
        for (int r = 0; r < g->rows; ++r) {
            const RowOf& o = g->row[static_cast<size_t>(r)];
            if (o.used && o.joint != r && !TryWrite(cpu + r * 48, rows.data() + r * 12, 48)) return;
        }
    } else if (!TryWrite(cpu, rows.data(), n)) {
        return;
    }
    NoteWritten(va, frame, g, old, fresh ? PrintAt(va) : PrintOf(rows.data()));
    g_rowsWritten.fetch_add(rows.size() / 12, std::memory_order_relaxed);
}

// The lists about to be submitted: the rows of the pieces go where the game's bones stand. By now those are written, and the card has not read them.
bool WriteSwaps(ListState* l, void* list, uint32_t frame) {
    uint32_t serial = l->swap;
    l->swap = 0;
    bool any = false;
    while (serial) {
        SwapNote& s = g_swap[serial & (kSwaps - 1)];
        if (s.serial.load(std::memory_order_acquire) != serial || s.list != list) break;
        const uint32_t next = s.next;
        serial = next;
        if (s.game >= 0) {
            // What the tables name may have been written after the draw was recorded, as the bones were.
            if (s.ownPlace) nsreplay::TableCbv(s.ownRoot, static_cast<unsigned>(DescOf(s.ownPlace)), &s.own, &s.ownBytes);
            if (s.beforePlace) nsreplay::TableCbv(s.beforeRoot, static_cast<unsigned>(DescOf(s.beforePlace)), &s.before, &s.beforeBytes);
            if (!s.own) continue;
        }
        const WrittenAt* there = WrittenThere(s.own, frame);
        bool stands = false;  // ours of the last frame, and the game has built nothing here since (it is paused)
        if (there && there->frame.load(std::memory_order_relaxed) != frame) {
            alignas(16) float f[12];
            uint8_t* cpu = nullptr;
            size_t avail = 0;
            stands = there->group.load(std::memory_order_relaxed) == s.group && !(s.own & 15) && nsprobe::UploadCpu(s.own, &cpu, &avail) && avail >= 48 && StreamRead(f, cpu, 48) &&
                     s.group->before.size() >= 12 && std::memcmp(f, s.group->before.data(), 48) == 0;
            there = nullptr;
        }
        if (s.game >= 0) {
            bool his = stands || (there && there->group.load(std::memory_order_relaxed) == s.group);
            if (!there && !stands) {
                const Scene* scene = g_scene.load(std::memory_order_acquire);
                const int first = scene ? scene->Find(s.mesh->key) : -1;
                M34 rows[4];
                const int which = first < 0 ? -1 : WhichOf(*scene, first, s.mesh->key, rows, ReadRows(s.own, s.ownBytes, rows, 3));
                his = which >= 0 && scene->mesh[static_cast<size_t>(which)].live->group[static_cast<size_t>(scene->mesh[static_cast<size_t>(which)].group)].get() == s.group;
            }
            if (!his) continue;
            uint8_t* cpu = nullptr;
            size_t avail = 0;
            if (s.ours >= 0 && (!nsprobe::UploadCpu(s.own, &cpu, &avail) || std::min<size_t>(s.ownBytes ? s.ownBytes : avail, avail) < s.group->now.size() * 4)) {
                g_leftOut.fetch_add(1, std::memory_order_relaxed);
                s.ours = -1;  // no room for its rows: that pass is without it
            }
            uint64_t* c = g_conditionAt.load(std::memory_order_relaxed);
            _mm_stream_si64(reinterpret_cast<long long*>(c + s.game), 0);
            if (s.ours >= 0) _mm_stream_si64(reinterpret_cast<long long*>(c + s.ours), 1);
        }
        any = true;
        s.live->drawnMs.store(GetTickCount64(), std::memory_order_relaxed);
        if (s.view) s.live->viewFrame.store(frame, std::memory_order_relaxed);
        if (s.live->drawnFrame.exchange(frame, std::memory_order_relaxed) != frame) s.live->frames.fetch_add(1, std::memory_order_relaxed);
        if (s.game >= 0 && s.ours < 0) continue;
        if (!there) WriteRows(s.own, s.ownBytes, s.group->now, s.group, false, frame);
        // The bones of the frame before. Where the game reads that frame's own buffer they are ours already. In the first frame they are the
        // game's, which fit, but for the rows it had no use for; those alone are written: the card may still be reading the others for that frame.
        if (s.before && !OursThere(s.before, frame)) WriteRows(s.before, s.beforeBytes, s.group->before, s.group, true, frame, frame == s.live->from.load(std::memory_order_relaxed));
    }
    return any;
}

// Present: the next frame's rows, from where the pieces are now.
void MakeRows(uint32_t frame) {
    const Scene* scene = g_scene.load(std::memory_order_acquire);
    if (!scene) return;
    const Timed timed{g_makeTicks};
    AcquireSRWLockExclusive(&g_swapLock);
    for (const auto& l : scene->live) {
        const bool first = l->from.load(std::memory_order_relaxed) == kNever;
        M34 piece[256];
        const int n = std::min(l->pieces, 256);
        if (!TryAcquireSRWLockShared(&l->motionLock)) {
            for (auto& g : l->group) g->before = g->now;  // they stand still for a frame
            l->placedBefore = l->placed;
            continue;
        }
        for (int i = 0; i < n; ++i) piece[i] = VMatrix(static_cast<size_t>(i) < l->motion.size() ? l->motion[static_cast<size_t>(i)] : Rigid{});
        ReleaseSRWLockShared(&l->motionLock);
        std::swap(l->placed, l->placedBefore);
        l->placed.assign(piece, piece + n);
        if (first) l->placedBefore = l->placed;
        for (auto& g : l->group) {
            std::swap(g->now, g->before);
            for (int r = 0; r < g->rows; ++r) {
                const RowOf& o = g->row[static_cast<size_t>(r)];
                float* to = g->now.data() + static_cast<size_t>(r) * 12;
                if (!o.used || o.piece >= n) {
                    std::memset(to, 0, 48);
                    continue;
                }
                M34 m = VMul(piece[o.piece], g->frozen[static_cast<size_t>(r)]);
                m.m[0][3] += l->origin.x, m.m[1][3] += l->origin.y, m.m[2][3] += l->origin.z;
                std::memcpy(to, m.m, 48);
            }
            if (first) g->before = g->now;
        }
        if (first) l->from.store(frame, std::memory_order_release);
    }
    ReleaseSRWLockExclusive(&g_swapLock);
}

}  // namespace
}  // namespace rv::wreck
