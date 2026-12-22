#pragma once

// Which of the game's input APIs the VR controls go through (input/InputHooks.cpp), and how the
// hooks find ISteamInput's functions. Pure (no Windows code): input_route_selftest.
//
// The game can read a pad two ways (docs/RE-NOTES.md 3): Steam Input's action API (ISteamInput006,
// served by steamclient64.dll) or XInputGetState. The owner's earlier project saw only Steam Input
// in use with Steam running. Both routes are built; each second the hooks' counts choose one, and a
// switch file next to the game's exe forces one.

#include <cstddef>
#include <cstdint>

namespace rv::inputroute {

// Switch files next to the game's exe.
inline constexpr const wchar_t* kProbeFile = L"rubiconvr_input_probe.txt";    // the probe's counts in the log
inline constexpr const wchar_t* kSteamFile = L"rubiconvr_input_steam.txt";    // force the Steam Input route
inline constexpr const wchar_t* kXInputFile = L"rubiconvr_input_xinput.txt";  // force the XInput route
inline constexpr const wchar_t* kOffFile = L"rubiconvr_input_off.txt";        // VR controls never reach the game

enum class Route : uint8_t { None, Steam, XInput };
enum class Force : uint8_t { Auto, Steam, XInput, Off };

inline const char* RouteName(Route r) {
    switch (r) {
        case Route::Steam: return "steam";
        case Route::XInput: return "xinput";
        default: return "none";
    }
}

inline const char* ForceName(Force f) {
    switch (f) {
        case Force::Steam: return "forced steam";
        case Force::XInput: return "forced xinput";
        case Force::Off: return "off";
        default: return "auto";
    }
}

// The switch files present -> the mode. Off wins; both forces at once: auto (said in the log).
inline Force ForceFromSwitches(bool steam, bool xinput, bool off) {
    if (off) return Force::Off;
    if (steam && !xinput) return Force::Steam;
    if (xinput && !steam) return Force::XInput;
    return Force::Auto;
}

// The game's reads in the last window (about a second), counted by the hooks.
struct Window {
    uint32_t steamReads = 0;   // ISteamInput RunFrame, GetConnectedControllers, Get*ActionData
    uint32_t xinputReads = 0;  // XInputGetState / XInputGetStateEx (outermost calls only)
};

// The route for the next window. Auto: Steam Input when the game read it at all (the evidence
// so far, and it is the API its manifest is for), else XInput when it polled that, else the last
// choice stays (a loading screen reads nothing).
inline Route Choose(Force force, const Window& w, Route previous) {
    switch (force) {
        case Force::Off: return Route::None;
        case Force::Steam: return Route::Steam;
        case Force::XInput: return Route::XInput;
        case Force::Auto: break;
    }
    if (w.steamReads > 0) return Route::Steam;
    if (w.xinputReads > 0) return Route::XInput;
    return previous;
}

// ---- ISteamInput's vtable, read from steam_api64.dll's flat exports -----------------------------
// steam_api64.dll exports SteamAPI_ISteamInput_<Method>(self, ...): a thunk that calls the C++
// method through `self`'s vtable. Read live (this PC's copy, 2026-12-21, with dumpbin /disasm):
//   RunFrame:              48 8B 01  48 FF 60 18                     mov rax,[rcx]; jmp [rax+18h]
//   GetDigitalActionHandle 48 8B 01  48 FF A0 80 00 00 00            jmp [rax+80h]
//   GetDigitalActionData:  48 83 EC 28  48 8B 01 ... FF 90 88 00 00 00  call [rax+88h] (struct return)
//   GetAnalogActionData:   ... 48 8B 02 ... FF 90 A8 00 00 00           call [rax+A8h]
// So the slot is read from the thunk, not assumed; the slots below are only the cross-check.

inline constexpr int kSlotRunFrame = 3;
inline constexpr int kSlotGetConnectedControllers = 6;
inline constexpr int kSlotGetActionSetHandle = 9;
inline constexpr int kSlotActivateActionSet = 10;
inline constexpr int kSlotGetDigitalActionHandle = 16;
inline constexpr int kSlotGetDigitalActionData = 17;
inline constexpr int kSlotGetAnalogActionHandle = 20;
inline constexpr int kSlotGetAnalogActionData = 21;
inline constexpr int kSlotGetDigitalActionOrigins = 18;
inline constexpr int kSlotGetAnalogActionOrigins = 22;
inline constexpr int kSlotGetInputTypeForHandle = 37;

// The vtable byte offset a flat thunk calls or jumps through, or -1 when its code is not the
// expected shape: a `mov rax,[rcx]`, `mov rax,[rdx]` or `mov r10,[rcx]` first (the 5-argument
// methods, e.g. GetDigitalActionOrigins: 4C 8B 11, 49 FF A2 90 00 00 00), then `jmp/call
// [that register+disp]`, before any ret or int3, within `size` bytes.
inline int VtableOffsetFromThunk(const uint8_t* code, size_t size) {
    if (!code) return -1;
    bool loaded = false;
    uint8_t loadedRm = 0;  // the low 3 bits of the register holding the vtable (rax 0, r10 2)
    for (size_t i = 0; i + 2 < size; ++i) {
        const uint8_t b = code[i];
        if (!loaded) {
            if (b == 0x48 && code[i + 1] == 0x8B && (code[i + 2] == 0x01 || code[i + 2] == 0x02)) {
                loaded = true;
                loadedRm = 0;
                i += 2;
                continue;
            }
            if (b == 0x4C && code[i + 1] == 0x8B && code[i + 2] == 0x11) {
                loaded = true;
                loadedRm = 2;
                i += 2;
                continue;
            }
            if (b == 0xC3 || b == 0xCC) return -1;
            continue;
        }
        if (b == 0xC3 || b == 0xCC) return -1;
        if (b != 0xFF) continue;
        const uint8_t modrm = code[i + 1];
        // FF /2 (call) and FF /4 (jmp), [reg + disp8] (mod 01) or [reg + disp32] (mod 10).
        const uint8_t reg = (modrm >> 3) & 7, mod = modrm >> 6, rm = modrm & 7;
        if ((reg != 2 && reg != 4) || rm != loadedRm) continue;
        int offset = -1;
        if (mod == 1) {
            offset = code[i + 2];
        } else if (mod == 2 && i + 5 < size) {
            offset = static_cast<int>(static_cast<uint32_t>(code[i + 2]) | (static_cast<uint32_t>(code[i + 3]) << 8) |
                                      (static_cast<uint32_t>(code[i + 4]) << 16) |
                                      (static_cast<uint32_t>(code[i + 5]) << 24));
        } else {
            continue;
        }
        if (offset < 0 || offset % 8 != 0 || offset >= 0x800) return -1;
        return offset;
    }
    return -1;
}

// The slot to hook: the thunk's, else (no thunk, or not the expected shape) -1, never a guess.
inline int SlotFromThunk(const uint8_t* code, size_t size) {
    const int offset = VtableOffsetFromThunk(code, size);
    return offset < 0 ? -1 : offset / 8;
}

}  // namespace rv::inputroute
