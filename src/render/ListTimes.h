#pragma once

// Native stereo: how long each of the right eye's lists takes on the graphics card (`gputime` in rubiconvr_native.txt,
// docs/GPU-COST.md). Once a second one frame's replay is submitted with a timestamp of ours between every two lists. The
// left eye runs the same lists, so they cost it about the same. Only the Present thread calls this.

#include <d3d12.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rv::listtimes {

inline constexpr size_t kMostLists = 255;

enum Kind : int { kOther = 0, kScene, kFullScreen, kSmaller, kHud, kKinds };

// What one list draws into, for the log.
struct What {
    int number = 0;    // in the order the game submitted the frame's lists (as `lists` and `skiplists` count them)
    std::string text;  // its targets
    int kind = kOther;
};

// Whether the next frame may be timed: `everyMs` since the last one, that one read, the objects made.
bool Due(ID3D12Device* device, uint64_t everyMs);
// `submit`: our first list, then `what.size()` lists of the frame. Puts the timestamps' lists between them, and one at the end
// that reads them back. False: unchanged.
bool Weave(std::vector<ID3D12CommandList*>* submit, std::vector<What> what);
// The fence value after which the woven submit is done.
void Queued(uint64_t value);
// Logs the timed frame once `done` (the fence's value now) says it is through. True: it was logged.
bool Poll(uint64_t done, ID3D12CommandQueue* queue);

// The log's text from the timestamps, in milliseconds: at[i] is where list i starts, at[n] the end. `most`: how many of
// the longest are named.
std::string Text(const std::vector<What>& what, const std::vector<double>& at, size_t most);

}  // namespace rv::listtimes
