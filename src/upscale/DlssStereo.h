#pragma once

// DLSS in the stereo path (docs/DLSS.md): what upscale/StereoUpscale.cpp calls for the word `dlss`. It finds NVIDIA's file,
// keeps the one Runtime and the two features of upscale/DlssEyes.h, and makes the features on a command list of its own.
// Without RUBICONVR_DLSS everything here is a "no": `dlss` in the switch file is then `spatial`, and one line says why.

#include <cstdint>
#include <string>

#include "upscale/StereoUpscaleMath.h"
#include "upscale/UpscaleMath.h"

struct ID3D12CommandQueue;
struct ID3D12Device;

namespace rv::upscale {
struct EyeInputs;
}

namespace rv::upscale::dlss::path {

inline constexpr const wchar_t* kDlssDllName = L"nvngx_dlss.dll";
// The DLSS SDK v310.9.16's (tools/fetch_dlss_sdk.ps1).
inline constexpr const char* kDlssSha256 = "d00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e";

#ifdef RUBICONVR_DLSS

// The mod's thread, at the start and only with `dlss` in the file: is NVIDIA's DLL beside the mod, and signed by NVIDIA?
// Slow (it reads all of it). Without this call DLSS stays off until the game is started again.
void Find();
// The rest on the XR thread. Begin starts NGX on the headset's device, if Find found the file.
void Begin(ID3D12Device* device, ID3D12CommandQueue* queue);
// The GPU idle: the features go, and NGX.
void End();
bool Available();
std::string Why();  // not available: the reason
// Make the two features unless they are as wanted already (Fits). Make needs the GPU idle, and runs a small command list
// of its own on the queue, ahead of the next Dispatch's. False: logged, none made.
bool Fits(Size out, Size render, const InputShape& shape, DlssMode mode, uint32_t preset);
bool Make(Size out, Size render, const InputShape& shape, DlssMode mode, uint32_t preset);
// Eyes::Dispatch and Eyes::Show.
uint32_t Dispatch(int eye, const EyeInputs& in);
bool Show(int eye);
std::string Refusal(int eye);  // the last failed Dispatch, in words
std::string Stats();           // for the per-second line

#else

inline void Find() {}
inline void Begin(ID3D12Device*, ID3D12CommandQueue*) {}
inline void End() {}
inline bool Available() { return false; }
inline std::string Why() { return "this build of the mod is without DLSS"; }
inline bool Fits(Size, Size, const InputShape&, DlssMode, uint32_t) { return false; }
inline bool Make(Size, Size, const InputShape&, DlssMode, uint32_t) { return false; }
inline uint32_t Dispatch(int, const EyeInputs&) { return 0xBAD00007u; }
inline bool Show(int) { return false; }
inline std::string Refusal(int) { return {}; }
inline std::string Stats() { return {}; }

#endif

}  // namespace rv::upscale::dlss::path
