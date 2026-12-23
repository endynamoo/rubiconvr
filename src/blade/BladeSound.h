#pragma once
// The energy blade's sounds and vibrations (docs/BLADE.md "Sound and feel"): a source of the mod's player
// (sound/Player.h). Off without its switch file, re-read once a second:
//   rubiconvr_blade.txt   sound on|off, volume 0..2 (1), volume_hum, volume_swing, volume_hit, volume_power 0..2 (1; the
//                         last one: on, off, no energy), haptics 0..2 (1). The file's other words are the other parts'.
#include <cstdint>

#include "blade/BladeTypes.h"

namespace rv::blade {
enum class Event : uint8_t;  // BladeFlow.h
}

namespace rv::bladesound {

// Once, at the mod's start. It asks blade::Latest (blade/Blade.h) for the newest Blade, on the player's thread, a
// hundred times a second.
void Start();

// For blade/Blade.h's Parts::event: any thread, one atomic add. Only NoPower matters here (the dry click: a Blade does
// not show a second refusal); the rest is in the Blade itself. Without it: a click only at the first refusal.
void Tell(blade::Event e, const blade::Blade& b);

}  // namespace rv::bladesound
