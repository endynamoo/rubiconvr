#pragma once

// The launcher's drawing kit. A page is ONE function that lists what is on it, top to bottom:
//
//     void Show(Kit& kit) override {
//         kit.Title(L"Comfort", L"How the world moves around you.");
//         kit.Head(L"Turning");
//         if (kit.Choice(L"Turn", turn_, {L"Smooth", L"Snap"}, L"Snap turns in steps.")) Save();
//         if (kit.Number(L"Step", step_, {15, 90, 15, L"\u00B0", 45})) Save();
//         if (kit.Button(L"Default")) Reset();
//     }
//
// The kit runs that function once for every event (a click, a key, the wheel) and once to draw. It places the things
// under each other, measures and wraps the text, scrolls, draws, and knows what the pointer and the keyboard are on.
// So a page has no coordinates, no scaling and no key handling of its own, and nothing can overlap. A thing that can be
// pressed returns true ONCE, while the event is handled, never while drawing: do the work there and then.
//
// Rules for a page:
//   - The same things in the same order in both runs: change what is shown only from an event, from Tick() or from Host.
//   - Never wait inside Show(): slow work goes through Host::Work (Page.h).
//   - Something the kit has not: `Rect r = kit.Area(height)` gives a place, `kit.canvas()` draws in it (it swallows
//     drawing while an event is handled), `kit.Touch(L"name", rect)` makes any part of it pressable.
//   - One word on a button. `kit.buttons()` lists them and launcher_shell_selftest refuses a second word.
//
// Pure: no Windows code, so a test can run a page without a window (tests/launcher_shell_selftest.cpp shows how):
//     Kit kit; PlainCanvas canvas; kit.Press(canvas, size, L"Default", show);
//
// Written for Rubicon Eyes. What Genkō's launcher taught it (endynamoo/tsushimavr, MIT, same author, src/launcher/
// Launcher.cpp): one word per button, a problem's button beside the problem, the focused row scrolled into view.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "launcher/Look.h"

namespace rv::ui {

// --- Places ------------------------------------------------------------------------------------------------------

struct Point {
    float x = 0, y = 0;
};

struct Size {
    float w = 0, h = 0;
};

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    float Right() const { return x + w; }
    float Bottom() const { return y + h; }
    Point Center() const { return {x + w / 2, y + h / 2}; }
    bool Has(Point p) const { return p.x >= x && p.x < x + w && p.y >= y && p.y < y + h; }
    Rect Inset(float dx, float dy) const { return {x + dx, y + dy, std::max(0.0f, w - 2 * dx), std::max(0.0f, h - 2 * dy)}; }
    Rect Inset(float d) const { return Inset(d, d); }
};

inline Rect Cross(const Rect& a, const Rect& b) {
    const float x = std::max(a.x, b.x), y = std::max(a.y, b.y);
    const float right = std::min(a.Right(), b.Right()), bottom = std::min(a.Bottom(), b.Bottom());
    return {x, y, std::max(0.0f, right - x), std::max(0.0f, bottom - y)};
}

// --- Text and shapes ---------------------------------------------------------------------------------------------

enum class Type {
    Hero,    // PLAY
    Title,   // a page's name
    Head,    // a heading: small spaced capitals
    Strong,  // a setting's name, a card's name
    Body,    // sentences
    Small,   // hints
    Button,  // words on buttons
    Number,  // values: every digit equally wide
    Big,     // one large value
    Value,   // what is chosen, on a tile
    Mono,    // logs and reports
    Count
};

enum class Align { Left, Center, Right };

// One step of a drawn shape. Move and Line use p; Curve uses a, b and p; Circle is a whole circle of radius r at p.
struct Step {
    enum Kind { Move, Line, Curve, Close, Circle } kind = Move;
    Point p, a, b;
    float r = 0;
};
using Shape = std::vector<Step>;

// A shape from short text, as in SVG paths: M L H V C Z (capitals: absolute; small: relative to the last point), and
// one of our own: O cx cy r, a circle. "M2 12 L22 12 O12 12 4". Unknown letters end it.
inline Shape MakeShape(std::string_view text) {
    Shape shape;
    size_t i = 0;
    auto skip = [&] {
        while (i < text.size() && (text[i] == ' ' || text[i] == ',' || text[i] == '\n' || text[i] == '\r')) ++i;
    };
    auto isNumber = [&] {
        skip();
        return i < text.size() && (text[i] == '-' || text[i] == '.' || (text[i] >= '0' && text[i] <= '9'));
    };
    auto number = [&]() -> float {
        skip();
        float sign = 1, value = 0, place = 0;
        if (i < text.size() && text[i] == '-') sign = -1, ++i;
        for (; i < text.size(); ++i) {
            if (text[i] == '.' && place == 0) {
                place = 1;
            } else if (text[i] >= '0' && text[i] <= '9') {
                if (place == 0) {
                    value = value * 10 + static_cast<float>(text[i] - '0');
                } else {
                    place /= 10;
                    value += place * static_cast<float>(text[i] - '0');
                }
            } else {
                break;
            }
        }
        return sign * value;
    };
    Point at, start;
    char command = 0;
    for (skip(); i < text.size(); skip()) {
        if (!isNumber()) command = text[i++];
        const bool relative = command >= 'a' && command <= 'z';
        const Point from = relative ? at : Point{};
        auto point = [&] {
            const float x = number();
            const float y = number();
            return Point{from.x + x, from.y + y};
        };
        Step step;
        switch (command) {
            case 'M': case 'm':
                step.kind = Step::Move, step.p = start = at = point();
                command = relative ? 'l' : 'L';  // more numbers after it are lines, as in SVG
                break;
            case 'L': case 'l': step.kind = Step::Line, step.p = at = point(); break;
            case 'H': case 'h': step.kind = Step::Line, step.p = at = {from.x + number(), at.y}; break;
            case 'V': case 'v': step.kind = Step::Line, step.p = at = {at.x, from.y + number()}; break;
            case 'C': case 'c': step.kind = Step::Curve, step.a = point(), step.b = point(), step.p = at = point(); break;
            case 'O': case 'o': step.kind = Step::Circle, step.p = point(), step.r = number(); break;
            case 'Z': case 'z':
                step.kind = Step::Close, at = start;
                if (isNumber()) return shape;  // numbers after Z: a mistake
                break;
            default: return shape;
        }
        shape.push_back(step);
    }
    return shape;
}

// The shape drawn on a grid of `grid` units, moved and scaled into `box` (kept in proportion, in the middle).
inline Shape FitShape(Shape shape, Size grid, const Rect& box) {
    const float scale = std::min(box.w / grid.w, box.h / grid.h);
    const Point move{box.x + (box.w - grid.w * scale) / 2, box.y + (box.h - grid.h * scale) / 2};
    auto fit = [&](Point p) { return Point{move.x + p.x * scale, move.y + p.y * scale}; };
    for (Step& s : shape) s.p = fit(s.p), s.a = fit(s.a), s.b = fit(s.b), s.r *= scale;
    return shape;
}

// --- The canvas: what a page draws on ------------------------------------------------------------------------------

struct Canvas {
    virtual ~Canvas() = default;
    // How large the text is. width 0: on one line; else wrapped into that width.
    virtual Size Measure(std::wstring_view text, Type type, float width = 0) = 0;
    // One line in the middle of the box's height, cut with "..." if the box is too narrow; or wrapped from its top.
    virtual void Text(std::wstring_view text, Type type, const Rect& box, Color color, Align align = Align::Left,
                      bool wrap = false) = 0;
    virtual void Fill(const Rect& box, Color color) = 0;
    virtual void Frame(const Rect& box, Color color, float width = look::kHair) = 0;  // inside the box
    virtual void Line(Point a, Point b, Color color, float width = look::kHair) = 0;
    virtual void Outline(const Shape& shape, Color color, float width = look::kHair) = 0;
    virtual void Solid(const Shape& shape, Color color) = 0;
    // A picture out of a file (GIF, PNG, JPG), as large as fits into the box, in its middle. `frame` counts up without end and
    // goes round the file's own frames. False: there is no such picture; draw something else.
    virtual bool Picture(const std::wstring& file, int frame, const Rect& box) = 0;
    virtual void PushClip(const Rect& box) = 0;
    virtual void PopClip() = 0;
};

