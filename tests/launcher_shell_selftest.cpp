// The launcher's drawing kit without a window (src/launcher/Kit.h, Page.h): shapes from text, the flow of things down a
// page, pressing by pointer, by keyboard and by name, values changed by drag and by key, scrolling, a question's block,
// and texts that do not fit. Run:
//   build\bin\launcher_shell_selftest.exe
#include <cstdio>
#include <string>
#include <vector>

#include "launcher/Kit.h"
#include "launcher/Page.h"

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
}  // namespace

int main() {
    Shapes(), Pressing(), Values(), Drag(), Scrolling(), Blocked(), Fits();
    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
