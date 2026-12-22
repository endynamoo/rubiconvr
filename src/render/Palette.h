#pragma once

// M3, the AC's bones as DRAWN (docs/BONE-PALETTE.md): the AC parts' bone palettes found in the frame's upload
// memory, and the arms' (or the head's) entries rewritten there just before the game's lists that use them are
// submitted. At that moment the game has finished writing the palette and the GPU has not read it, so there is no
// race with the game's animation, and every pass of the frame, both eyes and the shadows read the same bones.
//
// Behind rubiconvr_palette.txt next to the game's exe (body/PaletteMath.h ParseConfig lists the words): it must be
// there when the game starts (it arms the descriptor hooks); its words are re-read live. Without it nothing here is
// installed. Needs native stereo's hooks (rubiconvr_native.txt). Nothing is looked at or written unless the head
// camera sits at the AC's eyes in play (camwrite::AcEyesOn).
//
// Nothing in the exe is hooked, called or changed: the detours are the list mirror's and the probe's in
// D3D12Core.dll, the pose is read through the bridge, and the writes go into buffers the game made for the GPU.
// The log: "palette:" lines in rubiconvr.log.

#include <d3d12.h>

#include <cstdint>

#include "body/VrikSolution.h"

namespace rv::palette {

inline constexpr const wchar_t* kFile = L"rubiconvr_palette.txt";

// From the loader's thread, before nsprobe::Start (the device's hooks ask Armed()).
void Start();
bool Armed();

// Where `arms` gets its answer from: vrik::LatestSolution (any thread, lock-free). nullptr (the default): only `arms
// test` moves anything. And what is told while the VRIK body must not write the AC's pose itself (vrik::HoldWrites): only with
// the word `hold`. Without that write the game leaves out of the picture what its own arms have out of view (run72).
void SetArmSource(bool (*latest)(vrik::Solution*));
void SetPoseHold(void (*hold)(bool));
// Told whenever it changes: the arms of the picture are the ones written here (true), or what stands in the pose (false).
void SetDrawnHere(void (*drawn)(bool));

// The camera write's watcher saw the game write its camera (`frame`: the present count, the same vrik::Kick gets):
// the pose is watched for the next milliseconds on a thread of ours, until the game has finished it. Never blocks.
void Kick(uint64_t frame);
// From the Present hook, at each real Present, before native stereo's.
void OnPresent();
// How the palettes of the frame that ends went, as the flicker meter's notes (flicker/FrameNotes.h). Once per Present, from
// that thread, before anything of the next frame is submitted.
uint32_t TakeFrameNotes();
// From the probe's ExecuteCommandLists detour, before the call: the write.
void OnEcl(unsigned n, ID3D12CommandList* const* lists);

// From the probe's device detours: which buffer each descriptor names.
void OnHeap(ID3D12DescriptorHeap* heap, const D3D12_DESCRIPTOR_HEAP_DESC& desc, unsigned increment);
void OnCbv(const D3D12_CONSTANT_BUFFER_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE slot);
void OnSrv(ID3D12Resource* resource, const D3D12_SHADER_RESOURCE_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE slot);
void OnUav(ID3D12Resource* resource, const D3D12_UNORDERED_ACCESS_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE slot);
void OnCopyDescriptor(unsigned n, D3D12_CPU_DESCRIPTOR_HANDLE dst, D3D12_CPU_DESCRIPTOR_HANDLE src);

// The self-tests: every step of the module's own threads comes up to `most` milliseconds late (0: off).
void SetTestDelay(int most);

}  // namespace rv::palette
