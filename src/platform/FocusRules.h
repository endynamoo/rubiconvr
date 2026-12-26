#pragma once

// Background focus (docs/BACKGROUND-FOCUS.md): while the headset shows the game, the game keeps
// behaving as focused when the desktop takes the focus (the owner tabs out to type), so it does not
// pause. This header holds the pure rules: the switch file, when the mod acts, which window messages
// the game is not shown, and which of the game's user32 calls get the game's own answer. No Windows
// code: tests/focus_rules_selftest.cpp. The hooks and the window subclass are platform/BackgroundFocus.cpp.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rv::focus {

// rubiconvr_focus.txt next to the game's exe: one word, `on` or `off` ('#' starts a comment). No file
// (or an empty one) means ON: the headset is the display while the session shows the game, so the
// desktop window's focus is not the player's. `off` gives the game the truth (it pauses as it would).
inline constexpr const wchar_t* kSwitchFile = L"rubiconvr_focus.txt";

struct Config {
    bool on = true;
    bool mouse = false;  // `mouse`: the desktop mouse may steer the game while its window is in front
    bool sound = false;  // `sound on`: the game keeps its sound while its window is minimized (the keeper below)
};

struct ParseResult {
    Config config;
    bool sawWord = false;             // an explicit on/off was read
    std::vector<std::string> errors;  // "line 2: ..."
};

inline ParseResult Parse(std::string_view text) {
    ParseResult r;
    int lineNo = 0;
    size_t pos = 0;
    while (pos <= text.size()) {
        bool afterSound = false;  // the last word of this line was `sound`: `on` or `off` behind it is the sound's
        size_t end = text.find('\n', pos);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(pos, end - pos);
        pos = end + 1;
        ++lineNo;
        const size_t hash = line.find('#');
        if (hash != std::string_view::npos) line = line.substr(0, hash);
        // Words separated by blanks (a BOM at the start of the file is skipped).
        size_t i = 0;
        if (lineNo == 1 && line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF) {
            i = 3;
        }
        while (i < line.size()) {
            while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
            const size_t start = i;
            while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') ++i;
            if (i == start) continue;
            std::string word(line.substr(start, i - start));
            for (char& c : word) {
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            }
            if (afterSound && (word == "on" || word == "off")) {
                r.config.sound = word == "on";
                afterSound = false;
                continue;
            }
            afterSound = word == "sound";
            if (afterSound) {
                r.config.sound = true;
            } else if (word == "on" || word == "off") {
                r.config.on = word == "on";
                r.sawWord = true;
            } else if (word == "mouse") {
                r.config.mouse = true;
            } else {
                r.errors.push_back("line " + std::to_string(lineNo) + ": unknown word '" + word + "' (on, off, mouse, sound on, sound off)");
            }
        }
        if (end == text.size()) break;
    }
    return r;
}

// XrSessionState values (OpenXR 1.0): the session shows the game in the headset when VISIBLE (4) or
// FOCUSED (5). Synchronized (3) means frames run but nothing is shown (e.g. the headset is off the head).
inline constexpr int kXrVisible = 4;
inline constexpr int kXrFocused = 5;
inline bool Showing(int xrState) { return xrState == kXrVisible || xrState == kXrFocused; }

// Whether the game sees its own held cursor instead of the desktop's: always while the mod acts in the headset
// (the player's hand on the mouse is on its way to the desktop: run53, 2026-12-22, the game's camera spun up to
// four turns at each tab in or out), except with the word `mouse` while the game's window is in front.
inline bool HoldMouse(bool acting, bool desktopFront, bool mouseAllowed) { return acting && (desktopFront || !mouseAllowed); }

// Why the mod does or does not keep the game focused right now.
enum class Why : int { Acting, SwitchOff, NotShowing, NoWindow, FullScreen, Closing };

// `haveWindow`: the game's window is known and subclassed. `windowed`: its swap chain was made
// windowed (the launcher writes ScreenMode WINDOW). In exclusive full screen DXGI itself leaves full
// screen on the focus messages, so they are never hidden then.
inline Why Decide(bool switchOn, int xrState, bool haveWindow, bool windowed) {
    if (!switchOn) return Why::SwitchOff;
    if (!haveWindow) return Why::NoWindow;
    if (!windowed) return Why::FullScreen;
    if (!Showing(xrState)) return Why::NotShowing;
    return Why::Acting;
}

