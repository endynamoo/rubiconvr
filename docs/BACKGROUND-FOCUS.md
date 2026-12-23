# Background focus: the game keeps running when the desktop takes the focus

Status: built 2026-12-22, **untested in the headset** (🧪). Code: `src/platform/BackgroundFocus.cpp`,
rules `src/platform/FocusRules.h`, self-test `tests/focus_rules_selftest.cpp`.

## The ask

The owner, 2026-12-22, in the headset: "If we wire openXR to auto focus it won't pause when I tab out to
message you." In VR the headset is the display; the desktop window's focus is not the player's. Clicking
the desktop (to type to the assistant) should not stop the game.

## What the game can use to notice it lost the focus

Found with `pefile` on the import directory of `armoredcore6.exe` (file dated 2026-12-21, SHA-256 starting
`e003771e5548bca9`), read-only, offline, 2026-12-22 [static]. The code itself is not read (Arxan; never
patched or hooked, docs/RESEARCH-AC6.md 2), so *which* of these the game acts on is not known statically:
the mod's own counters tell it live (section "Log").

| Way (Windows) | In the game's imports? | What it means | What the mod does while the game is kept focused |
|---|---|---|---|
| `WM_ACTIVATEAPP` (wParam FALSE) to the window procedure [1] | the window procedure exists: `RegisterClassExW`, `DefWindowProcW`, `CallWindowProcW`, `Get/SetWindowLongPtrW`, `PeekMessageW`/`GetMessageW` | sent when a window of another application is activated | **hidden**: sent to `DefWindowProcW` instead (returns 0, as the docs ask) |
| `WM_ACTIVATE` (`WA_INACTIVE`) [2] | same | the window is deactivated; lParam is the window activated | **hidden** when that window is another process's |
| `WM_KILLFOCUS` [3] | same | the keyboard focus leaves; wParam is the window getting it | **hidden** when that window is another process's |
| `WM_NCACTIVATE` (FALSE) [4] | same | the frame is drawn inactive | **hidden** when the foreground is another process's (DefWindowProc still draws and allows it) |
| `GetForegroundWindow` [5] | **yes** | the desktop's foreground window, any thread | the game's calls get **the game's window** |
| `GetActiveWindow` [6] | **yes** | the calling thread's active window (NULL when the app is not active) | the game's calls **on the window's thread** get its window; other threads keep NULL, as when focused |
| `GetFocus` [7] | no (hooked anyway: a run-time `GetProcAddress` would not show in the imports) | the thread's focus window | as `GetActiveWindow` |
| `IsIconic` | yes | minimized | not touched: **do not minimize the game** (a minimized window does not present) |
| DXGI occlusion (`DXGI_STATUS_OCCLUDED` from Present) [8] | `dxgi.dll` | windowed flip-model swap chains are occluded only when minimized or fully hidden by the system | not touched (the launcher writes `ScreenMode WINDOW`; the log says `windowed=1`) |
| `XInputEnable` [9] | **no** | the old way to stop pads on focus loss | nothing to do. On Windows 10+, "game controller input is automatically enabled/disabled by the system based on the application window focus" [9] |
| Steam Input (`SteamInput006`) | via `SteamInternal_FindOrCreateUserInterface` | Steam switches to the **desktop configuration** while the game is not in the foreground [10] | outside the process: untouched (see "Input") |
| `GetAsyncKeyState` [11] | **yes** (the game polls keyboard/mouse, docs/RE-NOTES.md 3) | the physical key state, whoever has the focus | **answers "up" (0)** to the game, so typing on the desktop never drives the AC |
| `ClipCursor`, `SetCursorPos` [12][13] | **yes** | move or trap the desktop's one cursor | **not done** for the game (reported done); `ClipCursor(NULL)` always passes; the mod frees the cursor once when the desktop takes the focus |
| `GetCursorPos` | yes | the desktop's cursor | **held** where it was when the desktop took the focus (or where the game asked to put it), so the game's menus/camera do not follow the desktop mouse |
| `GetKeyboardState`, `GetKeyState` | yes | the calling thread's own input state | not touched: they only change with the game's own messages, which stop when another window has the focus |
| DirectInput 8 (keyboard and mouse only, docs/RE-NOTES.md 3) | `DirectInput8Create` | with `DISCL_FOREGROUND`, Windows takes the devices away on focus loss | not touched; **to check live** (section "Risks") |

Log evidence from the owner's session of 2026-12-22 (`rubiconvr.log`, read-only): the `cam: 1.0 s` lines keep
~120 presents per second through long stretches with `0 frames` of game camera writes. That matches a
paused game that still renders, but menus look the same in that line, so it is not proof of a focus pause:
the counters below are.

