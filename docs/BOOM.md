# The explosion of a dying enemy

The owner, 2026-12-25: "right now there is an explosion and it looks nice but if we had pieces fly off the enemies that are their own mesh it would look even better", and to a
viewer: "more dramatic explosions". The pieces are [WRECK.md](WRECK.md)'s. This is what is around them: our own fire, smoke, dust and splinters in both eyes. The game's own explosion stays as it is.

**Status: built and self-tested; not seen in the headset yet.** Off without `rubiconvr_boom.txt`.

# What happens when

| | |
|---|---|
| **Shot dead** (`Gun`) | the big one, at once, leaning away from the shot |
| **Cut** | a small one at the wound, flat along the cut |
| **Stabbed** | a small one, out of the back and out of the wound |
| **The body gives way** (`GivesWay`) | the big one, to all sides |

The small ones are gone within a second: what the blade has done is to be seen.

The big one, for an AC of 10 m, in the world's seconds:

| | |
|---|---|
| 0 to 0.1 | a flash in the air and on the ground, that goes over into the fire's own light. A ring of dust begins to run out |
| 0.1 to 0.4 | a yellow-white ball in lumps, some 12 m high; fine sparks fly far out |
| 0.4 to 1.2 | it swells to some 18 m, goes orange and dark, its folds first; heavy splinters draw ropes of fire and smoke |
| 1.2 to 2.2 | black smoke rises with red glowing in it; the splinters fall, jump once, go out |
| 2.2 to 3.5 | it thins, tears and is gone |

Something half as high takes 0.7 of the time (the root of its size): that tells a large explosion from a small one. All of it goes by the world's clock and hangs in the air in a kill's
slow motion; the flash alone goes by the headset's. In the pause menu it stands still. In a menu, the garage, a scene, on death or at another place it is gone in the same picture.

**Six at once**; at a seventh the oldest gives way.

Colours, size and pace were taken from the game's own, by eye, from the recordings (run96, 1503.7 s; run97, 107 to 111 s): its ball is yellow-white for a quarter of a second, twice
as high as the enemy, orange with black folds after half a second, and gone after one. Ours is a little larger, darker and stays longer.

# The picture

**The fire is no flat card.** For each pixel the ray is walked through a field of smoke that stands in the world: twelve balls that run into one another, roughened by a cube of noise
that the mod works out itself. So its folds have their own depth in both eyes, it does not turn with the head, the scene stands in it without an edge, and each pixel is painted
once, however many balls there are. Its light is added and its smoke painted over in one go, and never cut off at white.

**Near the pilot it is thin**: nothing of it within 1.5 m, all of it only from some 10 m on, and at most half of the view hidden when it is all around them.

**The light** falls on what the depth shows, by its slope, for 36 m, and glows in the air. A painter over a finished picture cannot do more: no shadows, nothing on what is hidden, and no
reflection in a wet floor.

**The splinters** are the sword's sparks ([SPARKS.md](SPARKS.md)), larger; the heavy ones draw smoke. Behind the fire they are hidden by it.

**The dust** needs the ground's height; without it there is none, and nothing jumps.

## Light, and eyes that are sensitive to it

- **Never more than three flashes a second** (WCAG 2.3.1). A ball of fire that lights up is one by itself, so the big ones go off on a beat of 0.4 s of the headset's time: those that come
  within a twentieth of a second go off together, one in between waits for the next beat, 0.35 s at the most. One that follows another at the same place within a second comes orange, not white.
- The self-test counts them on the pictures themselves: up to twelve explosions at one place, 0.12 to 0.4 s apart, 9 to 30 m away: three at the most in any ten degrees of the view.
- **It does not blind.** The nearer, the less bright. In a dark hall (0.05 of white on the whole) the view goes to 0.12 with one 20 m away, to 0.27 at 10 m, and to 0.30 with the pilot
  in the middle of it; never more than 6 % of the view is nearly white.

# For whoever calls it

