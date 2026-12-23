// The launcher's drawing kit without a window (src/launcher/Kit.h, Page.h): shapes from text, the flow of things down a
// page, pressing by pointer, by keyboard and by name, values changed by drag and by key, scrolling, a question's block,
// and texts that do not fit. Then the frame around the pages (ShellFrame.h) and every stage of Home (HomePage.h): the one
// word on each button, nothing cut off in a small or a large window, and what Play does. Last, every page of our repository
// that the launcher opens is a file in it. Run:
//   build\bin\launcher_shell_selftest.exe
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "launcher/Kit.h"
#include "launcher/HomePage.h"
#include "launcher/Page.h"
#include "launcher/ShellFrame.h"

using namespace rv::ui;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

const Size kWindow{600, 400};

struct Bench {  // a kit, a plain canvas and one page's function
    Kit kit;
    PlainCanvas canvas;
    Kit::Show show;
    void Event(const Input& input) { kit.Run(canvas, kWindow, Kit::Pass::Event, input, show); }
    void Draw() { kit.Run(canvas, kWindow, Kit::Pass::Draw, {}, show); }
    void Click(Point at) {
        Event({Input::Move, at}), Event({Input::Down, at}), Event({Input::Up, at});
    }
    void Press(Key key, bool shift = false) {
        Input in;
        in.kind = Input::KeyDown, in.key = key, in.shift = shift;
        Event(in);
    }
};

void Shapes() {
    const Shape s = MakeShape("M2 3 L10 3 l0 4 h-2.5 V1 C1 2 3 4 5 6 Z O8 9 2.5");
    Check(s.size() == 8, "a shape's steps");
    Check(s[2].p.x == 10 && s[2].p.y == 7 && s[3].p.x == 7.5f && s[4].p.y == 1, "relative and single-axis lines");
    Check(s[5].kind == Step::Curve && s[5].b.x == 3 && s[7].kind == Step::Circle && s[7].r == 2.5f, "a curve and a circle");
    Check(MakeShape("M1 1 X4 4").size() == 1 && MakeShape("Z 4 4").empty() && MakeShape("12 3").empty(), "a wrong letter ends it");
    const Shape f = FitShape(MakeShape("M0 0 L16 16"), {16, 16}, {100, 50, 32, 64});
    Check(f[0].p.x == 100 && f[0].p.y == 66 && f[1].p.x == 132 && f[1].p.y == 98, "a shape fitted into a box keeps its proportions");
}

void Pressing() {
    Bench b;
    int pressed = 0;
    Rect at;
    b.show = [&](Kit& kit) {
        kit.Say(L"A line");
        at = kit.Area(40);
        if (kit.ButtonAt(L"Go", at)) ++pressed;
    };
    b.Draw();
    b.Click({at.x + 5, at.y + 5});
    Check(pressed == 1, "a click presses once");
    b.Draw();
    Check(pressed == 1, "drawing never presses");
    b.Event({Input::Down, {at.x + 5, at.y + 5}}), b.Event({Input::Up, {at.x + 5, at.Bottom() + 5}});
    Check(pressed == 1, "let go beside it: not pressed");
    b.Event({Input::Down, {at.x + 5, at.Bottom() + 5}}), b.Event({Input::Up, {at.x + 5, at.y + 5}});
    Check(pressed == 1, "pressed down beside it: not pressed");
    b.Press(Key::Enter);
    Check(pressed == 2, "Enter on the thing last used presses it");
    Check(b.kit.Press(b.canvas, kWindow, L"Go", b.show) && pressed == 3, "a test presses by name");
    Check(!b.kit.Press(b.canvas, kWindow, L"Stop", b.show), "and hears when there is no such thing");
}

