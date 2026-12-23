// Which input API the VR controls go through (src/input/InputRoute.h: the switches, the choice each
// second, ISteamInput's slots read from steam_api64.dll's flat thunks) and the controller bindings
// (src/xr/XrBindings.h). Run: build\bin\input_route_selftest.exe
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "input/InputRoute.h"
#include "input/SteamVirtual.h"
#include "xr/XrBindings.h"

using namespace rv::inputroute;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

Window W(uint32_t steam, uint32_t xinput) {
    Window w;
    w.steamReads = steam;
    w.xinputReads = xinput;
    return w;
}
}  // namespace

int main() {
    // The switches.
    Check(ForceFromSwitches(false, false, false) == Force::Auto, "no switch: auto");
    Check(ForceFromSwitches(true, false, false) == Force::Steam, "rubiconvr_input_steam.txt forces Steam Input");
    Check(ForceFromSwitches(false, true, false) == Force::XInput, "rubiconvr_input_xinput.txt forces XInput");
    Check(ForceFromSwitches(true, true, true) == Force::Off && ForceFromSwitches(false, false, true) == Force::Off,
          "rubiconvr_input_off.txt wins");
    Check(ForceFromSwitches(true, true, false) == Force::Auto, "both forces: auto");

    // The choice.
    Check(Choose(Force::Auto, W(0, 0), Route::None) == Route::None, "nothing read yet: none");
    Check(Choose(Force::Auto, W(120, 0), Route::None) == Route::Steam, "the game reads Steam Input: steam");
    Check(Choose(Force::Auto, W(0, 240), Route::None) == Route::XInput, "the game polls XInput only: xinput");
    Check(Choose(Force::Auto, W(60, 240), Route::None) == Route::Steam, "both: Steam Input (its manifest's API)");
    Check(Choose(Force::Auto, W(0, 0), Route::Steam) == Route::Steam, "a quiet second (loading) keeps the route");
    Check(Choose(Force::Auto, W(0, 50), Route::Steam) == Route::XInput, "the game moved to XInput: follows it");
    Check(Choose(Force::XInput, W(500, 0), Route::Steam) == Route::XInput, "forced xinput whatever the counts");
    Check(Choose(Force::Steam, W(0, 500), Route::None) == Route::Steam, "forced steam whatever the counts");
    Check(Choose(Force::Off, W(500, 500), Route::Steam) == Route::None, "off: never a route");
    Check(std::strcmp(RouteName(Route::Steam), "steam") == 0 && std::strcmp(RouteName(Route::XInput), "xinput") == 0 &&
              std::strcmp(RouteName(Route::None), "none") == 0,
          "route names for the log");

    // The thunks, byte for byte as this PC's steam_api64.dll has them (dumpbin /disasm, 2026-12-21).
    const uint8_t runFrame[] = {0x48, 0x8B, 0x01, 0x48, 0xFF, 0x60, 0x18, 0xCC, 0xCC};
    const uint8_t connected[] = {0x48, 0x8B, 0x01, 0x48, 0xFF, 0x60, 0x30, 0xCC};
    const uint8_t digitalHandle[] = {0x48, 0x8B, 0x01, 0x48, 0xFF, 0xA0, 0x80, 0x00, 0x00, 0x00, 0xCC};
    const uint8_t inputType[] = {0x48, 0x8B, 0x01, 0x48, 0xFF, 0xA0, 0x28, 0x01, 0x00, 0x00, 0xCC};
    const uint8_t digitalData[] = {0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0x01, 0x4D, 0x8B, 0xC8, 0x4C, 0x8B, 0xC2,
                                   0x48, 0x8D, 0x54, 0x24, 0x30, 0xFF, 0x90, 0x88, 0x00, 0x00, 0x00, 0x0F, 0xB7,
                                   0x00, 0x48, 0x83, 0xC4, 0x28, 0xC3};
    const uint8_t analogData[] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x30, 0x48, 0x8B, 0x02, 0x4C, 0x8B, 0xD2,
                                  0x48, 0x8B, 0xD9, 0x48, 0x8D, 0x54, 0x24, 0x20, 0x49, 0x8B, 0xCA, 0xFF,
                                  0x90, 0xA8, 0x00, 0x00, 0x00, 0xF2, 0x0F, 0x10, 0x00};
    Check(SlotFromThunk(runFrame, sizeof(runFrame)) == kSlotRunFrame, "RunFrame: slot 3 (jmp [rax+18h])");
    Check(SlotFromThunk(connected, sizeof(connected)) == kSlotGetConnectedControllers,
          "GetConnectedControllers: slot 6");
    Check(SlotFromThunk(digitalHandle, sizeof(digitalHandle)) == kSlotGetDigitalActionHandle,
          "GetDigitalActionHandle: slot 16 (jmp [rax+80h], disp32)");
    Check(SlotFromThunk(inputType, sizeof(inputType)) == kSlotGetInputTypeForHandle, "GetInputTypeForHandle: slot 37");
    Check(SlotFromThunk(digitalData, sizeof(digitalData)) == kSlotGetDigitalActionData,
          "GetDigitalActionData: slot 17 (call [rax+88h] after the struct-return setup)");
    Check(SlotFromThunk(analogData, sizeof(analogData)) == kSlotGetAnalogActionData,
          "GetAnalogActionData: slot 21 (self in rdx: mov rax,[rdx])");

    const uint8_t digitalOrigins[] = {0x4C, 0x8B, 0x11, 0x49, 0xFF, 0xA2, 0x90, 0x00, 0x00, 0x00, 0xCC};
    const uint8_t analogOrigins[] = {0x4C, 0x8B, 0x11, 0x49, 0xFF, 0xA2, 0xB0, 0x00, 0x00, 0x00, 0xCC};
    Check(SlotFromThunk(digitalOrigins, sizeof(digitalOrigins)) == kSlotGetDigitalActionOrigins,
          "GetDigitalActionOrigins: slot 18 (5 arguments: mov r10,[rcx]; jmp [r10+90h])");
    Check(SlotFromThunk(analogOrigins, sizeof(analogOrigins)) == kSlotGetAnalogActionOrigins,
          "GetAnalogActionOrigins: slot 22 (jmp [r10+B0h])");
    const uint8_t wrongReg[] = {0x4C, 0x8B, 0x11, 0xFF, 0xA0, 0x90, 0x00, 0x00, 0x00, 0xCC};
    Check(SlotFromThunk(wrongReg, sizeof(wrongReg)) == -1, "r10 loaded but a jump through rax: -1");

    const uint8_t accessor[] = {0x48, 0x83, 0xEC, 0x28, 0x48, 0x8D, 0x0D, 0xC5, 0x04, 0x04, 0x00,
                                0xE8, 0x60, 0x59, 0x00, 0x00, 0x48, 0x8B, 0x00, 0x48, 0x83, 0xC4, 0x28, 0xC3};
    Check(SlotFromThunk(accessor, sizeof(accessor)) == -1, "not a method thunk (SteamAPI_SteamInput_v006): -1");
    const uint8_t noLoad[] = {0xFF, 0x60, 0x18, 0xC3};
    Check(SlotFromThunk(noLoad, sizeof(noLoad)) == -1, "a jump with no vtable load first: -1");
    const uint8_t odd[] = {0x48, 0x8B, 0x01, 0xFF, 0x60, 0x1C, 0xCC};
    Check(SlotFromThunk(odd, sizeof(odd)) == -1, "an offset that is not a slot: -1");
    const uint8_t cut[] = {0x48, 0x8B, 0x01, 0x48, 0xFF, 0xA0, 0x80};
    Check(SlotFromThunk(cut, sizeof(cut)) == -1, "a disp32 cut short: -1");
    Check(SlotFromThunk(nullptr, 16) == -1, "no code: -1");

    // The virtual Steam Input controller (src/input/SteamVirtual.h).
    {
        namespace sv = rv::steamvirtual;
        namespace pm = rv::padmap;
        const uint64_t set = sv::SetHandle("fnr_controls");
        Check(set != 0 && sv::IsKind(set, sv::kSet) && set == sv::SetHandle("FNR_CONTROLS"),
              "our action set handle: non-zero, ours, stable");
        Check(!sv::IsKind(0x5256455945530001ull, sv::kSet) && !sv::IsVirtualAction(0x5256455945530001ull),
              "the VR controller's handle is never an action or set handle");
        Check(!sv::IsVirtualAction(0) && !sv::IsVirtualAction(1) && !sv::IsVirtualAction(set),
              "Steam's handles and our set are not our actions");
        bool allDistinct = true, allRoundTrip = true, allNonZero = true;
        uint64_t seen[pm::kSteamActionCount];
        for (int i = 0; i < pm::kSteamActionCount; ++i) {
            const bool analog = pm::IsAnalog(static_cast<pm::SteamAction>(i));
            const uint64_t h = sv::ActionHandle(pm::kSteamActionNames[i], analog);
            allNonZero = allNonZero && h != 0 && sv::IsVirtualAction(h);
            allRoundTrip = allRoundTrip && sv::ActionIndex(h, analog) == i && sv::ActionIndex(h, !analog) == -1;
            for (int j = 0; j < i; ++j) allDistinct = allDistinct && seen[j] != h;
            seen[i] = h;
        }
        Check(allNonZero, "18 action handles, all non-zero and ours");
        Check(allRoundTrip, "each handle gives back its action, and only as its own kind");
        Check(allDistinct, "no two actions share a handle");
        Check(sv::ActionHandle("pad_r_down", false) == sv::ActionHandle("pad_r_down", false),
              "the same name: the same handle each time");
        const uint64_t unknown = sv::ActionHandle("menu_confirm", false);
        Check(unknown != 0 && sv::IsVirtualAction(unknown) && sv::ActionIndex(unknown, false) == -1,
              "an unknown name: a handle of ours with no action");
        const uint64_t stickAsDigital = sv::ActionHandle("left_analog_controls", false);
        Check(sv::ActionIndex(stickAsDigital, false) == -1, "a stick asked for as digital: no action");

        pm::XPad pad;
        pad.buttons = pm::kA | pm::kStart;
        pad.lx = -32767;
        pad.ly = 16384;
        pad.rightTrigger = 255;
        const int a = static_cast<int>(pm::SteamAction::A), b = static_cast<int>(pm::SteamAction::B);
        const int start = static_cast<int>(pm::SteamAction::Start);
        sv::Digital d = sv::DigitalAnswer(a, true, pad);
        Check(d.state && d.active, "A held: pad_r_down on, active");
        d = sv::DigitalAnswer(b, true, pad);
        Check(!d.state && d.active, "B not held: off, active");
        d = sv::DigitalAnswer(start, false, pad);
        Check(!d.state && d.active, "headset not syncing: at rest, still active");
        d = sv::DigitalAnswer(-1, true, pad);
        Check(!d.state && !d.active, "an unknown action: inactive");
        d = sv::DigitalAnswer(0, true, pad);
        Check(!d.active, "an analogue action asked as digital: inactive");

        sv::Analog an = sv::AnalogAnswer(static_cast<int>(pm::SteamAction::LeftStick), true, pad);
        Check(an.active && an.mode == pm::kSteamModeJoystickMove && an.x == -1.0f && an.y > 0.49f && an.y < 0.51f,
              "left stick: joystick_move, -1..1");
        an = sv::AnalogAnswer(static_cast<int>(pm::SteamAction::RightTrigger), true, pad);
        Check(an.active && an.mode == pm::kSteamModeTrigger && an.x == 1.0f && an.y == 0.0f,
              "right trigger: trigger mode, 0..1 in x");
        an = sv::AnalogAnswer(static_cast<int>(pm::SteamAction::LeftStick), false, pad);
        Check(an.active && an.x == 0.0f && an.y == 0.0f, "not syncing: a centred stick, active");
        an = sv::AnalogAnswer(a, true, pad);
        Check(!an.active, "a button asked as analogue: inactive");
        an = sv::AnalogAnswer(-1, true, pad);
        Check(!an.active && an.x == 0.0f, "an unknown action: inactive");
    }

    // The bindings.
    using namespace rv::xrbindings;
    Check(kProfileCount == 4 && std::strcmp(kProfiles[0].path, "/interaction_profiles/oculus/touch_controller") == 0,
          "Touch first, then three fallbacks");
    bool wellFormed = true, noDuplicates = true;
    for (size_t p = 0; p < kProfileCount; ++p) {
        const Profile& profile = kProfiles[p];
        wellFormed = wellFormed && StartsWith(profile.path, "/interaction_profiles/") && profile.count > 0;
        for (size_t i = 0; i < profile.count; ++i) {
            const Binding& b = profile.bindings[i];
            wellFormed = wellFormed && HandOf(b.path) >= 0 && static_cast<int>(b.act) < kActCount;
            for (size_t j = i + 1; j < profile.count; ++j) {
                noDuplicates = noDuplicates && std::strcmp(b.path, profile.bindings[j].path) != 0;
            }
        }
    }
    Check(wellFormed, "every binding is a hand's path, every action known");
    Check(noDuplicates, "no input bound twice in a profile");
    bool touchHasAll = true;
    for (int a = 0; a < kActCount; ++a) {
        bool found = false;
        for (size_t i = 0; i < kProfiles[0].count; ++i) found = found || static_cast<int>(kProfiles[0].bindings[i].act) == a;
        touchHasAll = touchHasAll && found;
    }
    Check(touchHasAll, "Touch binds every action (thumb rests included)");
    bool perHandBoth = true;
    for (size_t i = 0; i < kProfiles[0].count; ++i) {
        const Binding& b = kProfiles[0].bindings[i];
        if (!kActs[static_cast<int>(b.act)].perHand) continue;
        bool other = false;
        for (size_t j = 0; j < kProfiles[0].count; ++j) {
            const Binding& c = kProfiles[0].bindings[j];
            other = other || (c.act == b.act && HandOf(c.path) != HandOf(b.path));
        }
        perHandBoth = perHandBoth && other;
    }
    Check(perHandBoth, "Touch: every per-hand action on both hands");
    {
        // The Steam Frame: everything Touch has, on the same hand or on the right one where it is written; behind its extension only.
        const Profile* frame = nullptr;
        int behind = 0;
        for (size_t p = 0; p < kProfileCount; ++p) {
            if (kProfiles[p].extension) ++behind;
            if (std::strcmp(kProfiles[p].path, "/interaction_profiles/valve/frame_controller_valve") == 0) frame = &kProfiles[p];
        }
        Check(frame && behind == 1 && frame->extension && std::strcmp(frame->extension, "XR_VALVE_frame_controller_interaction") == 0,
              "the Frame's profile, and only it, waits for its extension");
        bool all = frame != nullptr, sameHand = frame != nullptr;
        for (size_t i = 0; frame && i < kProfiles[0].count; ++i) {
            const Binding& touch = kProfiles[0].bindings[i];
            bool found = false, hand = false;
            for (size_t j = 0; j < frame->count; ++j) {
                if (frame->bindings[j].act != touch.act) continue;
                found = true;
                hand = hand || HandOf(frame->bindings[j].path) == HandOf(touch.path);
            }
            all = all && found;
            sameHand = sameHand && hand;
        }
        Check(all && sameHand, "the Frame does all Touch does, each with the same hand");
        // Every input is one of Valve's list for that hand.
        constexpr const char* kLeft[] = {"dpad_up/click", "dpad_down/click", "view/click"};
        constexpr const char* kRight[] = {"a/click", "b/click", "x/click", "y/click"};
        constexpr const char* kBoth[] = {"bumper/click", "squeeze/value", "trigger/value", "thumbstick", "thumbstick/click", "grip/pose", "aim/pose"};
        bool listed = frame != nullptr;
        for (size_t j = 0; frame && j < frame->count; ++j) {
            const char* input = std::strstr(frame->bindings[j].path, "/input/");
            if (!input) continue;
            input += std::strlen("/input/");
            bool known = false;
            for (const char* k : kBoth) known = known || std::strcmp(input, k) == 0;
            if (HandOf(frame->bindings[j].path) == 0) for (const char* k : kLeft) known = known || std::strcmp(input, k) == 0;
            else for (const char* k : kRight) known = known || std::strcmp(input, k) == 0;
            listed = listed && known;
        }
        Check(listed, "the Frame's inputs are on Valve's list, on the hand that has them");
    }
    bool shakes = true;
    for (size_t p = 0; p < kProfileCount; ++p) {
        int hands = 0;
        for (size_t i = 0; i < kProfiles[p].count; ++i) {
            const Binding& b = kProfiles[p].bindings[i];
            const bool output = std::strstr(b.path, "/output/") != nullptr;
            shakes = shakes && output == (kActs[static_cast<int>(b.act)].kind == Kind::Vibration);
            if (output) hands += 1 + HandOf(b.path);
        }
        shakes = shakes && hands == 3;
    }
    Check(shakes, "every profile vibrates both hands, and only the vibration is an output");
    bool namesOk = true;
    for (int a = 0; a < kActCount; ++a) {
        for (const char* c = kActs[a].name; *c; ++c) {
            namesOk = namesOk && ((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_' || *c == '-' || *c == '.');
        }
    }
    Check(namesOk, "action names are OpenXR-legal (lower case, digits, _ - .)");
    Check(HandOf("/user/hand/left/input/x/click") == 0 && HandOf("/user/hand/right/input/a/click") == 1 &&
              HandOf("/user/hand/left/output/haptic") == 0 && HandOf("/user/hand/right/output/haptic") == 1 &&
              HandOf("/user/head/input/x") == -1,
          "hands from paths");

    std::printf("input_route_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
