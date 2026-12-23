// The VR controllers' buttons in place of the Xbox ones (src/ui/ButtonArt.h, docs/BUTTONS.md): what the player presses for a button of
// the game's, held against the way a press really goes (input/PadMap.h Map, then input/PlayButtons.h), and the pictures: all there, all
// different, readable on black and on white. Run: build\bin\button_art_selftest.exe
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "ui/ButtonArt.h"
#include "xr/XrBindings.h"

using namespace rv::buttonart;
namespace pm = rv::padmap;

namespace {
int g_failures = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

constexpr Button All(int i) { return static_cast<Button>(i); }

// The controllers with one thing pressed.
pm::VrControls Pressed(pm::Source s) {
    pm::VrControls c;
    switch (s) {
        case pm::Source::LeftStick: c.lx = 1; break;
        case pm::Source::RightStick: c.rx = 1; break;
        case pm::Source::LeftTrigger: c.leftTrigger = 1; break;
        case pm::Source::RightTrigger: c.rightTrigger = 1; break;
        case pm::Source::LeftGrip: c.leftGrip = 1; break;
        case pm::Source::RightGrip: c.rightGrip = 1; break;
        case pm::Source::A: c.a = true; break;
        case pm::Source::B: c.b = true; break;
        case pm::Source::X: c.x = true; break;
        case pm::Source::Y: c.y = true; break;
        case pm::Source::Menu: c.menu = true; break;
        case pm::Source::LeftStickClick: c.leftStickClick = true; break;
        case pm::Source::RightStickClick: c.rightStickClick = true; break;
        case pm::Source::LeftThumbRest: c.leftRest = true; break;
        case pm::Source::RightThumbRest: c.rightRest = true; break;
    }
    return c;
}

struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> px;
    bool there = false;
    const uint8_t* At(int x, int y) const { return &px[static_cast<size_t>(y * w + x) * 4]; }
    // Its brightness over a ground.
    float On(int x, int y, float ground) const {
        const uint8_t* p = At(x, y);
        const float a = static_cast<float>(p[3]) / 255.0f;
        return static_cast<float>(p[0]) / 255.0f * a + ground * (1 - a);
    }
};
Image Draw(Button b, Context c, Family f, int w, int h, bool backed = true) {
    Image i;
    i.w = w;
    i.h = h;
    i.px.assign(static_cast<size_t>(w * h) * 4, 0xCD);
    i.there = Render(b, c, f, w, h, i.px.data(), static_cast<size_t>(w) * 4, backed);
    return i;
}

// The share of the square that differs clearly between two pictures, as they look on `ground`.
float Differs(const Image& a, const Image& b, float ground) {
    int n = 0;
    for (int y = 0; y < a.h; ++y)
        for (int x = 0; x < a.w; ++x) n += std::fabs(a.On(x, y, ground) - b.On(x, y, ground)) > 0.3f;
    return static_cast<float>(n) / static_cast<float>(a.w * a.h);
}
}  // namespace

