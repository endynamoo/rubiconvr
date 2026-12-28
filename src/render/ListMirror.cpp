// Native stereo: mirror recording (render/ListMirror.h). Written new. This file uses D3D12's C interface
// (CINTERFACE): the vtable structs of ID3D12GraphicsCommandList10 give every method's slot and exact signature,
// so one template forwards each method to the game's list and then to its mirror. Two methods do more: the VR UI's
// split (SetTargetHooks, ui/UiSplit.h) decides OMSetRenderTargets' targets before either list records them, and
// sees each ClearRenderTargetView after both.
//
// The cost: a mission's frame has 17,000 to 29,000 calls on up to eight threads, so nothing a call does besides recording may be
// shared between them: no lock, no map of lists, no counter all threads write. What a call needs hangs on its mirror; what is
// for everybody (the counts) is added up once, at Close.
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <d3d12.h>
#include <intrin.h>

#include <atomic>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include <safetyhook.hpp>

#include "common/Log.h"
#include "nstereo/EyeCut.h"
#include "nstereo/ListNotes.h"
#include "platform/WindowsModule.h"
#include "render/HookTarget.h"
#include "render/ListMirror.h"

namespace rv::listmirror {
namespace {

using List = ID3D12GraphicsCommandList10;
using VT = ID3D12GraphicsCommandList10Vtbl;

constexpr size_t kMaxMirrors = 4096;

std::atomic<bool> g_on{false};
std::atomic<bool> g_installed{false};
std::atomic<uint64_t> g_hooked{0}, g_made{0}, g_recordings{0}, g_noFree{0};
// The cost of mirroring (Stats::calls, extraTicks): every kSampleEvery-th call of a mirror is timed and stands for the others (a
// prime, so it does not keep step with a draw's own run of calls). By the processor's own clock: QueryPerformanceCounter
// counts in 100 ns and takes a tenth of what is timed.
constexpr uint32_t kSampleEvery = 61;
std::atomic<uint64_t> g_calls{0}, g_extraCycles{0};
inline int64_t Ticks() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
const int64_t g_startTicks = Ticks();
const uint64_t g_startCycles = __rdtsc();

struct GameList;

// On cache lines of its own: another mirror is another thread's.
struct alignas(64) Mirror {
    List* list = nullptr;
    ID3D12CommandAllocator* alloc = nullptr;
    // The recording thread's, from Reset to Close.
    bool recording = false;   // between the game's Reset and Close
    uint32_t sample = 0;      // calls since the last one timed
    uint64_t calls = 0, cycles = 0;
    nstereo::ListNotes notes;
    // The pool's (g_poolMutex).
    bool closed = false;      // a finished recording
    int pins = 0;             // frames holding it for a replay
    GameList* owner = nullptr;  // the game list it mirrors now (nullptr: detached)
    ID3D12Fence* fence = nullptr;
    uint64_t freeAt = 0;      // reusable once `fence` reaches this
};

struct alignas(64) GameList {
    std::atomic<Mirror*> current{nullptr};
    nstereo::CutState cut;  // the scissors within the eyes' parts (SetCut); the recording thread's
    // Seen in a frame of the present queue (Take): only such lists are cut. The headset runtime's and our own lists on
    // other queues may draw into targets of the same size and must stay whole.
    std::atomic<bool> inFrame{false};
};

std::mutex g_poolMutex;
std::vector<Mirror*> g_all;   // every mirror made (never freed)
std::vector<Mirror*> g_free;  // detached and unpinned
std::unordered_map<void*, Mirror*> g_byList;  // a mirror's list -> the mirror (g_poolMutex)
SRWLOCK g_mapLock = SRWLOCK_INIT;
std::unordered_map<void*, GameList*> g_games;  // a game list -> its record (never freed)
std::atomic<uint32_t> g_gamesSeen{0};           // records made (a thread that found none looks again once this moved)

GameList* Find(void* list, bool create) {
    AcquireSRWLockShared(&g_mapLock);
    auto it = g_games.find(list);
    GameList* g = it != g_games.end() ? it->second : nullptr;
    ReleaseSRWLockShared(&g_mapLock);
    if (g || !create) return g;
    AcquireSRWLockExclusive(&g_mapLock);
    GameList*& slot = g_games[list];
    if (!slot) {
        slot = new GameList;
        g_gamesSeen.fetch_add(1, std::memory_order_release);
    }
    g = slot;
    ReleaseSRWLockExclusive(&g_mapLock);
    return g;
}

std::atomic<const NoteHooks*> g_noteHooks{nullptr};
std::atomic<TargetRedirect> g_redirect{nullptr};  // the VR UI's split (SetTargetHooks)
std::atomic<ClearObserver> g_cleared{nullptr};
std::atomic<DrawObserver> g_drawn{nullptr};
std::atomic<DrawEvent> g_drawEvent{nullptr};      // the head's draws (SetDrawEvent)
std::atomic<PaletteEvent> g_paletteEvent{nullptr};  // the AC's bone palettes (SetPaletteEvent)
std::atomic<PaletteEvent> g_watchEvent{nullptr};    // the sword's effect (SetWatchEvent)
std::atomic<TextureWritten> g_textureWritten{nullptr};  // the button icons (SetTextureWritten)
std::atomic<IconEvent> g_iconEvent{nullptr};            // their probe (SetIconEvent)
std::atomic<WreckEvent> g_wreckEvent{nullptr};          // the enemies' draws (SetWreckEvent)
// SetCut: written into the next slot by one thread, then named here (0: none). A reader copies its slot at a list's Reset.
constexpr uint32_t kCuts = 64;
nstereo::EyeCut g_cuts[kCuts];
std::atomic<uint32_t> g_cutAt{0};
std::atomic<TargetSizeFn> g_targetSize{nullptr};
std::atomic<int> g_targetHooks{0};  // OMSetRenderTargets and ClearRenderTargetView hooked (2: both)

constexpr size_t SlotOf(size_t offset) { return offset / sizeof(void*); }
constexpr size_t kSlotGfxCbv = SlotOf(offsetof(VT, SetGraphicsRootConstantBufferView));
constexpr size_t kSlotCmpCbv = SlotOf(offsetof(VT, SetComputeRootConstantBufferView));
constexpr size_t kSlotGfxSrv = SlotOf(offsetof(VT, SetGraphicsRootShaderResourceView));
constexpr size_t kSlotCmpSrv = SlotOf(offsetof(VT, SetComputeRootShaderResourceView));
constexpr size_t kSlotGfxUav = SlotOf(offsetof(VT, SetGraphicsRootUnorderedAccessView));
constexpr size_t kSlotCmpUav = SlotOf(offsetof(VT, SetComputeRootUnorderedAccessView));
constexpr size_t kSlotCopyBuffer = SlotOf(offsetof(VT, CopyBufferRegion));
constexpr size_t kSlotGfxTable = SlotOf(offsetof(VT, SetGraphicsRootDescriptorTable));
constexpr size_t kSlotCmpTable = SlotOf(offsetof(VT, SetComputeRootDescriptorTable));
constexpr size_t kSlotGfx32 = SlotOf(offsetof(VT, SetGraphicsRoot32BitConstants));
constexpr size_t kSlotCmp32 = SlotOf(offsetof(VT, SetComputeRoot32BitConstants));
constexpr size_t kSlotImmediate = SlotOf(offsetof(VT, WriteBufferImmediate));
constexpr size_t kSlotSetRts = SlotOf(offsetof(VT, OMSetRenderTargets));
constexpr size_t kSlotClearRtv = SlotOf(offsetof(VT, ClearRenderTargetView));
constexpr size_t kSlotDrawIndexed = SlotOf(offsetof(VT, DrawIndexedInstanced));
constexpr size_t kSlotDrawInstanced = SlotOf(offsetof(VT, DrawInstanced));
constexpr size_t kSlotIndirect = SlotOf(offsetof(VT, ExecuteIndirect));
constexpr size_t kSlotSetIb = SlotOf(offsetof(VT, IASetIndexBuffer));
constexpr size_t kSlotGfxRootSig = SlotOf(offsetof(VT, SetGraphicsRootSignature));
constexpr size_t kSlotCmpRootSig = SlotOf(offsetof(VT, SetComputeRootSignature));
constexpr size_t kSlotPipeline = SlotOf(offsetof(VT, SetPipelineState));
constexpr size_t kSlotDispatch = SlotOf(offsetof(VT, Dispatch));
constexpr size_t kSlotCopyResource = SlotOf(offsetof(VT, CopyResource));
constexpr size_t kSlotBundle = SlotOf(offsetof(VT, ExecuteBundle));
constexpr size_t kSlotSetVb = SlotOf(offsetof(VT, IASetVertexBuffers));
constexpr size_t kSlotTopology = SlotOf(offsetof(VT, IASetPrimitiveTopology));
constexpr size_t kSlotMesh = SlotOf(offsetof(VT, DispatchMesh));
constexpr size_t kSlotPredication = SlotOf(offsetof(VT, SetPredication));
constexpr size_t kSlotNewBarrier = SlotOf(offsetof(VT, Barrier));
constexpr size_t kSlotScissors = SlotOf(offsetof(VT, RSSetScissorRects));
constexpr size_t kSlotClearState = SlotOf(offsetof(VT, ClearState));
constexpr size_t kSlotBeginPass = SlotOf(offsetof(VT, BeginRenderPass));
constexpr size_t kSlotCopyTexture = SlotOf(offsetof(VT, CopyTextureRegion));
constexpr size_t kSlotResolve = SlotOf(offsetof(VT, ResolveSubresource));
constexpr size_t kSlotResolveRegion = SlotOf(offsetof(VT, ResolveSubresourceRegion));
constexpr size_t kSlotMeta = SlotOf(offsetof(VT, ExecuteMetaCommand));
constexpr size_t kSlotRays = SlotOf(offsetof(VT, DispatchRays));
constexpr size_t kSlotGraph = SlotOf(offsetof(VT, DispatchGraph));
constexpr size_t kSlotBarrier = SlotOf(offsetof(VT, ResourceBarrier));

// What a thread knows without asking: the list it records.
struct Mine {
    void* list = nullptr;
    GameList* game = nullptr;  // its record; nullptr: it had none when g_gamesSeen was `seen`
    uint32_t seen = 0;
    int ownLists = 0;  // OwnLists alive on this thread
    int passOn = 0;    // ... and PassOn
};
thread_local Mine t_mine;

GameList* GameOf(List* self) {
    Mine& t = t_mine;
    if (self == t.list && (t.game || t.seen == g_gamesSeen.load(std::memory_order_acquire))) return t.game;
    // "None" may change: another thread resets the list (its mirror begins), then this one records in it.
    t.seen = g_gamesSeen.load(std::memory_order_acquire);
    t.game = Find(self, false);
    t.list = self;
    return t.game;
}

thread_local bool t_toUi = false;  // the bind being recorded went to the VR UI's own texture

// The mirror being recorded for `self`, if any. The hot path: one compare on the thread's own record. Whether mirroring is on is
// asked at Reset only: a mirror that is begun gets every call of its list, or it would replay half a list.
Mirror* MirrorFor(List* self) {
    GameList* g = GameOf(self);
    if (!g) return nullptr;
    Mirror* m = g->current.load(std::memory_order_acquire);
    return m && m->recording ? m : nullptr;
}

// ---- The scissors within each eye's part (SetCut, nstereo/EyeCut.h) ----------------------------------------------------

static_assert(sizeof(nstereo::CutRect) == sizeof(D3D12_RECT), "a scissor is four 32-bit integers in both");

void SetScissorsRaw(List* list, UINT n, const D3D12_RECT* rects);  // the runtime's own, below

// Both lists' scissors from the list's record: the game's for the left eye, its mirror's for the right.
void EmitScissors(List* self, const nstereo::CutState& cut) {
    nstereo::CutRect out[nstereo::CutState::kMost];
    cut.Out(0, out);
    SetScissorsRaw(self, cut.Count(), reinterpret_cast<const D3D12_RECT*>(out));
    if (Mirror* m = MirrorFor(self)) {
        cut.Out(1, out);
        SetScissorsRaw(m->list, cut.Count(), reinterpret_cast<const D3D12_RECT*>(out));
    }
}

// Whether the target behind this descriptor has the size the cut is for.
bool CutSized(List* self, uint64_t handle) {
    const GameList* g = GameOf(self);
    if (!g || !g->cut.On() || !handle) return false;
    const TargetSizeFn size = g_targetSize.load(std::memory_order_acquire);
    uint32_t w = 0, h = 0;
    return size && size(handle, &w, &h) && static_cast<int32_t>(w) == g->cut.Width() && static_cast<int32_t>(h) == g->cut.Height();
}

void CutTargets(List* self, bool screen) {
    if (GameList* g = GameOf(self); g && g->cut.On() && g->cut.Targets(screen)) EmitScissors(self, g->cut);
}

// ---- The forwarding detours ------------------------------------------------------------------------------

template <size_t Slot, typename Fn>
struct Fwd;

template <size_t Slot, typename R, typename... A>
struct Fwd<Slot, R(STDMETHODCALLTYPE*)(List*, A...)> {
    using F = R(STDMETHODCALLTYPE*)(List*, A...);
    static inline std::atomic<F> orig{nullptr};
    static inline SafetyHookInline hook;

