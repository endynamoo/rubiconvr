// The VR controllers' OpenXR actions (xr/XrInput.h). The steps (action set, actions with both hands
// as subaction paths, one suggestion per profile, a refused profile logged and skipped, attach once
// after xrCreateSession, xrSyncActions each frame) are adapted from Genkō: Fallen Tsushima
// (endynamoo/tsushimavr, MIT, same author), src/xr/HeadTracking.cpp CreateActions and the frame
// loop's sync, at commit 088f0ed6b; the vibration (GivePulses) is its Vibrate. Genkō's intent layer is left out.
#include "xr/XrInput.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "common/Exiting.h"
#include "common/Log.h"
#include "input/HolsterHold.h"
#include "input/PadMap.h"
#include "input/PlayButtons.h"
#include "comfort/TurnStick.h"
#include "comfort/SteadyLive.h"
#include "input/RealPad.h"
#include "input/StickDpad.h"
#include "bridge/LifeObjects.h"
#include "render/CamWrite.h"
#include "render/FramePace.h"
#include "roomscale/RoomScaleInput.h"
#include "xr/GameEyeSource.h"
#include "xr/HandTrackLive.h"
#include "xr/XrBindings.h"
#include "xr/XrStereo.h"

namespace rv::xrinput {
namespace {

namespace xb = rv::xrbindings;

XrInstance g_instance = XR_NULL_HANDLE;
XrActionSet g_set = XR_NULL_HANDLE;
XrAction g_actions[xb::kActCount] = {};
XrPath g_hands[2] = {XR_NULL_PATH, XR_NULL_PATH};
XrPath g_profiles[2] = {XR_NULL_PATH, XR_NULL_PATH};
bool g_ready = false;
bool g_wasFocused = false;
uint16_t g_previousButtons = 0;
padmap::PlayButtons g_playButtons;
padmap::StickDpad g_stickDpad;
uint64_t g_profileCheckAt = 0;
std::atomic<buttonart::Family> g_family{buttonart::Family::Touch};  // CurrentFamily
int g_changesLogged = 0;
padmap::XPad g_lastLogged;

padsnapshot::SeqSnapshot<padsnapshot::Published> g_pad;

// The hands' grip and aim poses (the VRIK body): two action spaces per hand, located only while asked for.
XrSpace g_handSpace[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
XrSpace g_aimSpace[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
std::atomic<bool> g_wantHands{false};
stereo::SeqBox<stereo::HandsSnapshot> g_handsBox;  // one writer: the XR thread
constexpr uint32_t kHandsKept = 4;
stereo::SeqBox<stereo::HandsSnapshot> g_handsLast[kHandsKept];  // the last few, for HandsOfHead
stereo::ShownAge g_shownAge;  // the XR thread's
std::atomic<int> g_armsLate{0};  // frames (ArmsDrawnLate)
bool g_handsLogged[2] = {false, false};

// Reloads by hand: the thumbs and triggers out, the vibrations in (one waiting per hand, xr/HandTouch.h PackPulse).
stereo::SeqBox<HandTouch> g_touchBox;  // one writer: the XR thread
std::atomic<uint64_t> g_pulse[2] = {};
padmap::XPad g_lastPublished;
uint32_t g_changes = 0;

XrPath Path(const char* text) {
    XrPath path = XR_NULL_PATH;
    if (XR_FAILED(xrStringToPath(g_instance, text, &path))) return XR_NULL_PATH;
    return path;
}

std::string PathText(XrPath path) {
    if (path == XR_NULL_PATH) return "none";
    char text[XR_MAX_PATH_LENGTH]{};
    uint32_t n = 0;
    if (XR_FAILED(xrPathToString(g_instance, path, sizeof(text), &n, text))) return "?";
    return text;
}

bool Ok(XrResult r, const char* what) {
    if (XR_SUCCEEDED(r)) return true;
    Log("xr input: %s failed: %d", what, static_cast<int>(r));
    return false;
}

bool Suggest(const xb::Profile& profile) {
    std::vector<XrActionSuggestedBinding> list;
    std::string text;
    for (size_t i = 0; i < profile.count; ++i) {
        const xb::Binding& b = profile.bindings[i];
        const XrPath path = Path(b.path);
        if (path == XR_NULL_PATH) continue;
        list.push_back({g_actions[static_cast<int>(b.act)], path});
        text += std::string(text.empty() ? "" : ", ") + xb::kActs[static_cast<int>(b.act)].name + "=" + b.path;
    }
    XrInteractionProfileSuggestedBinding suggested{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    suggested.interactionProfile = Path(profile.path);
    suggested.suggestedBindings = list.data();
    suggested.countSuggestedBindings = static_cast<uint32_t>(list.size());
    const XrResult r = xrSuggestInteractionProfileBindings(g_instance, &suggested);
    if (XR_FAILED(r)) {
        Log("xr input: %s (%s) not suggested: the runtime refused it (%d)", profile.path, profile.name,
            static_cast<int>(r));
        return false;
    }
    Log("xr input: suggested %s (%s, %u bindings): %s", profile.path, profile.name,
        suggested.countSuggestedBindings, text.c_str());
    return true;
}

bool GetBool(xb::Act act, XrSession session, XrPath sub) {
    XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
    info.action = g_actions[static_cast<int>(act)];
    info.subactionPath = sub;
    XrActionStateBoolean state{XR_TYPE_ACTION_STATE_BOOLEAN};
    if (XR_FAILED(xrGetActionStateBoolean(session, &info, &state)) || !state.isActive) return false;
    return state.currentState == XR_TRUE;
}

float GetFloat(xb::Act act, XrSession session, XrPath sub) {
    XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
    info.action = g_actions[static_cast<int>(act)];
    info.subactionPath = sub;
    XrActionStateFloat state{XR_TYPE_ACTION_STATE_FLOAT};
    if (XR_FAILED(xrGetActionStateFloat(session, &info, &state)) || !state.isActive) return 0.0f;
    return state.currentState;
}

// False: no controller answers for it (off, asleep, or the profile has none), and its value reads 0.
bool Answers(xb::Act act, XrSession session, XrPath sub) {
    XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
    info.action = g_actions[static_cast<int>(act)];
    info.subactionPath = sub;
    XrActionStateFloat state{XR_TYPE_ACTION_STATE_FLOAT};
    return XR_SUCCEEDED(xrGetActionStateFloat(session, &info, &state)) && state.isActive;
}

XrVector2f GetVector(xb::Act act, XrSession session, XrPath sub) {
    XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
    info.action = g_actions[static_cast<int>(act)];
    info.subactionPath = sub;
    XrActionStateVector2f state{XR_TYPE_ACTION_STATE_VECTOR2F};
    if (XR_FAILED(xrGetActionStateVector2f(session, &info, &state)) || !state.isActive) return {0.0f, 0.0f};
    return state.currentState;
}

void Publish(const padmap::XPad& pad, bool focused) {
    padsnapshot::Published p;
    if (!(pad == g_lastPublished)) {
        g_lastPublished = pad;
        ++g_changes;
    }
    p.pad = pad;
    p.changes = g_changes;
    p.flags = focused ? padsnapshot::kFocused : 0;
    p.tickMs = GetTickCount64();
    g_pad.Write(p);
}

// One action space for one hand's pose; logged when the runtime has none.
XrSpace MakePoseSpace(XrSession session, xb::Act act, int hand, const char* what) {
    XrActionSpaceCreateInfo info{XR_TYPE_ACTION_SPACE_CREATE_INFO};
    info.action = g_actions[static_cast<int>(act)];
    info.subactionPath = g_hands[hand];
    info.poseInActionSpace.orientation.w = 1.0f;
    XrSpace space = XR_NULL_HANDLE;
    if (XR_SUCCEEDED(xrCreateActionSpace(session, &info, &space))) return space;
    Log("xr input: no %s for the %s hand", what, hand == 0 ? "left" : "right");
    return XR_NULL_HANDLE;
}

bool LocatePose(XrSpace space, XrSpace base, XrTime time, stereo::Pose* out, XrSpaceLocationFlags* flags = nullptr) {
    if (space == XR_NULL_HANDLE) return false;
    XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
    constexpr XrSpaceLocationFlags kBoth = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
    if (XR_FAILED(xrLocateSpace(space, base, time, &loc)) || (loc.locationFlags & kBoth) != kBoth) return false;
    if (flags) *flags = loc.locationFlags;
    out->p = {loc.pose.position.x, loc.pose.position.y, loc.pose.position.z};
    out->q = {loc.pose.orientation.x, loc.pose.orientation.y, loc.pose.orientation.z, loc.pose.orientation.w};
    return true;
}

// The vibrations asked for since the last headset frame.
void GivePulses(XrSession session, bool focused) {
    for (int hand = 0; hand < 2; ++hand) {
        float strength = 0, ms = 0, hz = 0;
        if (!UnpackPulse(g_pulse[hand].exchange(0, std::memory_order_acq_rel), &strength, &ms, &hz) || !focused) continue;
        if (exiting::Leaving()) continue;  // the session is on its way out (docs/EXIT.md)
        XrHapticActionInfo info{XR_TYPE_HAPTIC_ACTION_INFO};
        info.action = g_actions[static_cast<int>(xb::Act::Haptic)];
        info.subactionPath = g_hands[hand];
        XrHapticVibration v{XR_TYPE_HAPTIC_VIBRATION};
        v.amplitude = strength;
        v.duration = static_cast<XrDuration>(ms) * 1000000;
        v.frequency = hz > 0 ? hz : XR_FREQUENCY_UNSPECIFIED;
        const XrResult r = xrApplyHapticFeedback(session, &info, reinterpret_cast<const XrHapticBaseHeader*>(&v));
        static bool logged[2] = {};
        if (!logged[hand]) {
            logged[hand] = true;
            Log("xr input: the %s hand's first vibration: %s (%d)", hand == 0 ? "left" : "right",
                XR_SUCCEEDED(r) ? "given" : "refused", static_cast<int>(r));
        }
    }
}

// The profile each hand is bound to, logged when it changes (checked once a second).
void CheckProfiles(XrSession session) {
    const uint64_t now = GetTickCount64();
    if (now < g_profileCheckAt) return;
    g_profileCheckAt = now + 1000;
    for (int hand = 0; hand < 2; ++hand) {
        XrInteractionProfileState state{XR_TYPE_INTERACTION_PROFILE_STATE};
        if (XR_FAILED(xrGetCurrentInteractionProfile(session, g_hands[hand], &state))) continue;
        if (state.interactionProfile != g_profiles[hand]) {
            g_profiles[hand] = state.interactionProfile;
            const std::string name = PathText(state.interactionProfile);
            Log("xr input: the %s hand is bound as %s", hand == 0 ? "left" : "right", name.c_str());
            // No profile: that controller sleeps or was put down, and its pictures stay.
            if (state.interactionProfile == XR_NULL_PATH) continue;
            const buttonart::Family family = buttonart::FamilyOf(name.c_str());
            if (g_family.exchange(family, std::memory_order_relaxed) != family) Log("xr input: the buttons are drawn as %s", buttonart::FamilyName(family));
        }
    }
}

// The right stick's up and down in play: the game's D-pad (input/StickDpad.h). `stick`: as OpenXR gives it.
void StickAsDpad(const XrVector2f& stick, bool click, bool play, padmap::XPad* pad) {
    if (!handtrack::Words().stickDpad) {
        g_stickDpad.Reset();
        return;
    }
    const padmap::StickDpad::Out d = g_stickDpad.Step(stick.x, stick.y, click, play, static_cast<double>(pace::NowNs()) * 1e-6);
    pad->buttons = static_cast<uint16_t>(pad->buttons | d.buttons);
    if (d.holdY) pad->ry = 0;
    if (d.holdX) pad->rx = 0;
    if (d.pushed) {
        // One tick in the hand that did it, the repair kit's the harder one.
        Vibrate(1, d.pushed > 0 ? 0.8f : 0.45f, d.pushed > 0 ? 40.0f : 25.0f);
        Log("xr input: the right stick pushed %s (%+.2f, %+.2f): the game's D-pad %s", d.pushed > 0 ? "up" : "down", stick.x, stick.y,
            d.pushed > 0 ? "up, the repair kit" : "down, the scan");
    }
    static int refused = 0;
    if (d.refused != padmap::StickDpad::Why::None && refused < 60) {
        ++refused;
        Log("xr input: the right stick at (%+.2f, %+.2f) is no push: %s", stick.x, stick.y, padmap::WhyText(d.refused));
    }
}

}  // namespace

bool Create(XrInstance instance, XrSession session, bool frameControllers) {
    g_instance = instance;
    g_ready = false;
    g_hands[0] = Path("/user/hand/left");
    g_hands[1] = Path("/user/hand/right");
    g_profiles[0] = g_profiles[1] = XR_NULL_PATH;

    XrActionSetCreateInfo setInfo{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::snprintf(setInfo.actionSetName, XR_MAX_ACTION_SET_NAME_SIZE, "mech");
    std::snprintf(setInfo.localizedActionSetName, XR_MAX_LOCALIZED_ACTION_SET_NAME_SIZE, "Mech");
    if (!Ok(xrCreateActionSet(instance, &setInfo, &g_set), "xrCreateActionSet")) return false;

    for (int i = 0; i < xb::kActCount; ++i) {
        const xb::ActInfo& a = xb::kActs[i];
        XrActionCreateInfo info{XR_TYPE_ACTION_CREATE_INFO};
        info.actionType = a.kind == xb::Kind::Bool    ? XR_ACTION_TYPE_BOOLEAN_INPUT
                          : a.kind == xb::Kind::Float ? XR_ACTION_TYPE_FLOAT_INPUT
                          : a.kind == xb::Kind::Pose  ? XR_ACTION_TYPE_POSE_INPUT
                          : a.kind == xb::Kind::Vibration ? XR_ACTION_TYPE_VIBRATION_OUTPUT
                                                      : XR_ACTION_TYPE_VECTOR2F_INPUT;
        std::snprintf(info.actionName, XR_MAX_ACTION_NAME_SIZE, "%s", a.name);
        std::snprintf(info.localizedActionName, XR_MAX_LOCALIZED_ACTION_NAME_SIZE, "%s", a.localized);
        info.countSubactionPaths = 2;
        info.subactionPaths = g_hands;
        if (!Ok(xrCreateAction(g_set, &info, &g_actions[i]), a.name)) {
            Destroy();
            return false;
        }
    }

    int accepted = 0;
    for (size_t i = 0; i < xb::kProfileCount; ++i) {
        const xb::Profile& p = xb::kProfiles[i];
        if (p.extension && !frameControllers) {
            Log("xr input: %s (%s) not suggested: the runtime does not offer %s", p.path, p.name, p.extension);
            continue;
        }
        if (Suggest(p)) ++accepted;
    }
    if (!accepted) {
        Log("xr input: the runtime took no controller profile: no VR controls this session");
        Destroy();
        return false;
    }

    XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attach.countActionSets = 1;
    attach.actionSets = &g_set;
    if (!Ok(xrAttachSessionActionSets(session, &attach), "xrAttachSessionActionSets")) {
        Destroy();
        return false;
    }
    // The hands' spaces (the VRIK body). Without them the controls still work: without the grip space the arm has no
    // hand to follow, without the aim space the gun lies in the hand as it is held.
    for (int hand = 0; hand < 2; ++hand) {
        g_handSpace[hand] = MakePoseSpace(session, xb::Act::HandPose, hand, "grip space (its arm has no hand to follow)");
        g_aimSpace[hand] = MakePoseSpace(session, xb::Act::AimPose, hand, "aim space (its gun follows the grip instead)");
        g_handsLogged[hand] = false;
    }
    g_ready = true;
    g_wasFocused = false;
    g_previousButtons = 0;
    g_profileCheckAt = 0;
    Log("xr input: controller actions attached (%d of %zu profiles suggested); synced each headset frame",
        accepted, xb::kProfileCount);
    return true;
}

void Sync(XrSession session) {
    if (!g_ready) return;
    handtrack::Start();  // the words
    XrActiveActionSet active{g_set, XR_NULL_PATH};
    XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
    sync.countActiveActionSets = 1;
    sync.activeActionSets = &active;
    const XrResult r = xrSyncActions(session, &sync);
    // XR_SESSION_NOT_FOCUSED (a success code): the runtime's menu or another app has the controls.
    const bool focused = r == XR_SUCCESS;
    if (focused != g_wasFocused) {
        g_wasFocused = focused;
        Log("xr input: the controls are %s", focused ? "ours (focused)" : "not ours (session not focused)");
    }
    CheckProfiles(session);
    GivePulses(session, focused);
    if (!focused) {
        g_previousButtons = 0;
        g_playButtons.Reset();
        g_stickDpad.Reset();
        HandTouch none;
        none.tickMs = GetTickCount64();
        g_touchBox.Write(none);
        Publish(padmap::XPad{}, false);
        return;
    }

    padmap::VrControls c;
    const XrVector2f left = GetVector(xb::Act::Stick, session, g_hands[0]);
    const XrVector2f right = GetVector(xb::Act::Stick, session, g_hands[1]);
    c.lx = left.x;
    c.ly = left.y;
    // --- Room scale --- (src/roomscale/RoomScaleInput.h): the AC walking after the player's head, added to
    // the player's own left stick (the player's stick wins). Nothing changes while room scale is off.
    roomscale::MergeLeftStick(&c.lx, &c.ly);
    c.rx = right.x;
    c.ry = right.y;
    c.leftTrigger = GetFloat(xb::Act::Trigger, session, g_hands[0]);
    c.rightTrigger = GetFloat(xb::Act::Trigger, session, g_hands[1]);
    c.leftGrip = GetFloat(xb::Act::Grip, session, g_hands[0]);
    c.rightGrip = GetFloat(xb::Act::Grip, session, g_hands[1]);
    c.leftStickClick = GetBool(xb::Act::StickClick, session, g_hands[0]);
    c.rightStickClick = GetBool(xb::Act::StickClick, session, g_hands[1]);
    c.leftRest = GetBool(xb::Act::ThumbRest, session, g_hands[0]);
    c.rightRest = GetBool(xb::Act::ThumbRest, session, g_hands[1]);
    c.a = GetBool(xb::Act::A, session, XR_NULL_PATH);
    c.b = GetBool(xb::Act::B, session, XR_NULL_PATH);
    c.x = GetBool(xb::Act::X, session, XR_NULL_PATH);
    c.y = GetBool(xb::Act::Y, session, XR_NULL_PATH);
    c.menu = GetBool(xb::Act::Menu, session, XR_NULL_PATH);

    HandTouch touch;
    touch.tickMs = GetTickCount64();
    touch.focused = 1;
    touch.rest[0] = c.leftRest;
    touch.rest[1] = c.rightRest;
    touch.trigger[0] = c.leftTrigger;
    touch.trigger[1] = c.rightTrigger;
    touch.stickX = left.x;
    touch.stickY = left.y;

    const padmap::XPad pad = padmap::Map(c, g_previousButtons);
    g_previousButtons = pad.buttons;
    for (int hand = 0; hand < 2; ++hand)
        touch.grip[hand] = !Answers(xb::Act::Grip, session, g_hands[hand])        ? kGripGone
                           : (pad.buttons & holsterhold::kGripButton[hand]) != 0 ? kGripPressed
                                                                                 : kGripOpen;
    g_touchBox.Write(touch);
    padmap::XPad mine = pad;
    const bool play = ButtonsInPlay();
    const bool noMotion = realpad::Off();
    // B dodges in play, in Hybrid mode too: X is under the thumb that walks. A real gamepad keeps its own layout: it is laid over this below.
    mine.buttons = g_playButtons.Step(pad.buttons, play);
    StickAsDpad(right, c.rightStickClick, play, &mine);
    // --- Comfort: the whole right stick, its up and down too, for the snap turns (comfort/TurnStick.h) ---
    comfort::turnstick::Publish(noMotion ? padmap::Merge(realpad::Now(), pad) : pad, static_cast<uint32_t>(GetTickCount64()));
    if (noMotion) mine = padmap::Merge(padmap::PadInPlay(realpad::Now(), play), mine);
    Publish(mine, true);
    comfort::steady::OnPad(mine, play);  // a boost's button: the view closes before the push

    // The first button and trigger changes, for the first test's log (then quiet).
    constexpr int kLogChanges = 40;
    if (g_changesLogged < kLogChanges &&
        (pad.buttons != g_lastLogged.buttons || (pad.leftTrigger > 0) != (g_lastLogged.leftTrigger > 0) ||
         (pad.rightTrigger > 0) != (g_lastLogged.rightTrigger > 0))) {
        ++g_changesLogged;
        Log("xr input: VR pad buttons 0x%04X, triggers %u/%u, sticks L(%d,%d) R(%d,%d) (change %d of the first %d)",
            static_cast<unsigned>(pad.buttons), static_cast<unsigned>(pad.leftTrigger),
            static_cast<unsigned>(pad.rightTrigger), static_cast<int>(pad.lx), static_cast<int>(pad.ly),
            static_cast<int>(pad.rx), static_cast<int>(pad.ry), g_changesLogged,
            kLogChanges);
        g_lastLogged = pad;
    }
}

// What the lead was, every few seconds.
struct LeadLog {
    uint64_t at = 0;
    uint32_t frames = 0, hands = 0;
    double leadMs = 0, lateMs = 0, brakeMs = 0, brakeMostMs = 0, us = 0, usMost = 0;

    void Tell(uint64_t nowMs, const stereo::HandTrackConfig& words, int aheadFrames, double periodMs) {
        if (!at) at = nowMs;
        if (nowMs - at < 5000 || !frames) return;
        const double n = frames, h = hands ? hands : 1;
        char how[160];
        if (words.lead == stereo::LeadKind::Auto && g_shownAge.Known())
            std::snprintf(how, sizeof(how), "auto: the pictures light up %.2f headset frames of %.2f ms after their head pose, give or take %.2f",
                          static_cast<double>(g_shownAge.Frames()), periodMs, static_cast<double>(g_shownAge.Spread()));
        else
            std::snprintf(how, sizeof(how), "%s", words.lead == stereo::LeadKind::Off     ? "off: the head pose's"
                                                  : words.lead == stereo::LeadKind::Fixed ? "the file's"
                                                                                          : "auto, not measured yet: the head pose's");
        Log("hands: taken %.1f ms past the headset's frame (%s; %.1f ms of it: the arms are drawn later than their camera); the camera's head %d frame(s) past it; a braking hand got %.2f ms less (%.1f at most); "
            "located in %.0f us (%.0f at most)",
            leadMs / n, how, lateMs / n, aheadFrames, brakeMs / h, brakeMostMs, us / n, usMost);
        *this = {};
        at = nowMs;
    }
};

void LocateHands(XrSpace base, XrSpace view, XrTime display, XrDuration period, int aheadFrames) {
    // Counted also while nobody asks: the first arm finds the lead measured. The last headset frame's pair.
    if (xrstereo::NewPairThisFrame()) g_shownAge.Note(xrstereo::NewPairPoseAge());
    if (!g_ready || !g_wantHands.load(std::memory_order_relaxed)) return;
    static stereo::HandTrack track[2];
    static stereo::LeadBrake brake[2];
    static LeadLog told;
    static int64_t before = 0, beforeNs = 0;
    static uint64_t toldAt[2] = {};
    static bool sureLogged[2] = {};
    static uint32_t count = 0;
    handtrack::Start();
    const stereo::HandTrackConfig words = handtrack::Words();
    const bool led = words.lead != stereo::LeadKind::Off;
    const int64_t late = words.lateMs < 0 ? g_armsLate.load(std::memory_order_relaxed) * period : static_cast<int64_t>(static_cast<double>(words.lateMs) * 1e6);
    const int64_t lead = stereo::LeadNs(words.lead, words.leadMs, g_shownAge, aheadFrames, period, late);
    const XrTime time = display + lead;
    stereo::HandsSnapshot snap;
    snap.displayTime = time;
    snap.tickMs = GetTickCount64();
    snap.locatedNs = pace::NowNs();
    snap.headTime = display + aheadFrames * period;  // what LocateAndPublish (xr/XrStereo.cpp) gives this frame's head
    snap.led = led ? 1u : 0u;
    const float dt = before ? static_cast<float>(static_cast<double>(time - before) * 1e-9) : 0.0f;
    before = time;
    // Headset frames since the last look, by the clock: the runtime moves its display time by 20 ms at once now and then,
    // and the poses do not move with it.
    const int64_t steps = beforeNs && period > 0 ? (snap.locatedNs - beforeNs + period / 2) / period : 0;
    const int frames = steps > 100 ? 0 : std::max(static_cast<int>(steps), beforeNs ? 1 : 0);
    beforeNs = snap.locatedNs;
    const float periodSec = static_cast<float>(static_cast<double>(period) * 1e-9);
    snap.headValid = LocatePose(view, base, time, &snap.head) ? 1u : 0u;
    handtrack::Row row;
    row.tickMs = snap.tickMs;
    row.timeNs = time;
    row.displayNs = display;
    row.head = snap.head;
    for (int hand = 0; hand < 2; ++hand) {
        XrSpaceLocationFlags flags = 0;
        if (!LocatePose(g_handSpace[hand], base, time, &snap.grip[hand], &flags)) {
            track[hand].Step(false, false, {}, dt, words, nullptr, nullptr);
            brake[hand].Reset();
            continue;
        }
        snap.valid[hand] = 1;
        snap.aimValid[hand] = LocatePose(g_aimSpace[hand], base, time, &snap.aim[hand]) ? 1u : 0u;
        const bool seen = (flags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT) != 0;
        snap.tracked[hand] = seen ? 1u : 0u;
        snap.raw[hand] = snap.grip[hand].p;
        row.flags[hand] = static_cast<uint32_t>(flags);
        row.raw[hand] = snap.grip[hand];
        row.aim[hand] = snap.aim[hand];
        stereo::Pose now;  // where it is in the headset's own frame: what the lead is taken from
        if (!led || !LocatePose(g_handSpace[hand], base, display, &now)) {
            now = snap.grip[hand];
            brake[hand].Reset();
        } else {
            const stereo::LeadShare share = brake[hand].Step(now, frames, periodSec);
            if (words.brake) {
                const stereo::Pose then = snap.grip[hand];
                snap.grip[hand] = stereo::Led(now, then, share);
                if (snap.aimValid[hand]) snap.aim[hand] = stereo::WithGrip(then, snap.grip[hand], snap.aim[hand]);
                const double less = (1.0 - static_cast<double>(share.place)) * static_cast<double>(lead) * 1e-6;
                told.brakeMs += less;
                told.brakeMostMs = std::max(told.brakeMostMs, less);
                ++told.hands;
            }
        }
        row.now[hand] = now;
        // Without the head there is nothing to hold it by.
        const stereo::HandTrack::Lost lost = track[hand].Step(true, seen || (words.hold && !snap.headValid), snap.head.p, dt, words, &snap.grip[hand],
                                                              snap.aimValid[hand] ? &snap.aim[hand] : nullptr);
        row.used[hand] = snap.grip[hand].p;
        row.usedAim[hand] = snap.aim[hand].q;
        if (track[hand].Sure() && !sureLogged[hand]) {
            sureLogged[hand] = true;
            Log("hands: the runtime says when the %s controller is seen", hand == 0 ? "left" : "right");
        }
        if (lost.told && snap.tickMs - toldAt[hand] > 500) {
            toldAt[hand] = snap.tickMs;
            if (lost.held)
                Log("hands: the %s controller was out of the cameras' sight for %.2f s: held; the headset's guess had gone up to %.0f cm from there, the "
                    "hand came back %.0f cm from it",
                    hand == 0 ? "left" : "right", lost.seconds, lost.guessCm, lost.realCm);
            else
                Log("hands: the %s controller was out of the cameras' sight for %.2f s: it went on as the headset guessed it and came back %.0f cm from "
                    "there, eased",
                    hand == 0 ? "left" : "right", lost.seconds, lost.jumpCm);
        }
        if (!g_handsLogged[hand]) {
            g_handsLogged[hand] = true;
            // The angle between the two is the runtime's own choice for the controller: the offset to look at when a gun
            // points well off the hand (docs/HAND-RAY.md).
            const stereo::Vec3 ray = stereo::Rotate(snap.aim[hand].q, {0, 0, -1});
            const stereo::Vec3 handle = stereo::Rotate(snap.grip[hand].q, {0, 0, -1});
            const float c = ray.x * handle.x + ray.y * handle.y + ray.z * handle.z;
            Log("xr input: the %s hand's grip pose is tracked: (%.2f, %.2f, %.2f) in LOCAL; its aim pose %s (%.0f deg from the "
                "handle's line)",
                hand == 0 ? "left" : "right", snap.grip[hand].p.x, snap.grip[hand].p.y, snap.grip[hand].p.z,
                snap.aimValid[hand] ? "too" : "is NOT", std::acos(std::clamp(c, -1.0f, 1.0f)) * 57.29578f);
        }
    }
    g_handsLast[count++ % kHandsKept].Write(snap);
    g_handsBox.Write(snap);
    handtrack::Trace(row);
    const double us = static_cast<double>(pace::NowNs() - snap.locatedNs) * 1e-3;
    ++told.frames;
    told.leadMs += static_cast<double>(lead) * 1e-6;
    told.lateMs += words.lead == stereo::LeadKind::Auto ? static_cast<double>(late) * 1e-6 : 0.0;
    told.us += us;
    told.usMost = std::max(told.usMost, us);
    told.Tell(snap.tickMs, words, aheadFrames, static_cast<double>(period) * 1e-6);
}

void WantHands(bool want) { g_wantHands.store(want, std::memory_order_relaxed); }

bool NewestHands(stereo::HandsSnapshot* out) { return g_handsBox.Read(out); }

void ArmsDrawnLate(int frames) { g_armsLate.store(frames, std::memory_order_relaxed); }

bool HandsOfHead(int64_t headTime, stereo::HandsSnapshot* out) {
    stereo::HandsSnapshot s;
    for (const auto& box : g_handsLast) {
        if (!box.Read(&s) || s.headTime != headTime) continue;
        *out = s;
        return true;
    }
    return false;
}

bool NewestTouch(HandTouch* out) { return g_touchBox.Read(out); }

void Vibrate(int hand, float strength, float ms, float hz) {
    if (hand == 0 || hand == 1) g_pulse[hand].store(PackPulse(strength, ms, hz), std::memory_order_release);
}

void Destroy() {
    g_ready = false;
    for (XrSpace* spaces : {g_handSpace, g_aimSpace}) {
        for (int hand = 0; hand < 2; ++hand) {
            if (spaces[hand] != XR_NULL_HANDLE) xrDestroySpace(spaces[hand]);
            spaces[hand] = XR_NULL_HANDLE;
        }
    }
    if (g_set != XR_NULL_HANDLE) xrDestroyActionSet(g_set);  // its actions go with it
    g_set = XR_NULL_HANDLE;
    for (XrAction& a : g_actions) a = XR_NULL_HANDLE;
    g_previousButtons = 0;
    Publish(padmap::XPad{}, false);
}

bool NewestPad(padsnapshot::Published& out) { return g_pad.Read(out); }

buttonart::Family CurrentFamily() { return g_family.load(std::memory_order_relaxed); }

bool ButtonsInPlay() {
    return camwrite::AcEyesOn() && !stereo::gameeyes::SceneStill() && !camwrite::GameCameraQuiet() && !bridge::g_playerDown.load(std::memory_order_relaxed);
}

}  // namespace rv::xrinput
