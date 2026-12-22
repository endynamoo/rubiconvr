#pragma once

// The VR controls into the game (the owner, 2026-12-21: "Let's get OpenXR working so we just skip
// over the gamepad emulation"), and the probe that tells which input API the game reads.
//
// Hooks only in system and Steam DLLs, never in armoredcore6.exe (Arxan; render/HookTarget.h
// AllowedInputModule), and never a write into the game's memory:
// - Route A, Steam Input: ISteamInput006's methods in steamclient64.dll (found through
//   steam_api64.dll's flat thunks, input/InputRoute.h): the game's digital and analogue action data
//   answered from the VR pad, and a controller reported when none is connected.
// - Route B, XInput: XInputGetState(/Ex, ordinal 100) and XInputGetCapabilities in each xinput DLL
//   the game has loaded: user 0 answered from the VR pad, merged with a real pad.
// - The probe (rubiconvr_input_probe.txt): the counts of all of the above and of DirectInput's
//   GetDeviceState/GetDeviceData per device kind, logged once a second.
// The route is chosen each second from those counts (input/InputRoute.h Choose); switch files
// force one or turn the VR controls off.

namespace rv::inputhooks {

// From the loader's thread, after the VR screen's start. `vrScreenOn`: the XR session (and so the
// VR controls) can exist; without it only the probe runs, if its switch is there.
void Start(bool vrScreenOn);
void Stop();

}  // namespace rv::inputhooks
