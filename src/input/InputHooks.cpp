// The VR controls into the game, and the input probe (input/InputHooks.h). The inline-hook pattern
// (the trampoline published after the hook is made, a detour that enters first waits for it, every
// target checked against the game's image and an allow-list) is adapted from this repo's
// render/PresentHook.cpp, itself from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same
// author), src/platform/Probe.cpp at commit 088f0ed6b.
#include "input/InputHooks.h"

#include <windows.h>
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#include <xinput.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

#include <safetyhook.hpp>

#include "blade/BladeInput.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "input/HolsterHold.h"
#include "input/InputRoute.h"
#include "input/PadMap.h"
#include "input/PadSnapshot.h"
#include "input/PitchInject.h"
#include "input/RealPad.h"
#include "input/SteamVirtual.h"
#include "input/StickFrame.h"
#include "input/TriggerHold.h"
#include "input/TurnInject.h"
#include "push/PushPad.h"
#include "render/HookTarget.h"
#include "xr/XrInput.h"

namespace rv::inputhooks {
namespace {

using inputroute::Force;
using inputroute::Route;
using padmap::SteamAction;
using padmap::XPad;

constexpr uint64_t kPadMaxAgeMs = 250;  // an older VR pad is not live (the headset stopped syncing)
// The VR controller's Steam Input handle when no real one is connected ("RVEYES" and 1).
constexpr uint64_t kFakeHandle = 0x5256455945530001ull;
constexpr int kSteamInputTypeXBoxOne = 3;  // ESteamInputType k_ESteamInputType_XBoxOneController

std::atomic<bool> g_running{false};
std::thread g_thread;
std::wstring g_exeDir;
bool g_probe = false;
bool g_inject = false;
// Answer Steam Input with our own handles where Steam has none (input/SteamVirtual.h): VR controls on
// and the route not forced to XInput. On from the first call: the game asks for its handles once.
bool g_virtual = false;
Force g_force = Force::Auto;
std::atomic<Route> g_route{Route::None};

// ---- The guard ----------------------------------------------------------------------------------

bool ModuleOf(const void* address, char* name, size_t size) {
    HMODULE m = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(address), &m) ||
        !m) {
        if (size) name[0] = '\0';
        return false;
    }
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(m, path, MAX_PATH);
    char narrow[MAX_PATH * 4]{};
    WideCharToMultiByte(CP_UTF8, 0, path, -1, narrow, sizeof(narrow), nullptr, nullptr);
    strncpy_s(name, size, hooktarget::BaseName(narrow), _TRUNCATE);
    return true;
}

// In a DLL out of Windows' own folder. By its name alone a mod's dinput8.dll beside the game would pass for Windows'.
bool InSystem32(const void* address) {
    HMODULE m = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(address), &m) || !m) return false;
    wchar_t path[MAX_PATH]{}, system[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(m, path, MAX_PATH);
    const UINT s = GetSystemDirectoryW(system, MAX_PATH);
    return n > s && n < MAX_PATH && s > 0 && s < MAX_PATH && _wcsnicmp(path, system, s) == 0 && path[s] == L'\\';
}

bool InsideGameExe(const void* address) {
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!base) return false;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    return hooktarget::InsideImage(reinterpret_cast<uintptr_t>(address), base, nt->OptionalHeader.SizeOfImage);
}

// Inline-hooks `target` with `detour` unless it is in the game's exe or outside the input list.
// The trampoline goes to `original` (released after the hook exists).
bool HookAt(SafetyHookInline& hook, std::atomic<void*>& original, void* target, void* detour, const char* what) {
    if (!target) return false;
    char name[MAX_PATH]{};
    const bool inModule = ModuleOf(target, name, sizeof(name));
    if (InsideGameExe(target) || !inModule || !hooktarget::AllowedInputModule(name) || (hooktarget::SameModule(name, "dinput8.dll") && !InSystem32(target))) {
        Log("input hooks: %s at %p is in %s: NOT hooked (only system input and Steam DLLs; never the game's exe)",
            what, target, inModule ? name : "no module");
        return false;
    }
    hook = safetyhook::create_inline(target, detour);
    if (!hook) {
        Log("input hooks: FAILED to hook %s at %p (%s)", what, target, name);
        return false;
    }
    original.store(hook.original<void*>(), std::memory_order_release);
    Log("input hooks: %s inline-hooked at %p (%s)", what, target, name);
    return true;
}

void* WaitFor(const std::atomic<void*>& slot) {
    void* p = slot.load(std::memory_order_acquire);
    while (!p) {
        YieldProcessor();
        p = slot.load(std::memory_order_acquire);
    }
    return p;
}

bool SwitchOn(const wchar_t* file) {
    return GetFileAttributesW((g_exeDir + file).c_str()) != INVALID_FILE_ATTRIBUTES;
}

// The VR pad, when the headset synced it lately with focus; `changes` counts its changes.
bool VrPad(XPad& out, uint32_t* changes = nullptr) {
    padsnapshot::Published p;
    if (!xrinput::NewestPad(p) || !padsnapshot::Live(p, GetTickCount64(), kPadMaxAgeMs)) return false;
    out = p.pad;
    if (changes) *changes = p.changes;
    return true;
}

bool Injecting(Route route) { return g_inject && g_route.load(std::memory_order_relaxed) == route; }

// The body lock's auto-turn (input/TurnInject.h, body/BodyLock.h) added to the right stick's X the game
// is about to read; `x` back unchanged when there is none or the stick is already the player's.
float WithTurn(float x) {
    const float inject = turninject::Current(static_cast<uint32_t>(GetTickCount64()));
    if (inject == 0.0f) return x;
    const float out = turninject::Add(x, inject);
    if (out != x) {
        turninject::NoteServed();
        static std::atomic<bool> logged{false};
        if (!logged.exchange(true)) {
            Log("input: the body lock's auto-turn reached the game: right stick X %+.2f -> %+.2f (route %s)", x, out,
                inputroute::RouteName(g_route.load(std::memory_order_relaxed)));
        }
    }
    return out;
}

// The boost steering's up and down (input/PitchInject.h, body/BoostSteer.h) added to the right stick's Y the game is about to
// read; `x`, `y`: the player's own stick, before the auto-turn.
float WithTilt(float x, float y) {
    const float inject = pitchinject::Current(static_cast<uint32_t>(GetTickCount64()));
    if (inject == 0.0f) return y;
    const float out = pitchinject::Add(x, y, inject);
    if (out != y) {
        pitchinject::NoteServed();
        static std::atomic<bool> logged{false};
        if (!logged.exchange(true)) {
            Log("input: the boost steering reached the game: right stick Y %+.2f -> %+.2f (route %s)", y, out,
                inputroute::RouteName(g_route.load(std::memory_order_relaxed)));
        }
    }
    return out;
}