## What the mod does

Only while the game is **kept focused**: the switch is on, the headset session is `VISIBLE` or `FOCUSED`
(OpenXR session states [14]: a running session that shows our frames), the game's swap chain was made
windowed and its window is subclassed, **and** another process has the desktop's focus.

1. **The window procedure** (`FocusProc`): once the game's swap chain is made (its window from
   `CreateSwapChain`'s `OutputWindow` / `CreateSwapChainForHwnd`, `render/PresentHook.cpp`), the watcher
   thread subclasses that window with `SetWindowLongPtrW(GWLP_WNDPROC)` [15][16], keeping the procedure it
   had and calling it with `CallWindowProcW` for everything else. The four messages above, when they say
   the focus goes to **another process**, go to `DefWindowProcW` instead of the game. Focus moving inside
   the game, `WM_ACTIVATEAPP TRUE` (getting it back), `WM_SIZE`, `WM_CLOSE`, keys: always passed. On
   `WM_NCDESTROY` the old procedure is put back if ours is still the window's.
2. **user32 hooks** (inline, safetyhook, `user32.dll` only: `hooktarget::AllowedFocusModule`):
   `GetForegroundWindow`, `GetActiveWindow`, `GetFocus`, `GetAsyncKeyState`, `GetCursorPos`, `SetCursorPos`,
   `ClipCursor`. Each answers differently only for **the game's own calls** (return address in
   `armoredcore6.exe`) and only while kept; everything else (the mod, the OpenXR runtime, Virtual Desktop,
   Windows, Steam) gets Windows' own answer. When the hook's caller is **Steam's overlay**
   (`gameoverlayrenderer64.dll` inline-hooks user32 itself in every game; if it hooked after us, its detour
   calls ours), the stack is walked and the call counts as the game's when at most two overlay frames sit
   between the hook and a frame in the game's exe (`focus::GameCall`).

### Why this is safe

- Nothing in the game's exe is hooked or patched (Arxan). The hooks are in Windows' own `user32.dll`, as
  the render-size hooks are (`GetSystemMetrics`, `GetWindowRect`; different functions, no overlap), and
  the Steam overlay does the same in every game.
- The subclass is our DLL changing a window procedure **inside the same process**, the documented way to
  subclass [15]; Microsoft only warns against subclassing a window class *of another process*. No other
  part of the mod subclasses the game's window. If something replaces the procedure after us, the log says
  so once (our filter then works only if it chains to us).
- With the switch off, or the headset not showing the game, or the game in front, every hook calls the
  original at once and every message reaches the game.
- Exclusive full screen is excluded (`focus::Why::FullScreen`): there DXGI itself reacts to the focus
  messages, and hiding them could keep the desktop from showing.

### Input while the desktop has the focus

- **VR controls keep working**: the mod's input hooks (`input/InputHooks.cpp`) put the VR controllers into
  the game's own Steam Input and XInput answers whatever Steam or Windows returned for the real pad; they
  only need the OpenXR session focused (the headset), not the desktop window.
- **A real gamepad stops** while the desktop has the focus: Windows gives XInput neutral data to
  unfocused apps [9], and Steam applies its desktop configuration [10]. That is Steam's and Windows'
  decision, outside the process, and the right one while the owner types.
- **Keyboard and mouse on the desktop never reach the game**: `GetAsyncKeyState` answers "up", the cursor
  is held, the game's `SetCursorPos`/`ClipCursor` are not done.

**Full speed with another window in front.** While the headset shows the game, the process runs above normal priority and keeps
the fine timer and full speed (`SetProcessInformation`, `ProcessPowerThrottling`): Windows 11 otherwise gives a process whose
window is covered the coarse timer of 15.6 ms. In run79's mission 172 of 209 seconds with another window in front had a frame of
about 100 ms, against 10 of 125 with the game in front. Untested in the headset.

## The switch

`rubiconvr_focus.txt` next to the game's exe, one word: `on` or `off` (`#` comments). **No file means ON**:
the feature only ever acts while the headset shows the game, which is exactly when the desktop window's
focus is not the player's, so there is nothing for a flat player to turn off (with `rubiconvr_flat.txt`
nothing is hooked at all). `off` gives the game the truth: it pauses as it always did. The mod does not
write the file.

## Log