// A canvas that draws nothing and measures by rule of thumb: for tests. (The kit also uses its drawing half while an
// event is handled.)
struct PlainCanvas : Canvas {
    static Size Letter(Type type) {
        switch (type) {
            case Type::Hero: return {18, 40};
            case Type::Title: return {15, 34};
            case Type::Head: return {8.6f, 16};
            case Type::Small: return {6.4f, 17};
            case Type::Big: return {24, 48};
            case Type::Value: return {10.4f, 24};
            case Type::Mono: return {6.6f, 16};
            default: return {7.6f, 20};
        }
    }
    Size Measure(std::wstring_view text, Type type, float width = 0) override {
        const Size letter = Letter(type);
        float widest = 0, line = 0, lines = 1;
        for (size_t i = 0; i < text.size();) {  // whole words, as a real one wraps
            if (text[i] == L'\n') {
                widest = std::max(widest, line), line = 0, ++lines, ++i;
                continue;
            }
            size_t end = i;
            while (end < text.size() && text[end] != L' ' && text[end] != L'\n') ++end;
            const float word = static_cast<float>(end - i) * letter.w;
            if (width > 0 && line > 0 && line + word > width) widest = std::max(widest, line - letter.w), line = 0, ++lines;
            line += word;
            if (end < text.size() && text[end] == L' ') line += letter.w, ++end;
            i = end;
        }
        return {std::max(widest, line), lines * letter.h};
    }
    void Text(std::wstring_view, Type, const Rect&, Color, Align, bool) override {}
    void Fill(const Rect&, Color) override {}
    void Frame(const Rect&, Color, float) override {}
    void Line(Point, Point, Color, float) override {}
    void Outline(const Shape&, Color, float) override {}
    void Solid(const Shape&, Color) override {}
    bool Picture(const std::wstring&, int, const Rect&) override { return false; }
    void PushClip(const Rect&) override {}
    void PopClip() override {}
};

// --- What the player does --------------------------------------------------------------------------------------------

enum class Key { None, Tab, Enter, Space, Escape, Left, Right, Up, Down, PageUp, PageDown, Home, End };

struct Input {
    enum Kind { None, Move, Down, Up, Leave, Wheel, KeyDown } kind = None;
    Point at;
    float wheel = 0;  // notches, away from the player is positive
    Key key = Key::None;
    bool shift = false;
};

// --- Marks and rows ---------------------------------------------------------------------------------------------------

// Wait: being looked up. Good: fine. Note: worth knowing, stops nothing. Bad: must be mended first.
enum class Level { Wait, Good, Note, Bad };

// Test: the flask, for a feature that is not proven in the headset yet, on or off.
enum class Mark { None, Test };

enum class ButtonKind {
    Plain,  // a frame
    Main,   // solid amber: the one thing to do next. At most one on a page.
    Quiet,  // only the word
};

struct Card {
    std::wstring title, line, foot;
};

// One entry of a drop-down: its word, a short line on what you get, the flask, and whether it can be picked. One that is `off` is still
// there, and its line says why.
struct Option {
    std::wstring word, line;
    bool test = false, off = false;
};

// How a drop-down looks while its list is shut.
struct DropLook {
    bool big = false;      // the page's large one
    bool test = false;     // the flask before the value
    std::wstring value;    // in place of the picked entry's word
    float part = -2;       // something runs on it: 0 to 1, below 0 no telling; -2: nothing runs
};

// A number's range. `normal`: marked on the scale (the mod's default).
struct Range {
    int least = 0, most = 100, step = 1;
    std::wstring unit;
    int normal = INT32_MIN;
};

// --- The kit ----------------------------------------------------------------------------------------------------------

class Kit {
public:
    using Show = std::function<void(Kit&)>;

    // ===== For a page: things under each other =====

    // The page's name, and one line about it.
    void Title(std::wstring_view text, std::wstring_view line = {}) {
        const Rect r = Take(canvas_->Measure(text, Type::Title, Width()).h);
        Write(text, Type::Title, r, look::kText, Align::Left, true);
        if (!line.empty()) Space(4), Say(line);
        Space(look::kGap);
    }

    // A heading, with a rule under it and, if given, a line that explains the group.
    void Head(std::wstring_view text, std::wstring_view line = {}) {
        Space(look::kSection);
        const Rect r = Take(18);
        Write(text, Type::Head, r, look::kDim);
        Space(6);
        paint_->Fill(Take(look::kHair), look::kLine);
        if (!line.empty()) Space(look::kGap), Say(line, look::kDim, Type::Small);
        Space(4);
    }

    // A paragraph.
    void Say(std::wstring_view text, Color color = look::kDim, Type type = Type::Body) {
        const Rect r = Take(canvas_->Measure(text, type, Width()).h);
        Write(text, type, r, color, Align::Left, true);
    }

    void Space(float height) { Top().y += height; }

    // Things after Row() stand beside each other (and go on to the next line when there is no room) until EndRow().
    void Row(Align align = Align::Left) {
        Flow& f = Top();
        f.row = true, f.rowX = f.box.x, f.rowH = 0;
        const auto known = rowWidths_.find(RowKey());  // as wide as it was the last time
        if (align != Align::Left && known != rowWidths_.end()) {
            const float free = std::max(0.0f, f.box.w - known->second);
            f.rowX += align == Align::Center ? free / 2 : free;
        }
        f.rowStart = f.rowX;
    }
    void EndRow() {
        Flow& f = Top();
        rowWidths_[RowKey()] = std::max(0.0f, f.rowX - f.rowStart - look::kGapWide);
        f.row = false, f.y += f.rowH, ++f.rows;
    }

    // A button. One word. True once, when it was pressed.
    bool Button(std::wstring_view word, ButtonKind kind = ButtonKind::Plain, float least = look::kButtonMin) {
        const float text = canvas_->Measure(word, Type::Button).w;
        const float w = kind == ButtonKind::Quiet ? text + 2 * look::kGap : std::max(least, text + 2 * look::kButtonPad);
        return ButtonAt(word, Inline(w, look::kButtonH), kind);
    }

    // The same at a place of the page's own (Area).
    bool ButtonAt(std::wstring_view word, const Rect& r, ButtonKind kind = ButtonKind::Plain, Type type = Type::Button) {
        buttons_.push_back(std::wstring(word));
        const Item it = Touch(word, r);
        const bool main = kind == ButtonKind::Main;
        Color back = look::kGround, line = look::kLineHot, ink = look::kText;
        if (!it.enabled) {
            line = look::kLine, ink = look::kFaint;
            if (main) back = look::kPanel;
        } else if (main) {
            back = line = it.held ? look::kAmberDeep : it.hot ? look::kAmberHot : look::kAmber;
            ink = look::kOnAmber;
        } else if (it.held) {
            back = look::kLine;
        } else if (it.hot) {
            back = look::kPanelHot, line = look::kText;
        }
        if (kind != ButtonKind::Quiet) {
            paint_->Fill(r, back);
            paint_->Frame(r, line);
        } else if (it.hot) {
            paint_->Fill({r.x + look::kGap, r.Bottom() - 8, r.w - 2 * look::kGap, look::kHair}, look::kAmber);
        }
        Write(word, type, r, ink, Align::Center);
        FocusRing(it, r);
        return it.pressed;
    }

