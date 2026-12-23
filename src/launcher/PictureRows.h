#pragma once

// The picture's settings as Home and the Graphics page show them: Upscaling with its Mode, Resolution and Scale. One piece of code for both pages,
// and one place where the values lie (SettingsBook.h), so both show the same. What the upscalers are is docs/UPSCALE.md's and docs/DLSS.md's; how DLSS
// comes onto the PC is InstallFlow.h's. No Windows code: settings_pages_selftest presses all of it.

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "launcher/EyeSize.h"
#include "launcher/SettingsBook.h"
#include "launcher/Upscalers.h"

namespace rv::ui {

// The line under Upscaling, and the one button that belongs to it.
struct UpscalerSays {
    enum Do { Nothing, Stop, Get, System };
    std::wstring text;
    const wchar_t* word = nullptr;
    Do press = Nothing;
    bool wrong = false;  // brighter: something is not as chosen
};

inline UpscalerSays SayUpscaler(const UpscalerNow& u, const settings::Shown& is, const LastGame& last) {
    const auto mega = [](long long bytes) { return std::to_wstring((std::max(0ll, bytes) + (1 << 20) - 1) >> 20); };
    if (is.off) return {L"Switched off by hand, by a file in the game's folder."};
    switch (u.fetch) {
        case Fetch::Asking: return {L"Asking GitHub for DLSS."};
        case Fetch::Loading:
            if (u.part < 0) return {L"Getting DLSS from GitHub, " + mega(u.size) + L" MB.", L"Stop", UpscalerSays::Stop};
            return {L"Getting DLSS from GitHub: " + mega(static_cast<long long>(static_cast<double>(u.part) * static_cast<double>(u.size))) + L" of " + mega(u.size) + L" MB.", L"Stop",
                    UpscalerSays::Stop};
        case Fetch::Waiting: return {L"DLSS is here and checked. Leave this window open: it goes in once the game is closed.", L"Stop", UpscalerSays::Stop, true};
        case Fetch::Placing: return {L"Putting DLSS in."};
        case Fetch::No: break;
    }
    if (!u.failed.empty()) {
        const wchar_t* const stays = is.value == settings::kStandard ? L" Standard stays on." : is.value == settings::kFsr ? L" FSR stays on." : L"";
        return {u.failed + stays, L"Retry", UpscalerSays::Get, true};
    }
    switch (is.value) {
        case settings::kStandard: return {L"Our own: sharp, light and for every card. This is what we play with."};
        case settings::kFsr:
            if (!u.fsrFile) return {L"AMD's file is missing, so you get Standard. Repair brings it back.", L"System", UpscalerSays::System, true};
            return {card::FsrLine(u.card) + L" We have not tried it in the headset yet."};
        case settings::kDlss: break;
        default: return {L"Off, by a file in the game's folder: the picture goes to your headset as the game draws it."};
    }
    if (card::DlssOn(u.card) == card::Dlss::No) return {card::NoDlssLine(u.card) + L" So you get Standard.", nullptr, UpscalerSays::Nothing, true};
    if (u.looked && u.installed) {
        switch (u.dlss.state) {
            case addon::State::Absent: return {L"DLSS is chosen, but its files are not here. Until they are, you get Standard.", L"Fetch", UpscalerSays::Get, true};
            case addon::State::Damaged: return {L"A file of DLSS is missing or damaged. Until it is back, you get Standard.", L"Fetch", UpscalerSays::Get, true};
            case addon::State::Other: return {L"The DLSS that is here is for another version. Until it is fetched again, you get Standard.", L"Fetch", UpscalerSays::Get, true};
            case addon::State::Whole: break;
        }
    }
    if (!last.dlss.empty()) return {L"DLSS is on, but it did not run when you last played: " + last.dlss + L".", nullptr, UpscalerSays::Nothing, true};
    return {L"DLSS is on. An experiment: we have never seen it run on an NVIDIA card. Tell us how it looks."};
}

// What a mode does, by settings::kSettings' order. The game draws at one size whatever the mode; the mode says how far that is enlarged.
inline const wchar_t* ModeLine(int mode) {
    switch (mode) {
        case 0: return L"Smooths the edges and enlarges nothing. The lightest.";
        case 1: return L"Enlarges the game's picture up to 1.5 times each way.";
        case 2: return L"Enlarges the game's picture up to 1.7 times each way.";
        case 3: return L"Enlarges the game's picture up to 2 times each way. The most work for your card.";
        default: return L"The mod chooses.";
    }
}

class PictureRows {
public:
    // `scaled`: the percentage was changed; the start reckons with it.
    PictureRows(Book& book, UpscalerDesk desk, std::function<void(int)> scaled) : book_(book), host_(book.host()), desk_(std::move(desk)), scaled_(std::move(scaled)) {
        if (host_.Picture()) Example(L"Nvidia");
    }