void Values() {
    Bench b;
    bool on = false;
    int pick = 0, value = 50, changes = 0, card = -1, tab = 0;
    b.show = [&](Kit& kit) {
        if (kit.Tabs(tab, {L"One", L"Two"})) ++changes;
        if (kit.Switch(L"Vignette", on, L"Darkens the edge.", Mark::Test)) ++changes;
        if (kit.Choice(L"Turn", pick, {L"Smooth", L"Snap", L"Off"})) ++changes;
        if (kit.Number(L"Scale", value, {0, 100, 10, L"%", 50})) ++changes;
        if (kit.Cards(card, {{L"Low", L"Faster", L""}, {L"High", L"Finer", L"Tested"}})) ++changes;
    };
    b.Draw();
    b.kit.Press(b.canvas, kWindow, L"Vignette", b.show);
    Check(on && changes == 1, "a switch");
    b.Press(Key::Tab), b.Press(Key::Tab), b.Press(Key::Tab), b.Press(Key::Space);
    Check(!on && changes == 2, "Tab goes to the switch, Space turns it");
    b.Press(Key::Down), b.Press(Key::Right), b.Press(Key::Right), b.Press(Key::Right);
    Check(pick == 2 && changes == 4, "right goes through a choice and stops at its end");
    b.Press(Key::Tab), b.Press(Key::Left);
    Check(value == 40 && changes == 5, "left steps a number");
    b.kit.Press(b.canvas, kWindow, L"High", b.show);
    Check(card == 1 && changes == 6, "a card");
    b.kit.Press(b.canvas, kWindow, L"High", b.show);
    Check(changes == 6, "the lit card again: no change");
    b.kit.Press(b.canvas, kWindow, L"Two", b.show);
    Check(tab == 1 && changes == 7, "a tab");
}

void Drag() {
    Bench b;
    int value = 0;
    b.show = [&](Kit& kit) { kit.Number(L"Scale", value, {0, 100, 10}); };
    // The control ends at the right: 30 + 12 + 160 + 12 + 30 + 72 wide, in a row 48 high.
    const float track = kWindow.w - 316 + 42;
    b.Event({Input::Down, {track + 80, 24}});
    Check(value == 50, "the scale goes where it is pressed");
    b.Event({Input::Move, {track + 131, 300}});
    Check(value == 80, "and follows the pointer, also outside the row");
    b.Event({Input::Up, {track + 131, 300}}), b.Event({Input::Move, {track, 24}});
    Check(value == 80, "until it is let go");
    b.Click({track - 20, 24});
    Check(value == 70, "the minus beside it");
    b.Click({track + 160 + 20, 24});
    Check(value == 80, "the plus");
}

void Scrolling() {
    Bench b;
    std::vector<Rect> rows(20);
    int pressed = -1;
    b.show = [&](Kit& kit) {
        kit.Begin(L"page", {0, 0, kWindow.w, 300}, true);
        for (int i = 0; i < 20; ++i) {
            rows[static_cast<size_t>(i)] = kit.Area(50);
            if (kit.ButtonAt(L"B" + std::to_wstring(i), rows[static_cast<size_t>(i)])) pressed = i;
        }
        kit.End();
    };
    b.Draw();
    Check(b.kit.ContentHeight(L"page") == 1000, "the content's height");
    Input wheel;
    wheel.kind = Input::Wheel, wheel.at = {10, 10}, wheel.wheel = -1;
    b.Event(wheel), b.Draw();
    Check(b.kit.ScrollOffset(L"page") == 96 && rows[0].y == -96, "the wheel scrolls");
    b.Click({10, 299});
    Check(pressed == 7, "the thing that is there now is pressed");
    pressed = -1;
    b.Click({10, 320});
    Check(pressed == -1, "nothing below the part's edge is pressed");
    b.Press(Key::End), b.Draw();
    Check(b.kit.ScrollOffset(L"page") == 700, "End goes to the end, not further");
    b.Press(Key::Home), b.Draw();
    b.kit.DropFocus();
    for (int i = 0; i < 7; ++i) b.Press(Key::Tab), b.Draw();
    Check(rows[6].Bottom() <= 300 && rows[6].y >= 0, "the thing the keyboard is on comes into view");
}