    // On or off. True when it was changed (`on` holds the new value).
    bool Switch(std::wstring_view name, bool& on, std::wstring_view hint = {}, Mark mark = Mark::None) {
        constexpr float kW = 44, kH = 22;
        const RowPlace row = BeginRow(name, hint, mark, kW);
        const Item it = Touch(name, row.all);
        if (it.pressed) on = !on;
        PaintRow(row, it, name, hint, mark);
        const Rect box{row.all.Right() - kW, std::floor(row.middle - kH / 2), kW, kH};
        paint_->Fill(box, look::kNight);
        paint_->Frame(box, !it.enabled ? look::kLine : on ? look::kAmber : it.hot ? look::kText : look::kLineHot);
        const Rect knob{on ? box.Right() - 20 : box.x + 4, box.y + 4, 16, kH - 8};
        paint_->Fill(knob, !it.enabled ? look::kFaint : on ? look::kAmber : look::kDim);
        FocusRing(it, row.all);
        return it.pressed;
    }

    // One of a few. True when it was changed. Left and right change it when the keyboard is on it.
    bool Choice(std::wstring_view name, int& picked, const std::vector<std::wstring>& options, std::wstring_view hint = {},
                Mark mark = Mark::None) {
        constexpr float kH = 30, kPad = 14;
        const int count = static_cast<int>(options.size());
        float want = 0, widest = 0;
        std::vector<float> widths;
        for (const std::wstring& o : options) {
            widths.push_back(std::max(52.0f, std::ceil(canvas_->Measure(o, Type::Button).w) + 2 * kPad));
            want += widths.back(), widest = std::max(widest, widths.back());
        }
        const float wide = Width();
        const bool strip = want <= wide;  // else: one at a time, with arrows
        const float control = strip ? want : std::min(wide, widest + 2 * kH);
        const bool below = control > wide * 0.62f;  // on a line of its own, under the name
        const RowPlace row = BeginRow(name, hint, mark, below ? 0 : control, below ? kH + 14 : 0);
        const Item it = Touch(name, row.all);
        Rect box{row.all.Right() - control, std::floor(row.middle - kH / 2), control, kH};
        if (below) box = {row.all.x, row.all.Bottom() - kH - 14, control, kH};
        const int before = picked;
        int next = picked;
        if (it.key == Key::Left) next = std::max(0, picked - 1);
        if (it.key == Key::Right) next = std::min(count - 1, picked + 1);
        if (it.pressed && !it.byPointer && count) next = (picked + 1) % count;
        PaintRow(row, it, name, hint, mark);
        paint_->Fill(box, look::kNight);
        if (strip) {
            float x = box.x;
            for (int i = 0; i < count; ++i) {
                const Rect cell{x, box.y, widths[static_cast<size_t>(i)], kH};
                x += cell.w;
                const bool hot = it.hot && cell.Has(pointer_);
                if (it.pressed && it.byPointer && cell.Has(pointer_)) next = i;
                const bool lit = i == picked;
                if (lit || hot) paint_->Fill(cell, look::kPanelHot);
                Write(options[static_cast<size_t>(i)], Type::Button, cell,
                      !it.enabled ? look::kFaint : lit || hot ? look::kText : look::kDim, Align::Center);
                if (i) paint_->Fill({cell.x, cell.y, look::kHair, cell.h}, look::kLine);
            }
        } else if (count > 0) {
            const Rect less{box.x, box.y, kH, kH}, more{box.Right() - kH, box.y, kH, kH};
            if (it.pressed && it.byPointer) {
                next = less.Has(pointer_)   ? std::max(0, picked - 1)
                       : more.Has(pointer_) ? std::min(count - 1, picked + 1)
                                            : (picked + 1) % count;
            }
            Arrow(less, false, it.enabled && picked > 0, it.hot && less.Has(pointer_));
            Arrow(more, true, it.enabled && picked < count - 1, it.hot && more.Has(pointer_));
            Write(picked >= 0 && picked < count ? options[static_cast<size_t>(picked)] : L"-", Type::Button, box.Inset(kH, 0),
                  it.enabled ? look::kText : look::kFaint, Align::Center);
        }
        paint_->Frame(box, it.enabled && it.hot ? look::kLineHot : look::kLine);
        if (strip && picked >= 0 && picked < count) {  // over the frame, so it reads as lit
            float x = box.x;
            for (int i = 0; i < picked; ++i) x += widths[static_cast<size_t>(i)];
            paint_->Fill({x, box.Bottom() - look::kMark, widths[static_cast<size_t>(picked)], look::kMark},
                         it.enabled ? look::kAmber : look::kFaint);
        }
        FocusRing(it, row.all);
        picked = next;
        return picked != before;
    }

    // A number on a scale. True when it was changed. Left and right step it when the keyboard is on it.
    bool Number(std::wstring_view name, int& value, const Range& range, std::wstring_view hint = {}, Mark mark = Mark::None) {
        constexpr float kH = 30, kValue = 72, kTrack = 160, kControl = kH + 12 + kTrack + 12 + kH + kValue;
        const RowPlace row = BeginRow(name, hint, mark, kControl);
        const Item it = Touch(name, row.all);
        const Rect box{row.all.Right() - kControl, std::floor(row.middle - kH / 2), kControl, kH};
        const Rect less{box.x, box.y, kH, kH}, track{less.Right() + 12, box.y, kTrack, kH}, more{track.Right() + 12, box.y, kH, kH};
        const Rect words{more.Right(), box.y, kValue, kH};
        const int before = value;
        auto fit = [&](float v) {
            const float steps = (v - static_cast<float>(range.least)) / static_cast<float>(std::max(1, range.step));
            return std::clamp(range.least + static_cast<int>(std::lround(steps)) * range.step, range.least, range.most);
        };
        const bool click = it.pressed && it.byPointer;
        if (it.key == Key::Left || (click && less.Has(pointer_))) value = fit(static_cast<float>(value - range.step));
        if (it.key == Key::Right || (click && more.Has(pointer_))) value = fit(static_cast<float>(value + range.step));
        const float span = static_cast<float>(std::max(1, range.most - range.least));
        // The scale follows the pointer while it is held, wherever that goes.
        const Rect grab{track.x - 6, track.y, track.w + 12, track.h};
        if (pass_ == Pass::Event && it.held && grab.Has(down_)) {
            value = fit(static_cast<float>(range.least) + std::clamp((pointer_.x - track.x) / track.w, 0.0f, 1.0f) * span);
        }
        PaintRow(row, it, name, hint, mark);
        const float mid = std::floor(track.y + track.h / 2);
        auto place = [&](int v) {
            return track.x + track.w * static_cast<float>(std::clamp(v, range.least, range.most) - range.least) / span;
        };
        for (int i = 0; i <= 10; ++i) {  // the scale's strokes
            const float tall = i % 5 == 0 ? 9.0f : 5.0f;
            paint_->Fill({track.x + track.w * static_cast<float>(i) / 10, mid - tall, look::kHair, tall}, look::kLine);
        }
        paint_->Fill({track.x, mid, track.w, look::kHair}, look::kLineHot);
        if (range.normal != INT32_MIN) paint_->Fill({place(range.normal), mid + 3, look::kHair, 6}, look::kDim);
        const float at = place(value);
        paint_->Fill({track.x, mid, at - track.x, look::kMark}, it.enabled ? look::kAmber : look::kFaint);
        paint_->Fill({at - 2, mid - 8, 5, 17}, !it.enabled ? look::kFaint : it.hot || it.held ? look::kAmberHot : look::kAmber);
        Sign(less, false, it.enabled && value > range.least, it.hot && less.Has(pointer_));
        Sign(more, true, it.enabled && value < range.most, it.hot && more.Has(pointer_));
        const std::wstring text = (value < 0 ? L"\u2212" : L"") + std::to_wstring(std::abs(value)) + range.unit;
        Write(text, Type::Number, words, it.enabled ? look::kText : look::kFaint, Align::Right);
        FocusRing(it, row.all);
        return value != before;
    }

