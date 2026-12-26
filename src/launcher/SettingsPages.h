#pragma once

// The player's four pages: Graphics, Headset, Comfort, Combat (docs/LAUNCHER-SETTINGS.md). What is on them is Settings.h's list; here is
// only how they look. No Windows code: the disk and the headset come in as functions (SettingsPages.cpp), so
// launcher_settings_selftest presses everything without a window.

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "launcher/Page.h"
#include "launcher/PictureRows.h"
#include "launcher/Settings.h"
#include "launcher/SettingsBook.h"

namespace rv::ui {

class SettingsPage : public Page {
public:
    void Open() override { book_.Read(); }

protected:
    SettingsPage(Host& host, SettingsDesk desk) : host_(host), book_(host, std::move(desk)) {}

    bool Change(const std::function<std::string(std::string)>& f) { return book_.Change(f); }

    // One setting of the list. The value that is so now.
    int One(Kit& kit, settings::Id id, bool enabled = true) {
        const settings::Setting& s = settings::Of(id);
        const settings::Shown now = settings::Look(s, parts_, ini_);
        const std::wstring hint = now.off ? L"Switched off by hand, by a file in the game's folder." : now.idle ? L"Only with motion controls, and you play without them now." : s.line;
        const Mark mark = s.test ? Mark::Test : Mark::None;
        int value = now.value;
        bool changed = false;
        kit.Enable(enabled && !now.off && !now.idle);
        if (s.kind == settings::Kind::Switch) {
            bool on = value != 0;
            changed = kit.Switch(s.name, on, hint, mark);
            value = on;
        } else if (s.kind == settings::Kind::Choice) {
            std::vector<std::wstring> words;
            for (const wchar_t* w : s.words)
                if (w) words.emplace_back(w);
            changed = kit.Choice(s.name, value, words, hint, mark);
        } else {
            changed = kit.Number(s.name, value, {s.least, s.most, s.step, s.unit, now.normal}, hint, mark);
        }
        kit.Enable(true);
        if (changed) Change([&](std::string ini) { return settings::Choose(std::move(ini), s, parts_, value); });
        byHand_ |= now.byHand;
        return value;
    }

    // The foot of a page: Default, and a word to those who write switch files themselves.
    bool Foot(Kit& kit, settings::On page) {
        kit.Space(20);
        const bool pressed = kit.Button(L"Default");
        if (pressed && Change([&](std::string ini) { return settings::Defaults(std::move(ini), page); })) host_.Say(L"This page is as we ship it.");
        if (byHand_) {
            kit.Space(12);
            kit.Say(L"There are switch files in the game's folder. What you choose here goes over them; Default goes back to them.", look::kDim, Type::Small);
        }
        byHand_ = false;
        return pressed;
    }

    Host& host_;
    Book book_;
    settings::Parts& parts_ = book_.parts;
    std::string& ini_ = book_.ini;

private:
    bool byHand_ = false;  // on this page, in this run of Show
};

// --- Graphics ------------------------------------------------------------------------------------------------------------------------------

class GraphicsPage : public SettingsPage {
public:
    struct Parts {
        std::function<void(int)> scaled;        // launcher.ini has another `scale` now: the start reckons with it
        std::function<std::wstring()> restore;  // the player's first graphics settings back; the sentence for them
    };
    GraphicsPage(Host& host, SettingsDesk desk, UpscalerDesk upscalers, Parts parts)
        : SettingsPage(host, std::move(desk)), do_(std::move(parts)), rows_(book_, std::move(upscalers), do_.scaled) {}
    const wchar_t* Name() const override { return L"Graphics"; }

    void Open() override {
        SettingsPage::Open();
        rows_.Open();
    }
    bool Tick() override { return rows_.Tick(); }
    bool Example(std::wstring_view name) override { return rows_.Example(name); }

