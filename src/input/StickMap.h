#pragma once

// Flight sticks, for those who play without motion controls (docs/GAMEPAD.md, "Flight sticks"): which button and which way of a stick does what, and the
// game's pad made of it. The game knows no sticks; players of the flat game put programs in between.
//
// A layout stands from the start, for two sticks (one in each hand, as most who play this game with sticks have them) and for one. What the player chose in
// the launcher lies over it, a line each in launcher.ini:
//     sticks.jump=231d-0200-1 b3       the device (vendor, product, which of those that are alike), then what on it:
//                                      an axis and its way (x+ y- z rx ry rz s1 s2), a button (b1 to b128), a hat and its way (h1u h1r h1d h1l), or `none`
//     sticks.swap=on                   the other one is the left stick
//
// Pure (no Windows code): stick_map_selftest. The devices themselves: input/StickReader.h.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "common/ShippedSwitches.h"
#include "input/PadMap.h"

namespace rv::sticks {

inline constexpr int kAxes = 8, kHats = 4, kButtons = 128;
inline constexpr const char* kAxisWords[kAxes] = {"x", "y", "z", "rx", "ry", "rz", "s1", "s2"};

struct Id {
    uint16_t vendor = 0, product = 0;
    int nth = 0;  // 1, 2 ...: of those that are alike, in the order of the places they are plugged into
    bool operator==(const Id&) const = default;
};
struct Device {
    Id id;
    std::string name;     // as it calls itself
    uint32_t axes = 0;    // a bit for each of kAxisWords
    int buttons = 0, hats = 0;
    bool gamepad = false; // it calls itself a gamepad (a PlayStation's, say), not a joystick
    bool HasAxis(int a) const { return (axes >> a & 1) != 0; }
};
struct State {
    float axis[kAxes] = {};                // -1 to 1
    int hat[kHats] = {-1, -1, -1, -1};     // hundredths of a degree from up, clockwise; below 0: let go
    uint64_t button[2] = {};
    bool Down(int b) const { return b >= 0 && b < kButtons && (button[b / 64] >> (b % 64) & 1) != 0; }
};
struct Live {
    Device device;
    State now;
};

// What a control of a stick can do. `Forward`, `Sideways` and `Turn` want an axis: its way is the one that means forward, or right.
enum class Act : uint8_t {
    Forward, Sideways, Turn, RightGun, LeftGun, RightShoulder, LeftShoulder, Jump, Dodge, Boost, Assault, Shift, Target, Repair, Scan, Menu, Count
};
inline constexpr int kActs = static_cast<int>(Act::Count);
inline constexpr const char* kActWords[kActs] = {"forward",  "sideways", "turn",  "right_gun", "left_gun", "right_shoulder", "left_shoulder", "jump",
                                                 "dodge",    "boost",    "assault", "shift",   "target",   "repair",         "scan",          "menu"};
inline bool WantsAxis(Act a) { return a == Act::Forward || a == Act::Sideways || a == Act::Turn; }

struct Control {
    enum Kind : uint8_t { None, Axis, Button, Hat } kind = None;
    int index = 0;  // from 0
    int way = 1;    // an axis': 1 or -1. A hat's: 0 up, 1 right, 2 down, 3 left
    bool operator==(const Control&) const = default;
};
struct Bind {
    Id id;
    Control control;
    bool operator==(const Bind&) const = default;
};
using Map = std::array<Bind, kActs>;

// ---- As text -----------------------------------------------------------------------------------------------------------------------------

inline std::string TextOf(const Bind& b) {
    if (b.control.kind == Control::None) return "none";
    char t[48];
    int n = std::snprintf(t, sizeof(t), "%04x-%04x-%d ", b.id.vendor, b.id.product, b.id.nth);
    if (b.control.kind == Control::Axis) std::snprintf(t + n, sizeof(t) - n, "%s%c", kAxisWords[b.control.index], b.control.way < 0 ? '-' : '+');
    else if (b.control.kind == Control::Button) std::snprintf(t + n, sizeof(t) - n, "b%d", b.control.index + 1);
    else std::snprintf(t + n, sizeof(t) - n, "h%d%c", b.control.index + 1, "urdl"[b.control.way & 3]);
    return t;
}
inline bool Parse(std::string_view text, Bind* out) {
    std::string s;
    for (const char c : text) s += switches::detail::Low(c);
    if (s == "none") return *out = Bind{}, true;
    unsigned vendor = 0, product = 0;
    int nth = 0, used = 0;
    if (sscanf_s(s.c_str(), "%4x-%4x-%d %n", &vendor, &product, &nth, &used) != 3 || used <= 0 || nth < 1 || nth > 16) return false;
    Bind b;
    b.id = {static_cast<uint16_t>(vendor), static_cast<uint16_t>(product), nth};
    std::string c = s.substr(static_cast<size_t>(used));
    if (c.empty()) return false;
    if ((c[0] == 'b' || c[0] == 'h') && c.size() > 1 && c[1] >= '0' && c[1] <= '9') {
        char* end = nullptr;
        const long n = std::strtol(c.c_str() + 1, &end, 10);
        if (c[0] == 'b') {
            if (*end || n < 1 || n > kButtons) return false;
            b.control = {Control::Button, static_cast<int>(n - 1), 1};
        } else {
            const std::string_view ways = "urdl";
            if (n < 1 || n > kHats || !*end || end[1] || ways.find(*end) == std::string_view::npos) return false;
            b.control = {Control::Hat, static_cast<int>(n - 1), static_cast<int>(ways.find(*end))};
        }
        return *out = b, true;
    }
    int way = 1;
    if (c.back() == '+' || c.back() == '-') {
        way = c.back() == '-' ? -1 : 1;
        c.pop_back();
    }
    for (int a = 0; a < kAxes; ++a)
        if (c == kAxisWords[a]) return b.control = {Control::Axis, a, way}, *out = b, true;
    return false;
}

// ---- The layout it starts with -----------------------------------------------------------------------------------------------------------

namespace detail {
inline bool Says(const std::string& name, std::initializer_list<const char*> words) {
    std::string low;
    for (const char c : name) low += switches::detail::Low(c);
    return std::any_of(words.begin(), words.end(), [&](const char* w) { return low.find(w) != std::string::npos; });
}
// 'l' or 'r' when the name says for which hand it is ("VKBsim Gladiator EVO  R", "L-VPC Stick", "Left ..."), else 0
inline char Hand(const std::string& name) {
    std::string word;
    char hand = 0;
    for (size_t i = 0; i <= name.size(); ++i) {
        const char c = i < name.size() ? switches::detail::Low(name[i]) : ' ';
        if (c >= 'a' && c <= 'z') {
            word += c;
            continue;
        }
        if (word == "l" || word == "left") hand = 'l';
        if (word == "r" || word == "right") hand = 'r';
        word.clear();
    }
    return hand;
}
}  // namespace detail

// How likely it is that the player holds it as a stick: 0 its name says for which hand, 1 a joystick, 2 a gamepad, 3 vJoy, which other programs fill (and leave
// behind); -1 no: pedals, throttles and boxes are left for the player to set, whatever small sticks are on them.
inline int Rank(const Device& d) {
    if (!d.HasAxis(0) || !d.HasAxis(1) || d.buttons <= 0) return -1;
    if (d.id.vendor == 0x1234 && d.id.product == 0xBEAD) return 3;
    const bool hand = detail::Hand(d.name) != 0;
    if (detail::Says(d.name, {"pedal", "rudder", "quadrant", "panel"}) || (!hand && detail::Says(d.name, {"throttle", "twcs"}))) return -1;
    return hand ? 0 : d.gamepad ? 2 : 1;
}

// The two that are held, as indices into `devices`: [0] the left hand's, [1] the right hand's. Only one: that is [1], and [0] is -1.
inline std::array<int, 2> Hands(const std::vector<Device>& devices, bool swap) {
    std::vector<int> held;
    const auto rank = [&](int i) { return Rank(devices[static_cast<size_t>(i)]); };
    const auto hand = [&](int i) { return detail::Hand(devices[static_cast<size_t>(i)].name); };
    for (size_t i = 0; i < devices.size(); ++i)
        if (rank(static_cast<int>(i)) >= 0) held.push_back(static_cast<int>(i));
    if (held.empty()) return {-1, -1};
    std::stable_sort(held.begin(), held.end(), [&](int a, int b) { return rank(a) < rank(b); });
    // One real stick is not paired with a gamepad or vJoy; two of those are a pair.
    const int most = (std::max)(1, rank(held[0]));
    while (rank(held.back()) > most) held.pop_back();
    if (held.size() == 1) return {-1, held[0]};
    // A left and a right one by name belong together, whatever third one is there.
    for (size_t i = 2; i < held.size() && rank(held[i]) == 0 && hand(held[0]) == hand(held[1]); ++i) std::swap(held[1], held[i]);
    std::array<int, 2> h = {held[0], held[1]};
    const char a = hand(h[0]), b = hand(h[1]);
    if ((a == 'r' && b != 'r') || (b == 'l' && a != 'l')) std::swap(h[0], h[1]);
    if (swap) std::swap(h[0], h[1]);
    return h;
}

inline Map Defaults(const std::vector<Device>& devices, bool swap) {
    Map m{};
    const auto [left, right] = Hands(devices, swap);
    if (right < 0) return m;
    const auto set = [&](Act a, int device, Control c) {
        const Device& d = devices[static_cast<size_t>(device)];
        const bool there = c.kind == Control::Axis ? d.HasAxis(c.index) : c.kind == Control::Button ? c.index < d.buttons : c.index < d.hats;
        if (there) m[static_cast<size_t>(a)] = {d.id, c};
    };
    const auto button = [](int n) { return Control{Control::Button, n - 1, 1}; };
    const Control x{Control::Axis, 0, 1}, forward{Control::Axis, 1, -1}, twist{Control::Axis, 5, 1}, up{Control::Hat, 0, 0}, down{Control::Hat, 0, 2};
    if (left >= 0) {
        // The left stick walks and has the left weapons, the right one turns and has the right ones: as on a gamepad, and as an AC has two arms.
        set(Act::Forward, left, forward);
        set(Act::Sideways, left, x);
        set(Act::LeftGun, left, button(1));
        set(Act::LeftShoulder, left, button(2));
        set(Act::Dodge, left, button(3));
        set(Act::Assault, left, button(4));
        set(Act::Repair, left, up);
        set(Act::Scan, left, down);
        set(Act::Turn, right, x);
        set(Act::RightGun, right, button(1));
        set(Act::RightShoulder, right, button(2));
        set(Act::Jump, right, button(3));
        set(Act::Boost, right, button(4));
        set(Act::Shift, right, button(5));
        set(Act::Target, right, button(6));
        set(Act::Menu, right, button(7));
        return m;
    }
    // One stick: it walks, and its twist turns.
    set(Act::Forward, right, forward);
    set(Act::Sideways, right, x);
    set(Act::Turn, right, twist);
    const Act order[] = {Act::RightGun, Act::LeftGun, Act::Jump, Act::Dodge, Act::RightShoulder, Act::LeftShoulder, Act::Boost, Act::Assault, Act::Shift, Act::Target, Act::Menu};
    for (int i = 0; i < static_cast<int>(std::size(order)); ++i) set(order[i], right, button(i + 1));
    set(Act::Repair, right, up);
    set(Act::Scan, right, down);
    return m;
}

inline std::string KeyOf(Act a) { return std::string("sticks.") + kActWords[static_cast<int>(a)]; }
inline constexpr const char* kSwapKey = "sticks.swap";

struct Loaded {
    Map map;
    bool swap = false;
    std::string errors;
};
inline Loaded Load(std::string_view ini, const std::vector<Device>& devices) {
    Loaded r;
    if (ini.substr(0, 3) == "\xEF\xBB\xBF") ini.remove_prefix(3);
    std::vector<std::pair<int, Bind>> chosen;
    while (!ini.empty()) {
        const size_t end = ini.find('\n');
        const std::string_view line = switches::detail::Trim(ini.substr(0, end));
        ini.remove_prefix(end == std::string_view::npos ? ini.size() : end + 1);
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos || line[0] == ';' || line[0] == '#') continue;
        std::string key;
        for (const char c : switches::detail::Trim(line.substr(0, eq))) key += switches::detail::Low(c);
        const std::string_view value = switches::detail::Trim(line.substr(eq + 1));
        if (key.rfind("sticks.", 0) != 0) continue;
        if (key == kSwapKey) {
            r.swap = value == "on";
            continue;
        }
        Bind b;
        int act = -1;
        for (int a = 0; a < kActs; ++a)
            if (key == KeyOf(static_cast<Act>(a))) act = a;
        if (act < 0 || !Parse(value, &b)) r.errors += (r.errors.empty() ? "" : "; ") + std::string(line.substr(0, 80));
        else chosen.emplace_back(act, b);
    }
    r.map = Defaults(devices, r.swap);
    for (const auto& [act, b] : chosen) r.map[static_cast<size_t>(act)] = b;
    return r;
}

