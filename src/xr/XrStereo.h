#pragma once

// Native stereo's headset side (DESIGN.md 5b; NATIVE-STEREO-RESEARCH.md P5/P7), driven by
// xr/XrScreen.cpp's frame loop:
// - every headset frame: both eyes located (xrLocateViews, LOCAL, the frame's predicted display time)
//   and the head (VIEW in LOCAL), published lock-free for the game's camera (ReadPose; StereoPose.h);
// - with rubiconvr_stereo_test.txt next to the game (the test pattern) or rubiconvr_stereo.txt (M2 P3:
//   the game itself, alternate-eye rendering, xr/GameEyeSource.h): an eye source (EyeSource.h) gives a
//   pair of eye images, each with the view it was drawn with; they are copied into two per-eye
//   swapchains (the test pattern: the headset's recommended size x launcher.ini "scale"; the game: its
//   image's own size, the layer's FOV saying what the image covers) and
//   shown as ONE projection layer, each eye with the pose and off-axis FOV its image was rendered
//   with. That layer replaces M1's quad (still one layer a frame: docs/XR-ENDFRAME-STALL.md).
// - with rubiconvr_upscale.txt as well (the game's images only): instead of the copy, each eye keeps its own
//   view of its image and is upscaled into its swapchain at the headset's pixels per degree, on the XR queue
//   (upscale/StereoUpscale.h; docs/UPSCALE.md "In the stereo path"); the layer gets the kept part's angles.
// Without the switch nothing changes for M1: the poses are published, nothing else is made.

#include <openxr/openxr.h>

#include <cstdint>
#include <string>
#include <vector>

#include "xr/StereoPose.h"

struct ID3D12Device;
struct ID3D12CommandQueue;
struct ID3D12Fence;

namespace rv::xrstereo {

// Next to the game's exe: the stereo test pattern on a projection layer instead of M1's screen.
inline constexpr const wchar_t* kStereoTestFile = L"rubiconvr_stereo_test.txt";

// At Start: reads the switches (logged).
void Configure(const std::wstring& exeDir);
bool TestOn();
// rubiconvr_stereo.txt (M2 P3): the game's own images, one eye per game frame (xr/GameEyeSource.h).
bool GameOn();

struct SessionInfo {
    XrSession session = XR_NULL_HANDLE;
    XrSpace local = XR_NULL_HANDLE;
    XrSpace view = XR_NULL_HANDLE;
    XrViewConfigurationType viewConfig = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    uint32_t recommendedW = 0, recommendedH = 0;
    const std::vector<int64_t>* formats = nullptr;  // the runtime's swapchain formats
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;  // the XR queue (the session's)
    ID3D12Fence* fence = nullptr;         // the XR queue's fence, shared with XrScreen
    uint64_t* fenceValue = nullptr;       // its last signalled value (XR thread only)
};

// After the session is made (the XR thread).
void Begin(const SessionInfo& info);
// Each headset frame, after xrBeginFrame. Publishes the poses; with the stereo path on and something
// to show, returns the projection layer to submit (instead of the quad); else nullptr.
const XrCompositionLayerBaseHeader* Frame(const XrFrameState& frame, int64_t gameFormat);
// The XR thread, after Frame: the session has the stereo layer (a switch on and stereo views), and whether it has
// eye images to show now (not gone quiet: a menu or a load shows M1's flat screen), whether or not this headset
// frame renders. The VR UI splits the HUD off only while it is live (ui/UiPass.h SplitWanted).
bool Active();
bool Live();
// The XR thread, after Frame: whether this headset frame put a new pair in the swapchains, and how many headset
// frames ago the pose that pair was drawn with was published (-1: not known). For the frame pacing's line and
// its pose time (render/FramePace.h).
bool NewPairThisFrame();
int64_t NewPairPoseAge();
// The XR thread, after Frame: the headset frame whose head pose the pair now shown was drawn with (0: not known).
uint64_t ShownHeadFrame();
// ... and the game frame it was drawn in (the present count at its camera write; 0: not known).
uint64_t ShownGameFrame();
// Before the session goes: waits for the XR queue, destroys the swapchains, releases the source.
void End();
// The player recentred (XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING): the test wall goes in front again.
void Recentred();

// Any thread: the newest head and eye poses (false: none yet). The game's camera reads this.
bool ReadPose(stereo::HeadSnapshot* out);

}  // namespace rv::xrstereo