```cpp
#include "boom/Boom.h"
boom::Blast b;
b.at = ...; b.width = 6; b.height = 10; b.strength = 0.7f; b.way = ...; b.kind = boom::Kind::Gun; b.floor = ...; b.speed = ...;
boom::Burst(b);      // any thread of ours: no lock, nothing allocated. False: switched off
```

`floor` is the ground's height in the world, or `kNoFloor`. `after`: the world's seconds until it goes off. From a `Death`: `boom::OfDeath(d, after, floor, out)` (`boom/BoomDeath.h`) makes the
one or two that belong to it; with `after` below 0 only the first, and whoever moves the pieces calls `GivesWay` when the body falls.

The word `deaths` makes it listen to who died (`wreck/DeathWatchLive.h`) by itself. **There is only one listener**: with the pieces joined, that word must go, or the pieces hear nothing.

# The words

`rubiconvr_boom.txt` next to the game's exe, read again every 250 ms. An empty file is enough, but then it waits to be called.

| Word | Default | |
|---|---|---|
| `on`, `off` | on | |
| `deaths on\|off` | off | by itself, at each enemy the player kills |
| `after <0..5>` | 1.1 | `deaths`: the world's seconds from a sword's kill until the body goes up |
| `size <0.25..2>` | 1 | |
| `bright <0.1..2>` | 1 | its fire |
| `smoke <0..2>` | 1 | how thick; 0: fire alone |
| `splinters <0..2>` | 1 | times as many |
| `ring <0..2>` | 1 | the dust along the ground |
| `light <0..2>` | 1 | on what is around it, and in the air |
| `flash on\|off` | on | |
| `test gun\|cut\|stab\|end\|off` | off | one 30 m ahead every 5 s, without an enemy |
| `log on\|off` | on | a line for each |

# What it costs

RX 9070 XT, both eyes at 2048x1152, without the game:

| | At its worst |
|---|---|
| one, 30 m away | 0.33 ms |
| one, 12 m away: it fills the view | 0.51 ms |
| six at once, 30 m away | 0.82 ms |
| six at once, 12 m away | 1.23 ms, for about a second |

Present's thread: 10 to 35 us an eye, and 50 us once for each that goes off.

A fire that fills a good part of the view (from some 24 m on, nearer with a small one) is walked through for every second pixel of every second row and then laid over the picture, but never across an
edge of the scene; and the more of the view the fires fill, the fewer steps each gets. Nothing burns: nothing at all.

# In the log

`boom: SHOT DEAD, 31 m away: 9.7 m large, 212 splinters, with a flash, dust along the ground; 1 burn or wait now`, and every 5 s in which something burnt: how many eyes, how many with the
scene's depth, how many coarse, the GPU's time on the whole and at the most. `ONE EYE ONLY` must stay 0.

# In the code

`src/boom/`: `BoomTypes.h` (a blast, the box it comes in by), `BoomDeath.h` (from a death), `BoomStory.h` (what happens when), `BoomNoise.h`, `BoomConfig.h`, `BoomShaders.h`, `BoomPass.cpp` (Direct3D), `Boom.cpp` (live).
What it shares with the sword's sparks is in `src/sparks/SparkGpu.h`, `SparkMath.h` and `SparkShaders.h`. Self-test: `boom_selftest`; `--png <folder>` writes pictures (`--large`, `--only gun_hall`), `--flash` counts the flashes alone, `--gpu` times it.

# To test in the headset

1. `rubiconvr_boom.txt` with `test end`. The training, look over free ground: every five seconds one 30 m ahead. Close one eye, then the other: the same, at the same distance. Turn and tilt your head: it stands
   still. Is it as large as an enemy's own? Tune `size`, `bright`, `smoke`.
2. Walk into one, boost through one: thin around you, no white view.
3. `test gun`, `test cut`, `test stab`.
4. No `test`, but `deaths`. Shoot one; cut one; stab one: a small one at the wound that hangs in the slow motion, then the big one. Does it come with the game's own? Tune `after`.
5. A mission with several at once: the frame rate, and the log's `GPU ... at the most`.
6. Open the menu right after one: it stands still. End the sortie: gone.
