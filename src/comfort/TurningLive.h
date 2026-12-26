#pragma once
// Snap turns and the turning speed, live (docs/COMFORT.md, "Turning"): the words, the tick in the hand, the blink, the log. What it decides is pure
// and tested (comfort/Turning.h); the body lock (body/BodyLock.h) turns the view and brings the AC after it. Before, After and Poll: the AC eyes'
// anchor thread only.
#include <cstdint>

#include "body/BodyLock.h"
#include "comfort/ComfortTypes.h"

namespace rv::comfort::turning {

// From the main session, once, before or after the threads start: where the words come from (comfort/MotionLive.h LatestConfig) and the short dark
// (comfort/VignetteLive.h Blink). Without the first the file is read here; without the second nothing goes dark.
using ConfigFn = bool (*)(Config*);
using BlinkFn = void (*)(float strength);
void Join(ConfigFn config, BlinkFn blink);

// Once `in` says all there is about the stick, the head and the menu, and before anybody looks at its stick.
void Before(uint64_t now, bool locked, bodylock::Inputs* in);
// After the body lock's tick. `mech`: its front, degrees.
void After(uint64_t now, float mech, const bodylock::Inputs& in, const bodylock::Outputs& o, const bodylock::Controller& lock);
// The switch file, after the frame's anchor is out (it asks the disk).
void Poll(uint64_t now);

// All steps so far in degrees, over 0 to the right: goes out with the anchor, so that a step comes in one frame (StepLatch) and nobody takes it for
// a turn of thousands of degrees a second (Motion::turn).
int Stepped();

}  // namespace rv::comfort::turning