    static F Orig() {
        F o = orig.load(std::memory_order_acquire);
        while (!o) {
            YieldProcessor();
            o = orig.load(std::memory_order_acquire);
        }
        return o;
    }

    // What the call does to the mirror's notes (nstereo/ListNotes.h): what it binds by address, transitions, passes.
    static void Note(Mirror* m, A... a) {
        namespace ns = nstereo;
        const auto args = std::forward_as_tuple(a...);
        if constexpr (Slot == kSlotGfxTable || Slot == kSlotCmpTable) {
            m->notes.Table(Slot == kSlotCmpTable, std::get<0>(args), std::get<1>(args).ptr);
        } else if constexpr (Slot == kSlotGfxCbv || Slot == kSlotCmpCbv) {
            m->notes.Address(ns::kCountRootCbv, static_cast<uint64_t>(std::get<1>(args)));
        } else if constexpr (Slot == kSlotGfxSrv || Slot == kSlotCmpSrv) {
            m->notes.Address(ns::kCountRootSrv, static_cast<uint64_t>(std::get<1>(args)));
        } else if constexpr (Slot == kSlotGfxUav || Slot == kSlotCmpUav) {
            m->notes.Address(ns::kCountRootUav, static_cast<uint64_t>(std::get<1>(args)));
        } else if constexpr (Slot == kSlotCopyBuffer) {
            // (dst, dstOffset, src, srcOffset, bytes): the source, by its GPU address.
            ID3D12Resource* src = std::get<2>(args);
            if (src) m->notes.CopySource(ID3D12Resource_GetGPUVirtualAddress(src) + std::get<3>(args), std::get<4>(args));
        } else if constexpr (Slot == kSlotGfxRootSig || Slot == kSlotCmpRootSig) {
            if (const NoteHooks* hooks = g_noteHooks.load(std::memory_order_relaxed))
                m->notes.RootSignature(Slot == kSlotCmpRootSig, reinterpret_cast<uint64_t>(std::get<0>(args)), hooks->layout);
        } else if constexpr (Slot == kSlotIndirect || Slot == kSlotBundle) {
            ++m->notes.counts.indirect;
        } else if constexpr (Slot == kSlotDispatch || Slot == kSlotMesh || Slot == kSlotResolve || Slot == kSlotResolveRegion ||
                             Slot == kSlotMeta || Slot == kSlotRays || Slot == kSlotGraph || Slot == kSlotBeginPass) {
            ++m->notes.otherWork;
        } else if constexpr (Slot == kSlotCopyTexture) {
            // (dst, x, y, z, src, box): from a buffer it is an upload, from a texture it may be a picture.
            const D3D12_TEXTURE_COPY_LOCATION* src = std::get<4>(args);
            if (!src || src->Type != D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT) ++m->notes.otherWork;
        } else if constexpr (Slot == kSlotCopyResource) {
            ID3D12Resource* dst = std::get<0>(args);
            if (dst && !ID3D12Resource_GetGPUVirtualAddress(dst)) ++m->notes.otherWork;  // a texture has no address
        } else if constexpr (Slot == kSlotGfx32 || Slot == kSlotCmp32) {
            ++m->notes.counts.bound[ns::kCountRoot32];
        } else if constexpr (Slot == kSlotImmediate) {
            ++m->notes.counts.bound[ns::kCountImmediate];
        } else if constexpr (Slot == kSlotBarrier) {
            const D3D12_RESOURCE_BARRIER* b = std::get<1>(args);
            for (UINT i = 0; b && i < std::get<0>(args); ++i) {
                if (b[i].Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION) continue;
                if (b[i].Flags & D3D12_RESOURCE_BARRIER_FLAG_BEGIN_ONLY) continue;  // its END_ONLY half counts
                const D3D12_RESOURCE_TRANSITION_BARRIER& t = b[i].Transition;
                m->notes.transitions.push_back({reinterpret_cast<uint64_t>(t.pResource), t.Subresource,
                                                static_cast<uint32_t>(t.StateBefore), static_cast<uint32_t>(t.StateAfter)});
            }
        } else if constexpr (Slot == kSlotSetRts) {
            // (count, render targets, one range, depth target)
            const D3D12_CPU_DESCRIPTOR_HANDLE *rtvs = std::get<1>(args), *dsv = std::get<3>(args);
            if (const NoteHooks* hooks = g_noteHooks.load(std::memory_order_relaxed)) {
                hooks->targets(m->list, &m->notes, std::get<0>(args), std::get<0>(args) > 0 && rtvs ? rtvs[0].ptr : 0, dsv ? dsv->ptr : 0, t_toUi);
                if (hooks->all) hooks->all(&m->notes, std::get<0>(args), reinterpret_cast<const uint64_t*>(rtvs), std::get<2>(args) != FALSE, dsv ? dsv->ptr : 0, t_toUi);
            }
        }
    }

