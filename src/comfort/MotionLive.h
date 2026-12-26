#pragma once
// The measure and the words, live (docs/COMFORT.md): what moves the pilot's view just now (comfort/MotionLevel.h), and rubiconvr_comfort.txt for every
// part of the feature, so that five parts do not read one file five times. Off, and then only a look at the file four times a second, until the file or
// the launcher's Comfort page asks for something.
#include "comfort/ComfortTypes.h"

namespace rv::camwrite {
struct DrawnEye;
}

namespace rv::comfort {

// From the loader's thread, once: the thread that reads the words and writes the log.
void Start();

// Any thread, never waits. The newest look at the view's movement; the values go to 0 by themselves when nobody measures any more (a load, the pause
// menu). False: the feature is off, or nothing was measured yet; `out` is then a Motion of zeros.
bool LatestMotion(Motion* out);

// Any thread, never waits. The words as they are now. False: nothing is asked for; `out` is then a Config with everything off.
bool LatestConfig(Config* out);

// The camera write (render/CamWrite.cpp), once a game frame, with the view it has just made: some hundred nanoseconds of arithmetic, no lock, no
// memory of the game's, no log. Returns at once while the feature is off.
void OnEye(const camwrite::DrawnEye& eye, bool play);

}  // namespace rv::comfort