// The player's frame (input/StickFrame.h, docs/LOCK-ON.md): the left stick the game is about to read turned so that
// forward is where the player looks.
void InPlayersFrame(float* x, float* y) {
    const float x0 = *x, y0 = *y;
    if (!stickframe::TurnLeft(x, y, static_cast<uint32_t>(GetTickCount64()))) return;
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true)) {
        Log("input: the left stick reached the game turned to where the player looks: (%+.2f,%+.2f) -> (%+.2f,%+.2f) (route %s)",
            x0, y0, *x, *y, inputroute::RouteName(g_route.load(std::memory_order_relaxed)));
    }
}

// The VR pad for the game: under lock-on its right stick is withheld (it turns the view).
bool VrPadForGame(XPad& out, uint32_t* changes = nullptr) {
    if (!VrPad(out, changes)) return false;
    // The energy blade: a melee weapon's trigger is its switch, not the game's slash (blade/BladeInput.h).
    blade::input::Apply(&out, static_cast<uint32_t>(GetTickCount64()));
    if (changes) *changes += blade::input::Changes();
    stickframe::HoldRight(&out, static_cast<uint32_t>(GetTickCount64()));
    triggerhold::Apply(&out, static_cast<uint32_t>(GetTickCount64()));  // reloads by hand: an empty weapon's trigger
    holsterhold::Apply(&out, static_cast<uint32_t>(GetTickCount64()));  // holsters: a grip behind the shoulder, a stowed weapon's trigger
    swordpush::pad::Apply(&out, static_cast<uint32_t>(GetTickCount64()));  // the sword's push, `way boost`: a quick boost at the enemy
    return true;
}
// Its buttons alone, for the calls that ask for one: a grip that is a holster's is not the shoulder weapon's.
bool VrButtonsForGame(XPad& out) {
    if (!VrPad(out)) return false;
    triggerhold::Buttons(&out, static_cast<uint32_t>(GetTickCount64()));  // a weapon's part in the hand (docs/RELOAD-PARTS.md)
    holsterhold::Buttons(&out, static_cast<uint32_t>(GetTickCount64()));
    swordpush::pad::Buttons(&out, static_cast<uint32_t>(GetTickCount64()));
    return true;
}

// ---- Counters (cumulative; the thread logs the differences) ---------------------------------------

enum Count : int {
    kXGetState0, kXGetState1, kXGetState2,  // per DLL: 1_4, 1_3, 9_1_0 (outermost calls)
    kXGetStateEx, kXGetCaps, kXReads,
    kSRunFrame, kSConnected, kSSetHandle, kSActivate, kSDigitalHandle, kSAnalogHandle, kSDigital, kSAnalog,
    kSInputType, kSOrigins, kSReads,
    kDKeyboardState, kDMouseState, kDOtherState, kDKeyboardData, kDMouseData, kDOtherData,
    kServedSteam, kServedXInput,
    kCountCount,
};
std::atomic<uint32_t> g_counts[kCountCount];
std::atomic<int> g_lastConnected{-1};

void Bump(int c) { g_counts[c].fetch_add(1, std::memory_order_relaxed); }

// ---- Route B: XInput ---------------------------------------------------------------------------

constexpr const wchar_t* kXInputDlls[3] = {L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll"};
constexpr const char* kXInputNames[3] = {"xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"};

using PFN_XGetState = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
using PFN_XGetCaps = DWORD(WINAPI*)(DWORD, DWORD, XINPUT_CAPABILITIES*);

enum class XKind { State, StateEx, Caps };
struct XSlot {
    SafetyHookInline hook;
    std::atomic<void*> original{nullptr};
    void* target = nullptr;
    int dll = 0;
    XKind kind = XKind::State;
};
constexpr int kXSlots = 9;  // 3 DLLs x (GetState, GetStateEx, GetCapabilities)
XSlot g_x[kXSlots];
bool g_xDllDone[3] = {};
thread_local int t_xDepth = 0;

struct XScope {
    XScope() { ++t_xDepth; }
    ~XScope() { --t_xDepth; }
};

void ToXInput(const XPad& p, XINPUT_GAMEPAD& g) {
    g.wButtons = p.buttons;
    g.bLeftTrigger = p.leftTrigger;
    g.bRightTrigger = p.rightTrigger;
    g.sThumbLX = p.lx;
    g.sThumbLY = p.ly;
    g.sThumbRX = p.rx;
    g.sThumbRY = p.ry;
}

XPad FromXInput(const XINPUT_GAMEPAD& g) {
    XPad p;
    p.buttons = g.wButtons;
    p.leftTrigger = g.bLeftTrigger;
    p.rightTrigger = g.bRightTrigger;
    p.lx = g.sThumbLX;
    p.ly = g.sThumbLY;
    p.rx = g.sThumbRX;
    p.ry = g.sThumbRY;
    return p;
}

// Snap turns and the turning speed, for a gamepad that the game reads by itself (docs/COMFORT.md).
XPad HeldReal(XPad p) {
    float x = 0;
    if (stickframe::RealX(static_cast<uint32_t>(GetTickCount64()), &x)) p.rx = padmap::ToShort(x), p.ry = 0;
    return p;
}

DWORD OnGetState(int slot, DWORD user, XINPUT_STATE* state) {
    const auto call = reinterpret_cast<PFN_XGetState>(WaitFor(g_x[slot].original));
    XScope scope;
    DWORD result = call(user, state);
    if (t_xDepth != 1) return result;  // xinput9_1_0 calling into xinput1_4: counted once
    Bump(g_x[slot].kind == XKind::StateEx ? kXGetStateEx : kXGetState0 + g_x[slot].dll);
    Bump(kXReads);
    XPad vr;
    uint32_t packet = 0;  // the VR pad's change count: a new packet number whenever it changes
    if (user != 0 || !state || !Injecting(Route::XInput) || !VrPadForGame(vr, &packet)) return result;
    if (result == ERROR_SUCCESS) {
        const XPad merged = padmap::Merge(HeldReal(FromXInput(state->Gamepad)), vr);
        ToXInput(merged, state->Gamepad);
        state->dwPacketNumber += packet;
    } else {
        // No real pad in slot 0: the VR pad is the pad.
        state->dwPacketNumber = packet;
        ToXInput(vr, state->Gamepad);
        result = ERROR_SUCCESS;
    }
    {
        // The body lock's auto-turn on the right stick's X (a new packet number whenever it changes).
        const float rx = state->Gamepad.sThumbRX / 32767.0f;
        const float ry = state->Gamepad.sThumbRY / 32767.0f;
        const float turned = WithTurn(rx), tilted = WithTilt(rx, ry);
        if (turned != rx) state->Gamepad.sThumbRX = padmap::ToShort(turned);
        if (tilted != ry) state->Gamepad.sThumbRY = padmap::ToShort(tilted);
        // And the left stick in the player's frame.
        float lx = state->Gamepad.sThumbLX / 32767.0f, ly = state->Gamepad.sThumbLY / 32767.0f;
        InPlayersFrame(&lx, &ly);
        if (lx != state->Gamepad.sThumbLX / 32767.0f || ly != state->Gamepad.sThumbLY / 32767.0f) {
            state->Gamepad.sThumbLX = padmap::ToShort(lx);
            state->Gamepad.sThumbLY = padmap::ToShort(ly);
        }
        state->dwPacketNumber += turninject::Changes() + pitchinject::Changes() + stickframe::Changes() + triggerhold::Changes() + holsterhold::Changes() +
                                 swordpush::pad::Changes();
    }
    if (!padmap::IsNeutral(vr)) {
        Bump(kServedXInput);
        static std::atomic<bool> logged{false};
        if (!logged.exchange(true)) {
            Log("input: VR controls reached the game through XInputGetState (%s, user 0, buttons 0x%04X)",
                kXInputNames[g_x[slot].dll], static_cast<unsigned>(vr.buttons));
        }
    }
    return result;
}

DWORD OnGetCaps(int slot, DWORD user, DWORD flags, XINPUT_CAPABILITIES* caps) {
    const auto call = reinterpret_cast<PFN_XGetCaps>(WaitFor(g_x[slot].original));
    XScope scope;
    DWORD result = call(user, flags, caps);
    if (t_xDepth != 1) return result;
    Bump(kXGetCaps);
    XPad vr;
    if (user != 0 || !caps || result == ERROR_SUCCESS || !Injecting(Route::XInput) || !VrPad(vr)) return result;
    std::memset(caps, 0, sizeof(*caps));
    caps->Type = XINPUT_DEVTYPE_GAMEPAD;
    caps->SubType = XINPUT_DEVSUBTYPE_GAMEPAD;
    caps->Gamepad.wButtons = 0xF3FF;
    caps->Gamepad.bLeftTrigger = caps->Gamepad.bRightTrigger = 0xFF;
    caps->Gamepad.sThumbLX = caps->Gamepad.sThumbLY = caps->Gamepad.sThumbRX = caps->Gamepad.sThumbRY =
        static_cast<SHORT>(0xFFC0);
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true)) Log("input: XInput slot 0 had no pad: the VR controller is reported there");
    return ERROR_SUCCESS;
}

