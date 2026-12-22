#pragma once

// The AC-place probes, switched live, and the facing comparison (docs/AC-PLACE-CAMRIG.md,
// docs/PLACE-HAVOK.md, docs/AC-EYES.md). One thread of ours checks twice a second whether
// rubiconvr_place_camrig.txt and rubiconvr_place_havok.txt are next to the game's exe and turns each probe
// on or off (CamRig::Switch, Havok::Switch): both can be tried in one game session, without a rebuild or a
// restart. Without the files nothing of the game's is read.
//
// While either probe is on, the same thread logs one `facing:` line a second into rubiconvr.log: the AC's
// yaw by the camera rig (the physics module's quaternion), by Havok's body (the body at PlayerIns +0x5F0)
// and by the AC eyes (the facing the head camera uses), with the chase camera's (the right stick's) and the
// drawn camera's yaws, the heading the AC travels in, and how well each yaw has followed that heading since
// the probes came on (boosting forward, the heading is the facing): one live run says which yaw is the AC's.
// It reads only what the probes and the AC eyes published (copies, no lock, no game memory), never on the
// camera watcher's path. The pure parts: body/PlaceMath.h (place_math_selftest).

namespace rv::acplace {

// From the loader's thread after bridge::Start. Never blocks.
void StartProbes();

}  // namespace rv::acplace
