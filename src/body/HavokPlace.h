#pragma once

// The AC's place from the game's physics world (docs/PLACE-HAVOK.md), one of three routes to the head
// camera's anchor (the others: the AC-eyes search, BodyPlace.h; the chase camera's own target). Read
// only, through the bridge's guarded memory; nothing in the exe is touched.
//
// [CSHavokMan] +0x78 -> the game's world wrapper +0x10 -> hknpWorld; its bodies (+0x38, 0xA0 each) and
// motions (+0x168, 0x80 each); the character proxies, reached from the world's signal slots by RTTI.
// The player's body is the moving body (or proxy) that the player's own objects point at (How::Owner),
// else the one that stays 5-40 m in front of the chase camera while it travels (How::Chase). The offsets
// and how they were read: body/HavokWorld.h.
//
// Only with rubiconvr_place_havok.txt next to the game's exe, switched live (Havok::Switch, from
// body/PlaceProbes.cpp's thread): a thread of ours looks four times a second and logs into
// rubiconvr_place_havok.log once a second, with one compact `havok place: 1s:` line in rubiconvr.log.
// While the file is away the thread reads nothing and publishes nothing. The camera write does not use it
// yet (the coordinator merges the route that wins the live test).

#include "body/HavokWorld.h"

namespace rv::acplace {

inline constexpr const wchar_t* kHavokProbeFile = L"rubiconvr_place_havok.txt";
inline constexpr const wchar_t* kHavokProbeLog = L"rubiconvr_place_havok.log";

class Havok {
public:
    // From the place probes' switch thread when the switch file appears (true) or goes (false). The first
    // `true` opens the log and starts our thread.
    static void Switch(bool on);

    // The newest place our thread published (a copy: no game memory, no lock). False until the player's
    // body is known, when the newest look is over 300 ms old, or while the probe is off.
    static bool Latest(HavokPlace* out);
    // The same, the position and the yaw only: `yawDeg` is the body's +Z yaw when it has one (Place::
    // hasYaw), else NaN (a character proxy is an upright capsule with no turn). False without a place.
    static bool Latest(V3* pos, float* yawDeg);

    // A fresh read of the chosen body now (a few guarded reads; any thread of ours, never the camera
    // watcher's): its id must still name it. False without a chosen body or when the read fails.
    static bool ReadNow(HavokPlace* out);
};

}  // namespace rv::acplace
