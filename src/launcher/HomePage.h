#pragma once

// Home: one big button, one sentence under it, the few settings most players want (the upscaler, each eye's size, whose buttons are shown; the
// owner, 2026-12-23: "Popular likely options ... should also be on the front"), and a lamp for each thing the start needs. What the button says comes
// from the installer's Stand (Page.h); "Play" starts the game with what Pages.cpp hands in. The settings are the same ones as on their own pages
// (PictureRows.h, SettingsBook.h). No Windows code: tests/launcher_shell_selftest.cpp presses every stage of it, and
// tests/settings_pages_selftest.cpp the settings.

#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "launcher/Art.h"
#include "launcher/ControlsTable.h"
#include "launcher/Page.h"
#include "launcher/PictureRows.h"
#include "launcher/SettingsBook.h"

namespace rv::ui {

// What the settings on Home need. Without `desk.read` there are none.
struct FrontParts {
    SettingsDesk desk;
    UpscalerDesk upscalers;
    std::function<void(int)> scaled;
};

// What each stage looks like: for `--shot` and for the tests.
inline Stand ExampleStand(Stage stage) {
    Stand s;
    s.stage = stage;
    const auto nothing = [] {};
    s.findings = {{Level::Good, L"Game", L"Found"},
                  {Level::Good, L"Version", L"1.9.0.0"},
                  {Level::Good, L"Headset", L"Meta Quest 3"},
                  {Level::Good, L"Mod", L"0.1.0"}};
    switch (stage) {
        case Stage::Looking:
            s.line = L"Looking for the game.";
            s.big.word = L"Play";
            for (Finding& f : s.findings) f.level = Level::Wait, f.text = L"Looking";
            break;
        case Stage::NoGame:
            s.line = L"Armored Core VI was not found in your Steam libraries. Choose the folder it is in.";
            s.big = {L"Browse", nothing};
            s.findings[0].level = Level::Bad, s.findings[0].text = L"Not found";
            s.findings[1].level = Level::Wait, s.findings[1].text = L"No game yet";
            s.findings[3].level = Level::Wait, s.findings[3].text = L"Not installed yet";
            break;
        case Stage::NotInstalled:
            s.line = L"Puts Rubicon Eyes on this PC. The game's own files are not changed, and your saves are backed up before each start.";
            s.big = {L"Install", nothing};
            s.findings[3].level = Level::Wait, s.findings[3].text = L"Not installed yet";
            break;
        case Stage::Installing:
            s.line = L"Checking the files.";
            s.big.word = L"Install";
            s.part = 0.62f;
            s.findings[3].level = Level::Wait, s.findings[3].text = L"Being installed";
            break;
        case Stage::Ready:
            s.line = L"Ready. Put your headset on and press Play.";
            s.big.word = L"Play";
            break;
        case Stage::UpdateThere:
            s.line = L"Version 0.1.1 is out. You have 0.1.0.";
            s.big.word = L"Play";
            s.second = {L"Update", nothing};
            break;
        case Stage::GameRunning:
            s.line = L"The game is running. You can close this window.";
            s.big.word = L"Play";
            break;
        case Stage::Wrong:
            s.line = L"A file of the mod is missing or damaged: rubiconvr.asi. Repair puts it back; your settings stay.";
            s.big = {L"Repair", nothing};
            s.findings[3].level = Level::Bad, s.findings[3].text = L"1 file damaged", s.findings[3].stops = true;
            break;
    }
    return s;
}

class HomePage : public Page {
public:
    struct Start {
        bool started = false;
        std::wstring message;  // when it did not: why, for the player
        std::wstring note;     // when it did: what is worth knowing
    };
    struct Parts {
        std::function<Stand(Host&)> stand;  // at once, from the last look
        std::function<void(Host&)> look;    // look again
        // The whole start, on a thread of its own; `say` gets its steps.
        std::function<Start(const std::function<void(const std::wstring&)>& say)> start;
        std::function<void()> beforeStart;  // the pages save
        std::function<void()> ended;        // the game has ended
        std::wstring name, version;         // "v0.1.0: Another Fried Merc", "Alpha  ·  2eda438"
        FrontParts front;
    };