void Blocked() {
    Bench b;
    int under = 0, over = 0;
    b.show = [&](Kit& kit) {
        kit.Block(true);
        if (kit.Button(L"Under")) ++under;
        kit.Block(false);
        if (kit.Button(L"Over")) ++over;
    };
    b.kit.Press(b.canvas, kWindow, L"Under", b.show), b.kit.Press(b.canvas, kWindow, L"Over", b.show);
    b.Press(Key::Tab), b.Press(Key::Enter);
    Check(under == 0 && over == 2, "under a question nothing is reached");
}

void Fits() {
    Bench b;
    b.show = [&](Kit& kit) {
        bool on = false;
        kit.Title(L"A title that is long enough to go on to another line of the page", L"And a line below it.");
        kit.Fact(Level::Bad, L"Headset software", L"No headset software answered. Start it, then look again, please.", L"Recheck", true);
        kit.Switch(L"A setting with a name that is far longer than any name of a setting should ever be, really", on,
                   L"With a hint that is longer still, so that it takes more than one line below the name of the setting.");
        int pick = 0;
        kit.Choice(L"Many", pick, {L"The first of them", L"The second of them", L"The third of them", L"The fourth", L"The fifth of them"});
        kit.Progress(L"Copying", 0.4f);
        kit.Paper(L"report", L"one\ntwo\nthree", 80);
    };
    b.Draw();
    Check(b.kit.cut().empty(), "long texts wrap; nothing is cut off");
    b.show = [&](Kit& kit) { kit.Write(L"far too long for its place", Type::Body, {0, 0, 40, 20}, look::kText); };
    b.Draw();
    Check(b.kit.cut().size() == 1, "a text that does not fit is reported");
}

