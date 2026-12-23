# The AC's bones as drawn (M3): its bone palettes, found and rewritten just before the GPU reads them

Date: 2026-12-22. Code: `src/body/PaletteMath.h` (pure), `src/render/Palette.h/.cpp` (the module), hooks in
`src/render/ListMirror.cpp` and `src/render/NsProbe.cpp`. Self-tests: `palette_selftest` (the maths),
`palette_live_selftest` (the running module against a made-up game), `palette_sortie_selftest` (the same through a
sortie as run62's log shows the game). Behind `rubiconvr_palette.txt`; without the file nothing is installed.

**Status: the palettes were found in the game (run62) [live]; the arms were hardly ever written there, section 8 says
why. The mend is untested in the headset. Offline: `palette_sortie_selftest` was clean in 6 of 6 copies run at once, and `palette_live_selftest` still fails by chance (section 8; `tools/run_selftests.ps1` names it an open fault): while the AC is learned two bones can move alike, and an entry of the right arm sometimes keeps the wrong name. On GitHub's slower machine `palette_sortie_selftest` failed in 1 of 2 runs with the same code (2026-12-22): the
palettes were never learned, and everything after it failed with that; it is named an open fault too. Both must hold there before this is switched on.
With an AC of 250 or 304 bones (`-bones304` as the last word, 2026-12-23) the live one fails in most of its checks of the arms: more bones to take for one another. It does so on both sides of the old limit of 256.** Tags: **[live]** seen in our own
run logs, **[offline]** proven by the self-tests, **[open]** to be learned live.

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
- **No snapshot is needed for that** when the palette has an entry on a bone that never moves in the model (`Steady`).
  The arms and the core have two: the skeleton's `Master` and `Root` **[live, run62]**. Such an entry says where the AC
  is drawn, whatever pose it is drawn in. A weapon has none and goes by the frame's (`g_frameRoot`).
- **Which bone** an entry is on, when several have always moved as one: the part's own bind names it (`NameBones`), and
  where two lie in the same place (the wrist and the hand's twist helper) the one on the way from the root to the hand
  is taken. Such an entry never holds a palette back.
- With the exact snapshot the same place is reached by the change alone, `E' = E x V^-1 x (M_b^-1 x M'_b) x V`. That
  form is used then, because it forgives an entry taken for the bone next to its own, and it keeps the spin of a
  gun's barrel.

## 3. The module

**Threads**

- **Snapshots** (ours). Woken by the camera write; for the next 10 ms it looks at the pose every 0.3 ms. The game
  blends its animations in place: at the camera write 8 looks in 10 find summed places and scales **[live, run58]**.
  Only a whole pose is kept (`WholePose`: unit scale on every bone from the hands and head to the root). It also takes
  the VRIK body's answer (`vrik::LatestSolution`).
- **Finder** (ours, below normal priority). At most 48 draws of a frame and 2 ms per look, read-only. It works on copies the
  submitting thread takes of those draws' buffers: the game builds over the ring before a late thread gets to it. It learns the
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
- **Where the AC is drawn is decided before anything of a frame is written** (`PlanFrame`): by the entries on its root, held
  against the AC's place at the last 24 camera writes, which the writing thread notes itself. Not certain: the whole frame
  stays the game's. Such a frame still says where the AC was, and the next one goes by that.
- **The frame's own pose comes from the arms' palette itself** (`PoseOf`), so a snapshot that came late, or a lock that turned
  the arms since, does not matter. A bone with an entry that is surely its own is vouched for; a wrist that has always moved
  with its hand is taken by its entry's name, as a guess that is better than the forearm's.
- **What is written is bind x the player's bone x the AC's place as drawn**, for every entry. Nothing of a snapshot goes in.
- **Nothing is written before it was proven** (`Prove`): each palette must have been learned from frames whose very pose was known
  (not from a snapshot of about that time), and then lie on the drawn pose three times.
- **They come on together** (`Judge`): the palettes with a bone of the chest or anything it carries (arms, head, what the hands
  hold), after 45 frames in a row in which every one could be written, and 45 looks with an exact pose while the AC moves by more
  than 3 m or turns by more than 20 degrees a second. Until then, and in every frame the palettes do not write, the arms are the
  VRIK body's own write into the pose.
- **They stay on.** No frame and no entry takes them off again: section 9 has every doubt with its answer. Two things do: a new AC,
  and the legs' stop.
- **A palette with the legs' bones is never written.** If one is about to be, the palettes are off until a new AC, or until `arms`
  is taken out of the file and put in again; the log says `STOPPED`. The arms are then those of the VRIK body's own write.
- **Where a draw's bones are bound** comes from its root signature: how long the table is and which of it are constant
  buffers. The place is kept for the mesh **and** the signature, because the shader decides it.
- What the game had there is kept (`Ledger`). If it does not build a palette again (a pause), the next write starts
  from its own bytes, and they are put back when the word goes or the gate shuts.
- A palette in the GPU's own memory is written at the source of the copy that fills it, before that copy is submitted.
- **Another AC with the same part** has the same mesh and so the same draw. Its palette does not fit the player's
  pose or place and is left alone (counted as `another AC's`).

**Two writers, all the time.** The VRIK body writes its arms into the pose (`at pose`) as if the palettes were not there, and the
palettes are written on top. *The pose decides what the game draws at all, the palettes decide how.* In run72 the pose write was
held back while the palettes wrote: the game then left out of the picture what its own pose had out of view, the gun and the wrist's
sword, for up to 0.7 s at a time, with the player's hand empty (section 9). The pose the palettes are matched against is whichever
of the two the game drew with; one frame in about 16 is its own. The word `hold` holds the pose write back again, to compare.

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
| `hold` | hold the VRIK body's own write into the pose back while the palettes write, as in run72: only to compare |
| `pose` | nothing any more (it let that write go on; now it always does) |
| `hide head` | the head part onto the neck, in the view only, if the shadows have a palette of their own |
| `hide head draws` / `shadows` | leave its draws out of the view instead / hide it in the shadows too |
| `sweep` | read all upload memory once, whatever binds it |
| `list` | every palette's entries in the log again |

## 5. The live recipe

1. Before the start: `rubiconvr_native.txt` as it is, `rubiconvr_vrik.txt` with `arms on` (its `at pose` may stay), and
   `rubiconvr_palette.txt` with `arms`. Start the game. The log must say
   `palette: ... the AC's bone palettes are ARMED`.
2. In a mission, stand still for 3 seconds. Then walk and turn, aim, fire **both** arms and melee, with a short stop now and
   then. Until every part was seen to follow the AC the arms are those of the pose write, with its odd single frame: about 5
   seconds in the made-up sortie.
3. The arms, the chest and the guns change over to the palettes by themselves, all in the same frame (the line `ARMS: the
   player's body is ON`). Hold them still for 10 seconds, then move them, boost, fire.
4. Compare: empty the palette file and only the VRIK body's `at pose` is left, at once.

### The lines that decide

| line | meaning |
|---|---|
| `FOUND #n, an arm: ... in upload memory at ...` and `#n is PROVEN` | found; the line names the draw, the slot, the layout and the space |
| `THE AC'S PALETTES: 8 (4 with arm bones ...)` | how many; both arms and both hand weapons are wanted |
| `ARMS: frames drawn with the player's arms +N` | N is the game's frame rate: every frame is written |
| `ARMS: the palettes do not draw the arms, ...: <why>` | not changed over yet, and what it waits for |
| `HELD: ... the left arm +N not drawn by the game, +M drawn there and not taken for the player's` | for each arm, the frames with the player's arms and without what that hand held a moment before. N: the game itself left it out (it had taken the pose back). M: it was drawn there and not written: a gun away from its hand. M should be 0 |
| `KEPT ON: N entries ... were given the one they lie on; the AC's place carried on in M submits` | doubts that ended in the game's arms before run72's mend |
| `... kept the game's bones among the player's +0 (a FLICKER when not 0)` | the number for the flicker |
| `changed over N times` | 1 in a sortie is right |
| `frames left to the game because the AC's place in them was not certain +N` | 0 is right. As many as there are frames: the arms cannot come on |
| `A PART LEFT OUT: ... kept the game's bones among the player's +N` | a weapon was the game's while the rest was the player's, for N frames of that second; the line is only there when it happened |
| `waiting for a part of the AC: ...` | what it has seen follow the AC and does not know yet |
| `STOPPED: a palette with the legs' bones was about to be written` | switch it off and send the log |
| `the drawn frame's own +N, another's +M` | M near 0: hand and body are of one moment |
| `the answer is X ms old (at most Y), and the hands in it were Z ms old then` | the hands' age when the draw that shows them is submitted: X + Z |
| `#8 (an arm, 12 draws): the player's +N (written +N, could not be +0) ...` | each palette by itself, with the worst fit of the second: speed, how far the AC is from the snapshot and from its way, and each test entry with its bone |
| `something else there +N` | the place does not hold that palette; near 0 now |
| `#8 is bound at: root table 1, descriptor 1, +0x0 in 12 draws` | two descriptors in one draw's table would be this frame's bones and the last one's |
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

- **Motion vectors** [offline]. The frame before's bones, read by the view for them, are told apart by the place: where the game
  reads that frame's own buffer they stay as they were drawn, where it builds them again they get that frame's arms and place. In
  run72 they were written like this frame's, and a gun was smeared while the AC moved.
- **Draws not learned yet**: another level of detail, or a pass whose draw of the arm nobody has looked at. The arm
  is the game's there until one look at it (every draw gets one within seconds, and a known part is recognised at once).
- `ExecuteIndirect` draws: not read (none were seen in missions, run10 [live]).
- Skinning stored as quaternions.
- **What the game thinks**: this changes the picture only. Bullets, melee and lock-on go by the pose, as with `at pose` alone.
- **A frame the game draws with its own pose and leaves the gun out of**: nothing can be written into what is not drawn. `HELD:`
  counts them, for each arm.
- **Whether the head's palette is shared with the shadows** [open]: the log says `SHARED` and then leaves it alone.

## 7. Cost

[live, run72] about 1 ms a frame on the submitting threads (at most 1.03 ms). [offline, the made-up game at 110 fps] 0.6 ms a frame
there, and 0.9 ms a second in Present (at most 3.4 ms in one call, with six copies of the test at once). The snapshot thread wakes
about 3000 times a second for a few microseconds, and the VRIK body's `at pose` thread runs beside it. The `write:` line has the
numbers of a run.

## 8. run62: why the arms were found and not written

What the log of the first live run shows **[live]**, and what is done about it.

1. **The finder read past the end of the tables.** It looked at 16 descriptors from each table's start. The game puts one
   draw's table right behind the last one's, so it read the next draws' buffers. A full-screen triangle of 3 vertices
   was said to use the AC's legs, at descriptor 13; one lone matrix was "used by 3315 draws" at descriptor 12. The real
   places are root table 1, descriptor 1, and descriptor 2 for the gun. *Now: the root signature gives the table's size.*
2. **A draw kept only four palettes.** The false ones pushed the real ones out: the palettes tried per frame fell from
   7.6 to 2.4 within ten seconds, whatever the speed. That is the point at 11:56:42 where the arms stopped being
   written. *Now: only palettes that may be written are kept, eight a draw, and a place that holds something else three
   times is dropped.*
3. **Those false ones were counted as "no snapshot fits" and as a flicker**, so the numbers in that log do not say how
   often a real palette failed. *Now: told apart.*
4. **The arms themselves were never written, not once.** An entry that two bones fit held its whole palette back until the
   movement told them apart. The wrist and its twist helper (`L_HandTwist`), the forearm and the elbow's, the spine and
   its links always move as one in the game, and the VRIK body moves only one of them. What was written were 7 entries:
   the gun in the right hand. *Now: the bind or the bone line decides, and nothing waits.*

**run67: the arms never came on (b19aaba), and nothing was drawn wrong.** What held them back, from its log, and what is done
about it now. Offline only: how it looks in the headset is not known yet.

- **Buffers in the GPU's own memory at the places of the player's palettes.** Two draws a frame, of any of the parts, had something
  there that could not be written, and one refusal starts the count of whole frames again. Now it is asked whose they are first: what
  no copy filled for this frame is no palette, and what a copy filled is held against the AC like any other. That those buffers were
  not the player's is a reading of the log (every palette found in run62, run63 and run67 was in upload memory), not proven [open]. The
  log counts both: `buffers in the GPU's own memory ... none of them` and `its copy already submitted`. A palette of the player's that
  is copied is written at the copy's source, from the second time that copy is seen.
- **The arms' palette was forgotten for one finger** that lay on none of its bones (a closed hand opens). Such a finger now goes along
  with its hand and keeps the bend the game gives it.
- **A part whose bones are not all known was waited for for ever.** Now it is learned again after 180 frames, and what follows
  nothing for the third time is carried with the entry beside it.
- **One or two matrices** (where a weapon's model stands) do not hold the body back. They are written when they are the player's.
  Left to the game: nothing is seen where the shader reads the bones; a loose rigid piece would stay at the game's arm [open].
- **What an older frame left in the ring** behind a shorter palette (`a run ... behind the palette its draw reads`) no longer takes the
  body off; the third time it is wrong it is let be.
- **A weapon's list submitted before the arms'**: the place is read ahead, from the arms' palettes as they were recorded.
- **Another mech's gun** is told by the hand that holds ours: no further from it than it ever is.

`palette_sortie_selftest` is made like run67 since (copies submitted first, constants in the GPU's memory at the same draws, a hand
that opens, another mech with the same gun): on b19aaba's code the arms never came on in 3 copies of 3.

**Drawn a frame behind the camera writes.** The place of the AC is a camera write's, and the game may draw with an older one than
the newest. Two things made that wrong, by up to 3 m at 229 m/s in the self-test (every frame drawn behind, 4 copies of 4):

- A frame in which a part stands at an older write no longer takes the newest one for the place. The arms' palettes of the frame are
  recorded by the time its first list is submitted: they are read ahead and say which write it is, also when it is the last frame's
  once more. When they do not, a weapon's own bones say it.
- How many writes behind it draws is learned from the camera writes alone, from two frames in a row, and only while no other write is
  as near. Of an AC that stands, an old snapshot fits as well as the drawn one, and gave the hands of another frame.

Whether the game ever changes between the two is not known [open]. If it does, `the AC's place in them was not certain` counts up.

Where it changes while the AC stands, pose and place are the same in both frames and nothing drawn tells them apart: the hands are
the next frame's, a hundredth of a second ahead, until the AC moves. (That was the live self-test's failure that came and went with
the same numbers, 60 of 900 a little off: it stands 30 frames of every 110, and the change fell into them or not.)

**One frame of the game's arms is a flash** (run69, with the arms written into the pose: seen by the player and in the video). So a
frame that is not certain is no longer given back whole: at most the parts in the lists that are not certain stay the game's. The
self-test counts it as a flash when the player's arms go to the game's, all or some, and come back within ten frames, and wants none.

**Which of several builds at once broke** (12-22, 16:12: 17 compilers beside six copies of the sortie):

- A bone that every snapshot at hand shows in one place was taken for a still one. The skeleton's `Root` leans when the AC sets off, and
  a starved thread has only snapshots of it standing: the first frames were nobody's. A bone seen moving 24 times is never still again.
- A finger learned at a wrong moment was drawn with that bend for as long as no exact snapshot came. The fingers are now written by the
  entry of their own hand, both as the frame has them: neither their names nor their bends have to be known. (Not where the answer bends
  the fingers itself: `fingers on` in `rubiconvr_vrik.txt`.)
- Of two guns of one make that lie in the arm's reach in one frame, the one nearer to where a pose has it is the player's.
- The body does not wait long for the head's palette any more (240 whole frames, was 900): in run67 it was never found. Until it is,
  the head stays the game's on the player's shoulders. In the first person that is its shadow. It joins when it is known.

**The line to read after a run:** `palette: FRAMES:`, each second: the frames with the player's arms, the game's, some of both, and
the flashes, each with how long before the line it was, how many frames it had and why. It counts what the palettes known say; a part
that was never found is not in it (`THE AC'S PALETTES` in the `learn` line says how many there are).

**Still open:**

- **A new AC while our threads are late.** With looks 5 to 40 ms late none of the snapshots is the drawn frame's, and nothing is proven:
  the arms are the pose write's until the threads are in time, and the palettes come on 2 to 8 seconds after that (the made-up game).
  Nothing learned that way is shown.

**What the made-up game cannot say** [open]: how the skeleton's `Root` moves under its `Master` in the game (the logs of run62 and
run63 tell the two apart, so one of them moves; the self-test bobs and leans `Root`), and in which order the game submits the
lists that draw the AC. If the arms never come on, the count `the AC's place in them was not certain` in the `ARMS:` line says
whether it is that.

**Not the cause:** the speed, and the age of the pose. Nearly every fit was from the newest snapshot, also at 41 m/s, and
none was "roughly". The misses were as many at a standstill.

**Not known from that log** [open]: whether an arm's palette fails to fit at 100 to 229 m/s. It would be written
either way now; the palette's own line says how far off it was.

**Is what was learned kept for the next start?** No. It would save the first seconds only, in which the pose write has the arms
anyway, and it would have to be checked by the same looks before anything is written.

## 9. run72: the player's body is in control the whole time

run72 was the first run in which the palettes wrote. It showed the game's arms for seconds, a hand without its gun and a gun without
its hand, and the wrist's sword never on the player's arm **[live]**. What its log says, and the rule since: *once they are on, the
palettes never end in the game's arms for a doubt.* Offline only: not seen in the headset yet.

**Why the gun was not there** (read from the log, the leaving out itself was not seen): in those seconds the gun's draws are missing,
about 44 a second and not 450, and the sword's are none. The game leaves out what its own arm has out of view, and the pose it asked
was its own, because the VRIK body's write was held back. So that write is never held any more.

| doubt | was | is |
|---|---|---|
| an entry does not lie on its bone (a collar's with a neighbour's name, until the first shot) | both arms off, learned again | it gets the bone it lies on, one of those that had moved alike, in that very frame; one that lies on none keeps its name: it is drawn at the player's bone anyway |
| a palette lies wrong frame after frame | off after 3 | it goes on being written; learned again only after 240 |
| many frames in which something fails | off after about 60 | stays on |
| the AC's place in a frame is not certain | the frame, or the lists that asked, left to the game | the place that is expected by the camera writes, or the way of the entry itself; corrected later in the frame when a palette says it |
| no solved arms for a frame | the game's | the last ones, for up to 5 s |
| a new AC in the middle of a frame | the rest of that frame the game's | the frame ends as it began, then learning starts; the pose write has the arms |
| a part found while they are on (or a mesh of a known part with no bones yet) | the game's until known | looked at again within 12 frames; until then the pose write's |
| a gun that slides at a shot, 5 cm against the hand | another mech's, so the game's | the player's: what is held is told by where the arm's palette has the bone that carries it (0.6 m, 60 degrees) |
| the frame before's bones | written as this frame's | that frame's arms (section 6), by the names the entries had in that frame |
| the legs' bones in a palette about to be written | off | off, and the pose write has the arms |

**What a hand holds goes with the hand.** A palette with three bones at most, all of the upper body, is a held part. It is written
by the arms' own bones: each entry keeps its place against the bone that carries it as the game drew both, the recoil and all.
Once it is proven no movement of its own makes it another's.

**Learning with a second writer in the pose.** Snapshots show now the player's arms, now the game's. So a palette is learned in two
steps: roughly, from the snapshots of about that time, until the arms' palette is known well enough to say which snapshot *is* the
drawn frame's; then again from those frames alone. Only what came from the second step is proven and written. Where bones moved alike
all the time (the left and the right shoulder, the fingers of a closed hand) no look tells them apart. Then the order of the entries
does, which is the skeleton's **[live: run72's list of the arms' entries]**, and the first frame in which they part corrects the
name. (In that list one entry was out of order: #11 had the right collar's name between two bones of the left arm. It is the one the
arms were taken off for.) If the arms are not known after some
8 seconds of movement, all of it is thrown away and learned from the beginning.

**What it does not do:** the odd frames in which the game draws with its own pose and leaves the gun out (see `HELD:`); two guns of
one make, left and right, are told apart by the place only.
