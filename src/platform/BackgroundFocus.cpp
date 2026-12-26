// Background focus (platform/BackgroundFocus.h, docs/BACKGROUND-FOCUS.md). New for Rubicon Eyes; the
// hook guard, the trampoline wait and the install log follow render/RenderSize.cpp.
//
// What is changed, only while the switch is on (rubiconvr_focus.txt; ON without one):
// - user32.dll, inline: GetForegroundWindow, GetActiveWindow, GetFocus, GetAsyncKeyState,
//   GetCursorPos, SetCursorPos, ClipCursor. Each acts only while the game is KEPT focused (the headset
//   shows the game, its swap chain is windowed and another process has the desktop's focus) and only
//   for calls from the game's own code (the return address in armoredcore6.exe, or reached through
//   Steam's overlay detour from there). Every other call passes through untouched.
// - The game's window procedure, subclassed in-process with SetWindowLongPtrW(GWLP_WNDPROC) once its
//   swap chain is made: the four "losing the focus to another process" messages go to DefWindowProcW
//   instead of the game while it is kept focused. Nothing in the game's exe is patched.
// - With `sound on`: WM_SIZE saying "minimized" as well, for that is what the game goes silent at. The game gets
//   it later if the headset stops showing it (focus::SoundKeeper).
#include "platform/BackgroundFocus.h"

#include <windows.h>
#include <intrin.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <string>

#include <safetyhook.hpp>

#include "common/Exiting.h"
#include "common/Log.h"
#include "common/Switches.h"
#include "platform/CleanExit.h"
#include "platform/FocusRules.h"
#include "render/CamWrite.h"
#include "render/HookTarget.h"
#include "render/PresentHook.h"
#include "xr/XrScreen.h"

#pragma intrinsic(_ReturnAddress)

