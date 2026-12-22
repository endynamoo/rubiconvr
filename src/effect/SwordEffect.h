#pragma once
// The game's own green sword, held out while the player's sword is on (docs/SWORD-EFFECT.md). Behind
// rubiconvr_sword_effect.txt next to the game's exe (effect/EffectMath.h Words), re-read live; without the file as the game
// starts nothing is hooked, and nothing here runs.
//
// `probe` (read-only): what an attack of the game brings with it, written to rubiconvr.log about 1.5 s after each cut ("effect:" lines):
//   - the effects born around it, from the game's own list (bridge/SfxObjects.h): their ids, what they hang on, how long they
//     live, and which of their numbers are clocks, countdowns and switches
//   - the pipelines that draw only then, from the list mirror's detours (render/ListMirror.h): blending, buffers, targets, and
//     how near the forearm a place in their buffers is
// Collected in memory, compared and written by a thread of ours. Nothing of the game's is written, hooked or called.
//
// `on` with `way memory`: the attack's effects at the wrist are kept from ageing while the sword is out (effect/KeepAlive.h: data
// writes, each checked). They are only there after a real attack of the game, so the first one teaches and shows nothing new.

#include "blade/Blade.h"

namespace rv::effect {

// From the loader's thread, before nsprobe::Start: the file is looked at once here for the hooks, then every 250 ms.
void Start();
// The file is there and asks for something. One load.
bool Wanted();
// The game's own effect is held out now: our copy of it stays away (blade/BladeDraw.cpp). One load.
bool Shows();
// The Present hook, at each real Present. One load when off.
void OnPresent();
// The arms' thread (body/Vrik.cpp), next to blade::AfterArms.
void AfterArms(const blade::ArmsNow& a);

}  // namespace rv::effect