    // The game's call, then its mirror's: the same method, the same arguments.
    static R Forward(List* self, A... a) {
        const F o = Orig();
        Mirror* m = MirrorFor(self);
        if constexpr (std::is_void_v<R>) {
            o(self, a...);
            if (m) Second(o, m, a...);
        } else {
            R r = o(self, a...);
            if (m) Second(o, m, a...);
            return r;
        }
    }

    // What the mirror adds: the notes and the second recording. Now and then it is timed.
    static void Second(F o, Mirror* m, A... a) {
        ++m->calls;
        if (++m->sample < kSampleEvery) {
            Note(m, a...);
            o(m->list, a...);
            return;
        }
        m->sample = 0;
        const uint64_t t0 = __rdtsc();
        Note(m, a...);
        o(m->list, a...);
        m->cycles += (__rdtsc() - t0) * kSampleEvery;
    }

    // OMSetRenderTargets (count, render targets, one range, depth target): the VR UI's redirect is decided once,
    // BEFORE anything records, and the game's list and its mirror both get the result (docs/VR-UI.md 5).
    static void SetTargets(List* self, UINT n, const D3D12_CPU_DESCRIPTOR_HANDLE* rtvs, BOOL range,
                           const D3D12_CPU_DESCRIPTOR_HANDLE* dsv) {
        D3D12_CPU_DESCRIPTOR_HANDLE ours{};
        if (const TargetRedirect redirect = g_redirect.load(std::memory_order_acquire)) {
            static_assert(sizeof(D3D12_CPU_DESCRIPTOR_HANDLE) == sizeof(uint64_t), "a descriptor handle is one integer");
            uint64_t out = 0;
            if (redirect(self, rtvs ? n : 0, reinterpret_cast<const uint64_t*>(rtvs), range != FALSE,
                         dsv ? static_cast<uint64_t>(dsv->ptr) : 0, &out) &&
                out) {
                ours.ptr = static_cast<SIZE_T>(out);
                n = 1;
                rtvs = &ours;
                t_toUi = true;
            }
        }
        if (const DrawEvent fn = g_drawEvent.load(std::memory_order_relaxed))
            fn(self, kEvTargets, n, n && rtvs ? static_cast<uint64_t>(rtvs[0].ptr) : 0, dsv ? static_cast<uint64_t>(dsv->ptr) : 0);
        if (const PaletteEvent watch = g_watchEvent.load(std::memory_order_relaxed))
            watch(self, kPalTargets, n, n && rtvs ? static_cast<uint64_t>(rtvs[0].ptr) : 0, dsv ? static_cast<uint64_t>(dsv->ptr) : 0);
        if (const PaletteEvent fn = g_paletteEvent.load(std::memory_order_relaxed))
            fn(self, kPalTargets, n, n && rtvs ? static_cast<uint64_t>(rtvs[0].ptr) : 0, dsv ? static_cast<uint64_t>(dsv->ptr) : 0);
        if (const WreckEvent fn = g_wreckEvent.load(std::memory_order_relaxed))
            fn(self, kWreckTargets, {n, n && rtvs ? static_cast<uint64_t>(rtvs[0].ptr) : 0, dsv ? static_cast<uint64_t>(dsv->ptr) : 0});
        Forward(self, n, rtvs, range, dsv);
        CutTargets(self, !t_toUi && CutSized(self, n && rtvs ? rtvs[0].ptr : (dsv ? dsv->ptr : 0)));
        t_toUi = false;
    }

    // The head's draws (SetDrawEvent): what the list binds for its draws, and each indexed draw BEFORE it is
    // recorded. True: the draw is left out of the game's list and of its mirror.
    static bool DrawEvents(List* self, A... a) {
        const DrawEvent fn = g_drawEvent.load(std::memory_order_relaxed);
        if (!fn) return false;
        const auto args = std::forward_as_tuple(a...);
        if constexpr (Slot == kSlotDrawIndexed) {
            // (index count, instance count, first index, base vertex, first instance)
            return fn(self, kEvDrawIndexed, std::get<0>(args), std::get<2>(args), std::get<1>(args));
        } else if constexpr (Slot == kSlotDrawInstanced || Slot == kSlotIndirect) {
            fn(self, kEvDrawOther, 0, 0, 0);
        } else if constexpr (Slot == kSlotSetIb) {
            const D3D12_INDEX_BUFFER_VIEW* view = std::get<0>(args);
            fn(self, kEvIndexBuffer, view ? view->BufferLocation : 0, view ? view->SizeInBytes : 0, 0);
        } else if constexpr (Slot == kSlotGfxCbv) {
            fn(self, kEvRootCbv, std::get<0>(args), static_cast<uint64_t>(std::get<1>(args)), 0);
        } else if constexpr (Slot == kSlotGfxTable) {
            fn(self, kEvRootTable, std::get<0>(args), std::get<1>(args).ptr, 0);
        } else if constexpr (Slot == kSlotGfxRootSig) {
            fn(self, kEvRootSignature, 0, 0, 0);
        }
        return false;
    }

