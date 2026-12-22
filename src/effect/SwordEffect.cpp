// The game's own sword effect: see effect/SwordEffect.h and docs/SWORD-EFFECT.md. Written for this mod.
//
// Threads: the game's recording threads run OnEvent (render/ListMirror.h: no lock, no allocation, no log); the arms' thread
// publishes the forearms; Present steps the frame and wakes our thread, which reads the game's list of effects once a frame,
// looks at the new draws' buffers, and writes what an attack brought to the log.
#include "effect/SwordEffect.h"

#include <windows.h>
#include <d3d12.h>
#include <emmintrin.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "blade/BladeWeapon.h"
#include "body/VrikMath.h"
#include "body/VrikSolution.h"
#include "bridge/Bridge.h"
#include "bridge/Objects.h"
#include "bridge/SfxObjects.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "effect/DrawAgain.h"
#include "effect/EffectMath.h"
#include "effect/KeepAlive.h"
#include "effect/PipelineBook.h"
#include "render/ListMirror.h"
#include "render/NsProbe.h"
#include "render/NsReplay.h"

namespace rv::effect {
namespace {

namespace lm = listmirror;
namespace sfx = bridge::sfx;

std::atomic<bool> g_armed{false};    // the file was there as the game started: the hooks can be used
std::atomic<bool> g_wanted{false};
std::atomic<bool> g_probing{false};  // OnEvent notes the draws
std::atomic<uint32_t> g_frame{1};
std::atomic<uint32_t> g_since{0};     // the frame the draws' counting began (again)
std::atomic<uint32_t> g_warmUntil{0};  // until then every pipeline is new: none is noted
HANDLE g_wake = nullptr;
std::wstring g_dir;
double g_qpcPerSec = 1;

double Seconds() {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return static_cast<double>(q.QuadPart) / g_qpcPerSec;
}

// ---- The forearms ------------------------------------------------------------------------------------------------------

struct Arm {
    bool there = false;
    V3 elbow, wrist;  // world
};
struct ArmsAt {
    uint32_t frame = 0;  // ours (g_frame)
    uint64_t player = 0;
    Arm arm[2];
};
SRWLOCK g_armsLock = SRWLOCK_INIT;
ArmsAt g_arms[8];
uint32_t g_armsN = 0;

bool ArmsOf(uint32_t frame, ArmsAt* out) {  // that frame's, or the newest before it
    AcquireSRWLockShared(&g_armsLock);
    const ArmsAt* best = nullptr;
    for (const ArmsAt& a : g_arms)
        if (a.frame && a.frame <= frame && frame - a.frame < 120 && (!best || a.frame > best->frame)) best = &a;
    if (best) *out = *best;
    ReleaseSRWLockShared(&g_armsLock);
    return best != nullptr;
}

// ---- The draws (the game's recording threads) --------------------------------------------------------------------------

constexpr int kPipelines = 8192;  // a power of two
constexpr int kLists = 2048;
constexpr int kRing = 32768;      // the draws of rare pipelines

struct DrawNote {
    uint32_t frame = 0;
    uint8_t what = 0;           // 'i' indexed, 'd' plain, 'x' indirect, 'm' mesh, 'c' a dispatch
    uint32_t count = 0, first = 0, instances = 0;
    uint64_t before = 0, after = 0;  // the pipelines drawn just before and after it into the same target of the same list
    uint32_t shared = 0;             // the roots it has in common with the one before it (DrawAgain.h)
    bool sameSig = false;
    void* list = nullptr;
    Bound b;
};
struct List {
    std::atomic<void*> list{nullptr};
    uint64_t drew = 0, drewInto = 0;  // the last draw: its pipeline and target
    Bound drewWith;                   // ... and all it had bound
    DrawNote* open = nullptr;         // its note, until the next draw says what came after it
    Bound gfx, cmp;
};

struct Store {
    Presence pipeline[kPipelines];
    List list[kLists];
    DrawNote ring[kRing];
};
Store* g_store = nullptr;
std::atomic<uint32_t> g_ringAt{0};
std::atomic<uint32_t> g_full{0};
std::atomic<uint64_t> g_calls{0}, g_ticks{0};
thread_local List* t_list = nullptr;
thread_local uint32_t t_sample = 0;

uint32_t Mix(uint64_t v) {
    v ^= v >> 33;
    v *= 0xff51afd7ed558ccdull;
    v ^= v >> 33;
    return static_cast<uint32_t>(v);
}
List* ListOf(void* list) {
    if (t_list && t_list->list.load(std::memory_order_relaxed) == list) return t_list;
    uint32_t at = Mix(reinterpret_cast<uint64_t>(list)) & (kLists - 1);
    for (int i = 0; i < 64; ++i, at = (at + 1) & (kLists - 1)) {
        void* is = g_store->list[at].list.load(std::memory_order_acquire);
        if (!is && g_store->list[at].list.compare_exchange_strong(is, list, std::memory_order_acq_rel)) is = list;
        if (is == list) return t_list = &g_store->list[at];
    }
    return nullptr;
}
Presence* PipelineOf(uint64_t pso) {
    uint32_t at = Mix(pso) & (kPipelines - 1);
    for (int i = 0; i < 64; ++i, at = (at + 1) & (kPipelines - 1)) {
        Presence& p = g_store->pipeline[at];
        uint64_t is = p.key.load(std::memory_order_acquire);
        if (!is && p.key.compare_exchange_strong(is, pso, std::memory_order_acq_rel)) is = pso;
        if (is == pso) return &p;
    }
    return nullptr;
}

void Drew(List* l, const Bound& b, uint8_t what, uint64_t count, uint64_t first, uint64_t instances) {
    if (!b.pso) return;
    Presence* p = PipelineOf(b.pso);
    if (!p) {
        g_full.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    const uint32_t frame = g_frame.load(std::memory_order_relaxed);
    const bool rare = p->Draw(frame, g_since.load(std::memory_order_relaxed)) && frame > g_warmUntil.load(std::memory_order_relaxed);
    const bool drawn = what != 'c';
    const uint64_t before = drawn && l->drewInto == b.rt ? l->drew : 0;
    const uint32_t shared = rare && before ? again::SharedRoots(b, l->drewWith) : 0;
    const bool sameSig = before && l->drewWith.rootSig == b.rootSig;
    if (drawn) {
        if (l->open && l->drewInto == b.rt && l->open->frame == frame) l->open->after = b.pso;
        l->open = nullptr;
        l->drew = b.pso;
        l->drewInto = b.rt;
        l->drewWith = b;
    }
    if (!rare) return;
    DrawNote& n = g_store->ring[g_ringAt.fetch_add(1, std::memory_order_relaxed) % kRing];
    n.frame = 0;  // half made
    n.what = what;
    n.count = static_cast<uint32_t>(count);
    n.first = static_cast<uint32_t>(first);
    n.instances = static_cast<uint32_t>(instances);
    n.list = l->list.load(std::memory_order_relaxed);
    n.before = before;
    n.after = 0;
    n.shared = shared;
    n.sameSig = sameSig;
    n.b = b;
    if (drawn) l->open = &n;
    std::atomic_thread_fence(std::memory_order_release);
    n.frame = frame;
}

void Note(void* list, int kind, uint64_t a, uint64_t b, uint64_t c) {
    List* l = ListOf(list);
    if (!l) return;
    auto root = [&](Bound& s, uint8_t what) {
        if (a >= kRoots) return;
        s.kind[a] = what;
        s.root[a] = b;
    };
    switch (kind) {
        case lm::kPalReset:
            l->gfx = l->cmp = Bound{};
            l->drew = l->drewInto = 0;
            l->open = nullptr;
            l->gfx.pso = l->cmp.pso = a;
            break;
        case lm::kPalTargets:
            l->gfx.targets = static_cast<uint8_t>(a);
            l->gfx.rt = b;
            l->gfx.dsv = c;
            break;
        case lm::kPalPipeline: l->gfx.pso = l->cmp.pso = a; break;
        case lm::kPalGfxRootSig:
            l->gfx.rootSig = a;
            std::memset(l->gfx.kind, 0, sizeof(l->gfx.kind));
            break;
        case lm::kPalCmpRootSig:
            l->cmp.rootSig = a;
            std::memset(l->cmp.kind, 0, sizeof(l->cmp.kind));
            break;
        case lm::kPalIndexBuffer: l->gfx.ib = a; break;
        case lm::kPalGfxCbv: root(l->gfx, 'c'); break;
        case lm::kPalGfxSrv: root(l->gfx, 's'); break;
        case lm::kPalGfxTable: root(l->gfx, 't'); break;
        case lm::kPalCmpCbv: root(l->cmp, 'c'); break;
        case lm::kPalCmpSrv: root(l->cmp, 's'); break;
        case lm::kPalCmpUav: root(l->cmp, 'u'); break;
        case lm::kPalCmpTable: root(l->cmp, 't'); break;
        case lm::kWatchTopology: l->gfx.topology = static_cast<uint8_t>(a); break;
        case lm::kWatchVertexBuffers: {
            const auto* views = reinterpret_cast<const D3D12_VERTEX_BUFFER_VIEW*>(c);
            for (uint64_t i = 0; i < b && a + i < 2; ++i)
                l->gfx.vb[a + i] = views ? Buffer{views[i].BufferLocation, views[i].SizeInBytes, views[i].StrideInBytes} : Buffer{};
            break;
        }
        case lm::kPalDrawIndexed: Drew(l, l->gfx, 'i', a, b, c); break;
        case lm::kPalDraw: Drew(l, l->gfx, 'd', a, b, c); break;
        case lm::kWatchIndirect: Drew(l, l->gfx, 'x', 0, 0, 0); break;
        case lm::kWatchMesh: Drew(l, l->gfx, 'm', 0, 0, 0); break;
        case lm::kPalDispatch: Drew(l, l->cmp, 'c', a, b, c); break;
        default: break;
    }
}

bool OnEvent(void* list, int kind, uint64_t a, uint64_t b, uint64_t c) {
    if (!g_probing.load(std::memory_order_acquire)) return false;
    if (++t_sample < 1021) {
        Note(list, kind, a, b, c);
        return false;
    }
    t_sample = 0;  // what it costs, by every 1021st
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    Note(list, kind, a, b, c);
    QueryPerformanceCounter(&t1);
    g_calls.fetch_add(1021, std::memory_order_relaxed);
    g_ticks.fetch_add(static_cast<uint64_t>(t1.QuadPart - t0.QuadPart) * 1021, std::memory_order_relaxed);
    return false;
}

// ---- Our thread --------------------------------------------------------------------------------------------------------

Words g_words;
// Our own look at the game's memory: many small reads every frame, which would push the others' regions out of the shared cache.
bridge::Memory& Mine() {
    static bridge::Memory m(&bridge::ProcessSpace(), bridge::Mem().Image());
    return m;
}
int g_reports = 0;
constexpr int kMostReports = 8;

bool StreamRead(void* dst, const uint8_t* src, size_t n) {  // both on 16 bytes
    __try {
        auto* d = static_cast<__m128i*>(dst);
        auto* s = reinterpret_cast<__m128i*>(const_cast<uint8_t*>(src));
        for (size_t i = 0; i < n / 16; ++i) _mm_store_si128(d + i, _mm_stream_load_si128(s + i));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

// Where a rare pipeline's buffers come nearest to a forearm.
struct Near {
    float off = 1e9f;
    int arm = 0;
    char where[40] = "";
    int looks = 0, upload = 0;
    uint32_t frame = 0;
    int inFrame = 0;
};
std::unordered_map<uint64_t, Near> g_near;

void LookAt(uint64_t va, size_t most, const char* name, int index, const ArmsAt& arms, Near* n) {
    if (!va) return;
    uint8_t* cpu = nullptr;
    size_t avail = 0;
    ++n->looks;
    if (!nsprobe::UploadCpu(va, &cpu, &avail) || !cpu) return;
    ++n->upload;
    alignas(16) float f[256];
    const size_t skew = reinterpret_cast<uintptr_t>(cpu) & 15;
    if (skew) return;
    const size_t bytes = std::min({avail, most, sizeof(f)}) & ~size_t{15};
    if (bytes < 16 || !StreamRead(f, cpu, bytes)) return;
    for (int s = 0; s < 2; ++s) {
        if (!arms.arm[s].there) continue;
        const Hit h = Nearest(f, static_cast<int>(bytes / 4), arms.arm[s].wrist);
        if (h.at >= 0 && h.off < n->off) {
            n->off = h.off;
            n->arm = s;
            std::snprintf(n->where, sizeof(n->where), "%s%d +0x%X%s", name, index, h.at, h.matrix ? " matrix" : "");
        }
    }
}

uint32_t g_ringSeen = 0;
// The new draws of rare pipelines, their buffers still this frame's: at most `most` of them a frame.
void LookAtDraws(uint32_t frame, int most) {
    const uint32_t end = g_ringAt.load(std::memory_order_acquire);
    if (end - g_ringSeen > kRing / 2) g_ringSeen = end - kRing / 2;
    ArmsAt arms;
    if (!ArmsOf(frame, &arms)) {
        g_ringSeen = end;
        return;
    }
    for (; g_ringSeen != end && most > 0; ++g_ringSeen) {
        const DrawNote n = g_store->ring[g_ringSeen % kRing];
        if (!n.frame || n.frame > frame) {
            if (n.frame) break;
            continue;
        }
        if (frame - n.frame > 2) continue;
        Near& spot = g_near[n.b.pso];
        if (spot.frame != n.frame) spot.frame = n.frame, spot.inFrame = 0;
        if (++spot.inFrame > 4) continue;  // so that one pipeline of many draws leaves the others their turn
        --most;
        LookAt(n.b.vb[0].va, 1024, "vb", 0, arms, &spot);
        LookAt(n.b.vb[1].va, 512, "vb", 1, arms, &spot);
        for (int i = 0; i < kRoots; ++i) {
            if (n.b.kind[i] == 'c' || n.b.kind[i] == 's') LookAt(n.b.root[i], 512, n.b.kind[i] == 'c' ? "cb root" : "buffer root", i, arms, &spot);
            if (n.b.kind[i] == 't') {
                for (unsigned k = 0; k < 3; ++k) {
                    uint64_t va = 0;
                    uint32_t size = 0;
                    if (!nsreplay::TableCbv(n.b.root[i], k, &va, &size)) break;
                    LookAt(va, std::min<uint32_t>(size, 512), k == 0 ? "cb table" : "cb table (2nd, 3rd)", i, arms, &spot);
                }
            }
        }
    }
}

// The effects alive, by address; the new ones with their numbers over time.
constexpr int kSamples = 160;
constexpr int kTracks = 96;
struct Piece {
    const char* name;
    uint32_t at, bytes;
};
constexpr uint32_t kInsBytes = 0xC0, kLibBytes = 0x100, kNodeBytes = 0x180, kLocBytes = 0x100;
constexpr uint32_t kNodesAt = kInsBytes + kLibBytes, kLocAt = kNodesAt + 4 * kNodeBytes;
constexpr uint32_t kSampleBytes = kLocAt + kLocBytes;
constexpr int kPieceCount = kParts + 1;  // a Part each, then the location it asks
constexpr Piece kPieces[kPieceCount] = {{"effect", 0, kInsBytes},
                                        {"library", kInsBytes, kLibBytes},
                                        {"node", kNodesAt, kNodeBytes},
                                        {"child", kNodesAt + kNodeBytes, kNodeBytes},
                                        {"second", kNodesAt + 2 * kNodeBytes, kNodeBytes},
                                        {"third", kNodesAt + 3 * kNodeBytes, kNodeBytes},
                                        {"location", kLocAt, kLocBytes}};
constexpr uint32_t kLibNode = keep::kLibraryNode, kNodeMatrix = 0x70;  // a node's 3x4 matrix [static]

struct Track {
    bool used = false;
    sfx::Sfx first;
    int lastState = 0;
    uint32_t states = 0, lastFlags = 0;
    bool mine = false, hangs = false;
    double born = 0, seen = 0;
    bool gone = false;
    int n = 0, libGone = -1;
    bool held = false;  // way A had it: its life was not its own
    float nearest = 1e9f;
    int arm = 0;
    float t[kSamples] = {};
    uint32_t v[kSamples][kSampleBytes / 4] = {};
};
std::vector<std::unique_ptr<Track>> g_tracks;
struct Alive {
    int track = -1;
    int id = 0;
    double born = 0, seen = 0;
};
std::unordered_map<uint64_t, Alive> g_alive;
bool g_first = true, g_listWhole = false;
int g_bornUntracked = 0, g_listBroken = 0, g_listLooks = 0, g_mostAlive = 0;

void Sample(Track& k, uint64_t address, double now, const ArmsAt* arms) {
    auto& m = Mine();
    const bool room = k.n < kSamples;
    uint32_t scratch[kSampleBytes / 4];
    uint32_t* v = room ? k.v[k.n] : scratch;
    auto* b = reinterpret_cast<uint8_t*>(v);
    std::memset(b, 0, kSampleBytes);
    if (!m.ReadBytes(static_cast<uintptr_t>(address), b, kInsBytes)) return;
    uint64_t lib = 0, node = 0;
    std::memcpy(&lib, b + sfx::at::kLibrary, 8);
    std::memcpy(&k.lastState, b + sfx::at::kState, 4);
    std::memcpy(&k.lastFlags, b + sfx::at::kFlags, 4);
    if (k.lastState >= 0 && k.lastState < 8) k.states |= 1u << k.lastState;
    if (bridge::PlausiblePointer(lib) && m.ReadBytes(static_cast<uintptr_t>(lib), b + kPieces[1].at, kLibBytes)) {
        std::memcpy(&node, b + kPieces[1].at + kLibNode, 8);
        if (bridge::PlausiblePointer(node) && m.ReadBytes(static_cast<uintptr_t>(node), b + kPieces[2].at, kNodeBytes)) {
            float f[12];
            std::memcpy(f, b + kPieces[2].at + kNodeMatrix, sizeof(f));
            const V3 at{f[3], f[7], f[11]};
            for (int s = 0; arms && s < 2; ++s) {
                if (!arms->arm[s].there) continue;
                const float d = camwrite::Len(at - arms->arm[s].wrist);
                if (d < k.nearest) {
                    k.nearest = d;
                    k.arm = s;
                }
            }
        }
    } else if (k.libGone < 0 && k.n > 1) {
        k.libGone = k.n;
    }
    for (int i = 3; node && i < kParts; ++i)
        if (const uint64_t at = keep::PlaceOf(m, static_cast<Part>(i), address, lib)) m.ReadBytes(static_cast<uintptr_t>(at), b + kPieces[i].at, kNodeBytes);
    if (k.first.steps > 0) m.ReadBytes(static_cast<uintptr_t>(k.first.step[0].location), b + kLocAt, kLocBytes);
    if (room) k.t[k.n++] = static_cast<float>(now - k.born);
}

void LookAtEffects(double now, uint64_t player, const ArmsAt* arms) {
    auto& m = Mine();
    const auto& t = bridge::Table();
    const sfx::Player who = sfx::ReadPlayer(m, player);
    int count = 0;
    ++g_listLooks;
    static std::vector<uint64_t> now_;
    now_.clear();
    const bool whole = sfx::ForEach(m, t, [&](uint64_t, uint64_t address) { now_.push_back(address); }, &count);
    if (!whole) ++g_listBroken;
    g_mostAlive = std::max(g_mostAlive, count);
    for (const uint64_t address : now_) {
        Alive& a = g_alive[address];
        uint32_t id = 0;
        m.Read(static_cast<uintptr_t>(address + sfx::at::kId), &id);
        const bool fresh = !a.seen || static_cast<uint32_t>(a.id) != id || now - a.seen > 0.25;  // the same place, another effect
        if (fresh) {
            if (a.track >= 0) g_tracks[a.track]->gone = true;
            a = Alive{-1, static_cast<int>(id), now, now};
            if (!g_first) {
                sfx::Sfx s;
                if (!sfx::Read(m, t, address, &s)) {
                    a.seen = 0;  // still being made: again next time
                    continue;
                }
                const bool hangs = sfx::HangsOn(s, who), mine = sfx::OwnedBy(s, who);
                int slot = -1;
                for (int i = 0; i < static_cast<int>(g_tracks.size()) && slot < 0; ++i) {
                    const Track& k = *g_tracks[i];
                    if (!k.used || (k.gone && now - k.seen > 8)) slot = i;
                }
                if (slot < 0 && g_tracks.size() < kTracks) {
                    g_tracks.push_back(std::make_unique<Track>());
                    slot = static_cast<int>(g_tracks.size()) - 1;
                }
                if (slot < 0) {
                    ++g_bornUntracked;
                } else {
                    Track& k = *g_tracks[slot];
                    k.used = true;
                    k.first = s;
                    k.states = 0;
                    k.mine = mine;
                    k.hangs = hangs;
                    k.born = k.seen = now;
                    k.gone = false;
                    k.n = 0;
                    k.libGone = -1;
                    k.held = false;
                    k.nearest = 1e9f;
                    a.track = slot;
                }
            }
        }
        a.seen = now;
        if (a.track >= 0) {
            Track& k = *g_tracks[a.track];
            k.seen = now;
            Sample(k, address, now, arms);
        }
    }
    if (whole) {
        for (auto it = g_alive.begin(); it != g_alive.end();) {
            if (it->second.seen < now) {
                if (it->second.track >= 0) g_tracks[it->second.track]->gone = true;
                it = g_alive.erase(it);
            } else {
                ++it;
            }
        }
        g_first = false;
    }
    g_listWhole = whole;
}

// ---- Way A: held (effect/KeepAlive.h) ----------------------------------------------------------------------------------

constexpr float kAtTheWrist = 3;  // m: how near an effect's own place comes that is the sword's
constexpr int kHolders = 6;
std::unordered_map<int, keep::Lesson> g_lessons;  // by id; as long as the game runs
struct Held {
    keep::Holder holder;
    double from = 0;
    int missed = 0;
};
Held g_held[kHolders];
std::atomic<bool> g_shows{false};

void LetAllGo(const char* why) {
    for (Held& h : g_held)
        if (h.holder.Holding()) {
            h.holder.LetGo();
            Log("effect: %d let go: %s", h.holder.Who().id, why);
        }
    g_shows.store(false, std::memory_order_release);
}
bool AnyHeld() {
    for (const Held& h : g_held)
        if (h.holder.Holding()) return true;
    return false;
}

// The lives of this attack's effects at the wrist, once they are over: which of their numbers were clocks.
void Learn(double cut) {
    for (const auto& k : g_tracks) {
        if (!k->used || !k->gone || k->held || k->n < 6 || !k->hangs || k->nearest > kAtTheWrist || k->first.kind != sfx::Class::Single) continue;
        if (k->born < cut - kAttackFrom || k->born > cut + 0.3 || k->seen - k->born > 2.5) continue;
        Keep seen[32];
        int n = 0;
        uint32_t column[kSamples];
        for (int p = 0; p < kParts && n < 32; ++p)
            for (uint32_t off = 0; off < kPieces[p].bytes && n < 32; off += 4) {
                for (int i = 0; i < k->n; ++i) column[i] = k->v[i][(kPieces[p].at + off) / 4];
                const FieldLife l = FieldOver(column, k->t, k->n);
                if (l.what == Field::Clock || l.what == Field::Countdown) seen[n++] = Keep{static_cast<Part>(p), off, false, 0};
            }
        keep::Lesson& lesson = g_lessons[k->first.id];
        lesson.Life(seen, n);
        char what[200] = "";
        for (int i = 0, c = 0; i < lesson.n && c < 180; ++i) c += std::snprintf(what + c, sizeof(what) - c, " %s+0x%X", PartText(lesson.keep[i].part), lesson.keep[i].off);
        Log("effect: %d lived %.2f s at the %s wrist, its life number %d here; its clocks in every one:%s", k->first.id, k->seen - k->born, k->arm ? "right" : "left", lesson.lives,
            what[0] ? what : " none found");
    }
}

// Once a frame, right after the list was walked. Holds the attack's effects at the wrist at the age the words say, as long as the sword is out.
void HoldThem(double now, uint64_t player, const Words& w) {
    auto& m = Mine();
    const auto& t = bridge::Table();
    const sfx::Player who = sfx::ReadPlayer(m, player);
    blade::Blade sword;
    const bool known = blade::Latest(&sword), out = known && sword.there;
    auto wanted = [&](double from) { return w.on && w.way == Way::Memory && (known ? out : now - from < w.hold); };
    auto listed = [&](uint64_t address) {
        const auto it = g_alive.find(address);
        return it != g_alive.end() && it->second.seen == now;
    };
    for (Held& h : g_held) {
        if (!h.holder.Holding()) continue;
        const char* why = nullptr;
        if (!wanted(h.from)) {
            h.holder.LetGo();
            why = "the sword is not out any more, or its time is over";
        } else if (!listed(h.holder.Who().address) && !g_listWhole && ++h.missed < 3) {
            continue;  // the walk broke off before it: nothing is written, and nothing decided
        } else {
            const keep::Doubt d = h.holder.Step(m, t, who, listed(h.holder.Who().address));
            if (d != keep::Doubt::None) why = keep::DoubtText(d);
            else h.missed = 0;
        }
        if (why) Log("effect: %d let go after %.2f s: %s; %d numbers held, %d writes, the game told it to end %d times", h.holder.Who().id, now - h.from, why, h.holder.Count(),
                     h.holder.Writes(), h.holder.Stops());
    }
    if (w.on && w.way == Way::Memory && (!known || out)) {
        for (auto& [address, a] : g_alive) {
            if (a.seen != now || a.track < 0) continue;
            Track& k = *g_tracks[a.track];
            const double age = now - k.born;
            if (k.held || !k.hangs || k.first.kind != sfx::Class::Single || k.nearest > kAtTheWrist || age < w.at || age > w.at + 0.5) continue;
            const auto lesson = g_lessons.find(k.first.id);
            const bool named = std::find(w.id, w.id + w.ids, k.first.id) != w.id + w.ids;
            if (w.ids ? !named : lesson == g_lessons.end()) continue;
            const Keep* what = w.keeps ? w.keep : lesson != g_lessons.end() ? lesson->second.keep : nullptr;
            const int n = w.keeps ? w.keeps : lesson != g_lessons.end() ? lesson->second.n : 0;
            k.held = true;  // tried once
            Held* free = std::find_if(g_held, g_held + kHolders, [](const Held& h) { return !h.holder.Holding(); });
            if (free == g_held + kHolders) continue;
            free->from = now;
            free->missed = 0;
            const bool took = n > 0 && free->holder.Take(m, t, who, address, what, n, true);
            Log("effect: %d is %s at %.2f s of its life: %d of %d numbers", k.first.id, took ? "HELD" : "NOT held", age, free->holder.Count(), n);
        }
    }
    g_shows.store(AnyHeld(), std::memory_order_release);
}

// The effects the game starts and forgets: only the library's instance is known of them.
struct Loose {
    int list = 0;
    double born = 0, seen = 0;
    float nearest = 1e9f;
    int arm = 0;
    bool old = false;  // it lived as the probe began
};
std::unordered_map<uint64_t, Loose> g_loose;
std::vector<Loose> g_looseGone;  // the newest 256 that ended
int g_looseBroken = 0;

void LookAtLoose(double now, bool first, const ArmsAt* arms) {
    auto& m = Mine();
    if (!sfx::ForEachLoose(m, bridge::Table(), [&](int list, uint64_t, uint64_t library) {
            if (!library) return;
            Loose& l = g_loose[library];
            if (!l.born) l = Loose{list, now, now, 1e9f, 0, first};
            l.seen = now;
            uint64_t node = 0;
            float f[12];
            if (!arms || !m.Read(static_cast<uintptr_t>(library + kLibNode), &node) || !bridge::PlausiblePointer(node) ||
                !m.ReadBytes(static_cast<uintptr_t>(node + kNodeMatrix), f, sizeof(f))) return;
            for (int s = 0; s < 2; ++s) {
                const float d = arms->arm[s].there ? camwrite::Len(V3{f[3], f[7], f[11]} - arms->arm[s].wrist) : 1e9f;
                if (d < l.nearest) l.nearest = d, l.arm = s;
            }
        })) ++g_looseBroken;
    for (auto it = g_loose.begin(); it != g_loose.end();) {
        if (it->second.seen < now) {
            if (g_looseGone.size() >= 256) g_looseGone.erase(g_looseGone.begin(), g_looseGone.begin() + 64);
            g_looseGone.push_back(it->second);
            it = g_loose.erase(it);
        } else {
            ++it;
        }
    }
}

void ReportLoose(double cut) {
    std::vector<std::pair<Loose, bool>> l;
    for (const Loose& g : g_looseGone) l.push_back({g, true});
    for (const auto& [at, g] : g_loose) l.push_back({g, false});
    int others = 0, shown = 0;
    char line[700];
    int at = 0;
    std::sort(l.begin(), l.end(), [](const auto& a, const auto& b) { return a.first.nearest < b.first.nearest; });
    for (const auto& [g, gone] : l) {
        if (g.old || g.born < cut - 1.3 || g.born > cut + 1.0) continue;
        if (g.nearest > 8 || shown >= 12) {
            ++others;
            continue;
        }
        ++shown;
        at += std::snprintf(line + at, sizeof(line) - at, " %.1f m from the %s wrist, %+.3f s to %s%+.3f s;", g.nearest, g.arm ? "right" : "left", g.born - cut, gone ? "" : "still ", g.seen - cut);
    }
    line[at] = 0;
    Log("effect:   started and forgotten:%s %d others; the lists broke off %d times", line, others, g_looseBroken);
}

void ReportEffects(int number, double cut) {
    std::vector<const Track*> list;
    int others = 0;
    for (const auto& k : g_tracks) {
        if (!k->used || k->born < cut - 1.3 || k->born > cut + 1.0) continue;
        if (k->mine || k->hangs || k->nearest < 8) list.push_back(k.get());
        else ++others;
    }
    std::sort(list.begin(), list.end(), [](const Track* a, const Track* b) { return a->born < b->born; });
    Log("effect: attack %d: %zu effects of the AC's were born from 1.3 s before the cut to 1.0 s after it, %d of others; %d alive at most, the list broke off "
        "in %d of %d looks, %d births not followed",
        number, list.size(), others, g_mostAlive, g_listBroken, g_listLooks, g_bornUntracked);
    int shown = 0;
    for (const Track* k : list) {
        if (++shown > 24) {
            Log("effect:   ... and %zu more", list.size() - 24);
            break;
        }
        char on[280] = "";
        int n = 0;
        for (int i = 0; i < k->first.steps && n < 150; ++i) {
            const sfx::Step& s = k->first.step[i];
            const char* name = sfx::LocationName(s.vtable);
            if (name) n += std::snprintf(on + n, sizeof(on) - n, "%s%s", i ? " < " : "", name);
            else n += std::snprintf(on + n, sizeof(on) - n, "%s+0x%X", i ? " < " : "", s.vtable);
            if (i == 0) n += std::snprintf(on + n, sizeof(on) - n, " (%d %d)", s.point, s.pointB);
        }
        char states[24] = "";
        for (int i = 0, c = 0; i < 8; ++i)
            if (k->states & (1u << i)) c += std::snprintf(states + c, sizeof(states) - c, "%s%d", c ? ">" : "", i);
        Log("effect:   #%d %d %s: born %+.3f s, %s %+.3f s; state %s, flags %X to %X; %s%s, %.1f m from the %s wrist at least; its library part %s; hangs on %s", shown,
            k->first.id, k->first.kind == sfx::Class::Single ? "single" : k->first.kind == sfx::Class::Trace ? "trail" : "other", k->born - cut,
            k->gone ? "gone" : "still there", k->seen - cut, states, k->first.flags, k->lastFlags, k->hangs ? "on the AC" : "not on the AC",
            k->mine ? " and its own" : "", k->nearest < 1e8f ? k->nearest : -1.0f, k->arm ? "right" : "left",
            k->libGone < 0 ? "stayed" : "went first", on[0] ? on : "nothing");
        if (k->n < 6) continue;
        // What changed in it, without the matrices (they move with the AC).
        char line[420];
        int at = 0, fields = 0;
        std::vector<uint32_t> column(static_cast<size_t>(k->n));
        for (const Piece& p : kPieces) {
            for (uint32_t off = 0; off < p.bytes; off += 4) {
                for (int i = 0; i < k->n; ++i) column[static_cast<size_t>(i)] = k->v[i][(p.at + off) / 4];
                const FieldLife l = FieldOver(column.data(), k->t, k->n);
                if (l.what == Field::Still || l.what == Field::Moves || (!l.real && l.what != Field::Switch)) continue;
                if (at > 330) {
                    Log("effect:      %s", line);
                    at = 0;
                }
                if (++fields > 40) break;
                if (l.real)
                    at += std::snprintf(line + at, sizeof(line) - at, "%s+0x%X %s %.3g to %.3g (%.2f a s, from %.2f s); ", p.name, off, FieldText(l.what), l.from, l.to,
                                        l.rate, l.at);
                else
                    at += std::snprintf(line + at, sizeof(line) - at, "%s+0x%X %s %X to %X at %.2f s; ", p.name, off, FieldText(l.what),
                                        static_cast<unsigned>(static_cast<int64_t>(l.from)), static_cast<unsigned>(static_cast<int64_t>(l.to)), l.at);
            }
        }
        if (at) Log("effect:      %s", line);
    }
}

void ReportDraws(int number, uint32_t cut, float fps) {
    struct Row {
        const Presence* p;
        Around a;
        float score;
    };
    std::vector<Row> rows;
    int pipelines = 0;
    for (int i = 0; i < kPipelines; ++i) {
        const Presence& p = g_store->pipeline[i];
        if (!p.key.load(std::memory_order_acquire)) continue;
        ++pipelines;
        const Around a = Look(p, cut, fps);
        if (!a.only && !a.more) continue;
        const auto it = g_near.find(p.key.load(std::memory_order_relaxed));
        rows.push_back({&p, a, (a.only ? 0.0f : 1000.0f) + (it != g_near.end() ? std::min(it->second.off, 500.0f) : 500.0f)});
    }
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.score < b.score; });
    const uint64_t calls = g_calls.exchange(0), ticks = g_ticks.exchange(0);
    Log("effect: attack %d: %zu of %d pipelines drew only then, or more then; %.0f frames a second; watching costs the recording threads %.0f ns a call "
        "(%llu calls), %zu pipelines in the book, %u draws without a place",
        number, rows.size(), pipelines, fps, calls ? static_cast<double>(ticks) / static_cast<double>(calls) / g_qpcPerSec * 1e9 : 0.0,
        static_cast<unsigned long long>(calls), book::Pages(), g_full.load());
    int shown = 0;
    // The notes of these pipelines, gathered in one walk.
    const uint32_t end = g_ringAt.load(std::memory_order_acquire);
    std::unordered_map<uint64_t, std::vector<const DrawNote*>> notes;
    for (size_t i = 0; i < rows.size() && i < 28; ++i) notes[rows[i].p->key.load(std::memory_order_relaxed)];
    for (uint32_t i = 0; i < std::min<uint32_t>(end, kRing); ++i) {
        const DrawNote& n = g_store->ring[(end - 1 - i) % kRing];
        if (!n.frame || n.frame + static_cast<uint32_t>(kLookFrom * fps) < cut) continue;
        if (const auto it = notes.find(n.b.pso); it != notes.end()) it->second.push_back(&n);
    }
    for (const Row& r : rows) {
        if (++shown > 28) {
            Log("effect:   ... and %zu more", rows.size() - 28);
            break;
        }
        const uint64_t pso = r.p->key.load(std::memory_order_relaxed);
        book::Page g;
        char what[260] = "not in the book";
        if (book::Find(pso, &g)) {
            if (g.compute)
                std::snprintf(what, sizeof(what), "compute %016llX (%u B)", static_cast<unsigned long long>(g.vs), g.vsBytes);
            else
                std::snprintf(what, sizeof(what), "vs %016llX (%u B) ps %016llX (%u B), blend %s %s*x %s %s*y, depth %s%s, %u targets of format %u, input %u parts",
                              static_cast<unsigned long long>(g.vs), g.vsBytes, static_cast<unsigned long long>(g.ps), g.psBytes, g.blend ? "on" : "off", book::BlendText(g.src),
                              g.op == D3D12_BLEND_OP_ADD ? "+" : g.op == D3D12_BLEND_OP_REV_SUBTRACT ? "from" : "op", book::BlendText(g.dst), g.depth ? "tested" : "not tested",
                              g.depthWrite ? " and written" : "", g.targets, g.rtv, g.elements);
        }
        const auto it = g_near.find(pso);
        char place[96] = "no buffer looked at";
        if (it != g_near.end())
            std::snprintf(place, sizeof(place), "nearest to the %s wrist %.2f m (%s; %d of %d buffers in upload memory)", it->second.arm ? "right" : "left",
                          it->second.off < 1e8f ? it->second.off : -1.0f, it->second.where, it->second.upload, it->second.looks);
        Log("effect:   ~%d %s %+.3f s to %+.3f s, %d frames (%d gaps), %.1f draws a frame, %d at most, %.1f before: %s; %s", shown, r.a.only ? "ONLY" : "more", r.a.first / fps,
            r.a.last / fps, r.a.frames, r.a.gaps, r.a.during, r.a.most, r.a.before, what, place);
        // One draw of it, whole: the last one nearest to the cut.
        const DrawNote* best = nullptr;
        const std::vector<const DrawNote*>& mine = notes[pso];
        for (const DrawNote* n : mine)
            if (!best || std::abs(static_cast<int>(n->frame - cut)) < std::abs(static_cast<int>(best->frame - cut))) best = n;
        if (!best) continue;
        // Each buffer: 'U' still readable in upload memory now (the CPU built it), 'D' in the card's own; and of how many draws how many
        // different ones it had: one that is always the same can be used again.
        auto kept = [&](auto&& value) {
            std::vector<uint64_t> v;
            for (const DrawNote* n : mine) v.push_back(value(*n));
            std::sort(v.begin(), v.end());
            return static_cast<int>(std::unique(v.begin(), v.end()) - v.begin());
        };
        auto memory = [](uint64_t va) {
            uint8_t* cpu = nullptr;
            size_t avail = 0;
            return !va ? '-' : nsprobe::UploadCpu(va, &cpu, &avail) ? 'U' : 'D';
        };
        char roots[400] = "";
        for (int i = 0, c = 0; i < kRoots && c < 360; ++i)
            if (best->b.kind[i])
                c += std::snprintf(roots + c, sizeof(roots) - c, " %d%c%c/%d", i, best->b.kind[i], best->b.kind[i] == 't' ? ' ' : memory(best->b.root[i]),
                                   kept([i](const DrawNote& n) { return n.b.root[i]; }));
        uint32_t w = 0, h = 0;
        nsprobe::TargetSize(best->b.rt, &w, &h);
        Log("effect:      a draw at %+.3f s: '%c' %u from %u, %u times, topology %u; vb0 %c/%d %u B by %u, vb1 %c/%d %u B by %u, ib %c/%d; into %ux%u (%u targets, first %llX) %s depth; roots%s; root signature %llX; of %zu draws",
            static_cast<int>(best->frame - cut) / fps, best->what, best->count, best->first, best->instances, best->b.topology, memory(best->b.vb[0].va),
            kept([](const DrawNote& n) { return n.b.vb[0].va; }), best->b.vb[0].size, best->b.vb[0].stride, memory(best->b.vb[1].va),
            kept([](const DrawNote& n) { return n.b.vb[1].va; }), best->b.vb[1].size, best->b.vb[1].stride, memory(best->b.ib), kept([](const DrawNote& n) { return n.b.ib; }), w, h,
            best->b.targets, static_cast<unsigned long long>(nsprobe::TargetId(best->b.rt)), best->b.dsv ? "with" : "without", roots,
            static_cast<unsigned long long>(best->b.rootSig), mine.size());
        // What is drawn beside it in every frame: a place for a draw of ours in the same pass.
        auto beside = [](uint64_t other, char* to, size_t size) {
            if (!other) {
                std::snprintf(to, size, "nothing");
                return;
            }
            const Presence* o = PipelineOf(other);
            book::Page q;
            const bool known = book::Find(other, &q);
            std::snprintf(to, size, "vs %016llX ps %016llX (in %.0f %% of the frames, blend %s)", static_cast<unsigned long long>(known ? q.vs : 0),
                          static_cast<unsigned long long>(known ? q.ps : 0), o ? o->share.load(std::memory_order_relaxed) * 100 : 0.0f, known && q.blend ? "on" : "off");
        };
        char was[128], next[128];
        beside(best->before, was, sizeof(was));
        beside(best->after, next, sizeof(next));
        if (best->what != 'c') {
            char common[80] = "";
            for (int i = 0, c = 0; i < kRoots && c < 70; ++i)
                if (best->shared & (1u << i)) c += std::snprintf(common + c, sizeof(common) - c, " %d", i);
            Log("effect:      drawn before it into the same target: %s; the same root signature: %s; the same at roots:%s; after it: %s", was, best->sameSig ? "yes" : "no",
                common[0] ? common : " none", next);
        }
        for (int i = 0; i < g.elements && i < 8; i += 8) {
            char in[300] = "";
            for (int e = 0, c = 0; e < g.elements && e < 8; ++e)
                c += std::snprintf(in + c, sizeof(in) - c, " %s%u:%u@%u%s", g.element[e].name, g.element[e].index, g.element[e].format, g.element[e].offset,
                                   g.element[e].perInstance ? "i" : "");
            Log("effect:      its input:%s", in);
        }
    }
}

bool ReadWords(Words* w) {
    HANDLE f = CreateFileW((g_dir + kFile).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char b[2048];
    DWORD got = 0;
    const BOOL ok = ReadFile(f, b, sizeof(b), &got, nullptr);
    CloseHandle(f);
    if (!ok) return false;
    *w = ParseWords(std::string(b, got));
    return true;
}

void Main() {
    const exiting::ThreadScope scope("sword effect");
    double wordsAt = -1, cutAt = 0;
    uint32_t cutFrame = 0;
    int cutArm = 0, cutWeapon = 0;
    bool still = false;  // the draws' counts stand still until they are written
    AttackWatch watch[2];
    blade::WeaponReader reader;
    double fpsAt = 0;
    uint32_t fpsFrame = 0;
    float fps = 90;
    bool had = false;
    uint32_t last = 0;
    double busy = 0, busiest = 0;
    int looks = 0;
    float cutFps = 90;
    auto count = [](bool on) {
        if (on == g_probing.load(std::memory_order_relaxed)) return;
        const uint32_t frame = g_frame.load(std::memory_order_acquire);
        if (on) {
            if (!g_since.load(std::memory_order_relaxed)) g_warmUntil.store(frame + 200, std::memory_order_relaxed);
            g_since.store(frame, std::memory_order_relaxed);
        }
        g_probing.store(on, std::memory_order_release);
    };
    while (!exiting::Leaving()) {
        WaitForSingleObject(g_wake, 250);
        if (exiting::Quiet()) continue;  // the game is closing (or refused to: then it goes on)
        const double now = Seconds();
        if (now - wordsAt > 0.25) {
            wordsAt = now;
            Words w;
            const bool there = ReadWords(&w);
            if (!there) w = Words{};
            const bool armed = g_armed.load(std::memory_order_acquire);
            if (there && !had && !armed)
                Log("effect: %ls was not there when the game started: put it there and start the game again (the hooks go in at the start)", kFile);
            if (w.probe != g_words.probe || there != had)
                Log("effect: %s", w.probe && armed ? "the probe is ON, read-only: attack with the game's own sword, I write what came with it about 1.5 s after each cut"
                                  : there && armed ? "the probe is off" : "off");
            const bool memoryNow = armed && w.on && w.way == Way::Memory, memoryWas = g_words.on && g_words.way == Way::Memory;
            if (memoryNow != memoryWas || (w.on && !g_words.on)) {
                if (!memoryNow && memoryWas) LetAllGo("the words changed");
                if (memoryNow) {
                    Log("effect: ON, way memory: the first attack is for learning, the next ones' effects at the wrist are held at %.2f s of their life, %d ids and %d numbers from the file",
                        w.at, w.ids, w.keeps);
                    if (!bridge::Has(bridge::Feature::EffectRead)) Log("effect: ... but the game's effects cannot be read here: nothing will be held, our own sword stays");
                } else if (w.on && armed) {
                    Log("effect: on, but the way `draws` is not built yet: our own sword stays (`way memory` is there)");
                }
            }
            if (!w.unknown.empty() && w.unknown != g_words.unknown) Log("effect: the word '%s' in %ls is not known", w.unknown.c_str(), kFile);
            if (w.probe && !g_words.probe) g_reports = 0;
            had = there;
            g_words = w;
            const bool on = there && armed && (w.probe || w.on);
            g_wanted.store(on, std::memory_order_release);
            if (on && w.probe && !g_store) {
                // 25 MB, only with the word: made here, before any thread looks for it.
                g_store = static_cast<Store*>(VirtualAlloc(nullptr, sizeof(Store), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
            }
            count(on && w.probe && g_store && g_reports < kMostReports && !still);
        }
        const uint32_t frame = g_frame.load(std::memory_order_acquire);
        const bool memory = g_words.on && g_words.way == Way::Memory;
        if (!g_wanted.load(std::memory_order_relaxed) || frame == last || !(memory || (g_words.probe && g_reports < kMostReports))) continue;
        last = frame;
        if (now - fpsAt > 0.5) {
            if (fpsAt > 0 && frame > fpsFrame) fps = std::clamp(static_cast<float>((frame - fpsFrame) / (now - fpsAt)), 20.0f, kMostFps);
            fpsAt = now;
            fpsFrame = frame;
        }
        const bridge::Player player = bridge::Player::Find(Mine(), bridge::Table());
        if (!player.Valid()) {
            watch[0].Reset();
            watch[1].Reset();
            g_first = true;  // another place: what lives there is not new
            g_alive.clear();
            g_loose.clear();
            g_looseGone.clear();
            for (auto& k : g_tracks) k->gone = true;
            LetAllGo("the AC is not in play");
            continue;
        }
        ArmsAt arms;
        const bool haveArms = ArmsOf(frame, &arms);
        if (bridge::Has(bridge::Feature::EffectRead)) {
            LookAtLoose(now, g_first, haveArms ? &arms : nullptr);
            LookAtEffects(now, player.Address(), haveArms ? &arms : nullptr);
            HoldThem(now, player.Address(), g_words);
        }
        if (g_probing.load(std::memory_order_relaxed)) LookAtDraws(frame - 1, 24);
        blade::ArmWeapon weapon[blade::kArms];
        reader.Read(Mine(), bridge::Table(), player.Address(), weapon);
        for (int s = 0; s < 2; ++s) {
            const bool cut = watch[s].Step(weapon[s].read, weapon[s].melee, weapon[s].overheated, weapon[s].heat);
            if (!cut || cutFrame) continue;
            cutFrame = frame;
            cutAt = now;
            cutFps = fps;
            cutArm = s;
            cutWeapon = weapon[s].id;
        }
        const double spent = Seconds() - now;
        busy += spent;
        busiest = std::max(busiest, spent);
        ++looks;
        if (cutFrame && !still && now - cutAt > kWriteAfter) {
            still = true;
            g_probing.store(false, std::memory_order_release);  // the counts stand still until they are written
            continue;
        }
        if (still && (!AnyHeld() || now - cutAt > 8)) {  // writing takes long: not while something is held
            Learn(cutAt);
            still = false;
            if (!g_words.probe || !g_store) {
                cutFrame = 0;
                continue;
            }
            const int number = ++g_reports;
            Log("effect: attack %d: the %s arm's weapon %d cut, %.1f s ago; the forearms are %s; our look takes %.2f ms a frame, %.2f at most", number, cutArm ? "right" : "left",
                cutWeapon, now - cutAt, haveArms ? "known" : "NOT known (`arms on` in rubiconvr_vrik.txt)", looks ? busy / looks * 1000 : 0.0, busiest * 1000);
            ReportEffects(number, cutAt);
            ReportLoose(cutAt);
            ReportDraws(number, cutFrame, cutFps);
            if (number == kMostReports) Log("effect: %d attacks are written: the probe rests until its word is taken out and put in again", kMostReports);
            cutFrame = 0;
            busy = busiest = 0;
            looks = 0;
            g_near.clear();
            count(g_reports < kMostReports);
        }
    }
}

}  // namespace

bool Wanted() { return g_wanted.load(std::memory_order_relaxed); }
bool Shows() { return g_shows.load(std::memory_order_acquire); }

void Start() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_dir = path;
    if (const size_t slash = g_dir.find_last_of(L"\\/"); slash != std::wstring::npos) g_dir.resize(slash + 1);
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpcPerSec = static_cast<double>(f.QuadPart);
    Words w;
    const bool there = ReadWords(&w);
    if (there) {
        g_armed.store(true, std::memory_order_release);
        book::SetWanted(true);
        lm::SetWatchEvent(&OnEvent);
    }
    g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_wake) return;
    std::thread([] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        Main();
    }).detach();
}

void OnPresent() {
    if (!g_wanted.load(std::memory_order_relaxed)) return;
    g_frame.fetch_add(1, std::memory_order_acq_rel);
    SetEvent(g_wake);
}

void AfterArms(const blade::ArmsNow& a) {
    if (!g_wanted.load(std::memory_order_relaxed)) return;
    ArmsAt n;
    n.frame = g_frame.load(std::memory_order_acquire);
    n.player = a.player;
    for (int s = 0; s < 2; ++s) {
        if (!a.placed || !a.pose) break;
        const int fore = a.foreBone[s], hand = a.handBone[s];
        if (fore < 0 || hand < 0 || fore >= a.pose->bones || hand >= a.pose->bones) continue;
        n.arm[s].there = true;
        n.arm[s].elbow = a.pos + vrik::Rot(a.turn, a.pose->solved[fore].t);
        n.arm[s].wrist = a.pos + vrik::Rot(a.turn, a.pose->solved[hand].t);
    }
    AcquireSRWLockExclusive(&g_armsLock);
    g_arms[g_armsN++ % 8] = n;
    ReleaseSRWLockExclusive(&g_armsLock);
}

}  // namespace rv::effect
