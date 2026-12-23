# The game's own green sword, held out

The owner, 2026-12-22: "that green sword that already comes out of above the wrist should just toggle". And: "you should be able to
probe the memory address and then in our bridge send it over as what should be rendered instead. You don't think that will work if we get
the memory address for the visual effect?"

**Status: the probe and way A are built and self-tested. Neither has run in the game yet, so which way is real is still open.** Way B
is arithmetic only: nothing draws with it. Until one of them works the sword you see is our own copy (`shape flame`,
[GAME-SWORD.md](GAME-SWORD.md)). **[live]**: measured in the running game. **[static]**: read in the exe on disk, 1.9.0.0, its plain first
`.text`. **[guess]**: neither.

## The short answer

| | Way A: keep it alive in memory | Way B: draw its draws again |
|---|---|---|
| Can it reach the effect? | Yes, by its address: every effect is in one list [static] | Every draw passes our mirror [live]; which are the blade's is not known |
| Can it show the sword at the first toggle of a sortie? | **No.** An effect exists only after the game's attack made it, and making one needs a call into the exe | Not before one attack either; after that, perhaps for the whole run |
| Put away and out again without an attack | No: let go of, it ends for good | Yes |
| What decides it | Is a held effect still drawn, or do its particles die anyway? | Are its buffers built by the CPU, do its textures stay bound, is the frame's camera shared with a neighbour? |
| Danger | a wrong write crashes the game | a stale descriptor can take the graphics device down |

So for a toggle way B fits and way A alone does not, even if holding works. Way A is still worth its one test: it is ready, and
a blade that stays through the whole of a real attack may be enough for `attack game`.

## The probe

Read-only. `probe` in `rubiconvr_sword_effect.txt`, **there before the game starts**: the pipelines have to be noted as they are made. About 1.5
s after each cut of a melee weapon it writes lines beginning `effect:` to rubiconvr.log, for 8 attacks, then it rests.

**The effects** (`bridge/SfxObjects.h`), looked at once a frame from our own thread:

- those born from 1.3 s before the cut to 1.0 s after it: id, class, what it hangs on, whether that ends in the AC, how near the wrist
- which of their numbers were clocks (seconds going up), countdowns or switches, over up to 160 frames, in the game's own object, the
  effect library's instance and four of its nodes. The offsets are printed as the word `keep` takes them
- two more lists of the manager, `+0x40` and `+0x58`: effects that are started and forgotten. They have no SfxIns

**The draws** (`render/ListMirror.h SetWatchEvent`), on the game's recording threads, without a lock, an allocation or a log line:

- how often each pipeline drew in each of the last 512 frames. One that drew in the attack and not before it is marked `ONLY`
- its shaders' digests (the same from run to run), blending, depth test, targets, input
- `U`: the buffer is in upload memory, the CPU built it. `D`: it is on the card, a compute shader or a copy built it. The number behind it says how many different ones its
  draws had: 1 means it stays
- where a place in its buffers comes nearest to a wrist, and in which buffer
- the draw before it in the same pass, and the roots at which both have the same: those are the frame's own constants

Its cost is in the log: nanoseconds a call on the recording threads, milliseconds a frame on ours. Not measured in the game yet.

### Reading it

| The log says | Then |
|---|---|
| an effect at the wrist with a clock in every life | way A has something to hold |
| `none found` | its age is somewhere else, or it has none: way A needs another place |
| `ONLY`, vertices `U`, a place under 1 m from the wrist, the same signature and at least one common root | way B as built in `DrawAgain.h`: copy the vertices, move them, take the common roots from the neighbour |
| `ONLY`, a constant buffer with a matrix near the wrist | the same, but the matrix is moved and not the vertices |
| `ONLY`, vertices `D`, dispatches of its own | the card simulates it: its buffers would have to be copied on the card during the attack |
| each table a different one in every draw | the textures' descriptors are written anew each frame: they have to be copied into places of our own |
| no pipeline `ONLY` | the blade shares its pipeline with other effects: `more` and the place near the wrist have to tell |

## Way A: held

`effect/KeepAlive.h`. The first attack teaches: the numbers of each effect at the wrist (a single one, hanging on the AC, within 3 m) that were a clock
in its whole life; each further life strikes out those that were not. From the next attack on they are written back every frame from
0.15 s after the effect's birth, while the sword is out. With rubiconvr_sword.txt `off`: for 3 s.

**How it is sure to be the same living object**, before every write:

1. the walk of the game's list met it in this frame
2. its class table and its id are the ones it was caught with
3. its notifier is the same one and points back at it
4. its handle names the same instance of the effect library. **This is the game's own test** (`+0x2B501B0`): the library keeps a list of the
   handles to each instance and sets them to 0 when it frees it, so no address used again can pass
5. it is playing, and its kill bit is not set
6. what it hangs on ends in the player's AC

Then only 4-byte numbers, never in a known pointer or anything that reads as one. A stop bit the game sets while it is held is taken back by
compare-and-swap. **Any doubt: no write, and it ends as the game wants.** The numbers go on from where they were held.

