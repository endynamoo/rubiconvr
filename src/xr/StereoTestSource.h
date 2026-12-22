#pragma once

// The test pattern as an eye source (EyeSource.h), for rubiconvr_stereo_test.txt: each headset frame
// both eyes are drawn on the XR thread's command list, each with its own located view (StereoMath.h
// TestPattern: a wall of dots 2 m ahead in LOCAL, a red "L" in the left eye, a blue square in the
// right; the wall is a floating panel, xr/PanelFollow.h, that glides round in front when the head turns
// away, or stays put with `fixed`, rubiconvr_screen_fixed.txt), into the source's own textures, keyed by the headset frame id (StereoKeying.h PairBook).
// Clears only, no shader.

#include <memory>

#include "xr/EyeSource.h"

namespace rv::stereo {

std::unique_ptr<EyeSource> MakeTestPatternSource(bool fixed);

}  // namespace rv::stereo
