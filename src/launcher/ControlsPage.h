#pragma once

// The Controls page: what each button of the VR controllers does in a mission, what your body does, the reload in three steps, and the
// menus. Its words are in ControlsTable.h, the same as in CONTROLS.md; what you have switched off on another page says so here.
// No Windows code: settings_pages_selftest.

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "launcher/ControlsTable.h"
#include "launcher/Page.h"
#include "launcher/Settings.h"
#include "launcher/SettingsPages.h"
#include "ui/ButtonArt.h"

namespace rv::ui {

// Its picture out of thin lines, as the launcher draws everything: a letter in a ring, a stick from above, the handle from the side with the
// part lit that you press.
inline void PressPicture(Kit& kit, const Rect& box, const buttonart::Press& p, buttonart::Family family = buttonart::Family::Touch) {
    using padmap::Source;
    if (!kit.Drawing() || !p.bound) return;
    const bool index = family == buttonart::Family::Index;  // A and B in both hands: a small letter says which
    auto lines = [&](const char* shape, Color color, float width = 1.4f) { kit.canvas().Outline(FitShape(MakeShape(shape), {24, 24}, box), color, width); };
    auto solid = [&](const char* shape) { kit.canvas().Solid(FitShape(MakeShape(shape), {24, 24}, box), look::kAmber); };
    switch (p.source) {
        case Source::A: case Source::B: case Source::X: case Source::Y: {
            const bool left = p.source == Source::X || p.source == Source::Y, first = p.source == Source::A || p.source == Source::X;
            lines("O12 12 10", look::kLineHot);
            kit.canvas().Text(index ? (first ? L"A" : L"B") : left ? (first ? L"X" : L"Y") : first ? L"A" : L"B", Type::Button, box, look::kText, Align::Center);
            if (index) kit.canvas().Text(left ? L"L" : L"R", Type::Small, {box.Right() - 1, box.Bottom() - 12, 10, 14}, look::kAmber);
            break;
        }
        case Source::LeftStick: case Source::RightStick:
            lines("O12 12 10 O12 12 4.5", look::kLineHot);
            if (p.way == buttonart::kUp) solid("M12 1 L16 6 L8 6 Z");
            else if (p.way == buttonart::kDown) solid("M12 23 L16 18 L8 18 Z");
            else if (p.way == buttonart::kLeftRight) solid("M1 12 L6 8 L6 16 Z M23 12 L18 8 L18 16 Z");
            else solid("M12 1 L14.5 4.5 L9.5 4.5 Z M12 23 L14.5 19.5 L9.5 19.5 Z M1 12 L4.5 9.5 L4.5 14.5 Z M23 12 L19.5 9.5 L19.5 14.5 Z");
            break;
        case Source::LeftStickClick: case Source::RightStickClick:
            lines("O12 12 10", look::kLineHot);
            solid("O12 12 5.5");
            break;
        case Source::Menu:
            if (index) {  // the trackpad, and a press on it
                lines("M12 2 C16.5 2 17 5 17 8 L17 16 C17 19 16.5 22 12 22 C7.5 22 7 19 7 16 L7 8 C7 5 7.5 2 12 2 Z", look::kLineHot);
                solid("O12 12 3");
            } else {
                lines("M5 7.5 L19 7.5 M5 12 L19 12 M5 16.5 L19 16.5", look::kText);
            }
            break;
        default: {  // the handle from the side; the front of it is to the left
            lines("M9 3 L18 3 L18 8 L15 21.5 L9 21.5 L10.5 10 L9 9 Z", look::kLineHot);
            const bool trigger = p.source == Source::LeftTrigger || p.source == Source::RightTrigger;
            const bool grip = p.source == Source::LeftGrip || p.source == Source::RightGrip;
            solid(trigger ? "M9 3 L5 9.5 L7.5 11.5 L9 9 Z" : grip ? "M10.2 12 L7 12 L6 18.5 L9.4 18.5 Z" : "M12 1 L17 1 L17 3 L12 3 Z");
            break;
        }
    }
}

// A line's drawing, on a grid of 100 x 60: you from the front or from above, a gun from the side with its barrel to the right. Amber is
// what glows or what it is about, white is the movement.
inline void WordPicture(Kit& kit, const Rect& box, Drawn what) {
    if (!kit.Drawing()) return;
    auto lines = [&](const char* s, Color c, float w = 1.4f) { kit.canvas().Outline(FitShape(MakeShape(s), {100, 60}, box), c, w); };
    auto moves = [&](const char* s) { lines(s, look::kText, 1.8f); };
    auto solid = [&](const char* s) { kit.canvas().Solid(FitShape(MakeShape(s), {100, 60}, box), look::kAmber); };
    constexpr Color base = look::kLineHot;
    constexpr const char* kGun = "M22 16 L80 16 L80 25 L58 25 L58 29 L46 29 L46 25 L38 25 L34 40 L26 40 L29 25 L22 25 Z";
    constexpr const char* kYou = "O50 9 6 M50 15 L50 20 M36 20 L64 20 M40 20 L42 48 L58 48 L60 20 M42 48 L42 58 M58 48 L58 58";
    switch (what) {
        case Drawn::None: break;
        case Drawn::Point:
            lines("M6 25 L46 25 L46 32 L31 32 L31 36 L22 36 L22 32 L18 32 L15 45 L8 45 L11 32 L6 32 Z", base);
            lines("M51 28.5 L56 28.5 M60 28.5 L65 28.5 M69 28.5 L74 28.5", look::kAmber, 1.8f);
            moves("O86 28.5 8 M86 17 L86 23 M86 34 L86 40 M74.5 28.5 L80.5 28.5 M91.5 28.5 L97.5 28.5");
            break;
        case Drawn::Look:  // from above: the head has turned, the AC under it comes after
            lines("M26 38 L74 38 L70 50 L30 50 Z", base);
            lines("O50 43 8 M56.5 38 L63 33 L58.2 43.4", look::kText);
            lines("M66 30 L84 14 M54 30 L58 8", look::kAmber);
            moves("M20 34 C18 18 28 8 42 6 M36.5 2 L42 6 L37.5 11");
            break;
        case Drawn::Boost:
            lines("M54 30 L32 23 L38 30 L32 37 Z", base);
            lines("M6 24 L24 24 M2 30 L22 30 M6 36 L24 36", base);
            moves("M58 26 C68 24 76 18 82 8 M74.5 10 L82 8 L83.5 15.5");
            moves("M58 34 C68 36 76 42 82 52 M74.5 50 L82 52 L83.5 44.5");
            break;
        case Drawn::Step:
            lines("M27 42 L73 42 L92 57 L8 57 Z", base);
            lines("O50 8 5.5 M50 13.5 L50 31 M40 19 L60 19 M50 31 L43 50 M50 31 L57 50", look::kText);
            lines("M66 24 L82 24 M77 19 L82 24 L77 29 M34 24 L18 24 M23 19 L18 24 L23 29", look::kAmber, 1.8f);
            break;
        case Drawn::Swing:
            lines("O24 12 6 M24 18 L24 22 M12 22 L34 22 M15 22 L17 48 L31 48 L33 22 M17 48 L17 58 M31 48 L31 58", base);
            lines("M34 22 L46 30", look::kText, 1.8f);
            solid("M45 28 L72 6 L74.5 8.5 L47.5 31 Z");
            moves("M82 10 C91 22 90 38 80 49 M80.5 41 L80 49 L88 47.5");
            break;
        case Drawn::Holster:  // from behind: the gun lies over the shoulder
            lines(kYou, base);
            lines("M64 20 L78 24 L70 9", look::kText, 1.8f);
            solid("M66 4 L71 7 L58 33 L53 30 Z");
            moves("M84 6 C92 14 92 26 84 34 M85 26.5 L84 34 L91.5 33");
            break;
        case Drawn::Take:
            lines(kYou, base);
            lines("M64 20 L72 34 L67 46", look::kText, 1.8f);  // the arm that reaches
            solid("M63 44 L68 44 L68 54 L63 54 Z");
            lines("M32 44 L37 44 L37 54 L32 54 Z", look::kAmber);
            break;
        case Drawn::Seat:
            lines(kGun, base);
            solid("M47 32 L57 32 L57 48 L47 48 Z");
            moves("M66 52 L66 34 M61 39 L66 34 L71 39");
            break;
        case Drawn::Rack:
            lines(kGun, base);
            lines("M47 29 L57 29 L57 45 L47 45 Z", base);
            solid("M44 9 L62 9 L62 15 L44 15 Z");
            moves("M38 12 L20 12 M25 7 L20 12 L25 17");
            break;
        case Drawn::Quick:
            lines("M22 6 L80 6 L80 15 L58 15 L58 19 L46 19 L46 15 L38 15 L34 30 L26 30 L29 15 L22 15 Z", base);
            solid("M47 40 L57 40 L57 57 L47 57 Z");
            moves("M70 22 L70 42 M65 37 L70 42 L75 37");
            break;
        case Drawn::Roll:
            lines("M22 10 L80 10 L80 19 L58 19 L58 23 L46 23 L46 19 L38 19 L34 34 L26 34 L29 19 L22 19 Z", base);
            solid("M49 36 L59 40 L53 57 L43 53 Z");
            moves("M86 4 C96 8 96 22 86 26 M87.5 19 L86 26 L93 27");
            break;
        case Drawn::Wait:
            lines("M8 24 L58 24 L58 32 L40 32 L40 36 L30 36 L30 32 L22 32 L18 46 L11 46 L14 32 L8 32 Z", base);
            lines("M31 36 L39 36 L39 51 L31 51 Z", look::kAmber);
            moves("O80 30 13 M80 30 L80 21 M80 30 L86 34");
            break;
    }
}

class ControlsPage : public SettingsPage {
public:
    ControlsPage(Host& host, SettingsDesk desk) : SettingsPage(host, std::move(desk)) {}
    const wchar_t* Name() const override { return L"Controls"; }

