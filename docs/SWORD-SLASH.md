# The slash along your real cut

The owner, 2026-12-22: "There's already a nice little impact slash effects that they have, so we can hook into that and figure out the
rotation, the direction, and the angle of our sword attack. And we can have that, correct the position of that impact slice, rotate
it properly, or change the rotation of it over the dev."

**Status: half done.** The first part below, about the game's own effects, is written for feat/sword-effect, which works on catching
them. The slash of our own is being built on this branch. Nothing here has been tried in the running game. **[live]**: seen in the
recording of run65. **[static]**: read in the exe on disk, 1.9.0.0, its plain first `.text` only. **[guess]**: neither.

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

# For the game's own effect in place of our picture

Where the slash is and how it looks are two parts. The place is given for a game frame and a moment: the middle, the line, the cut's normal and the way ahead in the
world, half the length, the age. A second function gives the transform that takes the game's own slash to that place. A caught effect
needs only these two. Their names follow here when they are built (`src/slash/SlashStory.h`).
