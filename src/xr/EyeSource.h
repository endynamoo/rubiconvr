#pragma once

// Where the projection layer's eye images come from (native stereo's headset side). The XR thread
// asks a source, every headset frame: "the left and right images for frame N, rendered with views
// (pose + FOV) V_L and V_R, at W x H". The source answers with the newest complete pair it has;
// each image carries the frame id and the view it was ACTUALLY rendered with, which is what the
// layer submits (StereoKeying.h). Sources: the test pattern (StereoTestSource.h, the switch
// rubiconvr_stereo_test.txt) and, since M2 P3, the game's own images by alternate-eye rendering
// (GameEyeSource.h, rubiconvr_stereo.txt: its pairs join two game frames, one per eye). The game's
// second camera (M2, NATIVE-STEREO-RESEARCH.md P5) will be another implementation: Request hands the views to the game's camera (StereoPose.h is the
// same data, readable from any thread) and NewestPair returns the game's two renders, copied out
// at its Present as render/FrameCopy does for M1.
//
// No Windows headers here: the D3D12 types are only named.

#include <cstdint>

#include "xr/StereoMath.h"

struct ID3D12Device;
struct ID3D12GraphicsCommandList;
struct ID3D12Resource;

namespace rv::stereo {

struct EyeFrameRequest {
    uint64_t frameId = 0;      // the headset frame (1, 2, ...): the id the pair must carry back
    int64_t displayTime = 0;   // XrTime (ns) the views are predicted for
    EyeView eye[2];            // 0 left, 1 right, in LOCAL
    uint32_t width = 0, height = 0;  // the per-eye size (the swapchains')
    int64_t format = 0;        // DXGI_FORMAT the images should be in (the game image's family)
};

// The XR thread's GPU side for a source that draws there (the test pattern): its device and the
// command list being recorded for this headset frame, executed on the XR queue before the copy.
struct GpuContext {
    ID3D12Device* device = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
};

struct EyeImage {
    uint64_t frameId = 0;
    uint64_t gameFrame = 0;           // the game's frame it is (its tag's; 0: not known)
    EyeView view;                     // the view it was rendered with (submitted with it)
    ID3D12Resource* texture = nullptr;  // in D3D12_RESOURCE_STATE_COMMON, finished before the XR queue reads it
    uint32_t width = 0, height = 0;
    int64_t format = 0;
    int slot = -1;                    // the source's own index
    uint64_t headFrame = 0;           // the headset frame whose pose it was drawn with (0: not known)
    // Native stereo: the game camera this eye's image was drawn from (CSCamera's rows: right, up, forward, position,
    // in the game's world, so the mech's turning and travel are in it), from the frame's own tag.
    bool haveCamera = false;
    float camera[16] = {};
    // Each eye's temporal inputs, only while they are wanted (xr/EyeInputsLive.h): the scene's depth as this eye was drawn
    // (R32_TYPELESS, the image's own size, in COMMON; nullptr: none), and the AC's own matrix in the camera's row order.
    ID3D12Resource* depth = nullptr;
    bool haveBody = false;
    float body[16] = {};
};

class EyeSource {
public:
    virtual ~EyeSource() = default;
    virtual const char* Name() const = 0;
    // Each headset frame, on the XR thread, after xrBeginFrame.
    virtual void Request(const EyeFrameRequest& request, const GpuContext& gpu) = 0;
    // The newest pair (both eyes of one frame id) newer than `shownFrameId`; false: none (the layer
    // shows the last pair again, with that pair's own views).
    virtual bool NewestPair(uint64_t shownFrameId, EyeImage out[2]) = 0;
    // The XR queue's fence value after it read the pair (the source may reuse the images after it).
    virtual void DoneReading(const EyeImage pair[2], uint64_t xrFenceValue) = 0;
    // The session ends (the XR queue is idle): GPU objects go.
    virtual void Release() = 0;
    // The player recentred the headset (LOCAL moved): anything placed in front of them goes there again.
    virtual void Recentre() {}
    // A source fed by the game (M2 P3, GameEyeSource.h): with no new pair for this long, the layer is
    // dropped and M1's flat screen shows (menus and loading, where the camera is not written); 0: never.
    virtual uint32_t StaleAfterMs() const { return 0; }
};

}  // namespace rv::stereo
