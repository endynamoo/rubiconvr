#pragma once

// The VR UI's split (docs/VR-UI.md 2): the game draws its HUD and menus into a render target of their own (the
// UI target, cleared to 0,0,0,1 each frame, ui/UiPass.h) and composites it over the scene. With the split on,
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
// its passes, changing nothing; `on` splits. Without the file nothing here does anything.

#include <d3d12.h>

#include <cstdint>
#include <string>

#include "ui/UiPass.h"

namespace rv::uisplit {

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

// ---- From the D3D12 hooks (any thread; with native stereo, from the list mirror's and the probe's detours) ----
// Device::CreateRenderTargetView: which resource (and view format) a descriptor names.
void OnCreateRtv(ID3D12Resource* resource, const D3D12_RENDER_TARGET_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE h);
// List::ClearRenderTargetView, after the game's own clear: learns the UI target; while splitting, clears our
// texture too (through the list, so a mirror records it).
void OnClearRtv(ID3D12GraphicsCommandList* list, D3D12_CPU_DESCRIPTOR_HANDLE h, const FLOAT color[4], UINT rects);
// List::OMSetRenderTargets, before the game's call: true when the bind must go to our texture; `out` then
// holds the one handle to pass instead (n is 1; the single-range flag means nothing for one handle). `dsv` is
// the game's depth-stencil argument (only counted, for the log).
bool RedirectTargets(UINT n, const D3D12_CPU_DESCRIPTOR_HANDLE* handles, const D3D12_CPU_DESCRIPTOR_HANDLE* dsv,
                     D3D12_CPU_DESCRIPTOR_HANDLE* out);
// Whether `resource` is a learned UI target (for the stereo replay: those passes need not run again).
bool IsUiResource(const void* resource);

// ---- From the Present hook (render/PresentHook.cpp), before the game's Present ----
// Learns the output size; while splitting, copies our texture into a free slot on `queue` (the present queue,
// where the UI lists ran). Never waits.
void OnPresent(ID3D12Resource* backbuffer, ID3D12CommandQueue* queue);
// ResizeBuffers: waits (at most `ms`) for our copies on the game's queue; the UI target is learned again.
bool Drain(unsigned ms);

// ---- The XR thread (as render/FrameCopy.h) ----
struct Image {
    int slot = -1;
    ID3D12Resource* texture = nullptr;  // in D3D12_RESOURCE_STATE_COMMON
    uint32_t width = 0, height = 0;
    int64_t format = 0;  // DXGI_FORMAT of the UI target's view
    uint64_t sequence = 0;
};
bool TakeNewest(uint64_t shown, Image* out);
void DoneReading(int slot, uint64_t xrFenceValue);
void SetReadFence(ID3D12Fence* fence);

struct Stats {
    uint64_t uiClears = 0;    // UI clears seen
    uint64_t redirects = 0;   // binds sent to our texture
    uint64_t uiBinds = 0;     // binds of the UI target seen (redirected or not)
    uint64_t uiBindsDs = 0;   // of which with a depth-stencil bound
    uint64_t copies = 0;      // UI images copied for the headset
    uint64_t skipped = 0;     // not copied (no free slot, or a failure)
    uint64_t presents = 0;
};
Stats GetStats();

}  // namespace rv::uisplit
