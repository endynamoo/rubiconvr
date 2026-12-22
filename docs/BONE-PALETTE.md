# The AC's bones as drawn (M3): its bone palettes, found and rewritten just before the GPU reads them

Date: 2026-12-22. Code: `src/body/PaletteMath.h` (pure), `src/render/Palette.h/.cpp` (the module), hooks in
`src/render/ListMirror.cpp` and `src/render/NsProbe.cpp`. Self-tests: `palette_selftest` (the maths),
`palette_live_selftest` (the running module against a made-up game). Behind `rubiconvr_palette.txt`; without the
file nothing is installed.

**Status: proven offline only. Nothing here has run in the game yet.** Tags: **[live]** seen in our own run logs,
**[offline]** proven by the self-tests, **[open]** to be learned live.

## 1. Why

The VRIK body writes the arms into the AC's pose array (`at pose`) from a thread that races the game's animation.
It wins most of the time. In run59, with the arms held still, about 1 frame in 15 showed the game's arms, 6 to 7
times a second **[live]**: the flicker. No polling closes that, because nothing tells our thread when the game
copies the pose out for drawing.

There is one later point with no race: `ExecuteCommandLists`. By then the game has written the bones it draws
into upload memory, and the GPU has not started reading them. What is written there is what every pass that reads
those bytes draws, in both eyes.

## 2. The theory: what an entry of a palette is

Row vectors (`p' = p x M`), as everywhere in this repo:

    E = IB x M_b x V            p_drawn = p_bind x E

| | what | known? |
|---|---|---|
| `IB` | the part's inverse bind matrix for bone b: constant | no: a part can be modelled away from the assembled AC's rest pose |
| `M_b` | the bone in the AC's model space, from its `hkaPose` | yes, read each frame |
| `V` | model space to the space the shader works in | one of the eight below |

**Storage** (`Layout`): 4x4 row vectors (T in the last row), 4x4 column vectors (T in the last column), 3x4 (three
rows of axis and T, every 0x30 or 0x40), 4x3 packed. **Space** (`Space`): world by the physics module's matrix;
the same with the model turned half a turn first (expected: this model looks along its -Z **[live, run51]**), or
mirrored left-right or front-back; model space (the draw then has a world matrix of its own); two camera-relative
ones (unlikely: the game's view matrices have a translation, NATIVE-STEREO-RESEARCH.md); or a fixed turn found from
the entries themselves (`RecoverSpace`).

The palettes may be made from a pose one or more frames older than the newest, so every test is made against the
last six snapshots.

### Two proofs that a run of matrices is the AC's

- **Standing still** (`MatchStatic`): take the skeleton's rest pose for the bind. Then the whole of E is known.
  Four different bones must fit exactly (1 degree, 3 cm) and seven entries in ten. An identity, one fitting
  matrix or a repeated one prove nothing.
- **Moving** (`Track`): `IB` never changes, so from a first look to a later one

      E(t) = E(0) x G_b(t),   G_b(t) = (M_b(0) V(0))^-1 x M_b(t) V(t)

  whatever `IB` is. A prop, another mech and a wrong bone all fail as soon as they move differently. This also says
  which bone each entry follows. Bones that have moved as one so far stay together in a set until they part.

### The rewrite

- **Where the AC is** in the drawn frame comes from the palette itself: `V = M_b^-1 x IB^-1 x E` is the same from
  every entry when the pose is the one it was made from (`FitSpace`). So the right snapshot is the one whose entries
  agree (`PickPose`), and an AC drawn between two physics steps is no problem.
- A bone put at `M'_b` in model space becomes `E' = IB x M'_b x V`. Nothing of the game's own animation of it is
  left, so an answer solved from another frame's pose does not shake.
- With the exact snapshot the same place is reached by the change alone, `E' = E x V^-1 x (M_b^-1 x M'_b) x V`. That
  form is used then, because it forgives an entry taken for the bone next to its own, and it keeps the spin of a
  gun's barrel.

## 3. The module

**Threads**

- **Snapshots** (ours). Woken by the camera write; for the next 10 ms it looks at the pose every 0.3 ms. The game
  blends its animations in place: at the camera write 8 looks in 10 find summed places and scales **[live, run58]**.
  Only a whole pose is kept (`WholePose`: unit scale on every bone from the hands and head to the root). It also takes
  the VRIK body's answer (`vrik::LatestSolution`).
- **Finder** (ours, below normal priority). At most 48 draws of a frame and 2 ms per look, read-only. It learns the
  palettes, re-reads the switch file and writes the log.
- **The game's recording threads.** The list detours keep what each list has bound. A draw known to use one of the
  AC's palettes leaves that palette's address on its list.
- **The game's submitting threads.** The write.

**Where the write happens.** `HkEcl` in `src/render/NsProbe.cpp` calls `palette::OnEcl` before the game's
`ExecuteCommandLists` goes through. `OnEcl` (`src/render/Palette.cpp`) calls `WriteOne` for each palette on the
lists being submitted; the bytes go in at its `TryWrite(at(o.first), ...)`.

- Each address is written **once between two Presents**. The passes that share it and the right eye's replay (which
  runs later, from the same memory) see the same bones.
- The frame's arms are chosen at its first palette and stay for all of them.
- The answer is the one solved at the camera write **the drawn frame belongs to**, not simply the newest: hand, camera
  and body are then of one moment. While the AC is too still to tell, the last known lag is used.
- A palette of one or two bones (a weapon in the hand) fits any snapshot; it takes the one its frame's arms showed.
- **When no snapshot fits**, the nearest one serves, with the AC's place taken from the entry nearest the root. An arm
  a hand's breadth off for one frame is not seen. The game's arm for one frame is the flicker.
