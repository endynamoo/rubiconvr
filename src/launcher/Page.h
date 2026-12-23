#pragma once

// The seam between the launcher's window (Shell.cpp) and its pages: what a page is, and what it may ask of the window.
// A page draws and answers with the kit (Kit.h) and never sees a window handle, a pixel or a message. No Windows code
// here, so pages can be tested without a window.
//
// A page lives in a file pair of its own and is made by one function, which the shell's list calls (Pages.cpp):
//     std::unique_ptr<rv::ui::Page> rv::ui::MakeGraphicsPage(rv::ui::Host& host);

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "launcher/Kit.h"

namespace rv::ui {

// A question in the middle of the window; everything under it waits. One word on each button.
struct Question {
    std::wstring title, text;
    std::wstring yes = L"Yes";        // the amber one
    std::wstring no = L"Cancel";      // also Escape. Empty: only `yes`
    std::function<void()> then;       // after `yes`
};

// One thing the start needs or the player should know: Home shows them, worst first; the System page shows all.
struct Finding {
    Level level = Level::Wait;
    std::wstring name;                // "Game", "Headset"
    std::wstring text;                // one short sentence: what is so, or what is missing
    std::wstring fix;                 // the button's one word; empty: none
    std::function<void()> mend;       // what the button does
    bool stops = false;               // START cannot work until this is mended
};

struct Places {
    std::wstring launcher;  // RubiconVR.exe's folder, where the mod lies
    std::wstring game;      // the folder of the game's exe; empty: not found
    std::wstring data;      // %LOCALAPPDATA%\RubiconVR
};                          // each ends in a backslash

// What a page may ask of the window. Everything is called on the window's thread, but Redraw(), which any may call.
struct Host {
    virtual ~Host() = default;

    // Draw again soon.
    virtual void Redraw() = 0;
    // Runs `job` on a thread of its own and then `done` on the window's thread. The window stays alive meanwhile.
    virtual void Work(std::function<void()> job, std::function<void()> done = {}) = 0;
    virtual void Ask(Question question) = 0;
    // A line at the window's bottom for some seconds: "Saved.", "Copied."
    virtual void Say(std::wstring line) = 0;
    // To another page, by its name.
    virtual void Go(std::wstring_view page) = 0;
    virtual void Close() = 0;

    virtual const Places& Where() const = 0;
    virtual bool GameRunning() = 0;                       // asks Windows each time: not in Show()
    virtual bool Open(const std::wstring& what) = 0;      // a folder, a file or an https:// address
    virtual bool Copy(const std::wstring& text) = 0;      // to the clipboard
    virtual std::wstring PickFolder(const std::wstring& title) = 0;  // empty: the player left it
    virtual void Log(const std::string& line) = 0;        // launcher.log

    // True while --shot draws the page into a picture: show good example values, read, write and start nothing.
    virtual bool Picture() const = 0;
};

struct Page {
    virtual ~Page() = default;

    // One word: the side bar shows it and `--shot <name>` finds it.
    virtual const wchar_t* Name() const = 0;

    // Everything on the page, top to bottom (Kit.h). Called for each event and each drawing; it scrolls by itself.
    virtual void Show(Kit& kit) = 0;

    // The page comes into view, or the player leaves it (another page, START, the window closes): read, save.
    virtual void Open() {}
    virtual void Leave() {}

    // About 10 times a second while the page is in view. True: draw again.
    virtual bool Tick() { return false; }

    // An amber point beside the page's name in the side bar: something there wants the player (an update).
    virtual bool Calls() const { return false; }
};

}  // namespace rv::ui
