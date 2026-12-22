#pragma once

// The game renders above the monitor's size (docs/RENDER-SIZE.md), only with
// rubiconvr_render_size.txt next to the game's exe (render/RenderSizeMath.h has its words). AC6
// caps its resolution to the monitor's; the mod tells the game, from system DLLs only (dxgi.dll's
// display modes and desktop rectangle, user32.dll's GetSystemMetrics and the desktop window's
// rectangle), that the monitor also takes the size the launcher wrote into GraphicsConfig.xml.
// Nothing in armoredcore6.exe is hooked or written (render/HookTarget.h). Without the switch nothing
// is hooked and every entry point returns at once.

#include <windows.h>

namespace rv::rendersize {

// From the loader's thread, first of the hooks: the launcher holds the game suspended until this
// has run (it waits for the ready event, ReadyEventName), so the game's first look at the monitor
// already sees the lies.
void Start();
bool Enabled();

// From the Present hook (render/PresentHook.cpp), before the game's CreateSwapChain or
// ResizeBuffers: with "swapchain" in the switch, the size to make the buffers at (true: changed).
bool SwapchainOverride(UINT* width, UINT* height);
// After it: what the game asked for, what was asked of DXGI and what DXGI made.
void NoteSwapchain(const char* how, UINT gameWidth, UINT gameHeight, UINT askedWidth, UINT askedHeight,
                   UINT madeWidth, UINT madeHeight);
// At each real Present: one summary of the lies 30 s after the first.
void OnPresent();

}  // namespace rv::rendersize
