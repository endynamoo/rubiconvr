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
#include "launcher/Settings.h"

namespace rv::ui {

// The disk, for all of them.
struct SettingsDesk {
    std::function<void(settings::Parts*, std::string* ini)> read;  // the switch files beside the game, and launcher.ini
    // launcher.ini read anew, changed, and written whole: other parts of the launcher have their own lines in it.
    std::function<bool(const std::function<std::string(std::string)>&)> change;
};

class SettingsPage : public Page {
public:
    void Open() override {
        if (!host_.Picture()) desk_.read(&parts_, &ini_);
    }

protected:
    SettingsPage(Host& host, SettingsDesk desk) : host_(host), desk_(std::move(desk)) {}

    bool Change(const std::function<std::string(std::string)>& f) {
        if (host_.Picture()) return true;
        const bool saved = desk_.change(f);
        if (!saved) host_.Say(L"This could not be saved. The launcher's folder does not take a file just now.");
        desk_.read(&parts_, &ini_);  // what is shown is what is so
        return saved;
    }

    // One setting of the list. The value that is so now.
    int One(Kit& kit, settings::Id id, bool enabled = true) {
        const settings::Setting& s = settings::Of(id);
        const settings::Shown now = settings::Look(s, parts_, ini_);
        const std::wstring hint = now.off ? L"Switched off by hand, by a file in the game's folder." : s.line;
        const Mark mark = s.test ? Mark::Test : Mark::None;
        int value = now.value;
        bool changed = false;
        kit.Enable(enabled && !now.off);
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
    SettingsDesk desk_;
    settings::Parts parts_;
    std::string ini_;

private:
    bool byHand_ = false;  // on this page, in this run of Show
};

// --- Graphics ------------------------------------------------------------------------------------------------------------------------------

class GraphicsPage : public SettingsPage {
public:
    struct Parts {
        std::function<int()> scale;  // launcher.ini's `scale`, percent of the headset's own size
        std::function<bool(int)> setScale;
        std::function<std::wstring()> restore;  // the player's first graphics settings back; the sentence for them
    };
    GraphicsPage(Host& host, SettingsDesk desk, Parts parts) : SettingsPage(host, std::move(desk)), do_(std::move(parts)) {}
    const wchar_t* Name() const override { return L"Graphics"; }

    void Show(Kit& kit) override {
        using settings::Preset;
        kit.Title(L"Graphics", L"How sharp and how rich the picture is. If the game is not smooth, choose Speed and lower the scale.");

        kit.Head(L"Quality", L"From the next start on.");
        kit.Space(8);
        int picked = std::max(0, static_cast<int>(settings::PresetFrom(ini_)));
        if (kit.Cards(picked, {{L"Speed", L"The smoothest. This is how the mod is tested.", L""},
                               {L"Balanced", L"Better textures and shadows.", L"Not tested yet"},
                               {L"Quality", L"Better reflections, water and corners as well.", L"Not tested yet"}})) {
            Change([&](std::string ini) { return ini::Set(ini, settings::kPresetKey, settings::kPresetWord[picked]); });
        }

        kit.Head(L"Sharpness");
        int scale = host_.Picture() ? 100 : do_.scale();
        if (kit.Number(L"Scale", scale, {50, 200, 10, L" %", 100}, L"How large the picture is, against your headset's own. From the next start on.") &&
            !host_.Picture() && !do_.setScale(scale)) {
            host_.Say(L"This could not be saved. The launcher's folder does not take a file just now.");
        }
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
            do_.setScale(100);
        }
    }

private:
    Parts do_;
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

    void Show(Kit& kit) override {
        kit.Title(L"Comfort", L"How your AC moves with your head. You can change this while you play.");
        kit.Head(L"Turning");
        const bool follows = One(kit, settings::Id::Follow) != 0;
        One(kit, settings::Id::Angle, follows);
        kit.Head(L"Boost");
        One(kit, settings::Id::Steer);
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