int main() {
    // --- What is pressed ---
    {
        bool same = true;
        int seen = 0;
        for (int i = 0; i < kButtons; ++i) {
            for (const Context c : {Context::Menu, Context::Play}) {
                const Button b = All(i);
                const uint16_t bit = PadBit(b);
                const Press p = PressFor(b, c);
                if (!p.bound || !bit || IsDPad(b)) continue;
                pm::PlayButtons change;
                const pm::XPad pad = pm::Map(Pressed(p.source), 0);
                same = same && change.Step(pad.buttons, c == Context::Play) == bit;
                ++seen;
            }
        }
        Check(same && seen == 18, "pressing what the picture shows gives the game that very button, in a menu and in play");
        const pm::XPad left = pm::Map(Pressed(PressFor(Button::LT, Context::Play).source), 0), right = pm::Map(Pressed(PressFor(Button::RT, Context::Play).source), 0);
        Check(left.leftTrigger == 255 && !left.rightTrigger && right.rightTrigger == 255 && !right.leftTrigger, "... and that very trigger");
        const pm::XPad ls = pm::Map(Pressed(PressFor(Button::LUp, Context::Play).source), 0), rs = pm::Map(Pressed(PressFor(Button::RLeft, Context::Menu).source), 0);
        Check(ls.lx && !ls.rx && rs.rx && !rs.lx, "... and that very stick");
    }
    Check(PressFor(Button::X, Context::Play).source == pm::Source::B && PressFor(Button::B, Context::Play).source == pm::Source::X,
          "in play the game's X (quick boost) is the player's B, its B (boost) the player's X");
    Check(PressFor(Button::X, Context::Menu).source == pm::Source::X && PressFor(Button::B, Context::Menu).source == pm::Source::B, "in a menu both are themselves");
    Check(PressFor(Button::LB, Context::Play).source == pm::Source::LeftGrip && PressFor(Button::R3, Context::Play).source == pm::Source::RightStickClick,
          "LB is the left grip, R3 a click of the right stick");
    Check(PressFor(Button::LUp, Context::Play).way == kUp && PressFor(Button::RLeftRight, Context::Play).way == kLeftRight && PressFor(Button::LStick, Context::Play).way == kNoWay,
          "a stick's way is kept");
    {
        const Press menu = PressFor(Button::DDown, Context::Menu);
        Check(menu.bound && menu.source == pm::Source::LeftStick && menu.way == kDown, "in a menu the left stick does the D-pad's work");
        bool none = !PressFor(Button::View, Context::Menu).bound && !PressFor(Button::View, Context::Play).bound;
        for (const Button b : {Button::DPad, Button::DLeft, Button::DRight, Button::DLeftRight}) none = none && !PressFor(b, Context::Play).bound;
        Check(none, "nothing on the controllers reaches the D-pad's left and right in play, or View");
        bool same = true;
        for (const auto& [b, y] : {std::pair{Button::DUp, 1.0f}, {Button::DDown, -1.0f}}) {
            const Press p = PressFor(b, Context::Play);
            pm::StickDpad stick;
            uint16_t given = 0;
            for (int t = 0; t < 120; t += 8) given = static_cast<uint16_t>(given | stick.Step(0, t < 16 ? 0 : y, false, true, 1000 + t).buttons);
            same = same && p.bound && p.source == pm::Source::RightStick && p.way == (y > 0 ? kUp : kDown) && given == PadBit(b);
        }
        Check(same, "in play the D-pad's up and down are the right stick's, and pushing it there gives the game that very button");
        // As soon as the layout has one, the picture is there.
        const pm::Row mine[] = {{pm::Source::Y, pm::Target::Button, pm::kDpadUp}};
        Check(PressFor(Button::DUp, Context::Play, mine, 1).source == pm::Source::Y && !PressFor(Button::A, Context::Play, mine, 1).bound, "another layout, other buttons");
    }

    // --- Whose hands ---
    {
        Check(FamilyOf(nullptr) == Family::Touch && FamilyOf("/interaction_profiles/oculus/touch_controller") == Family::Touch &&
                  FamilyOf("/interaction_profiles/meta/touch_controller_plus") == Family::Touch && FamilyOf("/interaction_profiles/valve/index_controller") == Family::Index,
              "Touch unless OpenXR says Index");
        bool named = true;
        for (const auto& p : rv::xrbindings::kProfiles) {
            const Family f = FamilyOf(p.path);
            named = named && (f == Family::Touch) == (std::strcmp(p.name, "Oculus Touch") == 0);
        }
        Check(named, "every profile the mod offers is known by name");
        bool same = FamilyOf("/interaction_profiles/valve/frame_controller_valve") == Family::Frame;
        for (int i = 0; i < kButtons; ++i) {
            const Button b = static_cast<Button>(i);
            same = same && !Differs(Draw(b, Context::Play, Family::Frame, 32, 32), Draw(b, Context::Play, Family::Touch, 32, 32), 0.01f);
        }
        Check(same, "a Steam Frame is known, and its buttons have Touch's pictures: the letters are the same");
    }

    Check(std::string(Name(Button::LB)) == "LB" && std::string(Name(Button::RUp)) == "RUp" && std::string(Name(Button::DLeftRight)) == "DLeftRight" &&
              std::string(Name(Button::View)) == "View",
          "the buttons' names stand where the buttons do");

    // --- The pictures ---
    constexpr Family kDrawn[] = {Family::Touch, Family::Index};
    {
        bool there = true, clear = true, fits = true;
        for (const Family f : kDrawn)
            for (int i = 0; i < kButtons; ++i)
                for (const Context c : {Context::Menu, Context::Play}) {
                    const bool bound = PressFor(All(i), c).bound;
                    draw::Shapes s(12.0f);
                    draw::Picture(s, All(i), c, f);
                    fits = fits && !s.Full();
                    for (const int size : {24, 32, 48, 96}) {
                        const Image p = Draw(All(i), c, f, size, size);
                        if (p.there != bound) there = false;
                        if (!p.there) {
                            for (const uint8_t v : p.px) there = there && v == 0xCD;
                            continue;
                        }
                        int visible = 0;
                        for (int y = 0; y < size; ++y)
                            for (int x = 0; x < size; ++x) {
                                const uint8_t* q = p.At(x, y);
                                visible += q[3] > 128;
                                const bool edge = !x || !y || x == size - 1 || y == size - 1;
                                if (edge && q[3]) clear = false;
                                // One pixel further in nothing may be cut off by that edge: only the faint end of the hem.
                                if ((x == 1 || y == 1 || x == size - 2 || y == size - 2) && q[0] > 40 && q[3] > 40) clear = false, std::printf("      %s %s %d: %d,%d\n", FamilyName(f), Name(All(i)), size, x, y);
                            }
                        if (visible < size * size / 8) there = false;
                    }
                }
        Check(there, "a picture for every button the player can press; for the others none, and the buffer is left alone");
        Check(fits, "no picture has more shapes than there is room for");
        Check(clear, "a clear edge around each, and nothing cut off by it");
    }
    {
        // Greys only; a clear pixel has the colour of the visible ones beside it.
        bool grey = true, hem = true, plain = true;
        for (int i = 0; i < kButtons; ++i) {
            const Image p = Draw(All(i), Context::Menu, Family::Index, 32, 32), q = Draw(All(i), Context::Menu, Family::Index, 32, 32, false);
            if (!p.there) continue;
            for (int y = 1; y < 31; ++y)
                for (int x = 1; x < 31; ++x) {
                    const uint8_t* c = p.At(x, y);
                    grey = grey && c[0] == c[1] && c[1] == c[2];
                    plain = plain && q.At(x, y)[0] == 255 && q.At(x, y)[3] <= c[3];
                    if (c[3]) continue;
                    for (const auto& d : {std::pair{-1, 0}, {1, 0}, {0, -1}, {0, 1}}) {
                        const uint8_t* n = p.At(x + d.first, y + d.second);
                        if (n[3] && std::abs(n[0] - c[0]) > 40) hem = false;
                    }
                }
        }
        Check(grey && hem, "only greys, and what is clear has its neighbours' colour");
        Check(plain, "without the hem: white lines alone, nowhere more than with it");
    }
    // At a glance: at 24 and 32 pixels, on dark and on bright ground, no two buttons look alike.
    for (const Family f : kDrawn)
        for (const int size : {24, 32}) {
            std::vector<std::pair<std::string, Image>> all;
            std::set<std::string> have;
            for (int i = 0; i < kButtons; ++i) {
                const Press p = PressFor(All(i), Context::Menu);
                const std::string key = std::to_string(static_cast<int>(p.source)) + "/" + std::to_string(p.way);
                if (p.bound && have.insert(key).second) all.push_back({Name(All(i)), Draw(All(i), Context::Menu, f, size, size)});
            }
            float least = 1;
            std::string who;
            for (size_t i = 0; i < all.size(); ++i)
                for (size_t k = i + 1; k < all.size(); ++k)
                    for (const float ground : {0.05f, 0.9f}) {
                        const float d = Differs(all[i].second, all[k].second, ground);
                        if (d < least) least = d, who = all[i].first + " and " + all[k].first;
                    }
            char text[160];
            std::snprintf(text, sizeof(text), "%s at %d pixels: %zu pictures, the two most alike (%s) differ in %.0f %% of the square", FamilyName(f), size, all.size(), who.c_str(), least * 100.0f);
            Check(all.size() == 25 && least > 0.03f, text);
        }
    // On the brightest and the darkest ground alike something of each picture stands out.
    {
        float least = 1;
        const char* who = "";
        for (const Family f : kDrawn)
            for (int i = 0; i < kButtons; ++i) {
                const Image p = Draw(All(i), Context::Menu, f, 24, 24);
                if (!p.there) continue;
                for (const float ground : {0.0f, 1.0f}) {
                    int n = 0;
                    for (int y = 0; y < 24; ++y)
                        for (int x = 0; x < 24; ++x) n += std::fabs(p.On(x, y, ground) - ground) > 0.4f;
                    if (const float share = static_cast<float>(n) / (24.0f * 24.0f); share < least) least = share, who = Name(All(i));
                }
            }
        char text[120];
        std::snprintf(text, sizeof(text), "on black and on white at least %.0f %% of the square stands out from the ground (%s)", least * 100.0f, who);
        Check(least > 0.12f, text);
    }
    // Left and right are not each other.
    {
        bool apart = true;
        for (const auto& pair : {std::pair{Button::LT, Button::RT}, {Button::LB, Button::RB}, {Button::L3, Button::R3}, {Button::LStick, Button::RStick}})
            apart = apart && Differs(Draw(pair.first, Context::Play, Family::Touch, 24, 24), Draw(pair.second, Context::Play, Family::Touch, 24, 24), 0.05f) > 0.03f;
        const Image x = Draw(Button::X, Context::Menu, Family::Index, 24, 24), a = Draw(Button::A, Context::Menu, Family::Index, 24, 24);
        Check(apart && Differs(x, a, 0.05f) > 0.10f, "left and right told apart at 24 pixels, the Index's two A buttons too");
    }
    // Not square: in the middle, not stretched, the rest clear; more bytes a row than pixels: those are left alone.
    {
        const Image square = Draw(Button::A, Context::Menu, Family::Touch, 40, 40), wide = Draw(Button::A, Context::Menu, Family::Touch, 100, 40);
        bool same = wide.there;
        for (int y = 0; y < 40; ++y)
            for (int x = 0; x < 100; ++x) same = same && (x < 30 || x >= 70 ? wide.At(x, y)[3] == 0 : std::memcmp(wide.At(x, y), square.At(x - 30, y), 4) == 0);
        Check(same, "in a wide rectangle: the same picture in the middle, nothing beside it");
        std::vector<uint8_t> rows(20 * 100, 0xCD);
        bool kept = Render(Button::B, Context::Menu, Family::Touch, 20, 20, rows.data(), 100);
        for (size_t y = 0; y < 20; ++y)
            for (size_t x = 80; x < 100; ++x) kept = kept && rows[y * 100 + x] == 0xCD;
        Check(kept, "only its own pixels are written");
    }
    {
        uint8_t p[16 * 4] = {};
        Check(!Render(Button::A, Context::Menu, Family::Touch, 4, 4, nullptr, 16) && !Render(Button::A, Context::Menu, Family::Touch, 0, 4, p, 16) &&
                  !Render(Button::A, Context::Menu, Family::Touch, 4, 4, p, 15) && !Render(Button::Count, Context::Menu, Family::Touch, 4, 4, p, 16) &&
                  !Render(Button::A, Context::Menu, Family::Count, 4, 4, p, 16) && !Render(Button::A, Context::Count, Family::Touch, 4, 4, p, 16),
              "nonsense is refused");
        bool tiny = true;
        for (const int size : {1, 2, 3, 4}) tiny = tiny && Render(Button::LB, Context::Play, Family::Index, size, size, p, static_cast<size_t>(size) * 4);
        Check(tiny, "the smallest mips are drawn too");
    }

    std::printf("button_art_selftest: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
