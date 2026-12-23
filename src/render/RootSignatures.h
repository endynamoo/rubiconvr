#pragma once

// A root signature's descriptor tables, read from the bytes the game makes it from (ID3D12Device::
// CreateRootSignature), with the runtime's own deserializer: which descriptors of each table are constant
// buffers (nstereo/BoundPlaces.h). Tests: tests/bound_places_selftest.cpp.

#include <cstddef>

#include "nstereo/BoundPlaces.h"

namespace rv::rootsig {

// False: the bytes could not be read (the caller treats the signature as unknown).
bool Read(const void* blob, size_t bytes, nstereo::RootLayout* out);

}  // namespace rv::rootsig
