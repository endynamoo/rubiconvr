#pragma once

// What the game's UI draws with, brought home in one run (docs/BUTTON-ICONS.md, "The probe run"): read only, with the word `probe` in
// rubiconvr_icons.txt as the game starts. One frame in eight is looked at: which textures the draws into the UI's target name, through the
// tables they bind. Each texture is read back once and gets its number.
//
// With `dump` as well, into `folder` (only on this PC; git ignores what it holds, and it never goes into the repository):
//   textures.csv, tex_<id>_<w>x<h>_<format>.dds   each texture once, as it lies in the graphics card's memory
//   shots.csv, shot_<n>_back.bmp, shot_<n>_hud.bmp the screen whenever what the UI draws with changes, and each time the file is saved
//   shot_<n>_draws.csv, shot_<n>.bin               that frame's UI draws in their order: pipeline, textures, tables, and the bytes of their
//                                                  vertices, indices and constants, from which their place on the screen is worked out
// tools/icon_sheet.py turns them into pictures and into the lines of the table.

#include <d3d12.h>

#include <atomic>
#include <cstdint>
#include <string>

namespace rv::iconprobe {

inline std::atomic<bool> g_on{false};
inline bool On() { return g_on.load(std::memory_order_relaxed); }

// From icons::Start, before the device's hooks: `dir` the game's folder.
void Start(const std::wstring& dir);
void OnFileSaved();  // one screen more

// ---- The hooks (any thread; without the probe one load each) ----
void HeapMade(ID3D12DescriptorHeap* heap, const D3D12_DESCRIPTOR_HEAP_DESC& desc, unsigned increment);
void SrvMade(ID3D12Resource* resource, const D3D12_SHADER_RESOURCE_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE slot);
void CbvMade(const D3D12_CONSTANT_BUFFER_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE slot);
void Copied(unsigned n, D3D12_CPU_DESCRIPTOR_HANDLE dst, D3D12_CPU_DESCRIPTOR_HANDLE src);
void RootSignatureMade(ID3D12RootSignature* rs, const void* blob, size_t bytes);
void ResourceMade(ID3D12Resource* r, uint32_t state);
void Barriers(UINT n, const D3D12_RESOURCE_BARRIER* b);
void TextureWritten(void* texture);
void Present(ID3D12Resource* backbuffer, ID3D12CommandQueue* queue);

inline void OnHeap(ID3D12DescriptorHeap* heap, const D3D12_DESCRIPTOR_HEAP_DESC& desc, unsigned increment) { if (On()) HeapMade(heap, desc, increment); }
inline void OnSrv(ID3D12Resource* r, const D3D12_SHADER_RESOURCE_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE slot) { if (On()) SrvMade(r, desc, slot); }
inline void OnCbv(const D3D12_CONSTANT_BUFFER_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE slot) { if (On()) CbvMade(desc, slot); }
inline void OnCopyDescriptor(unsigned n, D3D12_CPU_DESCRIPTOR_HANDLE dst, D3D12_CPU_DESCRIPTOR_HANDLE src) { if (On()) Copied(n, dst, src); }
inline void OnRootSignature(ID3D12RootSignature* rs, const void* blob, size_t bytes) { if (On()) RootSignatureMade(rs, blob, bytes); }
inline void OnResource(ID3D12Resource* r, uint32_t state) { if (On()) ResourceMade(r, state); }
inline void OnBarriers(UINT n, const D3D12_RESOURCE_BARRIER* b) { if (On()) Barriers(n, b); }
inline void OnTextureWritten(void* texture) { if (On()) TextureWritten(texture); }
inline void OnPresent(ID3D12Resource* backbuffer, ID3D12CommandQueue* queue) { if (On()) Present(backbuffer, queue); }

}  // namespace rv::iconprobe
