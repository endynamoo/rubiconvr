#pragma once

// M1, "the game on a flat screen in the headset": an OpenXR session on the game's own D3D12 device,
// and each headset frame the game's newest image on ONE flat quad layer ~2.5 m ahead
// (xr/ScreenMath.h), at the headset's rate. No stereo, no head tracking of the game's camera
// (DESIGN.md section 6, M1). The session also carries the VR controls' actions (xr/XrInput.h).
//
// Adapted from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author), src/xr/HeadTracking.cpp
// at commit 088f0ed6b: TryCreateSession, CreateSession, CreateSwapchain, PumpEvents, ThreadMain,
// HeadsetQueue, WaitForDevice, Check/ResultName, Start/Stop. Everything of Tsushima's (its camera,
// body, input, ViGEm, PadInject, HUD) is left out.

namespace rv::xrscreen {

// rubiconvr_flat.txt next to the game's exe: the VR screen is off and nothing is hooked; the game
// plays flat with the mod still installed. Delete the file to have the headset back.
inline constexpr const wchar_t* kFlatFile = L"rubiconvr_flat.txt";

// From the loader's thread: reads the switch, hooks DXGI (render/PresentHook.h) and starts the XR
// thread. Returns false when the switch keeps the mod flat or the hooks failed.
bool Start();
void Stop();

// The headset session's newest state as an XrSessionState number (4 visible, 5 focused; 0 with no
// session), for the background focus (platform/BackgroundFocus.h). Any thread.
int SessionState();

}  // namespace rv::xrscreen
