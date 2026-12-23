#pragma once

// The AC eyes' finding (body/AcEyes.cpp, body/BodyFind.h's Layout: the player, the AC's skeleton and the
// path to its moving pose), for the VRIK body (body/Vrik.cpp). A copy: the finder publishes a new one when
// the player object changes or a step of the search ends, and counts each.

#include <cstdint>

#include "body/BodyFind.h"

namespace rv::acEyes {

// How many layouts were published so far (it changes when there is a new one to copy). Lock-free.
uint32_t LayoutGeneration();

// The newest layout (not ok before the AC is found) and its count. A moment under the finder's lock (shared);
// copy only when LayoutGeneration changed.
uint32_t CopyLayout(body::Layout* out);

// The AC was put together anew under the same player object (body/Vrik.cpp saw it): its skeleton and rest pose are read again at
// their known place and published; the AC's place and turn, and so the view, stand. Any thread, no waiting.
void ReadSkeletonAgain();

}  // namespace rv::acEyes