    void Show(Kit& kit) override {
        kit.Title(L"Graphics", L"How sharp and how rich the picture is. If the game is not smooth, choose Speed and lower the scale.");

        kit.Head(L"Quality", L"From the next start on.");
        kit.Space(8);
        int picked = std::max(0, static_cast<int>(settings::PresetFrom(ini_)));
        if (kit.Cards(picked, {{L"Speed", L"The smoothest. This is how the mod is tested.", L""},
                               {L"Balanced", L"Better textures and shadows.", L"Not tested yet"},
                               {L"Quality", L"Better reflections, water and corners as well.", L"Not tested yet"}})) {
            Change([&](std::string ini) { return ini::Set(ini, settings::kPresetKey, settings::kPresetWord[picked]); });
        }

        kit.Head(L"Size", L"From the next start on. The game itself draws no larger than your monitor; the upscaler makes the rest.");
        kit.Space(8);
        rows_.Upscaling(kit);
        rows_.SizeRows(kit);

        kit.Head(L"Sharpness");
        One(kit, settings::Id::Sharpness);
        One(kit, settings::Id::Edges);
        One(kit, settings::Id::Spectator);

        kit.Head(L"Your own");
        if (kit.Deed(L"Your graphics settings",
                     L"The game gets its own settings back after each session. If something is left over, this brings back those from before Rubicon Eyes.",
                     L"Restore")) {
            host_.Ask({L"Restore your graphics settings?", L"The game's settings file is put back as it was before you first used Rubicon Eyes.", L"Restore",
                       L"Cancel", [this] { host_.Say(do_.restore()); }});
        }
        if (Foot(kit, settings::On::Graphics) && !host_.Picture()) {
            Change([](std::string ini) { return settings::Unset(ini, settings::kPresetKey); });
            rows_.Default();
        }
    }

private:
    Parts do_;
    PictureRows rows_;
};

// --- Headset -------------------------------------------------------------------------------------------------------------------------------

struct HeadsetSeen {
    bool found = false;
    std::wstring headset, software, size, rate;  // empty: not known
    std::wstring why;                            // when it was not found
};

class HeadsetPage : public SettingsPage {
public:
    using Look = std::function<HeadsetSeen()>;  // takes seconds: never on the window's thread
    HeadsetPage(Host& host, SettingsDesk desk, Look look) : SettingsPage(host, std::move(desk)), look_(std::move(look)) {
        if (host.Picture()) seen_ = {true, L"Quest 3", L"Virtual Desktop", L"2064 x 2208 for each eye", L"72 Hz", L""}, state_ = Seen;
    }
    const wchar_t* Name() const override { return L"Headset"; }

    void Open() override {
        SettingsPage::Open();
        if (state_ == Never) Again();
    }

    void Show(Kit& kit) override {
        kit.Title(L"Headset", L"What the launcher sees, and how the world fits you.");
        const bool looking = state_ == Never || state_ == Looking;
        const std::wstring first = looking ? L"Looking" : seen_.found ? seen_.headset : seen_.why;
        if (kit.Fact(looking ? Level::Wait : seen_.found ? Level::Good : Level::Bad, L"Headset", first, looking ? L"" : L"Recheck")) Again();
        if (!looking && seen_.found) {
            kit.Fact(Level::Good, L"Software", seen_.software);
            kit.Fact(Level::Good, L"Picture", seen_.size);
        }
        if (!looking) {
            kit.Fact(seen_.rate.empty() ? Level::Note : Level::Good, L"Rate",
                     seen_.rate.empty() ? L"Known after your first game. You set it in your headset's own app."
                                        : seen_.rate + L" when you last played. You set it in your headset's own app.");
        }

        kit.Head(L"Size");
        One(kit, settings::Id::Height);
        One(kit, settings::Id::Interface);
        One(kit, settings::Id::World);
        Foot(kit, settings::On::Headset);
    }

private:
    void Again() {
        if (host_.Picture() || state_ == Looking) return;
        if (host_.GameRunning()) {  // the runtime is the game's now
            seen_ = {};
            seen_.why = L"The game has it now.";
            state_ = Seen;
            return;
        }
        state_ = Looking;
        const auto got = std::make_shared<HeadsetSeen>();
        host_.Work([got, look = look_] { *got = look(); },
                   [this, got] {
                       seen_ = *got;
                       state_ = Seen;
                       host_.Redraw();
                   });
    }

