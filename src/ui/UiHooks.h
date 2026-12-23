#pragma once

// The VR UI split's D3D12 hooks (docs/VR-UI.md 5): who calls ui/UiSplit.h's entry points (OnCreateRtv,
// RedirectTargets, OnClearRtv, OnDraw), by ui/UiPass.h PlanHooks. They must run in the OUTERMOST detours of
// List::OMSetRenderTargets and List::ClearRenderTargetView, so the other hooks see the targets the split chose:
// - native stereo (rubiconvr_native.txt): the list mirror's detours call them (render/ListMirror.h
//   SetTargetHooks) BEFORE the mirror records, so the game's list and its mirror get the same redirected binds and
//   the right eye's replay never draws the HUD into the game's UI target; Device::CreateRenderTargetView is the
//   probe's detour (render/NsProbe.cpp HkCreateRtv). Nothing is hooked here.
// - the probe alone (rubiconvr_ns_probe.txt): our own four list hooks, installed after the probe's (outermost);
//   the RTVs from the probe's detour.
// - neither: our own hooks of all five, plus D3D12CreateDevice (d3d12.dll).
// Inline, in D3D12Core.dll only, guarded as the probe's (render/HookTarget.h: never the game's exe). Each detour
// calls ui/UiSplit.h's entry point and nothing else.

#include <d3d12.h>

namespace rv::uihooks {

// From the loader's thread after uisplit::Configure, nsreplay::Start and nsprobe::Start: with the switch on (watch
// or on), plans the hooks (above): native stereo registers the split with the list mirror; otherwise hooks
// D3D12CreateDevice (over the probe's, if it is on), whose detour hooks the device's and lists' methods.
void Start();
// The split's hooks are in (native stereo: the mirror hooked both list methods).
bool Installed();

// From the Present hook when the game's swap chain is made (after nsprobe::OnSwapchain): hooks the device's and
// lists' methods late if D3D12CreateDevice was missed (render targets made before that are not known: the UI target
// may be missed until the game makes it again); with native stereo, logs once whether the mirror's hooks are in.
void OnSwapchain(ID3D12Device* device);

}  // namespace rv::uihooks
