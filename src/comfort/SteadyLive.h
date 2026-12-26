#pragma once
// The steady camera, the push felt in the hands, and what the pilot's button says before the AC moves: live (docs/COMFORT.md, "The camera's own
// movement"). What it decides is pure: comfort/SteadyEye.h, SteadyRumble.h, SteadyExpect.h. The words and the measure are comfort/MotionLive.h's.
#include "comfort/ComfortTypes.h"
#include "input/PadMap.h"

namespace rv::comfort::steady {

// The short dark at a boost (comfort/VignetteLive.h Blink): `SetBlink(&comfort::Blink)`, once, before the first frame. Without it nothing goes dark.
using BlinkFn = void (*)(float strength);
void SetBlink(BlinkFn blink);

// From the loader's thread, once: the hum joins the hands' player (sound/Player.h).
void Start();

// The camera write (render/CamWrite.cpp), for each camera it makes at the AC's eyes: how far the eye is over its place just now, metres of the AC. 0
// to the bit without `steady on`, outside play, and whenever the AC stands or goes level. `ac`: where the AC is. No lock, no log, no game memory.
float EyeUp(V3 ac, bool play);

// The sword's push (push/SwordPush.cpp), as a soft lunge begins: the view may begin to close with it. Any thread.
void OnLunge();

// The headset's thread, once a frame: the pad as the game gets it.
void OnPad(const padmap::XPad& pad, bool play);

}  // namespace rv::comfort::steady
