#pragma once

// Route A as a fully virtual Steam Input controller (input/InputHooks.cpp). The game is started
// directly (not through Steam's Play), so Steam has no input configuration for it: the first live
// test (2026-12-21, 19:43) saw GetActionSetHandle("fnr_controls") return 0, the game ask for its 14
// digital and 4 analogue handles once (all 0 from Steam), and then never read any action data.
// So when Steam answers 0, the mod answers with handles of its own, and answers the data for them
// from the VR pad. Real non-zero handles from Steam pass through untouched.
//
// Pure (no Windows code): input_route_selftest.

#include <cstdint>

#include "input/PadMap.h"

namespace rv::steamvirtual {

// Our handles: "RV" in the top 16 bits, a kind byte in bits 40-47, then the action's number.
// (The VR controller's own handle, 0x5256455945530001, has kind byte 0x45: never one of these.)
inline constexpr uint64_t kTag = 0x5256ull << 48;
inline constexpr uint64_t kTagMask = 0xFFFFull << 48;
enum Kind : uint64_t { kSet = 0x01, kDigital = 0x02, kAnalog = 0x03 };
inline constexpr uint64_t kUnknownBit = 1ull << 32;  // a name not in the manifest

inline uint32_t Fnv1a(const char* text) {
    uint32_t h = 2166136261u;
    for (; text && *text; ++text) {
        char c = *text;
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
    }
    return h;
}

inline uint64_t Make(Kind kind, uint64_t low) { return kTag | (static_cast<uint64_t>(kind) << 40) | low; }

inline bool IsKind(uint64_t handle, Kind kind) {
    return (handle & kTagMask) == kTag && ((handle >> 40) & 0xFF) == static_cast<uint64_t>(kind);
}

inline uint64_t SetHandle(const char* name) { return Make(kSet, Fnv1a(name)); }

// An action's handle: the manifest's names get their index + 1 (stable, readable in the log),
// anything else a hash with kUnknownBit. Digital and analogue names are matched to their own kind
// (a stick asked for as digital is unknown).
inline uint64_t ActionHandle(const char* name, bool analog) {
    const int index = padmap::SteamActionIndex(name);
    const Kind kind = analog ? kAnalog : kDigital;
    if (index >= 0 && padmap::IsAnalog(static_cast<padmap::SteamAction>(index)) == analog) {
        return Make(kind, static_cast<uint64_t>(index) + 1);
    }
    return Make(kind, kUnknownBit | Fnv1a(name));
}

inline bool IsVirtualAction(uint64_t handle) { return IsKind(handle, kDigital) || IsKind(handle, kAnalog); }

// The manifest action one of our handles is, or -1 (not ours, the other kind, or an unknown name).
inline int ActionIndex(uint64_t handle, bool analog) {
    if (!IsKind(handle, analog ? kAnalog : kDigital) || (handle & kUnknownBit)) return -1;
    const uint64_t n = handle & 0xFFFFFFFFull;
    if (n < 1 || n > static_cast<uint64_t>(padmap::kSteamActionCount)) return -1;
    const int index = static_cast<int>(n - 1);
    return padmap::IsAnalog(static_cast<padmap::SteamAction>(index)) == analog ? index : -1;
}

// The answers for our handles (or for any action on the VR controller): `live` is false when the
// headset has not synced the controls lately (then everything reads at rest, still active).
struct Digital {
    bool state;
    bool active;
};
struct Analog {
    int mode;
    float x, y;
    bool active;
};

inline Digital DigitalAnswer(int index, bool live, const padmap::XPad& pad) {
    if (index < 0 || padmap::IsAnalog(static_cast<padmap::SteamAction>(index))) return {false, false};
    return {live && padmap::SteamDigital(pad, static_cast<padmap::SteamAction>(index)), true};
}

inline Analog AnalogAnswer(int index, bool live, const padmap::XPad& pad) {
    if (index < 0 || !padmap::IsAnalog(static_cast<padmap::SteamAction>(index))) return {0, 0.0f, 0.0f, false};
    const auto a = static_cast<padmap::SteamAction>(index);
    const bool trigger = a == padmap::SteamAction::LeftTrigger || a == padmap::SteamAction::RightTrigger;
    Analog out{trigger ? padmap::kSteamModeTrigger : padmap::kSteamModeJoystickMove, 0.0f, 0.0f, true};
    if (live) padmap::SteamAnalog(pad, a, out.x, out.y);
    return out;
}

}  // namespace rv::steamvirtual