namespace rv::bgfocus {
namespace {

using PFN_GetWindow = HWND(WINAPI*)();
using PFN_GetAsyncKeyState = SHORT(WINAPI*)(int);
using PFN_GetCursorPos = BOOL(WINAPI*)(LPPOINT);
using PFN_SetCursorPos = BOOL(WINAPI*)(int, int);
using PFN_ClipCursor = BOOL(WINAPI*)(const RECT*);

template <typename Fn>
struct Hook {
    SafetyHookInline hook;
    std::atomic<Fn> fn{nullptr};
};
Hook<PFN_GetWindow> g_foreground;
Hook<PFN_GetWindow> g_active;
Hook<PFN_GetWindow> g_focus;
Hook<PFN_GetAsyncKeyState> g_asyncKey;
Hook<PFN_GetCursorPos> g_getCursor;
Hook<PFN_SetCursorPos> g_setCursor;
Hook<PFN_ClipCursor> g_clip;

uintptr_t g_exeBase = 0;
size_t g_exeSize = 0;
std::atomic<uintptr_t> g_overlayBase{0};  // gameoverlayrenderer64.dll, once loaded
std::atomic<size_t> g_overlaySize{0};
DWORD g_pid = 0;

std::atomic<HWND> g_window{nullptr};       // the game's window, once subclassed
std::atomic<DWORD> g_windowThread{0};
std::atomic<WNDPROC> g_next{nullptr};      // the window procedure we chain to
std::atomic<bool> g_acting{false};         // focus::Decide(...) == Acting
std::atomic<bool> g_desktopFront{false};   // another process has the desktop's focus
std::atomic<bool> g_sound{false};          // the words `sound on`
std::atomic<int> g_shade{static_cast<int>(focus::Window::Up)};  // focus::Window; written on the window's thread only
UINT g_doMessage = 0;                      // ours, registered: the watcher asks the window's thread for a focus::Do (wParam)

SRWLOCK g_holdLock = SRWLOCK_INIT;
focus::CursorHold g_hold;

// Counters (cumulative; the watcher logs differences).
enum Count : int {
    kMsgActivateApp, kMsgActivate, kMsgKillFocus, kMsgNcActivate,  // seen (losing the focus)
    kHidden,                                                       // of those, hidden from the game
    kAskForeground, kAskActive, kAskFocus,                         // the game's calls (direct)
    kAnswered,                                                     // answered with the game's window
    kKeysHidden, kCursorBlocked, kCursorHeld,
    kCountCount,
};
std::atomic<uint64_t> g_count[kCountCount]{};
void Bump(Count c) { g_count[c].fetch_add(1, std::memory_order_relaxed); }

template <typename Fn> Fn Wait(const std::atomic<Fn>& slot) {
    Fn f = slot.load(std::memory_order_acquire);
    while (!f) {
        YieldProcessor();
        f = slot.load(std::memory_order_acquire);
    }
    return f;
}

bool Kept() {
    return g_acting.load(std::memory_order_relaxed) && g_desktopFront.load(std::memory_order_relaxed);
}

std::atomic<bool> g_mouseAllowed{false};  // the word `mouse`
bool MouseHeld() {
    return focus::HoldMouse(g_acting.load(std::memory_order_relaxed), g_desktopFront.load(std::memory_order_relaxed),
                            g_mouseAllowed.load(std::memory_order_relaxed));
}

focus::Frame FrameOf(const void* address) {
    const auto a = reinterpret_cast<uintptr_t>(address);
    if (hooktarget::InsideImage(a, g_exeBase, g_exeSize)) return focus::Frame::Game;
    if (hooktarget::InsideImage(a, g_overlayBase.load(std::memory_order_relaxed),
                                g_overlaySize.load(std::memory_order_relaxed))) {
        return focus::Frame::Overlay;
    }
    return focus::Frame::Other;
}

// Whether a call whose return address is `ra` comes from the game's code: directly, or through the
// Steam overlay's own user32 detour (then the overlay is our caller and the game sits above it). The
// stack is walked only in that case, and only while the game is kept focused.
bool GameCall(void* ra) {
    const focus::Frame first = FrameOf(ra);
    if (first != focus::Frame::Overlay) return first == focus::Frame::Game;
    void* trace[12]{};
    const USHORT n = RtlCaptureStackBackTrace(0, 12, trace, nullptr);
    int at = -1;
    for (USHORT i = 0; i < n; ++i) {
        if (trace[i] == ra) {
            at = i;
            break;
        }
    }
    if (at < 0) return false;
    focus::Frame frames[4];
    int count = 0;
    for (int i = at; i < n && count < 4; ++i) frames[count++] = FrameOf(trace[i]);
    return focus::GameCall(frames, count);
}

bool KeepSound() { return g_acting.load(std::memory_order_relaxed) && g_sound.load(std::memory_order_relaxed); }
focus::Window Shade() { return static_cast<focus::Window>(g_shade.load(std::memory_order_relaxed)); }
void SetShade(focus::Window w) { g_shade.store(static_cast<int>(w), std::memory_order_relaxed); }

bool OursWindow(HWND w) {
    if (!w) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    return pid == g_pid;
}

// ---- The window procedure -----------------------------------------------------------------------

// The message the game missed, as Windows sends it: a minimized window is 0 by 0.
void TellMinimized(WNDPROC next, HWND window) {
    SetShade(focus::Window::Told);
    if (next) CallWindowProcW(next, window, WM_SIZE, SIZE_MINIMIZED, 0);
}

LRESULT CALLBACK FocusProc(HWND window, UINT msg, WPARAM wParam, LPARAM lParam) {
    const WNDPROC next = g_next.load(std::memory_order_acquire);
    if (msg == WM_SIZE) {
        const bool hide = focus::HideMinimized(KeepSound(), msg, wParam);
        SetShade(focus::AfterSize(wParam, hide));
        if (hide) return DefWindowProcW(window, msg, wParam, lParam);
    }
    if (g_doMessage && msg == g_doMessage) {
        const auto what = static_cast<focus::Do>(static_cast<int>(wParam));
        if (!focus::StillDue(what, Shade(), KeepSound(), IsIconic(window) != 0)) return 0;
        if (what == focus::Do::Tell) {
            TellMinimized(next, window);
        } else {
            // Not activated and behind the others: whoever types on the desktop goes on typing.
            ShowWindow(window, SW_SHOWNOACTIVATE);
            SetWindowPos(window, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        }
        return 0;
    }
    if (msg == WM_CLOSE && focus::TellAtClose(Shade()) && IsIconic(window)) TellMinimized(next, window);
    // The mod's exit (docs/EXIT.md), before the game hears of it: nothing of the game's is written from here on.
    if (msg == WM_CLOSE || msg == WM_DESTROY) {
        g_acting.store(false, std::memory_order_relaxed);
        if (msg == WM_CLOSE) cleanexit::OnClose();
        else cleanexit::OnWindowGone();
        camwrite::Settle();
    }
    if (msg == WM_ACTIVATEAPP || msg == WM_ACTIVATE || msg == WM_KILLFOCUS || msg == WM_NCACTIVATE) {
        bool losing = false;
        bool otherIsOurs = false;
        switch (msg) {
            case WM_ACTIVATEAPP:
                losing = wParam == FALSE;
                // Known at once, before the watcher's next look: the hooks answer from here on.
                g_desktopFront.store(losing, std::memory_order_relaxed);
                if (losing) Bump(kMsgActivateApp);
                break;
            case WM_ACTIVATE:
                losing = LOWORD(wParam) == WA_INACTIVE;
                if (losing) {
                    Bump(kMsgActivate);
                    otherIsOurs = lParam ? OursWindow(reinterpret_cast<HWND>(lParam))
                                         : OursWindow(GetForegroundWindow());
                }
                break;
            case WM_KILLFOCUS:
                losing = true;
                Bump(kMsgKillFocus);
                otherIsOurs = wParam ? OursWindow(reinterpret_cast<HWND>(wParam)) : OursWindow(GetForegroundWindow());
                break;
            case WM_NCACTIVATE:
                losing = wParam == FALSE;
                // No window in its parameters: the desktop's foreground says where the focus went.
                if (losing) {
                    Bump(kMsgNcActivate);
                    otherIsOurs = OursWindow(GetForegroundWindow());
                }
                break;
            default:
                break;
        }
        if (losing && focus::HideMessage(g_acting.load(std::memory_order_relaxed), msg, wParam, otherIsOurs)) {
            Bump(kHidden);
            return DefWindowProcW(window, msg, wParam, lParam);
        }
    }
    LRESULT result = next ? CallWindowProcW(next, window, msg, wParam, lParam)
                          : DefWindowProcW(window, msg, wParam, lParam);
    if (msg == WM_NCDESTROY) {
        // The window is going: put its procedure back if ours is still the one Windows calls.
        if (next && GetWindowLongPtrW(window, GWLP_WNDPROC) == reinterpret_cast<LONG_PTR>(&FocusProc)) {
            SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(next));
        }
        g_window.store(nullptr, std::memory_order_release);
        g_acting.store(false, std::memory_order_relaxed);
        SetShade(focus::Window::Up);
    }
    return result;
}

// ---- user32 ------------------------------------------------------------------------------------

HWND WINAPI HkGetForegroundWindow() {
    const auto call = Wait(g_foreground.fn);
    void* ra = _ReturnAddress();
    if (FrameOf(ra) == focus::Frame::Game) Bump(kAskForeground);
    if (!Kept()) return call();
    const HWND window = g_window.load(std::memory_order_acquire);
    if (!window || !focus::AnswerForeground(true, GameCall(ra))) return call();
    Bump(kAnswered);
    return window;
}

HWND ThreadWindow(PFN_GetWindow call, void* ra, Count asked) {
    if (FrameOf(ra) == focus::Frame::Game) Bump(asked);
    if (!Kept()) return call();
    const HWND window = g_window.load(std::memory_order_acquire);
    const bool windowThread = GetCurrentThreadId() == g_windowThread.load(std::memory_order_relaxed);
    if (!window || !focus::AnswerThreadWindow(true, GameCall(ra), windowThread)) return call();
    Bump(kAnswered);
    return window;
}

HWND WINAPI HkGetActiveWindow() { return ThreadWindow(Wait(g_active.fn), _ReturnAddress(), kAskActive); }
HWND WINAPI HkGetFocus() { return ThreadWindow(Wait(g_focus.fn), _ReturnAddress(), kAskFocus); }

SHORT WINAPI HkGetAsyncKeyState(int key) {
    const auto call = Wait(g_asyncKey.fn);
    if (!Kept() || !focus::HideKeys(true, GameCall(_ReturnAddress()))) return call(key);
    Bump(kKeysHidden);
    return 0;
}

BOOL WINAPI HkGetCursorPos(LPPOINT point) {
    const auto call = Wait(g_getCursor.fn);
    if (!point || !MouseHeld() || !GameCall(_ReturnAddress())) return call(point);
    AcquireSRWLockShared(&g_holdLock);
    const focus::CursorHold hold = g_hold;
    ReleaseSRWLockShared(&g_holdLock);
    if (!hold.held) return call(point);
    point->x = hold.x;
    point->y = hold.y;
    Bump(kCursorHeld);
    return TRUE;
}

BOOL WINAPI HkSetCursorPos(int x, int y) {
    const auto call = Wait(g_setCursor.fn);
    if (!MouseHeld() || !focus::BlockCursor(true, GameCall(_ReturnAddress()), false)) return call(x, y);
    AcquireSRWLockExclusive(&g_holdLock);
    g_hold.GameSet(x, y);
    ReleaseSRWLockExclusive(&g_holdLock);
    Bump(kCursorBlocked);
    return TRUE;
}

BOOL WINAPI HkClipCursor(const RECT* rect) {
    const auto call = Wait(g_clip.fn);
    if (!Kept() || !focus::BlockCursor(true, GameCall(_ReturnAddress()), rect == nullptr)) return call(rect);
    Bump(kCursorBlocked);
    return TRUE;
}

// ---- Installing --------------------------------------------------------------------------------

bool ModuleName(const void* address, char* name, size_t size) {
    HMODULE m = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(address), &m) ||
        !m) {
        if (size) name[0] = '\0';
        return false;
    }
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(m, path, MAX_PATH);
    char narrow[MAX_PATH * 4]{};
    WideCharToMultiByte(CP_UTF8, 0, path, -1, narrow, sizeof(narrow), nullptr, nullptr);
    strncpy_s(name, size, hooktarget::BaseName(narrow), _TRUNCATE);
    return true;
}