// A drop-down: over a button, to see what the list keeps from it.
void DropDown() {
    Bench b;
    int picked = 1, changes = 0, under = 0, above = 0;
    float at = 100;
    Rect box;
    const std::vector<Option> options = {{L"First", L"What the first one is."}, {L"Second", L"What the second one is.", true}, {L"Third", L"Not on this PC.", true, true}, {L"Fourth", L""}};
    b.show = [&](Kit& kit) {
        if (kit.ButtonAt(L"Above", {0, 0, 200, 40})) ++above;
        box = {20, at, 300, Kit::TileH()};
        if (kit.DropAt(L"Pick", picked, options, box)) ++changes;
        if (kit.ButtonAt(L"Under", {20, box.Bottom() + 20, 300, 60})) ++under;
    };
    const auto open = [&] { b.Click({box.x + 10, box.y + 10}), b.Draw(); };
    b.Draw();
    Check(b.kit.ListAt() == -1, "a drop-down is shut at first");
    open();
    const Rect list = b.kit.ListBox();
    Check(b.kit.ListAt() == 1 && list.y > box.Bottom() && list.w == box.w && picked == 1 && b.kit.cut().empty(), "a click opens it under itself, on what is picked");
    const float row = list.h / 4;
    b.Click({list.x + 20, list.y + 10}), b.Draw();
    Check(picked == 0 && changes == 1 && under == 0 && b.kit.ListAt() == -1, "a click on an entry picks it and shuts the list; what is under it is not pressed");
    b.Click({box.x + 10, box.Bottom() + 40}), b.Draw();
    Check(under == 1, "shut, the button there can be pressed again");
    open();
    b.Click({list.x + 20, list.y + row * 2.6f}), b.Draw();
    Check(picked == 0 && changes == 1 && b.kit.ListAt() == 2, "one that cannot be had is not picked, and the list stays");
    b.Click({580, 380}), b.Draw();
    Check(b.kit.ListAt() == -1 && changes == 1, "a click beside it only shuts it");
    open();
    b.Click({10, 10}), b.Draw();
    Check(above == 0 && b.kit.ListAt() == -1, "... also on another button, which is not pressed");
    open(), open();
    Check(b.kit.ListAt() == -1, "a click on itself shuts it again");

    b.kit.DropFocus();
    b.Press(Key::Tab), b.Press(Key::Tab), b.Press(Key::Space), b.Draw();
    Check(b.kit.ListAt() == 0, "Tab goes there, Space opens it");
    b.Press(Key::Down), b.Press(Key::Down), b.Press(Key::Enter), b.Draw();
    Check(b.kit.ListAt() == 2 && picked == 0, "the keyboard reaches the one that cannot be had, to read why; Enter does nothing there");
    b.Press(Key::Down), b.Press(Key::Down), b.Press(Key::Enter), b.Draw();
    Check(picked == 3 && changes == 2 && b.kit.ListAt() == -1, "down to the last, not further, and Enter picks it");
    b.Press(Key::Enter), b.Press(Key::Up), b.Press(Key::Escape), b.Draw();
    Check(picked == 3 && b.kit.ListAt() == -1, "Escape leaves all as it was");
    b.Press(Key::Enter), b.Press(Key::Tab), b.Press(Key::Enter);
    Check(under == 2 && b.kit.ListAt() == -1 && picked == 3, "Tab shuts it and goes on to the next thing");
    b.Press(Key::Tab, true), b.Press(Key::Left), b.Press(Key::Right);
    Check(picked == 3 && changes == 2, "left and right do not change it by accident");
    Check(b.kit.Press(b.canvas, kWindow, L"Pick", b.show) && b.kit.Press(b.canvas, kWindow, L"Second", b.show) && picked == 1, "a test picks by name");
    Check(!b.kit.Press(b.canvas, kWindow, L"Second", b.show), "but only while the list is open");

    at = 300, picked = 0;  // near the bottom edge
    b.Draw(), open();
    Check(b.kit.ListBox().Bottom() <= box.y && b.kit.ListBox().y >= 0, "near the window's edge it opens upwards");
    b.kit.DropFocus();
    std::vector<Option> many;
    for (int i = 0; i < 20; ++i) many.push_back({L"Entry" + std::to_wstring(i), L"One of a great many."});
    int one = 19;
    b.show = [&](Kit& kit) { kit.DropAt(L"Pick", one, many, box); };
    b.Draw(), open();
    const Rect tall = b.kit.ListBox();
    Check(tall.y >= 0 && tall.Bottom() <= kWindow.h && b.kit.ListAt() == 19 && b.kit.cut().empty(), "a long list stays in the window");
    b.Press(Key::Home), b.Draw();
    b.Click({tall.x + 20, tall.y + 10});
    Check(one == 0, "it scrolls after the keyboard");
    open();
    Input wheel;
    wheel.kind = Input::Wheel, wheel.at = {tall.x + 20, tall.y + 10}, wheel.wheel = -40;
    b.Event(wheel), b.Draw();
    Check(b.kit.ListAt() > 0, "and with the wheel");
    b.show = [&](Kit& kit) { kit.Say(L"Another page."); };
    b.Draw();
    Check(b.kit.ListAt() == -1, "its page is left: the list is gone");

    int number = 100, steps = 0;
    b.show = [&](Kit& kit) {
        if (kit.StepAt(L"Scale", number, {50, 200, 10, L" %", 100}, {0, 0, 230, Kit::TileH()})) ++steps;
    };
    b.Draw();
    b.Click({201, 31}), b.Click({163, 31}), b.Click({163, 31});
    Check(number == 90 && steps == 3, "a tile with a number: its plus and its minus");
    b.Click({40, 31}), b.Press(Key::Right);
    Check(number == 100 && steps == 4, "elsewhere on it nothing changes; the keyboard's right does");
    for (int i = 0; i < 30; ++i) b.Press(Key::Left);
    Check(number == 50, "and it stops at the least");
}

