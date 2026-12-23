#pragma once

// M2 step P3: the game's own images as the projection layer's eye source (EyeSource.h), for alternate-eye
// rendering (xr/AerTag.h; docs/NATIVE-STEREO-RESEARCH.md section 7). Armed by rubiconvr_stereo.txt.
// - The Present thread (render/PresentHook.cpp): each Present's back buffer is copied, on the game's
//   present queue, into a ring of the mod's own textures FOR THE EYE ITS TAG NAMES (the camera write's
//   record, render/CamWrite.h TagCurrentPresent), with the view it was drawn with. An image whose tag is
//   not usable (no write, two eyes in a frame, the game's camera) goes to no eye and is counted. The
//   game's thread never waits: with no free slot that image is skipped (counted).
// - The XR thread: the newest finished image of each eye makes the pair (from two different game frames);
//   each eye is submitted with ITS image's view, so the compositor reprojects each from where it was drawn.
// - Once a second (XR thread): presents, images per eye, dropped by reason, mismatches, image age from
//   Present to the headset, pairs and their skew.
// The ring and its fences follow render/FrameCopy (M1), one ring per eye (render/FrameRing.h).

#include <d3d12.h>

#include <memory>

#include "xr/AerTag.h"
#include "xr/EyeSource.h"
#include "xr/PairHold.h"

namespace rv::stereo::gameeyes {

// The XR thread: copies are made while the stereo layer's session has this source.
void SetWanted(bool on);
bool Wanted();
// The XR queue's fence (the slots' reads are tracked on it); nullptr when the session ends.
void SetReadFence(ID3D12Fence* fence);

// The Present thread, before the game's Present, with the Present's tag. `depth`: the scene's depth target this eye was drawn
// with and the state the frame's own lists left its depth in (docs/EYE-TEMPORAL.md); copied beside the image. One that is not
// the image's size or not a known depth format is left alone (logged once).
struct DepthSource {
    ID3D12Resource* resource = nullptr;
    uint32_t state = 0;  // D3D12_RESOURCE_STATES of subresource 0
};
void Submit(ID3D12Resource* backbuffer, ID3D12CommandQueue* queue, const aer::Tag& tag, const DepthSource& depth = {});
// Native stereo (render/NsReplay.h): both eyes' images come from the same Present; a pair is only ever made of
// two images of the same game frame (off: the newest of each eye, alternate-eye rendering).
void SetSameFramePairs(bool on);
// The camera guard (nstereo/CamGuard.h, from native stereo's worker before the frame's right eye can finish): game
// frame `frame` was drawn with the game's own camera, not ours: its pair is never shown (the pair before it stays
// up, and the runtime reprojects it for that frame).
void Withhold(uint64_t frame);
// The same moment: `frame` was drawn from another camera of ours than the one its tag names: shown with that one's poses.
void Relabel(uint64_t frame, const aer::Tag& drawnFrom);
// One Present later, for whoever shows the picture elsewhere (spectator/Spectator.h): whether the headset may show game frame tag->frame; its
// tag gets the poses the headset's pair has.
bool MayShow(aer::Tag* tag);
// The game draws no scene now (its pause menu; nstereo/CamGuard.h StillScene): noted at each such frame. SceneStill():
// noted within the last quarter second, or the director says everything stays as it is (docs/DIRECTOR.md, its Menu).
// SceneStillNoted(): the note alone, one of the director's signs.
void NoteSceneStill();
bool SceneStill();
bool SceneStillNoted();
// The Present thread, each Present with native stereo: whether the frame was drawn from our camera (in play), drawn or
// not for the right eye. CameraLostMs(): since the first frame without; 0: the newest frame has it. False: never had.
void NoteCamera(bool ours);
bool CameraLostMs(uint64_t* ms);
// How long the last pair stays up in play without a new one (xr/PairHold.h; `pairhold` in rubiconvr_native.txt).
void SetPlayHoldMs(uint32_t ms);
uint32_t PlayHoldMs();
// ResizeBuffers: waits (at most `ms`) for the copies queued on the game's queue.
bool Drain(unsigned ms);

std::unique_ptr<EyeSource> MakeSource();

}  // namespace rv::stereo::gameeyes
