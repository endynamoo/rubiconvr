#pragma once

// The two calls of upscale/DlssNgx.cpp that carry our parameters into NVIDIA's helpers, apart, so that
// tests/dlss_ngx_selftest.cpp can read what was written (docs/DLSS.md). Only in a build with RUBICONVR_DLSS=ON.

#include "upscale/DlssApi.h"

struct NVSDK_NGX_Parameter;

namespace rv::upscale::dlss::ngx {

uint32_t Create(NVSDK_NGX_Parameter* params, ID3D12GraphicsCommandList* list, const Feature& feature, void** handle);
uint32_t Evaluate(NVSDK_NGX_Parameter* params, ID3D12GraphicsCommandList* list, void* handle, const Frame& frame);

}  // namespace rv::upscale::dlss::ngx