template <typename Fn>
bool Install(Hook<Fn>& h, HMODULE user32, const char* what, void* detour) {
    void* target = reinterpret_cast<void*>(GetProcAddress(user32, what));
    char name[MAX_PATH]{};
    const bool inModule = target && ModuleName(target, name, sizeof(name));
    if (!target || hooktarget::InsideImage(reinterpret_cast<uintptr_t>(target), g_exeBase, g_exeSize) || !inModule ||
        !hooktarget::AllowedFocusModule(name)) {
        Log("focus: %s at %p is in %s: NOT hooked (only user32.dll; never the game's exe)", what, target,
            inModule ? name : "no module");
        return false;
    }
    h.hook = safetyhook::create_inline(target, detour);
    if (!h.hook) {
        Log("focus: FAILED to hook %s at %p (%s)", what, target, name);
        return false;
    }
    h.fn.store(h.hook.template original<Fn>(), std::memory_order_release);
    Log("focus: %s hooked at %p (%s)", what, target, name);
    return true;
}

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) dir.resize(slash + 1);
    return dir;
}

// The game's window, subclassed: our procedure first, the one it had (the game's, or whoever
// subclassed it before us) called for everything else.
bool Subclass(HWND window) {
    if (!IsWindow(window) || !OursWindow(window)) return false;
    const auto before = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(window, GWLP_WNDPROC));
    if (!before) {
        Log("focus: the game's window %p has no window procedure to chain to: not subclassed", static_cast<void*>(window));
        return false;
    }
    g_next.store(before, std::memory_order_release);
    SetLastError(0);
    const auto was = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&FocusProc)));
    if (!was && GetLastError() != 0) {
        Log("focus: SetWindowLongPtrW on the game's window %p failed (%lu): not subclassed", static_cast<void*>(window),
            GetLastError());
        return false;
    }
    if (was != before) g_next.store(was, std::memory_order_release);  // changed between the two calls
    if (IsIconic(window)) SetShade(focus::Window::Told);  // minimized before we were there
    g_windowThread.store(GetWindowThreadProcessId(window, nullptr), std::memory_order_relaxed);
    g_window.store(window, std::memory_order_release);
    Log("focus: the game's window %p (thread %lu, %s) subclassed; its procedure %p is called for everything else",
        static_cast<void*>(window), g_windowThread.load(), IsWindowUnicode(window) ? "Unicode" : "ANSI",
        reinterpret_cast<void*>(was));
    return true;
}