- What the game had there is kept (`Ledger`). If it does not build a palette again (a pause), the next write starts
  from its own bytes, and they are put back when the word goes or the gate shuts.
- A palette in the GPU's own memory is written at the source of the copy that fills it, before that copy is submitted.
- **Another AC with the same part** has the same mesh and so the same draw. Its palette does not fit the player's
  pose or place and is left alone (counted as `another AC's`).

**One writer.** While the file says `learn` or `arms`, the VRIK body's own write into the pose is held back
(`vrik::HoldWrites`), whatever `at` says in `rubiconvr_vrik.txt`. It still solves and publishes. The palettes the
game builds are then of its own pose alone, which is what they are matched against. The word `pose` lets it write
as well.

**Safety.** Hooks only in D3D12Core.dll; nothing in the exe. Writes only into buffers the game made for the GPU,
guarded, and only values that are finite. Only while the head camera sits at the AC's eyes (`camwrite::AcEyesOn`).

## 4. The switch file: `rubiconvr_palette.txt`

It must be there **when the game starts** (it arms the descriptor hooks) and needs `rubiconvr_native.txt`. Its words
are then live.

| word | what |
|---|---|
| `learn` | read-only: find the palettes and log them |
| `arms` | write the VRIK body's arms into them (needs `arms on` in `rubiconvr_vrik.txt`; learns as well) |
| `arms test` | the right arm raised 60 degrees instead: no controllers or VRIK needed |
| `pose` | leave the VRIK body's own write into the pose on as well (two writers) |
| `hide head` | the head part onto the neck, in the view only, if the shadows have a palette of their own |
| `hide head draws` / `shadows` | leave its draws out of the view instead / hide it in the shadows too |
| `sweep` | read all upload memory once, whatever binds it |
| `list` | every palette's entries in the log again |

## 5. The live recipe

1. Before the start: `rubiconvr_native.txt` as it is, `rubiconvr_vrik.txt` with `arms on` (its `at pose` may stay), and
   `rubiconvr_palette.txt` with `arms`. Start the game. The log must say
   `palette: ... the AC's bone palettes are ARMED`.
2. In a mission, stand still for 3 seconds. Then for about 20 seconds walk, turn, aim, fire **both** arms and melee,
   without boosting, with a short stop now and then. Until the palettes are known the arms are the **game's**.
3. The arms change over to the player's by themselves. Hold them still for 10 seconds, then move them, boost, fire.
4. Compare: empty the palette file and the VRIK body's `at pose` is back at once.

### The lines that decide

| line | meaning |
|---|---|
| `FOUND #n, an arm: ... in upload memory at ...` and `#n is PROVEN` | found; the line names the draw, the slot, the layout and the space |
| `THE AC'S PALETTES: 8 (4 with arm bones ...)` | how many; both arms and both hand weapons are wanted |
| `ARMS: frames drawn with the player's arms +N` | N is the game's frame rate: every frame is written |
| `... kept the game's arm +0 (a FLICKER when not 0)` | the number for the flicker |
| `the drawn frame's own +N, another's +M` | M near 0: hand and body are of one moment |
| `the answer is X ms old (at most Y), and the hands in it were Z ms old then` | the hands' age when the draw that shows them is submitted: X + Z |
| `bones not told apart yet +N` | that part stays the game's: move that arm more |
| `another AC's +N` | an enemy with the same part: left alone, as it should be |

### If it does not work

| seen | what it means | next |
|---|---|---|
| no `FOUND` after 30 s; `N in the GPU's own memory` is large; the line of the most used buffers says `written by a DISPATCH` | the bones are skinned or moved by a compute shader | what that dispatch reads is looked at too; send the log |
| the sweep (by itself after 30 s) says `THE AC'S BONES at ...; no draw looked at binds it` | in upload memory, bound in a way we do not follow | the line has the buffer and offset |
| the sweep says `NOT in upload memory as rigid matrices` | another form: dual quaternions, or transposed in pieces | a new layout is needed |
| the core and legs are `FOUND`, the arms are not | the arms have not moved enough | more aiming and melee, slowly |
| `ARMS: ... +N` but nothing changes on screen | those palettes are not the ones the view reads | `list`, then send the log |
| arms right, but smeared when they move fast | motion vectors (section 6) | send a recording |

## 6. Covered, not covered

**Covered** [offline]: every pass that reads a palette at the same address as a known draw (shadow, depth, G-buffer,
view); both eyes; weapons that hang on a hand bone; palettes through a root CBV, a root SRV, a descriptor table or a
copy into GPU memory.

**Not covered, or not known**

- **Motion vectors** [open]. If the game reads the last frame's palette from the last frame's buffer, that holds our
  arms already and is right. If it builds a copy of the old pose, the arms' own movement is missing from the
  vectors: FSR/DLSS and motion blur could smear a fast arm.
- **Draws not learned yet**: another level of detail, or a pass whose draw of the arm nobody has looked at. The arm
  is the game's there until one look at it (every draw gets one within seconds, and a known part is recognised at once).
- `ExecuteIndirect` draws: not read (none were seen in missions, run10 [live]).
- Skinning stored as quaternions.
- **What the game thinks**: this changes the picture only. Bullets, melee and lock-on start from the game's own pose.
  If some of them followed the arms with `at pose`, they stop doing so while that write is held back.
- **Whether the head's palette is shared with the shadows** [open]: the log says `SHARED` and then leaves it alone.

## 7. Cost

[offline, the made-up game at 120 fps with 14 draws of the AC] 1 to 3 ms a second on the submitting threads (one
submit 0.05 ms). The snapshot thread wakes about 3000 times a second for a few microseconds; the VRIK body's `at
pose` thread, which kept a core busy, sleeps meanwhile. The real game's numbers are in the `write:` line.