    void Open() override {
        SettingsPage::Open();
        if (host_.Picture() || !book_.desk().log) return;
        const auto got = std::make_shared<LastGame>();
        host_.Work([got, log = book_.desk().log, game = host_.Where().game] { *got = ReadLastGame(log(game)); },
                   [this, got] {
                       last_ = *got;
                       host_.Redraw();
                   });
    }
    bool Tick() override { return Fly(); }
    void Leave() override {
        learning_ = -1;
        SettingsPage::Leave();
    }
    bool Example(std::wstring_view name) override {
        for (const switches::With w : {switches::With::Gamepad, switches::With::Sticks, switches::With::Keyboard}) {
            const std::string word = switches::kWithWords[static_cast<int>(w)];
            std::wstring same;
            for (const wchar_t c : name) same += static_cast<wchar_t>(c >= L'A' && c <= L'Z' ? c + 32 : c);
            if (same != Wide(word)) continue;
            ini_ = ini::Set(ini::Set({}, switches::kMotionKey, "off"), switches::kWithKey, word);
            const sticks::Device left{{0x231D, 0x0201, 1}, "VKBsim Gladiator EVO L", 0x3F, 32, 1}, right{{0x231D, 0x0200, 1}, "VKBsim Gladiator EVO R", 0x3F, 32, 1};
            live_ = {{left, {}}, {right, {}}};
            return true;
        }
        const int value = name == L"Touch" ? 1 : name == L"Index" ? 2 : name == L"Frame" ? 3 : -1;
        if (value > 0) ini_ = settings::Choose({}, settings::Of(settings::Id::Controllers), parts_, value);
        return value > 0;
    }