struct FakeHost : Host {
    std::vector<std::function<void()>> works, dones;  // not run until the test says so
    std::wstring said, went, kept, opened;
    std::vector<Question> asked;
    Places places{L"C:\\mod\\", L"C:\\game\\", L"C:\\data\\"};
    bool picture = false, running = false;
    void Redraw() override {}
    void Work(std::function<void()> work, std::function<void()> done) override { works.push_back(work), dones.push_back(done); }
    void Ask(Question q) override { asked.push_back(q); }
    void Say(std::wstring line) override { said = line; }
    void Go(std::wstring_view page) override { went = page; }
    void Close() override {}
    void KeepOpen(std::wstring why) override { kept = why; }
    const Places& Where() const override { return places; }
    void FindAgain() override {}
    bool GameRunning() override { return running; }
    bool Open(const std::wstring& what) override { return opened = what, true; }
    bool Copy(const std::wstring&) override { return true; }
    std::wstring PickFolder(const std::wstring&) override { return {}; }
    void Log(const std::string&) override {}
    bool Picture() const override { return picture; }
};

struct PlainPage : Page {
    const wchar_t* name;
    int opened = 0, left = 0, pressed = 0;
    explicit PlainPage(const wchar_t* n) : name(n) {}
    const wchar_t* Name() const override { return name; }
    void Show(Kit& kit) override {
        kit.Title(name);
        if (kit.Button(L"Do")) ++pressed;
    }
    void Open() override { ++opened; }
    void Leave() override { ++left; }
};

void Frame() {
    ShellFrame frame;
    frame.pages.push_back(std::make_unique<PlainPage>(L"One"));
    frame.pages.push_back(std::make_unique<PlainPage>(L"Two"));
    auto* one = static_cast<PlainPage*>(frame.pages[0].get());
    auto* two = static_cast<PlainPage*>(frame.pages[1].get());
    Bench b;
    const Size window{1000, 680};
    b.show = [&](Kit& kit) { frame.Show(kit, window); };
    auto event = [&](Input in) {
        if (!frame.Press(in)) b.kit.Run(b.canvas, window, Kit::Pass::Event, in, b.show);
        frame.Settle(b.kit);
    };
    auto press = [&](const wchar_t* name) {
        const bool found = b.kit.Press(b.canvas, window, name, b.show);
        frame.Settle(b.kit);
        return found;
    };
    b.kit.Run(b.canvas, window, Kit::Pass::Draw, {}, b.show);
    Check(frame.Current() == one, "the first page is in view");
    event({Input::Down, {60, 22 + 42 + 20}}), event({Input::Up, {60, 22 + 42 + 20}});
    Check(frame.Current() == two && one->left == 1 && two->opened == 1, "a click on a name leaves one page and opens the other");
    press(L"Two");
    Check(two->opened == 1, "its own name again: nothing");
    Check(frame.Find(L"oNE") == 0 && frame.Find(L"Three") == -1, "a page by its name, whatever the capitals");
    frame.Go(L"Three"), frame.Settle(b.kit);
    Check(frame.Current() == two, "a page that is not there: stays");

    int done = 0;
    auto ask = [&] { frame.question = Question{L"Uninstall?", L"Your saves stay.", L"Uninstall", L"Cancel", [&] { ++done; }}; };
    ask();
    Check(!press(L"Do") && two->pressed == 0, "under a question the page cannot be pressed");
    press(L"Cancel");
    Check(!frame.question && done == 0, "Cancel does nothing and takes the question away");
    ask(), press(L"Uninstall");
    Check(!frame.question && done == 1, "the amber word does it");
    Input key;
    key.kind = Input::KeyDown, key.key = Key::Escape;
    ask(), event(key);
    Check(!frame.question && done == 1, "Escape is Cancel");
    key.key = Key::Enter;
    ask(), event(key);
    Check(!frame.question && done == 2, "Enter is the amber word");
    ask();
    key.key = Key::Tab, event(key);
    key.key = Key::Enter, event(key);
    Check(!frame.question && done == 2, "after Tab, Enter is the button the keyboard is on: Cancel comes first");

    // With small print: as much as there is room for, the rest by the keyboard or the wheel, and Enter is still the amber word.
    bool fits = true;
    std::wstring terms;
    for (int i = 0; i < 60; ++i) terms += L"A line of the terms that is long enough to go on to a second one.\n";
    for (const Size s : {Size{look::kWindowMinW, look::kWindowMinH}, window}) {
        ask();
        frame.question->paper = terms;
        const Kit::Show show = [&](Kit& kit) { frame.Show(kit, s); };
        b.kit.Run(b.canvas, s, Kit::Pass::Draw, {}, show);
        fits = fits && b.kit.cut().empty();
        key.key = Key::PageDown;
        if (!frame.Press(key)) b.kit.Run(b.canvas, s, Kit::Pass::Event, key, show);
        Check(b.kit.ScrollOffset(L"paper") > 0, "Page Down scrolls the small print");
        b.kit.ToTop(L"paper");
        key.key = Key::Enter, event(key);
    }
    Check(fits && done == 4, "a question with small print fits its window, and Enter accepts");
}