    Look look_;
    enum { Never, Looking, Seen } state_ = Never;
    HeadsetSeen seen_;
};

// The newest "the headset runs at 72.0 Hz" of the game's last log (xr/XrScreen.cpp): "72 Hz". Empty: none.
inline std::wstring RateFromLog(std::string_view log) {
    constexpr std::string_view kBefore = "the headset runs at ";
    const size_t at = log.rfind(kBefore);
    if (at == std::string_view::npos) return {};
    const std::string number(log.substr(at + kBefore.size(), 12));
    char* end = nullptr;
    const float hz = std::strtof(number.c_str(), &end);
    if (end == number.c_str() || !(hz >= 30 && hz <= 1000)) return {};
    return std::to_wstring(std::lround(hz)) + L" Hz";
}

// --- Comfort -------------------------------------------------------------------------------------------------------------------------------

class ComfortPage : public SettingsPage {
public:
    ComfortPage(Host& host, SettingsDesk desk) : SettingsPage(host, std::move(desk)) {}
    const wchar_t* Name() const override { return L"Comfort"; }

    // For --shot: a card lit, or a mix of one's own.
    bool Example(std::wstring_view name) override {
        const int card = name == L"Light" || name == L"Mix" ? 1 : name == L"Strong" ? 2 : -1;
        if (card < 0) return false;
        ini_ = settings::PickComfort({}, parts_, card);
        if (name == L"Mix") ini_ = settings::Choose(ini_, settings::Of(settings::Id::Turn), parts_, 1);
        return true;
    }

    void Show(Kit& kit) override {
        using settings::Id;
        kit.Title(L"Comfort", L"Can help if fast movement makes you uneasy. You can change all of it while you play.");
        kit.Space(16);
        int card = settings::ComfortCard(parts_, ini_);
        kit.Enable(!settings::Look(settings::Of(Id::Vignette), parts_, ini_).off);
        if (kit.Cards(card, {{L"Off", L"The view as it is.", L""},
                             {L"Light", L"The edges darken a little while you move, a level line shows, and shakes are taken out.", L"Not tested yet"},
                             {L"Strong", L"The edges close further, a cockpit stands around you, and you turn in steps.", L"Not tested yet"}})) {
            Change([&](std::string ini) { return settings::PickComfort(std::move(ini), parts_, card); });
        }
        kit.Enable(true);
        kit.Space(12);
        kit.Say(std::wstring(card < 0 ? L"Custom: your own mix of the choices below." : L"New to fast VR? Begin with Strong and short flights.") +
                L" Take breaks, and stop as soon as you feel unwell.");

        kit.Head(L"View");
        const bool closes = One(kit, Id::Vignette) != 0;
        One(kit, Id::Shape, closes);
        One(kit, Id::Narrow);
        One(kit, Id::Blink);
        kit.Head(L"Anchors", L"Your eyes hold on to what stays still while the world flies by.");
        One(kit, Id::Frame);
        One(kit, Id::Crosses);
        One(kit, Id::Horizon);
        kit.Head(L"Turning");
        const bool smooth = One(kit, Id::Turn) == 0;
        One(kit, Id::TurnSpeed, smooth);
        const bool follows = One(kit, Id::Follow) != 0;
        One(kit, Id::Angle, follows);
        kit.Head(L"Camera");
        One(kit, Id::Steady);
        One(kit, Id::Rumble);
        One(kit, Id::Steer);
        Foot(kit, settings::On::Comfort);
    }
};

// --- Combat --------------------------------------------------------------------------------------------------------------------------------

class CombatPage : public SettingsPage {
public:
    CombatPage(Host& host, SettingsDesk desk) : SettingsPage(host, std::move(desk)) {}
    const wchar_t* Name() const override { return L"Combat"; }

    void Show(Kit& kit) override {
        kit.Title(L"Combat", L"What you do yourself, and what the game does for you. You can change this while you play.");
        kit.Head(L"Reload");
        const bool hands = One(kit, settings::Id::Reload) == 0;
        One(kit, settings::Id::Volume, hands);
        kit.Head(L"Weapons");
        One(kit, settings::Id::Sword);
        One(kit, settings::Id::Holsters);
        One(kit, settings::Id::Line);
        kit.Head(L"Feel");
        One(kit, settings::Id::Weight);
        One(kit, settings::Id::Vibration);
        Foot(kit, settings::On::Combat);
    }
};

}  // namespace rv::ui