    // When the page comes into view, after Book::Read.
    void Open() {
        if (host_.Picture() || !book_.desk().log) return;
        const auto got = std::make_shared<LastGame>();
        host_.Work([got, log = book_.desk().log, game = host_.Where().game] { *got = ReadLastGame(log(game)); },
                   [this, got] {
                       last_ = *got;
                       host_.Redraw();
                   });
    }
    bool Tick() {
        if (!desk_.tick) return false;
        const bool runs = desk_.tick();
        // DLSS came in while this page was looking on: another page may have asked for it, and turned it on.
        const bool ended = ran_ && !runs;
        if (ended) book_.Read();
        ran_ = runs;
        return runs || ended;
    }
    UpscalerNow Now() const { return host_.Picture() || !desk_.now ? example_ : desk_.now(); }
    const LastGame& Last() const { return last_; }
    void Hold(bool on) {
        if (desk_.hold) desk_.hold(on);
    }

    // The large control, the line under it, and for FSR and DLSS the mode.
    void Upscaling(Kit& kit) {
        const UpscalerNow u = Now();
        const settings::Shown is = book_.Now(settings::Id::Upscaling);
        const settings::Setting& s = settings::Of(settings::Id::Upscaling);
        const bool nvidia = card::DlssOn(u.card) != card::Dlss::No;
        const std::vector<Option> options = {
            {s.words[0], L"Our own: sharp and light. For every card, and what we play with."},
            {s.words[1], u.fsrFile ? card::FsrLine(u.card) : L"AMD's file is missing. Repair on the System page brings it back.", true, !u.fsrFile},
            {s.words[2], !nvidia ? card::NoDlssLine(u.card) : DlssLine(u), true, !nvidia || !u.installed},
        };
        int picked = is.value;
        DropLook look;
        look.big = true;
        look.test = u.fetch != Fetch::No || picked > settings::kStandard;
        if (u.fetch != Fetch::No) look.value = s.words[settings::kDlss], look.part = u.fetch == Fetch::Loading ? u.part : u.fetch == Fetch::Waiting ? 1.0f : -1.0f;
        else if (picked < 0) look.value = L"Off";
        kit.Enable(!is.off && u.fetch != Fetch::Asking && u.fetch != Fetch::Placing);
        const bool changed = kit.DropAt(s.name, picked, options, kit.Area(Kit::TileH(true)), look);
        kit.Enable(true);
        if (changed) Choose(picked, u);

        kit.Space(look::kGap);
        const UpscalerSays says = SayUpscaler(u, is, last_);
        const float button = says.word ? look::kButtonMin + look::kGapWide : 0.0f, w = kit.Width() - button;
        const float h = kit.canvas().Measure(says.text, Type::Small, w).h;
        const Rect r = kit.Area(std::max(h, says.word ? look::kButtonH : 0.0f));
        kit.Write(says.text, Type::Small, {r.x, r.y + (r.h - h) / 2, w, h}, says.wrong ? look::kText : look::kDim, Align::Left, true);
        if (says.word && kit.ButtonAt(says.word, {r.Right() - look::kButtonMin, r.y, look::kButtonMin, look::kButtonH})) {
            if (says.press == UpscalerSays::Stop && desk_.stop) desk_.stop();
            if (says.press == UpscalerSays::Get) Get();
            if (says.press == UpscalerSays::System) host_.Go(L"System");
        }
        if (u.fetch == Fetch::No && is.value > settings::kStandard) Mode(kit, is.value == settings::kFsr ? settings::Id::FsrMode : settings::Id::DlssMode, is.off);
    }

    // --- Resolution and Scale: as tiles (Home) or as rows (Graphics). ---

    void ResolutionTile(Kit& kit, const Rect& r) {
        eyesize::Choice c = Size();
        if (kit.DropAt(L"Resolution", c.preset, Presets(), r, {.test = c.preset > 0})) SetSize(c);
    }
    void ScaleTile(Kit& kit, const Rect& r) {
        eyesize::Choice c = Size();
        if (kit.StepAt(L"Scale", c.percent, ScaleRange(), r)) SetSize(c);
    }
    void SizeRows(Kit& kit) {
        eyesize::Choice c = Size();
        if (kit.Drop(L"Resolution", c.preset, Presets(), L"The size each eye is drawn at, at a scale of 100 %. Auto is what your headset asks for.", c.preset ? Mark::Test : Mark::None)) SetSize(c);
        if (kit.Number(L"Scale", c.percent, ScaleRange(), L"Larger is sharper and more work for your card. " + EyeLine())) SetSize(c);
    }
    // "2688 x 2880, as your headset asks."
    std::wstring BaseLine() const {
        const eyesize::Choice c = Size();
        const res::Size base = eyesize::Base(c, Now().asked);
        if (c.preset) return eyesize::Text(base) + L", as its screens have.";
        return base.Valid() ? eyesize::Text(base) + L", as your headset asks." : std::wstring(L"What your headset asks for.");
    }
    // What comes of the two.
    std::wstring EyeLine() const {
        const res::Size eye = eyesize::PerEye(Size(), Now().asked);
        return eye.Valid() ? L"Now " + eyesize::Text(eye) + L" for each eye." : std::wstring(L"Your headset has not said its size yet.");
    }
    eyesize::Choice Size() const { return eyesize::From(book_.ini); }
    // The Graphics page's Default: as we ship it, and nothing is on its way any more.
    void Default() {
        if (desk_.stop) desk_.stop();
        SetSize({});
    }
    void SetSize(const eyesize::Choice& c) {
        if (book_.Change([&](std::string ini) { return eyesize::Write(std::move(ini), c); }) && scaled_) scaled_(c.percent);
    }