    void Show(Kit& kit) override {
        const int with = PlaysWith(book_);
        kit.Title(L"Controls", with >= kGamepad ? L"Hybrid: the game's own controls, one to one, and our VR around them. You aim by looking."
                                                : L"Your hands are your AC's hands: each gun points where you point it.");
        Whose(kit);
        kit.Space(12);
        if (with >= kGamepad) {
            if (with == kSticks) Sticks(kit);
            const auto lines = [&](const wchar_t* head, const WordLine* first, size_t many) {
                kit.Head(head);
                for (size_t i = 0; i < many; ++i) Line(kit, first[i].name, first[i].text, first[i].test);
            };
            if (with == kGamepad) lines(L"With a gamepad", kPad, std::size(kPad));
            else if (with == kSticks) lines(L"With flight sticks", kFly, std::size(kFly));
            else lines(L"With keyboard and mouse", kKeys, std::size(kKeys));
            return;
        }
        kit.Tabs(tab_, {L"Buttons", L"Hands", L"Reload", L"Menus"});
        if (tab_ == 0) Buttons(kit);
        else if (tab_ == 1) Hands(kit);
        else if (tab_ == 2) Reload(kit);
        else Menus(kit);
    }

private:
    // Only pictures and words: ControlsTable.h says why.
    void Whose(Kit& kit) {
        const settings::Setting& s = settings::Of(settings::Id::Controllers);
        const settings::Shown is = book_.Now(settings::Id::Controllers);
        family_ = ShownFamily(is.value, last_);
        const bool hybrid = IsHybrid(book_);
        int mode = hybrid ? 1 : 0;
        if (kit.Drop(kPlayMode, mode, PlayModes(), hybrid ? L"Your settings for motion controls come back with Motion." : L"New here? Begin in Hybrid: the game's own controls, and you aim by looking.")) SetHybrid(book_, mode == 1);
        const int first = hybrid ? kGamepad : 0;
        int picked = PlaysWith(book_) - first;
        if (hybrid != IsHybrid(book_)) return;  // just changed: the list below is the other one's from the next picture on
        kit.Enable(hybrid || !is.off);
        const std::wstring hint = hybrid ? ControllersShort(picked + first, last_)
                                         : is.off ? std::wstring(L"Switched off by hand, by a file in the game's folder.")
                                         : L"Whose buttons this page and the pictures in the game show. " + ControllersShort(picked, last_);
        if (kit.Drop(s.name, picked, ControllerOptions(hybrid), hint, picked > (hybrid ? 0 : 1) ? Mark::Test : Mark::None)) {
            PlayWith(book_, picked + first);
        }
        kit.Enable(true);
    }

