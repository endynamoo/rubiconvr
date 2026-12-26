#pragma once

// Native stereo, step 2's fix (docs/NATIVE-STEREO-RESEARCH.md 8h): MIRROR RECORDING. run11 showed the game resets
// and re-records its command lists before the frame's Present (every frame skipped: "a list re-recorded"), so
// the lists cannot be run again at Present. Instead, every command the game records into a DIRECT command list
// is also recorded into a list of ours (its mirror): the same method, the same arguments, right after the
// game's. A mirror is never reset by the game, so the frame's mirrors can run again at Present (the replay,
// render/NsReplay.cpp), and they are reused only after our fence says the replay is done.
//
// Hooks: every recording method of ID3D12GraphicsCommandList (up to the newest version the runtime has), inline
// in D3D12Core.dll (render/HookTarget.h), installed after the probe's own list hooks, so the probe and the
// replay's records see the mirror's calls too. Nothing in the game's exe. No D3D12 types in this header.

#include <cstddef>
#include <cstdint>

namespace rv::nstereo {
struct EyeCut;      // nstereo/EyeCut.h
struct ListNotes;   // nstereo/ListNotes.h
struct RootLayout;  // nstereo/BoundPlaces.h
}  // namespace rv::nstereo

namespace rv::listmirror {

// Hooks the list methods, once (`device`: the game's ID3D12Device*). False: not installed (logged).
bool Install(void* device);
bool Installed();
// Mirror the recordings that start (Reset) from now on.
void SetOn(bool on);

// At ExecuteCommandLists: the closed mirror of `gameList`'s current recording (an ID3D12CommandList* of ours),
// pinned until Release or Drop. nullptr: none (recorded before mirroring was on, not a DIRECT list, not closed).
void* Take(void* gameList);
// After the replay is queued: free once `fence` (an ID3D12Fence*) reaches `value`.
void Release(void* const* mirrors, size_t n, void* fence, uint64_t value);
// Taken but not replayed (the frame was skipped).
void Drop(void* const* mirrors, size_t n);

// What each mirror's list does (its transitions, passes, and what it binds by address) is noted while it is recorded, in notes of
// its own (nstereo/ListNotes.h): written by the thread that records the game's list, with no lock and nothing shared.
// The notes of mirrors that Take gave and that are still pinned (`out`: one for each).
void NotesOf(void* const* mirrors, size_t n, const nstereo::ListNotes** out);
// What the notes need from the replay, called on the recording threads:
struct NoteHooks {
    // The tables of a root signature (an ID3D12RootSignature*). nullptr: not known.
    const nstereo::RootLayout* (*layout)(uint64_t signature);
    // A mirror starts to record (its notes are empty).
    void (*begin)(void* mirrorList);
    // OMSetRenderTargets: how many render targets, the first one's CPU descriptor (0: none) and the depth target's (0: none).
    // `ui`: the VR UI's split sent it to its own texture (SetTargetHooks).
    void (*targets)(void* mirrorList, nstereo::ListNotes* notes, unsigned count, uint64_t target0, uint64_t depth, bool ui);
    // A mirror is recorded to its end: its counts, once.
    void (*closed)(const nstereo::ListNotes& notes);
    // OMSetRenderTargets with all its targets as the call has them (`temporal probe`; returns at once while it is off).
    // nullptr: not asked for.
    void (*all)(nstereo::ListNotes* notes, unsigned count, const uint64_t* targets, bool range, uint64_t depth, bool ui) = nullptr;
};
// `hooks` must live as long as the process. nullptr: no notes are taken (the default).
void SetNoteHooks(const NoteHooks* hooks);

// The VR UI's split (ui/UiSplit.h, docs/VR-UI.md 5) runs INSIDE these detours, before the mirror records, so the
// game's list and its mirror get the same commands and the replay never draws the HUD into an eye's image.
// - `redirect`: at every OMSetRenderTargets, before the game's call and the mirror's: the game's list, `n` targets'
//   CPU descriptors (`rtvs`; with `range` only the first is there: one range from it) and the depth target's (`dsv`,
//   0: none). True: bind the ONE target `*out` instead, in the game's list and its mirror alike (the notes say that
//   one too).
// - `cleared`: after every ClearRenderTargetView (the game's and the mirror's), with the game's list (an
//   ID3D12GraphicsCommandList*); a clear it issues through that list comes back through these detours, so the
//   mirror records it too.
// - `drawn`: at every DrawInstanced, DrawIndexedInstanced and ExecuteIndirect of the game's list.
// Called for every list, mirrored or not (and while mirroring is off). nullptr: none (the default).
using TargetRedirect = bool (*)(void* gameList, unsigned n, const uint64_t* rtvs, bool range, uint64_t dsv, uint64_t* out);
using ClearObserver = void (*)(void* gameList, uint64_t rtv, const float* color, unsigned rects);
using DrawObserver = void (*)(void* gameList);
void SetTargetHooks(TargetRedirect redirect, ClearObserver cleared, DrawObserver drawn);
// Whether OMSetRenderTargets and ClearRenderTargetView are both hooked here (the VR UI's split needs both).
bool TargetHooksInstalled();

// The part of the image an eye never sees is not drawn (nstereo/EyeCut.h, docs/GPU-COST.md): lists reset from now on set
// their scissors within `cut` for the passes into a target of its size, the game's list to the left eye's part, its
// mirror to the right's. Only lists that were in a frame before (Take). An EyeCut that is not On(): every pixel, as the game
// asked. One thread calls this (the Present's).
// `size`: a target's CPU descriptor -> its size (render/NsProbe.h TargetSize).
using TargetSizeFn = bool (*)(uint64_t handle, uint32_t* width, uint32_t* height);
void SetCut(const nstereo::EyeCut& cut, TargetSizeFn size);

// The head's draws (body/DrawHide.h, docs/HEAD-HIDE.md 9): told what every list binds for its draws, and asked
// before each DrawIndexedInstanced. True from kEvDrawIndexed: the draw is NOT forwarded, to the game's list or to
// its mirror, so neither eye draws it. Called for every list, mirrored or not, on the thread that records it
// (the game's): it must be cheap. nullptr: none (the default).
enum DrawEventKind : int {
    kEvTargets = 0,     // a = the number of render targets, b = the first one's CPU descriptor, c = the depth target's
    kEvRootSignature,   // the graphics root signature changed: the root arguments are gone
    kEvIndexBuffer,     // a = the index buffer's GPU address (0: none), b = its size in bytes
    kEvRootCbv,         // a = the root index, b = the buffer's GPU address (graphics only)
    kEvRootTable,       // a = the root index, b = the table's GPU descriptor handle (graphics only)
    kEvDrawIndexed,     // a = the index count, b = the first index, c = the instance count
    kEvDrawOther,       // DrawInstanced or ExecuteIndirect (counted only)
};
using DrawEvent = bool (*)(void* gameList, int kind, uint64_t a, uint64_t b, uint64_t c);
void SetDrawEvent(DrawEvent fn);

// The AC's bone palettes (render/Palette.h, docs/BONE-PALETTE.md): everything a list binds that a palette can come
// through, each draw and dispatch before it is recorded, and each buffer copy. Same rules as the head's draws: called
// for every list on the thread that records it, true from a draw leaves it out of both lists. nullptr: none.
enum PaletteEventKind : int {
    kPalReset = 0,      // the list starts again
    kPalTargets,        // as kEvTargets
    kPalPipeline,       // a = the pipeline state's pointer (its identity only)
    kPalGfxRootSig,     // a = the root signature's pointer
    kPalCmpRootSig,
    kPalIndexBuffer,    // a = the index buffer's GPU address
    kPalGfxCbv, kPalGfxSrv, kPalGfxTable,              // a = the root index, b = the GPU address or table handle
    kPalCmpCbv, kPalCmpSrv, kPalCmpUav, kPalCmpTable,  // the same for compute
    kPalDrawIndexed,    // a = the index count, b = the first index, c = the instance count
    kPalDraw,           // a = the vertex count, b = the first vertex, c = the instance count
    kPalDispatch,       // a, b, c = the groups
    kPalCopyBuffer,     // a = the destination's GPU address, b = the source's, c = the bytes
    kPalCopyResource,   // a = the destination's GPU address, b = the source's (0: textures), c = the source (ID3D12Resource*)
};
using PaletteEvent = bool (*)(void* gameList, int kind, uint64_t a, uint64_t b, uint64_t c);
void SetPaletteEvent(PaletteEvent fn);

// The sword's effect (effect/SwordEffect.h, docs/SWORD-EFFECT.md): a second one who hears the same events, before the first
// and never leaving out a draw (its answer is not looked at), and these three more. nullptr: none.
enum WatchEventKind : int {
    kWatchVertexBuffers = 100,  // a = the first slot, b = how many, c = the views (const D3D12_VERTEX_BUFFER_VIEW*; may be null)
    kWatchTopology,             // a = the primitive topology
    kWatchIndirect,             // an ExecuteIndirect
    kWatchMesh,                 // a DispatchMesh
};
void SetWatchEvent(PaletteEvent fn);

// The button icons (ui/IconSwap.h, docs/BUTTON-ICONS.md): told of every texture a list copies into (the ID3D12Resource*), before the copy.
using TextureWritten = void (*)(void* texture);
void SetTextureWritten(TextureWritten fn);
// Their probe (ui/IconProbe.h): what every list binds for its draws, and the draws. Only while the probe is asked for; nullptr: none.
enum IconEventKind : int {
    kIconReset = 0,     // a = the pipeline state's pointer
    kIconPipeline,      // a = the pipeline state's pointer
    kIconRootSig,       // a = the root signature's pointer (graphics, as all of these)
    kIconCbv,           // a = the root index, b = the GPU address
    kIconTable,         // a = the root index, b = the table's GPU descriptor handle
    kIconVertexBuffers, // a = the first slot, b = how many, c = the views (const D3D12_VERTEX_BUFFER_VIEW*; may be null)
    kIconIndexBuffer,   // a = the GPU address, b = the bytes, c = the DXGI_FORMAT
    kIconTopology,      // a = the primitive topology
    kIconDraw,          // a = the vertex count, b = the instances, c = the first vertex, e = the first instance
    kIconDrawIndexed,   // a = the index count, b = the instances, c = the first index, d = the base vertex (signed), e = the first instance
    kIconIndirect,      // an ExecuteIndirect
    kIconBarrier,       // the newer Barrier method, a = the groups (the older one is the native-stereo probe's hook)
};
struct IconArgs {
    uint64_t a = 0, b = 0, c = 0, d = 0, e = 0;
};
using IconEvent = void (*)(void* gameList, int kind, const IconArgs& args);
void SetIconEvent(IconEvent fn);

// The enemies' draws (wreck/EnemyMesh.h, docs/WRECK.md): everything a list binds for its draws, and each draw before it is recorded, on the
// thread that records it. True from a draw leaves it out of the game's list and of its mirror. nullptr: none.
enum WreckEventKind : int {
    kWreckReset = 0,      // a = the pipeline state's pointer
    kWreckTargets,        // a = the number of render targets, b = the first one's CPU descriptor, c = the depth target's
    kWreckPipeline,       // a = the pipeline state's pointer
    kWreckRootSig,        // a = the graphics root signature's pointer
    kWreckCbv, kWreckSrv, kWreckTable,  // a = the root index, b = the GPU address or the table's GPU handle (graphics)
    kWreckVertexBuffers,  // a = the first slot, b = how many, c = the views (const D3D12_VERTEX_BUFFER_VIEW*; may be null)
    kWreckIndexBuffer,    // a = the GPU address, b = the bytes, c = the DXGI_FORMAT
    kWreckTopology,       // a = the primitive topology
    kWreckPredication,    // a = the predicate's buffer (0: none)
    kWreckDrawIndexed,    // a = the index count, b = the instances, c = the first index, d = the base vertex (signed), e = the first instance
};
using WreckEvent = bool (*)(void* gameList, int kind, const IconArgs& args);
void SetWreckEvent(WreckEvent fn);

// While one is alive, what this thread records goes straight to Direct3D: a list of OURS drawn at Present (the reload's
// magazines) is not mirrored, not redirected by the VR UI and not looked at for the head or the palettes. Every use of
// that list, its Reset and Close included, must be inside one.
class OwnLists {
public:
    OwnLists();
    ~OwnLists();
    OwnLists(const OwnLists&) = delete;
    OwnLists& operator=(const OwnLists&) = delete;
};

// While one is alive, what this thread records into one of the game's lists goes into it and its mirror as always, and nobody who listens to
// the lists is told: the pieces of an enemy, drawn where its own draw was (SetWreckEvent). Drawing only: no targets, no clears.
class PassOn {
public:
    PassOn();
    ~PassOn();
    PassOn(const PassOn&) = delete;
    PassOn& operator=(const PassOn&) = delete;
};

struct Stats {
    uint64_t hooked = 0;      // methods hooked
    uint64_t mirrors = 0;     // mirror lists made
    uint64_t recordings = 0;  // recordings mirrored
    uint64_t noFree = 0;      // a recording not mirrored: none free and the cap reached
    // What mirroring adds to the game's recording threads: the calls mirrored (of closed lists), and the time
    // (QueryPerformanceCounter ticks) their second recording and the notes took, estimated from every 61st call of each mirror.
    uint64_t calls = 0;
    uint64_t extraTicks = 0;
};
Stats GetStats();

}  // namespace rv::listmirror
