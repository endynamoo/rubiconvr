#pragma once

// What the Controls page says, line by line. The same words as CONTROLS.md, the guide on the project's front page: settings_pages_selftest
// reads that file and holds the two together, both ways, so change them together. Which button of the controllers it is comes from the mod's
// own mapping (ui/ButtonArt.h PressFor), so neither can name another one than the game gets.

//
// Whose buttons: the words above are Touch's. The player may choose other controllers (Settings.h Controllers), or OpenXR names them; then the
// buttons are called what they are called there (PressText with a family, and CONTROLS.md's "On other controllers"). That changes these words and
// the pictures the game shows (ui/IconFind.h `buttons`), and nothing else. The bindings are not touched by it, on purpose: every set is always
// offered to the headset's software (xr/XrBindings.h), which takes the one for the controllers that are really there. Offering only the chosen
// set would win nothing, and a wrong choice would leave the player without any buttons.

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "launcher/Kit.h"
#include "launcher/SettingsBook.h"
#include "ui/ButtonArt.h"

namespace rv::ui {

// How two presses on one line belong together.
enum class Join { One, Either, Together };

// A line of the buttons: the game's button for it, and what it does. `test`: built, not tried in the headset yet.
struct ControlLine {
    buttonart::Button button;
    const wchar_t* what;
    bool test = false;
    Join join = Join::One;
    buttonart::Button second = buttonart::Button::Count;
};
inline constexpr ControlLine kControls[] = {
    {buttonart::Button::LStick, L"Move. Pulled back, you walk backwards and keep facing forward"},
    {buttonart::Button::RLeftRight, L"Turn"},
    {buttonart::Button::DUp, L"Repair kit. Push it straight up from the middle and hold it for a moment"},
    {buttonart::Button::DDown, L"Scan"},
    {buttonart::Button::RT, L"The weapon in your right arm"},
    {buttonart::Button::LT, L"The weapon in your left arm. With a sword: draw it, or put it away"},
    {buttonart::Button::RB, L"The right and the left shoulder weapon. They hit where you look", false, Join::Either, buttonart::Button::LB},
    {buttonart::Button::A, L"Jump; hold it to rise"},
    {buttonart::Button::X, L"Dodge: a quick boost the way your left stick points"},
    {buttonart::Button::B, L"Boost on or off"},
    {buttonart::Button::Y, L"Access; hold it for shift control"},
    {buttonart::Button::L3, L"Assault boost"},
    {buttonart::Button::R3, L"Target assist"},
    {buttonart::Button::L3, L"Core expansion, once you have one", false, Join::Together, buttonart::Button::Y},
    {buttonart::Button::Menu, L"The game's menu"},
};

// A line of words. `picture`: which drawing goes with it (ControlsPage.h), for the lines that have a card.
enum class Drawn { None, Point, Look, Boost, Step, Swing, Holster, Take, Seat, Rack, Quick, Roll, Wait };
struct WordLine {
    const wchar_t *name, *text;
    bool test = false;
    Drawn picture = Drawn::None;
};
inline constexpr WordLine kBody[] = {
    {L"Point your hands", L"Your AC's arms follow them, and each gun shoots where you point it", false, Drawn::Point},
    {L"Look around", L"You see out of your AC's head. Look more than about 15 degrees to the side and your AC turns after you", false, Drawn::Look},
    {L"Look up or down in an assault boost", L"You climb or dive", false, Drawn::Boost},
    {L"Step around your room", L"Your view moves with you", false, Drawn::Step},
    {L"Swing or stab with the sword drawn",
     L"One strike, where the blade goes: cut with it, or drive it straight ahead. At an enemy in range the swing carries you all the way there; the harder you swing, the harder the push. "
     L"Drawing it costs nothing, the swing does",
     false, Drawn::Swing},
    {L"Reach back over your shoulder and squeeze the grip", L"Stows the weapon in that hand on your back. The same again draws it", false, Drawn::Holster},
};
inline constexpr WordLine kSteps[] = {
    {L"Take", L"Reach to a hip with your other hand and hold the grip.", false, Drawn::Take},
    {L"Seat", L"Bring the magazine to the gun. Close to it, it is pulled into place. Slam it in and you get extra rounds.", false, Drawn::Seat},
    {L"Rack", L"The part on top of the gun glows. Take it with the grip, pull it back and let go.", false, Drawn::Rack},
};
inline constexpr WordLine kWays[] = {
    {L"The quick way", L"Bring the empty gun down onto the magazine at your hip, no button needed. No extra rounds.", false, Drawn::Quick},
    {L"Not empty yet?",
     L"Rest your thumb on the thumbrest and roll the gun sharply to one side: its magazine falls out, and the rounds are not lost.", false, Drawn::Roll},
    {L"No hand free?", L"After about 15 seconds the game loads the gun for you.", true, Drawn::Wait},
};
inline constexpr WordLine kAlways = {L"Single shots, energy weapons and shoulder weapons", L"Are always loaded by the game."};
inline constexpr wchar_t kAtHip[] = L"At a hip, the grip takes a magazine only while one is needed. Everywhere else it fires your shoulder weapon.";
inline constexpr wchar_t kAnEmptyGun[] = L"An empty gun throws its magazine out, and a magazine glows orange at each of your hips.";

inline constexpr WordLine kMenus[] = {
    {L"Left stick", L"Choose"},
    {L"A", L"OK"},
    {L"B", L"Back"},
    {L"X, Y, grips, triggers, stick clicks",
     L"What the game writes on the screen for the same button of a gamepad (grips are LB and RB, triggers LT and RT)"},
};
inline constexpr wchar_t kNoDrop[] = L"Dropping a weapon has no button yet.";
inline constexpr wchar_t kChangePlaces[] =
    L"The game still draws a gamepad's buttons. In a mission two of them change places: where it writes X (quick boost) you press B, and where it "
    L"writes B (boost) you press X. Its D-pad up and down are your right stick up and down.";
inline constexpr WordLine kGood[] = {
    {L"The view sits off to one side?", L"Recentre with your headset's own button."},
    {L"Valve Index", L"The left hand's A and B are X and Y, and Menu is a firm press on the left trackpad.", true},
    {L"Steam Frame",
     L"A, B, X and Y are where they are written, on the right controller; X and Y are also down and up on the left D-pad. "
     L"Menu is the View button. To drop a magazine that is not empty, hold the bumper instead of the thumbrest.", true},
    {L"Other controllers", L"Work as far as your OpenXR software translates them to Touch.", true},
    {L"New here?", L"Begin in Hybrid, your play mode on the front page: the game's own controls, and you aim by looking."},
};

// Hybrid: all of the page.
inline constexpr WordLine kPad[] = {
    {L"Look", L"Your guns and shoulder weapons shoot where you look, in the middle of the display"},
    {L"Look to the side", L"Your AC turns after you"},
    {L"Left stick", L"You walk, and forward is where you look"},
    {L"Right stick", L"Turns your AC. On your VR controllers, up is the repair kit and down is the scan"},
    {L"Every other button", L"Does what the game writes on the screen, and you can change it in the game's own options"},
    {L"Reload", L"An empty gun loads by itself, as in the game"},
    {L"Sword", L"Strikes with its trigger, as in the game"},
    {L"Your VR controllers", L"Are the gamepad, each button as it is written"},
    {L"An Xbox pad", L"Works too, also beside them", true},
};
// ... with flight sticks: what each part of them does is on the page above it, for the sticks that are there
inline constexpr WordLine kFly[] = {
    {L"Look", L"Your guns and shoulder weapons shoot where you look, in the middle of the display", true},
    {L"Look to the side", L"Your AC turns after you", true},
    {L"Left stick", L"You walk, and forward is where you look. The left weapons are on it", true},
    {L"Right stick", L"Turns your AC. The right weapons are on it", true},
    {L"One stick only", L"Walks, and its twist turns your AC", true},
    {L"In a menu", L"The left stick chooses, Jump is OK, and Boost goes back", true},
    {L"Pedals and throttles", L"Do nothing until you set them", true},
};
// ... with keyboard and mouse
inline constexpr WordLine kKeys[] = {
    {L"Look", L"Your guns and shoulder weapons shoot where you look, in the middle of the display", true},
    {L"Look to the side", L"Your AC turns after you", true},
    {L"Mouse", L"Turns your AC to the left and right. Up and down is your head", true},
    {L"Keys and mouse buttons", L"Are the game's own, and you can change them in its options", true},
    {L"The game's window", L"Has to be in front on your monitor, or it hears no key", true},
};

// --- Whose buttons --------------------------------------------------------------------------------------------------------------------------

// The controllers whose words are shown. Auto: those of the last game, and Touch before there was one.
inline buttonart::Family ShownFamily(int choice, const LastGame& last) {
    using buttonart::Family;
    const Family f = choice == 1 ? Family::Touch : choice == 2 ? Family::Index : choice == 3 ? Family::Frame : last.controllers ? last.family : Family::Touch;
    return f == Family::Index || f == Family::Frame ? f : Family::Touch;  // the others have no words of their own
}

// In the order of Settings.h's Controllers, and after them SettingsBook.h's kGamepad, kSticks and kKeyboard.
inline std::vector<Option> ControllerOptions(bool hybrid) {
    if (hybrid)
        return {{L"Gamepad", L"Your VR controllers as one, or an Xbox pad."},
                {L"Sticks", L"Flight sticks: one for each hand, or a single one.", true},
                {L"Keyboard", L"Keyboard and mouse.", true}};
    return {{L"Auto", L"What your headset's software says."},
            {L"Touch", L"Meta's, and most others."},
            {L"Index", L"Valve Index.", true},
            {L"Frame", L"Steam Frame.", true}};
}
inline constexpr const wchar_t* kPlayMode = L"Play mode";
inline std::vector<Option> PlayModes() {
    return {{L"Motion", L"For advanced pilots. Your hands are your AC's arms: you aim, reload and swing the sword yourself."}, {L"Hybrid", L"Best to begin with. The game's own controls, one to one, in full VR: you aim by looking."}};
}
// What sits where, for the small line under the choice.
inline std::wstring ControllersShort(int choice, const LastGame& last) {
    switch (choice) {
        case 1: return L"A and B right, X and Y left.";
        case 2: return L"X and Y are the left A and B.";
        case 3: return L"X and Y right, and left D-pad.";
        case kGamepad: return L"Your VR controllers, or an Xbox pad.";
        case kSticks: return L"One for each hand, or a single one.";
        case kKeyboard: return L"Keep the game's window in front.";
        default: break;
    }
    if (!last.controllers) return L"As your headset says.";
    const buttonart::Family f = ShownFamily(0, last);
    return std::wstring(f == buttonart::Family::Index ? L"Index" : f == buttonart::Family::Frame ? L"Frame" : L"Touch") + L", as your headset says.";
}

// What a button of Touch's is called on the others; null: the same as on Touch. `among`: beside another one.
inline const wchar_t* OtherName(padmap::Source s, buttonart::Family f, bool among) {
    using padmap::Source;
    if (f == buttonart::Family::Index) {
        switch (s) {
            case Source::A: return among ? L"right A" : L"A, on the right controller";
            case Source::B: return among ? L"right B" : L"B, on the right controller";
            case Source::X: return among ? L"left A" : L"A, on the left controller";
            case Source::Y: return among ? L"left B" : L"B, on the left controller";
            case Source::Menu: return L"Press the left trackpad firmly";
            case Source::LeftThumbRest: case Source::RightThumbRest: return L"Trackpad";
            default: return nullptr;
        }
    }
    if (f == buttonart::Family::Frame) {
        switch (s) {
            case Source::X: return among ? L"X" : L"X, or down on the left D-pad";
            case Source::Y: return among ? L"Y" : L"Y, or up on the left D-pad";
            case Source::Menu: return L"View, on the left controller";
            case Source::LeftThumbRest: case Source::RightThumbRest: return L"Bumper";
            default: return nullptr;
        }
    }
    return nullptr;
}
// A sentence that names the thumbrest, for controllers that have none.
inline std::wstring ForThumbs(std::wstring text, buttonart::Family f) {
    const std::wstring rest = L"Rest your thumb on the thumbrest";
    const size_t at = text.find(rest);
    if (at == std::wstring::npos || f == buttonart::Family::Touch) return text;
    return text.replace(at, rest.size(), f == buttonart::Family::Index ? L"Rest your thumb on the trackpad" : L"Hold the bumper");
}

// kChangePlaces names two of Touch's letters.
inline std::wstring ForPlaces(std::wstring text, buttonart::Family f) {
    if (f != buttonart::Family::Index) return text;  // a Frame has the same letters
    for (const auto& [touch, index] : {std::pair<std::wstring_view, std::wstring_view>{L"you press B,", L"you press the right B,"}, {L"you press X.", L"you press the left A."}}) {
        if (const size_t at = text.find(touch); at != std::wstring::npos) text.replace(at, touch.size(), index);
    }
    return text;
}

// "Left trigger", "Right stick up", "Click the left stick"; `among`: beside another one, "Left stick click".
inline std::wstring PressText(const buttonart::Press& p, bool among = false, buttonart::Family family = buttonart::Family::Touch) {
    using padmap::Source;
    if (const wchar_t* other = OtherName(p.source, family, among); other && p.bound) return other;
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
        case Source::Menu: s = L"Menu, on the left controller"; break;
        case Source::LeftStickClick: s = among ? L"Left stick click" : L"Click the left stick"; break;
        case Source::RightStickClick: s = among ? L"Right stick click" : L"Click the right stick"; break;
        case Source::LeftThumbRest: s = L"Left thumbrest"; break;
        case Source::RightThumbRest: s = L"Right thumbrest"; break;
    }
    if (p.way == buttonart::kUp) s += L" up";
    if (p.way == buttonart::kDown) s += L" down";
    if (p.way == buttonart::kLeftRight) s += L", sideways";
    return p.bound ? s : L"Nothing yet";
}
inline std::wstring PressText(const ControlLine& c, buttonart::Family family = buttonart::Family::Touch) {
    const buttonart::Press first = buttonart::PressFor(c.button, buttonart::Context::Play);
    if (c.join == Join::One) return PressText(first, false, family);
    std::wstring second = PressText(buttonart::PressFor(c.second, buttonart::Context::Play), true, family);
    if (c.join == Join::Together) return PressText(first, true, family) + L" and " + second + L" together";
    second[0] = static_cast<wchar_t>(second[0] | 0x20);  // "Right grip, left grip"
    return PressText(first, true, family) + L", " + second;
}

}  // namespace rv::ui
