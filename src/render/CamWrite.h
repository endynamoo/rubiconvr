#pragma once

// M2 step P2, the first camera WRITE (docs/NATIVE-STEREO-RESEARCH.md section 6): moves the game's
// rendered view by writing the camera objects' data, without touching the exe's code. Behind two switch
// files next to the game's exe, both off by default:
// - rubiconvr_cam_test.txt: a fixed edit added to the game camera every frame (offset in metres in the
//   camera's frame, yaw in degrees, a FOV in radians) and when to write it (camwrite/CamConfig.h);
// - rubiconvr_cam_head.txt: the head-tracked camera (the game camera's position plus the head's
//   movement since head mode began, its yaw times the head's rotation), from xrstereo::ReadPose. With
//   `roomscale on`, the head's movement is room scale's (roomscale/RoomScaleLive.h: held inside the AC's
//   head, the AC walked after a step), for both eyes.
// - rubiconvr_stereo.txt (M2 P3): the per-eye camera for alternate-eye rendering (below); it takes
//   precedence over the two test files.
// If no file is there when the game starts, nothing is installed and every entry point returns
// at once. If one is, the module is armed for the session: the files are re-read every 250 ms (edit
// them live; deleting both stops the writes and puts the game's values back; editing the head file
// re-centres the head).
//
// Writes: only the CSCamera's perspective cameras (heap objects; [0x144E09E80] -> +0x08..+0x20), each
// checked by its vtable before every write; never inside the game's image. Hooks: ExecuteCommandLists
// in D3D12Core.dll (its own, or the probe's when rubiconvr_ns_probe.txt is on) and the Present hook
// (render/PresentHook.cpp), as HookTarget.h allows. The watcher is our own thread.
//
// The log (rubiconvr.log, "cam:" lines): once a second when the write is on, when the game writes its
// camera, when ours lands, when the game thread and GXRenderThread start the frame's GPU work, and how
// many frames had our camera in place when the render thread began (camwrite/CamTiming.h).

#include <d3d12.h>

#include "body/BodyPose.h"
#include "xr/AerTag.h"