    HomePage(Host& host, Parts parts)
        : host_(host), parts_(std::move(parts)), book_(host, parts_.front.desk), rows_(book_, parts_.front.upscalers, parts_.front.scaled) {}

    const wchar_t* Name() const override { return L"Home"; }
    void Open() override {
        Look();
        if (!Front()) return;
        book_.Read();
        rows_.Open();
    }
    void Look() {
        if (!host_.Picture() && !starting_ && parts_.look) parts_.look(host_);
    }
    void Example(Stage stage) {  // for --shot
        example_ = stage;
        rows_.ExampleInstalled(ExampleStand(stage).Installed());
    }
    bool Example(std::wstring_view name) override {
        if (name != L"Hybrid") return rows_.Example(name);
        book_.ini = ini::Set(ini::Set({}, switches::kMotionKey, "off"), switches::kWithKey, switches::kWithWords[1]);
        return true;
    }

    Stand Now() { return host_.Picture() || !parts_.stand ? ExampleStand(example_) : parts_.stand(host_); }
    bool Quiet() { return !Now().Installed(); }
    bool Starting() const { return starting_; }

    // While another page is in view: DLSS may be waiting for the game to close.
    bool Background() { return Front() && rows_.Tick(); }

    bool Tick() override {
        const Stage stage = Now().stage;
        // The game was running: has it ended? Every 3 s; the headset is not asked while it runs.
        if (stage == Stage::GameRunning && !starting_ && ++ticks_ % 30 == 0 && !host_.GameRunning()) {
            if (parts_.ended) parts_.ended();
            Look();
        }
        const bool front = Background();
        return starting_ || stage == Stage::Installing || stage == Stage::Looking || front;
    }

    void Show(Kit& kit) override {
        const Stand s = Now();
        const bool wide = kit.Width() >= 640;
        const float text = wide ? kit.Width() - 296 : kit.Width();
        const bool busy = starting_ || s.stage == Stage::Installing;
        const bool failed = !failed_.empty() && !busy;
        const std::wstring line = starting_ ? Step() : failed ? failed_ : s.line;

        constexpr float kBig = 76;
        const float lineH = kit.canvas().Measure(line, Type::Body, text).h;
        const float under = busy ? 16.0f : failed || !s.second.word.empty() ? 14 + look::kButtonH : 0.0f;
        const Rect top = kit.Area(std::max(wide ? 268.0f : 0.0f, 34 + 6 + 18 + 4 + 17 + 30 + kBig + 18 + lineH + under));
        if (wide && kit.Drawing()) {
            const float open = s.Installed() ? 1.0f : s.stage == Stage::Installing ? 0.15f + 0.85f * std::max(0.0f, s.part) : 0.12f;
            const bool lit = s.Installed() && s.stage != Stage::Wrong && !failed;
            art::Eye(kit.canvas(), {top.Right() - 260, top.y, 260, 260}, open, lit);
        }

        kit.Begin(L"stand", {top.x - 8, top.y - 8, text + 16, top.h + 16}, false, 8, 8);
        kit.Say(L"Rubicon Eyes", look::kText, Type::Title);
        kit.Space(6);
        kit.Say(parts_.name, look::kText, Type::Strong);  // as it is written, not in capitals
        kit.Space(4);
        kit.Say(parts_.version, look::kDim, Type::Small);
        kit.Space(30);

        const bool play = !s.big.press;
        const bool usable = !busy && rows_.Now().fetch != Fetch::Placing && (s.big.press || s.stage == Stage::Ready || s.stage == Stage::UpdateThere);
        const Rect big = kit.Area(kBig);
        kit.Enable(usable);
        const bool pressed = kit.ButtonAt(s.big.word, {big.x, big.y, std::min(320.0f, big.w), big.h}, ButtonKind::Main, Type::Hero);
        kit.Enable(true);
        kit.Space(18);
        kit.Say(line, busy || failed || s.stage == Stage::NoGame || s.stage == Stage::Wrong ? look::kText : look::kDim);
        if (busy) {
            kit.Space(12);
            kit.Bar(starting_ ? -1.0f : s.part);
        } else if (failed) {
            kit.Space(14);
            if (kit.Button(L"Log")) host_.Open(host_.Where().data + L"launcher.log");
        } else if (!s.second.word.empty()) {
            kit.Space(14);
            if (kit.Button(s.second.word) && s.second.press) s.second.press();
        }
        kit.End();

        if (pressed) {
            failed_.clear();
            if (play) {
                Play();
            } else {
                s.big.press();
            }
        }
        if (Front()) Settings(kit);  // at every stage: they wait in launcher.ini, also for the install, and nothing jumps when a stage changes
        Lamps(kit, s);
    }

private:
    bool Front() const { return host_.Picture() || parts_.front.desk.read; }