void FindOverlay() {
    if (g_overlayBase.load(std::memory_order_relaxed)) return;
    HMODULE m = GetModuleHandleW(L"gameoverlayrenderer64.dll");
    if (!m) return;
    const auto base = reinterpret_cast<uintptr_t>(m);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    g_overlaySize.store(nt->OptionalHeader.SizeOfImage, std::memory_order_relaxed);
    g_overlayBase.store(base, std::memory_order_relaxed);
    Log("focus: Steam's overlay is loaded (%p): calls reaching user32 through its detours count as the game's",
        reinterpret_cast<void*>(base));
}

unsigned long long C(Count c) { return static_cast<unsigned long long>(g_count[c].load(std::memory_order_relaxed)); }

struct Snap {
    unsigned long long v[kCountCount]{};
    void Take() {
        for (int i = 0; i < kCountCount; ++i) v[i] = C(static_cast<Count>(i));
    }
};

// Windows 11 takes the fine timer from a process whose window is covered or not in front, and may slow it down: a wait of
// 1 ms becomes 15.6. In run79 (2026-12-22, the first mission) 172 of 209 seconds with another window in front had a frame of
// about 100 ms, against 10 of 125 with the game in front. While the headset shows the game both stay as in front; Windows
// decides again when it does not. Our own process only.
bool KeepFineTimer(bool keep) {
    PROCESS_POWER_THROTTLING_STATE s{};
    s.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    s.ControlMask = keep ? PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION : 0;
    s.StateMask = 0;
    return SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &s, sizeof(s)) != 0;
}