// ---- What is moved ---------------------------------------------------------------------------------------------------------------------

// 0 to 1; an axis -1 to 1.
inline float Value(const Bind& b, const std::vector<Live>& all) {
    if (b.control.kind == Control::None) return 0;
    for (const Live& l : all) {
        if (!(l.device.id == b.id)) continue;
        if (b.control.kind == Control::Axis) {
            const float v = l.now.axis[b.control.index & 7];
            return std::isfinite(v) ? padmap::Clamp(v * static_cast<float>(b.control.way), -1.0f, 1.0f) : 0;
        }
        if (b.control.kind == Control::Button) return l.now.Down(b.control.index) ? 1.0f : 0.0f;
        const int at = l.now.hat[b.control.index & 3];
        if (at < 0) return 0;
        int off = std::abs(at - b.control.way * 9000) % 36000;
        off = (std::min)(off, 36000 - off);
        return off <= 4500 ? 1.0f : 0.0f;  // between two ways: both
    }
    return 0;
}

inline constexpr float kDead = 0.06f;      // a flight stick rests well, and has a long way
inline constexpr float kPressed = 0.5f;    // an axis as a button
inline constexpr float kGameDead = 0.2f;   // under this the game does nothing (body/BoostSteer.h): what is past our dead zone begins right there
inline float Past(float length) { return length <= kDead ? 0.0f : kGameDead + (1 - kGameDead) * (std::min)(1.0f, (length - kDead) / (0.97f - kDead)); }