    // The AC's bone palettes (SetPaletteEvent). True: a draw left out of the game's list and of its mirror.
    static bool PaletteEvents(List* self, A... a) {
        const PaletteEvent own = g_paletteEvent.load(std::memory_order_relaxed), watch = g_watchEvent.load(std::memory_order_relaxed);
        if (!own && !watch) return false;
        const auto fn = [&](List* list, int kind, uint64_t x, uint64_t y, uint64_t z) {
            if (watch) watch(list, kind, x, y, z);
            return own && own(list, kind, x, y, z);
        };
        const auto args = std::forward_as_tuple(a...);
        if constexpr (Slot == kSlotDrawIndexed) {
            return fn(self, kPalDrawIndexed, std::get<0>(args), std::get<2>(args), std::get<1>(args));
        } else if constexpr (Slot == kSlotDrawInstanced) {
            return fn(self, kPalDraw, std::get<0>(args), std::get<2>(args), std::get<1>(args));
        } else if constexpr (Slot == kSlotDispatch) {
            fn(self, kPalDispatch, std::get<0>(args), std::get<1>(args), std::get<2>(args));
        } else if constexpr (Slot == kSlotPipeline) {
            fn(self, kPalPipeline, reinterpret_cast<uint64_t>(std::get<0>(args)), 0, 0);
        } else if constexpr (Slot == kSlotGfxRootSig) {
            fn(self, kPalGfxRootSig, reinterpret_cast<uint64_t>(std::get<0>(args)), 0, 0);
        } else if constexpr (Slot == kSlotCmpRootSig) {
            fn(self, kPalCmpRootSig, reinterpret_cast<uint64_t>(std::get<0>(args)), 0, 0);
        } else if constexpr (Slot == kSlotSetIb) {
            const D3D12_INDEX_BUFFER_VIEW* view = std::get<0>(args);
            fn(self, kPalIndexBuffer, view ? view->BufferLocation : 0, 0, 0);
        } else if constexpr (Slot == kSlotGfxCbv || Slot == kSlotGfxSrv || Slot == kSlotCmpCbv || Slot == kSlotCmpSrv ||
                             Slot == kSlotCmpUav) {
            constexpr int kind = Slot == kSlotGfxCbv   ? kPalGfxCbv
                                 : Slot == kSlotGfxSrv ? kPalGfxSrv
                                 : Slot == kSlotCmpCbv ? kPalCmpCbv
                                 : Slot == kSlotCmpSrv ? kPalCmpSrv
                                                       : kPalCmpUav;
            fn(self, kind, std::get<0>(args), static_cast<uint64_t>(std::get<1>(args)), 0);
        } else if constexpr (Slot == kSlotGfxTable || Slot == kSlotCmpTable) {
            fn(self, Slot == kSlotGfxTable ? kPalGfxTable : kPalCmpTable, std::get<0>(args), std::get<1>(args).ptr, 0);
        } else if constexpr (Slot == kSlotCopyBuffer) {
            // (dst, dstOffset, src, srcOffset, bytes)
            ID3D12Resource *dst = std::get<0>(args), *src = std::get<2>(args);
            if (dst && src)
                fn(self, kPalCopyBuffer, ID3D12Resource_GetGPUVirtualAddress(dst) + std::get<1>(args),
                   ID3D12Resource_GetGPUVirtualAddress(src) + std::get<3>(args), std::get<4>(args));
        } else if constexpr (Slot == kSlotCopyResource) {
            // (dst, src): a texture has no GPU address
            ID3D12Resource *dst = std::get<0>(args), *src = std::get<1>(args);
            const uint64_t from = dst && src ? ID3D12Resource_GetGPUVirtualAddress(src) : 0;
            if (from) fn(self, kPalCopyResource, ID3D12Resource_GetGPUVirtualAddress(dst), from, reinterpret_cast<uint64_t>(src));
        } else if constexpr (Slot == kSlotSetVb) {
            if (watch) watch(self, kWatchVertexBuffers, std::get<0>(args), std::get<1>(args), reinterpret_cast<uint64_t>(std::get<2>(args)));
        } else if constexpr (Slot == kSlotTopology) {
            if (watch) watch(self, kWatchTopology, static_cast<uint64_t>(std::get<0>(args)), 0, 0);
        } else if constexpr (Slot == kSlotIndirect) {
            if (watch) watch(self, kWatchIndirect, 0, 0, 0);
        } else if constexpr (Slot == kSlotMesh) {
            if (watch) watch(self, kWatchMesh, 0, 0, 0);
        }
        return false;
    }

    // The button icons' probe (SetIconEvent), and the textures written (SetTextureWritten).
    static void IconEvents(List* self, A... a) {
        const auto args = std::forward_as_tuple(a...);
        if constexpr (Slot == kSlotCopyTexture || Slot == kSlotCopyResource) {
            const TextureWritten written = g_textureWritten.load(std::memory_order_relaxed);
            if (!written) return;
            if constexpr (Slot == kSlotCopyTexture) {
                const D3D12_TEXTURE_COPY_LOCATION* dst = std::get<0>(args);
                if (dst && dst->Type == D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX && dst->pResource) written(dst->pResource);
            } else if (std::get<0>(args)) {
                written(std::get<0>(args));
            }
        } else if constexpr (Slot == kSlotDrawIndexed || Slot == kSlotDrawInstanced || Slot == kSlotIndirect || Slot == kSlotPipeline ||
                             Slot == kSlotGfxRootSig || Slot == kSlotGfxCbv || Slot == kSlotGfxTable || Slot == kSlotSetVb || Slot == kSlotSetIb ||
                             Slot == kSlotTopology || Slot == kSlotNewBarrier) {
            const IconEvent fn = g_iconEvent.load(std::memory_order_relaxed);
            if (!fn) return;
            if constexpr (Slot == kSlotDrawIndexed) {
                fn(self, kIconDrawIndexed, {std::get<0>(args), std::get<1>(args), std::get<2>(args),
                                            static_cast<uint64_t>(static_cast<int64_t>(std::get<3>(args))), std::get<4>(args)});
            } else if constexpr (Slot == kSlotDrawInstanced) {
                fn(self, kIconDraw, {std::get<0>(args), std::get<1>(args), std::get<2>(args), 0, std::get<3>(args)});
            } else if constexpr (Slot == kSlotIndirect) {
                fn(self, kIconIndirect, {});
            } else if constexpr (Slot == kSlotPipeline || Slot == kSlotGfxRootSig) {
                fn(self, Slot == kSlotPipeline ? kIconPipeline : kIconRootSig, {reinterpret_cast<uint64_t>(std::get<0>(args))});
            } else if constexpr (Slot == kSlotGfxCbv) {
                fn(self, kIconCbv, {std::get<0>(args), static_cast<uint64_t>(std::get<1>(args))});
            } else if constexpr (Slot == kSlotGfxTable) {
                fn(self, kIconTable, {std::get<0>(args), std::get<1>(args).ptr});
            } else if constexpr (Slot == kSlotSetVb) {
                fn(self, kIconVertexBuffers, {std::get<0>(args), std::get<1>(args), reinterpret_cast<uint64_t>(std::get<2>(args))});
            } else if constexpr (Slot == kSlotSetIb) {
                const D3D12_INDEX_BUFFER_VIEW* v = std::get<0>(args);
                fn(self, kIconIndexBuffer, {v ? v->BufferLocation : 0, v ? v->SizeInBytes : 0, v ? static_cast<uint64_t>(v->Format) : 0});
            } else if constexpr (Slot == kSlotTopology) {
                fn(self, kIconTopology, {static_cast<uint64_t>(std::get<0>(args))});
            } else if constexpr (Slot == kSlotNewBarrier) {
                fn(self, kIconBarrier, {std::get<0>(args)});
            }
        }
    }

