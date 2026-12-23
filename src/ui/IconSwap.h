#pragma once

// The buttons of the VR controllers where the game draws an Xbox button (docs/BUTTON-ICONS.md; the owner, 2026-12-22: "We need to change
// the button icons to the icons of the OpenXR input").
//
// The game keeps such pictures in textures. Where they are is known by numbers (ui/IconTable.h). A texture of the right size and format is
// followed from the moment the game makes it; once the game has filled it, the places are read back from the graphics card, and where the
// bytes are the ones expected, ours are copied over them, in the texture's own format. So everything the game draws from it, in a flat menu
// and on the curved HUD, in both eyes, shows our pictures, and no draw, view or descriptor is touched: after the one copy it costs nothing.
// In play B and X trade places (input/PlayButtons.h): the few places whose picture differs are copied again when play begins or ends.
//
// Only the texture in the graphics card's memory: no file of the game's, nothing in its exe. The game's own bytes are kept, and put
// back when the switch says `off`.
//
// Switch: rubiconvr_icons.txt next to the game (ui/IconFind.h ParseSettings), its words read live: `on`, `off`, `probe` and `dump`
// (ui/IconProbe.h), `menu` / `play` (one meaning always), and places of its own. Without the file it is on (common/ShippedSwitches.h); with
// `off` in it, or named rubiconvr_icons.txt.off, as the game starts nothing here runs.
// Needs native stereo's hooks (rubiconvr_native.txt): they tell of textures, barriers and copies.

#include <d3d12.h>

#include <atomic>
#include <cstdint>

#include "ui/ButtonArt.h"
#include "ui/IconFind.h"

namespace rv::icons {

// Asked on the thread of the Present: whether the buttons the game shows are play's now (ui/IconContext.h), and which controllers there are.
void SetSources(bool (*play)(), buttonart::Family (*family)());

bool PlayNow();  // the first of the two, asked now

// From the loader's thread, before nsprobe::Start.
void Start();
// The same with the words given (the self-test): no file, no thread.
void StartWith(const Settings& s);
void Use(const Settings& s);  // live
Settings Now();

inline std::atomic<bool> g_armed{false};
inline bool Armed() { return g_armed.load(std::memory_order_relaxed); }

// ---- From the hooks (render/NsProbe.cpp, render/ListMirror.cpp), any thread ----
// A resource the game made, and the state it starts in.
void OnResourceMade(IUnknown* made, uint32_t state);
inline void OnResource(IUnknown* made, uint32_t state) {
    if (Armed()) OnResourceMade(made, state);
}
void OnBarriers(UINT n, const D3D12_RESOURCE_BARRIER* b);
inline void OnBarrier(UINT n, const D3D12_RESOURCE_BARRIER* b) {
    if (Armed()) OnBarriers(n, b);
}
void OnTextureWritten(void* texture);
// A layout as a state: COMMON's is the same, the others are not told apart (the game was not seen to use them).
inline uint32_t StateOf(D3D12_BARRIER_LAYOUT layout) { return layout == D3D12_BARRIER_LAYOUT_COPY_DEST ? kCopyDest : 0; }

// ---- From the Present hook, before native stereo's, on the game's queue ----
void OnPresent(ID3D12Resource* backbuffer, ID3D12CommandQueue* queue);

struct Stats {
    uint32_t textures = 0;  // followed now
    uint32_t known = 0;     // places whose bytes are the ones expected
    uint32_t shown = 0;     // of these, with a picture of ours
    uint64_t copies = 0;    // command lists of ours: reads and writes
};
Stats GetStats();

// This thread is making something of ours: what the hooks tell of it is not the game's.
class Ours {
public:
    Ours();
    ~Ours();
    Ours(const Ours&) = delete;
    Ours& operator=(const Ours&) = delete;
    static bool Here();
};

}  // namespace rv::icons