// A real pad as Windows has it, for input/RealPad.h: past our own detour, which would lay the VR pad over it.
bool ReadRealPad(unsigned slot, XPad* out) {
    static const auto get = [] {
        HMODULE m = LoadLibraryExW(kXInputDlls[0], nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return m ? reinterpret_cast<PFN_XGetState>(GetProcAddress(m, "XInputGetState")) : nullptr;
    }();
    XINPUT_STATE state{};
    XScope scope;  // the detour passes a call from inside another through untouched
    if (!get || get(slot, &state) != ERROR_SUCCESS) return false;
    *out = padmap::Rested(FromXInput(state.Gamepad));
    return true;
}

template <int I> DWORD WINAPI XDetourState(DWORD user, XINPUT_STATE* state) { return OnGetState(I, user, state); }
template <int I> DWORD WINAPI XDetourCaps(DWORD user, DWORD flags, XINPUT_CAPABILITIES* caps) {
    return OnGetCaps(I, user, flags, caps);
}

template <int I> void* XDetourFor(XKind kind) {
    return kind == XKind::Caps ? reinterpret_cast<void*>(&XDetourCaps<I>) : reinterpret_cast<void*>(&XDetourState<I>);
}

void* XDetour(int slot, XKind kind) {
    switch (slot) {
        case 0: return XDetourFor<0>(kind);
        case 1: return XDetourFor<1>(kind);
        case 2: return XDetourFor<2>(kind);
        case 3: return XDetourFor<3>(kind);
        case 4: return XDetourFor<4>(kind);
        case 5: return XDetourFor<5>(kind);
        case 6: return XDetourFor<6>(kind);
        case 7: return XDetourFor<7>(kind);
        case 8: return XDetourFor<8>(kind);
        default: return nullptr;
    }
}

// Each xinput DLL the game has loaded (a late load is caught on a later pass). A forwarded export
// that lands on a function already hooked is skipped.
void TryHookXInput() {
    for (int dll = 0; dll < 3; ++dll) {
        if (g_xDllDone[dll]) continue;
        HMODULE m = GetModuleHandleW(kXInputDlls[dll]);
        if (!m) continue;
        g_xDllDone[dll] = true;
        struct Entry {
            const char* name;
            XKind kind;
            const char* what;
        };
        const Entry entries[3] = {{"XInputGetState", XKind::State, "XInputGetState"},
                                  {reinterpret_cast<const char*>(static_cast<uintptr_t>(100)), XKind::StateEx,
                                   "XInputGetStateEx (ordinal 100)"},
                                  {"XInputGetCapabilities", XKind::Caps, "XInputGetCapabilities"}};
        for (const Entry& e : entries) {
            void* target = reinterpret_cast<void*>(GetProcAddress(m, e.name));
            if (!target) continue;
            bool seen = false;
            for (const XSlot& s : g_x) seen = seen || s.target == target;
            if (seen) continue;
            int slot = -1;
            for (int i = 0; i < kXSlots && slot < 0; ++i) {
                if (!g_x[i].target) slot = i;
            }
            if (slot < 0) break;
            g_x[slot].target = target;
            g_x[slot].dll = dll;
            g_x[slot].kind = e.kind;
            char what[96];
            std::snprintf(what, sizeof(what), "%s of %s", e.what, kXInputNames[dll]);
            HookAt(g_x[slot].hook, g_x[slot].original, target, XDetour(slot, e.kind), what);
        }
    }
}

// ---- Route A: Steam Input (ISteamInput006 in steamclient64.dll) --------------------------------

#pragma pack(push, 1)  // isteaminput.h packs these
struct DigitalData {
    bool state;
    bool active;
};
struct AnalogData {
    int mode;
    float x;
    float y;
    bool active;
};
#pragma pack(pop)
static_assert(sizeof(DigitalData) == 2 && sizeof(AnalogData) == 13);

// The C++ methods as MSVC calls them: `this` first; a returned struct through a pointer after it
// (MSVC returns every struct from a member function that way; the flat thunks show it:
// `lea rdx,[rsp+30h]` before the call).
using PFN_RunFrame = void (*)(void*, bool);
using PFN_GetConnected = int (*)(void*, uint64_t*);
using PFN_GetHandle = uint64_t (*)(void*, const char*);
using PFN_Activate = void (*)(void*, uint64_t, uint64_t);
using PFN_GetDigital = DigitalData* (*)(void*, DigitalData*, uint64_t, uint64_t);
using PFN_GetAnalog = AnalogData* (*)(void*, AnalogData*, uint64_t, uint64_t);
using PFN_GetInputType = int (*)(void*, uint64_t);
using PFN_GetOrigins = int (*)(void*, uint64_t, uint64_t, uint64_t, int*);

enum SteamMethod : int {
    kRunFrame, kGetConnected, kGetSetHandle, kActivate, kGetDigitalHandle, kGetDigital, kGetAnalogHandle,
    kGetAnalog, kGetInputType, kGetDigitalOrigins, kGetAnalogOrigins, kSteamMethods,
};
struct SteamHook {
    const char* flat;  // steam_api64.dll's export
    int expectedSlot;
    SafetyHookInline hook;
    std::atomic<void*> original{nullptr};
};
SteamHook g_s[kSteamMethods] = {
    {"SteamAPI_ISteamInput_RunFrame", inputroute::kSlotRunFrame, {}, {}},
    {"SteamAPI_ISteamInput_GetConnectedControllers", inputroute::kSlotGetConnectedControllers, {}, {}},
    {"SteamAPI_ISteamInput_GetActionSetHandle", inputroute::kSlotGetActionSetHandle, {}, {}},
    {"SteamAPI_ISteamInput_ActivateActionSet", inputroute::kSlotActivateActionSet, {}, {}},
    {"SteamAPI_ISteamInput_GetDigitalActionHandle", inputroute::kSlotGetDigitalActionHandle, {}, {}},
    {"SteamAPI_ISteamInput_GetDigitalActionData", inputroute::kSlotGetDigitalActionData, {}, {}},
    {"SteamAPI_ISteamInput_GetAnalogActionHandle", inputroute::kSlotGetAnalogActionHandle, {}, {}},
    {"SteamAPI_ISteamInput_GetAnalogActionData", inputroute::kSlotGetAnalogActionData, {}, {}},
    {"SteamAPI_ISteamInput_GetInputTypeForHandle", inputroute::kSlotGetInputTypeForHandle, {}, {}},
    {"SteamAPI_ISteamInput_GetDigitalActionOrigins", inputroute::kSlotGetDigitalActionOrigins, {}, {}},
    {"SteamAPI_ISteamInput_GetAnalogActionOrigins", inputroute::kSlotGetAnalogActionOrigins, {}, {}},
};
void* g_steamInput = nullptr;              // ISteamInput006
std::atomic<void*> g_steamSelf{nullptr};    // the same, published when the hooks are in: the detours act only on it
bool g_steamDone = false;
std::atomic<bool> g_gameUsedSteamInput{false};
std::atomic<uint64_t> g_actionHandles[padmap::kSteamActionCount];
std::atomic<uint32_t> g_actionLogged{0};  // bit per action: its handle was logged
std::atomic<int> g_otherNamesLogged{0};

template <typename Fn> Fn Original(int m) { return reinterpret_cast<Fn>(WaitFor(g_s[m].original)); }

// Whether `self` is the ISteamInput006 the hooks were made from (Steam keeps one per user: the
// game's). Anything else passes straight through untouched and is never read (a function Steam's
// linker shared with another class could be called with any first argument); said once.
bool IsSteamInput(void* self) {
    void* ours = g_steamSelf.load(std::memory_order_acquire);
    if (self && self == ours) return true;
    static std::atomic<bool> logged{false};
    if (ours && !logged.exchange(true)) {
        Log("input: steam input: a hooked method was called with %p, not the ISteamInput %p we know: passed through",
            self, ours);
    }
    return false;
}

void NoteGameCall() {
    if (!g_gameUsedSteamInput.load(std::memory_order_relaxed)) g_gameUsedSteamInput.store(true);
}

// A handle the game got for an action name: Steam's (kept, so its data can be merged with the VR
// pad) or ours. Each manifest name is logged once; other names up to 16 times.
void RememberHandle(const char* name, uint64_t handle, bool analog, bool ours) {
    const int index = padmap::SteamActionIndex(name);
    if (index < 0 || padmap::IsAnalog(static_cast<SteamAction>(index)) != analog) {
        if (handle && g_otherNamesLogged.fetch_add(1) < 16) {
            Log("input: steam input: the game asks for %s action '%s' (handle 0x%llX, %s): not in the manifest's list",
                analog ? "analogue" : "digital", name ? name : "(null)", static_cast<unsigned long long>(handle),
                ours ? "ours, reads at rest" : "Steam's");
        }
        return;
    }
    if (!handle) return;
    if (!ours) g_actionHandles[index].store(handle, std::memory_order_release);
    const uint32_t bit = 1u << index;
    if (!(g_actionLogged.fetch_or(bit) & bit)) {
        Log("input: steam input: %s action '%s' is handle 0x%llX (%s)", analog ? "analogue" : "digital",
            padmap::kSteamActionNames[index], static_cast<unsigned long long>(handle),
            ours ? "ours: Steam had none" : "Steam's");
    }
}

// The game's action a handle is (digital and analogue handles are separate numbers), or -1.
int ActionOf(uint64_t handle, bool analog) {
    if (!handle) return -1;
    for (int i = 0; i < padmap::kSteamActionCount; ++i) {
        if (padmap::IsAnalog(static_cast<SteamAction>(i)) != analog) continue;
        if (g_actionHandles[i].load(std::memory_order_relaxed) == handle) return i;
    }
    return -1;
}

void NoteSteamServed(int action) {
    Bump(kServedSteam);
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true)) {
        Log("input: VR controls reached the game through Steam Input (first VR value served: '%s')",
            padmap::kSteamActionNames[action]);
    }
}