constexpr Stage kStages[] = {Stage::Looking, Stage::NoGame,      Stage::NotInstalled, Stage::Installing,
                             Stage::Ready,   Stage::UpdateThere, Stage::GameRunning,  Stage::Wrong};

void Home_() {
    // Every stage, in small and large windows: one word on each button, nothing cut off.
    FakeHost host;
    host.picture = true;
    ShellFrame frame;
    frame.version = L"0.1.0";
    frame.pages.push_back(std::make_unique<HomePage>(host, HomePage::Parts{}));
    auto* home = static_cast<HomePage*>(frame.pages[0].get());
    Kit kit;
    PlainCanvas canvas;
    bool oneWord = true, fits = true;
    for (Stage stage : kStages) {
        home->Example(stage);
        for (const Size window : {Size{look::kWindowMinW, look::kWindowMinH}, Size{look::kWindowW, look::kWindowH}, Size{2400, 1300}}) {
            kit.Run(canvas, window, Kit::Pass::Draw, {}, [&](Kit& k) { frame.Show(k, window); });
            for (const std::wstring& word : kit.buttons()) oneWord = oneWord && !word.empty() && word.find(L' ') == std::wstring::npos;
            fits = fits && kit.cut().empty();
        }
    }
    Check(oneWord, "one word on every button of Home");
    Check(fits, "nothing on Home is cut off, at any stage, in small and large windows");
}

void Play() {
    FakeHost host;
    Stand stand = ExampleStand(Stage::NotInstalled);
    int installed = 0, updated = 0, looks = 0, started = 0, saved = 0, ended = 0;
    stand.big.press = [&] { ++installed; };
    HomePage::Start answer{false, L"Steam is not running.", L""};
    HomePage::Parts parts;
    parts.stand = [&](Host&) { return stand; };
    parts.look = [&](Host&) { ++looks; };
    parts.start = [&](const std::function<void(const std::wstring&)>& say) {
        say(L"Backing up your saves..."), say(L"Mod: C:\\mod\\rubiconvr.asi"), ++started;
        return answer;
    };
    parts.beforeStart = [&] { ++saved; };
    parts.ended = [&] { ++ended; };
    HomePage home(host, parts);
    Bench b;
    b.show = [&](Kit& kit) { home.Show(kit); };
    auto press = [&](const wchar_t* name) { return b.kit.Press(b.canvas, kWindow, name, b.show); };

    home.Open();
    Check(looks == 1, "opening Home looks");
    Check(home.Quiet() && press(L"Install") && installed == 1 && started == 0, "Install does the installer's part, and starts nothing");
    stand = ExampleStand(Stage::UpdateThere);
    stand.second.press = [&] { ++updated; };
    Check(!home.Quiet() && press(L"Update") && updated == 1, "Update stands beside Play");
    Check(press(L"Play") && home.Starting() && saved == 1 && host.works.size() == 1, "Play saves, then starts on a thread");
    Check(!host.kept.empty() && !press(L"Play") && host.works.size() == 1, "while it starts: no second start, and the window stays");
    host.works[0](), host.dones[0]();
    Check(started == 1 && !home.Starting() && host.kept.empty() && looks == 2, "afterwards the window may close, and it looks again");
    Check(press(L"Log") && host.opened == L"C:\\data\\launcher.log", "a start that failed offers the log");
    answer.started = true, answer.note = L"The first time.";
    press(L"Play"), host.works[1](), host.dones[1]();
    Check(!press(L"Log") && host.said == L"The first time.", "a start that worked does not, and says what is worth knowing");
    stand = ExampleStand(Stage::GameRunning);
    Check(!press(L"Play"), "while the game runs there is no Play");
    host.running = true, looks = 0;
    for (int i = 0; i < 60; ++i) home.Tick();
    Check(looks == 0 && ended == 0, "while it runs nothing is asked");
    host.running = false;
    for (int i = 0; i < 30; ++i) home.Tick();
    Check(looks == 1 && ended == 1, "when it has ended the player's settings go back and Home looks again");
}

