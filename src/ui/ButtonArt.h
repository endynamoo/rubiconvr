#pragma once

// The buttons of the VR controllers as pictures, to stand where the game draws an Xbox button. The owner, 2026-12-22: "We need to
// change the button icons to the icons of the OpenXR input". docs/BUTTONS.md has the whole table.
//
//   PressFor   which part of the controllers does what the game's button says. Not a table of its own: it is read backwards out of
//              the layout (input/PadMap.h) and the change of B and X in play (input/PlayButtons.h), so it follows them; and in play the right stick's
//              up and down are the D-pad's (input/StickDpad.h).
//   Render     its picture, drawn anew for every size out of a few lines and circles: no picture files, nobody else's artwork.
//
// White lines with an L or an R for the hand. What is pushed in is filled: a stick's top for its click, the part of the controller that
// lies under the finger for trigger and grip. The inside is dark and so is a thin hem (`backed`), so that they hold on a bright sky too.
//
// Pure (no Windows, D3D or OpenXR code), no allocation, any thread: button_art_selftest.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "input/PadMap.h"
#include "input/PlayButtons.h"
#include "input/StickDpad.h"

namespace rv::buttonart {

// The button as the GAME draws it, not the one the player presses.
enum class Button : uint8_t {
    A, B, X, Y, LB, RB, LT, RT, L3, R3,
    LStick, LUp, LDown, LLeft, LRight, LUpDown, LLeftRight,
    RStick, RUp, RDown, RLeft, RRight, RUpDown, RLeftRight,
    DPad, DUp, DDown, DLeft, DRight, DUpDown, DLeftRight,
    Menu, View, Count,
};
inline constexpr int kButtons = static_cast<int>(Button::Count);

// As the enum spells them: for tables written as text, and for logs.
inline const char* Name(Button b) {
    constexpr const char* kNames[] = {
        "A", "B", "X", "Y", "LB", "RB", "LT", "RT", "L3", "R3",
        "LStick", "LUp", "LDown", "LLeft", "LRight", "LUpDown", "LLeftRight",
        "RStick", "RUp", "RDown", "RLeft", "RRight", "RUpDown", "RLeftRight",
        "DPad", "DUp", "DDown", "DLeft", "DRight", "DUpDown", "DLeftRight",
        "Menu", "View",
    };
    static_assert(sizeof(kNames) / sizeof(kNames[0]) == static_cast<size_t>(kButtons));
    return b < Button::Count ? kNames[static_cast<int>(b)] : "?";
}

// What the button's ACTION is for, not the screen it is written on: "X: quick boost" is Play in a message that stops the game too, "B: back"
// beside it is Menu.
enum class Context : uint8_t { Menu, Play, Count };

// The controllers in the player's hands. Touch and Index have pictures of their own. A Reverb G2 has Touch's buttons; the wands and the
// simple controller have no A, B, X and Y at all, and get Touch's pictures too. A Steam Frame has all four written on its right controller:
// the letters alone say it, as on Touch.
enum class Family : uint8_t { Touch, Index, Vive, Reverb, Simple, Frame, Count };

inline const char* FamilyName(Family f) {
    constexpr const char* kNames[] = {"Touch", "Index", "Vive wands", "Reverb G2", "simple controller", "Steam Frame"};
    return f < Family::Count ? kNames[static_cast<int>(f)] : "?";
}

// By the interaction profile OpenXR names; one we do not know is a Touch: most headsets' controllers are laid out like it.
inline Family FamilyOf(const char* profile) {
    struct Known {
        const char* path;
        Family family;
    };
    constexpr Known kKnown[] = {
        {"/interaction_profiles/valve/index_controller", Family::Index},
        {"/interaction_profiles/htc/vive_controller", Family::Vive},
        {"/interaction_profiles/hp/mixed_reality_controller", Family::Reverb},
        {"/interaction_profiles/khr/simple_controller", Family::Simple},
        {"/interaction_profiles/valve/frame_controller_valve", Family::Frame},
    };
    for (const Known& k : kKnown)
        if (profile && std::strcmp(profile, k.path) == 0) return k.family;
    return Family::Touch;
}

// ---- What the player presses for it --------------------------------------------------------------------------------------------------

// Which ways of a stick or D-pad: bits.
enum Way : uint8_t { kNoWay = 0, kUp = 1, kDown = 2, kLeft = 4, kRight = 8, kUpDown = 3, kLeftRight = 12 };

struct Press {
    bool bound = false;  // false: nothing on the controllers does this
    padmap::Source source = padmap::Source::A;
    uint8_t way = kNoWay;
};

inline uint8_t WayOf(Button b) {
    constexpr uint8_t kWays[7] = {kNoWay, kUp, kDown, kLeft, kRight, kUpDown, kLeftRight};
    for (const Button first : {Button::LStick, Button::RStick, Button::DPad}) {
        const int at = static_cast<int>(b) - static_cast<int>(first);
        if (at >= 0 && at < 7) return kWays[at];
    }
    return kNoWay;
}

inline bool IsDPad(Button b) { return b >= Button::DPad && b <= Button::DLeftRight; }

// The pad's bit for it; 0: a stick, a trigger, or more than one way of the D-pad.
inline uint16_t PadBit(Button b) {
    switch (b) {
        case Button::A: return padmap::kA;
        case Button::B: return padmap::kB;
        case Button::X: return padmap::kX;
        case Button::Y: return padmap::kY;
        case Button::LB: return padmap::kLeftShoulder;
        case Button::RB: return padmap::kRightShoulder;
        case Button::L3: return padmap::kLeftThumb;
        case Button::R3: return padmap::kRightThumb;
        case Button::Menu: return padmap::kStart;
        case Button::View: return padmap::kBack;
        case Button::DUp: return padmap::kDpadUp;
        case Button::DDown: return padmap::kDpadDown;
        case Button::DLeft: return padmap::kDpadLeft;
        case Button::DRight: return padmap::kDpadRight;
        default: return 0;
    }
}

inline Press PressFor(Button b, Context c, const padmap::Row* layout = padmap::kDefaultLayout, size_t rows = padmap::kDefaultLayoutRows) {
    using padmap::Target;
    if (b >= Button::Count) return {};
    const uint16_t bit = PadBit(b);
    const Target target = b == Button::LT                              ? Target::LeftTrigger
                          : b == Button::RT                            ? Target::RightTrigger
                          : b >= Button::LStick && b < Button::RStick  ? Target::LeftStick
                          : b >= Button::RStick && b < Button::DPad    ? Target::RightStick
                                                                       : Target::Button;
    for (size_t i = 0; i < rows; ++i) {
        const padmap::Row& r = layout[i];
        if (r.target != target) continue;
        if (target == Target::Button) {
            padmap::PlayButtons change;
            if (!bit || change.Step(r.button, c == Context::Play) != bit) continue;
        }
        return {true, r.source, WayOf(b)};
    }
    // The controllers have no D-pad. In play its up and down are pushes of the right stick; in a menu the left stick goes the same ways
    // (docs/PRIOR-WORK.md 4: it moves the rows).
    if (c == Context::Play && (b == Button::DUpDown || (bit && (bit == padmap::kStickUp || bit == padmap::kStickDown)))) {
        const Press stick = PressFor(Button::RStick, c, layout, rows);
        return {stick.bound, stick.source, WayOf(b)};
    }
    if (c == Context::Menu && IsDPad(b)) {
        const Press stick = PressFor(Button::LStick, c, layout, rows);
        return {stick.bound, stick.source, WayOf(b)};
    }
    return {};
}

// ---- The drawing: distances to a few shapes, in a square from -1 to 1, y down ----------------------------------------------------------

namespace draw {

inline constexpr float kReach = 0.92f;  // no shape goes further out than this: the hem comes after it

struct Pt {
    float x, y;
};

inline float Length(float x, float y) { return std::sqrt(x * x + y * y); }

inline float ToSegment(Pt p, Pt a, Pt b) {
    const float px = p.x - a.x, py = p.y - a.y, bx = b.x - a.x, by = b.y - a.y;
    const float all = bx * bx + by * by;
    const float t = all > 0 ? std::clamp((px * bx + py * by) / all, 0.0f, 1.0f) : 0.0f;
    return Length(px - bx * t, py - by * t);
}

// Below 0 inside.
inline float ToBox(Pt p, Pt mid, Pt half, float round) {
    const float qx = std::fabs(p.x - mid.x) - half.x + round, qy = std::fabs(p.y - mid.y) - half.y + round;
    return Length(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - round;
}

inline float ToTriangle(Pt p, Pt a, Pt b, Pt c) {
    const float d = std::min({ToSegment(p, a, b), ToSegment(p, b, c), ToSegment(p, c, a)});
    auto side = [&](Pt s, Pt e) { return (e.x - s.x) * (p.y - s.y) - (e.y - s.y) * (p.x - s.x); };
    const float s0 = side(a, b), s1 = side(b, c), s2 = side(c, a);
    const bool in = (s0 >= 0 && s1 >= 0 && s2 >= 0) || (s0 <= 0 && s1 <= 0 && s2 <= 0);
    return in ? -d : d;
}

// The right half of a circle's line.
inline float ToBow(Pt p, Pt mid, float r) {
    if (p.x >= mid.x) return std::fabs(Length(p.x - mid.x, p.y - mid.y) - r);
    return Length(p.x - mid.x, std::fabs(p.y - mid.y) - r);
}

// One picture's shapes, in the order they are drawn.
class Shapes {
public:
    enum class Do : uint8_t { White, Cut };  // draw it, or cut it out of what is there: dark then

    // `px`: how many pixels one unit is. Lines never get thinner than the eye can use.
    explicit Shapes(float px) : line(std::max(0.075f, 0.80f / px)), stroke(std::max(0.105f, 0.95f / px)) {}
    const float line;    // half an outline
    const float stroke;  // half a letter's stroke

    void Line(Pt a, Pt b, float half, Do how = Do::White) { Put({Kind::Line, how, {a, b, {}}, half, 0}); }
    void Bow(Pt mid, float r, float half, Do how = Do::White) { Put({Kind::Bow, how, {mid, {}, {}}, half, r}); }
    void Disc(Pt mid, float r, Do how = Do::White) { Put({Kind::Line, how, {mid, mid, {}}, r, 0}); }
    void Box(Pt mid, Pt half, float round, Do how = Do::White) { Put({Kind::Box, how, {mid, half, {}}, 0, round}); }
    void Triangle(Pt a, Pt b, Pt c, Do how = Do::White) { Put({Kind::Triangle, how, {a, b, c}, 0.03f, 0}); }
    // Outlines, given by their outer edge; dark inside.
    void Ring(Pt mid, float outer) {
        Disc(mid, outer);
        Disc(mid, outer - 2 * line, Do::Cut);
    }
    void Frame(Pt mid, Pt outer, float round) {
        Box(mid, outer, round);
        Box(mid, {outer.x - 2 * line, outer.y - 2 * line}, std::max(round - 2 * line, 0.02f), Do::Cut);
    }
    // One letter, `tall` between the middles of its strokes.
    void Letter(char what, Pt at, float tall, Do how = Do::White, float half = 0) {
        const float h = half > 0 ? half : stroke;
        auto P = [&](float x, float y) { return Pt{at.x + x * tall, at.y + y * tall}; };
        switch (what) {
            case 'A':
                Line(P(0, -0.5f), P(-0.40f, 0.5f), h, how);
                Line(P(0, -0.5f), P(0.40f, 0.5f), h, how);
                Line(P(-0.27f, 0.20f), P(0.27f, 0.20f), h, how);
                break;
            case 'B':
                Line(P(-0.30f, -0.5f), P(-0.30f, 0.5f), h, how);
                Line(P(-0.30f, -0.5f), P(0.06f, -0.5f), h, how);
                Line(P(-0.30f, -0.02f), P(0.06f, -0.02f), h, how);
                Line(P(-0.30f, 0.5f), P(0.08f, 0.5f), h, how);
                Bow(P(0.06f, -0.26f), 0.24f * tall, h, how);
                Bow(P(0.08f, 0.24f), 0.26f * tall, h, how);
                break;
            case 'X':
                Line(P(-0.36f, -0.5f), P(0.36f, 0.5f), h, how);
                Line(P(0.36f, -0.5f), P(-0.36f, 0.5f), h, how);
                break;
            case 'Y':
                Line(P(-0.38f, -0.5f), P(0, 0.04f), h, how);
                Line(P(0.38f, -0.5f), P(0, 0.04f), h, how);
                Line(P(0, 0.04f), P(0, 0.5f), h, how);
                break;
            case 'L':
                Line(P(-0.28f, -0.5f), P(-0.28f, 0.5f), h, how);
                Line(P(-0.28f, 0.5f), P(0.30f, 0.5f), h, how);
                break;
            case 'R':
                Line(P(-0.29f, -0.5f), P(-0.29f, 0.5f), h, how);
                Line(P(-0.29f, -0.5f), P(0.04f, -0.5f), h, how);
                Line(P(-0.29f, 0.03f), P(0.04f, 0.03f), h, how);
                Bow(P(0.04f, -0.235f), 0.265f * tall, h, how);
                Line(P(0.02f, 0.03f), P(0.33f, 0.5f), h, how);
                break;
            default: break;
        }
    }

    // How much of a pixel at `p` is white, and how much is the shade behind it. `px`: pixels a unit.
    void At(Pt p, float px, float* white, float* shade) const {
        float drawn = 1e9f, whole = 1e9f;
        for (int i = 0; i < count_; ++i) {
            const Shape& s = shapes_[i];
            const float d = Distance(s, p);
            if (s.how == Do::Cut) {
                drawn = std::max(drawn, -d);
            } else {
                drawn = std::min(drawn, d);
                whole = std::min(whole, d);
            }
        }
        *white = std::clamp(0.5f - drawn * px, 0.0f, 1.0f);
        // Under all that was drawn, also where it was cut again, and a hem around it that fades over its outer part.
        const float hem = Hem(px);
        *shade = 0.80f * std::clamp((hem - whole) / (0.65f * hem), 0.0f, 1.0f);
    }
    static float Hem(float px) { return std::max(0.06f, 1.5f / px); }
    bool Full() const { return full_; }  // more shapes than there is room for: a mistake in here

private:
    enum class Kind : uint8_t { Line, Bow, Box, Triangle };
    struct Shape {
        Kind kind = Kind::Line;
        Do how = Do::White;
        Pt p[3] = {};
        float half = 0, round = 0;
    };
    static float Distance(const Shape& s, Pt p) {
        switch (s.kind) {
            case Kind::Line: return ToSegment(p, s.p[0], s.p[1]) - s.half;
            case Kind::Bow: return ToBow(p, s.p[0], s.round) - s.half;
            case Kind::Box: return ToBox(p, s.p[0], s.p[1], s.round);
            case Kind::Triangle: return ToTriangle(p, s.p[0], s.p[1], s.p[2]) - s.half;
        }
        return 1e9f;
    }
    void Put(const Shape& s) {
        if (count_ < kMost) shapes_[count_++] = s;
        else full_ = true;
    }
    static constexpr int kMost = 24;
    Shape shapes_[kMost];
    int count_ = 0;
    bool full_ = false;
};

using Do = Shapes::Do;

inline char HandLetter(int hand) { return hand ? 'R' : 'L'; }

// The hand's letter on a small white disc in the upper corner of its side, cut free of what is under it.
inline void Badge(Shapes& s, int hand) {
    const Pt at{hand ? 0.50f : -0.50f, -0.50f};
    s.Disc(at, 0.54f, Do::Cut);
    s.Disc(at, 0.42f);
    s.Letter(HandLetter(hand), at, 0.42f, Do::Cut, std::max(s.stroke * 0.65f, 0.068f));
}

// `badge` -1: the letter alone tells the hand.
inline void Face(Shapes& s, char letter, int badge) {
    const Pt at = badge < 0 ? Pt{0, 0} : Pt{badge ? -0.15f : 0.15f, 0.15f};
    s.Ring(at, badge < 0 ? kReach : 0.77f);
    s.Letter(letter, at, badge < 0 ? 0.82f : 0.70f);
    if (badge >= 0) Badge(s, badge);
}

// The controller's handle with the hand's letter, and the button on it, filled, with an arrow that pushes it: on top the trigger, under
// the index finger; on the inner side the grip, under the middle finger.
inline void Trigger(Shapes& s, int hand) {
    s.Frame({0, 0.35f}, {0.68f, 0.57f}, 0.24f);
    s.Box({0, -0.32f}, {0.72f, 0.24f}, 0.06f, Do::Cut);
    s.Box({0, -0.28f}, {0.56f, 0.16f}, 0.12f);
    s.Triangle({0, -0.54f}, {-0.34f, -0.86f}, {0.34f, -0.86f});
    s.Letter(HandLetter(hand), {0, 0.39f}, 0.62f);
}

inline void Grip(Shapes& s, int hand) {
    const float m = hand ? -1.0f : 1.0f;
    s.Frame({-0.29f * m, 0}, {0.63f, 0.82f}, 0.28f);
    s.Box({0.44f * m, 0}, {0.24f, 0.60f}, 0.06f, Do::Cut);
    s.Box({0.37f * m, 0}, {0.16f, 0.48f}, 0.12f);
    s.Triangle({0.62f * m, 0}, {0.88f * m, -0.32f}, {0.88f * m, 0.32f});
    s.Letter(HandLetter(hand), {-0.38f * m, 0}, 0.72f);
}

inline void Arrow(Shapes& s, uint8_t way, float tip, float foot, float wide) {
    if (way & kUp) s.Triangle({0, -tip}, {-wide, -foot}, {wide, -foot});
    if (way & kDown) s.Triangle({0, tip}, {-wide, foot}, {wide, foot});
    if (way & kLeft) s.Triangle({-tip, 0}, {-foot, -wide}, {-foot, wide});
    if (way & kRight) s.Triangle({tip, 0}, {foot, -wide}, {foot, wide});
}

inline void Stick(Shapes& s, int hand, uint8_t way) {
    if (way == kUp || way == kDown || way == kLeft || way == kRight) {
        // The top moves out of the arrow's way, so that both are as large as they can be.
        const Pt at{way == kLeft ? 0.25f : way == kRight ? -0.25f : 0.0f, way == kUp ? 0.25f : way == kDown ? -0.25f : 0.0f};
        s.Ring(at, 0.67f);
        s.Letter(HandLetter(hand), at, 0.58f);
        Arrow(s, way, 0.88f, 0.56f, 0.40f);
        return;
    }
    s.Ring({0, 0}, way ? 0.62f : 0.70f);
    s.Letter(HandLetter(hand), {0, 0}, way ? 0.54f : 0.62f);
    if (way) Arrow(s, way, 0.89f, 0.71f, 0.38f);
    else Arrow(s, kUpDown | kLeftRight, 0.89f, 0.78f, 0.24f);
}

inline void StickClick(Shapes& s, int hand) {
    s.Ring({0, 0}, kReach);
    s.Disc({0, 0}, 0.68f);
    s.Letter(HandLetter(hand), {0, 0}, 0.68f, Do::Cut);
}

inline void Menu(Shapes& s, bool index) {
    if (index) {  // a firm press on the left trackpad (xr/XrBindings.h kIndex)
        s.Frame({0.22f, 0.06f}, {0.54f, 0.86f}, 0.54f);
        s.Box({0.22f, 0.06f}, {0.30f, 0.62f}, 0.30f);
    } else {
        const Pt at{0.15f, 0.15f};
        s.Ring(at, 0.77f);
        for (const float y : {-0.26f, 0.0f, 0.26f}) s.Line({at.x - 0.28f, at.y + y}, {at.x + 0.28f, at.y + y}, 0.075f);
    }
    Badge(s, 0);
}

inline bool Picture(Shapes& s, Button b, Context c, Family f) {
    using padmap::Source;
    if (b >= Button::Count || c >= Context::Count || f >= Family::Count) return false;
    const Press p = PressFor(b, c);
    if (!p.bound) return false;
    const bool index = f == Family::Index;  // A and B in both hands: they need the hand's letter
    switch (p.source) {
        case Source::A: Face(s, 'A', index ? 1 : -1); return true;
        case Source::B: Face(s, 'B', index ? 1 : -1); return true;
        case Source::X: Face(s, index ? 'A' : 'X', index ? 0 : -1); return true;
        case Source::Y: Face(s, index ? 'B' : 'Y', index ? 0 : -1); return true;
        case Source::LeftTrigger: Trigger(s, 0); return true;
        case Source::RightTrigger: Trigger(s, 1); return true;
        case Source::LeftGrip: Grip(s, 0); return true;
        case Source::RightGrip: Grip(s, 1); return true;
        case Source::LeftStick: Stick(s, 0, p.way); return true;
        case Source::RightStick: Stick(s, 1, p.way); return true;
        case Source::LeftStickClick: StickClick(s, 0); return true;
        case Source::RightStickClick: StickClick(s, 1); return true;
        case Source::Menu: Menu(s, index); return true;
        case Source::LeftThumbRest:
        case Source::RightThumbRest: break;  // nothing of the game's is on them
    }
    return false;
}

}  // namespace draw

// Width over height the pictures are drawn in: they are all square.
inline float Aspect(Button, Context, Family) { return 1.0f; }

// The picture of what the player presses for the game's button, into w x h pixels of RGBA: sRGB code values, straight alpha; `rowPitch`
// in bytes. As large as it fits, in the middle, never stretched, with a clear edge one pixel wide. Only greys, and a clear pixel has the
// colour of the visible ones around it (for BC7). For mips call it once a level: each size is drawn anew.
// `backed` false: white lines alone, for a texture whose alpha the game paints in a colour of its own.
// False (and nothing written): nothing on the controllers does it, or no such picture. Leave the game's.
inline bool Render(Button b, Context c, Family f, int w, int h, uint8_t* rgba, size_t rowPitch, bool backed = true) {
    if (!rgba || w <= 0 || h <= 0 || rowPitch < static_cast<size_t>(w) * 4) return false;
    const float half = std::max(0.5f * static_cast<float>(std::min(w, h)) - 1.0f, 0.5f);  // inside the clear edge
    const float px = std::max(std::min(half / (draw::kReach + 0.06f), (half - 1.5f) / draw::kReach), 0.5f);
    draw::Shapes shapes(px);
    if (!draw::Picture(shapes, b, c, f)) return false;
    for (int y = 0; y < h; ++y) {
        uint8_t* out = rgba + static_cast<size_t>(y) * rowPitch;
        for (int x = 0; x < w; ++x, out += 4) {
            const draw::Pt p{(static_cast<float>(x) + 0.5f - 0.5f * static_cast<float>(w)) / px,
                             (static_cast<float>(y) + 0.5f - 0.5f * static_cast<float>(h)) / px};
            float white = 0, shade = 0;
            shapes.At(p, px, &white, &shade);
            const bool edge = x == 0 || y == 0 || x == w - 1 || y == h - 1;
            const float a = edge ? 0.0f : backed ? white + shade * (1 - white) : white;
            const float v = !backed ? 1.0f : a > 0 ? white / a : 0.0f;  // what ends in nothing is always the dark hem
            out[0] = out[1] = out[2] = static_cast<uint8_t>(v * 255.0f + 0.5f);
            out[3] = static_cast<uint8_t>(a * 255.0f + 0.5f);
        }
    }
    return true;
}

}  // namespace rv::buttonart