void SteamRunFrame(void* self, bool reserved) {
    const auto call = Original<PFN_RunFrame>(kRunFrame);
    if (IsSteamInput(self)) {
        Bump(kSRunFrame);  // not a read: the route goes by controllers and action data
        NoteGameCall();
    }
    call(self, reserved);
}

int SteamGetConnected(void* self, uint64_t* out) {
    const auto call = Original<PFN_GetConnected>(kGetConnected);
    int n = call(self, out);
    if (!IsSteamInput(self)) return n;
    Bump(kSConnected);
    Bump(kSReads);
    NoteGameCall();
    // Reported whenever the VR controls are on (not only while the headset syncs them): a pad that
    // came and went would make the game drop it.
    if (n == 0 && out && g_virtual && g_route.load(std::memory_order_relaxed) != Route::XInput) {
        out[0] = kFakeHandle;
        n = 1;
        static std::atomic<bool> logged{false};
        if (!logged.exchange(true)) {
            Log("input: steam input: no controller connected: the VR controllers are reported as one (handle 0x%llX)",
                static_cast<unsigned long long>(kFakeHandle));
        }
    }
    g_lastConnected.store(n, std::memory_order_relaxed);
    return n;
}

uint64_t SteamGetSetHandle(void* self, const char* name) {
    const auto call = Original<PFN_GetHandle>(kGetSetHandle);
    uint64_t handle = call(self, name);
    if (IsSteamInput(self)) {
        Bump(kSSetHandle);
        NoteGameCall();
        const bool ours = !handle && g_virtual && name;
        if (ours) handle = steamvirtual::SetHandle(name);
        static std::atomic<int> logged{0};
        if (logged.fetch_add(1) < 8) {
            Log("input: steam input: action set '%s' is handle 0x%llX (%s)", name ? name : "(null)",
                static_cast<unsigned long long>(handle), ours ? "ours: Steam had none" : "Steam's");
        }
    }
    return handle;
}