    // One of several, on a row: the picked one in a box at the right, the list opens over the page. True when another one was picked.
    bool Drop(std::wstring_view name, int& picked, const std::vector<Option>& options, std::wstring_view hint = {}, Mark mark = Mark::None) {
        constexpr float kH = 34;
        const float control = std::min(240.0f, Width() * 0.5f);
        const RowPlace row = BeginRow(name, hint, mark, control);
        const Rect box{row.all.Right() - control, std::floor(row.middle - kH / 2), control, kH};
        bool changed = false;
        const Item it = DropItem(name, picked, options, box, &changed);
        PaintRow(row, Item{.id = it.id, .enabled = it.enabled}, name, hint, mark);
        PaintDrop(it, box, picked, options, {});
        return changed;
    }

    // The same as a tile at a place of the page's own: its name in small capitals over what is picked.
    bool DropAt(std::wstring_view name, int& picked, const std::vector<Option>& options, const Rect& r, const DropLook& look = {}) {
        bool changed = false;
        const Item it = DropItem(name, picked, options, r, &changed);
        const Color ink = PaintTile(it, r, name);
        PaintDrop(it, r, picked, options, look, true, ink);
        return changed;
    }
    static float TileH(bool big = false) { return big ? 72.0f : 62.0f; }

    // A number as a tile: a step down and a step up at its right. Left and right step it when the keyboard is on it.
    bool StepAt(std::wstring_view name, int& value, const Range& range, const Rect& r) {
        constexpr float kSign = 30;
        const Item it = Touch(name, r);
        const Color ink = PaintTile(it, r, name);
        const Rect more{r.Right() - 14 - kSign, std::floor(r.y + (r.h - kSign) / 2), kSign, kSign}, less{more.x - look::kGap - kSign, more.y, kSign, kSign};
        const int before = value;
        const bool click = it.pressed && it.byPointer;
        if (it.key == Key::Left || (click && less.Has(pointer_))) value = std::max(range.least, value - range.step);
        if (it.key == Key::Right || (click && more.Has(pointer_))) value = std::min(range.most, value + range.step);
        Sign(less, false, it.enabled && value > range.least, it.hot && less.Has(pointer_));
        Sign(more, true, it.enabled && value < range.most, it.hot && more.Has(pointer_));
        Write(std::to_wstring(value) + range.unit, Type::Value, {r.x + 14, r.Bottom() - 34, less.x - r.x - 22, 24}, ink);
        FocusRing(it, r);
        return value != before;
    }

    // Presets: cards beside each other, one lit. True when another one was picked. `picked` -1: none is lit.
    bool Cards(int& picked, const std::vector<Card>& cards) {
        const int count = static_cast<int>(cards.size());
        if (!count) return false;
        constexpr float kLeast = 148, kPad = 14;
        int across = std::clamp(static_cast<int>((Width() + look::kGapWide) / (kLeast + look::kGapWide)), 1, count);
        if (across > 2 && count % across == 1) --across;  // not one alone on the last line
        const float w = (Width() - look::kGapWide * static_cast<float>(across - 1)) / static_cast<float>(across);
        bool changed = false;
        for (int first = 0; first < count; first += across) {
            const int last = std::min(count, first + across);
            float h = 0;
            for (int i = first; i < last; ++i) h = std::max(h, CardHeight(cards[static_cast<size_t>(i)], w - 2 * kPad));
            const Rect line = Take(h + 2 * kPad);
            for (int i = first; i < last; ++i) {
                const Card& card = cards[static_cast<size_t>(i)];
                const Rect r{line.x + static_cast<float>(i - first) * (w + look::kGapWide), line.y, w, line.h};
                const Item it = Touch(card.title, r);
                if (it.pressed && picked != i) picked = i, changed = true;
                const bool lit = picked == i;
                paint_->Fill(r, it.hot ? look::kPanelHot : look::kPanel);
                paint_->Frame(r, lit ? look::kAmber : it.hot ? look::kLineHot : look::kLine, lit ? look::kMark : look::kHair);
                const Rect in = r.Inset(kPad);
                const float name = canvas_->Measure(card.title, Type::Strong, in.w).h;
                Write(card.title, Type::Strong, {in.x, in.y, in.w, name}, it.enabled ? look::kText : look::kFaint, Align::Left, true);
                const float body = canvas_->Measure(card.line, Type::Small, in.w).h;
                Write(card.line, Type::Small, {in.x, in.y + name + 4, in.w, body}, look::kDim, Align::Left, true);
                if (!card.foot.empty()) Write(card.foot, Type::Small, {in.x, in.Bottom() - 17, in.w, 17}, look::kDim);
                FocusRing(it, r);
            }
            if (last < count) Space(look::kGapWide);
        }
        return changed;
    }

    // One of several views of the same page. True when it was changed.
    bool Tabs(int& picked, const std::vector<std::wstring>& names) {
        const int before = picked;
        Row();
        for (int i = 0; i < static_cast<int>(names.size()); ++i) {
            const std::wstring& name = names[static_cast<size_t>(i)];
            const Rect r = Inline(std::ceil(canvas_->Measure(name, Type::Button).w) + 16, 34);
            const Item it = Touch(name, r);
            if (it.pressed) picked = i;
            const bool lit = picked == i;
            Write(name, Type::Button, r, !it.enabled ? look::kFaint : lit || it.hot ? look::kText : look::kDim, Align::Center);
            if (lit) paint_->Fill({r.x, r.Bottom() - look::kMark, r.w, look::kMark}, look::kAmber);
            FocusRing(it, r);
        }
        EndRow();
        paint_->Fill(Take(look::kHair), look::kLine);
        return picked != before;
    }

    // A line of the state of things: its mark, its name, what is so, and the button that mends it (one word; empty: none).
    // True when that button was pressed. `main`: the button is the page's amber one.
    bool Fact(Level level, std::wstring_view name, std::wstring_view text, std::wstring_view fix = {}, bool main = false) {
        const float button =
            fix.empty() ? 0 : std::max(look::kButtonMin, std::ceil(canvas_->Measure(fix, Type::Button).w) + 2 * look::kButtonPad);
        const float label = std::min(150.0f, Width() * 0.3f), left = 28;
        const float textW = std::max(60.0f, Width() - left - label - look::kGap - (button > 0 ? button + look::kGapWide : 0));
        const float textH = canvas_->Measure(text, Type::Body, textW).h;
        const float nameH = canvas_->Measure(name, Type::Strong, label).h;
        const Rect r = Take(std::max({textH + 18, nameH + 18, button > 0 ? look::kButtonH + 12 : 0.0f}));
        LevelMark({r.x, std::floor(r.y + r.h / 2 - 8), 16, 16}, level);
        Write(name, Type::Strong, {r.x + left, r.y + (r.h - nameH) / 2, label, nameH}, look::kText, Align::Left, true);
        Write(text, Type::Body, {r.x + left + label + look::kGap, r.y + (r.h - textH) / 2, textW, textH},
              level == Level::Bad ? look::kText : look::kDim, Align::Left, true);
        bool pressed = false;
        if (button > 0) {
            pressed = ButtonAt(fix, {r.Right() - button, std::floor(r.y + (r.h - look::kButtonH) / 2), button, look::kButtonH},
                               main ? ButtonKind::Main : ButtonKind::Plain);
        }
        paint_->Fill(Take(look::kHair), look::kLineSoft);
        return pressed;
    }

