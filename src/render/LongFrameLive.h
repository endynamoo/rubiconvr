#pragma once

// Long frames' Windows side (pace/LongFrame.h has the rule): the stamps in the game's frame, and the "long:" lines.
// Off without the word `long` in rubiconvr_pace.txt: every call below is then one relaxed load, there is no thread, and
// no pipeline method is hooked (render/ShaderWatch.h).
//
// On, the presenting thread asks the system for three counts a frame (page faults, bytes read, its own cycles) and puts
// a long frame into a ring; a thread of ours, below the game's priority, writes the lines ten times a second. The
// second's line says what the stamping took of a frame.
//
// Threads: FrameStart, and the marks of the Present: the presenting thread. The other marks: the thread they are about
// (the camera's: our watcher). FenceRead, ShaderMade: any. Configure: the pace thread (the word, read once a second).

#include <atomic>
#include <cstdint>

#include "pace/LongFrame.h"

namespace rv::longframe {

inline std::atomic<bool> g_on{false};
inline bool On() { return g_on.load(std::memory_order_relaxed); }

// The limit in ms; 0: off. The same again does nothing.
void Configure(double limitMs);

namespace live {
void FrameStart();
void Stamp(Mark mark, int64_t ticks);
void FenceRead(bool held);
void ShaderMade(int64_t ticks);
int64_t Ticks();
}  // namespace live

// The game's Present begins (the outermost, not a test): the last frame ends here.
inline void FrameStart() {
    if (On()) live::FrameStart();
}
// A moment of the frame, now or at `ticks` (QueryPerformanceCounter): the first of each frame counts.
inline void Stamp(Mark mark) {
    if (On()) live::Stamp(mark, live::Ticks());
}
inline void Stamp(Mark mark, int64_t ticks) {
    if (On()) live::Stamp(mark, ticks);
}
// The game read a fence. `reached`: it has every value let through to it; `held`: a signal of it is held by us. Reads
// close together are a wait: for our signal, or for the GPU.
inline void FenceRead(bool reached, bool held) {
    if (On() && (held || !reached)) live::FenceRead(reached);
}
// A pipeline was made, in `ticks` (render/ShaderWatch.cpp). ShadersCounted: its hooks are in.
inline void ShaderMade(int64_t ticks) {
    if (On()) live::ShaderMade(ticks);
}
void ShadersCounted();

}  // namespace rv::longframe