    // The enemies' draws (SetWreckEvent). True: a draw left out of the game's list and of its mirror.
    static bool WreckEvents(List* self, A... a) {
        const WreckEvent fn = g_wreckEvent.load(std::memory_order_relaxed);
        if (!fn) return false;
        const auto args = std::forward_as_tuple(a...);
        if constexpr (Slot == kSlotDrawIndexed) {
            return fn(self, kWreckDrawIndexed, {std::get<0>(args), std::get<1>(args), std::get<2>(args),
                                                static_cast<uint64_t>(static_cast<int64_t>(std::get<3>(args))), std::get<4>(args)});
        } else if constexpr (Slot == kSlotPipeline || Slot == kSlotGfxRootSig) {
            fn(self, Slot == kSlotPipeline ? kWreckPipeline : kWreckRootSig, {reinterpret_cast<uint64_t>(std::get<0>(args))});
        } else if constexpr (Slot == kSlotGfxCbv || Slot == kSlotGfxSrv) {
            fn(self, Slot == kSlotGfxCbv ? kWreckCbv : kWreckSrv, {std::get<0>(args), static_cast<uint64_t>(std::get<1>(args))});
        } else if constexpr (Slot == kSlotGfxTable) {
            fn(self, kWreckTable, {std::get<0>(args), std::get<1>(args).ptr});
        } else if constexpr (Slot == kSlotSetVb) {
            fn(self, kWreckVertexBuffers, {std::get<0>(args), std::get<1>(args), reinterpret_cast<uint64_t>(std::get<2>(args))});
        } else if constexpr (Slot == kSlotSetIb) {
            const D3D12_INDEX_BUFFER_VIEW* v = std::get<0>(args);
            fn(self, kWreckIndexBuffer, {v ? v->BufferLocation : 0, v ? v->SizeInBytes : 0, v ? static_cast<uint64_t>(v->Format) : 0});
        } else if constexpr (Slot == kSlotTopology) {
            fn(self, kWreckTopology, {static_cast<uint64_t>(std::get<0>(args))});
        } else if constexpr (Slot == kSlotPredication) {
            fn(self, kWreckPredication, {reinterpret_cast<uint64_t>(std::get<0>(args))});
        }
        return false;
    }

    // ClearRenderTargetView: the game's clear and its mirror's first, then the VR UI's look at it (its own clear of
    // our texture goes through `self`'s vtable, so it comes back here and is mirrored too).
    static void ClearTarget(List* self, D3D12_CPU_DESCRIPTOR_HANDLE h, const FLOAT* color, UINT rects,
                            const D3D12_RECT* r) {
        Forward(self, h, color, rects, r);
        if (const ClearObserver cleared = g_cleared.load(std::memory_order_acquire))
            cleared(self, static_cast<uint64_t>(h.ptr), color, rects);
    }

    static R STDMETHODCALLTYPE Hk(List* self, A... a) {
        if (t_mine.ownLists > 0) return Orig()(self, a...);
        if (t_mine.passOn > 0) return Forward(self, a...);
        if constexpr (Slot == kSlotSetRts) {
            SetTargets(self, a...);
        } else if constexpr (Slot == kSlotClearRtv) {
            ClearTarget(self, a...);
        } else {
            IconEvents(self, a...);  // (most methods: nothing is compiled in)
            if constexpr (Slot == kSlotDrawIndexed) {
                if (WreckEvents(self, a...)) return;  // an enemy's draw: recorded nowhere
            } else if constexpr (Slot == kSlotPipeline || Slot == kSlotGfxRootSig || Slot == kSlotGfxCbv || Slot == kSlotGfxSrv || Slot == kSlotGfxTable ||
                                 Slot == kSlotSetVb || Slot == kSlotSetIb || Slot == kSlotTopology || Slot == kSlotPredication) {
                WreckEvents(self, a...);
            }
            if constexpr (Slot == kSlotScissors) {
                if (GameList* g = GameOf(self); g && g->cut.On()) {
                    const auto args = std::forward_as_tuple(a...);
                    if (g->cut.Scissors(std::get<0>(args), reinterpret_cast<const nstereo::CutRect*>(std::get<1>(args))))
                        return EmitScissors(self, g->cut);
                }
            } else if constexpr (Slot == kSlotClearState) {
                if (GameList* g = GameOf(self)) g->cut.Forget();
            } else if constexpr (Slot == kSlotBeginPass) {
                CutTargets(self, false);  // its targets are not looked at: drawn whole
            }
            if constexpr (Slot == kSlotDrawIndexed || Slot == kSlotDrawInstanced) {
                if (PaletteEvents(self, a...)) return;  // a draw of the head's palette: recorded nowhere
            } else if constexpr (Slot == kSlotDispatch || Slot == kSlotPipeline || Slot == kSlotGfxRootSig ||
                                 Slot == kSlotCmpRootSig || Slot == kSlotSetIb || Slot == kSlotGfxCbv || Slot == kSlotGfxSrv ||
                                 Slot == kSlotGfxTable || Slot == kSlotCmpCbv || Slot == kSlotCmpSrv || Slot == kSlotCmpUav ||
                                 Slot == kSlotCmpTable || Slot == kSlotCopyBuffer || Slot == kSlotCopyResource || Slot == kSlotSetVb ||
                                 Slot == kSlotTopology || Slot == kSlotIndirect || Slot == kSlotMesh) {
                PaletteEvents(self, a...);
            }
            if constexpr (Slot == kSlotDrawIndexed || Slot == kSlotDrawInstanced || Slot == kSlotIndirect) {
                if (const DrawObserver drawn = g_drawn.load(std::memory_order_relaxed)) drawn(self);
            }
            if constexpr (Slot == kSlotDrawIndexed) {
                if (DrawEvents(self, a...)) return;  // the head's draw: recorded nowhere
            } else if constexpr (Slot == kSlotDrawInstanced || Slot == kSlotIndirect || Slot == kSlotSetIb ||
                                 Slot == kSlotGfxCbv || Slot == kSlotGfxTable || Slot == kSlotGfxRootSig) {
                DrawEvents(self, a...);
            }
            return Forward(self, a...);
        }
    }

