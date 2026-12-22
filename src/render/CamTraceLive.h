#pragma once

// The camera trace's running part (camtrace/CamTrace.h, docs/CAM-TRACE.md): a low-priority thread of
// our own that watches rubiconvr_cam_trace.txt next to the game (four times a second), arms
// the ring when the file is saved with `on`, and when the window is over writes rubiconvr_cam_trace.csv
// and logs the statistics ("cam trace:" lines). Read-only towards the game: no game memory, no hooks;
// the records are filled by the camera write's own passes (render/CamWrite.cpp, `--- Cam trace ---`).

#include <string>

#include "camtrace/CamTrace.h"

namespace rv::camtrace {

// The one ring. The camera write asks On() (one relaxed load) before it gathers anything.
extern Ring g_ring;
inline bool On() { return g_ring.Recording(); }

// From the camera write's Start (once): starts the thread. `dir`: the game's folder, with its slash.
void Start(const std::wstring& dir);

}  // namespace rv::camtrace
