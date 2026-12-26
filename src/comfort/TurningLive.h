#pragma once
// Snap turns and the turning speed, live (docs/COMFORT.md, "Turning"): the words, the tick in the hand, the blink, the log. What it decides is pure
// and tested (comfort/Turning.h); the body lock (body/BodyLock.h) turns the view and brings the AC after it. The words come from comfort/MotionLive.h.
#include <cstdint>

#include "body/BodyLock.h"

namespace rv::comfort::turning {

// Where the short dark of `blink on` comes from (comfort/VignetteLive.h Blink), once, at any time and from any thread. Without it nothing goes dark.
using BlinkFn = void (*)(float strength);
void SetBlink(BlinkFn blink);

// The AC eyes' anchor thread, once a tick each.
// Once `in` says all there is about the stick, the head and the menu, and before anybody looks at its stick.
void Before(uint64_t now, bool locked, bodylock::Inputs* in);
// After the body lock's tick. `mech`: its front, degrees.
void After(uint64_t now, float mech, const bodylock::Inputs& in, const bodylock::Outputs& o, const bodylock::Controller& lock);

// All steps so far in degrees, over 0 to the right: goes out with the anchor, so that a step comes in one frame (StepLatch) and nobody takes it for
// a turn of thousands of degrees a second (Motion::turn).
int Stepped();

}  // namespace rv::comfort::turning