    static bool Install(void* target) {
        hook = safetyhook::create_inline(target, reinterpret_cast<void*>(&Hk));
        if (!hook) return false;
        orig.store(hook.template original<F>(), std::memory_order_release);
        return true;
    }
};

void SetScissorsRaw(List* list, UINT n, const D3D12_RECT* rects) {
    Fwd<kSlotScissors, decltype(static_cast<VT*>(nullptr)->RSSetScissorRects)>::Orig()(list, n, rects);
}

struct Method {
    size_t slot;
    bool (*install)(void*);
    const char* name;
};

#define RV_MIRROR(name)                                                                                          \
    Method {                                                                                                     \
        offsetof(VT, name) / sizeof(void*),                                                                      \
            &Fwd<offsetof(VT, name) / sizeof(void*), decltype(static_cast<VT*>(nullptr)->name)>::Install, #name \
    }

// Every recording method after Close and Reset (their own detours, below), in the vtable's order.
const Method kMethods[] = {
    RV_MIRROR(ClearState), RV_MIRROR(DrawInstanced), RV_MIRROR(DrawIndexedInstanced), RV_MIRROR(Dispatch),
    RV_MIRROR(CopyBufferRegion), RV_MIRROR(CopyTextureRegion), RV_MIRROR(CopyResource), RV_MIRROR(CopyTiles),
    RV_MIRROR(ResolveSubresource), RV_MIRROR(IASetPrimitiveTopology), RV_MIRROR(RSSetViewports),
    RV_MIRROR(RSSetScissorRects), RV_MIRROR(OMSetBlendFactor), RV_MIRROR(OMSetStencilRef), RV_MIRROR(SetPipelineState),
    RV_MIRROR(ResourceBarrier), RV_MIRROR(ExecuteBundle), RV_MIRROR(SetDescriptorHeaps),
    RV_MIRROR(SetComputeRootSignature), RV_MIRROR(SetGraphicsRootSignature), RV_MIRROR(SetComputeRootDescriptorTable),
    RV_MIRROR(SetGraphicsRootDescriptorTable), RV_MIRROR(SetComputeRoot32BitConstant),
    RV_MIRROR(SetGraphicsRoot32BitConstant), RV_MIRROR(SetComputeRoot32BitConstants),
    RV_MIRROR(SetGraphicsRoot32BitConstants), RV_MIRROR(SetComputeRootConstantBufferView),
    RV_MIRROR(SetGraphicsRootConstantBufferView), RV_MIRROR(SetComputeRootShaderResourceView),
    RV_MIRROR(SetGraphicsRootShaderResourceView), RV_MIRROR(SetComputeRootUnorderedAccessView),
    RV_MIRROR(SetGraphicsRootUnorderedAccessView), RV_MIRROR(IASetIndexBuffer), RV_MIRROR(IASetVertexBuffers),
    RV_MIRROR(SOSetTargets), RV_MIRROR(OMSetRenderTargets), RV_MIRROR(ClearDepthStencilView),
    RV_MIRROR(ClearRenderTargetView), RV_MIRROR(ClearUnorderedAccessViewUint), RV_MIRROR(ClearUnorderedAccessViewFloat),
    RV_MIRROR(DiscardResource), RV_MIRROR(BeginQuery), RV_MIRROR(EndQuery), RV_MIRROR(ResolveQueryData),
    RV_MIRROR(SetPredication), RV_MIRROR(SetMarker), RV_MIRROR(BeginEvent), RV_MIRROR(EndEvent),
    RV_MIRROR(ExecuteIndirect), RV_MIRROR(AtomicCopyBufferUINT), RV_MIRROR(AtomicCopyBufferUINT64),
    RV_MIRROR(OMSetDepthBounds), RV_MIRROR(SetSamplePositions), RV_MIRROR(ResolveSubresourceRegion),
    RV_MIRROR(SetViewInstanceMask), RV_MIRROR(WriteBufferImmediate), RV_MIRROR(SetProtectedResourceSession),
    RV_MIRROR(BeginRenderPass), RV_MIRROR(EndRenderPass), RV_MIRROR(InitializeMetaCommand),
    RV_MIRROR(ExecuteMetaCommand), RV_MIRROR(BuildRaytracingAccelerationStructure),
    RV_MIRROR(EmitRaytracingAccelerationStructurePostbuildInfo), RV_MIRROR(CopyRaytracingAccelerationStructure),
    RV_MIRROR(SetPipelineState1), RV_MIRROR(DispatchRays), RV_MIRROR(RSSetShadingRate),
    RV_MIRROR(RSSetShadingRateImage), RV_MIRROR(DispatchMesh), RV_MIRROR(Barrier),
    RV_MIRROR(OMSetFrontAndBackStencilRef), RV_MIRROR(RSSetDepthBias), RV_MIRROR(IASetIndexBufferStripCutValue),
    RV_MIRROR(SetProgram), RV_MIRROR(DispatchGraph),
};

// ---- Reset and Close: the mirror's life ------------------------------------------------------------------

using PFN_Reset = HRESULT(STDMETHODCALLTYPE*)(List*, ID3D12CommandAllocator*, ID3D12PipelineState*);
using PFN_Close = HRESULT(STDMETHODCALLTYPE*)(List*);
std::atomic<PFN_Reset> g_reset{nullptr};
std::atomic<PFN_Close> g_close{nullptr};
SafetyHookInline g_resetHook, g_closeHook;

template <typename F>
F Wait(const std::atomic<F>& a) {
    F f = a.load(std::memory_order_acquire);
    while (!f) {
        YieldProcessor();
        f = a.load(std::memory_order_acquire);
    }
    return f;
}

// A detached mirror goes back to the pool once nothing pins it. g_poolMutex held.
void DetachLocked(Mirror* m) {
    m->owner = nullptr;
    m->recording = false;
    if (m->pins == 0) g_free.push_back(m);
}

// A free mirror whose last replay is done. g_poolMutex held. nullptr: none.
Mirror* TakeFreeLocked() {
    ID3D12Fence* asked = nullptr;  // all wait for one fence of ours: read once
    uint64_t done = 0;
    for (size_t i = 0; i < g_free.size(); ++i) {
        Mirror* m = g_free[i];
        if (m->fence) {
            if (m->fence != asked) {
                asked = m->fence;
                done = ID3D12Fence_GetCompletedValue(asked);
            }
            if (done < m->freeAt) continue;
        }
        g_free.erase(g_free.begin() + static_cast<ptrdiff_t>(i));
        return m;
    }
    return nullptr;
}

// A new mirror, closed. g_poolMutex NOT held: the other threads record meanwhile. nullptr: the cap, or Direct3D refused.
Mirror* Make(List* like) {
    {
        std::lock_guard lock(g_poolMutex);
        if (g_all.size() >= kMaxMirrors) return nullptr;
    }
    ID3D12Device* device = nullptr;
    if (FAILED(ID3D12GraphicsCommandList10_GetDevice(like, IID_ID3D12Device, reinterpret_cast<void**>(&device))) ||
        !device)
        return nullptr;
    auto* m = new Mirror;
    HRESULT hr = ID3D12Device_CreateCommandAllocator(device, D3D12_COMMAND_LIST_TYPE_DIRECT, IID_ID3D12CommandAllocator,
                                                     reinterpret_cast<void**>(&m->alloc));
    if (SUCCEEDED(hr))
        hr = ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, m->alloc, nullptr,
                                            IID_ID3D12GraphicsCommandList10, reinterpret_cast<void**>(&m->list));
    ID3D12Device_Release(device);
    if (FAILED(hr) || !m->list) {
        if (m->alloc) ID3D12CommandAllocator_Release(m->alloc);
        delete m;
        static std::atomic<int> logged{0};
        if (logged.fetch_add(1) < 3) Log("native: could not make a mirror list (0x%08X)", static_cast<unsigned>(hr));
        return nullptr;
    }
    Wait(g_close)(m->list);  // made open: closed until its first use
    std::lock_guard lock(g_poolMutex);
    g_all.push_back(m);
    g_byList[m->list] = m;
    g_made.fetch_add(1, std::memory_order_relaxed);
    return m;
}

HRESULT STDMETHODCALLTYPE HkReset(List* self, ID3D12CommandAllocator* alloc, ID3D12PipelineState* pso) {
    const PFN_Reset reset = Wait(g_reset);
    const HRESULT hr = reset(self, alloc, pso);
    if (t_mine.ownLists > 0) return hr;
    if (const PaletteEvent watch = g_watchEvent.load(std::memory_order_relaxed)) watch(self, kPalReset, reinterpret_cast<uint64_t>(pso), 0, 0);
    if (const IconEvent icons = g_iconEvent.load(std::memory_order_relaxed)) icons(self, kIconReset, {reinterpret_cast<uint64_t>(pso)});
    if (const WreckEvent wreck = g_wreckEvent.load(std::memory_order_relaxed)) wreck(self, kWreckReset, {reinterpret_cast<uint64_t>(pso)});
    if (const PaletteEvent fn = g_paletteEvent.load(std::memory_order_relaxed)) {
        fn(self, kPalReset, 0, 0, 0);
        fn(self, kPalPipeline, reinterpret_cast<uint64_t>(pso), 0, 0);
    }
    GameList* g = GameOf(self);
    if (!g && (!g_on.load(std::memory_order_relaxed) || FAILED(hr))) return hr;
    // Asked every time: a list freed by the game may have left its address to one of another type.
    const bool direct = ID3D12GraphicsCommandList10_GetType(self) == D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (!g) {
        if (!direct) return hr;
        g = Find(self, true);
        t_mine.list = self;
        t_mine.game = g;
    }
    const bool wanted = SUCCEEDED(hr) && direct && g_on.load(std::memory_order_relaxed);
    const uint32_t cutAt = wanted && g->inFrame.load(std::memory_order_relaxed) ? g_cutAt.load(std::memory_order_acquire) : 0;
    g->cut.Reset(cutAt ? g_cuts[cutAt] : nstereo::EyeCut{});
    Mirror* m = nullptr;
    {
        std::lock_guard lock(g_poolMutex);
        if (Mirror* old = g->current.exchange(nullptr, std::memory_order_acq_rel)) DetachLocked(old);
        if (wanted) m = TakeFreeLocked();
    }
    if (!wanted) return hr;
    if (!m) m = Make(self);
    if (!m) {
        g_noFree.fetch_add(1, std::memory_order_relaxed);
        return hr;
    }
    // Nobody else knows it now. Giving its allocator's memory back can take long: without the pool's lock, which every list's
    // Reset and Close, each submit and the Present need.
    if (FAILED(ID3D12CommandAllocator_Reset(m->alloc)) || FAILED(reset(m->list, m->alloc, pso))) {
        std::lock_guard lock(g_poolMutex);
        g_free.push_back(m);
        return hr;
    }
    m->notes.Begin();
    if (const NoteHooks* hooks = g_noteHooks.load(std::memory_order_relaxed)) hooks->begin(m->list);
    m->recording = true;
    m->closed = false;
    m->owner = g;
    g->current.store(m, std::memory_order_release);
    g_recordings.fetch_add(1, std::memory_order_relaxed);
    return hr;
}

HRESULT STDMETHODCALLTYPE HkClose(List* self) {
    const PFN_Close close = Wait(g_close);
    const HRESULT hr = close(self);
    if (t_mine.ownLists > 0) return hr;
    GameList* g = GameOf(self);
    if (!g) return hr;
    Mirror* m = g->current.load(std::memory_order_acquire);
    if (!m) return hr;
    if (m->recording) {
        const HRESULT h2 = close(m->list);
        if (const NoteHooks* hooks = g_noteHooks.load(std::memory_order_relaxed)) hooks->closed(m->notes);
        g_calls.fetch_add(m->calls, std::memory_order_relaxed);
        g_extraCycles.fetch_add(m->cycles, std::memory_order_relaxed);
        m->calls = m->cycles = 0;
        std::lock_guard lock(g_poolMutex);
        m->recording = false;
        m->closed = SUCCEEDED(h2) && SUCCEEDED(hr);
    } else if (SUCCEEDED(hr)) {
        // It was open, and not by a Reset we saw: a new list at a freed one's address (they are made open). What `m` holds is
        // the freed one's.
        std::lock_guard lock(g_poolMutex);
        m->closed = false;
    }
    return hr;
}

bool Allowed(void* target, const char* what) {
    HMODULE mod = nullptr;
    char name[MAX_PATH] = {};
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCSTR>(target), &mod) ||
        !mod) {
        Log("native: mirror: %s at %p is in no module: NOT hooked", what, target);
        return false;
    }
    char path[MAX_PATH] = {};
    GetModuleFileNameA(mod, path, MAX_PATH);
    std::strncpy(name, hooktarget::BaseName(path), MAX_PATH - 1);
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (hooktarget::InsideImage(reinterpret_cast<uintptr_t>(target), base, nt->OptionalHeader.SizeOfImage) ||
        !hooktarget::AllowedModule(name, winmodule::FromWindows(target))) {
        Log("native: mirror: %s at %p is in %s: NOT hooked (only the D3D12 runtime; never the game's exe)", what, target,
            name);
        return false;
    }
    return true;
}

}  // namespace