    // Made-up values for `--shot`: a card, and how far DLSS is.
    bool Example(std::wstring_view name) {
        const card::Card rtx{card::kNvidia, L"NVIDIA GeForce RTX 4070"}, radeon{card::kAmd, L"AMD Radeon RX 7800 XT"}, newest{card::kAmd, L"AMD Radeon RX 9070 XT"};
        UpscalerNow u;
        u.looked = true, u.card = rtx, u.size = 57ll << 20, u.asked = {2688, 2880};
        int value = settings::kStandard;
        if (name == L"Other") u.card = radeon;
        else if (name == L"Fsr") u.card = newest, value = settings::kFsr;
        else if (name == L"Asking") u.fetch = Fetch::Asking;
        else if (name == L"Getting") u.fetch = Fetch::Loading, u.part = 0.42f;
        else if (name == L"Waiting") u.fetch = Fetch::Waiting;
        else if (name == L"Failed") u.failed = L"GitHub does not answer. Are you online?";
        else if (name == L"Dlss") u.dlss.state = addon::State::Whole, value = settings::kDlss;
        else if (name == L"Missing") value = settings::kDlss;
        else if (name == L"Terms") host_.Ask(DlssQuestion(L"57 MB", desk_.terms ? desk_.terms() : std::wstring(L"The terms."), [] {}));
        else if (name != L"Nvidia") return false;
        example_ = u;
        book_.ini = settings::Upscale({}, book_.parts, value);
        return true;
    }

    void ExampleInstalled(bool yes) { example_.installed = yes; }

private:
    static Range ScaleRange() { return {res::kScaleMin, res::kScaleMax, res::kScaleStep, L" %", res::kScaleDefault}; }

    static std::wstring DlssLine(const UpscalerNow& u) {
        std::wstring line = L"NVIDIA's. ";
        if (card::DlssOn(u.card) == card::Dlss::Yes) line += L"Your " + card::ShortName(u.card) + L" can do it.";
        else line += L"For its RTX cards: the mod looks whether yours can do it.";
        if (!u.installed) line += L" Install first, then pick it here.";
        else if (u.dlss.state != addon::State::Whole) line += L" Fetched once, about 60 MB.";
        return line;
    }
    std::vector<Option> Presets() const {
        const res::Size asked = Now().asked;
        std::vector<Option> v;
        for (const eyesize::Preset& p : eyesize::kPresets) {
            if (p.width) v.push_back({p.name, eyesize::Text({p.width, p.height}) + L" for each eye", true});
            else v.push_back({p.name, L"What your headset asks for" + (asked.Valid() ? L": " + eyesize::Text(asked) : std::wstring{})});
        }
        return v;
    }

    void Choose(int to, const UpscalerNow& u) {
        if (to != settings::kDlss) {
            if (desk_.stop) desk_.stop();
            TurnOn(to);
        } else if (u.dlss.state == addon::State::Whole || host_.Picture()) {
            TurnOn(to);
        } else {
            Get();
        }
    }
    // The choice changes only once the files are in: until then, and if anything fails, what was on stays on.
    void Get() {
        if (!desk_.get) return;
        desk_.get([this] {
            if (TurnOn(settings::kDlss)) host_.Say(L"DLSS is on, from the next start.");
        });
    }
    bool TurnOn(int to) {
        return book_.Change([&](std::string ini) { return settings::Upscale(std::move(ini), book_.parts, to); });
    }

    void Mode(Kit& kit, settings::Id id, bool off) {
        const settings::Setting& s = settings::Of(id);
        int value = book_.Now(id).value;
        std::vector<std::wstring> words;
        for (const wchar_t* w : s.words) words.emplace_back(w);
        kit.Enable(!off);
        const bool changed = kit.Choice(s.name, value, words, ModeLine(value));
        kit.Enable(true);
        if (changed) book_.Change([&](std::string ini) { return settings::Choose(std::move(ini), s, book_.parts, value); });
    }

    Book& book_;
    Host& host_;
    UpscalerDesk desk_;
    std::function<void(int)> scaled_;
    UpscalerNow example_;
    LastGame last_;
    bool ran_ = false;
};

}  // namespace rv::ui