// `sound` counts while the game runs, for a comparison in one flight; every other word from the next start on.
void ReadSoundWord(std::string* last) {
    const std::wstring path = ExeDir() + focus::kSwitchFile;
    std::string text;
    if (!switches::Read(path, &text) && switches::There(path)) return;  // an editor has it open just now
    if (text == *last) return;
    *last = text;
    const bool sound = focus::Parse(text).config.sound;
    if (sound == g_sound.exchange(sound, std::memory_order_relaxed)) return;
    Log("focus: `sound %s`: %s", sound ? "on" : "off",
        sound ? "in the headset the game keeps its sound while its window is minimized"
              : "a minimized game is silent, in the headset too, as without the mod");
}

// One line each time the window goes down, comes back, or the game learns of it.
void SayShade(focus::Window was, focus::Window is, uint64_t downAt, uint64_t now) {
    const double s = static_cast<double>(now - downAt) / 1000.0;
    const bool closing = exiting::Quiet(), acting = g_acting.load(std::memory_order_relaxed);
    if (is == focus::Window::Up) {
        Log("focus: the game's window is back after %.1f s minimized (%s)", s,
            was == focus::Window::NotTold ? "the game never knew: its sound went on" : "the game knew: it was silent, and is heard again");
    } else if (is == focus::Window::NotTold) {
        Log("focus: the game's window is minimized; the game is not told, so its sound goes on");
    } else if (was == focus::Window::NotTold) {
        Log("focus: the game now knows that its window is minimized, after %.1f s, and is silent (%s)", s,
            closing ? "it is closing" : acting ? "`sound off`" : "the headset does not show it any more");
    } else {
        Log("focus: the game's window is minimized and the game knows: it is SILENT until its window is back (%s)",
            closing ? "it is closing" : acting ? "`sound on` in rubiconvr_focus.txt would keep its sound" : "as always outside the headset");
    }
}

