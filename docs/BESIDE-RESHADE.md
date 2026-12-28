# Beside ReShade

[ReShade](https://reshade.me) is how most graphics mods get into this game, as its add-ons. It lies in the game's folder as `dxgi.dll` and
stands between the game and Direct3D: the game gets a device, queues, command lists and a swap chain of ReShade's, and each of them hands
on to the real one. Coral Eyes hooks the real ones. This page says how it finds them, and what is known.

**State (2026-12-28): the start-up is right, the right eye beside ReShade has not been seen in the headset yet.** 🧪

## What went wrong

v0.1.2 with ReShade 6.8.0 (full add-on support) in the game's folder, from its own log, game started and closed without a headset on:

| Hook | Landed in |
| --- | --- |
| The device's methods, the queue's, and the probe's list methods | ReShade's `dxgi.dll` |
| The list mirror's 77 methods | Windows' `D3D12Core.dll` |
| The factory's swap chain creation | ReShade's `dxgi.dll` |

Half on the wrapper, half on the runtime: the lists we record and the lists we see submitted are two different sets, so there is nothing to
replay for the right eye. Game, ReShade and mod started and closed without a fault all the same, so nobody would have known why.

Three reasons, each with its own fix:

1. **`D3D12CreateDevice` gives the wrapper.** `realdevice::Below` ([RealDevice.h](../src/platform/RealDevice.h)) asks for a fence through
   whatever device there is. A fence is not wrapped, and it names the runtime's device. That needs no knowledge of ReShade, and gives the
   same device back where nothing wraps.
2. **A name is not enough.** The guard of the hooks ([HookTarget.h](../src/render/HookTarget.h)) allowed `dxgi.dll`, and ReShade is one.
   Now `dxgi.dll` and `d3d12.dll` count only out of Windows' own folder ([WindowsModule.h](../src/platform/WindowsModule.h)), as
   `dinput8.dll` did before. The same for loading: `LoadLibraryEx("dxgi.dll")` gives the module of that name that is there already, so
   Windows' one is asked for by its full path.
3. **A texture names the wrapper as its device,** the back buffer too. Every place that asks a Direct3D object for its device goes through
   `realdevice::Of` now (30 places). A command list made through the wrapper would be an object of ReShade's, handed to a real queue.

## What was checked

- With ReShade: every hook in `D3D12Core.dll`, and Present in Windows' `dxgi.dll`. The queue the headset's session gets is the one the lists are
  submitted on. About 2,000 lists a second mirrored, none missed. The game closes by itself.
- Without ReShade: the same hooks in the same places as before, one line of the log for one line.
- `real_device_selftest` (a wrapper of ours before Direct3D's software device; two files of one name), `hook_target_selftest`.

## What is open

- **The headset:** both eyes, the HUD, the frame rate, with ReShade and no effect on. Then with effects: they run on the picture of the
  screen, not on the eyes' pictures.
- **ReShade's add-ons that record into the game's lists.** Whatever they record is mirrored and replayed for the right eye with ours. What
  is right for one picture a frame (a copy, a draw) is right for two. What keeps something from frame to frame is not: it would run twice
  and mix the eyes. Such an add-on needs one of each per eye, and has to be told which eye it is.
- ReShade's window (Home) is drawn on the screen's picture. It is not in the headset.

Offline play only, as always: with ReShade in the folder as well, the anti-cheat's part of the game must not be running.