void SteamActivate(void* self, uint64_t input, uint64_t set) {
    const auto call = Original<PFN_Activate>(kActivate);
    if (IsSteamInput(self)) {
        Bump(kSActivate);
        NoteGameCall();
        // Ours (the controller or the set): Steam does not know them.
        if (input == kFakeHandle || steamvirtual::IsKind(set, steamvirtual::kSet)) return;
    }
    call(self, input, set);
}

uint64_t SteamGetDigitalHandle(void* self, const char* name) {
    const auto call = Original<PFN_GetHandle>(kGetDigitalHandle);
    uint64_t handle = call(self, name);
    if (IsSteamInput(self)) {
        Bump(kSDigitalHandle);
        NoteGameCall();
        const bool ours = !handle && g_virtual && name;
        if (ours) handle = steamvirtual::ActionHandle(name, false);
        RememberHandle(name, handle, false, ours);
    }
    return handle;
}

uint64_t SteamGetAnalogHandle(void* self, const char* name) {
    const auto call = Original<PFN_GetHandle>(kGetAnalogHandle);
    uint64_t handle = call(self, name);
    if (IsSteamInput(self)) {
        Bump(kSAnalogHandle);
        NoteGameCall();
        const bool ours = !handle && g_virtual && name;
        if (ours) handle = steamvirtual::ActionHandle(name, true);
        RememberHandle(name, handle, true, ours);
    }
    return handle;
}

DigitalData* SteamGetDigital(void* self, DigitalData* out, uint64_t input, uint64_t action) {
    const auto call = Original<PFN_GetDigital>(kGetDigital);
    if (!IsSteamInput(self) || !out) return call(self, out, input, action);
    Bump(kSDigital);
    Bump(kSReads);
    NoteGameCall();
    XPad vr;
    if (input == kFakeHandle || steamvirtual::IsVirtualAction(action)) {
        // Ours: answered entirely from the VR pad (at rest when the headset is not syncing it).
        const int index = steamvirtual::IsVirtualAction(action) ? steamvirtual::ActionIndex(action, false)
                                                                : ActionOf(action, false);
        const bool live = g_inject && g_route.load(std::memory_order_relaxed) != Route::XInput && VrButtonsForGame(vr);
        const steamvirtual::Digital a = steamvirtual::DigitalAnswer(index, live, vr);
        out->state = a.state;
        out->active = a.active;
        if (a.state) NoteSteamServed(index);
        return out;
    }
    const int index = ActionOf(action, false);
    const bool live = Injecting(Route::Steam) && VrButtonsForGame(vr);
    call(self, out, input, action);
    if (live && index >= 0 && padmap::SteamDigital(vr, static_cast<SteamAction>(index))) {
        out->state = true;
        out->active = true;
        NoteSteamServed(index);
    }
    return out;
}

AnalogData* SteamGetAnalog(void* self, AnalogData* out, uint64_t input, uint64_t action) {
    const auto call = Original<PFN_GetAnalog>(kGetAnalog);
    if (!IsSteamInput(self) || !out) return call(self, out, input, action);
    Bump(kSAnalog);
    Bump(kSReads);
    NoteGameCall();
    XPad vr;
    if (input == kFakeHandle || steamvirtual::IsVirtualAction(action)) {
        const int index = steamvirtual::IsVirtualAction(action) ? steamvirtual::ActionIndex(action, true)
                                                                : ActionOf(action, true);
        const bool vrLive = g_inject && g_route.load(std::memory_order_relaxed) != Route::XInput && VrPadForGame(vr);
        const steamvirtual::Analog a = steamvirtual::AnalogAnswer(index, vrLive, vr);
        out->mode = a.mode;
        out->x = a.x;
        out->y = a.y;
        out->active = a.active;
        // The body lock's auto-turn: added to the right stick's X (the live route, 2026-12-22: the game reads
        // 'right_analog_controls' through our own handle here).
        if (vrLive && index == static_cast<int>(SteamAction::RightStick)) {
            out->y = WithTilt(out->x, out->y);
            out->x = WithTurn(out->x);
        }
        if (vrLive && index == static_cast<int>(SteamAction::LeftStick)) InPlayersFrame(&out->x, &out->y);
        if (a.x != 0.0f || a.y != 0.0f) NoteSteamServed(index);
        return out;
    }
    const int index = ActionOf(action, true);
    const bool live = Injecting(Route::Steam) && VrPadForGame(vr) && index >= 0;
    float x = 0.0f, y = 0.0f;
    if (live) padmap::SteamAnalog(vr, static_cast<SteamAction>(index), x, y);
    const bool trigger = index == static_cast<int>(SteamAction::LeftTrigger) ||
                         index == static_cast<int>(SteamAction::RightTrigger);
    call(self, out, input, action);
    // Without motion controls, a pad that Steam itself hands to the game: its right stick only turns in play, as input/PadMap.h PadInPlay says.
    if (index == static_cast<int>(SteamAction::RightStick) && realpad::Off() && xrinput::ButtonsInPlay()) out->y = 0.0f;
    if (index == static_cast<int>(SteamAction::RightStick) && stickframe::RealX(static_cast<uint32_t>(GetTickCount64()), &out->x)) out->y = 0.0f;  // --- Comfort ---
    if (!live) return out;
    bool served = false;
    if (x != 0.0f || y != 0.0f) {
        if (trigger) {
            if (x > out->x) out->x = x;
        } else {
            out->x = x;
            out->y = y;
        }
        served = true;
    }
    if (index == static_cast<int>(SteamAction::RightStick)) {
        // The body lock's auto-turn, on top of the VR stick or a real pad's (when that one rests).
        const float before = out->active || served ? out->x : 0.0f, up = out->active || served ? out->y : 0.0f;
        const float turned = WithTurn(before), tilted = WithTilt(before, up);
        if (turned != before || tilted != up) {
            out->x = turned;
            out->y = tilted;
            served = true;
        }
    }
    // The left stick, the VR one or a real pad's, in the player's frame.
    if (index == static_cast<int>(SteamAction::LeftStick) && (out->active || served)) InPlayersFrame(&out->x, &out->y);
    if (!served) return out;
    if (!out->active) out->mode = trigger ? padmap::kSteamModeTrigger : padmap::kSteamModeJoystickMove;
    out->active = true;
    NoteSteamServed(index);
    return out;
}