DWORD WINAPI Watcher(LPVOID) {
    const exiting::ThreadScope scope("focus");
    std::string words;          // the switch file as last read
    uint64_t wordsAt = 0;
    focus::SoundKeeper keeper;
    focus::Window shade = focus::Window::Up;
    uint64_t downAt = 0;
    bool subclassed = false;
    HWND refused = nullptr;  // a window Subclass refused (or a gone one), not tried again
    bool replacedLogged = false;
    focus::Why lastWhy = focus::Why::NoWindow;
    bool whyLogged = false;
    bool wasFront = false;
    bool keptTab = false;  // this time away from the game, the game is kept focused
    bool raised = false, raiseTried = false;  // the process above normal while the headset shows the game
    uint64_t frontSince = 0;
    uint64_t nextSecond = 0;
    uint64_t baselineAt = 0;  // 10 s after the subclass: what the game polls while it has the focus
    Snap rest, tabStart, second, baseline;  // rest: the newest look with the game in front
    while (!exiting::Leaving()) {
        Sleep(50);
        const uint64_t now = GetTickCount64();
        FindOverlay();
        HWND window = g_window.load(std::memory_order_acquire);
        if (!window && subclassed) {
            subclassed = false;
            refused = presenthook::Window();  // the window that went away
            Log("focus: the game's window is gone: nothing kept");
        }
        if (!window) {
            const HWND candidate = presenthook::Window();
            if (candidate && candidate != refused) {
                if (Subclass(candidate)) {
                    subclassed = true;
                    window = candidate;
                    baselineAt = now + 10000;
                    baseline.Take();
                } else {
                    refused = candidate;  // tried once: not again for the same window (logged in Subclass)
                }
            }
        }
        if (subclassed && !replacedLogged &&
            GetWindowLongPtrW(window, GWLP_WNDPROC) != reinterpret_cast<LONG_PTR>(&FocusProc)) {
            replacedLogged = true;
            Log("focus: something set the game's window procedure after us; the focus messages are hidden only if "
                "it still calls ours");
        }
        if (baselineAt && now >= baselineAt) {
            baselineAt = 0;
            Snap s;
            s.Take();
            Log("focus: in 10 s with the game in front, the game called GetForegroundWindow %llu, GetActiveWindow "
                "%llu, GetFocus %llu times",
                s.v[kAskForeground] - baseline.v[kAskForeground], s.v[kAskActive] - baseline.v[kAskActive],
                s.v[kAskFocus] - baseline.v[kAskFocus]);
        }

        // Who has the desktop's focus (our own call: Windows' answer).
        const HWND front = GetForegroundWindow();
        if (front) g_desktopFront.store(!OursWindow(front), std::memory_order_relaxed);
        const bool desktopFront = g_desktopFront.load(std::memory_order_relaxed);

        const int xrState = xrscreen::SessionState();
        // Closing: the game is told the truth again (its keys, its cursor, its focus).
        const focus::Why why = exiting::Quiet() ? focus::Why::Closing
                                                : focus::Decide(true, xrState, subclassed, presenthook::MadeWindowed());
        // In the headset the game never waits behind the desktop's background work (run53, 2026-12-22: with the
        // desktop in front Windows drops the front window's boost, and compilers at normal priority took the
        // game from 120 to 5 frames a second for 10 s). Above normal while the headset shows it, normal again
        // when not; a class the player set themselves is left alone.
        if (const bool show = focus::Showing(xrState); show && !raised && !raiseTried) {
            raiseTried = true;
            if (GetPriorityClass(GetCurrentProcess()) == NORMAL_PRIORITY_CLASS)
                raised = SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS) != 0;
            Log("focus: the headset shows the game: process priority %s; %s", raised ? "above normal" : "left as it is",
                KeepFineTimer(true) ? "its fine timer and full speed are kept with another window in front"
                                    : "Windows refused to keep its fine timer");
        } else if (!show) {
            if (raised && GetPriorityClass(GetCurrentProcess()) == ABOVE_NORMAL_PRIORITY_CLASS)
                SetPriorityClass(GetCurrentProcess(), NORMAL_PRIORITY_CLASS);
            if (raiseTried) KeepFineTimer(false);
            raised = raiseTried = false;
        }
        g_acting.store(why == focus::Why::Acting, std::memory_order_relaxed);
        if (now >= wordsAt) {
            wordsAt = now + 1000;
            ReadSoundWord(&words);
        }
        if (const focus::Window is = Shade(); is != shade) {
            if (shade == focus::Window::Up) downAt = now;
            SayShade(shade, is, downAt, now);
            shade = is;
        }
        if (const focus::Do what = keeper.Look(shade, KeepSound(), exiting::Quiet(), now); what != focus::Do::Nothing && window && g_doMessage) {
            if (what == focus::Do::Show)
                Log("focus: the headset shows the game, its window is minimized and it knows: the window is put back, behind the others, "
                    "so that it is heard");
            PostMessageW(window, g_doMessage, static_cast<WPARAM>(what), 0);
        }
        // The held cursor: from where it was when the holding starts, then only where the game itself puts it, so the
        // game never sees the mouse move. It is not started again at a tab-out: that new place was the jerk.
        {
            const bool hold = MouseHeld();
            POINT p{};
            if (hold) GetCursorPos(&p);
            AcquireSRWLockExclusive(&g_holdLock);
            if (hold && !g_hold.held) g_hold.Begin(p.x, p.y);
            if (!hold) g_hold.End();
            ReleaseSRWLockExclusive(&g_holdLock);
        }
        if (!whyLogged || why != lastWhy) {
            whyLogged = true;
            lastWhy = why;
            Log("focus: %s (%s, headset session state %d)",
                why == focus::Why::Acting ? "ACTING: the game is kept focused when the desktop takes the focus"
                                          : "standing by: the game is told the truth",
                focus::WhyText(why), xrState);
        }

        const bool kept = Kept();
        if (desktopFront && !wasFront) {
            wasFront = true;
            frontSince = now;
            keptTab = kept;
            // From the last look with the game in front: the focus messages hidden a moment ago count.
            tabStart = rest;
            second.Take();
            nextSecond = now + 1000;
            if (kept) {
                ClipCursor(nullptr);  // the desktop's cursor free, whatever the game had clipped
                Log("focus: the desktop took focus; the game is kept focused (%llu messages filtered, %llu calls "
                    "answered)",
                    C(kHidden) - tabStart.v[kHidden], C(kAnswered) - tabStart.v[kAnswered]);
            } else {
                Log("focus: the desktop took focus; the game is NOT kept focused (%s)", focus::WhyText(why));
            }
        } else if (!desktopFront && wasFront) {
            wasFront = false;
            Snap s;
            s.Take();
            Log("focus: the game has the focus again after %.1f s%s (%llu messages filtered, %llu calls answered, "
                "%llu key reads hidden, %llu cursor moves/clips not done, %llu cursor reads held)",
                static_cast<double>(now - frontSince) / 1000.0, keptTab ? "" : " (it was not kept focused)",
                s.v[kHidden] - tabStart.v[kHidden], s.v[kAnswered] - tabStart.v[kAnswered],
                s.v[kKeysHidden] - tabStart.v[kKeysHidden], s.v[kCursorBlocked] - tabStart.v[kCursorBlocked],
                s.v[kCursorHeld] - tabStart.v[kCursorHeld]);
        } else if (desktopFront && now >= nextSecond) {
            nextSecond = now + 1000;
            Snap s;
            s.Take();
            if (kept) {
                if (!keptTab) {
                    // The session came back (or the window appeared) while the desktop was in front.
                    keptTab = true;
                }
                Log("focus: the desktop took focus; the game is kept focused (%llu messages filtered, %llu calls "
                    "answered; in 1.0 s: the game asked GetForegroundWindow %llu, GetActiveWindow %llu, GetFocus %llu; "
                    "%llu key reads hidden, %llu cursor moves/clips not done, %llu cursor reads held; messages seen: "
                    "ACTIVATEAPP %llu, ACTIVATE %llu, KILLFOCUS %llu, NCACTIVATE %llu)",
                    s.v[kHidden] - tabStart.v[kHidden], s.v[kAnswered] - tabStart.v[kAnswered],
                    s.v[kAskForeground] - second.v[kAskForeground], s.v[kAskActive] - second.v[kAskActive],
                    s.v[kAskFocus] - second.v[kAskFocus], s.v[kKeysHidden] - second.v[kKeysHidden],
                    s.v[kCursorBlocked] - second.v[kCursorBlocked], s.v[kCursorHeld] - second.v[kCursorHeld],
                    s.v[kMsgActivateApp] - tabStart.v[kMsgActivateApp], s.v[kMsgActivate] - tabStart.v[kMsgActivate],
                    s.v[kMsgKillFocus] - tabStart.v[kMsgKillFocus], s.v[kMsgNcActivate] - tabStart.v[kMsgNcActivate]);
            } else if (keptTab) {
                keptTab = false;
                Log("focus: the desktop has the focus and the game is no longer kept focused (%s)", focus::WhyText(why));
            }
            second = s;
        }
        if (!desktopFront) rest.Take();
    }
    return 0;
}

}  // namespace