// --- The addresses of our own repository ------------------------------------------------------------------------------
// Only what the sources say, no network. The file has to be there with the same capital letters: GitHub looks at them, Windows
// does not. On GitHub it opens once the branch that brings the file is on main.

namespace fs = std::filesystem;

bool InRepo(const fs::path& root, const std::string& file) {
    fs::path at = root;
    for (const fs::path& part : fs::path(file)) {
        std::error_code error;
        bool found = false;
        for (fs::directory_iterator it(at, error), end; !error && it != end; it.increment(error)) {
            if (it->path().filename() == part) {
                found = true;
                break;
            }
        }
        if (!found) return false;
        at /= part;
    }
    return !file.empty() && fs::is_regular_file(at);
}

struct Opened {
    int pages = 0, forms = 0;
    std::vector<std::string> missing;
};

void ReadAddresses(const fs::path& root, const std::string& source, Opened& o) {
    const auto each = [&](const std::string& before, const std::string& folder, int& count) {
        for (size_t at = source.find(before); at != std::string::npos; at = source.find(before, at)) {
            at += before.size();
            const std::string file = folder + source.substr(at, source.find_first_of("\"#?&) \r\n", at) - at);
            ++count;
            if (!InRepo(root, file)) o.missing.push_back(file);
        }
    };
    each("/blob/main/", "", o.pages);
    each("/issues/new?template=", ".github/ISSUE_TEMPLATE/", o.forms);
}

void Addresses() {
    const fs::path root = RV_SOURCE_DIR;
    Opened made;
    ReadAddresses(root, "Open(source + L\"/blob/main/README.md\"); L\"https://x/blob/main/docs/NONE.md#a\"; L\"/blob/main/Readme.md\"", made);
    Check(made.pages == 3 && made.missing == std::vector<std::string>{"docs/NONE.md", "Readme.md"}, "a page that is not there is found, also by its capital letters");
    Opened o;
    int files = 0;
    std::error_code error;
    for (fs::recursive_directory_iterator it(root / "src" / "launcher", error), end; !error && it != end; it.increment(error)) {
        if (!it->is_regular_file()) continue;
        std::ifstream in(it->path(), std::ios::binary);
        ReadAddresses(root, std::string(std::istreambuf_iterator<char>(in), {}), o);
        ++files;
    }
    Check(files > 20 && o.pages > 0 && o.forms > 0, "the launcher's sources were read, and addresses found in them");
    for (const std::string& file : o.missing) std::printf("      not in the repository: %s\n", file.c_str());
    Check(o.missing.empty(), "every page of our repository that the launcher opens is a file in it");
}
}  // namespace

int main() {
    Shapes(), Pressing(), Values(), Drag(), Scrolling(), Blocked(), Fits(), DropDown(), Frame(), Home_(), Play(), Addresses();
    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