    // How you play, the picture, and its size: two tiles, the large Upscaling, two tiles. In a narrow window one under the other.
    void Settings(Kit& kit) {
        kit.Space(20);
        const settings::Shown is = book_.Now(settings::Id::Controllers);
        const bool hybrid = IsHybrid(book_), off = is.off && !hybrid;
        const int first = hybrid ? kGamepad : 0;
        constexpr const wchar_t* kMore = L"Buttons";  // to the Controls page
        const std::wstring playing[] = {hybrid ? L"Look to aim. Best to begin with." : L"Your hands do it all. New here? Try Hybrid.",
                                        off ? std::wstring(L"Switched off by hand.") : ControllersShort(PlaysWith(book_), rows_.Last())};
        const bool more = Tiles(kit, playing, kMore, [&](int i, const Rect& tile) {
            if (i == 0) {
                int mode = hybrid ? 1 : 0;
                if (kit.DropAt(kPlayMode, mode, PlayModes(), tile)) SetHybrid(book_, mode == 1);
                return;
            }
            if (hybrid != IsHybrid(book_)) return;  // just changed: the other one's list comes with the next picture
            int picked = PlaysWith(book_) - first;
            kit.Enable(!off);
            if (kit.DropAt(settings::Of(settings::Id::Controllers).name, picked, ControllerOptions(hybrid), tile, {.test = picked > (hybrid ? 0 : 1)})) PlayWith(book_, picked + first);
            kit.Enable(true);
        });
        if (more) host_.Go(L"Controls");
        kit.Space(look::kGapWide);
        rows_.Upscaling(kit);
        kit.Space(look::kGapWide);
        const std::wstring size[] = {rows_.BaseLine(), rows_.EyeLine()};
        Tiles(kit, size, nullptr, [&](int i, const Rect& tile) { i ? rows_.ScaleTile(kit, tile) : rows_.ResolutionTile(kit, tile); });
        kit.Space(12);
        kit.Say(L"Upscaling, resolution and scale count from the next start on.", look::kDim, Type::Small);
    }
    // Two tiles, each with a line of what comes of it; beside the second one's a quiet button. True: it was pressed.
    template <class Draw>
    bool Tiles(Kit& kit, const std::wstring (&lines)[2], const wchar_t* button, Draw&& draw) {
        const int across = kit.Width() < 600 ? 1 : 2;
        const float w = (kit.Width() - look::kGapWide * static_cast<float>(across - 1)) / static_cast<float>(across);
        const float more = button ? std::ceil(kit.canvas().Measure(button, Type::Button).w) + 2 * look::kGap : 0.0f;
        const float wide[] = {w, w - more};
        float under = 17;
        for (int i = 0; i < 2; ++i) under = std::max(under, kit.canvas().Measure(lines[i], Type::Small, wide[i]).h);
        bool pressed = false;
        kit.Grid(across);
        for (int i = 0; i < 2; ++i) {
            const Rect cell = kit.Cell(Kit::TileH() + 6 + under), tile{cell.x, cell.y, cell.w, Kit::TileH()};
            draw(i, tile);
            kit.Write(lines[i], Type::Small, {cell.x, tile.Bottom() + 6, wide[i], kit.canvas().Measure(lines[i], Type::Small, wide[i]).h}, look::kDim, Align::Left, true);
            if (i == 1 && button) pressed = kit.ButtonAt(button, {cell.Right() - more, tile.Bottom() + 1, more, 28}, ButtonKind::Quiet);
        }
        kit.EndGrid();
        return pressed;
    }
    void Lamps(Kit& kit, const Stand& s) {
        if (s.findings.empty()) return;
        kit.Head(L"Check");
        kit.Space(10);
        const int count = static_cast<int>(s.findings.size());
        const int across = kit.Width() < 640 ? 2 : count > 4 && count % 4 == 1 ? 3 : std::min(4, count);  // never one alone
        const float w = (kit.Width() - look::kGapWide * static_cast<float>(across - 1)) / static_cast<float>(across);
        float h = 0;
        bool fixes = false;
        for (const Finding& f : s.findings) {
            h = std::max(h, 22 + kit.canvas().Measure(f.text, Type::Small, w - 24).h);
            fixes = fixes || Fixable(f, s);
        }
        kit.Grid(across);
        for (const Finding& f : s.findings) {
            const Rect r = kit.Cell(h + (fixes ? look::kButtonH : 0.0f));
            kit.LevelMark({r.x, r.y + 2, 16, 16}, f.level);
            kit.Write(f.name, Type::Strong, {r.x + 24, r.y, r.w - 24, 20}, look::kText);
            const Color ink = f.level == Level::Bad ? look::kText : look::kDim;
            kit.Write(f.text, Type::Small, {r.x + 24, r.y + 22, r.w - 24, h - 22}, ink, Align::Left, true);
            if (Fixable(f, s)) {
                const float word = std::ceil(kit.canvas().Measure(f.fix, Type::Button).w) + 2 * look::kGap;
                if (kit.ButtonAt(f.fix, {r.x + 24 - look::kGap, r.y + h, word, look::kButtonH}, ButtonKind::Quiet)) f.mend();
            }
        }
        kit.EndGrid();
    }
    // The big button's own word is not said twice.
    static bool Fixable(const Finding& f, const Stand& s) {
        return !f.fix.empty() && f.mend && f.fix != s.big.word && f.fix != s.second.word;
    }