    // --- Flight sticks: which are there, what each part of them does, and setting it by moving it ------------------------------------------------
    struct ActWord {
        const wchar_t *name, *ask;
    };
    static constexpr ActWord kActNames[sticks::kActs] = {
        {L"Forward", L"Push it forward now."},     {L"Sideways", L"Push it to the right now."}, {L"Turn", L"Push or twist it to the right now."},
        {L"Right gun", nullptr},                   {L"Left gun", nullptr},                      {L"Right shoulder", nullptr},
        {L"Left shoulder", nullptr},               {L"Jump", nullptr},                          {L"Dodge", nullptr},
        {L"Boost", nullptr},                       {L"Assault boost", nullptr},                 {L"Access", nullptr},
        {L"Target assist", nullptr},               {L"Repair kit", nullptr},                    {L"Scan", nullptr},
        {L"Menu", nullptr}};
    static std::wstring Wide(const std::string& s) {
        std::wstring w;
        for (const char c : s) w += static_cast<unsigned char>(c) < 128 ? static_cast<wchar_t>(c) : L'?';
        return w;
    }
    std::vector<sticks::Device> Devices() const {
        std::vector<sticks::Device> d;
        for (const sticks::Live& l : live_) d.push_back(l.device);
        return d;
    }
    // "Left stick, button 3"
    static std::wstring Say(const sticks::Bind& b, const std::vector<sticks::Device>& devices, const std::array<int, 2>& hands) {
        using sticks::Control;
        if (b.control.kind == Control::None) return L"Not set";
        std::wstring who = L"A stick that is not plugged in";
        for (size_t i = 0; i < devices.size(); ++i)
            if (devices[i].id == b.id) who = static_cast<int>(i) == hands[0] ? L"Left stick" : static_cast<int>(i) == hands[1] ? hands[0] < 0 ? L"Stick" : L"Right stick" : Wide(devices[i].name);
        static constexpr const wchar_t* kAxis[] = {L"sideways", L"forward and back", L"Z axis", L"X turn", L"Y turn", L"twist", L"slider 1", L"slider 2"};
        static constexpr const wchar_t* kWays[] = {L"up", L"right", L"down", L"left"};
        if (b.control.kind == Control::Axis) return who + L", " + kAxis[b.control.index & 7];
        if (b.control.kind == Control::Button) return who + L", button " + std::to_wstring(b.control.index + 1);
        return who + L", hat " + (b.control.index ? std::to_wstring(b.control.index + 1) + L" " : L"") + kWays[b.control.way & 3];
    }
    void Sticks(Kit& kit) {
        const std::vector<sticks::Device> devices = Devices();
        const sticks::Loaded now = sticks::Load(ini_, devices);
        const std::array<int, 2> hands = sticks::Hands(devices, now.swap);
        kit.Head(L"Your sticks");
        if (devices.empty()) kit.Fact(Level::Wait, L"Sticks", L"None found. Plug them in: they show up here by themselves.");
        for (size_t i = 0; i < devices.size(); ++i) {
            const int at = static_cast<int>(i);
            kit.Fact(Level::Good, at == hands[0] ? L"Left" : at == hands[1] ? hands[0] < 0 ? L"Stick" : L"Right" : L"More", devices[i].name.empty() ? L"A stick without a name" : Wide(devices[i].name));
        }
        kit.Space(12);
        kit.Row();
        kit.Enable(hands[0] >= 0);
        if (kit.Button(L"Swap")) Change([&](std::string ini) { return now.swap ? settings::Unset(ini, sticks::kSwapKey) : ini::Set(ini, sticks::kSwapKey, "on"); });
        kit.Enable(true);
        if (kit.Button(L"Default")) {
            learning_ = -1;
            Change([&](std::string ini) {
                for (int a = 0; a < sticks::kActs; ++a) ini = settings::Unset(ini, sticks::KeyOf(static_cast<sticks::Act>(a)));
                return settings::Unset(ini, sticks::kSwapKey);
            });
        }
        kit.EndRow();
        kit.Head(L"What does what", L"Press Set, then move or press what you want on your stick. A point shows what you hold right now.");
        kit.Enable(!devices.empty());
        for (int a = 0; a < sticks::kActs; ++a) {
            const sticks::Act act = static_cast<sticks::Act>(a);
            const bool mine = learning_ == a;
            const std::wstring text = mine ? std::wstring(kActNames[a].ask ? kActNames[a].ask : L"Press it now.") : Say(now.map[static_cast<size_t>(a)], devices, hands) + ((held_ >> a & 1) ? L"  \u25CF" : L"");
            if (kit.Deed(kActNames[a].name, text, mine ? L"Stop" : L"Set")) {
                learning_ = mine ? -1 : a;
                before_ = live_;
                learnBeats_ = 0;
            }
            (void)act;
        }
        kit.Enable(true);
        kit.Space(16);
    }
    // Ten times a second while the page is in view
    bool Fly() {
        if (host_.Picture() || !book_.desk().sticks || PlaysWith(book_) != kSticks) return false;
        std::vector<sticks::Live> now = book_.desk().sticks();
        bool changed = now.size() != live_.size();
        for (size_t i = 0; !changed && i < now.size(); ++i) changed = !(now[i].device.id == live_[i].device.id);
        live_ = std::move(now);
        if (changed) learning_ = -1;
        if (learning_ >= 0) {
            const sticks::Act act = static_cast<sticks::Act>(learning_);
            sticks::Bind b;
            if (sticks::Moved(before_, live_, sticks::WantsAxis(act), &b)) {
                learning_ = -1;
                Change([&](std::string ini) { return ini::Set(ini, sticks::KeyOf(act), sticks::TextOf(b)); });
                changed = true;
            } else if (++learnBeats_ > 150) {   // fifteen seconds: nobody is there
                learning_ = -1;
                changed = true;
            }
        }
        uint32_t held = 0;
        const sticks::Map map = sticks::Load(ini_, Devices()).map;
        for (int a = 0; a < sticks::kActs; ++a)
            if (std::fabs(sticks::Value(map[static_cast<size_t>(a)], live_)) > 0.3f) held |= 1u << a;
        changed |= held != held_;
        held_ = held;
        return changed;
    }

