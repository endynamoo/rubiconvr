#pragma once

// The OpenXR actions of the VR controls (xr/XrInput.cpp) and the bindings suggested for each
// controller profile: Oculus Touch first (Quest 3, the owner's headset), then Valve Index, the Steam Frame's
// controllers and the Khronos simple controller as fallbacks. Pure (no OpenXR code): input_route_selftest.
//
// The approach (one action set, actions with both hands as subaction paths, bindings suggested per
// profile, attached once right after xrCreateSession) is Genkō: Fallen Tsushima's
// (endynamoo/tsushimavr, MIT, same author), src/xr/HeadTracking.cpp CreateActions at commit
// 088f0ed6b; the action list and the tables are new.

#include <cstddef>

namespace rv::xrbindings {

// Per-hand actions are read per hand (subaction path); the face buttons and menu once.
// HandPose and AimPose (the VRIK body, body/Vrik.h): each hand's grip pose (where the hand is) and aim pose (where
// it points), located each headset frame.
// Haptic (reload/Reload.h): each hand's vibration, an output.
enum class Act : int { Stick, Trigger, Grip, StickClick, ThumbRest, A, B, X, Y, Menu, HandPose, AimPose, Haptic, Count };
inline constexpr int kActCount = static_cast<int>(Act::Count);

enum class Kind { Bool, Float, Vector2, Pose, Vibration };

struct ActInfo {
    const char* name;       // the OpenXR action name (lower case, no spaces)
    const char* localized;
    Kind kind;
    bool perHand;
};

inline constexpr ActInfo kActs[kActCount] = {
    {"stick", "Stick", Kind::Vector2, true},
    {"trigger", "Trigger", Kind::Float, true},
    {"grip", "Grip", Kind::Float, true},
    {"stick_click", "Stick Click", Kind::Bool, true},
    {"thumb_rest", "Thumb Rest Touch", Kind::Bool, true},
    {"button_a", "A", Kind::Bool, false},
    {"button_b", "B", Kind::Bool, false},
    {"button_x", "X", Kind::Bool, false},
    {"button_y", "Y", Kind::Bool, false},
    {"menu", "Menu", Kind::Bool, false},
    {"hand_pose", "Hand Pose", Kind::Pose, true},
    {"aim_pose", "Aim Pose", Kind::Pose, true},
    {"haptic", "Vibration", Kind::Vibration, true},
};

struct Binding {
    Act act;
    const char* path;
};

struct Profile {
    const char* path;
    const char* name;
    const Binding* bindings;
    size_t count;
    const char* extension = nullptr;  // offered to the runtime only with this extension on (xr/XrScreen.cpp enables it)
};

inline constexpr Binding kTouch[] = {
    {Act::Stick, "/user/hand/left/input/thumbstick"},
    {Act::Stick, "/user/hand/right/input/thumbstick"},
    {Act::Trigger, "/user/hand/left/input/trigger/value"},
    {Act::Trigger, "/user/hand/right/input/trigger/value"},
    {Act::Grip, "/user/hand/left/input/squeeze/value"},
    {Act::Grip, "/user/hand/right/input/squeeze/value"},
    {Act::StickClick, "/user/hand/left/input/thumbstick/click"},
    {Act::StickClick, "/user/hand/right/input/thumbstick/click"},
    {Act::ThumbRest, "/user/hand/left/input/thumbrest/touch"},
    {Act::ThumbRest, "/user/hand/right/input/thumbrest/touch"},
    {Act::A, "/user/hand/right/input/a/click"},
    {Act::B, "/user/hand/right/input/b/click"},
    {Act::X, "/user/hand/left/input/x/click"},
    {Act::Y, "/user/hand/left/input/y/click"},
    {Act::Menu, "/user/hand/left/input/menu/click"},  // the right one is the system button
    {Act::HandPose, "/user/hand/left/input/grip/pose"},
    {Act::HandPose, "/user/hand/right/input/grip/pose"},
    {Act::AimPose, "/user/hand/left/input/aim/pose"},
    {Act::AimPose, "/user/hand/right/input/aim/pose"},
    {Act::Haptic, "/user/hand/left/output/haptic"},
    {Act::Haptic, "/user/hand/right/output/haptic"},
};

// Index: the left hand's A/B are X/Y; the menu is a firm press on the left trackpad (its system
// buttons belong to SteamVR). It has no thumbrest: a touch of the trackpad is one (not tried on an Index).
inline constexpr Binding kIndex[] = {
    {Act::Stick, "/user/hand/left/input/thumbstick"},
    {Act::Stick, "/user/hand/right/input/thumbstick"},
    {Act::Trigger, "/user/hand/left/input/trigger/value"},
    {Act::Trigger, "/user/hand/right/input/trigger/value"},
    {Act::Grip, "/user/hand/left/input/squeeze/value"},
    {Act::Grip, "/user/hand/right/input/squeeze/value"},
    {Act::StickClick, "/user/hand/left/input/thumbstick/click"},
    {Act::StickClick, "/user/hand/right/input/thumbstick/click"},
    {Act::A, "/user/hand/right/input/a/click"},
    {Act::B, "/user/hand/right/input/b/click"},
    {Act::X, "/user/hand/left/input/a/click"},
    {Act::Y, "/user/hand/left/input/b/click"},
    {Act::Menu, "/user/hand/left/input/trackpad/force"},
    {Act::HandPose, "/user/hand/left/input/grip/pose"},
    {Act::HandPose, "/user/hand/right/input/grip/pose"},
    {Act::AimPose, "/user/hand/left/input/aim/pose"},
    {Act::AimPose, "/user/hand/right/input/aim/pose"},
    {Act::ThumbRest, "/user/hand/left/input/trackpad/touch"},
    {Act::ThumbRest, "/user/hand/right/input/trackpad/touch"},
    {Act::Haptic, "/user/hand/left/output/haptic"},
    {Act::Haptic, "/user/hand/right/output/haptic"},
};

// The Steam Frame's controllers, from Valve's list (partner.steamgames.com/doc/steamhardware/steamframe/input). A gamepad's
// buttons in two halves: A, B, X and Y are all on the right one, a D-pad on the left one. X and Y are on both: where they are
// written, and as D-pad down and up under the left thumb, where Touch has them (SteamVR's own Touch emulation puts them there
// too). OpenXR joins two buttons of one action: either one presses it. No thumb rest: the bumper, held on purpose. The view button is
// where Touch's menu button lands. Not tried on a Frame; without this profile SteamVR shows its controllers as Touch.
inline constexpr const char* kFrameExtension = "XR_VALVE_frame_controller_interaction";
inline constexpr Binding kFrame[] = {
    {Act::Stick, "/user/hand/left/input/thumbstick"},
    {Act::Stick, "/user/hand/right/input/thumbstick"},
    {Act::Trigger, "/user/hand/left/input/trigger/value"},
    {Act::Trigger, "/user/hand/right/input/trigger/value"},
    {Act::Grip, "/user/hand/left/input/squeeze/value"},
    {Act::Grip, "/user/hand/right/input/squeeze/value"},
    {Act::StickClick, "/user/hand/left/input/thumbstick/click"},
    {Act::StickClick, "/user/hand/right/input/thumbstick/click"},
    {Act::ThumbRest, "/user/hand/left/input/bumper/click"},
    {Act::ThumbRest, "/user/hand/right/input/bumper/click"},
    {Act::A, "/user/hand/right/input/a/click"},
    {Act::B, "/user/hand/right/input/b/click"},
    {Act::X, "/user/hand/right/input/x/click"},
    {Act::X, "/user/hand/left/input/dpad_down/click"},
    {Act::Y, "/user/hand/right/input/y/click"},
    {Act::Y, "/user/hand/left/input/dpad_up/click"},
    {Act::Menu, "/user/hand/left/input/view/click"},
    {Act::HandPose, "/user/hand/left/input/grip/pose"},
    {Act::HandPose, "/user/hand/right/input/grip/pose"},
    {Act::AimPose, "/user/hand/left/input/aim/pose"},
    {Act::AimPose, "/user/hand/right/input/aim/pose"},
    {Act::Haptic, "/user/hand/left/output/haptic"},
    {Act::Haptic, "/user/hand/right/output/haptic"},
};

// The simple controller: select fires the arm weapon of its hand, menu opens the menu.
inline constexpr Binding kSimple[] = {
    {Act::Trigger, "/user/hand/left/input/select/click"},
    {Act::Trigger, "/user/hand/right/input/select/click"},
    {Act::Menu, "/user/hand/left/input/menu/click"},
    {Act::HandPose, "/user/hand/left/input/grip/pose"},
    {Act::HandPose, "/user/hand/right/input/grip/pose"},
    {Act::AimPose, "/user/hand/left/input/aim/pose"},
    {Act::AimPose, "/user/hand/right/input/aim/pose"},
    {Act::Haptic, "/user/hand/left/output/haptic"},
    {Act::Haptic, "/user/hand/right/output/haptic"},
};

inline constexpr Profile kProfiles[] = {
    {"/interaction_profiles/oculus/touch_controller", "Oculus Touch", kTouch, sizeof(kTouch) / sizeof(kTouch[0])},
    {"/interaction_profiles/valve/index_controller", "Valve Index", kIndex, sizeof(kIndex) / sizeof(kIndex[0])},
    {"/interaction_profiles/valve/frame_controller_valve", "Steam Frame", kFrame, sizeof(kFrame) / sizeof(kFrame[0]), kFrameExtension},
    {"/interaction_profiles/khr/simple_controller", "Khronos simple", kSimple, sizeof(kSimple) / sizeof(kSimple[0])},
};
inline constexpr size_t kProfileCount = sizeof(kProfiles) / sizeof(kProfiles[0]);

inline bool StartsWith(const char* text, const char* prefix) {
    if (!text || !prefix) return false;
    for (; *prefix; ++text, ++prefix) {
        if (*text != *prefix) return false;
    }
    return true;
}

// 0 for a left-hand path, 1 for a right-hand one, -1 otherwise.
inline int HandOf(const char* path) {
    if (StartsWith(path, "/user/hand/left/input/") || StartsWith(path, "/user/hand/left/output/")) return 0;
    if (StartsWith(path, "/user/hand/right/input/") || StartsWith(path, "/user/hand/right/output/")) return 1;
    return -1;
}

}  // namespace rv::xrbindings
