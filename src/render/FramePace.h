#pragma once

// Frame pacing's Windows side (pace/PaceMath.h has the rule and why): the hold in the game's Present (our
// hook in dxgi.dll, render/PresentHook.cpp), the fence that tells when a frame's work is done on the game's
// present queue, and the once-a-second line. rubiconvr_pace.txt next to the game (no file: on).
//
// Threads:
// - the XR thread (xr/XrScreen.cpp), once a headset frame: Pick() right before it takes the newest image or
//   pair, then HeadsetFrame() with what that frame got. It never waits here.
// - the game's presenting thread: FrameQueued() after the frame's last copy was queued (a fence signal on
//   the present queue), HoldAfterPresent() after the game's own Present returned (the hold).
// - the pace thread (ours): stamps the fence's completions, re-reads the file once a second.
// Nothing here touches the game's executable or its memory.

#include <cstdint>
#include <string>

struct ID3D12CommandQueue;

namespace rv::pace {

// Once, when the VR screen starts (never with rubiconvr_flat.txt): reads the file, starts the pace thread.
void Start(const std::wstring& exeDir);

// The clock every time here is on (QueryPerformanceCounter in ns).
int64_t NowNs();

// ---- The XR thread ----
struct PickStamp {
    int64_t ns = 0;          // now
    uint64_t doneValue = 0;  // the newest game frame finished on the GPU, and when
    int64_t doneNs = 0;
};
PickStamp Pick();

struct HeadsetFrameInfo {
    PickStamp pick;
    int64_t periodNs = 0;     // the headset's, as measured (pace/HeadsetRate.h)
    bool showing = false;     // this headset frame shows the game (the stereo layer or the screen)
    bool newImage = false;    // ... and got a new pair (or a new image for the screen)
    int64_t poseAgeFrames = -1;  // a new pair: headset frames since the pose it was drawn with (-1: not known)
};
void HeadsetFrame(const HeadsetFrameInfo& frame);
// The session stopped or ended: nothing is held until headset frames come again.
void HeadsetStopped();
// Headset frames ahead of the current one the game's camera pose is predicted for (0: the current frame's).
int PoseAheadFrames();
// `buffer` (pace/PaceMath.h, the one-pair buffer) is in force: any thread. What a pick of a pair left waiting and
// passed over: the XR thread, for the line.
bool Buffering();
void NotePairs(int waiting, int passed);
// A pair that is never offered (the camera guard keeps it back, xr/GameEyeSource.h Withhold): any thread, for the line.
void NoteWithheld();

// `long` stands in rubiconvr_pace.txt in `dir` now (render/ShaderWatch.h, before Start): any thread.
bool LongFramesWanted(const std::wstring& dir);

// ---- The game's presenting thread (one frame = one outermost, non-TEST Present) ----
void FrameQueued(ID3D12CommandQueue* queue);
void HoldAfterPresent();

}  // namespace rv::pace