    void Buttons(Kit& kit) {
        kit.Head(L"In a mission");
        const bool swing = So(settings::Id::Sword) == 0;
        for (const ControlLine& c : kControls) {
            const wchar_t* const what = c.button == buttonart::Button::LT && !swing ? L"The weapon in your left arm. A sword strikes" : c.what;
            Line(kit, PressText(c, family_), what, c.test, &c, family_);
        }
        kit.Space(12);
        kit.Say(kNoDrop, look::kDim, Type::Small);
        kit.Space(8);
        kit.Say(ForPlaces(kChangePlaces, family_), look::kDim, Type::Small);
    }

    void Hands(Kit& kit) {
        kit.Head(L"What your body does");
        kit.Space(8);
        std::vector<CardText> cards;
        for (const WordLine& w : kBody) {
            CardText c{w.name, w.text, w.test, w.picture};
            if (w.picture == Drawn::Look) c.text = Looking(w.text);
            if (w.picture == Drawn::Boost && !So(settings::Id::Steer)) c.text = L"Nothing: Steer is off on the Comfort page.";
            if (w.picture == Drawn::Swing && So(settings::Id::Sword) != 0) c.text = L"Nothing: the trigger strikes. Choose Swing on the Combat page to do it yourself.";
            if (w.picture == Drawn::Holster && !So(settings::Id::Holsters)) c.text = L"Nothing: Holsters are off on the Combat page.";
            cards.push_back(std::move(c));
        }
        Deck(kit, cards, kit.Width() < 600 ? 2 : 3);
    }

