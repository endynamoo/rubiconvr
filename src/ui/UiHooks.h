#pragma once

// The VR UI split's own D3D12 hooks (docs/VR-UI.md 5), for when the native-stereo probe's are not there:
// D3D12CreateDevice (d3d12.dll), Device::CreateRenderTargetView, List::OMSetRenderTargets and
// List::ClearRenderTargetView (D3D12Core.dll), inline, guarded as the probe's (render/HookTarget.h: never the
// game's exe). Each detour calls ui/UiSplit.h's entry point and nothing else.
//
// With rubiconvr_ns_probe.txt (or native stereo, which arms the probe) these hooks are NOT installed: the same
// methods are already the probe's and the list mirror's, and the merge calls ui/UiSplit.h from their detours
// (before the mirror records, so the right eye's replay gets the redirect too).

#include <d3d12.h>

namespace rv::uihooks {

// From the loader's thread after uisplit::Configure and nsprobe::Start: with the switch on (watch or on) and the
// probe off, hooks D3D12CreateDevice (the launcher starts the game suspended, so before its device is made).
void Start();
bool Installed();

// From the Present hook when the game's swap chain is made: hooks the device's and lists' methods late if
// D3D12CreateDevice was missed (render targets made before that are not known: the UI target may be missed
// until the game makes it again).
void OnSwapchain(ID3D12Device* device);

}  // namespace rv::uihooks