inline const char* WhyText(Why w) {
    switch (w) {
        case Why::Acting: return "the headset shows the game";
        case Why::SwitchOff: return "rubiconvr_focus.txt says off";
        case Why::NotShowing: return "the headset session is not showing the game";
        case Why::NoWindow: return "the game's window is not known yet";
        case Why::FullScreen: return "the game's swap chain is exclusive full screen";
        case Why::Closing: return "the game is closing";
    }
    return "?";
}

// ---- Window messages ----------------------------------------------------------------------------
// The numbers (winuser.h), so this header needs no Windows code.
inline constexpr uint32_t kWmActivate = 0x0006;     // WM_ACTIVATE: LOWORD(wParam) WA_INACTIVE (0) = losing
inline constexpr uint32_t kWmKillFocus = 0x0008;    // WM_KILLFOCUS: wParam = the window getting the focus
inline constexpr uint32_t kWmActivateApp = 0x001C;  // WM_ACTIVATEAPP: wParam FALSE = another app is activated
inline constexpr uint32_t kWmNcActivate = 0x0086;   // WM_NCACTIVATE: wParam FALSE = draw the frame inactive

// Whether a message to the game's window is the game losing the focus to ANOTHER process: those are
// the ones hidden from the game (sent to DefWindowProc instead, which does what Windows needs).
// `otherIsOurs`: the window named by the message (WM_ACTIVATE's lParam, WM_KILLFOCUS's wParam)
// belongs to the game's own process; focus moving inside the game is left alone.
inline bool LosingFocus(uint32_t msg, uint64_t wParam, bool otherIsOurs) {
    switch (msg) {
        case kWmActivateApp: return wParam == 0;  // never inside one process, by definition
        case kWmActivate: return (wParam & 0xFFFF) == 0 && !otherIsOurs;
        case kWmKillFocus: return !otherIsOurs;
        case kWmNcActivate: return wParam == 0 && !otherIsOurs;
        default: return false;
    }
}

// Hidden only while the mod acts (Why::Acting): with the switch off or the headset not showing the
// game, every message reaches the game as Windows sent it.
inline bool HideMessage(bool acting, uint32_t msg, uint64_t wParam, bool otherIsOurs) {
    return acting && LosingFocus(msg, wParam, otherIsOurs);
}

// Whether a message tells the game it got the focus back (WM_ACTIVATEAPP TRUE): always passed on.
inline bool GainingApp(uint32_t msg, uint64_t wParam) { return msg == kWmActivateApp && wParam != 0; }

// ---- The minimized window ------------------------------------------------------------------------
// The game takes its whole sound down while its window is minimized, never because another window has the
// focus. Seen in run96 (2026-12-24): silent three times, each time with the window minimized (no picture of it
// in the recording); in runs 67 to 98 the focus went 54 other times while it could be heard: not once. All it goes by is
// WM_SIZE: SIZE_MINIMIZED sets a flag, its sound's master goes to 0, and any other WM_SIZE takes that back.
// In the headset the window's size on the desktop means nothing, so that one message is kept from it. Nobody's
// volume is touched: what the player turned down or muted stays so.
inline constexpr uint32_t kWmSize = 0x0005;       // WM_SIZE: wParam says what became of the window
inline constexpr uint64_t kSizeMinimized = 1;     // SIZE_MINIMIZED

// What the game believes of its window.
enum class Window : int {
    Up,       // not minimized
    NotTold,  // minimized, and the game does not know
    Told,     // minimized, and it knows: silent
};

// `keep`: the mod acts (Why::Acting) and `sound` is on.
inline bool HideMinimized(bool keep, uint32_t msg, uint64_t wParam) {
    return keep && msg == kWmSize && wParam == kSizeMinimized;
}
inline Window AfterSize(uint64_t wParam, bool hidden) {
    return wParam != kSizeMinimized ? Window::Up : hidden ? Window::NotTold : Window::Told;
}

// What has to be put right when the headset, the switch or the game's end comes while the window is minimized.
enum class Do : int {
    Nothing,
    Tell,  // the game gets the message it missed: on the flat screen a minimized game is silent, as always
    Show,  // the window is put back behind the others: Windows then tells the game itself, and it is heard
};