int SteamGetInputType(void* self, uint64_t input) {
    const auto call = Original<PFN_GetInputType>(kGetInputType);
    if (IsSteamInput(self)) {
        Bump(kSInputType);
        if (input == kFakeHandle) return kSteamInputTypeXBoxOne;  // the game shows Xbox glyphs
    }
    return call(self, input);
}

// The button glyphs' origins: none for our controller or our handles (Steam would be asked about
// handles it never made); Steam's own pass through.
int OnOrigins(int m, void* self, uint64_t input, uint64_t set, uint64_t action, int* origins) {
    const auto call = Original<PFN_GetOrigins>(m);
    if (IsSteamInput(self)) {
        Bump(kSOrigins);
        if (input == kFakeHandle || steamvirtual::IsKind(set, steamvirtual::kSet) ||
            steamvirtual::IsVirtualAction(action)) {
            return 0;
        }
    }
    return call(self, input, set, action, origins);
}

int SteamGetDigitalOrigins(void* self, uint64_t input, uint64_t set, uint64_t action, int* origins) {
    return OnOrigins(kGetDigitalOrigins, self, input, set, action, origins);
}

int SteamGetAnalogOrigins(void* self, uint64_t input, uint64_t set, uint64_t action, int* origins) {
    return OnOrigins(kGetAnalogOrigins, self, input, set, action, origins);
}

void* SteamDetour(int m) {
    switch (m) {
        case kRunFrame: return reinterpret_cast<void*>(&SteamRunFrame);
        case kGetConnected: return reinterpret_cast<void*>(&SteamGetConnected);
        case kGetSetHandle: return reinterpret_cast<void*>(&SteamGetSetHandle);
        case kActivate: return reinterpret_cast<void*>(&SteamActivate);
        case kGetDigitalHandle: return reinterpret_cast<void*>(&SteamGetDigitalHandle);
        case kGetDigital: return reinterpret_cast<void*>(&SteamGetDigital);
        case kGetAnalogHandle: return reinterpret_cast<void*>(&SteamGetAnalogHandle);
        case kGetAnalog: return reinterpret_cast<void*>(&SteamGetAnalog);
        case kGetInputType: return reinterpret_cast<void*>(&SteamGetInputType);
        case kGetDigitalOrigins: return reinterpret_cast<void*>(&SteamGetDigitalOrigins);
        case kGetAnalogOrigins: return reinterpret_cast<void*>(&SteamGetAnalogOrigins);
        default: return nullptr;
    }
}

// Once Steam is up (the game called SteamAPI_Init): ISteamInput006 from the Steam API, each method's
// slot read from its flat thunk, the method in steamclient64.dll hooked inline.
void TryHookSteam() {
    if (g_steamDone) return;
    HMODULE api = GetModuleHandleW(L"steam_api64.dll");
    if (!api) return;
    using PFN_GetHSteamUser = int (*)();
    using PFN_FindOrCreate = void* (*)(int, const char*);
    const auto getUser = reinterpret_cast<PFN_GetHSteamUser>(GetProcAddress(api, "SteamAPI_GetHSteamUser"));
    const auto findOrCreate =
        reinterpret_cast<PFN_FindOrCreate>(GetProcAddress(api, "SteamInternal_FindOrCreateUserInterface"));
    if (!getUser || !findOrCreate) {
        g_steamDone = true;
        Log("input hooks: steam_api64.dll has no SteamAPI_GetHSteamUser/SteamInternal_FindOrCreateUserInterface: "
            "no Steam Input route");
        return;
    }
    const int user = getUser();
    if (!user) return;  // SteamAPI_Init has not run yet
    g_steamDone = true;
    void* steamInput = findOrCreate(user, "SteamInput006");
    if (!steamInput) {
        Log("input hooks: Steam gave no SteamInput006 interface: no Steam Input route");
        return;
    }
    void** vtable = *static_cast<void***>(steamInput);
    char where[MAX_PATH]{};
    ModuleOf(vtable, where, sizeof(where));
    Log("input hooks: Steam Input: ISteamInput006 %p, its vtable %p in %s", steamInput, static_cast<void*>(vtable),
        where[0] ? where : "no module");
    g_steamInput = steamInput;
    int hooked = 0;
    for (int m = 0; m < kSteamMethods; ++m) {
        SteamHook& h = g_s[m];
        const auto* thunk = reinterpret_cast<const uint8_t*>(GetProcAddress(api, h.flat));
        const int slot = thunk ? inputroute::SlotFromThunk(thunk, 48) : -1;
        if (slot < 0) {
            Log("input hooks: %s: %s: NOT hooked", h.flat, thunk ? "its thunk is not the expected shape" : "no export");
            continue;
        }
        if (slot != h.expectedSlot) {
            Log("input hooks: %s calls vtable slot %d (SteamInput006's header says %d): the thunk's is used", h.flat,
                slot, h.expectedSlot);
        }
        void* target = vtable[slot];
        bool shared = false;
        for (int o = 0; o < m; ++o) {
            const auto* other = reinterpret_cast<const uint8_t*>(GetProcAddress(api, g_s[o].flat));
            const int os = other ? inputroute::SlotFromThunk(other, 48) : -1;
            shared = shared || (os >= 0 && vtable[os] == target);
        }
        if (shared) {
            Log("input hooks: %s's method %p is shared with another hooked method: NOT hooked", h.flat, target);
            continue;
        }
        char what[96];
        std::snprintf(what, sizeof(what), "ISteamInput %s (slot %d)", h.flat + 21, slot);
        if (HookAt(h.hook, h.original, target, SteamDetour(m), what)) ++hooked;
    }
    // The detours act from here on (before, every call passes straight through).
    g_steamSelf.store(steamInput, std::memory_order_release);
    Log("input hooks: Steam Input: %d of %d methods hooked", hooked, static_cast<int>(kSteamMethods));
}