void Start(bool vrScreen) {
    static std::once_flag once;
    std::call_once(once, [vrScreen] {
        if (!vrScreen) {
            Log("focus: off (the VR screen is off: the game plays flat and pauses as it always does)");
            return;
        }
        std::string text;
        const bool found = switches::Read(ExeDir() + focus::kSwitchFile, &text);
        const focus::ParseResult parsed = focus::Parse(text);
        for (const std::string& e : parsed.errors) Log("focus: %ls %s (ignored)", focus::kSwitchFile, e.c_str());
        g_mouseAllowed.store(parsed.config.mouse, std::memory_order_relaxed);
        g_sound.store(parsed.config.sound, std::memory_order_relaxed);
        if (!parsed.config.on) {
            Log("focus: off (%ls says off): the game pauses when the desktop takes the focus, as without the mod",
                focus::kSwitchFile);
            return;
        }
        Log("focus: on (%ls): while the headset shows the game, it is kept focused when the desktop takes the "
            "focus",
            found ? (parsed.sawWord ? L"rubiconvr_focus.txt says on" : L"rubiconvr_focus.txt has no word: the default")
                  : L"no rubiconvr_focus.txt: the default");
        Log("focus: `sound %s`: %s", parsed.config.sound ? "on" : "off",
            parsed.config.sound ? "in the headset the game keeps its sound while its window is minimized"
                                : "a minimized game is silent, in the headset too, as without the mod");
        g_doMessage = RegisterWindowMessageW(L"rubiconvr.focus.do");
        g_pid = GetCurrentProcessId();
        g_exeBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_exeBase);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(g_exeBase + dos->e_lfanew);
        g_exeSize = nt->OptionalHeader.SizeOfImage;
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (!user32) user32 = LoadLibraryExW(L"user32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!user32) {
            Log("focus: user32.dll is not loaded: nothing hooked");
            return;
        }
        // The hooks answer only while g_acting and g_desktopFront are both set (by the watcher and the
        // window procedure), so installing them changes nothing until then.
        Install(g_foreground, user32, "GetForegroundWindow", reinterpret_cast<void*>(&HkGetForegroundWindow));
        Install(g_active, user32, "GetActiveWindow", reinterpret_cast<void*>(&HkGetActiveWindow));
        Install(g_focus, user32, "GetFocus", reinterpret_cast<void*>(&HkGetFocus));
        Install(g_asyncKey, user32, "GetAsyncKeyState", reinterpret_cast<void*>(&HkGetAsyncKeyState));
        Install(g_getCursor, user32, "GetCursorPos", reinterpret_cast<void*>(&HkGetCursorPos));
        Install(g_setCursor, user32, "SetCursorPos", reinterpret_cast<void*>(&HkSetCursorPos));
        Install(g_clip, user32, "ClipCursor", reinterpret_cast<void*>(&HkClipCursor));
        if (HANDLE thread = CreateThread(nullptr, 0, Watcher, nullptr, 0, nullptr)) CloseHandle(thread);
    });
}

}  // namespace rv::bgfocus
