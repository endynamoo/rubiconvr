#pragma once

// M1: finds the game's swap chain, its D3D12 command queue and device, and hooks Present, all in
// dxgi.dll (a system DLL), never in the game's executable (Arxan; render/HookTarget.h).
//
// Adapted from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
// src/platform/Probe.cpp at commit 088f0ed6b: InstallFactoryVtable, HookCreateSwapChain*,
// RememberPresentQueue, InstallSwapchainHooks, HookPresent/HookPresent1 and the recursion guard.

#include <d3d12.h>

#include <cstdint>

namespace rv::presenthook {

// Patches the DXGI factory's swap-chain creation (vtable slots 10, 15, 24, in dxgi.dll). Present
// and ResizeBuffers are hooked inline (in dxgi.dll) when the game makes its swap chain. Must run
// before the game makes it: the launcher loads the mod into the game started suspended. Installs once;
// later calls return the first one's result.
bool Install();

// The game's present queue (always DIRECT) and its device, once the swap chain is made; null
// before. Kept referenced for the session.
ID3D12CommandQueue* Queue();
ID3D12Device* Device();
// Whether a swap chain was seen.
bool SwapchainSeen();
// The window the game's swap chain presents to (null before it is made), and whether the swap chain
// was made windowed (the launcher writes ScreenMode WINDOW; platform/BackgroundFocus.h acts only then).
HWND Window();
bool MadeWindowed();
// Whether this thread is inside our Present detour (the mod's own submissions there are not the game's).
bool InPresent();

}  // namespace rv::presenthook