// The game's action handles, asked of Steam directly (the game may have asked before our hooks):
// once the game has used Steam Input, every few passes until each name has one.
void FetchActionHandles() {
    if (!g_steamInput || !g_gameUsedSteamInput.load()) return;
    const auto digital = reinterpret_cast<PFN_GetHandle>(g_s[kGetDigitalHandle].original.load());
    const auto analog = reinterpret_cast<PFN_GetHandle>(g_s[kGetAnalogHandle].original.load());
    for (int i = 0; i < padmap::kSteamActionCount; ++i) {
        if (g_actionHandles[i].load()) continue;
        const bool isAnalog = padmap::IsAnalog(static_cast<SteamAction>(i));
        const PFN_GetHandle call = isAnalog ? analog : digital;
        if (!call) continue;
        RememberHandle(padmap::kSteamActionNames[i], call(g_steamInput, padmap::kSteamActionNames[i]), isAnalog,
                       false);
    }
}

// ---- The probe's DirectInput counts (rubiconvr_input_probe.txt only) -----------------------------

using PFN_GetDeviceState = HRESULT(STDMETHODCALLTYPE*)(void*, DWORD, void*);
using PFN_GetDeviceData = HRESULT(STDMETHODCALLTYPE*)(void*, DWORD, void*, DWORD*, DWORD);
struct DSlot {
    SafetyHookInline hook;
    std::atomic<void*> original{nullptr};
    void* target = nullptr;
};
DSlot g_d[4];  // GetDeviceState W/A, GetDeviceData W/A (one each when A and W share the code)
bool g_dDone = false;
// Devices seen by GetDeviceState, with their kind, for GetDeviceData's counts (best effort).
std::atomic<void*> g_dDevices[8];
std::atomic<int> g_dKinds[8];

int DeviceKindOf(void* self) {
    for (int i = 0; i < 8; ++i) {
        if (g_dDevices[i].load(std::memory_order_relaxed) == self) return g_dKinds[i].load(std::memory_order_relaxed);
    }
    return 2;
}

void RememberDevice(void* self, int kind) {
    for (int i = 0; i < 8; ++i) {
        void* d = g_dDevices[i].load(std::memory_order_relaxed);
        if (d == self) return;
        void* expected = nullptr;
        if (!d && g_dDevices[i].compare_exchange_strong(expected, self)) {
            g_dKinds[i].store(kind, std::memory_order_relaxed);
            Log("input: DirectInput device %p reads %s", self,
                kind == 0 ? "a keyboard (256 bytes)" : kind == 1 ? "a mouse" : "something else (a joystick?)");
            return;
        }
    }
}

template <int I> HRESULT STDMETHODCALLTYPE DState(void* self, DWORD size, void* data) {
    const auto call = reinterpret_cast<PFN_GetDeviceState>(WaitFor(g_d[I].original));
    const int kind = size == 256 ? 0 : (size == sizeof(DIMOUSESTATE) || size == sizeof(DIMOUSESTATE2)) ? 1 : 2;
    Bump(kDKeyboardState + kind);
    RememberDevice(self, kind);
    const HRESULT r = call(self, size, data);
    // With keyboard and mouse, in play: the mouse turns the AC and does not tilt a camera nobody sees. The head looks up and down, and aims.
    if (kind == 1 && SUCCEEDED(r) && data && realpad::Plays() == switches::With::Keyboard && xrinput::ButtonsInPlay()) {
        auto* m = static_cast<DIMOUSESTATE*>(data);  // DIMOUSESTATE2 begins the same
        static std::atomic<bool> logged{false};
        if (m->lY && !logged.exchange(true)) Log("input: the mouse's up and down is held back in play (first %ld): the head aims", static_cast<long>(m->lY));
        m->lY = 0;
    }
    return r;
}

template <int I> HRESULT STDMETHODCALLTYPE DData(void* self, DWORD size, void* data, DWORD* count, DWORD flags) {
    const auto call = reinterpret_cast<PFN_GetDeviceData>(WaitFor(g_d[I].original));
    Bump(kDKeyboardData + DeviceKindOf(self));
    return call(self, size, data, count, flags);
}

