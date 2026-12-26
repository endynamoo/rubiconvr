// Background focus: the switch, when the mod acts, the messages hidden from the game and the calls
// answered (src/platform/FocusRules.h), and the sound of a minimized game. Run: build\bin\focus_rules_selftest.exe
#include <cstdio>

#include "platform/FocusRules.h"

using namespace rv::focus;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// The game as run96 showed it and as its window procedure reads: silent from WM_SIZE "minimized" to the next other WM_SIZE, and deaf
// to the four focus messages. Between Windows and it the mod: the messages through its rules, and its watcher every 50 ms.
struct Desk {
    bool acting = true, soundOn = true, closing = false;
    bool iconic = false;            // Windows' own state
    bool silent = false;            // the game's
    int passed = 0;                 // focus messages that reached the game
    int told = 0, shown = 0;        // what the mod did of itself
    Window window = Window::Up;
    SoundKeeper keeper;
    uint64_t now = 1000;

    void Game(uint32_t msg, uint64_t wParam) {
        if (msg == kWmSize) silent = wParam == kSizeMinimized;
        else ++passed;
    }
    void Send(uint32_t msg, uint64_t wParam, bool otherIsOurs = false) {
        if (msg == kWmSize) {
            const bool hide = HideMinimized(acting && soundOn, msg, wParam);
            window = AfterSize(wParam, hide);
            if (hide) return;
        }
        if (!HideMessage(acting, msg, wParam, otherIsOurs)) Game(msg, wParam);
    }
    // Another window is clicked: the four of them, every one hidden ("4 messages filtered").
    void LoseFocus() {
        Send(kWmNcActivate, 0);
        Send(kWmActivate, 0);
        Send(kWmActivateApp, 0);
        Send(kWmKillFocus, 0);
    }
    // The order a real window gets them in when it is minimized from the front (tried with one of our own). At the first of them it is
    // the front window still, so that one passes: the "3 messages filtered" of run96's three silences.
    void Minimize() {
        Send(kWmKillFocus, 0, true);
        iconic = true;
        Send(kWmSize, kSizeMinimized);
        Send(kWmNcActivate, 0);
        Send(kWmActivate, 0x00200000);
        Send(kWmActivateApp, 0);
    }
    void Restore() {
        iconic = false;
        Send(kWmSize, 0);
    }
    void Wait(uint64_t ms) {
        for (const uint64_t end = now + ms; now < end;) {
            now += 50;
            const Do what = keeper.Look(window, acting && soundOn, closing, now);
            if (what == Do::Nothing || !StillDue(what, window, acting && soundOn, iconic)) continue;
            if (what == Do::Tell) {
                ++told;
                window = Window::Told;
                Game(kWmSize, kSizeMinimized);
            } else {
                ++shown;
                Restore();
            }
        }
    }
    void Close() {
        if (TellAtClose(window) && iconic) {
            window = Window::Told;
            Game(kWmSize, kSizeMinimized);
        }
        acting = false;
        closing = true;
    }
};
}  // namespace

