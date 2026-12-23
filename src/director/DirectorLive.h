#pragma once
// The director at work (Director.h has the states and the table, docs/DIRECTOR.md the whole): what the rest of the mod
// asks and tells. Any thread, no lock, no waiting. Without rubiconvr_director.txt, or with `watch` in it, everything here
// answers as if there were no director: Allows() and Keeps() say nothing against, Theater() and Paused() say no.
#include <cstdint>

#include "camwrite/CamMath.h"
#include "director/CameraWord.h"
#include "director/Director.h"

namespace rv::director {

void Start();  // from the loader's thread, after the bridge

bool On();        // it decides
bool Listening(); // it decides or watches: the camera write tells it what it saw

// May this part work now (Held counts)? While the director's own thread is late by more than a second: no.
bool Allows(Part p);
// Not thrown away: a part that is let go for a scene, and is as it was after it.
bool Keeps(Part p);
bool Paused();       // everything stays as it is: the pause menu, or what may be one
bool Theater();      // the flat screen, at once: no old pair of the eyes'
uint32_t Theaters(); // how often it came up: the screen is placed in front of the head each time

// The camera write (render/CamWrite.cpp), after its own writes, in each pass that saw the game write a camera: what each slot
// got from the game, ours in slot 3 (CameraWord.h; the rig's matrix is read here), and the game's own field of view. A few
// guarded reads.
void NoteCameras(Cameras c, float fovY);
void NoteOurs(bool ours);  // slot 3 holds ours, or no longer: every pass, one store when it changes

}  // namespace rv::director