OwnLists::OwnLists() { ++t_mine.ownLists; }
OwnLists::~OwnLists() { --t_mine.ownLists; }
PassOn::PassOn() { ++t_mine.passOn; }
PassOn::~PassOn() { --t_mine.passOn; }

bool Install(void* devicePtr) {
    if (g_installed.exchange(true)) return true;
    auto* device = static_cast<ID3D12Device*>(devicePtr);
    ID3D12CommandAllocator* alloc = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    if (FAILED(ID3D12Device_CreateCommandAllocator(device, D3D12_COMMAND_LIST_TYPE_DIRECT, IID_ID3D12CommandAllocator,
                                                   reinterpret_cast<void**>(&alloc))) ||
        FAILED(ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc, nullptr,
                                              IID_ID3D12GraphicsCommandList, reinterpret_cast<void**>(&list)))) {
        Log("native: mirror: no command list to find the methods: mirror recording is OFF");
        if (alloc) ID3D12CommandAllocator_Release(alloc);
        return false;
    }
    // The newest list interface the runtime has: its vtable's size bounds the slots hooked.
    struct Version {
        const IID* iid;
        size_t slots;
        int n;
    };
    const Version versions[] = {
        {&IID_ID3D12GraphicsCommandList10, sizeof(ID3D12GraphicsCommandList10Vtbl) / sizeof(void*), 10},
        {&IID_ID3D12GraphicsCommandList9, sizeof(ID3D12GraphicsCommandList9Vtbl) / sizeof(void*), 9},
        {&IID_ID3D12GraphicsCommandList8, sizeof(ID3D12GraphicsCommandList8Vtbl) / sizeof(void*), 8},
        {&IID_ID3D12GraphicsCommandList7, sizeof(ID3D12GraphicsCommandList7Vtbl) / sizeof(void*), 7},
        {&IID_ID3D12GraphicsCommandList6, sizeof(ID3D12GraphicsCommandList6Vtbl) / sizeof(void*), 6},
        {&IID_ID3D12GraphicsCommandList5, sizeof(ID3D12GraphicsCommandList5Vtbl) / sizeof(void*), 5},
        {&IID_ID3D12GraphicsCommandList4, sizeof(ID3D12GraphicsCommandList4Vtbl) / sizeof(void*), 4},
        {&IID_ID3D12GraphicsCommandList1, sizeof(ID3D12GraphicsCommandList1Vtbl) / sizeof(void*), 1},
    };
    size_t slots = sizeof(ID3D12GraphicsCommandListVtbl) / sizeof(void*);
    int version = 0;
    void** vt = *reinterpret_cast<void***>(list);
    for (const Version& v : versions) {
        void* q = nullptr;
        if (SUCCEEDED(ID3D12GraphicsCommandList_QueryInterface(list, *v.iid, &q)) && q) {
            vt = *reinterpret_cast<void***>(q);
            static_cast<IUnknown*>(q)->lpVtbl->Release(static_cast<IUnknown*>(q));
            slots = v.slots;
            version = v.n;
            break;
        }
    }
    // Reset and Close first: their detours make and close the mirrors.
    const size_t resetSlot = offsetof(VT, Reset) / sizeof(void*), closeSlot = offsetof(VT, Close) / sizeof(void*);
    bool ok = Allowed(vt[resetSlot], "Reset") && Allowed(vt[closeSlot], "Close");
    if (ok) {
        g_resetHook = safetyhook::create_inline(vt[resetSlot], reinterpret_cast<void*>(&HkReset));
        g_closeHook = safetyhook::create_inline(vt[closeSlot], reinterpret_cast<void*>(&HkClose));
        ok = g_resetHook && g_closeHook;
        if (ok) {
            g_reset.store(g_resetHook.original<PFN_Reset>(), std::memory_order_release);
            g_close.store(g_closeHook.original<PFN_Close>(), std::memory_order_release);
        }
    }
    size_t hooked = ok ? 2 : 0, skipped = 0, failed = 0;
    std::vector<void*> seen = {vt[resetSlot], vt[closeSlot]};
    for (const Method& m : kMethods) {
        if (!ok) break;
        if (m.slot >= slots) {
            ++skipped;  // a newer interface than the runtime's: the game cannot call it
            continue;
        }
        void* target = vt[m.slot];
        bool dup = false;
        for (void* s : seen) dup |= s == target;
        if (dup) {
            ++skipped;  // two slots, one function (already forwarded)
            continue;
        }
        seen.push_back(target);
        if (!Allowed(target, m.name) || !m.install(target)) {
            ++failed;
            Log("native: mirror: %s could not be hooked", m.name);
        } else {
            ++hooked;
            if (m.slot == kSlotSetRts || m.slot == kSlotClearRtv) g_targetHooks.fetch_add(1, std::memory_order_release);
        }
    }
    ID3D12GraphicsCommandList_Close(list);
    ID3D12GraphicsCommandList_Release(list);
    ID3D12CommandAllocator_Release(alloc);
    g_hooked.store(hooked);
    if (!ok || failed) {
        Log("native: mirror recording: %zu methods hooked, %zu FAILED (Reset/Close %s): a frame whose lists use an "
            "unmirrored method would replay wrong; mirroring stays OFF",
            hooked, failed, ok ? "ok" : "NOT hooked");
        g_on.store(false);
        g_installed.store(ok);
        return false;
    }
    Log("native: mirror recording installed: %zu methods of ID3D12GraphicsCommandList%d hooked in D3D12Core.dll "
        "(%zu newer or shared slots skipped); every DIRECT list's commands are also recorded into a list of ours",
        hooked, version, skipped);
    return true;
}

