#pragma once

// The VR UI's split (docs/VR-UI.md 2): the game draws its HUD and menus into a render target of their own (the
// UI target; ui/UiJudge.h tells it from the scene's targets) and composites it over the scene. With the split on,
// every bind of the UI target is redirected to a texture of ours (the same size and format, kept in
// RENDER_TARGET), and the game's clear is done on both: the game's own UI target stays empty, so its composite
// is the scene alone (the eye images are UI-free) and the UI is in our texture, exact (no "after minus before").
// At each Present our texture is copied into a ring of slots (render/FrameRing.h's rules) for the XR thread,
// which draws it onto one flat quad layer (xr/XrUi.cpp).
//
// The hook side is separate (ui/UiHooks.h, by ui/UiPass.h PlanHooks): its own hooks in D3D12Core.dll, or, with
// native stereo, the list mirror's detours (render/ListMirror.h SetTargetHooks) call RedirectTargets and OnClearRtv
// BEFORE the mirror records, and the probe's detour calls OnCreateRtv; the right eye's replay then draws the UI
// into our texture again, after the Present's copy (harmless), never into the game's UI target. docs/VR-UI.md 5.
//
// Switch: rubiconvr_vr_ui.txt next to the game (ui/UiPass.h ParseConfig): `watch` finds the UI target and logs
// what each candidate does, changing nothing; `on` splits; `dump` (live, each save of the file with it) writes the
// HUD's texture and the back buffer to PNG. Without the file nothing here does anything.
//
// The safety net (ui/SceneWatch.h): while the split runs, a few texels of the back buffer are looked at; when they
// stay the same while the scene is drawn and the camera moves, the split is off for the session.

#include <d3d12.h>

#include <cstdint>
#include <string>

#include "ui/ReticleSplit.h"
#include "ui/UiPass.h"

namespace rv::uisplit {

// The camera the mod wrote for an image: its place (rows right, up, forward, position) and what the image covers.
struct Camera {
    const float* world = nullptr;
    ui::Tangents view;
};

// From the loader's thread: reads the switch (logged). The hooks are ui/UiHooks.cpp's.
void Configure(const std::wstring& exeDir);
const ui::Config& Settings();
// The switch file's full path (empty before Configure): the XR thread re-reads its layout words live (xr/XrUi.cpp).
const std::wstring& ConfigPath();
bool Enabled();  // watch or on

// The XR thread, every headset frame: whether the UI layer can show the UI. The split runs only while it is
// called with true at least every 0.5 s (no GPU work for nothing, and the monitor keeps the game's own HUD while
// the headset is off or paused).
void SetWanted(bool on);
// The game's UI really goes to our texture now (the split runs, the UI target is known): when false, the HUD and
// the menus are in the game's image.
bool Splitting();

// ---- From the D3D12 hooks (any thread; with native stereo, from the list mirror's and the probe's detours) ----
// Device::CreateRenderTargetView: which resource (and view format) a descriptor names.
void OnCreateRtv(ID3D12Resource* resource, const D3D12_RENDER_TARGET_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE h);
// CopyDescriptors*: `n` RTVs from `src` to `dst`, `increment` bytes apart.
void OnCopyRtvs(UINT n, D3D12_CPU_DESCRIPTOR_HANDLE dst, D3D12_CPU_DESCRIPTOR_HANDLE src, UINT increment);
// List::ClearRenderTargetView, after the game's own clear: evidence (ui/UiJudge.h); while splitting, the UI target's
// clear is done on our texture too (through the list, so a mirror records it).
void OnClearRtv(ID3D12GraphicsCommandList* list, D3D12_CPU_DESCRIPTOR_HANDLE h, const FLOAT color[4], UINT rects);
// List::OMSetRenderTargets, before the game's call: evidence; true when the bind must go to our texture: `out` then
// holds the one handle to pass instead (n is 1; the single-range flag means nothing for one handle). `range`: the
// handles are one range from handles[0]. `dsv`: the game's depth-stencil argument (nullptr: none).
bool RedirectTargets(const void* list, UINT n, const D3D12_CPU_DESCRIPTOR_HANDLE* handles, bool range,
                     const D3D12_CPU_DESCRIPTOR_HANDLE* dsv, D3D12_CPU_DESCRIPTOR_HANDLE* out);
// List::Draw*: evidence (one compare when the list draws into no candidate).
void OnDraw(const void* list);
// What the list this thread records draws into now is the UI's target, the game's or ours (the button icons' probe, ui/IconProbe.h).
bool DrawsUi(const void* list);
// Our texture with the UI in it, in RENDER_TARGET; nullptr while the split is not running. The caller lets go of it.
ID3D12Resource* OurTexture();

// ---- From the Present hook (render/PresentHook.cpp), before the game's Present ----
// The frame's end for the evidence; the output's size; while splitting, copies our texture into a free slot on
// `queue` (the present queue, where the UI lists ran) and looks at the back buffer (the safety net). Never waits.
// `camera`: the one the mod wrote for this image, nullptr: none.
void OnPresent(ID3D12Resource* backbuffer, ID3D12CommandQueue* queue, const Camera* camera);
// ResizeBuffers: waits (at most `ms`) for our copies on the game's queue; the UI target is learned again.
bool Drain(unsigned ms);

// ---- The XR thread (as render/FrameCopy.h) ----
struct Image {
    int slot = -1;
    ID3D12Resource* texture = nullptr;  // in D3D12_RESOURCE_STATE_COMMON
    uint32_t width = 0, height = 0;
    int64_t format = 0;  // DXGI_FORMAT of the UI target's view
    uint64_t sequence = 0;
    // For the reticle's own layer (ui/ReticleSplit.h).
    bool scene = false;      // the game drew its scene for this image (a menu over the game stops it)
    ui::Tangents view;       // what the picture under it covers; not Known(): no camera of ours
    ui::LockMark lock;       // where the locked enemy, and the reticle with it, is in it
};
bool TakeNewest(uint64_t shown, Image* out);
void DoneReading(int slot, uint64_t xrFenceValue);
void SetReadFence(ID3D12Fence* fence);

// The Present thread, after OnPresent and before anything is drawn again: the display's image of this very frame, our texture itself, in
// RENDER_TARGET (slot -1, nothing to give back). False: the split does not run, or nothing was drawn into it.
bool FrameImage(Image* out);

struct Stats {
    uint64_t uiClears = 0;    // clears of the UI target
    uint64_t uiBinds = 0;     // binds of the UI target that could go to our texture
    uint64_t redirects = 0;   // binds sent there
    uint64_t copies = 0;      // UI images copied for the headset
    uint64_t skipped = 0;     // not copied (no free slot, or a failure)
    uint64_t presents = 0;
};
Stats GetStats();

}  // namespace rv::uisplit
