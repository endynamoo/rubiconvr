#pragma once

// M5a's first step, the owner (2026-12-21): "Let's get OpenXR working so we just skip over the
// gamepad emulation." The VR controllers' OpenXR actions become ONE XInput-shaped pad state, which
// the input hooks (input/InputHooks.h) hand to the game through whichever API it reads: Steam Input's
// action data or XInputGetState. No virtual pad, no driver.
//
// Pure (no Windows or OpenXR code): pad_map_selftest.
//
// The game's pad is exactly an XInput pad (docs/RE-NOTES.md 3, its Steam Input action manifest:
// 2 sticks, 2 analogue triggers, 14 buttons). The default layout follows the game's "Type A" read
// off its Control Assignments screen by the owner's earlier AC6 project (docs/PRIOR-WORK.md 4):
// left stick move, right stick camera, LT/RT the arm weapons, LB/RB the shoulder weapons, A jump,
// B boost, X quick boost, Y shift control, L3 assault boost, R3 target assist, Start the menu.
// The layout is a table (kDefaultLayout). Settled by the owner (2026-12-22): "Grip will fire shoulder
// weapons". In play a grip does that and nothing else; the thumb rests take magazines (manual reloads) and
// press no button.

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace rv::padmap {

// XInput's button bits (XINPUT_GAMEPAD_*), here so this header needs no Windows code.
enum Button : uint16_t {
    kDpadUp = 0x0001,
    kDpadDown = 0x0002,
    kDpadLeft = 0x0004,
    kDpadRight = 0x0008,
    kStart = 0x0010,
    kBack = 0x0020,
    kLeftThumb = 0x0040,
    kRightThumb = 0x0080,
    kLeftShoulder = 0x0100,
    kRightShoulder = 0x0200,
    kA = 0x1000,
    kB = 0x2000,
    kX = 0x4000,
    kY = 0x8000,
};

// XINPUT_GAMEPAD's fields, in its order.
struct XPad {
    uint16_t buttons = 0;
    uint8_t leftTrigger = 0;
    uint8_t rightTrigger = 0;
    int16_t lx = 0, ly = 0, rx = 0, ry = 0;
};

inline bool operator==(const XPad& a, const XPad& b) {
    return a.buttons == b.buttons && a.leftTrigger == b.leftTrigger && a.rightTrigger == b.rightTrigger &&
           a.lx == b.lx && a.ly == b.ly && a.rx == b.rx && a.ry == b.ry;
}

inline bool IsNeutral(const XPad& p) {
    return !p.buttons && !p.leftTrigger && !p.rightTrigger && !p.lx && !p.ly && !p.rx && !p.ry;
}

// What the controllers give after xrSyncActions (xr/XrInput.cpp). Sticks -1..1 (y up), triggers
// and grips 0..1.
struct VrControls {
    float lx = 0, ly = 0, rx = 0, ry = 0;
    float leftTrigger = 0, rightTrigger = 0, leftGrip = 0, rightGrip = 0;
    bool a = false, b = false, x = false, y = false, menu = false;
    bool leftStickClick = false, rightStickClick = false;
    bool leftRest = false, rightRest = false;  // thumb rest touch (Touch controllers)
};

enum class Source : uint8_t {
    LeftStick, RightStick, LeftTrigger, RightTrigger, LeftGrip, RightGrip,
    A, B, X, Y, Menu, LeftStickClick, RightStickClick, LeftThumbRest, RightThumbRest,
};

enum class Target : uint8_t { LeftStick, RightStick, LeftTrigger, RightTrigger, Button };

struct Row {
    Source source;
    Target target;
    uint16_t button;  // Target::Button only
};

inline constexpr Row kDefaultLayout[] = {
    {Source::LeftStick, Target::LeftStick, 0},          // move
    {Source::RightStick, Target::RightStick, 0},        // camera
    {Source::LeftTrigger, Target::LeftTrigger, 0},      // left arm weapon
    {Source::RightTrigger, Target::RightTrigger, 0},    // right arm weapon
    {Source::LeftGrip, Target::Button, kLeftShoulder},  // left shoulder weapon
    {Source::RightGrip, Target::Button, kRightShoulder},  // right shoulder weapon
    {Source::A, Target::Button, kA},                    // jump / ascend
    {Source::B, Target::Button, kB},                    // boost
    {Source::X, Target::Button, kX},                    // quick boost
    {Source::Y, Target::Button, kY},                    // shift control / access
    {Source::Menu, Target::Button, kStart},             // menu
    {Source::LeftStickClick, Target::Button, kLeftThumb},    // assault boost
    {Source::RightStickClick, Target::Button, kRightThumb},  // target assist
};
inline constexpr size_t kDefaultLayoutRows = sizeof(kDefaultLayout) / sizeof(kDefaultLayout[0]);

// Deadzones and thresholds.
inline constexpr float kStickDeadzone = 0.12f;   // radial; the rest rescaled to 0..1
inline constexpr float kStickOuter = 0.98f;      // at or past this: full
inline constexpr float kTriggerDeadzone = 0.04f;
// An analogue input as a button (the grips): pressed at more than a hand around the controller gives it, released well
// below, so a tiring hand keeps a charged shot or a volley's lock-ons held.
inline constexpr float kPressAt = 0.55f;
inline constexpr float kReleaseAt = 0.35f;

inline float Clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

inline int16_t ToShort(float v) {
    const float s = Clamp(v, -1.0f, 1.0f) * 32767.0f;
    return static_cast<int16_t>(s >= 0 ? s + 0.5f : s - 0.5f);
}

// A stick through the radial deadzone: zero inside it, rescaled to reach full at kStickOuter.
inline void StickToShorts(float x, float y, int16_t& outX, int16_t& outY) {
    if (!std::isfinite(x) || !std::isfinite(y)) x = y = 0.0f;
    const float m = std::sqrt(x * x + y * y);
    if (m <= kStickDeadzone) {
        outX = outY = 0;
        return;
    }
    const float scaled = Clamp((m - kStickDeadzone) / (kStickOuter - kStickDeadzone), 0.0f, 1.0f);
    outX = ToShort(x / m * scaled);
    outY = ToShort(y / m * scaled);
}

inline uint8_t TriggerToByte(float v) {
    if (!std::isfinite(v) || v <= kTriggerDeadzone) return 0;
    const float t = Clamp((v - kTriggerDeadzone) / (1.0f - kTriggerDeadzone), 0.0f, 1.0f);
    return static_cast<uint8_t>(t * 255.0f + 0.5f);
}

// A real gamepad's sticks and triggers rest a little beside zero: Microsoft's own dead zones (XInput.h), round, the rest from 0 to full.
inline constexpr float kPadLeftDead = 7849.0f / 32767.0f, kPadRightDead = 8689.0f / 32767.0f;
inline constexpr uint8_t kPadTriggerDead = 30;
inline void PadStick(int16_t* x, int16_t* y, float dead) {
    const float fx = static_cast<float>(*x) / 32767.0f, fy = static_cast<float>(*y) / 32767.0f, m = std::sqrt(fx * fx + fy * fy);
    if (m <= dead) {
        *x = *y = 0;
        return;
    }
    const float to = Clamp((m - dead) / (kStickOuter - dead), 0.0f, 1.0f) / m;
    *x = ToShort(fx * to);
    *y = ToShort(fy * to);
}
inline XPad Rested(XPad p) {
    PadStick(&p.lx, &p.ly, kPadLeftDead);
    PadStick(&p.rx, &p.ry, kPadRightDead);
    const auto trigger = [](uint8_t v) { return static_cast<uint8_t>(v <= kPadTriggerDead ? 0 : (v - kPadTriggerDead) * 255 / (255 - kPadTriggerDead)); };
    p.leftTrigger = trigger(p.leftTrigger);
    p.rightTrigger = trigger(p.rightTrigger);
    return p;
}
// In play the game gets none of its right stick's up and down, as none of the VR stick's (input/StickDpad.h): the head looks up and down, and it would
// tilt a camera nobody sees.
inline XPad PadInPlay(XPad p, bool play) {
    if (play) p.ry = 0;
    return p;
}

// One source's value: analogue ones 0..1 (a stick's length), digital ones 0 or 1.
inline float Value(const VrControls& c, Source s) {
    switch (s) {
        case Source::LeftStick: return std::sqrt(c.lx * c.lx + c.ly * c.ly);
        case Source::RightStick: return std::sqrt(c.rx * c.rx + c.ry * c.ry);
        case Source::LeftTrigger: return c.leftTrigger;
        case Source::RightTrigger: return c.rightTrigger;
        case Source::LeftGrip: return c.leftGrip;
        case Source::RightGrip: return c.rightGrip;
        case Source::A: return c.a ? 1.0f : 0.0f;
        case Source::B: return c.b ? 1.0f : 0.0f;
        case Source::X: return c.x ? 1.0f : 0.0f;
        case Source::Y: return c.y ? 1.0f : 0.0f;
        case Source::Menu: return c.menu ? 1.0f : 0.0f;
        case Source::LeftStickClick: return c.leftStickClick ? 1.0f : 0.0f;
        case Source::RightStickClick: return c.rightStickClick ? 1.0f : 0.0f;
        case Source::LeftThumbRest: return c.leftRest ? 1.0f : 0.0f;
        case Source::RightThumbRest: return c.rightRest ? 1.0f : 0.0f;
    }
    return 0.0f;
}

// The controllers through a layout into one pad. `previous` is the last pad's buttons, for the
// hysteresis of analogue inputs used as buttons (grips).
inline XPad Map(const VrControls& c, uint16_t previous, const Row* layout = kDefaultLayout,
                size_t rows = kDefaultLayoutRows) {
    XPad p;
    for (size_t i = 0; i < rows; ++i) {
        const Row& r = layout[i];
        switch (r.target) {
            case Target::LeftStick:
            case Target::RightStick: {
                float x = 0, y = 0;
                if (r.source == Source::LeftStick) { x = c.lx; y = c.ly; }
                else if (r.source == Source::RightStick) { x = c.rx; y = c.ry; }
                int16_t sx = 0, sy = 0;
                StickToShorts(x, y, sx, sy);
                int16_t& ox = r.target == Target::LeftStick ? p.lx : p.rx;
                int16_t& oy = r.target == Target::LeftStick ? p.ly : p.ry;
                if (sx || sy) { ox = sx; oy = sy; }
                break;
            }
            case Target::LeftTrigger:
            case Target::RightTrigger: {
                const uint8_t t = TriggerToByte(Value(c, r.source));
                uint8_t& out = r.target == Target::LeftTrigger ? p.leftTrigger : p.rightTrigger;
                if (t > out) out = t;
                break;
            }
            case Target::Button: {
                const float v = Value(c, r.source);
                const bool was = (previous & r.button) != 0;
                if (v >= kPressAt || (was && v >= kReleaseAt)) p.buttons |= r.button;
                break;
            }
        }
    }
    return p;
}

// A real pad and the VR one together: buttons either, triggers the larger, each stick the VR one
// when it is off centre (else the real one). A real pad keeps working while the VR controls rest.
inline XPad Merge(const XPad& real, const XPad& vr) {
    XPad p;
    p.buttons = static_cast<uint16_t>(real.buttons | vr.buttons);
    p.leftTrigger = real.leftTrigger > vr.leftTrigger ? real.leftTrigger : vr.leftTrigger;
    p.rightTrigger = real.rightTrigger > vr.rightTrigger ? real.rightTrigger : vr.rightTrigger;
    const bool vrLeft = vr.lx || vr.ly, vrRight = vr.rx || vr.ry;
    p.lx = vrLeft ? vr.lx : real.lx;
    p.ly = vrLeft ? vr.ly : real.ly;
    p.rx = vrRight ? vr.rx : real.rx;
    p.ry = vrRight ? vr.ry : real.ry;
    return p;
}

// ---- Steam Input: the game's actions (its steam_input_manifest.vdf, action set "fnr_controls") ---

enum class SteamAction : uint8_t {
    LeftStick, RightStick, LeftTrigger, RightTrigger,  // analogue
    DpadUp, DpadDown, DpadLeft, DpadRight, Y, A, X, B, Start, Back, LeftShoulder, RightShoulder,
    LeftThumb, RightThumb,  // digital
    Count,
};
inline constexpr int kSteamActionCount = static_cast<int>(SteamAction::Count);

// The names, read from the manifest (pad_r_down is "#PadA", pad_r_right "#PadB", ...).
inline constexpr const char* kSteamActionNames[kSteamActionCount] = {
    "left_analog_controls", "right_analog_controls", "pad_l_trigger", "pad_r_trigger",
    "pad_l_up", "pad_l_down", "pad_l_left", "pad_l_right",
    "pad_r_up", "pad_r_down", "pad_r_left", "pad_r_right",
    "pad_c_right", "pad_c_left", "pad_l_shoulder", "pad_r_shoulder", "pad_l_thumb", "pad_r_thumb",
};

inline constexpr const char* kSteamActionSet = "fnr_controls";

inline bool IsAnalog(SteamAction a) { return static_cast<int>(a) < static_cast<int>(SteamAction::DpadUp); }

inline uint16_t SteamButton(SteamAction a) {
    switch (a) {
        case SteamAction::DpadUp: return kDpadUp;
        case SteamAction::DpadDown: return kDpadDown;
        case SteamAction::DpadLeft: return kDpadLeft;
        case SteamAction::DpadRight: return kDpadRight;
        case SteamAction::Y: return kY;
        case SteamAction::A: return kA;
        case SteamAction::X: return kX;
        case SteamAction::B: return kB;
        case SteamAction::Start: return kStart;
        case SteamAction::Back: return kBack;
        case SteamAction::LeftShoulder: return kLeftShoulder;
        case SteamAction::RightShoulder: return kRightShoulder;
        case SteamAction::LeftThumb: return kLeftThumb;
        case SteamAction::RightThumb: return kRightThumb;
        default: return 0;
    }
}

// Steam action names compare without case (Steam's own manifests mix it).
inline bool SameName(const char* a, const char* b) {
    if (!a || !b) return false;
    for (; *a && *b; ++a, ++b) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x = static_cast<char>(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = static_cast<char>(y - 'A' + 'a');
        if (x != y) return false;
    }
    return !*a && !*b;
}

// The action a name the game asks for is, or -1 when it is not one of the manifest's.
inline int SteamActionIndex(const char* name) {
    for (int i = 0; i < kSteamActionCount; ++i) {
        if (SameName(name, kSteamActionNames[i])) return i;
    }
    return -1;
}

inline bool SteamDigital(const XPad& p, SteamAction a) {
    const uint16_t bit = SteamButton(a);
    return bit && (p.buttons & bit) != 0;
}

// An analogue action's value: sticks -1..1 (y up, as Steam's joystick_move), triggers x 0..1.
inline void SteamAnalog(const XPad& p, SteamAction a, float& x, float& y) {
    x = y = 0.0f;
    switch (a) {
        case SteamAction::LeftStick: x = p.lx / 32767.0f; y = p.ly / 32767.0f; break;
        case SteamAction::RightStick: x = p.rx / 32767.0f; y = p.ry / 32767.0f; break;
        case SteamAction::LeftTrigger: x = p.leftTrigger / 255.0f; break;
        case SteamAction::RightTrigger: x = p.rightTrigger / 255.0f; break;
        default: break;
    }
    x = Clamp(x, -1.0f, 1.0f);
    y = Clamp(y, -1.0f, 1.0f);
}

// Steam's EInputSourceMode values the fake controller reports (isteaminput.h).
inline constexpr int kSteamModeJoystickMove = 6;
inline constexpr int kSteamModeTrigger = 10;

}  // namespace rv::padmap