```
focus: on (no rubiconvr_focus.txt: the default): while the headset shows the game, it is kept focused when the desktop takes the focus
focus: GetForegroundWindow hooked at ... (user32.dll)              (x7)
focus: the game's window 0000... (thread N, Unicode) subclassed; its procedure ... is called for everything else
focus: ACTING: the game is kept focused when the desktop takes the focus (the headset shows the game, headset session state 5)
focus: in 10 s with the game in front, the game called GetForegroundWindow N, GetActiveWindow M, GetFocus K times
focus: the desktop took focus; the game is kept focused (4 messages filtered, 0 calls answered)
focus: the desktop took focus; the game is kept focused (4 messages filtered, 120 calls answered; in 1.0 s: the game asked ...; messages seen: ACTIVATEAPP 1, ACTIVATE 1, KILLFOCUS 1, NCACTIVATE 1)   (each second)
focus: the game has the focus again after 31.4 s (4 messages filtered, 3720 calls answered, ...)
```

The "in 10 s" line and the per-second "the game asked" counts are the evidence of **what the game polls**;
"messages seen" says which focus messages its window gets.

## Live test

1. Start from the launcher as usual (VR screen on, no `rubiconvr_focus.txt` or one saying `on`). In the log:
   `focus: ... subclassed` and `focus: ACTING`.
2. In AC test (or any mission), with the AC moving, click the desktop (e.g. this chat) and wait 30 s; type a
   few letters and move the mouse.
3. Pass when: in the headset the game keeps running (no pause menu, enemies/test targets keep moving,
   audio continues); the log's `cam: 1.0 s, ... game writes ... in N frames` lines keep **N > 0** each second
   during the 30 s (they are the game's own camera writes; 0 frames means the game stopped updating);
   `focus: the desktop took focus; the game is kept focused (...)` each second; the letters typed did nothing
   in the game; the desktop mouse moved freely.
4. Click back into the game: `focus: the game has the focus again after ...`; the game answers the pad/VR
   controls at once.
5. A/B: write `off` in `rubiconvr_focus.txt` and repeat: the game should pause as before (proves the counts).

## Risks and open questions

- **Which signal the game uses** is not known yet; if it still pauses with the messages hidden and the calls
  answered, the next candidates are DirectInput's lost devices (hook `IDirectInputDevice8::Acquire`/
  `GetDeviceState` results in `dinput8.dll`, an allowed input module) and `IsIconic`.
- **DirectInput in background mode**: if the game opened its keyboard or mouse with `DISCL_BACKGROUND`,
  desktop typing would reach it now that it keeps running. Check in step 3; the input probe
  (`rubiconvr_input_probe.txt`) counts DirectInput reads.
- **Keys held while tabbing out** may stay "down" in the game's own thread state (`GetKeyboardState`) until
  it has the focus again.
- **Windows' foreground boost** is lost while the desktop has the focus (normal for any background
  window); frame pacing may change. The headset's rate is never lowered by the mod.
- Steam's overlay detection depends on its module name (`gameoverlayrenderer64.dll`).

## Sources

1. WM_ACTIVATEAPP, Microsoft Learn: https://learn.microsoft.com/en-us/windows/win32/winmsg/wm-activateapp
2. WM_ACTIVATE: https://learn.microsoft.com/en-us/windows/win32/inputdev/wm-activate
3. WM_KILLFOCUS: https://learn.microsoft.com/en-us/windows/win32/inputdev/wm-killfocus
4. WM_NCACTIVATE: https://learn.microsoft.com/en-us/windows/win32/winmsg/wm-ncactivate
5. GetForegroundWindow: https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getforegroundwindow
6. GetActiveWindow: https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getactivewindow
7. GetFocus: https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getfocus
8. DXGI status codes (DXGI_STATUS_OCCLUDED): https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/dxgi-status
9. XInputEnable (Windows 10+ remark): https://learn.microsoft.com/en-us/windows/win32/api/xinput/nf-xinput-xinputenable
10. Steam Community, desktop configuration applies whenever a game is not in the foreground (user reports,
    not Valve docs): https://steamcommunity.com/app/353370/discussions/0/350542145705978734 ; Square Enix
    support on background controller input under Steam:
    https://support.square-enix-games.com/hc/en-gb/articles/6233241986463-Controller-input-does-not-work-in-the-background-when-using-a-controller-on-Steam
11. GetAsyncKeyState: https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getasynckeystate
12. ClipCursor: https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-clipcursor
13. SetCursorPos: https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setcursorpos
14. OpenXR 1.0, session states: https://registry.khronos.org/OpenXR/specs/1.0/html/xrspec.html#session-states
15. Subclassing controls (SetWindowLongPtr, CallWindowProc): https://learn.microsoft.com/en-us/windows/win32/controls/subclassing-overview
16. SetWindowLongPtrW: https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setwindowlongptrw

No other mod's code was read; public facts only (AGENTS.md, clean room).