bool Installed() { return g_installed.load(std::memory_order_acquire) && g_hooked.load() > 0; }

void SetNoteHooks(const NoteHooks* hooks) { g_noteHooks.store(hooks, std::memory_order_release); }

void SetTargetHooks(TargetRedirect redirect, ClearObserver cleared, DrawObserver drawn) {
    g_redirect.store(redirect, std::memory_order_release);
    g_cleared.store(cleared, std::memory_order_release);
    g_drawn.store(drawn, std::memory_order_release);
}

void SetDrawEvent(DrawEvent fn) { g_drawEvent.store(fn, std::memory_order_release); }

void SetPaletteEvent(PaletteEvent fn) { g_paletteEvent.store(fn, std::memory_order_release); }
void SetWatchEvent(PaletteEvent fn) { g_watchEvent.store(fn, std::memory_order_release); }
void SetTextureWritten(TextureWritten fn) { g_textureWritten.store(fn, std::memory_order_release); }
void SetIconEvent(IconEvent fn) { g_iconEvent.store(fn, std::memory_order_release); }
void SetWreckEvent(WreckEvent fn) { g_wreckEvent.store(fn, std::memory_order_release); }

void SetCut(const nstereo::EyeCut& cut, TargetSizeFn size) {
    g_targetSize.store(size, std::memory_order_release);
    const uint32_t at = g_cutAt.load(std::memory_order_relaxed);
    if (at ? g_cuts[at].Same(cut) : !cut.On()) return;
    if (!cut.On()) {
        g_cutAt.store(0, std::memory_order_release);
        return;
    }
    static uint32_t last = 0;  // the slot written last: a reader may still be copying it
    last = last % (kCuts - 1) + 1;
    g_cuts[last] = cut;
    g_cutAt.store(last, std::memory_order_release);
}

bool TargetHooksInstalled() { return g_targetHooks.load(std::memory_order_acquire) == 2; }

void SetOn(bool on) { g_on.store(on && Installed(), std::memory_order_release); }

void* Take(void* gameList) {
    GameList* g = Find(gameList, false);
    if (!g) return nullptr;
    g->inFrame.store(true, std::memory_order_relaxed);
    std::lock_guard lock(g_poolMutex);
    Mirror* m = g->current.load(std::memory_order_acquire);
    if (!m || !m->closed || m->recording) return nullptr;
    ++m->pins;
    return m->list;
}

namespace {
Mirror* MirrorOfList(void* list) {
    const auto it = g_byList.find(list);
    return it != g_byList.end() ? it->second : nullptr;
}
}  // namespace

void NotesOf(void* const* mirrors, size_t n, const nstereo::ListNotes** out) {
    std::lock_guard lock(g_poolMutex);
    for (size_t i = 0; i < n; ++i) {
        const Mirror* m = MirrorOfList(mirrors[i]);
        out[i] = m ? &m->notes : nullptr;
    }
}

void Release(void* const* mirrors, size_t n, void* fence, uint64_t value) {
    std::lock_guard lock(g_poolMutex);
    for (size_t i = 0; i < n; ++i) {
        Mirror* m = MirrorOfList(mirrors[i]);
        if (!m || m->pins <= 0) continue;
        --m->pins;
        m->fence = static_cast<ID3D12Fence*>(fence);
        if (value > m->freeAt) m->freeAt = value;
        if (m->pins == 0 && !m->owner) g_free.push_back(m);
    }
}

void Drop(void* const* mirrors, size_t n) {
    std::lock_guard lock(g_poolMutex);
    for (size_t i = 0; i < n; ++i) {
        Mirror* m = MirrorOfList(mirrors[i]);
        if (!m || m->pins <= 0) continue;
        --m->pins;
        if (m->pins == 0 && !m->owner) g_free.push_back(m);
    }
}

Stats GetStats() {
    Stats s;
    s.hooked = g_hooked.load();
    s.mirrors = g_made.load();
    s.recordings = g_recordings.load();
    s.noFree = g_noFree.load();
    s.calls = g_calls.load(std::memory_order_relaxed);
    // Its rate, from the two clocks since the mod was loaded (constant on every processor the game runs on).
    const int64_t ticks = Ticks() - g_startTicks;
    const uint64_t cycles = __rdtsc() - g_startCycles;
    s.extraTicks = cycles ? static_cast<uint64_t>(static_cast<double>(g_extraCycles.load(std::memory_order_relaxed)) *
                                                  static_cast<double>(ticks) / static_cast<double>(cycles))
                          : 0;
    return s;
}

}  // namespace rv::listmirror