namespace rv::camwrite {

inline constexpr const wchar_t* kTestFile = L"rubiconvr_cam_test.txt";
inline constexpr const wchar_t* kHeadFile = L"rubiconvr_cam_head.txt";

// From the loader's thread after xrscreen::Start (`vrScreen`: the Present hook is installed; in flat
// mode this installs it, for the frame timing).
void Start(bool vrScreen);
bool Enabled();
// Once the mod is closing (common/Exiting.h): returns when no camera write is still under way (a write takes
// microseconds; 20 ms at most). From the game's window procedure, before the game hears of the close.
void Settle();

// From the Present hook when the game's swap chain is made (its present queue).
void OnSwapchain(ID3D12CommandQueue* queue);
// From the Present hook, at each real Present (depth 1, not a test).
void OnPresent();
// From an ExecuteCommandLists hook (ours, or the probe's), before the call.
void OnExecuteCommandLists(ID3D12CommandQueue* queue);

// M2 P3 (rubiconvr_stereo.txt, camwrite/StereoConfig.h): alternate-eye rendering. The watcher writes
// each game frame's cameras for one eye (left, right, left, ...): the game camera, then the head and
// that eye's offset from the headset's poses, with a symmetric FOV covering both eyes' views
// (xr/EyeFrustum.h), and notes in a write log which eye and view each frame got (xr/AerTag.h).
// From the Present hook, right after OnPresent: the tag of the image being presented now (the record of
// the frame `lag` Presents back). Not stereo: a tag with no eye.
stereo::aer::Tag TagCurrentPresent();
// The tag of the Present `back` Presents before this one (native stereo: the previous cameras, for the
// replay's previous-frame matrices).
stereo::aer::Tag TagPresentBack(int back);
// What our camera held through frame `frame` (CameraCandidate::frame), as a tag; without an eye: no such record any more.
stereo::aer::Tag TagOfFrame(uint64_t frame);

// --- Room scale (roomscale/RoomScaleLive.h) ---: the runtime's recentre (XR_TYPE_EVENT_DATA_REFERENCE_SPACE_
// CHANGE_PENDING, from the XR thread). With `roomscale on` in the head file, the head's reference is taken again
// at the first pose at or after `changeTime` (XrTime; at most 1 s later): the view goes back to the AC's eyes,
// facing its front, and the room recentres with it. Without room scale: nothing (as before).
void RecentreHead(int64_t changeTime);

// Native stereo: the cameras the renderer may have drawn from, newest first: every value the game wrote into
// a camera slot (source 1 + slot) and every one we wrote (source 0), distinct, the last kCandidates. The game
// copies slot 3 to slot 1 and slot 1 to slot 0, so most values it "writes" are OURS, copied: those are not noted
// as the game's (docs/CAMERA-GUARD.md). run18: in
// the AC test the constants matched none of OUR cameras; which one they match is the question.
struct CameraCandidate {
    float world[16];   // CSCamera world rows R, U, F, P
    uint8_t source;    // 0: ours (the left eye); 1..4: the game's own value of slot 0..3
    uint8_t slots;     // the slots this very value was written into (ours) or seen in (the game's): bit = slot
    uint64_t frame;    // the frame it was written in (the Present count, as the write log's records)
};
inline constexpr size_t kCandidates = 24;
size_t CameraCandidates(CameraCandidate* out, size_t max);

// --- Face-look (render/FaceLook.h, docs/FACE-LOOK.md): what the face-look thread needs from the head
// camera. Lock-free, no game memory: safe from any thread. ---
// The head's reference pose (the pose that maps to the view's base yaw), the count of references taken so
// far (it changes at each recenter or head-file edit) and its yaw (facelook::RefYaw). False before the first.
bool HeadReference(stereo::Pose* out, uint32_t* generation, float* refYaw);
// The next head pose becomes the reference (face-look's `recenter`).
void RequestRecenter();
// The yaw (radians, the game's convention) the head camera last turned from, face-look's or its own facing.
bool LastFacingYaw(float* out);
// The head camera sits at the AC's eyes, in play: the AC eyes' gate is on (an anchor in a sortie, not the
// garage's FOV, the game camera near the AC), and the parts that work there may (with the director, docs/DIRECTOR.md:
// not on the wreck of an AC that is down).
bool AcEyesOn();
// The game has not written its camera for 150 ms while ours lies over it: its world stands still (a pause menu), also where no
// frame tells of it (run81: the pause menu counted as play, and B and X stayed traded there).
bool GameCameraQuiet();
// The head camera alone sits there: for what hides the AC's head from it, and for native stereo's watch over loads.
bool HeadAtEyes();
// How far ahead of the AC's head bone the head camera sits, along the view's base, AC metres (the head file's
// eye_forward; 0 without `anchor ac`): the VRIK body puts the hands' origin there too.
float AcEyeForward();
// The eye the player looks from, as the camera was last written at the AC's eyes: the VRIK body measures the hands
// from it (body/VrikFrame.h). Written once per game frame, before vrik::Kick; everything in it is of that one write.
struct DrawnEye {
    uint64_t frame = 0;    // the Present count
    int64_t qpc = 0;       // QueryPerformanceCounter at the write
    V3 centre;             // between the two eyes, in the world: the head's own movement is in it, the stereo offset is not
    V3 base;               // the same without the head's own movement (comfort/MotionLevel.h: what moves the view that is not the player)
    body::Xf at;           // the AC's matrix it was made on: the one the renderer draws this frame's body with
    float yaw = 0;         // the view base's yaw (LastFacingYaw's), radians
    stereo::Pose ref, head;  // the head's reference, and the head pose the camera was written from
    uint32_t refGen = 0;
    uint64_t headFrame = 0;
    int64_t displayTime = 0;  // XrTime (ns) that head pose is for: the hands seen beside it belong to the same time
};
// The newest one, from any thread (lock-free). False before the first.
bool LastDrawnEye(DrawnEye* out);
// AC metres of view for each metre of the player's (the stereo file's `scale`, else the head file's; 1 unless set):
// the aim dots go into the player's space by it.
float EyeScale();
// --- end Face-look ---

}  // namespace rv::camwrite
