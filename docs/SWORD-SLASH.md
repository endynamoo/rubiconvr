# The slash along your real cut

The owner, 2026-12-22: "There's already a nice little impact slash effects that they have, so we can hook into that and figure out the
rotation, the direction, and the angle of our sword attack. And we can have that, correct the position of that impact slice, rotate
it properly, or change the rotation of it over the dev."

**Status: built and self-tested. Nothing of it has been seen in the running game yet.** With the sword's default (`attack ours`,
[GAME-SWORD.md](GAME-SWORD.md)) the game's own attack never starts, so its slash effect is not there to turn. What you see is a
slash of our own that is made to look like it. Where it is and how it looks are two parts, so the game's own effect can take the
picture's place once feat/sword-effect has caught it. **[live]**: seen in the recording of run65. **[static]**: read in the exe on
disk, 1.9.0.0, its plain first `.text` only. **[guess]**: neither.

## What you see

Swing the sword. A bright white line with a mint-green glow and sparks appears along your cut: level for a level swing, upright for one
from above, at any angle between. When you hit something it is at the place you touched, with a flash. In the air it is where the
blade passed straight ahead of you. It hangs in the world, thins out and is gone after 0.9 seconds.

# How it works

## The cut

All of it is worked out in the seat's space: metres from the AC's own place, along the cockpit's right, up and ahead. In the world a
boosting AC goes 2 m a frame, and its way and its turning would count as the swing's.

- **The plane** comes from every frame of the swing. Between two frames the blade sweeps a thin strip; the strips' normals are added
  up, each as long as the tip's step was wide. A hand that jerks out of the plane and back adds nothing.
- **When a swing begins** is the sword's own rule (`Blade::swings`). It is known some frames late, so the 8 frames before belong to it.
- **Two swings close together:** in run66 one counted at 59 m/s and the next, at 136 m/s, 0.09 s later [live]. The first was probably the
  arm being drawn back [guess]. What counts is the sword's rule; each leaves a slash, and the second one's is free of the first.
- **A swing that turns:** when the tip's last 3 m go about 52 degrees or more off the plane so far, or back, the cut begins anew.
- **The line** lies in the plane, across the blade as it was at the touch, or where the blade pointed most straight ahead.
- **A stab** sweeps no plane. Its line is the way the blade went in, 12 m of it through the blade's point, or through the place it touched.

## Its life

| | |
|---|---|
| Born | at the touch, or as the blade passes straight ahead, or at the swing's end if it never does. A touch after that: the same swing's slash, anew, there |
| First 0.1 s | its angle still settles with the swing's plane |
| First 0.15 s (`follow`) | it goes with the cockpit, by the game frame of the picture it is drawn in |
| Then | it stays where it is in the world, until 0.9 s (`last`). At 200 m/s you fly past it at once |
| At most | three at a time, the newest |
| Missing frames, a jump of the tracking, the other hand | the swing ends there: nothing joins the two sides |

**It lets go** in the same frame when the AC is not in play or not there (death, a menu, the garage, loading, a scene) and when
the AC is suddenly somewhere else; within a quarter of a second when the file goes or says off. After a third of a second without a frame of the arms nothing is shown. With the
sword gone (used up, put away) the slash that hangs there stays for its time, as the game's does.

## The picture

Drawn like the blade ([BLADE.md](BLADE.md)): into both finished eyes, or neither, hidden by what stands before it where the scene's depth is
known (else it is drawn over everything). 257 pieces, all worked out from the slash's number and age, so both eyes see the same sparks. The times are the game's own:
a sheet for 0.13 s, the line, 26 threads, up to 110 sparks and 70 balls, two bolts of lightning until 0.3 s. It was held beside the
recording's frames by eye, on a made-up hall of about the same light; not in the game and not in the headset.

It costs the GPU at most 0.24 ms for both eyes at 2944x3216, two at once 0.51 ms, after 0.3 s a quarter of that (RX 9070 XT, without
the game).

### A stab

🧪 Built 2026-12-25, not yet seen in the headset. The same 257 pieces in another order (`StabPiece`): a lance of light along the blade for 0.2 s, a ragged ring that opens
around the point and is gone after a third of a second, and sparks. In the air a few fly on ahead; out of a wound they come back at you in a wide cone and fall. No lightning.

## The words

`rubiconvr_sword_slash.txt` next to the game's exe, read again every 250 ms. An empty file is enough. No file: off.

