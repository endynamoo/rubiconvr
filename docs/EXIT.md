# The mod's exit: how the game closes with us in it

Status: built 2026-12-22, **untested in the headset** (🧪); run end to end against a stand-in OpenXR runtime.
Code: `src/common/Exiting.h` (phases, thread register, bounded wait; pure), `src/xr/XrExit.h` (leaving a session;
pure), `src/platform/CleanExit.cpp` (the ExitProcess hook). Self-tests: `exiting_selftest`, `xr_exit_selftest`,
`exit_hook_selftest`.

## What crashed

From Windows' Application log and the crash dumps of 2026-12-21 and 22:

1. **`VirtualDesktop.LibOVRRT64_1.dll` +0xfcb2, ten times. Proven.** All eight dumps kept have one stack, on the
   game's main thread: the C runtime's exit → `ExitProcess` → `LdrShutdownProcess` → `virtualdesktop_openxr.dll`'s
   static destructors → `ovr_Destroy`, a write to address 8. Our OpenXR session and instance were still alive: nothing
   of ours ran at the exit, Windows had killed our threads, and the runtime's DLL destroyed the session itself after
   its own library had been taken down.
2. **`armoredcore6.exe` +0x29cc172 / +0x29cc06b (run 52) and +0x29cbf7f (run 17). Not proven.** The main thread, in
   the game's teardown, following a bad link in the free-block tree of the game's own heap: something had written
   into a freed block earlier. The dumps hold no heap memory, so they do not say who. In both runs the camera
   write was active, and it had a window: the camera's vtable was checked at the start of a pass and the matrix
   written microseconds later. A camera freed in between is a free block, and +0x10 lies in its links.

## The order now

| When | What happens | Where |
|---|---|---|
| `WM_CLOSE` | **Closing**, before the game hears of it: the camera write, the bridge (reads and writes), the replay and its patches, the held signals and the frame hold all stop; a camera write under way is let finish (20 ms at most). The headset's session goes on. | `BackgroundFocus.cpp` FocusProc |
| still presenting 10 s later | the game refused the close: **Running** again | `Exiting.h` Decide |
| `WM_DESTROY` | Closing, for a game that quits from its menu | FocusProc |
| `WM_NCDESTROY` | the window gets its own procedure back | FocusProc |
| 2 s without a window or a frame, or `ExitProcess` | **Leaving**, final: every thread of ours leaves its loop | `Exiting.h`, `CleanExit.cpp` |
| the XR thread | `xrRequestExitSession`; empty frames until STOPPING (0.8 s at most); `xrEndSession`; the UI's and the eyes' swapchains, the screen's, the spaces, the session, the instance, our queue and fence | `XrScreen.cpp` RunSession, DestroySession |
| `ExitProcess`, held | waits for the XR thread (3 s at most) and the others (0.7 s from the start), then the game's exit goes on | `CleanExit.cpp` |
| the session has not ended in 3 s | `TerminateProcess` with the game's own exit code: no hang, and no DLL exit to crash in | `CleanExit.cpp` |
| our DLL's own exit | our static objects are not destroyed (D3D12 may be gone, our locks may be held by killed threads); only the log's last lines are written | `AsiMain.cpp` RubiconDllEntry |

The hooks in the system's DLLs stay in: our DLL stays mapped until the process is gone, and each detour then only
passes on. Taking them out would freeze the game's threads during its teardown.

Every write to a camera now checks its vtable again right before it, at any time (`CamWrite.cpp` MayWrite). A line
`cam: N write(s) not done: the camera was freed between the look at it and the write` would be the evidence missing
for crash 2.

With `off` in `rubiconvr_focus.txt` the window is not subclassed: the exit then begins at `ExitProcess`. In flat mode
nothing is hooked and there is no session.

## The log of a good exit

```
exit: the game's window is asked to close
exit: closing: nothing of the game's is written, held or replayed any more
exit: the game's window is being destroyed
exit: the game ends its process (ExitProcess 0): the mod stops first (running: pace, xr, ...)
xr: the game is closing: the headset's session is asked to end
xr: the headset's session and instance are gone: the XR thread ends
exit: the headset's session and the mod's threads ended in 170 ms
exit: the mod is done; the game's exit goes on
loader: the process ends
```

## How it was tested without the headset

A stand-in runtime (`XR_RUNTIME_JSON`) whose DLL reports a session alive at its own exit, and a small D3D12 program
on the software renderer that loads the real `rubiconvr.asi`. The build before this change ends with the session
alive, closing or calling `ExitProcess`. This one ends it in order in every case tried: closing, `ExitProcess`
without a window message, the window destroyed, a runtime that never says STOPPING (destroyed after 0.8 s), one whose
`xrWaitFrame` never returns (the process ended at 3.0 s, its exit code kept), and native stereo replaying 32 frames a
second. Not covered: Virtual Desktop's own runtime, and the game's.