    // With the angle that is set.
    std::wstring Looking(std::wstring text) const {
        if (!So(settings::Id::Follow)) return L"You see out of your AC's head. It does not turn after you: Follow is off on the Comfort page.";
        const std::wstring normal = std::to_wstring(settings::Look(settings::Of(settings::Id::Angle), parts_, ini_).normal) + L" degrees";
        const size_t at = text.find(normal);
        return at == std::wstring::npos ? text : text.replace(at, normal.size(), std::to_wstring(So(settings::Id::Angle)) + L" degrees");
    }

    void Reload(Kit& kit) {
        if (So(settings::Id::Reload) != 0) {
            kit.Head(L"The game reloads for you");
            kit.Space(8);
            kit.Say(L"Reload is on Auto. Choose Hands on the Combat page to do it yourself.");
            kit.Space(12);
            if (kit.Button(L"Combat")) host_.Go(L"Combat");
            return;
        }
        kit.Head(L"Reload with your hands");
        kit.Space(8);
        kit.Say(kAnEmptyGun);
        kit.Space(12);
        std::vector<CardText> cards;
        for (const WordLine& w : kSteps) cards.push_back({std::to_wstring(cards.size() + 1) + L"   " + w.name, w.text, w.test, w.picture});
        Deck(kit, cards, 3);
        kit.Head(L"Other ways");
        kit.Space(8);
        cards.clear();
        for (const WordLine& w : kWays) cards.push_back({w.name, ForThumbs(w.text, family_), w.test, w.picture});
        Deck(kit, cards, 3);
        kit.Space(8);
        Line(kit, kAlways.name, kAlways.text);
        kit.Space(12);
        kit.Say(kAtHip, look::kDim, Type::Small);
        kit.Head(L"Rather not?");
        kit.Space(8);
        kit.Say(L"Set Reload to Auto on the Combat page, and the game reloads everything. You can do that in the middle of a mission.");
        kit.Space(12);
        if (kit.Button(L"Combat")) host_.Go(L"Combat");
    }

    void Menus(Kit& kit) {
        kit.Head(L"In menus, the garage and briefings");
        for (const WordLine& w : kMenus) Line(kit, w.name, w.text, w.test);
        kit.Head(L"Good to know");
        for (const WordLine& w : kGood) Line(kit, w.name, w.text, w.test);
    }

    int So(settings::Id id) const { return settings::Look(settings::Of(id), parts_, ini_).value; }

    struct CardText {
        std::wstring name, text;
        bool test = false;
        Drawn picture = Drawn::None;
    };

