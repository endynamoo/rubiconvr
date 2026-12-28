// The enemies' draws: see wreck/EnemyMesh.h and docs/WRECK.md. Written for this mod.
//
// Threads:
// - The game's recording threads run OnEvent (render/ListMirror.h): what each list has bound, and of a few draws a frame a note in a ring. No
//   lock but at a list's first draw into a target, no allocation, no log. While no enemy is near it returns at once.
// - The game's submitting thread runs OnEcl: of the noted draws in the lists it submits, the first bytes of the constants they read are taken
//   out of upload memory. By then the game has written them, and it has not built over them yet.
// - Our own thread, once a frame: who is where, whose the matrices are, the stories, the log.
#include "wreck/EnemyMesh.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "bridge/Bridge.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "common/Switches.h"
#include "nstereo/BoundPlaces.h"
#include "platform/RealDevice.h"
#include "wreck/DrawsHeard.h"
#include "wreck/EnemyStudy.h"
#include "wreck/PieceSwap.h"
#include "wreck/PiecesKept.h"
#include "wreck/WreckPass.h"

namespace rv::wreck {
namespace {

// ---- The recording threads ------------------------------------------------------------------------------------------------

void NoteDraw(ListState* l, const lm::IconArgs& a, const DrawId& id, uint64_t key, int at, bool shown);

// True: the draw is left out of the game's list; what is there instead is recorded already.
bool Drew(ListState* l, const lm::IconArgs& a) {
    const Bound& b = l->b;
    // (Sparks, smoke and trails are strips, from another place in memory each frame: no part of anybody, and they filled the table of a mission.)
    if (!b.ib || b.topology != D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST) return false;
    const DrawId id{b.ib, static_cast<uint32_t>(a.a), static_cast<uint32_t>(a.c), static_cast<int32_t>(static_cast<int64_t>(a.d))};
    const uint64_t key = MeshKey(id);
    const int at = SiteOf(Mix(key ^ b.rootSig ^ (b.pso << 1)));
    if (at < 0) {
        g_full.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    const Scene* scene = g_scene.load(std::memory_order_acquire);
    const bool shown = scene && scene->Has(key);
    if (shown && Swap(l, a, key, at, *scene)) {
        // Told at the submit, it may be anybody's with that mesh: the living go on being looked at, or the next of them to die has no pose (run101).
        if (g_atSubmit.load(std::memory_order_relaxed)) NoteDraw(l, a, id, key, at, shown);
        return true;
    }
    NoteDraw(l, a, id, key, at, shown);
    return false;
}

// `shown`: a mesh of an enemy in pieces: a pass of it that is not known yet is looked at in any case.
void NoteDraw(ListState* l, const lm::IconArgs& a, const DrawId& id, uint64_t key, int at, bool shown) {
    const Bound& b = l->b;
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
            if ((b.pass != Pass::View || !b.targets) && !shown && !KeyHot(key, frame)) return s.due.store(frame + 20, std::memory_order_relaxed);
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

bool Note(void* list, int kind, const lm::IconArgs& a) {
    ListState* l = ListOf(list, kind == lm::kWreckReset);
    if (!l) return false;
    const uint32_t epoch = g_epoch.load(std::memory_order_relaxed);
    if (kind == lm::kWreckReset) {
        l->b = Bound{};
        l->b.pso = a.a;
        l->last = l->swap = 0;
        l->epoch = epoch;
        return false;
    }
    if (l->epoch != epoch) return false;  // it began before we listened: what it has bound is not known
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
        case lm::kWreckPredication: b.predicated = a.a != 0; break;
        case lm::kWreckDrawIndexed: return Drew(l, a);
        default: break;
    }
    return false;
}

bool OnEvent(void* list, int kind, const lm::IconArgs& a) {
    if (!g_listen.load(std::memory_order_acquire)) return false;
    if (++t_sample < 1021) return Note(list, kind, a);
    t_sample = 0;  // what it costs, by every 1021st call, on the processor's own clock (as render/ListMirror.cpp)
    const uint64_t t0 = __rdtsc();
    const bool out = Note(list, kind, a);
    g_callTicks.fetch_add((__rdtsc() - t0) * 1021, std::memory_order_relaxed);
    g_calls.fetch_add(1021, std::memory_order_relaxed);
    return out;
}

// ---- The submitting threads --------------------------------------------------------------------------------------------------

// One buffer of a draw into the take. False: no room.
bool Grab(Haul& t, uint16_t place, uint64_t va, uint32_t bytes, uint32_t most) {
    if (t.blobs >= Haul::kBlobs) return false;
    for (int i = t.blobs - 1, k = 0; i >= 0 && k < 24; --i, ++k)  // another mesh of the same body reads the same
        if (t.b[i].va == va && t.b[i].got >= ((bytes ? std::min(bytes, most) : most) & ~15u)) {
            t.b[t.blobs] = t.b[i];
            t.b[t.blobs++].place = place;
            return true;
        }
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

void GrabDraw(Haul& t, const Rec& r) {
    if (t.seen >= Haul::kSeen) return void(g_lost.fetch_add(1, std::memory_order_relaxed));
    Seen& s = t.s[t.seen];
    // The frame it is submitted in: what is submitted between two Presents is one frame of the game's, whenever it was recorded.
    s.frame = g_frame.load(std::memory_order_relaxed);
    const uint32_t beat = s.frame & 15;
    s.all = r.hot && (beat == 1 || beat == 2 || g_dyingSince.load(std::memory_order_relaxed) + 1 < s.frame);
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
        s.whole = s.all && site.main.load(std::memory_order_relaxed) && (beat == 1 || g_dyingSince.load(std::memory_order_relaxed) < s.frame);
        const uint32_t rows = s.whole ? RowsOf(r.key) : 0;
        const uint32_t wholeBytes = rows ? (rows * 48 + 15) & ~15u : kWholeBytes;
        for (int i = 0; i < 3 && room; ++i) {
            const uint16_t place = static_cast<uint16_t>(places >> i * 16);
            uint64_t va = 0;
            uint32_t bytes = 0;
            if (place && BufferAt(s.b, place, &va, &bytes)) room = Grab(t, place, va, bytes, i ? kOneBytes : s.whole ? wholeBytes : kFewBytes);
        }
    } else {
        s.whole = false;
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
        site.due.store(s.frame + 2, std::memory_order_relaxed);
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

// ---- Our thread: the copies --------------------------------------------------------------------------------------------------------

void ReadOne(Study& study, MeshStory* m, int kind, int number) {
    m->copied = Copied::Failed;
    auto failed = [&] {
        Kept& k = Keep();
        std::lock_guard lock(k.mutex);
        k.failed[m->key] = m->id.count / 3;
    };
    const MeshCopy::Want& w = g_copy->Wanted();
    book::Page page;
    InputElement e[16];
    VertexForm form;
    if (!book::Find(m->b.pso, &page) || !FormOf(e, Study::Elements(page, e), &form)) return failed();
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
    std::vector<uint32_t> places;
    const int64_t t0 = Ticks();
    if (!Decode(b, form, &part, &f, &places)) {
        failed();
        const uint32_t* raw = reinterpret_cast<const uint32_t*>(b.vertex[0]);
        Log("wreck: COPIED %d.%d, but it does not decode (%u indices, base %d; the first vertex' words: %08X %08X %08X %08X)", kind, number, b.count, b.base, raw ? raw[0] : 0, raw ? raw[1] : 0, raw ? raw[2] : 0,
            raw ? raw[3] : 0);
        return;
    }
    const double ms = static_cast<double>(Ticks() - t0) / g_ticksPerMs;
    m->copied = Copied::Yes;
    SetRows(m->key, static_cast<uint32_t>(std::max(f.mostJoint, 0)) + 1);
    if (study.words.pieces) {
        auto c = std::make_shared<CachedMesh>();
        c->key = m->key;
        c->b = m->b;
        c->form = form;
        c->facts = f;
        c->part = part;
        c->culled = page.cull != D3D12_CULL_MODE_NONE;
        const int n = Study::Elements(page, e);
        for (int i = 0; i < n; ++i) {
            e[i].name = "";
            c->layout.push_back(e[i]);
        }
        for (int i = 0; i < kSlots; ++i)
            if (b.vertex[i] && b.stride[i]) {
                const size_t from = static_cast<size_t>(f.least) * b.stride[i], to = std::min<size_t>(b.vertexBytes[i], (static_cast<size_t>(f.most) + 1) * b.stride[i]);
                c->raw[i].assign(static_cast<size_t>(f.most - f.least + 1) * b.stride[i], 0);
                if (from < to) std::memcpy(c->raw[i].data(), b.vertex[i] + from, to - from);
            }
        for (uint32_t& x : places) x -= f.least;
        c->number = std::move(places);
        Kept& k = Keep();
        std::lock_guard lock(k.mutex);
        size_t n16 = c->part.bind.size() * (sizeof(V3) + 24) + c->part.index.size() * 4 + c->number.size() * 4;
        for (const auto& r : c->raw) n16 += r.size();
        if ((k.bytes += n16) > kMostKept) {  // a long mission with many kinds: from the beginning, those near first
            k.mesh.clear();
            k.bytes = n16;
            study.CopyAgain();
            m->copied = Copied::Yes;
        }
        k.mesh[m->key] = std::move(c);
    }
    if (!study.words.copy || m->palette.empty()) return;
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

// All the meshes of a model lie in the same few buffers, and those are what was copied: so all of them are read out of it, not only the one that was
// asked for. (One by one, a mech of 36 parts took 36 copies one after another, and seven of twenty-four enemies at the dam died before that, run103.)
// Some milliseconds at a time: this thread must not miss a death. True: that was the last.
bool ReadCopy(Study& study) {
    static uint32_t turn = 0;
    static std::vector<uint64_t> done;
    if (turn != g_copy->Turn()) turn = g_copy->Turn(), done.clear();
    const MeshCopy::Want& w = g_copy->Wanted();
    const int64_t t0 = Ticks();
    auto inIt = [&](const MeshStory& m) {
        if (!(MeshCopy::Buffer{m.b.ib, m.b.ibBytes} == w.part[0])) return false;
        book::Page page;
        InputElement e[16];
        VertexForm form;
        const int n = book::Find(m.b.pso, &page) ? Study::Elements(page, e) : 0;
        if (!n || !FormOf(e, n, &form)) return false;
        for (int i = 0; i < n; ++i)
            if (!e[i].perInstance && (e[i].slot >= kSlots || !w.part[1 + e[i].slot].va ||
                                      !(MeshCopy::Buffer{m.b.vb[e[i].slot].BufferLocation, m.b.vb[e[i].slot].SizeInBytes} == w.part[1 + e[i].slot])))
                return false;
        return true;
    };
    for (;;) {
        int kind = 0, number = 0;
        MeshStory* m = study.Find(w.key, &kind, &number);
        if (!m) m = study.NextIn(done, inIt, &kind, &number);
        if (!m) return true;
        done.push_back(m->key);
        ReadOne(study, m, kind, number);
        if (static_cast<double>(Ticks() - t0) / g_ticksPerMs > 6) return false;
    }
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
            const bool found = book::Find(m->b.pso, &page);
            const int elements = found ? Study::Elements(page, e) : 0;
            bool readable = found && FormOf(e, elements, &form);
            for (int i = 0; i < elements; ++i) {  // every buffer the vertices come from: the pieces need all of it
                if (e[i].perInstance) continue;
                if (e[i].slot >= kSlots) readable = false;
                else w.part[1 + e[i].slot] = {m->b.vb[e[i].slot].BufferLocation, m->b.vb[e[i].slot].SizeInBytes};
            }
            const char* why = "its vertices cannot be read";
            ID3D12Device* device = nullptr;
            if (readable && SUCCEEDED(realdevice::Of(q, &device)) && device && g_copy->Prepare(device, w, &why)) {
                m->copied = Copied::Asked;
                readyAt = frame;
            } else {
                m->copied = Copied::Failed;
                {
                    Kept& k = Keep();
                    std::lock_guard lock(k.mutex);
                    k.failed[m->key] = m->id.count / 3;
                }
                Log("wreck: %d.%d is not copied: %s", kind, number, why);
            }
            if (device) device->Release();
            return;
        }
        case MeshCopy::State::Ready:
            if (frame - readyAt > 20 && g_copy->GiveUp()) {  // it is not drawn any more: another time, and the next one's turn. No try of its own: nothing failed
                int kind = 0, number = 0;
                if (MeshStory* m = study.Find(g_copy->Wanted().key, &kind, &number)) m->copied = Copied::No, --m->tries;
            }
            return;
        case MeshCopy::State::Flying: {
            const int landed = g_copy->Landed();
            if (landed < 0) broken = true;
            if (landed <= 0) return;
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            const bool all = ReadCopy(study);
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
            if (all) g_copy->Done();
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

// The pieces that nobody moves any more, whose enemy is gone, and what lists may no longer name; and which way the draws are told.
void Upkeep(Study& study, uint64_t now, const std::vector<Person>& people) {
    Kept& k = Keep();
    std::lock_guard lock(k.mutex);
    const size_t had = k.live.size();
    std::erase_if(k.live, [&](const std::shared_ptr<Live>& l) {
        const bool late = !l->hidden.load(std::memory_order_relaxed) && Since(now, l->movedMs.load(std::memory_order_relaxed)) > 3000;
        const bool gone = l->hidden.load(std::memory_order_relaxed) && Since(now, l->movedMs.load(std::memory_order_relaxed)) > 120000;
        if (late) Log("wreck: nobody moves the pieces of %08X any more: its draws are the game's again", static_cast<unsigned>(l->handle));
        // It lives: brought back by the game under the same handle, with nobody having told us. Kept hidden, the pilot fought someone unseen (run101).
        const auto who = std::find_if(people.begin(), people.end(), [&](const Person& p) { return p.c.handle == l->handle && !p.goneMs; });
        const bool lives = who != people.end() && !who->c.dead;
        l->dead |= who != people.end() && who->c.dead;
        l->lives = lives && l->dead ? l->lives + 1 : 0;
        const bool back = l->lives >= kLivesFor && Since(now, l->shownMs) > 1000;
        if (back) Log("wreck: enemy %08X lives again: its draws are the game's", static_cast<unsigned>(l->handle));
        return late || gone || back;
    });
    if (k.live.size() != had) Publish(k);
    ThrowAway(k);
    const int told = study.AtSubmit();
    const int way = study.words.way ? study.words.way : told;
    static int was = 0;
    // Once some of the bones came later than their draws, it stays with the way that is right in either case: the other is only cheaper.
    if (!way || way == was || (was == 2 && !study.words.way)) return;
    was = way;
    g_atSubmit.store(way == 2, std::memory_order_release);
    Log("wreck: an enemy's draws are told from others' %s", way == 2 ? "at the submit" : "as they are recorded");
}

void Listen(bool on) {
    if (on == g_listen.load(std::memory_order_relaxed)) return;
    if (on) g_epoch.fetch_add(1, std::memory_order_acq_rel);  // what the lists have bound so far is not known
    g_listen.store(on, std::memory_order_release);
}

std::atomic<void (*)(bool)> g_keeper{nullptr};

void Main() {
    const exiting::ThreadScope scope("enemy draws");
    auto study = std::make_unique<Study>();
    std::vector<Person> people;
    std::string text;
    bool had = false;
    uint64_t filed = 0, looked = 0, costed = GetTickCount64(), nobody = 0;
    double workMs = 0, workMost = 0;
    uint64_t jobs = 0;
    PieceCosts had_;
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
                g_keeping.store(w.pieces, std::memory_order_release);
                if (!w.pieces) ForgetKept();
                Log("wreck: %s%s%s%s%s", !w.probe ? (w.pieces ? "the probe is off" : "off") : w.copy ? "the probe is ON, and copies each kind's meshes out once" : "the probe is ON, read-only",
                    w.pieces ? "; the enemies near are kept ready to come apart" : "", w.unknown.empty() ? "" : "; not understood: ", w.unknown.c_str(), w.Any() ? "" : " (nothing is listened to)");
            }
        }
        if (const auto keep = g_keeper.load(std::memory_order_acquire)) keep(study->words.pieces);
        if (!study->words.Any()) {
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
            if (study->Watched() || study->Dying() || g_scene.load(std::memory_order_relaxed)) nobody = now;
            // The gate: an enemy near or just dead, and two seconds more.
            Listen(!people.empty() && now - nobody < 2000);
        }
        if (!study->Dying()) g_dyingSince.store(kNever, std::memory_order_relaxed);
        else if (g_dyingSince.load(std::memory_order_relaxed) == kNever) g_dyingSince.store(g_frame.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        if (g_jobBusy.load(std::memory_order_acquire)) {
            study->Job(*g_job, now);
            g_job->Clear();
            g_jobBusy.store(false, std::memory_order_release);
            ++jobs;
        }
        study->Tell(now);
        StepCopy(*study, g_frame.load(std::memory_order_relaxed), study->words.copy || study->words.pieces);
        if (study->words.pieces) Upkeep(*study, now, people);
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
            if (const PieceCosts c = CostsSoFar(); frames > 60 && c.draws != had_.draws) {
                const double f = static_cast<double>(frames);
                Log("wreck: the pieces, a frame: %.1f of the game's draws are ours, %.3f ms as they are recorded, %.3f ms at the submits (%.0f rows), %.3f ms at Present; in all %llu left out of a pass, %llu not known yet, "
                    "%llu without room",
                    static_cast<double>(c.draws - had_.draws) / f, (c.recordMs - had_.recordMs) / f, (c.submitMs - had_.submitMs) / f, static_cast<double>(c.rows - had_.rows) / f, (c.presentMs - had_.presentMs) / f,
                    static_cast<unsigned long long>(c.leftOut), static_cast<unsigned long long>(c.unknown), static_cast<unsigned long long>(c.noRoom));
                had_ = c;
            }
            if (frames > 60 && study->words.probe) {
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
                    s.due = s.hotUntil = s.born = s.drawn = s.looking = 0;
                    s.main = false;
                    s.notNow = 0;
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
void SetKeeper(void (*keep)(bool)) { g_keeper.store(keep, std::memory_order_release); }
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
    g_beat = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_wake || !g_beat) return;
    g_store = new Store;    // never freed: the game's threads may be in it at the end
    g_copy = new MeshCopy;
    g_take = &g_store->take[0];
    g_job = &g_store->take[1];
    book::SetWanted(true);
    lm::SetWreckEvent(&OnEvent);
    g_armed.store(true, std::memory_order_release);
    Log("wreck: %ls is there: the enemies' draws can be looked at (needs native stereo's hooks: rubiconvr_native.txt)", kFile);
    std::thread([] {
        Main();  // at the usual priority: it sleeps nearly always, but set aside for a second it would miss a death (decoding a mesh is below it)
    }).detach();
}

void OnPresent() {
    if (!Armed()) return;
    const uint32_t frame = g_frame.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (g_scene.load(std::memory_order_relaxed)) SetEvent(g_beat);
    if (g_listen.load(std::memory_order_relaxed)) {
        MakeRows(frame);
        g_frames.fetch_add(1, std::memory_order_relaxed);
        g_census.store(g_dyingSince.load(std::memory_order_relaxed) <= frame || (frame & 15) < 3, std::memory_order_relaxed);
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
    bool any = false, copy = false, swaps = false;
    const uint32_t turn = g_copy->Turn();
    const bool ready = g_copy->Now() == MeshCopy::State::Ready;
    for (unsigned i = 0; i < n; ++i) {
        ListState* l = lists[i] ? ListOf(lists[i], false) : nullptr;
        if (!l || l->epoch != epoch || (!l->last && !l->swap)) continue;
        swaps |= l->swap != 0;
        if (!l->last) continue;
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
    if (any) ReleaseSRWLockExclusive(&g_takeLock);
    if (swaps) {
        const Timed timed{g_writeTicks};
        AcquireSRWLockExclusive(&g_swapLock);
        const uint32_t frame = g_frame.load(std::memory_order_relaxed);
        for (unsigned i = 0; i < n; ++i)
            if (ListState* l = lists[i] ? ListOf(lists[i], false) : nullptr; l && l->epoch == epoch && l->swap) WriteSwaps(l, lists[i], frame);
        ReleaseSRWLockExclusive(&g_swapLock);
        _mm_sfence();  // upload memory is written past the caches: out before the card is told
    }
    // Our fence: what was asked for before is done with once the card gets here.
    if (const uint64_t asked = g_doneAsked.load(std::memory_order_acquire); g_doneFence && queue == g_queue.load(std::memory_order_relaxed) && g_doneSignalled.load(std::memory_order_relaxed) < asked) {
        uint64_t was = g_doneSignalled.load(std::memory_order_relaxed);
        if (was < asked && g_doneSignalled.compare_exchange_strong(was, asked, std::memory_order_acq_rel) && signal) signal(queue, g_doneFence, asked);
    }
    if (!any) return;
    if (!g_queue.load(std::memory_order_relaxed) && queue) {
        queue->AddRef();
        ID3D12CommandQueue* none = nullptr;
        g_submit.store(submit, std::memory_order_relaxed);
        g_signal.store(signal, std::memory_order_relaxed);
        if (!g_queue.compare_exchange_strong(none, queue, std::memory_order_acq_rel)) queue->Release();
    }
    // In front of the lists that draw it: until they are done the game keeps the buffers.
    if (copy && queue == g_queue.load(std::memory_order_relaxed)) g_copy->Submit(queue, turn, submit, signal);
    const uint64_t took = static_cast<uint64_t>(Ticks() - t0);
    g_eclTicks.fetch_add(took, std::memory_order_relaxed);
    Raise(g_eclMost, took);
}

// ---- For the rest of the feature, on threads of ours ---------------------------------------------------------------------------------

bool Take(uint64_t handle, Body* out, TakeSay* say, bool hurry) {
    TakeSay none;
    TakeSay& r = say ? *say : none;
    r = TakeSay{};
    *out = Body{};
    auto no = [&](const char* why) {
        r.why = why;
        return false;
    };
    if (!Armed() || !g_keeping.load(std::memory_order_acquire)) return no("the word `pieces` is not in rubiconvr_wreck.txt, or was not there at the start");
    Kept& k = Keep();
    auto t = std::make_shared<Taken>();
    {
        std::lock_guard lock(k.mutex);
        const auto p = k.pose.find(handle);
        if (p == k.pose.end()) return no("it was not seen whole yet");
        t->pose = p->second;
        uint64_t lost = 0, unread = 0, all = 0;
        for (size_t i = 0; i < t->pose->item.size(); ++i) {
            const uint64_t key = t->pose->item[i].key;
            if (const auto m = k.mesh.find(key); m != k.mesh.end()) {
                t->item.push_back(static_cast<int>(i));
                t->mesh.push_back(m->second);
                all += m->second->facts.triangles;
            } else if (const auto f = k.failed.find(key); f != k.failed.end()) {
                t->missing.push_back(key);
                lost += f->second, all += f->second;
            } else {
                const uint64_t n = std::max(t->pose->item[i].triangles, 1u);
                t->missing.push_back(key);
                unread += n, all += n;
            }
        }
        // It died before all of it was read: what is there comes apart, a small rest is gone in the blast. While it lives there is time.
        if (unread && (!hurry || t->mesh.empty() || unread * 4 > all)) return no("its meshes are not all read yet");
        if (t->mesh.empty() || lost * 8 > all) return no("a part of it that matters cannot be read");
    }
    const V3 origin = t->origin = t->pose->feet;
    out->handle = handle;
    out->origin = origin;
    out->parts.resize(t->mesh.size());
    for (size_t i = 0; i < t->mesh.size(); ++i) {
        out->parts[i] = t->mesh[i]->part;
        out->parts[i].palette = t->pose->item[static_cast<size_t>(t->item[i])].rows;
        for (M34& m : out->parts[i].palette) m.m[0][3] -= origin.x, m.m[1][3] -= origin.y, m.m[2][3] -= origin.z;
        r.triangles += t->mesh[i]->facts.triangles;
    }
    r.meshes = static_cast<int>(t->mesh.size());
    r.missing = static_cast<int>(t->missing.size());
    r.poseMs = t->pose->ms;
    r.filled = t->pose->filled;
    std::lock_guard lock(k.mutex);
    if (k.taken.size() > 16) k.taken.clear();
    k.taken[handle] = std::move(t);
    return true;
}

namespace {
void Normal(V3 n, int8_t out[4]) {
    const float l = VLen(n), s = l > 1e-12f ? 127 / l : 0;
    out[0] = static_cast<int8_t>(std::lrint(n.x * s)), out[1] = static_cast<int8_t>(std::lrint(n.y * s)), out[2] = static_cast<int8_t>(std::lrint(n.z * s)), out[3] = 0;
}
void Paint(const Taken& t, const Broken& broken, std::vector<PaintVertex>* v, std::vector<uint32_t>* index, WreckShot* shot) {
    std::vector<V3> at, normal;
    std::vector<uint32_t> is;
    for (size_t i = 0; i < t.mesh.size(); ++i) {
        const Part& p = t.mesh[i]->part;
        const PartPieces& q = broken.parts[i];
        const std::vector<M34>& rows = t.pose->item[static_cast<size_t>(t.item[i])].rows;
        at.assign(p.bind.size() + q.added.size(), {});
        normal.assign(at.size(), {});
        for (size_t k = 0; k < p.bind.size(); ++k) {
            V3 o;
            for (int j = 0; j < 4; ++j)
                if (p.weight[k][j] > 0 && p.joint[k][j] < rows.size()) o = VAdd(o, VMul(VApply(rows[p.joint[k][j]], p.bind[k]), p.weight[k][j]));
            at[k] = VSub(o, t.origin);
        }
        for (size_t k = 0; k < q.added.size(); ++k) at[p.bind.size() + k] = VAdd(at[q.added[k].a], VMul(VSub(at[q.added[k].b], at[q.added[k].a]), q.added[k].t));
        for (const auto& list : q.index)
            for (size_t k = 0; k + 2 < list.size(); k += 3) {
                const V3 a = VSub(at[list[k + 1]], at[list[k]]), b = VSub(at[list[k + 2]], at[list[k]]);
                const V3 n{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
                for (int j = 0; j < 3; ++j) normal[list[k + static_cast<size_t>(j)]] = VAdd(normal[list[k + static_cast<size_t>(j)]], n);
            }
        for (size_t piece = 0; piece < q.index.size(); ++piece) {
            is.assign(at.size(), ~0u);
            for (const uint32_t x : q.index[piece]) {
                if (is[x] == ~0u) {
                    is[x] = static_cast<uint32_t>(v->size());
                    PaintVertex w{{at[x].x, at[x].y, at[x].z}, {}, 0, static_cast<uint32_t>(piece)};
                    Normal(normal[x], w.normal);
                    v->push_back(w);
                }
                index->push_back(is[x]);
            }
        }
    }
    shot->bodyCount = static_cast<uint32_t>(index->size());
    for (const Cap& c : broken.caps) {
        const auto first = static_cast<uint32_t>(v->size());
        if (c.piece < 0 || c.piece >= static_cast<int>(broken.pieces.size()) || std::any_of(c.index.begin(), c.index.end(), [&](uint32_t x) { return x >= c.at.size(); })) continue;
        for (size_t k = 0; k < c.at.size(); ++k) {
            PaintVertex w{{c.at[k].x, c.at[k].y, c.at[k].z}, {}, k < c.edge.size() ? c.edge[k] : 0, static_cast<uint32_t>(c.piece) | (c.wound ? kWound : 0)};
            Normal(c.normal, w.normal);
            v->push_back(w);
        }
        for (const uint32_t x : c.index) index->push_back(first + x);
    }
    shot->capCount = static_cast<uint32_t>(index->size()) - shot->bodyCount;
}
}  // namespace

bool Show(const Broken& broken, const char** why) {
    const char* none = "";
    const char*& say = why ? *why : none;
    say = "";
    auto no = [&](const char* w) {
        say = w;
        return false;
    };
    ID3D12CommandQueue* queue = g_queue.load(std::memory_order_acquire);
    if (!Armed() || !g_keeping.load(std::memory_order_acquire) || !queue) return no("not listening");
    Kept& k = Keep();
    std::shared_ptr<const Taken> t;
    {
        std::lock_guard lock(k.mutex);
        const auto i = k.taken.find(broken.handle);
        if (i == k.taken.end()) return no("its body was not taken");
        t = i->second;
        if (std::count_if(k.live.begin(), k.live.end(), [](const auto& l) { return !l->hidden.load(std::memory_order_relaxed); }) >= WreckPass::kMostShots) return no("as many as can be shown are in pieces already");
        for (const auto& l : k.live)
            if (l->handle == broken.handle && Since(GetTickCount64(), l->shownMs) < 1000) return no("it is in pieces already");
    }
    if (broken.parts.size() != t->mesh.size() || broken.pieces.empty() || broken.pieces.size() > 256) return no("it was not cut from that body");

    auto live = std::make_shared<Live>();
    live->handle = broken.handle;
    live->origin = t->origin;
    live->pieces = static_cast<int>(broken.pieces.size());
    std::vector<uint8_t> bytes;
    // Meshes that read one palette share its rows.
    std::vector<int> groupOf(t->mesh.size(), -1);
    for (size_t i = 0; i < t->mesh.size(); ++i) {
        if (groupOf[i] >= 0) continue;
        const PoseItem& pose = t->pose->item[static_cast<size_t>(t->item[i])];
        std::vector<size_t> member;
        bool culled = false;
        std::vector<PieceSource> source;
        std::vector<M34> rows;
        for (size_t j = i; j < t->mesh.size(); ++j) {
            const PoseItem& other = t->pose->item[static_cast<size_t>(t->item[j])];
            if (other.va != pose.va) continue;
            const CachedMesh& c = *t->mesh[j];
            if (broken.parts[j].index.size() > broken.pieces.size()) return no("it was not cut from that body");
            PieceSource s;
            s.part = &c.part;
            s.pieces = &broken.parts[j];
            s.form = c.form;
            s.layout = c.layout.data();
            s.elements = static_cast<int>(c.layout.size());
            for (int slot = 0; slot < kSlots; ++slot)
                if (!c.raw[slot].empty()) s.raw[slot] = c.raw[slot].data(), s.stride[slot] = c.b.vb[slot].StrideInBytes;
            s.number = c.number.data();
            source.push_back(s);
            member.push_back(j);
            culled |= c.culled;
            groupOf[j] = static_cast<int>(live->group.size());
            if (other.rows.size() > rows.size()) rows = other.rows;
        }
        for (M34& m : rows) m.m[0][3] -= t->origin.x, m.m[1][3] -= t->origin.y, m.m[2][3] -= t->origin.z;
        auto g = std::make_unique<Group>();
        std::vector<PieceMesh> made;
        PieceSay said;
        PieceBuilder builder;
        if (!builder.Build(source, rows, live->pieces, static_cast<int>(pose.room), &g->row, &made, &said, culled)) return no(said.why);
        for (size_t r = 0; r < g->row.size(); ++r)
            if (g->row[r].used) g->rows = static_cast<int>(r) + 1;
        g->frozen.resize(static_cast<size_t>(g->rows));
        for (int r = 0; r < g->rows; ++r)
            if (g->row[static_cast<size_t>(r)].used) g->frozen[static_cast<size_t>(r)] = rows[g->row[static_cast<size_t>(r)].joint];
        g->now.assign(static_cast<size_t>(g->rows) * 12, 0);
        g->before = g->now;
        g->Put(VPlace(pose.rows[0]));
        g->fromFeet = VSub(VPlace(pose.rows[0]), t->pose->feet);
        for (size_t x = 0; x < member.size(); ++x) {
            const CachedMesh& c = *t->mesh[member[x]];
            const PieceMesh& mesh = made[x];
            SwapMesh m;
            m.key = c.key;
            m.live = live.get();
            m.group = static_cast<int>(live->group.size());
            m.there = true;
            m.targets = std::max<uint8_t>(c.b.targets, 1);
            m.count = static_cast<uint32_t>(mesh.index.size());
            auto add = [&](const void* from, size_t n) {
                const size_t at = bytes.size();
                bytes.resize((at + n + 15) & ~size_t{15});
                std::memcpy(bytes.data() + at, from, n);
                return at;  // an address once the buffer is there
            };
            for (int slot = 0; slot < kSlots && m.count; ++slot) {
                if (c.raw[slot].empty()) continue;
                m.game[slot] = c.b.vb[slot];
                m.ours[slot] = {add(mesh.vertex[slot].data(), mesh.vertex[slot].size()), static_cast<UINT>(mesh.vertex[slot].size()), c.b.vb[slot].StrideInBytes};
            }
            if (m.count && mesh.vertices < 0xFFFF) {
                std::vector<uint16_t> narrow(mesh.index.size());
                for (size_t x16 = 0; x16 < narrow.size(); ++x16) narrow[x16] = static_cast<uint16_t>(mesh.index[x16]);
                m.ib = {add(narrow.data(), narrow.size() * 2), static_cast<UINT>(narrow.size() * 2), DXGI_FORMAT_R16_UINT};
            } else if (m.count) {
                m.ib = {add(mesh.index.data(), mesh.index.size() * 4), static_cast<UINT>(mesh.index.size() * 4), DXGI_FORMAT_R32_UINT};
            }
            live->mesh.push_back(m);
        }
        live->group.push_back(std::move(g));
    }
    for (const uint64_t key : t->missing) {  // it vanishes with the whole: told by where the body's first bones are
        SwapMesh m;
        m.key = key;
        m.live = live.get();
        live->mesh.push_back(m);
    }

    if (live->mesh.size() > 96) return no("it has too many meshes");  // (four of them must fit into Scene's table)
    // For our own painter: the pieces as they stood at the death, and the faces of the cuts.
    std::vector<PaintVertex> paint;
    std::vector<uint32_t> painted;
    Paint(*t, broken, &paint, &painted, &live->shot);
    const size_t paintAt = bytes.size(), paintedAt = paintAt + ((paint.size() * sizeof(PaintVertex) + 15) & ~size_t{15});
    bytes.resize(paintedAt + painted.size() * 4);
    if (!paint.empty()) std::memcpy(bytes.data() + paintAt, paint.data(), paint.size() * sizeof(PaintVertex));
    if (!painted.empty()) std::memcpy(bytes.data() + paintedAt, painted.data(), painted.size() * 4);
    live->shot.handle = broken.handle;
    live->shot.origin = t->origin;
    std::vector<int> largest(broken.pieces.size());
    for (size_t i = 0; i < largest.size(); ++i) largest[i] = static_cast<int>(i);
    std::stable_sort(largest.begin(), largest.end(), [&](int a, int b) { return broken.pieces[static_cast<size_t>(a)].share > broken.pieces[static_cast<size_t>(b)].share; });
    for (size_t i = 0; i < largest.size() && i < 8; ++i) live->spot.push_back(broken.pieces[static_cast<size_t>(largest[i])].middle), live->spotOf.push_back(largest[i]);

    std::lock_guard lock(k.mutex);
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    if (FAILED(realdevice::Of(queue, &device))) return no("no device");
    live->buffer = k.buffers.Make(device.Get(), bytes.data(), bytes.size(), g_submit.load(), g_signal.load(), &say);
    if (!live->buffer) return false;
    live->buffer->SetName(L"Coral Eyes: an enemy in pieces");
    const uint64_t base = live->buffer->GetGPUVirtualAddress();
    for (SwapMesh& m : live->mesh) {
        for (int slot = 0; slot < kSlots; ++slot)
            if (m.game[slot].BufferLocation) m.ours[slot].BufferLocation += base;
        m.ib.BufferLocation += base;
    }
    live->shot.vb = {base + paintAt, static_cast<UINT>(paint.size() * sizeof(PaintVertex)), sizeof(PaintVertex)};
    live->shot.ib = {base + paintedAt, static_cast<UINT>(painted.size() * 4), DXGI_FORMAT_R32_UINT};
    if (!g_conditions) {
        void* at = nullptr;
        const D3D12_RANGE nothing{0, 0};
        Microsoft::WRL::ComPtr<ID3D12Resource> c = MakeBuffer(device.Get(), D3D12_HEAP_TYPE_UPLOAD, kConditions * 8);
        if (!c || FAILED(c->Map(0, &nothing, &at)) || FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_doneFence)))) return no("no memory for the conditions");
        g_conditions = c.Detach();
        g_conditionAt.store(static_cast<uint64_t*>(at), std::memory_order_release);
    }
    live->movedMs.store(GetTickCount64(), std::memory_order_relaxed);
    live->shownMs = GetTickCount64();
    std::erase_if(k.live, [&](const auto& l) { return l->handle == broken.handle; });  // of a life before this one
    k.live.push_back(std::move(live));
    Publish(k);
    return true;
}

void Move(uint64_t handle, const Rigid* piece, int n, float age) {
    Kept& k = Keep();
    std::lock_guard lock(k.mutex);
    for (const auto& l : k.live) {
        if (l->handle != handle || n < 0) continue;
        AcquireSRWLockExclusive(&l->motionLock);  // Present only tries it
        l->motion.assign(piece, piece + n);
        ReleaseSRWLockExclusive(&l->motionLock);
        l->age.store(age, std::memory_order_relaxed);
        l->movedMs.store(GetTickCount64(), std::memory_order_relaxed);
    }
}

int FrameShots(WreckShot* out, int most) {
    const Scene* scene = g_scene.load(std::memory_order_acquire);
    if (!scene) return 0;
    const uint32_t ended = g_frame.load(std::memory_order_relaxed) - 1;
    int n = 0;
    for (const auto& l : scene->live) {
        const uint32_t from = l->from.load(std::memory_order_acquire);
        if (n >= most || from == kNever || ended < from || l->hidden.load(std::memory_order_relaxed) || l->placedBefore.empty()) continue;
        WreckShot& s = out[n++] = l->shot;
        s.piece = l->placedBefore.data();
        s.pieces = static_cast<int>(l->placedBefore.size());
        s.age = l->age.load(std::memory_order_relaxed);
        s.body = l->viewFrame.load(std::memory_order_relaxed) != ended;
        for (size_t i = 0; !s.body && i < l->spot.size() && s.spots < static_cast<int>(std::size(s.spot)); ++i)
            s.spot[s.spots++] = VAdd(VApply(l->placedBefore[static_cast<size_t>(l->spotOf[i])], l->spot[i]), l->origin);
    }
    return n;
}
void Colour(const Measured& m) {
    const Scene* scene = g_scene.load(std::memory_order_acquire);
    for (size_t i = 0; scene && i < scene->live.size(); ++i) {
        Live& l = *scene->live[i];
        if (l.handle != m.handle) continue;
        for (int k = 0; k < 3; ++k) l.shot.colour[k] += (m.colour[k] - l.shot.colour[k]) * (l.measured ? 0.15f : 1.0f);
        l.measured = true;
    }
}

void Drop(uint64_t handle, bool keepHidden) {
    Kept& k = Keep();
    std::lock_guard lock(k.mutex);
    for (const auto& l : k.live)
        if (l->handle == handle && keepHidden) l->hidden.store(true, std::memory_order_relaxed);
    if (keepHidden) return;
    if (std::erase_if(k.live, [&](const auto& l) { return l->handle == handle; })) Publish(k);
}

PieceCosts CostsSoFar() {
    PieceCosts c;
    c.draws = g_swapped.load(), c.leftOut = g_leftOut.load(), c.unknown = g_unknownSite.load(), c.noRoom = g_noRoom.load(), c.rows = g_rowsWritten.load();
    c.recordMs = static_cast<double>(g_swapTicks.load()) / g_ticksPerMs;
    c.submitMs = static_cast<double>(g_writeTicks.load()) / g_ticksPerMs;
    c.presentMs = static_cast<double>(g_makeTicks.load()) / g_ticksPerMs;
    return c;
}

void NotTheirs(uint64_t key) {
    {
        std::lock_guard lock(g_bannedMutex);
        if (g_banned.size() < 256) g_banned.push_back(key);
    }
    // The poses that have it: an enemy out of sight would keep its old one, wall and all (run103).
    Kept& k = Keep();
    std::lock_guard lock(k.mutex);
    std::erase_if(k.pose, [&](const auto& p) { return std::any_of(p.second->item.begin(), p.second->item.end(), [&](const PoseItem& i) { return i.key == key; }); });
}

void WholeOnes(std::vector<uint64_t>* handles) {
    handles->clear();
    Kept& k = Keep();
    std::lock_guard lock(k.mutex);
    for (const auto& p : k.pose)
        if (std::none_of(k.live.begin(), k.live.end(), [&](const auto& l) { return l->handle == p.first; })) handles->push_back(p.first);
}
uint64_t PoseTime(uint64_t handle) {
    Kept& k = Keep();
    std::lock_guard lock(k.mutex);
    const auto p = k.pose.find(handle);
    return p == k.pose.end() ? 0 : p->second->ms;
}
bool SizeOf(uint64_t handle, float* radius, float* height) {
    Chars all;
    if (!g_chars.Read(&all)) return false;
    for (int i = 0; i < all.n; ++i)
        if (all.c[i].handle == handle) return *radius = all.c[i].radius, *height = all.c[i].height, true;
    return false;
}
HANDLE FrameBeat() { return g_beat; }

Showing HowShown(uint64_t handle) {
    Kept& k = Keep();
    std::lock_guard lock(k.mutex);
    Showing s;
    for (const auto& l : k.live)
        if (l->handle == handle) s = {true, l->frames.load(std::memory_order_relaxed), l->drawnMs.load(std::memory_order_relaxed)};
    return s;
}

}  // namespace rv::wreck
