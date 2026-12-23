#pragma once

// What the window shows around a page: the side bar with the pages' names, the page in its scrolling part, the line at
// the bottom, and a question over everything. Drawn and answered with the kit, so launcher_shell_selftest runs it
// without a window. The window itself is Shell.cpp.

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "launcher/Art.h"
#include "launcher/Page.h"

namespace rv::ui {

class ShellFrame {
public:
    std::vector<std::unique_ptr<Page>> pages;
    std::wstring version;  // at the foot of the side bar
    std::wstring note;     // the line at the bottom; empty: none
    std::optional<Question> question;
    bool quiet = false;    // the mod is not in yet: the other pages stand back

    Page* Current() { return at_ < pages.size() ? pages[at_].get() : nullptr; }

    int Find(std::wstring_view name) const {
        for (size_t i = 0; i < pages.size(); ++i) {
            if (Same(pages[i]->Name(), name)) return static_cast<int>(i);
        }
        return -1;
    }

    // Asked for while a page runs; Settle() does it.
    void Go(std::wstring_view name) {
        if (const int i = Find(name); i >= 0) want_ = i;
    }

    void Show(Kit& kit, Size window) {
        const bool narrow = window.w < 860;
        const float side = narrow ? 164.0f : look::kSideBar, margin = narrow ? 24.0f : look::kMargin;
        kit.Block(question.has_value());
        SideBar(kit, {0, 0, side, window.h});

        const float foot = note.empty() ? 0.0f : 40.0f;
        kit.Begin(L"page", {side, 0, window.w - side, window.h - foot}, true, margin, look::kTop, look::kPageMax);
        if (Page* page = Current()) page->Show(kit);
        kit.Enable(true);
        kit.End();
        if (foot > 0) {
            const Rect strip{side, window.h - foot, window.w - side, foot};
            kit.canvas().Fill(strip, look::kPanel);
            kit.canvas().Fill({strip.x, strip.y, look::kHeavy, strip.h}, look::kAmber);
            kit.Write(note, Type::Body, strip.Inset(margin, 0), look::kText);
        }
        kit.Block(false);
        if (question) Ask(kit, window);
    }

    // After an event: the page asked for comes into view, a question's answer is acted on. Never while Show runs.
    void Settle(Kit& kit) {
        if (answer_ != 0) {
            const std::function<void()> then = answer_ > 0 && question ? question->then : nullptr;
            question.reset();
            answer_ = 0, walked_ = false;
            kit.DropFocus();
            if (then) then();
        }
        if (want_ >= 0) {
            const size_t next = static_cast<size_t>(want_);
            want_ = -1;
            if (next != at_ && next < pages.size()) {
                if (Page* page = Current()) page->Leave();
                at_ = next;
                kit.ToTop(L"page");
                Current()->Open();
            }
        }
    }

