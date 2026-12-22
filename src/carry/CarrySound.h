#pragma once
// The holsters' sounds and vibrations (docs/HOLSTERS.md "Sound and feel"): a source of the mod's player
// (sound/Player.h). Off without its switch file, re-read once a second:
//   rubiconvr_holsters.txt   sound on|off, volume 0..2 (1), volume_near, volume_stow, volume_draw, volume_refused 0..2
//                            (1), haptics 0..2 (1). The file's other words are the other parts'.

namespace rv::carrysound {

// Once, at the mod's start. It asks carry::Latest (carry/Carry.h) for the newest Carry, on the player's thread, a
// hundred times a second: nothing is called from the game's threads.
void Start();

}  // namespace rv::carrysound