    // A thing to do: its name, what it does, and its button at the right. True when that was pressed.
    bool Deed(std::wstring_view name, std::wstring_view text, std::wstring_view word, ButtonKind kind = ButtonKind::Plain) {
        const float button = std::max(look::kButtonMin, std::ceil(canvas_->Measure(word, Type::Button).w) + 2 * look::kButtonPad);
        const RowPlace row = BeginRow(name, text, Mark::None, button);
        Item none;
        none.enabled = enabled_;
        PaintRow(row, none, name, text, Mark::None);
        return ButtonAt(word, {row.all.Right() - button, std::floor(row.middle - look::kButtonH / 2), button, look::kButtonH}, kind);
    }

    // How far something is, 0 to 1 (below 0: no telling, only that it runs).
    void Progress(std::wstring_view text, float part) {
        const Rect line = Take(20);
        Write(text, Type::Body, {line.x, line.y, line.w - 64, line.h}, look::kText);
        if (part >= 0) {
            const int percent = static_cast<int>(std::clamp(part, 0.0f, 1.0f) * 100.0f + 0.5f);
            Write(std::to_wstring(percent) + L" %", Type::Number, {line.Right() - 60, line.y, 60, line.h}, look::kText, Align::Right);
        }
        Space(6);
        Bar(part);
        Space(look::kGap);
    }

    // Only the line of it, 4 high. Below 0 a piece of light goes along it: something runs.
    void Bar(float part) {
        const Rect track = Take(4);
        paint_->Fill(track, look::kLine);
        if (part >= 0) {
            paint_->Fill({track.x, track.y, track.w * std::clamp(part, 0.0f, 1.0f), track.h}, look::kAmber);
        } else {
            const float at = static_cast<float>(beat_ % 24) / 24 * 1.25f - 0.25f;
            const float from = std::max(0.0f, at), to = std::min(1.0f, at + 0.25f);
            paint_->Fill({track.x + track.w * from, track.y, track.w * std::max(0.0f, to - from), track.h}, look::kAmber);
        }
    }

    // A box of small text of its own height that scrolls: a log's end, a report, a licence.
    void Paper(std::wstring_view name, std::wstring_view text, float height) {
        const Rect r = Take(height);
        paint_->Fill(r, look::kNight);
        paint_->Frame(r, look::kLine);
        Begin(name, r.Inset(1), true, 16, 10);
        Say(text, look::kDim, Type::Mono);
        End();
    }

    // ===== For a page: things the kit has not =====

    // The next `height` of the page, over its whole width, to draw in.
    Rect Area(float height) { return Take(height); }

    // A grid: after Grid(3) each Cell(height) is the next place, left to right; EndGrid() goes on below.
    void Grid(int across, float gap = look::kGapWide) {
        Flow& f = Top();
        f.across = std::max(1, across), f.cell = 0, f.cellH = 0, f.cellGap = gap;
    }
    Rect Cell(float height) {
        Flow& f = Top();
        const float w = (Width() - f.cellGap * static_cast<float>(f.across - 1)) / static_cast<float>(f.across);
        const int column = f.cell % f.across;
        if (f.cell > 0 && column == 0) f.y += f.cellH + f.cellGap, f.cellH = 0;
        ++f.cell;
        f.cellH = std::max(f.cellH, height);
        return {f.box.x + static_cast<float>(column) * (w + f.cellGap), f.y, w, height};
    }
    void EndGrid() {
        Flow& f = Top();
        f.y += f.cellH, f.cell = 0, f.cellH = 0;
    }

    // What the pointer and the keyboard do to a part of the page.
    struct Item {
        uint64_t id = 0;
        bool enabled = true;
        bool hot = false;        // the pointer is over it
        bool held = false;       // pressed down on it and not let go yet
        bool focus = false;      // the keyboard is on it
        bool pressed = false;    // clicked, or Enter or Space: true once
        bool byPointer = false;  // pressed or held with the pointer, which is at pointer()
        Key key = Key::None;     // Left or Right while the keyboard is on it
    };
    Item Touch(std::wstring_view name, const Rect& r, bool keyboard = true) {
        Item it;
        it.id = IdOf(name);
        it.enabled = enabled_ && !blocked_;
        if (!it.enabled) return it;
        const Flow& f = Top();
        const Rect seen = Cross(r, f.clip);
        const bool over = inside_ && seen.w > 0 && seen.h > 0 && seen.Has(pointer_);
        if (keyboard) order_.push_back({it.id, r, f.view, f.id, f.scrolls});
        if (listWas_ || list_.id) {  // a list lies over the page: everything is its own (ListEvent)
            it.focus = keyboard && focus_ == it.id;
            return it;
        }
        const bool event = pass_ == Pass::Event;
        if (event && input_.kind == Input::Down && over) {
            active_ = it.id;
            if (keyboard) focus_ = it.id;
        }
        it.held = it.byPointer = active_ == it.id;
        it.hot = over && (active_ == 0 || it.held);
        it.focus = keyboard && focus_ == it.id;
        if (event) {
            if (input_.kind == Input::Up && it.held && over) it.pressed = true;
            if (input_.kind == Input::KeyDown && it.focus && !used_) {
                if (input_.key == Key::Enter || input_.key == Key::Space) it.pressed = used_ = focusSeen_ = true;
                if (input_.key == Key::Left || input_.key == Key::Right) it.key = input_.key, used_ = focusSeen_ = true;
            }
            if (!press_.empty() && press_ == name) it.pressed = found_ = true, press_.clear();
        }
        return it;
    }
    void FocusRing(const Item& it, const Rect& r) {
        if (it.focus && focusSeen_) paint_->Frame({r.x - 4, r.y - 4, r.w + 8, r.h + 8}, look::kText, look::kMark);
    }
    Point pointer() const { return pointer_; }

    // Draws on this; while an event is handled it only measures.
    Canvas& canvas() { return *paint_; }
    bool Drawing() const { return pass_ == Pass::Draw; }

    // Text through the kit: as the canvas's own, and a text that does not fit is remembered (cut()), so tests see it.
    void Write(std::wstring_view text, Type type, const Rect& box, Color color, Align align = Align::Left, bool wrap = false) {
        if (text.empty()) return;
        const Size need = canvas_->Measure(text, type, wrap ? box.w : 0);
        if (need.w > box.w + 0.75f || need.h > box.h * (wrap ? 1.0f : 1.25f) + 0.75f) cut_.push_back(std::wstring(text));
        paint_->Text(text, type, box, color, align, wrap);
    }

    // What follows cannot be used, and looks so, until Enable(true).
    void Enable(bool on) { enabled_ = on; }

    // The width things have now.
    float Width() const { return flows_.empty() ? 0 : flows_.back().box.w; }

    // The mark of a level in a box: also for a page's own rows.
    void LevelMark(const Rect& box, Level level) {
        switch (level) {
            case Level::Wait: Draw16("O8 8 5", box, look::kFaint, 1.5f); break;
            case Level::Good: Draw16("M2.5 8.5 L6.5 12.5 L13.5 4", box, look::kText, 1.75f); break;
            case Level::Note: Draw16("M8 2 L14.5 13.5 L1.5 13.5 Z M8 6.5 L8 10 M8 11.2 L8 12.2", box, look::kDim, 1.5f); break;
            case Level::Bad: Draw16("M3 3 L13 13 M13 3 L3 13", box, look::kAmber, 2.0f); break;
        }
    }

    void Flask(const Rect& box) {
        Draw16("M5.5 2 L10.5 2 M7 2 L7 6.5 L3 13 C2.6 13.8 3 14 3.6 14 L12.4 14 C13 14 13.4 13.8 13 13 L9 6.5 L9 2 M4.6 10.5 L11.4 10.5",
               box, look::kAmber, 1.25f);
    }

    // ===== For the shell and for tests =====

    enum class Pass { Event, Draw };

