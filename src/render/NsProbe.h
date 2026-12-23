#pragma once

// M2 step P1, the first native-stereo probe (docs/NATIVE-STEREO-RESEARCH.md, "What the first probe
// build should log"). Read-only toward the game: it hooks D3D12 methods inline in the system's
// runtime (d3d12.dll: D3D12CreateDevice; D3D12Core.dll: the device's, queue's and command list's
// methods), never anything in armoredcore6.exe (render/HookTarget.h), and reads the camera objects
// as data, guarded. It writes nothing into the game.
//
// Armed only by rubiconvr_ns_probe.txt next to the game's exe (read once at start); without it
// nothing is hooked and every entry point returns at once. When on:
// - a burst of 3 frames (Present to Present) is recorded 20 s after the game's first frame, and
//   again whenever rubiconvr_ns_burst.txt appears next to the exe (the probe deletes it);
// - each burst goes to rubiconvr_ns_probe.log (queues, command lists, passes, the main pass's
//   constant buffers scanned for matrices, the cameras, TAA jitter), one line to rubiconvr.log;
// - rubiconvr.log gets the cameras once a second and a summary every 10 s;
// - native stereo step 1 (docs/NATIVE-STEREO-RESEARCH.md 8b): after each burst, a VIEW-CONSTANT SEARCH:
//   the main camera read at each Present and the game's CBVs noted for 30 frames, then every CPU-visible
//   buffer scanned for the camera's position, view translation and axes (probe/ViewConstScan.h). One line
//   "ns: view constants N: FOUND ... / NOT FOUND ..." in rubiconvr.log, the details in the probe log.

#include <d3d12.h>

#include <cstddef>
#include <cstdint>

namespace rv::nsprobe {

inline constexpr const wchar_t* kSwitchFile = L"rubiconvr_ns_probe.txt";
inline constexpr const wchar_t* kBurstFile = L"rubiconvr_ns_burst.txt";
inline constexpr const wchar_t* kProbeLogFile = L"rubiconvr_ns_probe.log";

// From the loader's thread, before xrscreen::Start (the launcher loads the mod into the game
// started suspended, so D3D12CreateDevice is hooked before the game makes its device). Reads the
// switch; when on, hooks D3D12CreateDevice and starts the probe's own thread. In flat mode
// (rubiconvr_flat.txt) it installs the Present hook itself (it needs the frames).
void Start();
bool Enabled();

// From the Present hook (render/PresentHook.cpp) when the game's swap chain is made: its device and
// queue. If the device was made before our hook, the device's methods are hooked here (late).
void OnSwapchain(ID3D12Device* device, ID3D12CommandQueue* queue);

// From the Present hook, at each real Present (depth 1, not a test): steps the burst clock.
void OnPresent();

// Native stereo (render/NsReplay.cpp): a GPU virtual address in a CPU-visible buffer the game made -> the
// probe's own mapping of it (readable and writable) and the bytes left in that buffer. False: not one.
bool UploadCpu(uint64_t va, uint8_t** cpu, size_t* avail);
// A render-target or depth descriptor's resource size (the probe's view map). False: not known.
bool TargetSize(uint64_t handle, uint32_t* width, uint32_t* height);
// The same with its format (a DXGI_FORMAT).
bool TargetKind(uint64_t handle, uint32_t* width, uint32_t* height, int* format);
// The same descriptor's resource, as a number to compare. It may be long gone: only NsReplay.cpp's OnPresent takes it as
// a pointer, for a target this frame's own lists just drew with. 0: not known.
uint64_t TargetId(uint64_t handle);
// Both at once.
struct TargetLook {
    uint32_t width = 0, height = 0;
    uint64_t id = 0;
    int format = 0;  // the view's, a DXGI_FORMAT
};
bool LookAtTarget(uint64_t handle, TargetLook* out);
// Every CPU-visible buffer the game made: (GPU virtual address, size), up to `max`.
size_t UploadList(uint64_t* vas, uint64_t* sizes, size_t max);

}  // namespace rv::nsprobe