| Word | Default | |
|---|---|---|
| `on`, `off` | on | |
| `turn <clockwise> <far side up> <to the right>` | 0 0 0 | degrees on top of the cut's own angle, as you see it |
| `move <right> <up> <ahead>` | 0 0 0 | metres on top of its place |
| `size <0.1..5>` | 1 | times everything |
| `length <metres>` | 30 | from end to end |
| `width <0.1..10>` | 1 | times the thickness |
| `last <seconds>` | 0.9 | until it is gone |
| `follow <seconds>` | 0.15 | how long it goes with the cockpit |
| `light <0..5>`, `sparks <0..1>`, `colour <RRGGBB>` | 1, 1, 3CDCA0 | |
| `hold on\|off` | off | always at the angle of the game's own, only the place follows the cut |
| `test on\|off` | off | one ahead of the seat every 1.5 s, without a swing: for `turn`, `move` and the look |
| `picture on\|off` | on | off: only the place is worked out, for another picture |
| `log on\|off` | on | a line for each slash |

`turn`, `move` and `size` also move a slash that hangs there already. There is no `probe`: that is feat/sword-effect's.

The log: `sword slash 4: a cut that touched something, -0.8 7.9 7.2 m right, up, ahead of the AC's place; its line falls 34 degrees to the
right; the tip went 14.2 m at up to 121 m/s, 98 % of it in one plane, 17 frames`.

## In the code

`src/slash/SlashPlane.h` (the cut), `SlashStory.h` (where, how long, the words on it), `SlashConfig.h`, `SlashLook.h`, `SlashShaders.h`,
`SlashPass.cpp` (Direct3D), `SwordSlash.cpp` (live). Self-test: `sword_slash_selftest`, `--png <folder>` writes pictures of its life, `--gpu` times it.
The test was broken on purpose in 20 ways, and each was noticed (four only after the test was made better).

**For the game's own effect in place of our picture:** `slash::PlacesNow(frame, out)` gives the slashes of a game frame, any thread, a few
microseconds. A `Place` is the middle, three axes (the line the way the tip went, the cut's normal, away along the blade), half the
length, the age, touched or not, and a number that goes up with each new one. `CarryTo(game, place)` gives the transform that takes the
game's slash there, as a matrix of the game's kind; `GameSlash(seat)` says where the game's own stands [its angle live, its middle a guess
from the picture]. `picture off` takes ours away.

# What is known of the game's effects

## How the slash looks [live, run65, one attack at t = 361 s of its video, 20 and 10 pictures a second]

| After the first picture | |
|---|---|
| 0 | the HUD shows OVERHEAT in the same picture. A wide, almost white sheet with a blunt front comes in from the upper left |
| 0.05 to 0.1 s | a straight bright line across the WHOLE view, from beyond one edge to beyond the other. It falls about 30 degrees to the right (31.0 and 29.6 in two pictures of this one attack) |
| 0.1 to 0.2 s | it splits into fine parallel white threads; thin green lightning on both sides; long thin white streaks along it; round mint-green balls out of its middle |
| 0.3 to 0.5 s | one thin line, white in the middle and mint green further out; the sparks and balls go out |
| 0.6 to 0.9 s | a hairline that fades, first from its lower right end; then nothing |

- It does not follow the hand. The forearm's glow does, which is another effect.
- White core, mint-green edge (3CDCA0 was picked for the sword). Other attacks and other blades were not looked at.
- **Its shape says "trail"** [guess]: a sheet with a front that runs along its own line is what points of a weapon leave behind when
  the attack's animation moves them. Then its places come from the skeleton, and there is no one matrix to turn.

## The list of effects [static]

`CSSfx`, the manager: pointer at `+0x4E29820`, 0x330 bytes, made at `+0x129C4A0`. Its constructor `+0x1621E20` goes into protected code.

| Where | What |
|---|---|
| manager `+0x28` | the list of every effect alive: `+0x30` its head node, `+0x38` how many. A node: next, before, the SfxIns |
| SfxIns `+0x08`, `+0x10`, `+0x14` | references; state (0 waiting, 1 playing, 2 ending, 3 done); flags (bit 0 stop, bit 1 kill) |
| `+0x38`, 0x20 bytes | its owner |
| `+0x70` | the effect's id |
| `+0x78` | its notifier, which asks a location for the matrix. The notifier's `+0x98` points back at the SfxIns: a good check |
| `+0x80`, `+0x90`, `+0x98` | its own location; the handle; the effect library's own instance |
| `+0xC0`, 0x2B0 bytes | the numbers handed to the library |

Vtables: Single `+0x3B10358`, Trace `+0x3B106D8`, a trace that stops at walls `+0x3B10760`.

**Whose it is.** The owner's bytes are copied from `[[chr+0x58]+0x18]+0x250..0x26F` (`+0x10F5150`, `+0x10F5130`). Whether they differ from one
character to the next is a [guess]. Surer: follow what the effect hangs on upward; the player's ends in `[[chr+0x80]+0x540]`.
Enemies with a blade have the same effects, so one of the two checks is needed before anything is written or caught.

## What an effect hangs on: its location [static]

