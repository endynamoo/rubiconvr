#pragma once

// M3, the VRIK body (docs/VRIK-V1-BUILD.md; the research: docs/VRIK-BODIES.md): the AC's arms follow the
// player's motion controllers and its chest comes under the player's head, by writing the arm's bones into the AC's own pose (the hkaPose the
// AC eyes found: its local array and its model array), so the equipped arm parts and weapons move by
// themselves. Whether such a write shows on screen, and where in the frame it must land, is the open
// question; this module is built to answer it live:
//
// Behind rubiconvr_vrik.txt next to the game's exe (body/VrikPlan.h lists the words), re-read live; no file,
// or none of its three words: nothing at all.
//   probe        read-only: the arm chains, the pose's arrays, when the game writes them, once a second
//   test raise   one fixed pose on one arm bone each frame, at the chosen hook point, with held/reverted counts
//   arms on      two-bone IK for both arms toward the controllers, the chest turned under the head
//
// Every access goes through the game bridge (guarded reads; writes only into the pose's heap arrays, each
// re-found from the player by its path and re-checked just before the write: the player's vtable, the
// array's pointer and count). Nothing in the exe is hooked or changed. Writes only while the head camera
// sits at the AC's eyes in play (camwrite::AcEyesOn: not the garage, a menu, a scene); what was written is
// put back when the file's word goes, the gate closes or the layout changes. The log: "vrik:" lines in
// rubiconvr.log.

#include <cstdint>

#include "body/VrikSolution.h"

namespace rv::vrik {

// From the loader's thread after camwrite::Start: starts the module's thread (it only watches for the file).
void Start();

// The hook points. Each returns at once when the file asks for nothing.
// The camera write's watcher saw the game write its camera (the frame's CameraStep has run). Never blocks.
void Kick(uint64_t frame);
// The Present hook, before the game's Present, on the thread that presents.
void OnPresent();
// GXRenderThread's first ExecuteCommandLists of the frame (from the camera write's frame clock).
void OnRenderFirstList();

// The newest answer: every bone of the AC's skeleton in model space with the player's chest and arms in it,
// the pose it was solved from, the frame's number and which bones moved (body/VrikSolution.h). Any thread,
// lock-free, some 120 bytes a bone copied (no more than the skeleton has: 16 KB at 133 bones, 37 KB at 304). False when nothing is posed (the file's word, the gate, no hands) or the
// newest one is over half a second old. Solved once per game frame right after the camera write, whatever the
// file says about where it is written (`at none`: nowhere).
bool LatestSolution(Solution* out);

// True: the answer is solved and published as before, but nothing is written into the pose, whatever `at` says, and
// what was written is put back: the palettes' writer (render/Palette.h) puts it into the draw data instead, and two
// writers would fight. Any thread.
void HoldWrites(bool held);
// True: the arms in the picture are the palettes' (render/Palette.h), each of its own frame; the pose is written all the same, for
// what the game decides by it. Any thread.
void DrawnByPalettes(bool drawn);

}  // namespace rv::vrik
