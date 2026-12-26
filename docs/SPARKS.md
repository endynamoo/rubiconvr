# The sword's sparks

The owner, 2026-12-25: "Let's add a similar spark effect ... like we have in genko", and to a viewer: "I will add stabs and more visual feedback in
the next update".

**Status: seen and liked in the headset on 2026-12-26 (hits, two kills, the blade along the floor), at up to 0.09 ms for both eyes.** On as shipped; `off` in `rubiconvr_sparks.txt` turns them off.

Genkō: Fallen Tsushima's sparks (ours, MIT, `src/render/SparkMath.h`, `SparkLook.h`, `shaders/sparks.hlsl`, `src/game/ContactSparks.h` there, as of
2026-12-25), made anew for a pilot whose eyes are 10 m up: a white pop with a star where the blade meets, white-hot sparks with a wide faint
halo that turn gold, orange and red, embers, and a flash that lights what is around it.

# What happens when

| | |
|---|---|
| **A hit** | 60 to 190 sparks with the hit's share, most along the way the blade went, a fifth kicked back, the rest out of the wound. A pop, a flash |
| **A kill** | 420, further, a larger flash. The world's slow motion holds them in the air: they go by the world's clock, the flash by the headset's |
| **A stab** | back out of the wound along the blade, in a hollow cone: the blade stays seen, and few fly at the eyes. The hand's part says which swing is one (`Blade::stab`) |
| **A touch** | while the lit blade is in an enemy: a stream from the place it goes in, thrown the way it moves: 140 a second at rest, 20 for each metre it scrapes. The place glows, without a flicker |
| **The ground, a wall** | the same, a little less. They jump off the ground |

One in seven of the thin ones bursts into three at its end, as steel does. Two to three frames after a hit the ground under it is known, and they fall on it.

They end by themselves, after 4 s at the latest. In a menu, a scene, the garage, on death or a jump to another place they are gone in the same frame.

## Not doubled with the slash

The slash along the cut ([SWORD-SLASH.md](SWORD-SLASH.md)) has 110 white sparks and 70 mint balls of its own. They stay: they are the blade's plasma, cold
white and green, along the whole cut, also through the air, and gone after 0.6 s. These are the enemy's metal: warm, from the wound, only when something is hit.
Seen together in the test's pictures they read as two things. Should it be too much in the headset: `sparks 0.4` in `rubiconvr_sword_slash.txt`.

## What makes them look big

An AC is 8.19 times a person. Genkō's numbers times 8.19 would be a person's duel through a magnifying glass.

| | Genkō, a person's | Here | Why |
|---|---|---|---|
| the fall | 9.8 m/s² | 9.8 m/s² | 10 m take 1.4 s: that slowness is what a big thing looks like |
| speed at first | 2.5 to 9 m/s | 10 to 72 m/s, few of the fast ones | an eighth of it for the pilot's eyes: 1.2 to 9 |
| the air's drag | 4 a second | 1 to 4.4; the drops 0.1 to 0.35 | out at once, then they hang; the drops fly in long arcs |
| how thick | 11 mm | 9 to 23 mm | 1 to 3 pixels at 8 m. Many fine ones look far away and large |
| how many | 48 | 60 to 420, and drops of 35 to 85 mm among them | |
| how long | 0.24 to 0.6 s | 0.35 to 1.5 s, embers 2.7 s | |

# Where the blade is in something

We do not know the game's collision, but the picture's depth is known (in run96 it was there in 30 of the 31 reports in which the blade was drawn). So the
card reads it along the blade's line, at 96 places, once a frame while the blade is lit, for the left eye. The answer comes back two or three frames
later, and `SparkContact.h` judges it: where the line and what is seen come together and cross, the blade goes in. Where the depth jumps, the blade only passes
behind something. In the test, 4000 blades at random among a floor, a wall and an enemy: 618 of the 625 that go into something seen were found, 5 cm off at most,
and none where there was nothing.

- It finds the very surface of an enemy's armour, where the hits have a capsule around it. The capsule only says that it is an enemy.
- What the left eye does not see is not found: a blade that goes in from behind.
- Not a touch: the first 1.4 m of the blade, the AC's own arms and what the other hand holds, 2.4 m around the AC's middle. [guess: these sizes]
- The sparks are born where and when the blade was there, so being late costs them their first 30 to 40 ms, and never their place, also at 200 m/s.
- Without the depth: the hits' capsule for enemies, nothing for the world.

