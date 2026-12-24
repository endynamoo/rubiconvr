#pragma once

// The settings as a page has them in its hands: the switch files beside the game and launcher.ini, read when the page opens, and one way to
// change them. Two pages that show the same setting read it from the same place, so they cannot show two values. No Windows code: the disk comes
// in as functions (SettingsPages.cpp).

#include <functional>
#include <string>
#include <string_view>
#include <utility>

#include "input/StickMap.h"
#include "launcher/Page.h"
#include "launcher/Settings.h"
#include "ui/ButtonArt.h"

namespace rv::ui {

// The disk, for all of them.
struct SettingsDesk {
    std::function<void(settings::Parts*, std::string* ini)> read;  // the switch files beside the game, and launcher.ini
    // launcher.ini read anew, changed, and written whole: other parts of the launcher have their own lines in it.
    std::function<bool(const std::function<std::string(std::string)>&)> change;
    // The mod's log of the last time you played; empty: none. May be some megabytes: not on the window's thread.
    std::function<std::string(const std::wstring& game)> log;      // `game`: the folder of the game's exe
    // The flight sticks as they are now. At once: they are read on another thread, which begins with the first call and ends when nobody asks any more.
    std::function<std::vector<sticks::Live>()> sticks;
};

class Book {
public:
    Book(Host& host, SettingsDesk desk) : host_(host), desk_(std::move(desk)) {}

    settings::Parts parts;
    std::string ini;

    void Read() {
        if (!host_.Picture() && desk_.read) desk_.read(&parts, &ini);
    }
    bool Change(const std::function<std::string(std::string)>& f) {
        if (host_.Picture() || !desk_.change) return true;
        const bool saved = desk_.change(f);
        if (!saved) host_.Say(L"This could not be saved. The launcher's folder does not take a file just now.");
        Read();  // what is shown is what is so
        return saved;
    }
    settings::Shown Now(settings::Id id) const { return settings::Look(settings::Of(id), parts, ini); }

    Host& host() { return host_; }
    const SettingsDesk& desk() const { return desk_; }

private:
    Host& host_;
    SettingsDesk desk_;
};

// --- What the player plays with -----------------------------------------------------------------------------------------------------------

// Two ways to play, as the owner named them on 2026-12-24. Motion: your hands are the AC's arms. Hybrid: the game's own controls, one to one, with our VR
// around them, and you aim by looking. Beside it Controllers: in Motion whose buttons are shown (Settings.h), in Hybrid what one plays with. Hybrid's are
// lines of launcher.ini that page and mod read with the same words (common/ShippedSwitches.h PlaysWith, and kWithoutMotion for what they do).
inline constexpr int kGamepad = 4, kSticks = 5, kKeyboard = 6;
inline int PlaysWith(const Book& b) {
    const switches::With with = switches::PlaysWith(b.ini);
    return with == switches::With::Motion ? b.Now(settings::Id::Controllers).value : kGamepad + static_cast<int>(with) - 1;
}
inline bool PlayWith(Book& b, int picked) {
    return b.Change([&](std::string ini) {
        if (picked >= kGamepad) return ini::Set(ini::Set(ini, switches::kMotionKey, "off"), switches::kWithKey, switches::kWithWords[picked - kGamepad + 1]);
        ini = settings::Unset(settings::Unset(ini, switches::kMotionKey), switches::kWithKey);
        return settings::Choose(std::move(ini), settings::Of(settings::Id::Controllers), b.parts, picked);
    });
}

inline bool IsHybrid(const Book& b) { return PlaysWith(b) >= kGamepad; }
inline bool SetHybrid(Book& b, bool on) {
    if (on == IsHybrid(b)) return true;
    if (on) return PlayWith(b, kGamepad);
    return b.Change([](std::string ini) { return settings::Unset(settings::Unset(std::move(ini), switches::kMotionKey), switches::kWithKey); });
}

// --- What the mod's last log tells ------------------------------------------------------------------------------------------------------

struct LastGame {
    bool controllers = false;                                   // it says which ones there were
    buttonart::Family family = buttonart::Family::Touch;
    std::wstring dlss;                                          // why DLSS did not run though it was wanted; empty: it did, or nobody asked
};

inline LastGame ReadLastGame(std::string_view log) {
    LastGame g;
    // xr/XrInput.cpp: "xr input: the left hand is bound as /interaction_profiles/valve/index_controller"; "none" while one sleeps.
    constexpr std::string_view kBound = "hand is bound as ", kNo = "dlss: not available: ", kYes = "dlss: available";
    const auto rest = [&](size_t at) { return log.substr(at, log.find_first_of("\r\n", at) - at); };
    for (size_t at = log.rfind(kBound); at != std::string_view::npos; at = at ? log.rfind(kBound, at - 1) : std::string_view::npos) {
        const std::string name(rest(at + kBound.size()));
        if (!name.starts_with("/interaction_profiles/")) continue;
        g.controllers = true;
        g.family = buttonart::FamilyOf(name.c_str());
        break;
    }
    // docs/DLSS.md, "What the log says". The mod's own check on the headset's card, which is the sure one.
    const size_t no = log.rfind(kNo), yes = log.rfind(kYes);
    if (no != std::string_view::npos && (yes == std::string_view::npos || yes < no)) {
        const std::string_view why = rest(no + kNo.size());
        if (!why.starts_with("not started"))
            for (const char c : why.substr(0, 200)) g.dlss += c >= ' ' && c < 127 && c != '`' ? static_cast<wchar_t>(c) : c == '`' ? L'"' : L'?';
    }
    return g;
}

}  // namespace rv::ui
