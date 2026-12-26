#pragma once

// Background focus (docs/BACKGROUND-FOCUS.md): while the headset shows the game (the OpenXR session
// visible or focused), the game keeps behaving as focused when the owner clicks the desktop: its
// window is not told it lost the focus (a subclass of its window procedure, in-process, hides
// WM_ACTIVATEAPP FALSE, WM_ACTIVATE WA_INACTIVE, WM_KILLFOCUS and WM_NCACTIVATE FALSE), and the
// game's own GetForegroundWindow / GetActiveWindow / GetFocus get its window back (inline hooks in
// user32.dll, never in the game's exe). Keys typed and the mouse moved on the desktop are kept from
// the game meanwhile (GetAsyncKeyState answers "up"; ClipCursor and SetCursorPos are not done;
// GetCursorPos holds still). Switch: rubiconvr_focus.txt (`on` / `off`), ON when there is none.
// With `sound on` it is not told either that its window was minimized: that, and not the focus, is what it goes
// silent at.
// The rules are pure: platform/FocusRules.h, tests/focus_rules_selftest.cpp.

namespace rv::bgfocus {

// From the loader's thread, after the VR screen started (`vrScreen`: false means flat, nothing done).
// Reads the switch, hooks user32 and starts the watcher thread that subclasses the game's window
// once its swap chain is made, follows the headset session and logs. Once.
void Start(bool vrScreen);

}  // namespace rv::bgfocus