Between the check and the write the game's threads can still free it: a few microseconds. That hole cannot be closed from outside.

| When | What happens |
|---|---|
| The sword is put away or used up | let go, it ends by itself |
| Death, menu, garage, loading | the AC is not in play: let go, nothing written |
| Another map | the list is new; what was learned stays, by id, until the game is closed |
| The game's window closes | no write any more |
| Our thread is late | the effect ages that much; the next write takes it back |

While something is held our own copy is not drawn: never two swords. If a held effect turns out to be invisible there is **none** until it is let
go; that is what the first test is for.

## Way B: drawn again

`effect/DrawAgain.h`, not used by anything yet:

- **What is the frame's and what is the blade's** needs no knowledge of the shader: what the draw before it bound at the same root is the frame's, and
  is taken from that neighbour anew
- **The place:** from the forearm at the catch to the forearm now, for vertices, directions or a matrix, worked out from the wrist so that it is right to a millimetre and a half 4 km out
- **The loop:** the caught frames up and down again, so its end does not jump

Our draw would go into the game's own list right after the neighbour's. The mirror then records it for the other eye by itself, in the
game's pass and against its depth.

**A new sortie:** the shaders' digests stay the same from run to run, so the draws are recognised at once. Whether what was caught in one sortie can be
used in the next depends on its textures staying loaded [open]. Nothing caught is ever written to disk.

## The words

`rubiconvr_sword_effect.txt` next to the game's exe, read again every 250 ms. **No file at the start: nothing is hooked, and nothing runs until the next start.**

| Word | Default | |
|---|---|---|
| `probe` | off | the read-only look above |
| `on`, `off` | off | show the game's effect. `off` also ends the probe |
| `way memory\|draws` | draws | `draws` is not built: the log says so once and our copy stays |
| `at <seconds>` | 0.15 | way A: held at this age |
| `hold <seconds>` | 3 | way A, with rubiconvr_sword.txt `off`: for so long |
| `id <n> ...` | none | way A: only these effects, up to 6. None: those that were at the wrist in the attacks before |
| `keep <part>+0x<offset> [value]` | none | way A: only these numbers, up to 8; with a value, that one. Parts: `effect`, `library`, `node`, `child`, `second`, `third`. None: the clocks |
| `move <x> <y> <z>`, `turn <x> <y> <z>`, `size <n>` | 0, 0, 1 | way B, about the forearm's axes. Read, but without effect until it draws |
| `log` | off | read, without effect yet |

# What is known of the game's effects

The manager, its list, the locations and whose an effect is: feat/sword-slash's SWORD-SLASH.md, found there. Added here, all **[static]**:

| Where | What |
|---|---|
| manager `+0x40`, `+0x58` | two more lists (head `+0x48`/`+0x60`, count `+0x50`/`+0x68`) of handles alone, at `+0x10` of each node |
| manager `+0xA8` | the effect library's scene. Per frame: `+0x162AB10`, `+0x162ACA0` |
| SfxIns `+0x14` | flags, 0x7C at birth. `+0x161BA30` sets 2 when the library's instance is gone; `+0x161BB20` sets 0x10 |
| SfxIns `+0x90` | the handle (vtable `+0x408D6E0`): `+0x08` the library's instance, `+0x10` and `+0x18` its place in that one's list of handles |
| instance `+0x70`, `+0x80`, `+0x88` | the first node; flags, bit 0 "gives out particles" (`+0x2B5B600`); the head of the list of handles |
| node `+0x20`, `+0x28`, `+0x30`, `+0x70` | parent, next beside it, first below it; a 3x4 matrix, the place in its last column |
| `+0x161EA80` | a Single's update: first the handle's test, and if it is dead the kill flag |

**Not found:** where the library keeps an effect's age; who ends an effect whose attack is over; the ids of the pulse blade's effects; anything of its
draws. The probe is made to answer all four.

# To test in the headset

**The probe** (rubiconvr_sword_effect.txt with `probe` before the start; rubiconvr_sword.txt `off`; native stereo and `arms on` as always; the pulse blade
on the left arm):

1. Start the training. Stand still for 10 s and fire nothing.
2. Pull the left trigger once in the open air, both hands still. Fire nothing for 5 s before it and 3 s after.
3. Twice more, about 8 s apart.
4. If it suits, once more close to an enemy.

**Way A**, last in the same run (this one writes to the game's memory):

5. Make the file three lines: `probe`, `on`, `way memory`. The log says `effect: ON, way memory`.
6. Pull the trigger once. Does the green blade stay on the forearm for about 3 s, does it go as always, or does only a glow stay?
7. Move the arm while it stays: does it follow?
8. Once more, and open the menu while it stays. It has to be gone, and the game goes on.
9. Take `on` and `way memory` out again.

# In the code

`src/effect/SwordEffect.cpp` (live), `EffectMath.h` (words, what stands out, clocks), `PipelineBook.cpp` (the pipelines as they are made), `KeepAlive.h`,
`DrawAgain.h`; `src/bridge/SfxObjects.h`. Self-test: `sword_effect_selftest`.
