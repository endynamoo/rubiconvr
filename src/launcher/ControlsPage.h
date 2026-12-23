#pragma once

// The Controls page: what each button of the VR controllers does in a mission, what your hands do, and the reload in three steps.
// Which button it is comes from the mod's own mapping (ui/ButtonArt.h PressFor, docs/BUTTONS.md), so the page cannot say another one than
// the game gets. No Windows code: launcher_settings_selftest.

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>

#include "launcher/Page.h"
#include "launcher/Settings.h"
#include "launcher/SettingsPages.h"
#include "ui/ButtonArt.h"

namespace rv::ui {

// One line of the table: the game's button for it, and what it does.
struct ControlLine {
    buttonart::Button button;
    const wchar_t* what;
};
inline constexpr ControlLine kControls[] = {
    {buttonart::Button::LStick, L"Move"},
    {buttonart::Button::RLeftRight, L"Turn"},
    {buttonart::Button::LT, L"Left arm weapon"},
    {buttonart::Button::RT, L"Right arm weapon"},
    {buttonart::Button::LB, L"Left shoulder weapon"},
    {buttonart::Button::RB, L"Right shoulder weapon"},
    {buttonart::Button::A, L"Jump; hold it to rise"},
    {buttonart::Button::X, L"Quick boost, to dodge"},
    {buttonart::Button::B, L"Boost on or off"},
    {buttonart::Button::Y, L"Access; hold it for shift control"},
    {buttonart::Button::L3, L"Assault boost: look up to climb, down to dive"},
    {buttonart::Button::R3, L"Target assist"},
    {buttonart::Button::DUp, L"Repair kit"},
    {buttonart::Button::DDown, L"Scan"},
    {buttonart::Button::Menu, L"Menu"},
};

// "Left trigger", "Right stick up", "Click left stick".
inline std::wstring PressText(const buttonart::Press& p) {
    using padmap::Source;
    std::wstring s;
    switch (p.source) {
        case Source::LeftStick: s = L"Left stick"; break;
        case Source::RightStick: s = L"Right stick"; break;
        case Source::LeftTrigger: s = L"Left trigger"; break;
        case Source::RightTrigger: s = L"Right trigger"; break;
        case Source::LeftGrip: s = L"Left grip"; break;
        case Source::RightGrip: s = L"Right grip"; break;
        case Source::A: s = L"A"; break;
        case Source::B: s = L"B"; break;
        case Source::X: s = L"X"; break;
        case Source::Y: s = L"Y"; break;
        case Source::Menu: s = L"Menu, left hand"; break;
        case Source::LeftStickClick: s = L"Click left stick"; break;
        case Source::RightStickClick: s = L"Click right stick"; break;
        case Source::LeftThumbRest: s = L"Left thumb rest"; break;
        case Source::RightThumbRest: s = L"Right thumb rest"; break;
    }
    if (p.way == buttonart::kUp) s += L" up";
    if (p.way == buttonart::kDown) s += L" down";
    if (p.way == buttonart::kLeftRight) s += L" sideways";
    return p.bound ? s : L"Nothing yet";
}

// Its picture out of thin lines, as the launcher draws everything: a letter in a ring, a stick from above, the handle from the side with the
// part lit that you press.
inline void PressPicture(Kit& kit, const Rect& box, const buttonart::Press& p) {
    using padmap::Source;
    if (!kit.Drawing() || !p.bound) return;
    auto lines = [&](const char* shape, Color color, float width = 1.4f) { kit.canvas().Outline(FitShape(MakeShape(shape), {24, 24}, box), color, width); };
    auto solid = [&](const char* shape) { kit.canvas().Solid(FitShape(MakeShape(shape), {24, 24}, box), look::kAmber); };
    switch (p.source) {
        case Source::A: case Source::B: case Source::X: case Source::Y: {
            lines("O12 12 10", look::kLineHot);
            const wchar_t* const letter = p.source == Source::A ? L"A" : p.source == Source::B ? L"B" : p.source == Source::X ? L"X" : L"Y";
            kit.canvas().Text(letter, Type::Button, box, look::kText, Align::Center);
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
        case Source::Menu: lines("M5 7.5 L19 7.5 M5 12 L19 12 M5 16.5 L19 16.5", look::kText); break;
        default: {  // the handle from the side; the front of it is to the left
            lines("M9 3 L18 3 L18 8 L15 21.5 L9 21.5 L10.5 10 L9 9 Z", look::kLineHot);
            const bool trigger = p.source == Source::LeftTrigger || p.source == Source::RightTrigger;
            const bool grip = p.source == Source::LeftGrip || p.source == Source::RightGrip;
            solid(trigger ? "M9 3 L5 9.5 L7.5 11.5 L9 9 Z" : grip ? "M10.2 12 L7 12 L6 18.5 L9.4 18.5 Z" : "M12 1 L17 1 L17 3 L12 3 Z");
            break;
        }
    }
}

class ControlsPage : public SettingsPage {
public:
    ControlsPage(Host& host, SettingsDesk desk) : SettingsPage(host, std::move(desk)) {}
    const wchar_t* Name() const override { return L"Controls"; }

    void Show(Kit& kit) override {
        kit.Title(L"Controls", L"Your hands are your AC's hands: each gun points where you point it.");
        kit.Tabs(tab_, {L"Buttons", L"Hands", L"Reload"});
        if (tab_ == 0) Buttons(kit);
        else if (tab_ == 1) Hands(kit);
        else Reload(kit);
    }

private:
    void Buttons(Kit& kit) {
        kit.Head(L"In a mission");
        for (const ControlLine& c : kControls) {
            const buttonart::Press p = buttonart::PressFor(c.button, buttonart::Context::Play);
            Line(kit, c.what, PressText(p), &p);
        }
        kit.Head(L"In menus");
        kit.Space(8);
        kit.Say(L"The left stick chooses, A is OK and B is back. The other letters are as the game writes them.");
        kit.Space(8);
        kit.Say(L"On an Index, the left hand's A and B are X and Y, and Menu is a firm press on the left trackpad. Dropping a weapon has no button yet.",
                look::kDim, Type::Small);
    }

    void Hands(Kit& kit) {
        kit.Head(L"What your hands do");
        const bool swing = So(settings::Id::Sword) == 0, holsters = So(settings::Id::Holsters) != 0, hands = So(settings::Id::Reload) == 0;
        Line(kit, L"Sword", swing ? L"Pull the trigger: it comes out. Swing it at an enemy to strike. Pull again to put it away."
                                  : L"Pull the trigger: the game strikes for you.");
        Line(kit, L"Holsters", holsters ? L"Reach back over your shoulder and squeeze the grip to stow the weapon in that hand. The same again draws it."
                                        : L"Off. You switch them on on the Combat page.");
        if (hands) {
            Line(kit, L"Empty gun", L"Its magazine falls out, and one glows at each of your hips. See Reload.");
            Line(kit, L"Half empty", L"Rest your thumb and roll the gun sharply to one side: the magazine falls out, and its rounds are not lost.");
        } else {
            Line(kit, L"Reload", L"The game reloads for you.");
        }
        if (So(settings::Id::Follow)) Line(kit, L"Looking", L"Look far enough to the side and your AC turns with you.");
    }

    void Reload(Kit& kit) {
        if (So(settings::Id::Reload) != 0) {
            kit.Head(L"The game reloads for you");
            kit.Space(8);
            kit.Say(L"Reload is on Auto. Choose Hands on the Combat page to put the magazines in yourself.");
            kit.Space(12);
            if (kit.Button(L"Combat")) host_.Go(L"Combat");
            return;
        }
        struct Step {
            const wchar_t *name, *text;
        };
        static constexpr Step kSteps[] = {
            {L"Take", L"A magazine glows at each hip. Reach there with your other hand and squeeze the grip."},
            {L"Bring", L"Hold on and bring it to the empty gun. Close to it, it is pulled into place."},
            {L"Seat", L"It goes in by itself. Slam it in, and you get some rounds more."},
        };
        kit.Head(L"A gun is empty: three steps");
        kit.Space(8);
        kit.Grid(3);
        for (int i = 0; i < 3; ++i) {
            const Step& s = kSteps[i];
            const float inner = (kit.Width() - 2 * look::kGapWide) / 3 - 28;
            const Rect r = kit.Cell(56 + kit.canvas().Measure(s.text, Type::Small, inner).h + kPicture + 28);
            kit.canvas().Fill(r, look::kPanel);
            kit.canvas().Frame(r, look::kLine);
            const Rect in = r.Inset(14);
            Picture(kit, {in.x, in.y, in.w, kPicture}, i);
            kit.Write(std::to_wstring(i + 1), Type::Big, {in.x, in.y + kPicture, 28, 48}, look::kAmber);
            kit.Write(s.name, Type::Strong, {in.x + 34, in.y + kPicture + 14, in.w - 34, 22}, look::kText);
            kit.Write(s.text, Type::Small, {in.x, in.y + kPicture + 52, in.w, in.Bottom() - in.y - kPicture - 48}, look::kDim, Align::Left, true);
        }
        kit.EndGrid();
        kit.Head(L"The quick way");
        kit.Space(8);
        kit.Say(L"Squeeze the grip and bring the empty gun itself down onto the glowing magazine at your hip. It goes in, without the extra rounds.");
        kit.Head(L"Not for you?");
        kit.Space(8);
        kit.Say(L"Choose Auto on the Combat page and the game reloads for you, also in the middle of a mission.");
        kit.Space(12);
        if (kit.Button(L"Combat")) host_.Go(L"Combat");
    }

    static constexpr float kPicture = 96;

    // You from the front, to the hips; the gun and the magazine from the side.
    static void Picture(Kit& kit, const Rect& box, int step) {
        if (!kit.Drawing()) return;
        auto lines = [&](const char* s, Color c, float w = 1.4f) { kit.canvas().Outline(FitShape(MakeShape(s), {100, 60}, box), c, w); };
        auto solid = [&](const char* s) { kit.canvas().Solid(FitShape(MakeShape(s), {100, 60}, box), look::kAmber); };
        if (step == 0) {
            lines("O50 9 6 M50 15 L50 20 M36 20 L64 20 M40 20 L42 48 L58 48 L60 20 M42 48 L42 58 M58 48 L58 58", look::kLineHot);
            lines("M64 20 L72 34 L67 46", look::kText, 1.8f);  // the arm that reaches
            solid("M63 44 L68 44 L68 54 L63 54 Z");
            lines("M32 44 L37 44 L37 54 L32 54 Z", look::kAmber);
        } else {
            const bool in = step == 2;
            lines("M22 16 L80 16 L80 25 L58 25 L58 29 L46 29 L46 25 L38 25 L34 40 L26 40 L29 25 L22 25 Z", look::kLineHot);
            if (in) {
                solid("M47 25 L57 25 L57 45 L47 45 Z");
                lines("M52 58 L52 49 M48 53 L52 49 L56 53", look::kText, 1.8f);
            } else {
                solid("M66 38 L76 41 L70 57 L60 54 Z");
                lines("M62 44 C58 42 55 39 53 34 M49.5 37.5 L52.6 33 L57 35.8", look::kText, 1.8f);
            }
        }
    }

    int So(settings::Id id) const { return settings::Look(settings::Of(id), parts_, ini_).value; }

    // A name at the left, with a button's picture before it if there is one, and what it is at the right.
    static void Line(Kit& kit, std::wstring_view name, const std::wstring& text, const buttonart::Press* press = nullptr) {
        const float left = press ? 224.0f : 132.0f, wide = kit.Width() - left - look::kGap;
        const float textH = kit.canvas().Measure(press ? name : std::wstring_view(text), Type::Body, wide).h;
        const Rect r = kit.Area(std::max(press ? 38.0f : 44.0f, textH + 18));
        const float mid = r.y + r.h / 2;
        if (press) {
            PressPicture(kit, {r.x, mid - 13, 26, 26}, *press);
            kit.Write(text, Type::Strong, {r.x + 40, mid - 11, left - 40, 22}, look::kText);
            kit.Write(name, Type::Body, {r.x + left + look::kGap, mid - textH / 2, wide, textH}, look::kDim, Align::Left, true);
        } else {
            kit.Write(name, Type::Strong, {r.x, mid - 11, left, 22}, look::kText);
            kit.Write(text, Type::Body, {r.x + left + look::kGap, mid - textH / 2, wide, textH}, look::kDim, Align::Left, true);
        }
        kit.canvas().Fill({r.x, r.Bottom() - look::kHair, r.w, look::kHair}, look::kLineSoft);
    }

    int tab_ = 0;
};

}  // namespace rv::ui
