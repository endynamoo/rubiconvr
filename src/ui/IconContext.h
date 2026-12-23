#pragma once

// Whose meaning the game's button pictures have now (docs/BUTTON-ICONS.md). The buttons themselves are play's only while the AC can be moved
// (xr/XrInput.h ButtonsInPlay). A picture is for what is WRITTEN beside it, and the window of a training or of a mission's first minutes stops
// the game to say "X: Quick Boost": that is play's X. Its only button of a menu's is Menu, the same either way.
//
// The game's own word for that window: its little clip counts as the full-screen movie (bridge/SceneObjects.h) while no scene plays and the
// player's AC is there (run83 21:02:54.7, run81 20:17:19.7). The movies before the title have no AC, a mission's have a scene, the pause
// menu has no movie. Reads only.

#include "bridge/Bridge.h"
#include "bridge/Objects.h"
#include "bridge/SceneObjects.h"

namespace rv::xrinput {
bool ButtonsInPlay();  // xr/XrInput.h, which wants OpenXR's headers
}

namespace rv::icons {

inline bool MessageOverPlay(bridge::Memory& m, const bridge::AddressTable& t) {
    const bridge::SceneWord w = bridge::ReadScenes(m, t);
    return w.movie == 1 && w.scene == 0 && bridge::Player::Find(m, t).Address() != 0;
}

inline bool PicturesInPlay() { return xrinput::ButtonsInPlay() || MessageOverPlay(bridge::Mem(), bridge::Table()); }

}  // namespace rv::icons
