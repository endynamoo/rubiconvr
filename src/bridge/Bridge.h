#pragma once

// The game bridge (docs/GAME-BRIDGE.md): the one module everything that touches armoredcore6.exe goes
// through. Data only, never code: reads and writes of the game's data (Memory.h), every address from one
// registry checked at start (Addresses.h), typed object views (Objects.h), and per-feature availability
// (Status.h). Hooks stay in system DLLs (render/HookTarget.h).
//
// Start reads the exe's headers, checks the build, resolves every address, logs one line each, and
// writes rubiconvr_bridge_status.txt next to the game. If something moved or is missing, the features
// that need it are off for the run, with one line saying why: never a crash.

#include <cstdint>

#include "bridge/Addresses.h"
#include "bridge/Memory.h"
#include "bridge/Status.h"

namespace rv::bridge {

// From the loader's thread, before any feature (loader/AsiMain.cpp). Safe to call more than once.
void Start();
bool Started();

// This run's resolved addresses (all missing before Start).
const AddressTable& Table();
// An address, 0 when it is missing.
inline uintptr_t Address(Addr a) { return Table().Get(a); }

// Memory.cpp: points Mem() at the real backend and the exe's layout.
void SetProcessImage(const ImageLayout& image);

}  // namespace rv::bridge