    // One run of `show`: `input` handled or everything drawn, in a window of `size`.
    void Run(Canvas& canvas, Size size, Pass pass, const Input& input, const Show& show) {
        canvas_ = &canvas, measure_.real = &canvas;
        paint_ = pass == Pass::Draw ? &canvas : &measure_;
        pass_ = pass, input_ = input, used_ = false, enabled_ = true, blocked_ = false;
        order_.clear(), flows_.clear(), seen_.clear(), cut_.clear(), buttons_.clear();
        listWas_ = list_.id != 0, list_.seen = false;
        if (pass == Pass::Event) {
            if (input.kind == Input::Move || input.kind == Input::Down || input.kind == Input::Up || input.kind == Input::Wheel) {
                pointer_ = input.at, inside_ = true;
            }
            if (input.kind == Input::Leave) inside_ = false;
            if (input.kind == Input::Down) down_ = input.at, active_ = 0, focusSeen_ = false;
        }
        Flow whole;
        whole.view = whole.box = whole.clip = {0, 0, size.w, size.h};
        flows_.push_back(whole);
        show(*this);
        if (list_.id && !list_.seen) list_ = {};  // its page is gone, or it cannot be used any more
        if (list_.id && pass == Pass::Draw) PaintList();
        if (pass == Pass::Event) {
            if (input.kind == Input::KeyDown && !used_) Walk(input);
            if (input.kind == Input::Up) active_ = 0;
        }
        flows_.clear();
        paint_ = &measure_;
    }

    // Presses the thing with this name, as a click would. False when there is none (or it is switched off).
    bool Press(Canvas& canvas, Size size, std::wstring_view name, const Show& show) {
        press_ = name, found_ = false;
        Run(canvas, size, Pass::Event, {}, show);
        press_.clear();
        return found_;
    }

    // A part of the window with its own column of things; it scrolls if it may and must. The shell opens one for the page.
    // The column is never wider than `most`, so that a page stays readable in a very wide window.
    void Begin(std::wstring_view name, const Rect& box, bool scrolls, float padX = 0, float padY = 0, float most = 1e6f) {
        Flow f;
        f.id = Hash(name, 0xF10), f.view = box, f.scrolls = scrolls;
        f.clip = Cross(box, Top().clip);
        f.offset = scrolls ? scroll_[f.id].offset : 0;
        f.box = box.Inset(padX, 0);
        f.box.w = std::min(f.box.w, most);
        f.y = f.first = box.y + padY - f.offset, f.padY = padY;
        flows_.push_back(f);
        paint_->PushClip(f.clip);
    }
    void End() {
        const Flow f = Top();
        if (f.scrolls) {
            Scroll& s = scroll_[f.id];
            s.content = f.y - f.first + 2 * f.padY, s.view = f.view.h;
            const float most = std::max(0.0f, s.content - s.view);
            const bool event = pass_ == Pass::Event && !blocked_ && !listWas_;
            if (event && input_.kind == Input::Wheel && !used_ && f.clip.Has(pointer_) && most > 0) {
                s.offset -= input_.wheel * 96, used_ = true;
            }
            if (most > 0) {
                const Rect rail{f.view.Right() - look::kScrollBar - 4, f.view.y + 4, look::kScrollBar, f.view.h - 8};
                const float tall = std::max(28.0f, rail.h * s.view / s.content);
                const uint64_t id = f.id ^ 0x5C2011;
                const Rect grab{rail.x - 4, rail.y, rail.w + 8, rail.h};
                const bool over = inside_ && !blocked_ && grab.Has(pointer_);
                if (event && input_.kind == Input::Down && over) active_ = id;
                if (event && active_ == id && (input_.kind == Input::Down || input_.kind == Input::Move)) {
                    s.offset = (pointer_.y - rail.y - tall / 2) / std::max(1.0f, rail.h - tall) * most;
                }
                s.offset = std::clamp(s.offset, 0.0f, most);
                paint_->Fill({rail.x, rail.y + (rail.h - tall) * (s.offset / most), rail.w, tall},
                             active_ == id || over ? look::kDim : look::kLine);
            }
            s.offset = std::clamp(s.offset, 0.0f, most);
            pageFlow_ = f.id;  // the outermost one ends last: Page Up and Down move that one
        }
        paint_->PopClip();
        flows_.pop_back();
    }

    // The window's clock, about 10 a second: moves what shows that something runs.
    void Beat() { ++beat_; }

    // What follows is under a question: seen, but neither pointer nor keyboard reaches it.
    void Block(bool on) { blocked_ = on; }

    // Where the keyboard is: nowhere after a change of page, or on the first thing of a question.
    void DropFocus() { focus_ = 0, list_ = {}; }
    void ToTop(std::wstring_view flow) { scroll_[Hash(flow, 0xF10)].offset = 0; }

    // The drop-down whose list is open, by what it is called on the page, and the entry the keyboard or the pointer is on; -1: none is open.
    int ListAt() const { return list_.id ? list_.at : -1; }
    Rect ListBox() const { return list_.box; }  // as it was last drawn

    const std::vector<std::wstring>& cut() const { return cut_; }          // texts that did not fit their place
    const std::vector<std::wstring>& buttons() const { return buttons_; }  // every button's word
    float ContentHeight(std::wstring_view flow) { return scroll_[Hash(flow, 0xF10)].content; }
    float ScrollOffset(std::wstring_view flow) { return scroll_[Hash(flow, 0xF10)].offset; }

private:
    struct Flow {
        uint64_t id = 0;
        Rect view, box, clip;  // the part itself, its column, what can be seen of it
        float y = 0, first = 0, offset = 0, padY = 0;
        bool scrolls = false, row = false;
        float rowX = 0, rowStart = 0, rowH = 0;
        int rows = 0, across = 1, cell = 0;
        float cellH = 0, cellGap = 0;
    };
    struct Stop {
        uint64_t id;
        Rect r, view;
        uint64_t flow;
        bool scrolls;
    };
    struct Scroll {
        float offset = 0, content = 0, view = 0;
    };
    struct RowPlace {
        Rect all;
        float middle = 0;  // the middle of its control
        float textW = 0;
    };
    // The open list of a drop-down. It is drawn last, over everything, and while it is open every event is its own.
    struct List {
        uint64_t id = 0;       // its drop-down's; 0: none is open
        bool seen = false;     // that one is on the page in this run
        Rect anchor, box;      // the shut control; the list
        std::vector<Option> options;
        std::vector<float> tall;  // each entry's height
        int picked = -1, at = -1, down = -1;
        float offset = 0, content = 0;
        bool follow = false;   // bring `at` into view
    };
    // While an event is handled: measures with the real canvas, draws nothing.
    struct Measuring : PlainCanvas {
        Canvas* real = nullptr;
        Size Measure(std::wstring_view text, Type type, float width = 0) override {
            return real ? real->Measure(text, type, width) : PlainCanvas::Measure(text, type, width);
        }
    };

    Flow& Top() { return flows_.back(); }
    uint64_t RowKey() { return Top().id * 31 + static_cast<uint64_t>(Top().rows) + 7; }

    Rect Take(float height) {
        Flow& f = Top();
        const Rect r{f.box.x, f.y, f.box.w, height};
        f.y += height;
        return r;
    }
    Rect Inline(float w, float h) {
        Flow& f = Top();
        w = std::min(std::ceil(w), f.box.w);
        if (!f.row) {
            const Rect r = Take(h);
            return {r.x, r.y, w, h};
        }
        if (f.rowX > f.box.x && f.rowX + w > f.box.Right() + 0.5f) f.y += f.rowH + look::kGap, f.rowX = f.box.x, f.rowH = 0;
        const Rect r{f.rowX, f.y, w, h};
        f.rowX += w + look::kGapWide, f.rowH = std::max(f.rowH, h);
        return r;
    }

    static uint64_t Hash(std::wstring_view name, uint64_t nth) {
        uint64_t h = 1469598103934665603ull;
        for (wchar_t c : name) h = (h ^ static_cast<uint64_t>(c)) * 1099511628211ull;
        return (h ^ nth) * 1099511628211ull;
    }
    // The nth thing of that name on the page.
    uint64_t IdOf(std::wstring_view name) { return Hash(name, static_cast<uint64_t>(++seen_[Hash(name, 0)])); }

