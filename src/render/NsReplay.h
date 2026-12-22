#pragma once

// Native stereo, steps 2 and 3 (docs/NATIVE-STEREO-RESEARCH.md 8g): both eyes from ONE game frame. The game
// draws its frame once, for the left eye (render/CamWrite.cpp writes the left eye's camera). At the frame's
// Present the same command lists run again on the present queue for the right eye:
//   1. the left eye's finished image is copied out (xr/GameEyeSource);
//   2. every resource is put back into the state the frame's lists expect at their start (the transitions
//      recorded as the game recorded them, nstereo/ReplayPlan.h);
//   3. (step 3, `eyes`) the queue waits while our worker thread rewrites, in the frame's constant buffers
//      (CPU-visible upload memory), every matrix built from the left eye's camera into the right eye's
//      (nstereo/EyePatch.h), then the queue goes on;
//   4. the lists run again: the right eye's image (and the monitor's picture);
//   5. (step 3) the queue waits while the worker puts the constants back;
//   6. the right image is copied out; the game's own fence signals held during the frame are released.
// Nothing in the game's exe is touched: hooks only in D3D12Core.dll (the probe's, render/NsProbe.cpp) and
// dxgi.dll; data writes only, into buffers the game made for the GPU.
//
// Switch: rubiconvr_native.txt next to the game (camwrite/StereoConfig.h): `replay` (step 2: the lists run
// twice, unchanged: the picture must be the same) or `eyes` (step 3). Read at start (it arms the probe's
// D3D12 hooks) and every 250 ms (the words change live). Without the file nothing here is installed.
// The log: "native:" lines, a summary every second.

#include <d3d12.h>

#include <cstdint>

namespace rv::nstereo {
struct RootLayout;  // nstereo/BoundPlaces.h
}

namespace rv::nsreplay {

// From the loader thread, before nsprobe::Start: reads the switch.
void Start();
bool Armed();

// From the probe, once the mirror recording's hooks are in (render/ListMirror.h): mirroring follows `replay`.
void OnMirrorInstalled();
// From the probe's D3D12 hooks (render/NsProbe.cpp). All return at once when not armed.
void SetSignalFn(void* originalSignal);
void OnEcl(ID3D12CommandQueue* queue, UINT n, ID3D12CommandList* const* lists);
// True: the signal is held (the hook must not call the original; it is issued after the replay).
bool HoldSignal(ID3D12CommandQueue* queue, ID3D12Fence* fence, UINT64 value);
// `inSubmit`: the call comes from inside ExecuteCommandLists (Direct3D holds its queue's lock): never block then.
void OnWait(ID3D12CommandQueue* queue, ID3D12Fence* fence, bool inSubmit);
// The CPU reads a fence's progress (GetCompletedValue) or asks for an event (SetEventOnCompletion).
void OnFencePoll(ID3D12Fence* fence, bool event);
// What GetCompletedValue answered: a game that reads on for a signal we hold gets it here (nstereo/StallWatch.h), on
// its own thread, except from inside a submit or the Present (then the worker lets it go).
void OnFenceRead(ID3D12Fence* fence, UINT64 value, bool inSubmit);
void OnReset(void* list);
void OnBarrier(void* list, UINT n, const D3D12_RESOURCE_BARRIER* barriers);
void OnRootCbv(void* list, D3D12_GPU_VIRTUAL_ADDRESS va);
void OnCbv(const D3D12_CONSTANT_BUFFER_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE slot);
// Descriptor heaps and copies (the tables' CBVs are resolved through them at Present).
void OnHeap(ID3D12DescriptorHeap* heap);
void OnCopyDescriptor(UINT n, D3D12_CPU_DESCRIPTOR_HANDLE dst, D3D12_CPU_DESCRIPTOR_HANDLE src);
// A root signature the game made and the bytes it was made from: which descriptors of its tables are constant
// buffers (render/RootSignatures.h), so a table is read at its own size.
void OnRootSignature(ID3D12RootSignature* signature, const void* blob, size_t bytes);
// Its tables, by the signature's pointer (never freed). nullptr: not seen, or its bytes could not be read.
const nstereo::RootLayout* RootLayoutOf(uint64_t signature);

// From the Present hook, before the game's Present (after camwrite::OnPresent). True when it handled the
// eye images this frame (`eyes`): the alternating-eye capture must not run.
bool OnPresent(ID3D12Resource* backbuffer, ID3D12CommandQueue* queue);
// The camera guard (nstereo/CamGuard.h), the Present thread, after OnPresent: the game frame this Present's
// scan will judge (0: none: no job was queued). An image copied at this Present for the headset carries it, and
// is never shown once the scan finds the frame was drawn with the game's own camera (the copy is queued behind
// the scan's own signal, so the verdict is always there first).
uint64_t GuardFrame();
// ResizeBuffers: waits for our work on the queue (at most `ms`).
bool Drain(unsigned ms);

// For the head's draws (render/DrawHide.cpp), from the threads that record the game's lists:
// the back buffer's size (the main view's), 0 before the first Present seen here;
void ScreenSize(uint32_t* width, uint32_t* height);
// and the CBV in descriptor `index` of the table at GPU handle `table` (through the heaps and the slots recorded
// above). False: not a known heap, or no CBV was made or copied there.
bool TableCbv(uint64_t table, unsigned index, uint64_t* va, uint32_t* size);

}  // namespace rv::nsreplay