// One word of what may be no object at all: a fault is a no. (No C++ objects in here: __try needs a frame without unwinding.)
bool ReadWord(const void* at, void** word) {
    __try {
        *word = *static_cast<void* const*>(at);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

// Steam's overlay hands out devices of its own, which hold Windows' in their second word and call on to it (seen live, 2026-12-24). Theirs stays untouched:
// the methods to hook are Windows' own, and the calls of all come through them. `device` itself when it is Windows' already, or nothing is found.
void* WindowsOwnDevice(void* device) {
    const auto inWindows = [](void* d) {
        void* table = nullptr;
        char name[MAX_PATH]{};
        return d && ReadWord(d, &table) && ModuleOf(table, name, sizeof(name)) && hooktarget::SameModule(name, "dinput8.dll") && InSystem32(table);
    };
    if (inWindows(device)) return device;
    void* inner = nullptr;
    if (ReadWord(static_cast<void**>(device) + 1, &inner) && inWindows(inner)) return inner;
    return device;
}

void HookDeviceVtable(void* device, int stateSlot, int dataSlot, const char* which) {
    void** vtable = *static_cast<void***>(WindowsOwnDevice(device));
    void* state = vtable[9];   // IDirectInputDevice8::GetDeviceState
    void* data = vtable[10];  // IDirectInputDevice8::GetDeviceData
    char what[96];
    bool stateSeen = false, dataSeen = false;
    for (const DSlot& s : g_d) {
        stateSeen = stateSeen || s.target == state;
        dataSeen = dataSeen || s.target == data;
    }
    if (!stateSeen) {
        g_d[stateSlot].target = state;
        std::snprintf(what, sizeof(what), "IDirectInputDevice8%s::GetDeviceState", which);
        HookAt(g_d[stateSlot].hook, g_d[stateSlot].original, state,
               stateSlot == 0 ? reinterpret_cast<void*>(&DState<0>) : reinterpret_cast<void*>(&DState<1>), what);
    }
    if (!dataSeen) {
        g_d[dataSlot].target = data;
        std::snprintf(what, sizeof(what), "IDirectInputDevice8%s::GetDeviceData", which);
        HookAt(g_d[dataSlot].hook, g_d[dataSlot].original, data,
               dataSlot == 2 ? reinterpret_cast<void*>(&DData<2>) : reinterpret_cast<void*>(&DData<3>), what);
    }
}

// A keyboard device of our own, made only to find dinput8.dll's device methods (shared by every
// device of the class), then released.
void TryHookDInput() {
    if (g_dDone) return;
    HMODULE m = GetModuleHandleW(L"dinput8.dll");
    if (!m) return;
    g_dDone = true;
    using PFN_Create = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
    const auto create = reinterpret_cast<PFN_Create>(GetProcAddress(m, "DirectInput8Create"));
    if (!create) return;
    HINSTANCE self = GetModuleHandleW(nullptr);
    IDirectInput8W* w = nullptr;
    if (SUCCEEDED(create(self, DIRECTINPUT_VERSION, IID_IDirectInput8W, reinterpret_cast<void**>(&w), nullptr)) && w) {
        IDirectInputDevice8W* device = nullptr;
        if (SUCCEEDED(w->CreateDevice(GUID_SysKeyboard, &device, nullptr)) && device) {
            HookDeviceVtable(device, 0, 2, "W");
            device->Release();
        }
        w->Release();
    }
    IDirectInput8A* a = nullptr;
    if (SUCCEEDED(create(self, DIRECTINPUT_VERSION, IID_IDirectInput8A, reinterpret_cast<void**>(&a), nullptr)) && a) {
        IDirectInputDevice8A* device = nullptr;
        if (SUCCEEDED(a->CreateDevice(GUID_SysKeyboard, &device, nullptr)) && device) {
            HookDeviceVtable(device, 1, 3, "A");
            device->Release();
        }
        a->Release();
    }
}

// ---- The thread -----------------------------------------------------------------------------

struct Snapshot {
    uint32_t v[kCountCount];
};

Snapshot Take() {
    Snapshot s{};
    for (int i = 0; i < kCountCount; ++i) s.v[i] = g_counts[i].load(std::memory_order_relaxed);
    return s;
}

void LogProbe(const Snapshot& now, const Snapshot& before) {
    uint32_t d[kCountCount];
    bool any = false;
    for (int i = 0; i < kCountCount; ++i) {
        d[i] = now.v[i] - before.v[i];
        any = any || d[i];
    }
    if (!any) return;
    Log("input probe: last second: xinput getstate 1_4 %u 1_3 %u 9_1_0 %u, getstateex %u, getcaps %u; steam input "
        "runframe %u, connected %u (returned %d), actionset %u, activate %u, digital handle %u, analog handle %u, "
        "digital data %u, analog data %u, inputtype %u, origins %u; dinput keyboard state %u data %u, mouse state %u data %u, "
        "other state %u data %u; VR values served steam %u xinput %u; route %s",
        d[kXGetState0], d[kXGetState1], d[kXGetState2], d[kXGetStateEx], d[kXGetCaps], d[kSRunFrame], d[kSConnected],
        g_lastConnected.load(), d[kSSetHandle], d[kSActivate], d[kSDigitalHandle], d[kSAnalogHandle], d[kSDigital],
        d[kSAnalog], d[kSInputType], d[kSOrigins], d[kDKeyboardState], d[kDKeyboardData], d[kDMouseState], d[kDMouseData],
        d[kDOtherState], d[kDOtherData], d[kServedSteam], d[kServedXInput], inputroute::RouteName(g_route.load()));
}

void ThreadMain() {
    const exiting::ThreadScope scope("input");
    const bool hookRoutes = g_inject || g_probe;
    Snapshot second = Take(), tenSeconds = second;
    uint64_t secondAt = GetTickCount64(), tenAt = secondAt;
    int pass = 0;
    while (g_running.load(std::memory_order_relaxed) && !exiting::Leaving()) {
        if (hookRoutes) {
            TryHookXInput();
            TryHookSteam();
            if (g_inject && (++pass % 4) == 0) FetchActionHandles();
        }
        if (g_probe || (g_inject && realpad::Plays() == switches::With::Keyboard)) TryHookDInput();

        const uint64_t now = GetTickCount64();
        if (now - secondAt >= 1000) {
            const Snapshot s = Take();
            inputroute::Window w;
            w.steamReads = s.v[kSReads] - second.v[kSReads];
            w.xinputReads = s.v[kXReads] - second.v[kXReads];
            const Route before = g_route.load();
            const Route next = inputroute::Choose(g_inject ? g_force : Force::Off, w, before);
            if (next != before) {
                g_route.store(next);
                Log("input: route %s -> %s (%s; last second the game read Steam Input %u times, XInput %u)",
                    inputroute::RouteName(before), inputroute::RouteName(next),
                    g_inject ? inputroute::ForceName(g_force) : "VR controls off", w.steamReads, w.xinputReads);
            }
            if (g_probe) LogProbe(s, second);
            second = s;
            secondAt = now;
        }
        if (now - tenAt >= 10000) {
            const Snapshot s = Take();
            padsnapshot::Published p;
            const bool havePad = xrinput::NewestPad(p);
            const bool live = havePad && padsnapshot::Live(p, now, kPadMaxAgeMs);
            Log("input: last 10 s: route %s; the game read Steam Input %u times, XInput %u; VR pad %s; VR values "
                "served %u (steam) %u (xinput)",
                inputroute::RouteName(g_route.load()), s.v[kSReads] - tenSeconds.v[kSReads],
                s.v[kXReads] - tenSeconds.v[kXReads], live ? "live" : (havePad ? "idle (not focused)" : "none yet"),
                s.v[kServedSteam] - tenSeconds.v[kServedSteam], s.v[kServedXInput] - tenSeconds.v[kServedXInput]);
            tenSeconds = s;
            tenAt = now;
        }
        Sleep(250);
    }
}

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) dir.resize(slash + 1);
    return dir;
}

}  // namespace

void Start(bool vrScreenOn) {
    if (g_running.load()) return;
    g_exeDir = ExeDir();
    g_probe = SwitchOn(inputroute::kProbeFile);
    const bool steam = SwitchOn(inputroute::kSteamFile), xinput = SwitchOn(inputroute::kXInputFile),
               off = SwitchOn(inputroute::kOffFile);
    g_force = inputroute::ForceFromSwitches(steam, xinput, off);
    g_inject = vrScreenOn && g_force != Force::Off;
    g_virtual = g_inject && g_force != Force::XInput;
    if (steam && xinput && !off) {
        Log("input: both %ls and %ls are next to the game: auto", inputroute::kSteamFile, inputroute::kXInputFile);
    }
    Log("input: VR controls %s, route %s (%ls / %ls force one, %ls turns them off); probe %s (%ls)",
        g_inject ? "on" : (vrScreenOn ? "off (switch)" : "off (no VR screen)"), inputroute::ForceName(g_force),
        inputroute::kSteamFile, inputroute::kXInputFile, inputroute::kOffFile, g_probe ? "on" : "off",
        inputroute::kProbeFile);
    if (!g_inject && !g_probe) return;
    g_running.store(true);
    g_thread = std::thread(ThreadMain);
    if (g_inject) realpad::Start(&ReadRealPad);
}

void Stop() {
    if (!g_running.exchange(false)) return;
    realpad::Stop();
    if (g_thread.joinable()) g_thread.join();
}

}  // namespace rv::inputhooks