    RowPlace BeginRow(std::wstring_view name, std::wstring_view hint, Mark mark, float control, float under = 0) {
        RowPlace p;
        p.textW = std::max(80.0f, Width() - (control > 0 ? control + 24 : 0));
        const float nameH = canvas_->Measure(name, Type::Strong, p.textW - (mark == Mark::Test ? 24.0f : 0.0f)).h;
        const float hintH = hint.empty() ? 0 : canvas_->Measure(hint, Type::Small, p.textW).h + 2;
        const float text = std::max(look::kRowH, nameH + hintH + 20);
        p.all = Take(text + under);
        p.middle = p.all.y + text / 2;
        return p;
    }
    void PaintRow(const RowPlace& p, const Item& it, std::wstring_view name, std::wstring_view hint, Mark mark) {
        if (it.enabled && it.hot) paint_->Fill({p.all.x - 12, p.all.y, p.all.w + 24, p.all.h}, look::kPanel);
        const float left = mark == Mark::Test ? 24.0f : 0.0f;
        const float nameH = canvas_->Measure(name, Type::Strong, p.textW - left).h;
        const float hintH = hint.empty() ? 0 : canvas_->Measure(hint, Type::Small, p.textW).h;
        const float top = p.middle - (nameH + (hintH > 0 ? hintH + 2 : 0)) / 2;
        if (mark == Mark::Test) Flask({p.all.x, top + nameH / 2 - 8, 16, 16});
        const Rect nameAt{p.all.x + left, top, p.textW - left, nameH}, hintAt{p.all.x, top + nameH + 2, p.textW, hintH};
        Write(name, Type::Strong, nameAt, it.enabled ? look::kText : look::kFaint, Align::Left, true);
        Write(hint, Type::Small, hintAt, it.enabled ? look::kDim : look::kFaint, Align::Left, true);
        paint_->Fill({p.all.x, p.all.Bottom() - look::kHair, p.all.w, look::kHair}, look::kLineSoft);
    }
    // --- A drop-down ---
    static constexpr float kEntryPad = 10, kEntryX = 16;

    Item DropItem(std::wstring_view name, int& picked, const std::vector<Option>& options, const Rect& r, bool* changed) {
        const Item it = Touch(name, r);
        if (list_.id && list_.id == it.id && it.enabled) {
            list_.seen = true, list_.anchor = r, list_.options = options, list_.picked = picked;
            PlaceList();
            if (pass_ == Pass::Event) {
                const int next = ListEvent();
                *changed = next >= 0 && next != picked;
                if (next >= 0) picked = next;
            }
        } else if (it.pressed && !options.empty()) {
            list_ = {};
            list_.id = it.id, list_.seen = true, list_.anchor = r, list_.options = options, list_.picked = picked;
            list_.at = std::clamp(picked, 0, static_cast<int>(options.size()) - 1), list_.follow = true;
            PlaceList();
        }
        return it;
    }

    // Under the control; over it where there is more room; what does not fit scrolls.
    void PlaceList() {
        List& l = list_;
        const Rect window = flows_.front().box;
        constexpr float kEdge = 8, kLeast = 300;
        const float w = std::min(std::max(l.anchor.w, kLeast), window.w - 2 * kEdge), in = w - 2 * kEntryX;
        l.tall.clear(), l.content = 0;
        for (const Option& o : l.options) {
            const float line = o.line.empty() ? 0 : 2 + canvas_->Measure(o.line, Type::Small, in).h;
            l.tall.push_back(2 * kEntryPad + 20 + line), l.content += l.tall.back();
        }
        const float want = l.content + 2, under = window.Bottom() - kEdge - (l.anchor.Bottom() + 4), over = l.anchor.y - 4 - (window.y + kEdge);
        const bool below = want <= under || under >= over;
        const float h = std::min(want, std::max(60.0f, below ? under : over));
        auto inside = [](float at, float least, float most) { return std::clamp(at, least, std::max(least, most)); };
        // A list wider than its control hangs from the side that is nearer the window's edge.
        const float x = l.anchor.Center().x > window.Center().x ? l.anchor.Right() - w : l.anchor.x;
        l.box = {inside(x, window.x + kEdge, window.Right() - kEdge - w),
                 inside(below ? l.anchor.Bottom() + 4 : l.anchor.y - 4 - h, window.y + kEdge, window.Bottom() - kEdge - h), w, h};
        if (l.follow) {
            float y = 0;
            for (int i = 0; i < l.at; ++i) y += l.tall[static_cast<size_t>(i)];
            l.offset = std::min(l.offset, y);
            l.offset = std::max(l.offset, y + l.tall[static_cast<size_t>(l.at)] - (h - 2));
            l.follow = false;
        }
        l.offset = std::clamp(l.offset, 0.0f, std::max(0.0f, l.content - (h - 2)));
    }
    int EntryUnder(Point p) const {
        if (!inside_ || !list_.box.Has(p)) return -1;
        float y = list_.box.y + 1 - list_.offset;
        for (size_t i = 0; i < list_.tall.size(); y += list_.tall[i++]) {
            if (p.y >= y && p.y < y + list_.tall[i]) return static_cast<int>(i);
        }
        return -1;
    }

    // The entry that was picked just now, or -1.
    int ListEvent() {
        List& l = list_;
        const int count = static_cast<int>(l.options.size());
        int chosen = -1;
        auto choose = [&](int i) {
            if (i >= 0 && i < count && !l.options[static_cast<size_t>(i)].off) chosen = i;
        };
        if (!press_.empty()) {  // a test, by the entry's word
            for (int i = 0; i < count; ++i) {
                if (l.options[static_cast<size_t>(i)].word == press_) choose(i);
            }
            if (chosen >= 0) found_ = true, press_.clear();
        }
        const int under = EntryUnder(pointer_);
        switch (input_.kind) {
            case Input::Move:
                if (under >= 0) l.at = under;
                break;
            case Input::Down:
                l.down = under;
                if (!l.box.Has(pointer_)) list_ = {};  // beside it: only the list goes
                return -1;
            case Input::Up:
                if (under >= 0 && under == l.down) choose(under);
                l.down = -1;
                break;
            case Input::Wheel:
                l.offset = std::clamp(l.offset - input_.wheel * 60, 0.0f, std::max(0.0f, l.content - (l.box.h - 2)));
                if (const int now = EntryUnder(pointer_); now >= 0) l.at = now;
                used_ = true;
                break;
            case Input::KeyDown:
                used_ = focusSeen_ = true;
                switch (input_.key) {
                    case Key::Up: l.at = std::max(0, l.at - 1); break;
                    case Key::Down: l.at = std::min(count - 1, l.at + 1); break;
                    case Key::Home: case Key::PageUp: l.at = 0; break;
                    case Key::End: case Key::PageDown: l.at = count - 1; break;
                    case Key::Enter: case Key::Space: choose(l.at); break;
                    case Key::Escape: list_ = {}; return -1;
                    case Key::Tab:  // on to the next thing, as if no list had been there
                        list_ = {}, used_ = false;
                        return -1;
                    default: break;
                }
                l.follow = true;
                PlaceList();
                break;
            default: break;
        }
        if (chosen >= 0) list_ = {};
        return chosen;
    }