int main() {
    // The desktop mouse never steers the game in the headset (run53: four camera turns at a tab-out).
    Check(HoldMouse(true, false, false) && HoldMouse(true, true, false), "mouse: held in the headset, whoever has the desktop");
    Check(!HoldMouse(true, false, true) && HoldMouse(true, true, true), "mouse: the word `mouse` frees it only with the game in front");
    Check(!HoldMouse(false, false, false) && !HoldMouse(false, true, false), "mouse: the game's own outside the headset");
    Check(!Parse("on").config.mouse && Parse("on mouse").config.mouse && Parse("on mouse").errors.empty(), "mouse: the word is read");

    // ---- The switch: on unless it says off.
    {
        const ParseResult none = Parse("");
        Check(none.config.on && !none.sawWord && none.errors.empty(), "an empty file: on, the default");
        Check(Parse("off").config.on == false, "off");
        Check(Parse("on").config.on && Parse("on").sawWord, "on");
        Check(!Parse("  OFF \r\n").config.on, "off in capitals with blanks and CRLF");
        Check(Parse("# keep the game focused\non\n").config.on, "a comment line, then on");
        Check(!Parse("off # tabbing out pauses\n").config.on, "off with a trailing comment");
        Check(!Parse("\xEF\xBB\xBFoff").config.on, "a UTF-8 BOM before off");
        Check(!Parse("on\noff\n").config.on, "the last word wins");
        const ParseResult bad = Parse("maybe\n");
        Check(bad.config.on && bad.errors.size() == 1 && bad.errors[0].find("line 1") == 0,
              "an unknown word: one error, the default kept");
        const ParseResult bad2 = Parse("off\nsometimes\n");
        Check(!bad2.config.on && bad2.errors.size() == 1 && bad2.errors[0].find("line 2") == 0,
              "an unknown word on line 2 after off: off kept, the error names line 2");
    }

    // ---- When the mod acts: the switch on, the window known and windowed, the headset showing the game.
    Check(Showing(4) && Showing(5), "visible and focused sessions show the game");
    Check(!Showing(0) && !Showing(1) && !Showing(2) && !Showing(3) && !Showing(6) && !Showing(7) && !Showing(8),
          "no session, idle, ready, synchronized, stopping, loss pending, exiting: not showing");
    Check(Decide(true, 5, true, true) == Why::Acting, "on, focused, window, windowed: acting");
    Check(Decide(true, 4, true, true) == Why::Acting, "visible (the runtime's menu up): still acting");
    Check(Decide(false, 5, true, true) == Why::SwitchOff, "switch off: never");
    Check(Decide(true, 3, true, true) == Why::NotShowing, "synchronized (headset off the head): not acting");
    Check(Decide(true, 0, true, true) == Why::NotShowing, "no session: not acting");
    Check(Decide(true, 5, false, true) == Why::NoWindow, "no window yet: not acting");
    Check(Decide(true, 5, true, false) == Why::FullScreen, "exclusive full screen: not acting");
    Check(WhyText(Why::Acting)[0] && WhyText(Why::FullScreen)[0] && WhyText(Why::Closing)[0] != '?', "every reason has words");

    // ---- Messages: the game losing the focus to another process is hidden while acting.
    Check(HideMessage(true, kWmActivateApp, 0, false), "WM_ACTIVATEAPP FALSE: hidden");
    Check(!HideMessage(true, kWmActivateApp, 1, false), "WM_ACTIVATEAPP TRUE: passed (getting it back)");
    Check(GainingApp(kWmActivateApp, 1) && !GainingApp(kWmActivateApp, 0) && !GainingApp(kWmActivate, 1),
          "only WM_ACTIVATEAPP TRUE is the game getting the focus back");
    Check(HideMessage(true, kWmActivate, 0, false), "WM_ACTIVATE WA_INACTIVE to another process: hidden");
    Check(HideMessage(true, kWmActivate, 0x00010000, false), "WM_ACTIVATE WA_INACTIVE while minimized (high word): hidden");
    Check(!HideMessage(true, kWmActivate, 1, false) && !HideMessage(true, kWmActivate, 2, false),
          "WM_ACTIVATE WA_ACTIVE / WA_CLICKACTIVE: passed");
    Check(!HideMessage(true, kWmActivate, 0, true), "WM_ACTIVATE WA_INACTIVE to the game's own window: passed");
    Check(HideMessage(true, kWmKillFocus, 0, false), "WM_KILLFOCUS to another process: hidden");
    Check(!HideMessage(true, kWmKillFocus, 0, true), "WM_KILLFOCUS to the game's own window: passed");
    Check(HideMessage(true, kWmNcActivate, 0, false), "WM_NCACTIVATE FALSE to another process: hidden");
    Check(!HideMessage(true, kWmNcActivate, 1, false), "WM_NCACTIVATE TRUE: passed");
    Check(!HideMessage(true, kWmNcActivate, 0, true), "WM_NCACTIVATE FALSE inside the game: passed");
    Check(!HideMessage(false, kWmActivateApp, 0, false) && !HideMessage(false, kWmActivate, 0, false) &&
              !HideMessage(false, kWmKillFocus, 0, false) && !HideMessage(false, kWmNcActivate, 0, false),
          "not acting: every focus message reaches the game");
    Check(!HideMessage(true, 0x0005 /*WM_SIZE*/, 1 /*SIZE_MINIMIZED*/, false) &&
              !HideMessage(true, 0x0010 /*WM_CLOSE*/, 0, false) && !HideMessage(true, 0x0007 /*WM_SETFOCUS*/, 0, false) &&
              !HideMessage(true, 0x0100 /*WM_KEYDOWN*/, 0, false),
          "minimize, close, set focus and keys are never touched");

    // ---- Who called: the game, directly or through Steam's overlay detour.
    {
        const Frame game[] = {Frame::Game};
        const Frame other[] = {Frame::Other, Frame::Game};
        const Frame overlay[] = {Frame::Overlay, Frame::Game};
        const Frame overlay2[] = {Frame::Overlay, Frame::Overlay, Frame::Game};
        const Frame overlay3[] = {Frame::Overlay, Frame::Overlay, Frame::Overlay, Frame::Game};
        const Frame overlayOther[] = {Frame::Overlay, Frame::Other, Frame::Game};
        const Frame overlayOnly[] = {Frame::Overlay, Frame::Overlay};
        Check(GameCall(game, 1), "the game's own call");
        Check(!GameCall(other, 2), "the mod, the runtime or Windows: not the game, whoever called them");
        Check(GameCall(overlay, 2), "the game through the overlay's detour");
        Check(GameCall(overlay2, 3), "the game through two overlay frames");
        Check(!GameCall(overlay3, 4), "three overlay frames: too far, not the game's");
        Check(!GameCall(overlayOther, 3), "the overlay called from elsewhere (e.g. dxgi): not the game's");
        Check(!GameCall(overlayOnly, 2) && !GameCall(game, 0), "the overlay alone, or no frames: not the game's");
    }

    // ---- What the game is told while kept focused.
    Check(AnswerForeground(true, true), "kept, the game asks the foreground window: its own");
    Check(!AnswerForeground(true, false), "kept, the mod or the runtime asks: the truth");
    Check(!AnswerForeground(false, true), "not kept (in front, or not acting): the truth");
    Check(AnswerThreadWindow(true, true, true), "kept, active window / focus on the window's thread: its own");
    Check(!AnswerThreadWindow(true, true, false), "another of the game's threads: the truth (NULL), as when focused");
    Check(!AnswerThreadWindow(false, true, true) && !AnswerThreadWindow(true, false, true), "not kept or not the game");
    Check(HideKeys(true, true) && !HideKeys(false, true) && !HideKeys(true, false),
          "keys typed on the desktop are hidden from the game only while kept");
    Check(BlockCursor(true, true, false), "kept: the game's SetCursorPos / ClipCursor(rect) not done");
    Check(!BlockCursor(true, true, true), "kept: ClipCursor(NULL), a release, always done");
    Check(!BlockCursor(false, true, false) && !BlockCursor(true, false, false), "not kept, or not the game: done");

    // ---- The held cursor.
    {
        CursorHold h;
        h.GameSet(5, 5);
        Check(!h.held && h.x == 0, "not held: the game's set is not remembered");
        h.Begin(100, 200);
        Check(h.held && h.x == 100 && h.y == 200, "held where the cursor was when the desktop took focus");
        h.GameSet(1280, 720);
        Check(h.x == 1280 && h.y == 720, "the game re-centring it: the game sees it where it asked");
        h.End();
        Check(!h.held, "the game in front again: the real cursor");
    }

    // ---- The words `sound on` / `sound off`.
    {
        Check(!Parse("").config.sound && !Parse("on").config.sound && !Parse("on mouse").config.sound, "sound: off until it is asked for");
        const ParseResult r = Parse("on\nsound on\n");
        Check(r.config.on && r.config.sound && r.errors.empty(), "sound on, in a line of its own");
        Check(Parse("sound on").config.sound && !Parse("sound on").sawWord && Parse("sound on").config.on, "`sound on` alone: the focus stays at its default");
        Check(Parse("sound off").config.on && !Parse("sound off").config.sound, "`sound off` does not switch the focus off");
        Check(!Parse("off\nsound on").config.on && Parse("off\nsound on").config.sound, "off, then sound on: the focus stays off");
        Check(Parse("on sound off mouse").config.on && Parse("on sound off mouse").config.mouse, "all in one line");
        Check(Parse("Sound\r\noff\r\n").config.sound && !Parse("Sound\r\noff\r\n").config.on, "`sound` at the end of a line is on; the next line's off is the focus'");
        Check(!Parse("sound on\nsound off\n").config.sound, "the last one wins");
    }

    // ---- The minimized window: which message is kept from the game.
    Check(HideMinimized(true, kWmSize, kSizeMinimized), "WM_SIZE minimized, in the headset with `sound on`: hidden");
    Check(!HideMinimized(false, kWmSize, kSizeMinimized), "without the headset or without the word: the game is told");
    Check(!HideMinimized(true, kWmSize, 0) && !HideMinimized(true, kWmSize, 2), "WM_SIZE restored and maximized: always passed");
    Check(!HideMinimized(true, kWmActivate, 1) && !HideMinimized(true, 0x0003 /*WM_MOVE*/, 1), "no other message is touched by it");

    // ---- run96, 10:20:47 and 10:25:03: the same tab-out with the window minimized, and with it up.
    {
        Desk d;
        d.soundOn = false;
        d.LoseFocus();
        d.Wait(10000);
        Check(!d.silent && d.passed == 0, "another window in front, ours still up: the game's sound goes on, all four messages hidden");
        d.Minimize();
        Check(d.silent && d.passed == 1, "without `sound on` a minimized game is silent, and one message of the four passes, as in run96");
        d.Wait(140700);
        Check(d.silent, "... for as long as its window is down");
        d.Restore();
        Check(!d.silent && d.told == 0 && d.shown == 0, "... and heard again when it is back; the mod did nothing");
    }
    {
        Desk d;
        d.Minimize();
        Check(!d.silent && d.window == Window::NotTold && d.passed == 1, "`sound on`: minimized, and its sound goes on");
        d.Wait(159200);
        Check(!d.silent && d.told == 0 && d.shown == 0, "... for the 159 s of run96's third time, the window left where the player put it");
        d.Restore();
        Check(!d.silent && d.window == Window::Up, "... and back");
    }

    // ---- The headset goes off in the middle.
    {
        Desk d;
        d.Minimize();
        d.acting = false;
        d.Wait(1900);
        d.acting = true;
        d.Wait(5000);
        Check(!d.silent && d.told == 0 && d.shown == 0, "the session blinks for 1.9 s: nothing happens");
        d.acting = false;
        d.Wait(1900);
        Check(!d.silent, "headset off for 1.9 s: not told yet");
        d.Wait(200);
        Check(d.silent && d.told == 1, "2 s: the game is told, and a minimized game on the flat screen is silent, as always");
        d.Wait(60000);
        Check(d.told == 1, "... once");
        d.acting = true;
        d.Wait(100);
        Check(!d.silent && d.shown == 1 && !d.iconic, "the headset on again: the window comes back, and the game is heard");
        d.Minimize();
        d.Wait(60000);
        Check(!d.silent && d.iconic && d.shown == 1, "minimized again in the headset: heard, and the window left alone");
    }
    {
        Desk d;
        d.Minimize();
        d.acting = false;
        d.Restore();
        d.Wait(10000);
        Check(!d.silent && d.told == 0, "headset off, the window back before the 2 s: nothing to tell");
    }

    // ---- Minimized on the flat screen: that is the player's own silence.
    {
        Desk d;
        d.acting = false;
        d.Minimize();
        d.Wait(60000);
        Check(d.silent && d.shown == 0 && d.told == 0 && d.iconic, "minimized without the headset: silent and left alone");
        d.acting = true;
        d.soundOn = false;
        d.Wait(10000);
        Check(d.silent && d.shown == 0, "the headset on, without `sound on`: still left alone");
        d.soundOn = true;
        d.Wait(100);
        Check(!d.silent && d.shown == 1, "`sound on` written while it runs: heard");
        d.Minimize();
        d.soundOn = false;
        d.Wait(2100);
        Check(d.silent && d.told == 1, "`sound off` written while it runs: silent again, for the comparison");
    }

    // ---- A window that does not come back is asked for once, not twenty times a second.
    {
        SoundKeeper k;
        int asked = 0;
        for (uint64_t t = 1000; t < 61000; t += 50) asked += k.Look(Window::Told, true, false, t) == Do::Show;
        Check(asked == 1, "the window put back once in one time in the headset");
        asked = 0;
        for (uint64_t t = 61000; t < 71000; t += 50) asked += k.Look(Window::NotTold, false, false, t) == Do::Tell;
        Check(asked == 4, "a game whose thread hangs is told every 2 s, not at each look");
    }

    // ---- The game closes in the middle.
    {
        Desk d;
        d.Minimize();
        d.Close();
        Check(d.silent && d.window == Window::Told, "WM_CLOSE while minimized: the game hears of the window first, as without the mod");
        const int told = d.told;
        d.Wait(20000);
        Check(d.told == told && d.shown == 0, "... and nothing is asked of it while it closes");
        Desk up;
        up.Close();
        Check(!up.silent, "WM_CLOSE with the window up: nothing told");
        up.Minimize();
        Check(up.silent, "... and the minimize that is part of its own end reaches it");
        SoundKeeper k;
        Check(k.Look(Window::Told, true, true, 1000) == Do::Nothing, "closing: no window is put back");
    }

    // ---- What was asked for, and is no longer so when the window's thread gets to it.
    Check(StillDue(Do::Tell, Window::NotTold, false, true) && StillDue(Do::Show, Window::Told, true, true), "still so: done");
    Check(!StillDue(Do::Tell, Window::NotTold, true, true) && !StillDue(Do::Show, Window::Told, false, true), "the headset came or went meanwhile: not done");
    Check(!StillDue(Do::Tell, Window::Up, false, false) && !StillDue(Do::Show, Window::Up, true, false) &&
              !StillDue(Do::Tell, Window::NotTold, false, false),
          "the window came back meanwhile: not done");
    Check(!StillDue(Do::Nothing, Window::Told, true, true) && !StillDue(static_cast<Do>(7), Window::Told, true, true),
          "a message of ours that asks for nothing known: nothing done");

    std::printf("focus_rules_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