    // Cards with a drawing over their words, `across` beside each other; those on one line are equally high.
    static void Deck(Kit& kit, const std::vector<CardText>& cards, int across) {
        constexpr float kPad = 14;
        const float w = (kit.Width() - look::kGapWide * static_cast<float>(across - 1)) / static_cast<float>(across), in = w - 2 * kPad;
        const float picture = std::round(in * 9 / 16);
        const size_t many = static_cast<size_t>(across);
        auto nameH = [&](const CardText& c) { return kit.canvas().Measure(c.name, Type::Strong, in - (c.test ? kFlask : 0)).h; };
        kit.Grid(across);
        for (size_t first = 0; first < cards.size(); first += many) {
            const size_t last = std::min(cards.size(), first + many);
            float words = 0;
            for (size_t i = first; i < last; ++i) words = std::max(words, nameH(cards[i]) + 4 + kit.canvas().Measure(cards[i].text, Type::Small, in).h);
            for (size_t i = first; i < last; ++i) {
                const CardText& c = cards[i];
                const Rect r = kit.Cell(kPad + picture + 12 + words + kPad);
                kit.canvas().Fill(r, look::kPanel);
                kit.canvas().Frame(r, look::kLine);
                const float x = r.x + kPad, name = nameH(c);
                float y = r.y + kPad;
                WordPicture(kit, {x, y, in, picture}, c.picture);
                y += picture + 12;
                if (c.test) kit.Flask({x, y + 2, 16, 16});
                const float left = c.test ? kFlask : 0;
                kit.Write(c.name, Type::Strong, {x + left, y, in - left, name}, look::kText, Align::Left, true);
                y += name + 4;
                kit.Write(c.text, Type::Small, {x, y, in, r.Bottom() - y}, look::kDim, Align::Left, true);
            }
        }
        kit.EndGrid();
    }

    // What you do at the left, with the buttons' pictures before it if there are some, and what it does at the right.
    static void Line(Kit& kit, const std::wstring& name, const std::wstring& text, bool test = false, const ControlLine* control = nullptr,
                     buttonart::Family family = buttonart::Family::Touch) {
        const float icons = control ? 72.0f : 0.0f, left = std::floor(std::min(control ? 280.0f : 212.0f, kit.Width() * 0.42f));
        const float nameW = left - icons - look::kGap, flask = test ? kFlask : 0, textW = kit.Width() - left - flask;
        const float nameH = kit.canvas().Measure(name, Type::Strong, nameW).h, textH = kit.canvas().Measure(text, Type::Body, textW).h;
        const Rect r = kit.Area(std::ceil(std::max({control ? 38.0f : 42.0f, nameH + 16, textH + 16})));
        const float mid = r.y + r.h / 2;
        if (control) {
            const buttonart::Press first = buttonart::PressFor(control->button, buttonart::Context::Play);
            if (control->join == Join::One) {
                PressPicture(kit, {r.x + 17, mid - 13, 26, 26}, first, family);
            } else {
                PressPicture(kit, {r.x, mid - 13, 26, 26}, first, family);
                PressPicture(kit, {r.x + 34, mid - 13, 26, 26}, buttonart::PressFor(control->second, buttonart::Context::Play), family);
            }
        }
        kit.Write(name, Type::Strong, {r.x + icons, mid - nameH / 2, nameW, nameH}, look::kText, Align::Left, true);
        if (test) kit.Flask({r.x + left, mid - 8, 16, 16});
        kit.Write(text, Type::Body, {r.x + left + flask, mid - textH / 2, textW, textH}, look::kDim, Align::Left, true);
        kit.canvas().Fill({r.x, r.Bottom() - look::kHair, r.w, look::kHair}, look::kLineSoft);
    }

    static constexpr float kFlask = 24;
    int tab_ = 0;
    std::vector<sticks::Live> live_, before_;  // the flight sticks now, and as they were when Set was pressed
    int learning_ = -1, learnBeats_ = 0;       // which act waits for a movement
    uint32_t held_ = 0;                        // a bit for each act that is held now
    buttonart::Family family_ = buttonart::Family::Touch;  // whose words, in this run of Show
    LastGame last_;
};

}  // namespace rv::ui