    void PaintList() {
        const List& l = list_;
        paint_->Fill(l.box, look::kPanel);
        paint_->PushClip(l.box.Inset(1));
        float y = l.box.y + 1 - l.offset;
        for (size_t i = 0; i < l.options.size(); y += l.tall[i++]) {
            const Option& o = l.options[i];
            const Rect r{l.box.x + 1, y, l.box.w - 2, l.tall[i]};
            const bool at = static_cast<int>(i) == l.at, lit = static_cast<int>(i) == l.picked;
            if (at) paint_->Fill(r, look::kPanelHot);
            if (lit) paint_->Fill({r.x, r.y, look::kHeavy, r.h}, look::kAmber);
            if (i) paint_->Fill({r.x, r.y, r.w, look::kHair}, look::kLineSoft);
            const float x = l.box.x + kEntryX, in = l.box.w - 2 * kEntryX, left = o.test ? 24.0f : 0.0f;
            if (o.test) Flask({x, y + kEntryPad + 2, 16, 16});
            Write(o.word, Type::Strong, {x + left, y + kEntryPad, in - left, 20}, o.off ? look::kFaint : look::kText);
            if (!o.line.empty()) Write(o.line, Type::Small, {x, y + kEntryPad + 22, in, l.tall[i] - 2 * kEntryPad - 22}, look::kDim, Align::Left, true);
        }
        if (l.content > l.box.h - 2) {  // there is more
            const float view = l.box.h - 2, tall = std::max(20.0f, view * view / l.content);
            paint_->Fill({l.box.Right() - 6, l.box.y + 1 + (view - tall) * (l.offset / (l.content - view)), 4, tall}, look::kDim);
        }
        paint_->PopClip();
        paint_->Frame(l.box, look::kLineHot);
    }

    // A tile's ground, frame and name. The colour for its value.
    Color PaintTile(const Item& it, const Rect& r, std::wstring_view name) {
        paint_->Fill(r, it.enabled && it.hot ? look::kPanelHot : look::kPanel);
        paint_->Frame(r, !it.enabled ? look::kLine : it.hot ? look::kText : look::kLineHot);
        Write(name, Type::Head, {r.x + 14, r.y + 9, r.w - 28, 18}, look::kDim);
        return it.enabled ? look::kText : look::kFaint;
    }
    void PaintDrop(const Item& it, const Rect& r, int picked, const std::vector<Option>& options, const DropLook& look, bool tile = false,
                   Color ink = look::kText) {
        const bool open = list_.id && list_.id == it.id;
        if (!tile) {
            ink = it.enabled ? look::kText : look::kFaint;
            paint_->Fill(r, it.enabled && it.hot ? look::kPanelHot : look::kNight);
            paint_->Frame(r, !it.enabled ? look::kLine : it.hot ? look::kText : look::kLineHot);
        }
        const std::wstring word = !look.value.empty() ? look.value : picked >= 0 && picked < static_cast<int>(options.size()) ? options[static_cast<size_t>(picked)].word : L"-";
        const Type type = !tile ? Type::Button : look.big ? Type::Title : Type::Value;
        const float h = !tile ? 20.0f : look.big ? 34.0f : 24.0f, arrow = look.big ? 24.0f : 16.0f, x = r.x + 14, left = look.test ? 26.0f : 0.0f;
        const float y = tile ? r.Bottom() - h - (look.big ? 9 : 10) : std::floor(r.y + (r.h - h) / 2);
        if (look.test) Flask({x, std::floor(y + h / 2 - 8), 16, 16});
        Write(word, type, {x + left, y, r.w - 28 - left - arrow - look::kGap, h}, ink);
        const Rect sign{r.Right() - 14 - arrow, std::floor(r.y + (r.h - arrow) / 2), arrow, arrow};
        Draw16(open ? "M3 10.5 L8 5.5 L13 10.5" : "M3 5.5 L8 10.5 L13 5.5", sign, !it.enabled ? look::kFaint : it.hot || open ? look::kAmber : look::kText, 1.75f);
        if (open) paint_->Frame(r, look::kAmber, look::kMark);
        if (look.part > -1.5f) {
            const Rect track{r.x + 1, r.Bottom() - 5, r.w - 2, 4};
            paint_->Fill(track, look::kLine);
            const float at = static_cast<float>(beat_ % 24) / 24 * 1.25f - 0.25f;
            const float from = look.part >= 0 ? 0.0f : std::max(0.0f, at), to = look.part >= 0 ? std::min(1.0f, look.part) : std::min(1.0f, at + 0.25f);
            paint_->Fill({track.x + track.w * from, track.y, track.w * std::max(0.0f, to - from), track.h}, look::kAmber);
        }
        FocusRing(it, r);
    }

    float CardHeight(const Card& card, float w) {
        return canvas_->Measure(card.title, Type::Strong, w).h + 4 + canvas_->Measure(card.line, Type::Small, w).h +
               (card.foot.empty() ? 0.0f : 12.0f + 17.0f);
    }
    void Draw16(const char* shape, const Rect& box, Color color, float width) {
        if (Drawing()) paint_->Outline(FitShape(MakeShape(shape), {16, 16}, box), color, width);
    }
    void Arrow(const Rect& r, bool right, bool on, bool hot) {
        Draw16(right ? "M6 4 L10 8 L6 12" : "M10 4 L6 8 L10 12", r.Inset(7), !on ? look::kFaint : hot ? look::kAmber : look::kText, 1.75f);
    }
    void Sign(const Rect& r, bool plus, bool on, bool hot) {
        paint_->Frame(r, on && hot ? look::kText : look::kLine);
        Draw16(plus ? "M3 8 L13 8 M8 3 L8 13" : "M3 8 L13 8", r.Inset(8), on ? look::kText : look::kFaint, 1.5f);
    }

    // Keys no item took: Tab, Up and Down go from thing to thing and bring it into view; Page Up and Down, Home and End
    // scroll the page.
    void Walk(const Input& input) {
        const bool back = input.key == Key::Up || (input.key == Key::Tab && input.shift);
        const bool on = input.key == Key::Down || (input.key == Key::Tab && !input.shift);
        if ((back || on) && !order_.empty()) {
            const size_t n = order_.size();
            size_t at = n;
            for (size_t i = 0; i < n; ++i) {
                if (order_[i].id == focus_) at = i;
            }
            at = at == n ? (on ? 0 : n - 1) : on ? (at + 1) % n : (at + n - 1) % n;
            const Stop& stop = order_[at];
            focus_ = stop.id, focusSeen_ = true;
            if (stop.scrolls) {
                Scroll& s = scroll_[stop.flow];
                if (stop.r.Bottom() > stop.view.Bottom() - 24) s.offset += stop.r.Bottom() - stop.view.Bottom() + 24;
                if (stop.r.y < stop.view.y + 24) s.offset -= stop.view.y + 24 - stop.r.y;
                s.offset = std::clamp(s.offset, 0.0f, std::max(0.0f, s.content - s.view));
            }
            return;
        }
        Scroll& s = scroll_[pageFlow_];
        const float most = std::max(0.0f, s.content - s.view);
        if (input.key == Key::PageUp) s.offset -= s.view * 0.85f;
        if (input.key == Key::PageDown) s.offset += s.view * 0.85f;
        if (input.key == Key::Home) s.offset = 0;
        if (input.key == Key::End) s.offset = most;
        s.offset = std::clamp(s.offset, 0.0f, most);
    }

    Canvas* canvas_ = nullptr;  // measures
    Canvas* paint_ = nullptr;   // draws
    Measuring measure_;
    Pass pass_ = Pass::Draw;
    Input input_;
    Point pointer_, down_;
    bool inside_ = false, used_ = false, enabled_ = true, blocked_ = false, focusSeen_ = false, found_ = false;
    uint64_t active_ = 0, focus_ = 0, pageFlow_ = 0;
    int beat_ = 8;
    std::vector<Flow> flows_;
    std::vector<Stop> order_;
    std::map<uint64_t, int> seen_;
    std::map<uint64_t, Scroll> scroll_;
    std::map<uint64_t, float> rowWidths_;
    List list_;
    bool listWas_ = false;  // a list was open as this run began
    std::vector<std::wstring> cut_, buttons_;
    std::wstring press_;
};

}  // namespace rv::ui