    void Play() {
        if (starting_ || !parts_.start || host_.Picture()) return;
        starting_ = true;
        rows_.Hold(true);
        SetStep(L"Starting.");
        if (parts_.beforeStart) parts_.beforeStart();
        host_.KeepOpen(L"The game is still starting. One moment, please.");  // else a suspended game could stay behind
        host_.Work(
            [this] {
                result_ = parts_.start([this](const std::wstring& step) {
                    // Its lines are also for a log: only what it is doing now ends in dots.
                    if (step.size() > 3 && step.compare(step.size() - 3, 3, L"...") == 0) SetStep(step.substr(0, step.size() - 2));
                    host_.Redraw();
                });
            },
            [this] {
                starting_ = false;
                rows_.Hold(false);
                host_.KeepOpen({});
                if (!result_.started) failed_ = result_.message;
                if (result_.started && !result_.note.empty()) host_.Say(result_.note);
                if (parts_.look) parts_.look(host_);
                host_.Redraw();
            });
    }

    std::wstring Step() {
        const std::lock_guard<std::mutex> lock(stepLock_);
        return step_;
    }
    void SetStep(std::wstring step) {
        const std::lock_guard<std::mutex> lock(stepLock_);
        step_ = std::move(step);
    }

    Host& host_;
    Parts parts_;
    Book book_;
    PictureRows rows_;
    Stage example_ = Stage::Ready;
    bool starting_ = false;
    int ticks_ = 0;
    Start result_;
    std::wstring failed_;
    std::mutex stepLock_;
    std::wstring step_;
};

}  // namespace rv::ui
