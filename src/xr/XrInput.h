#pragma once

// The VR controllers through OpenXR actions (the owner, 2026-12-21: "Let's get OpenXR working so we
// just skip over the gamepad emulation"): one action set on the VR screen's session
// (xr/XrScreen.cpp), its bindings per controller profile (xr/XrBindings.h), synced each headset
// frame on the XR thread and mapped to one XInput-shaped pad (input/PadMap.h) that the input hooks
// (input/InputHooks.h) hand to the game. Everything here runs on the XR thread, except NewestPad.

#include <openxr/openxr.h>

#include "input/PadSnapshot.h"
#include "ui/ButtonArt.h"
#include "xr/HandPose.h"
#include "xr/HandTouch.h"

namespace rv::xrinput {

// Right after xrCreateSession (before xrBeginSession; OpenXR allows one attach per session): the
// action set, the suggested bindings and the attach. False (logged) when the runtime took no
// profile: the screen goes on without VR controls. `frameControllers`: the instance has the Steam Frame's extension on.
bool Create(XrInstance instance, XrSession session, bool frameControllers);

// Each headset frame while the session runs: xrSyncActions, the pad mapped and published.
void Sync(XrSession session);

// Before the session is destroyed: the actions go and the pad is published as idle.
void Destroy();

// The newest pad, from any thread (lock-free). False before the first sync.
bool NewestPad(padsnapshot::Published& out);

// The controllers in the player's hands, for the pictures of their buttons (ui/ButtonArt.h), from any thread. Touch until OpenXR
// names others; a controller that sleeps or is put down changes nothing.
buttonart::Family CurrentFamily();
// Whether the buttons mean what they mean in play now (B and X trade places, input/PlayButtons.h), from any thread. The one rule for
// the buttons themselves and for their pictures in the game (ui/IconSwap.h): so the two never disagree.
bool ButtonsInPlay();

// --- The hands' poses (the VRIK body, body/Vrik.h) ---
// Each headset frame after Sync, on the XR thread: both grip and both aim poses, and the head (`view`), located in `base`
// (LOCAL, the space the head's poses are in) for the moment the picture made from them lights up (xr/HandLead.h), and
// published. `display`, `period`: xrWaitFrame's; `aheadFrames`: how far past it the camera's head pose is predicted
// (pace::PoseAheadFrames). Nothing while nobody asked (WantHands).
void LocateHands(XrSpace base, XrSpace view, XrTime display, XrDuration period, int aheadFrames);
// From any thread: whether LocateHands should run (off at the start).
void WantHands(bool want);
// The newest hands, from any thread (lock-free). False before the first one.
bool NewestHands(stereo::HandsSnapshot* out);
// The hands of the same headset frame as the head snapshot with this displayTime, from any thread (lock-free). False (and
// `out` left alone) when they are not among the last few.
bool HandsOfHead(int64_t headTime, stereo::HandsSnapshot* out);
// From the solve: the arms made from these hands are drawn this many frames after their camera's picture (`late auto`).
void ArmsDrawnLate(int frames);

// --- Reloads by hand (reload/Reload.h) ---
// The thumbrests, triggers and left stick as last synced, from any thread (lock-free). False before the first sync.
bool NewestTouch(HandTouch* out);
// One vibration in a hand (0 left, 1 right), from any thread: given at the next headset frame. A newer one takes the
// place of one still running or waiting. `hz` 0: the runtime's own choice.
void Vibrate(int hand, float strength, float ms, float hz = 0);

}  // namespace rv::xrinput
