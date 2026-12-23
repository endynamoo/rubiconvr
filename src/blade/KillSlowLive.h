#pragma once
// Slow motion at the sword's kills, at work (KillSlow.h has the rules, docs/KILL-SLOWMO.md the whole). One thread of ours, asleep
// until a kill comes. Every access goes through the game bridge.
#include <string>

namespace rv::blade::slow {

// The hits' thread (blade/BladeHits.cpp), all three: once at its start; at each change of the sword's file ("": there is none);
// and at each enemy the sword has killed. None of them waits.
void Start();
void Words(const std::string& text);
void Kill();

// How fast the world runs by our doing: 1 when we do nothing. Any thread.
float WorldSpeed();

}  // namespace rv::blade::slow