`+0x18` is the node its children point at, `+0x78` its own node (the first word names the location itself), `+0x80` the parent's node
(the parent + 0x18). So each step up can be checked by what points back.

- **A plain matrix** (vtables `+0x3A78D00`; `+0x382D908` for a character's, 0x130 bytes) keeps a 4x4 at `+0xA0`, rows X, Y, Z, place. Its matrix
  function `+0x12E4140` copies it out. This is the only kind with something to write.
- **Dummy points** (`DmypolyId` `+0x3A7AF58`, `ChrAsmDmypolyId` `+0x3A79B80` and about 25 more classes) work the matrix out from the skeleton.
- **A Single** asks its location every frame: `+0x161EA80`, `+0x12FF3E0`, `+0x1306500`, the location's vtable `+0x30`. Then protected code. That
  a running effect is moved by it is a [guess].
- **A Trace** fills its places anew every frame: `+0x370` how many, `+0x378` the rows. `+0x268D860` hands at most 9 of them to the library.
- A character's one-shot effect (`+0x9293B0`) gets its matrix once, at birth.

## Keeping one alive, and its draws

- State and flags above are what an effect ends by. Who sets them, and whether one that is held at "playing" goes on being drawn, was
  **not looked at**. Its particles have times of their own in the library [guess], so a held effect may live on empty.
- **The effect's draws were not looked at**: neither which pass they are in, nor what shaders or buffers they have. No capture was started.
- An effect can be freed at any time on the game's threads. Check again right before each write, and stop at state 2.

## What a look at one attack (`attack game`) would have to answer

1. Which ids are born between the trigger and the overheating, of which class, and what does each hang on?
2. Do the owner's bytes differ between the player and an enemy? Does the way up end in the player's own location?
3. Has the slash a plain matrix? Is that read again after its birth: does the picture move when it does?
4. When in the frame do its places change, before or after our arms and our camera are written?

If it hangs on the weapon's points, turning it is the wrong end: the arm's pose would have to be ours before the effects are
updated, and then the game's own trail follows the hand by itself.

## A start in code

**Commit 2fbf804**: `src/bridge/SfxObjects.h` (walks the list with every check above, reads one effect, whose it is, one checked write) and five
targets in `tools/bridge_signatures.py`. It was **never compiled**, has no self-test and is used nowhere; the next commit takes it off this
branch again. So cherry-pick 2fbf804 rather than merge it. The signatures, each found once in the exe (all: the address is at +3, relative to +7):

| | Signature | At |
|---|---|---|
| SfxManager | `48 8B 0D ?? ?? ?? ?? 44 89 64 24 28 44 89` | `+0x3CC940` |
| Single's vtable | `48 8D 05 ?? ?? ?? ?? 48 89 01 48 8D B1 90 00 00 00 C6` | `+0x9E58D7` |
| Trace's vtable | `48 8D 05 ?? ?? ?? ?? 48 89 07 89 9F 70 03 00 00 48 C7` | `+0x161EF09` |
| Plain matrix's vtable | `48 8D 05 ?? ?? ?? ?? 48 89 01 48 83 C4 38 E9 ?? ?? ?? ?? 48 8B 5C 24 30` | `+0x12E3FC2` |
| A character's matrix's | `48 8D 05 ?? ?? ?? ?? 48 89 06 0F 28 05 ?? ?? ?? ?? 0F 28 0D ?? ?? ?? ?? 0F 28 15 ?? ?? ?? ?? 0F 28 1D ?? ?? ?? ?? 0F 11 86 E0` | `+0x9283A5` |

The notifier's vtable has no signature that is found only once.

## Turning the game's own slash: not built

No safe way is shown yet. The one kind of effect that could be turned by a write keeps a plain matrix, and whether the slash is one is
not known; its look speaks against it. The four questions above decide it. Until then nothing of the game's is written here.

# To test in the headset

1. `rubiconvr_vrik.txt` with `arms on`, an empty `rubiconvr_sword.txt`, an empty `rubiconvr_sword_slash.txt`, a pulse blade on the left arm. Start the
   training.
2. Write `test on` into the last file. Every second and a half a slash appears ahead of you. Close one eye, then the other: both see
   it. Compare it with the game's (`off` in `rubiconvr_sword.txt`, left trigger). Tune `width`, `light`, `length`. Then take `test on` out.
3. Pull the trigger, swing level through the air. The line lies level, ahead of you.
4. Swing from above, then slanted both ways. The line follows each. If it is always off by the same angle, put that into `turn`.
5. Hit an enemy. The line goes through the place you touched. If it lies beside it, `move`.
6. Swing twice, quickly. Two lines cross; the second stays when the sword goes.
7. Swing while you boost and turn. The angle is still your arm's. If the line is gone too soon, `follow 0.5`.
8. Open the menu right after a swing: the line is gone at once.
9. Stab. A short line at the point, at the game's angle.