// The headset has to be off this long before the game is told: a session that only blinks changes nothing.
inline constexpr uint64_t kTellAfterMs = 2000;

// Looked at by the watcher, some 20 times a second.
struct SoundKeeper {
    uint64_t restSince = 0;
    bool shown = false;  // asked for once in this time in the headset: a window that does not come back is not pulled at again

    Do Look(Window w, bool keep, bool closing, uint64_t now) {
        if (closing) return Do::Nothing;  // the game's own end; what it missed it got at WM_CLOSE (TellAtClose)
        if (keep) {
            restSince = 0;
            if (w != Window::Told || shown) return Do::Nothing;
            shown = true;
            return Do::Show;
        }
        shown = false;
        if (w != Window::NotTold) {
            restSince = 0;
            return Do::Nothing;
        }
        if (!restSince) restSince = now ? now : 1;
        if (now - restSince < kTellAfterMs) return Do::Nothing;
        restSince = now;  // should the window's thread not get to it, again in 2 s
        return Do::Tell;
    }
};

// WM_CLOSE with the message still withheld: the game hears it first, and closes as it would without the mod.
inline bool TellAtClose(Window w) { return w == Window::NotTold; }

// What the watcher asked for may be old by the time the window's thread gets to it: only what is still so is done.
inline bool StillDue(Do what, Window w, bool keep, bool iconic) {
    if (!iconic) return false;
    if (what == Do::Tell) return w == Window::NotTold && !keep;
    if (what == Do::Show) return w == Window::Told && keep;
    return false;
}

// ---- Who called -------------------------------------------------------------------------------
// Each return address on the stack above a hook, nearest first: in the game's exe, in an overlay that
// hooks user32 itself and calls on (Steam's gameoverlayrenderer64.dll: its detour is then our caller),
// or anything else (the mod, the OpenXR runtime, Windows).
enum class Frame : uint8_t { Game, Overlay, Other };

// A call is the game's when the nearest frame is the game's, or when only overlay frames (at most
// `maxOverlay`) sit between the hook and the game's frame.
inline bool GameCall(const Frame* frames, int count, int maxOverlay = 2) {
    int overlays = 0;
    for (int i = 0; i < count; ++i) {
        if (frames[i] == Frame::Game) return true;
        if (frames[i] != Frame::Overlay || ++overlays > maxOverlay) return false;
    }
    return false;
}

// ---- What the game is told ----------------------------------------------------------------------
// `kept`: the mod acts and the desktop (another process) has the focus, so the game is being kept
// focused. Every rule below is false otherwise: the game's calls get Windows' own answers.

// GetForegroundWindow (any thread): the game's window.
inline bool AnswerForeground(bool kept, bool gameCall) { return kept && gameCall; }

// GetActiveWindow / GetFocus are per thread: answered only on the window's own thread (another thread
// of the game gets NULL from Windows even when the game has the focus, and still does).
inline bool AnswerThreadWindow(bool kept, bool gameCall, bool windowThread) {
    return kept && gameCall && windowThread;
}

// GetAsyncKeyState reads the physical keyboard whoever has the focus: while the game is kept focused,
// keys typed on the desktop must not reach it (the answer is "up", 0).
inline bool HideKeys(bool kept, bool gameCall) { return kept && gameCall; }

// ClipCursor(rect) and SetCursorPos move or trap the desktop's one cursor: the game's are not done
// while it is kept focused (reported as done). ClipCursor(NULL), a release, is always let through.
inline bool BlockCursor(bool kept, bool gameCall, bool release) { return kept && gameCall && !release; }

// GetCursorPos while kept: the game sees its cursor where it last was (or where it asked to put it),
// not the desktop's moving one, so menus and the camera do not follow the owner's typing hand.
struct CursorHold {
    bool held = false;
    long x = 0;
    long y = 0;

    void Begin(long realX, long realY) {
        held = true;
        x = realX;
        y = realY;
    }
    void GameSet(long setX, long setY) {
        if (!held) return;
        x = setX;
        y = setY;
    }
    void End() { held = false; }
};

}  // namespace rv::focus