inline padmap::XPad ToPad(const Map& m, const std::vector<Live>& all) {
    using namespace padmap;
    const auto v = [&](Act a) { return Value(m[static_cast<size_t>(a)], all); };
    const auto on = [&](Act a) { return v(a) > kPressed; };
    XPad p;
    const float x = v(Act::Sideways), y = v(Act::Forward), length = std::sqrt(x * x + y * y);
    if (const float to = Past(length); to > 0) {
        p.lx = ToShort(x / length * to);
        p.ly = ToShort(y / length * to);
    }
    const float turn = v(Act::Turn);
    p.rx = ToShort((turn < 0 ? -1.0f : 1.0f) * Past(std::fabs(turn)));
    p.leftTrigger = on(Act::LeftGun) ? 255 : 0;
    p.rightTrigger = on(Act::RightGun) ? 255 : 0;
    const struct {
        Act act;
        uint16_t button;
    } rows[] = {{Act::LeftShoulder, kLeftShoulder}, {Act::RightShoulder, kRightShoulder}, {Act::Jump, kA},      {Act::Boost, kB},       {Act::Dodge, kX},      {Act::Shift, kY},
                {Act::Assault, kLeftThumb},         {Act::Target, kRightThumb},           {Act::Repair, kDpadUp}, {Act::Scan, kDpadDown}, {Act::Menu, kStart}};
    for (const auto& r : rows)
        if (on(r.act)) p.buttons = static_cast<uint16_t>(p.buttons | r.button);
    return p;
}

// The player presses "Set" and then moves what they want: what has moved since? `before`: as it was then.
inline bool Moved(const std::vector<Live>& before, const std::vector<Live>& now, bool axis, Bind* out) {
    for (const Live& l : now) {
        const auto was = std::find_if(before.begin(), before.end(), [&](const Live& b) { return b.device.id == l.device.id; });
        if (was == before.end()) continue;
        for (int b = 0; !axis && b < kButtons; ++b)
            if (l.now.Down(b) && !was->now.Down(b)) return *out = {l.device.id, {Control::Button, b, 1}}, true;
        for (int h = 0; !axis && h < kHats; ++h)
            if (l.now.hat[h] >= 0 && was->now.hat[h] < 0) return *out = {l.device.id, {Control::Hat, h, (l.now.hat[h] + 4500) / 9000 % 4}}, true;
        for (int a = 0; a < kAxes; ++a) {
            const float by = l.now.axis[a] - was->now.axis[a];
            if (std::fabs(by) > 0.6f) return *out = {l.device.id, {Control::Axis, a, by < 0 ? -1 : 1}}, true;
        }
    }
    return false;
}

}  // namespace rv::sticks