    // The keys of the frame itself, before the kit gets them. True: used.
    bool Press(const Input& input) {
        if (!question || input.kind != Input::KeyDown) return false;
        if (input.key == Key::Escape) {
            answer_ = question->no.empty() ? 1 : -1;
            return true;
        }
        if (input.key == Key::Enter && !walked_) {  // the keyboard was not moved to a button: the amber one
            answer_ = 1;
            return true;
        }
        // Scrolling the small print moves the keyboard to no button.
        if (input.key == Key::Tab || input.key == Key::Up || input.key == Key::Down) walked_ = true;
        return false;
    }

private:
    static bool Same(std::wstring_view a, std::wstring_view b) {
        auto lower = [](wchar_t c) { return c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c + 32) : c; };
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            if (lower(a[i]) != lower(b[i])) return false;
        }
        return true;
    }

    void SideBar(Kit& kit, const Rect& bar) {
        constexpr float kItem = 40, kFoot = 44;
        kit.canvas().Fill(bar, look::kNight);
        kit.canvas().Fill({bar.Right() - look::kHair, bar.y, look::kHair, bar.h}, look::kLineSoft);
        kit.Begin(L"side", {bar.x, bar.y, bar.w - look::kHair, bar.h - kFoot}, true, 0, 22);
        for (size_t i = 0; i < pages.size(); ++i) {
            const std::wstring_view name = pages[i]->Name();
            const Rect r = kit.Area(kItem);
            const Kit::Item it = kit.Touch(name, r);
            const bool lit = i == at_;
            if (it.pressed) want_ = static_cast<int>(i);
            if (lit || it.hot) kit.canvas().Fill(r, lit ? look::kGround : look::kPanel);
            if (lit) kit.canvas().Fill({r.x, r.y, look::kHeavy, r.h}, look::kAmber);
            const Color ink = lit || it.hot ? look::kText : quiet && i > 0 ? look::kFaint : look::kDim;
            if (kit.Drawing()) art::Icon(kit.canvas(), name, {r.x + 20, r.y + (kItem - 20) / 2, 20, 20}, lit ? look::kAmber : ink);
            kit.Write(name, Type::Button, {r.x + 54, r.y, r.w - 54 - 20, r.h}, ink);
            if (pages[i]->Calls()) kit.canvas().Fill({r.Right() - 24, r.y + kItem / 2 - 3, 6, 6}, look::kAmber);
            kit.FocusRing(it, r.Inset(6, 5));
            kit.Space(2);
        }
        kit.End();
        kit.Write(version, Type::Small, {bar.x + 20, bar.Bottom() - 34, bar.w - 28, 18}, look::kFaint);
    }

    void Ask(Kit& kit, Size window) {
        const Question& q = *question;
        constexpr float kPad = 28;
        const float w = std::min(q.paper.empty() ? 480.0f : 600.0f, window.w - 48), in = w - 2 * kPad;
        const float title = kit.canvas().Measure(q.title, Type::Title, in).h, text = kit.canvas().Measure(q.text, Type::Body, in).h;
        const float rest = kPad + title + 10 + text + 26 + look::kButtonH + kPad;
        // The small print is as high as it needs, or as the window lets it be; then it scrolls.
        const float paper = q.paper.empty() ? 0 : std::clamp(kit.canvas().Measure(q.paper, Type::Small, in - 34).h + 26, 80.0f, std::max(80.0f, std::min(280.0f, window.h - 24 - rest - 16)));
        const float h = rest + (paper > 0 ? paper + 16 : 0);
        const Rect box{std::floor((window.w - w) / 2), std::max(12.0f, std::floor((window.h - h) / 2)), w, h};
        kit.canvas().Fill({0, 0, window.w, window.h}, Hex(0x000000, 0.62f));
        kit.canvas().Fill(box, look::kPanel);
        kit.canvas().Frame(box, look::kLineHot);
        kit.Write(q.title, Type::Title, {box.x + kPad, box.y + kPad, in, title}, look::kText, Align::Left, true);
        kit.Write(q.text, Type::Body, {box.x + kPad, box.y + kPad + title + 10, in, text}, look::kDim, Align::Left, true);
        if (paper > 0) {
            const Rect sheet{box.x + kPad, box.y + kPad + title + 10 + text + 16, in, paper};
            kit.canvas().Fill(sheet, look::kNight);
            kit.canvas().Frame(sheet, look::kLine);
            kit.Begin(L"paper", sheet.Inset(1), true, 14, 12);
            kit.Say(q.paper, look::kDim, Type::Small);
            kit.End();
        }
        auto wide = [&](const std::wstring& word) {
            return std::max(look::kButtonMin, std::ceil(kit.canvas().Measure(word, Type::Button).w) + 2 * look::kButtonPad);
        };
        const float y = box.Bottom() - kPad - look::kButtonH, yes = wide(q.yes), x = box.Right() - kPad - yes;
        if (!q.no.empty()) {
            const float no = wide(q.no);
            if (kit.ButtonAt(q.no, {x - look::kGapWide - no, y, no, look::kButtonH})) answer_ = -1;
        }
        if (kit.ButtonAt(q.yes, {x, y, yes, look::kButtonH}, ButtonKind::Main)) answer_ = 1;
    }

    size_t at_ = 0;
    int want_ = -1, answer_ = 0;
    bool walked_ = false;
};

}  // namespace rv::ui