# Light, and eyes that are sensitive to it

- **Never more than three flashes a second** (WCAG 2.3.1), however small: two are at least 0.4 s apart, by the headset's clock. A hit in between has its sparks without one.
- A flash is small in the view: at a kill 9 m away 3 % of it gets a tenth of white brighter, 4 m away 9 % (the rule's own limit is a quarter of the middle of the
  view, for flashes that come again and again). The nearer to the eyes, the weaker.
- A touch glows evenly: the light of a whole view changed by less than 0.0002 from one picture to the next.
- The light falls on what the depth shows, by its slope, for 5 m, and brings out its own colours.

# The words

`rubiconvr_sparks.txt` next to the game's exe, read again every 250 ms. An empty file is enough.

| Word | Default | |
|---|---|---|
| `on`, `off` | on | |
| `glow <0..4>` | 1 | the wide light around each |
| `bright <0.2..4>` | 1.3 | their white-hot middle |
| `size <0.25..4>` | 1 | how thick, and how wide the flash |
| `amount <0..4>` | 1 | times as many |
| `flash on\|off` | on | the pop and its light |
| `embers on\|off` | on | |
| `contact on\|off` | on | the stream while the blade is in an enemy |
| `world on\|off` | on | ... in the ground or a wall |
| `light <0..3>` | 1 | how strongly they light the scene |
| `grind <0..2>` | 1 | the buzz in the hand and the frying in the ears while it is in something; 0: none |
| `test hit\|kill\|stab\|contact\|off` | off | one ahead of the seat every 2 s, without a sword or an enemy |
| `log on\|off` | on | a line for each hit |

# The hand and the ears

The hits had a thump and a hiss, but a blade held in an enemy or dragged along the ground was silent: with the sword's `burn 0` no hit is counted there. Now the hand
with the blade feels it saw, 11 times a second and never quite even, harder the faster the blade scrapes, and the hum fries as it does in a cut
(`blade/BladeRide.h` `Grind`, `blade/BladeFeel.h` `GrindFeel`). A hit's thump goes before it. Behind `grind` above; `haptics` and `volume_hit` of the sword's file count, too.

# What it costs

RX 9070 XT, both eyes at 2944x3216, without the game: a hit 0.16 ms at its worst, a kill 0.29, a stab 0.12, a touch 0.05, the question where the blade is
0.004 (that alone while a lit blade touches nothing); nothing lit: nothing at all. Present's thread: about 15 us an eye. The arms' thread: 2 us with 500 sparks.
At most 2048 at once.

# In the log

`sparks: a KILL by a cut, 100 % of a full hit, the blade at up to 140 m/s: 531 sparks from 0.8 7.1 8.2 m right, up, ahead of the AC's place`, and every 5 s in which
something flew: how many eyes, with the depth or without, how many answers came back, new touches, frames in an enemy and in the world, sparks, the GPU's time.

# In the code

`src/sparks/`: `SparkMath.h` (how one flies, what is thrown), `SparkContact.h` (where the blade is, the stream, the flashes' gate), `SparkStory.h` (what happens when), `SparkConfig.h`,
`SparkShaders.h`, `SparkPass.cpp` (Direct3D), `Sparks.cpp` (live). `blade/BladeHits.h` says where a beam goes in (`Seen::in`) and that it is in an enemy now (`Touching`).
Self-test: `sparks_selftest`; `--png <folder>` writes pictures, `--gpu` times it.

# To test in the headset

1. `rubiconvr_sword.txt` as always, an empty `rubiconvr_sparks.txt`. Start the training. Write `test kill` into it: every three seconds one ahead of you. Close one eye, then the
   other: both see the same, at the same distance. Do they look as big as the enemy? Tune `size`, `amount`, `glow`. Then `test hit`, `test stab`, `test contact`, then none.
2. Swing at an enemy, level, then from above: they fly the way you cut. Kill one: they hang in the slow motion, then fall to the ground and jump.
3. Stab one: they come back out along the blade, around it.
4. Pull the sword out and hold it in an enemy, still, then draw it slowly through: a stream follows the place, the hand buzzes.
5. Lower the blade to the ground and drag it, walking, then boosting. The same along a wall.
6. Hold the sword up in the air, before the enemy, behind a pillar: no sparks. Lay it across your other arm: none.
7. Open the menu right after a hit: gone at once.
