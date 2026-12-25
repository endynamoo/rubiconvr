# Enemies that come apart: their draws, their meshes

The owner, 2026-12-25: "implement mesh slicing like we have in genko", and "have the meshes of enemies be sliced with melee and explode into pieces
with gun shots [...] if we had pieces fly off the enemies that are their own mesh it would look even better".

The parts and what they tell each other: `src/wreck/WreckTypes.h`. This page is about the first question: which of the game's draws are an enemy's,
what is its mesh, and can it be drawn in pieces. A hook in the game's exe is not possible, so everything is read from its Direct3D 12 command lists.

Tags: **[live]** seen in our own run logs, **[static]** read in the exe on disk, **[offline]** proven by `enemy_mesh_selftest`, **[guess]** none of these.

**Status: stage 1, a read-only probe, is built and self-tested. It has not run in the game yet.** Nothing is cut or drawn.

## What is known

| | |
|---|---|
| The player's AC: each part is one or more indexed draws with an index buffer of its own (`first 0`), 38 to 106 bones | [live, run62] |
| Its bones: a constant buffer in upload memory, new each frame, at root table 1, descriptor 1 (a gun: 2), 3x4, every 0x30 bytes, world space | [live, run62, run67, run72] |
| The same buffer serves the shadows, the depth and the view, in both eyes | [live] |
| An enemy with the same part has the same mesh and the same draw; its bones lie elsewhere | [live, run62: "another AC's"] |
| An enemy's bones are bound the same way | [guess] the probe says it |
| The vertices' form | not known: the probe says it from the pipeline's input layout |
| A dead enemy stays whole for about 3 s (an MT) or longer (an AC), burning, then the explosion | [live, footage of run96] |
| What the game draws after that | not known: the probe says it |

## Whose a draw is

An entry of the bones is *inverse bind x bone x world*. Where nothing is bent, its place is the enemy's feet; a limb turned about its joint takes it aside,
by at most the body's own size. So a draw belongs to the character its entries' places lie nearest to, of all characters in the world with the player's AC among
them (`EnemyDraws.h WhoseAre`, `Roster.h`). The first entry must be in reach: behind a short run the ring still has what an earlier frame left [offline].

What this cannot tell apart [guess]: two enemies of one kind that stand in one another. For a kill that does not matter much.

## The probe

`rubiconvr_wreck.txt` next to the game's exe, **there before the game starts** (the pipelines have to be noted as they are made). Its words are read again live.
It needs native stereo's hooks (`rubiconvr_native.txt`, as shipped).

| Word | |
|---|---|
| `probe` | looks and writes to the log; changes nothing |
| `copy` | ... and copies each kind's meshes out of the card's memory once, and says what they are |
| `range <m>` | how far off enemies are looked at, 200 |
| `off` | |

**How it looks.** The recording threads note a few draws a frame: up to 64 of meshes not known, 700 of meshes known to be an enemy's (in 3 frames of 16; in every frame
while a dead one is watched). At the submit the first bytes of their constants are copied out of upload memory. Our own thread says whose they are. No enemy
within range: it returns at once.

**The copy** (`MeshCopy.h`). A draw names its buffers by address only, and the game may free a buffer as soon as its own fence for the frame has passed. So
our copy goes in front of the very lists that draw the mesh, in the same submit: they still need the buffers, so they are there. A small compute shader reads them by
address. No resource of the game's is touched or held.

### Reading the log

| Line | Says |
|---|---|
| `wreck: KIND 2: class +0x3833BB8, AP 470 ...: 7 meshes, 31.0 draws a frame` | one kind of enemy, after some 3 s near one |
| `2.1: IB ... count ... first ... base ...` | its first mesh: the draw, the buffers and where they are, how far its enemy went with it. 0 m: it stood still, so the mesh may be something beside it |
| `bones: root table 1, descriptor 1 (3072 bytes): 38 x 3x4 ..., 0.0 to 1.2 m from its feet; ... descriptor 2 ... (the frame before's in 40 of 40)` | where its bones are, and where the last frame's are (the motion vectors') |
| `As the draw was recorded they were there in 300, not yet in 0, bound elsewhere in 0` | **decides the way of drawing.** All there: a draw can be told to be an enemy's as it is recorded, left out, and others recorded in its place. Not yet: only the bones themselves can be changed, at the submit |
| `passes: ...` | the targets it is drawn into, and with which shaders |
| `vertex: POSITION0 float3 @0:0, ...` | slot and offset of each part of a vertex |
| `COPIED 2.1: 5400 vertices, ...; bones to 37 of 38, weights whole in 100.0 %; drawn from its feet (...) to (...)` | right when the last box is about as high as the enemy is |
| `DEATH of ...`, then `AFTER THE DEATH of ...` 7 to 20 s later | how long each of its meshes went on, and what new ones appeared at its place |
| `cost a frame: ...` | every 30 s |

### If there is no KIND line

| The `cost` line says | It means |
|---|---|
| 0 enemies near | nobody within range, or the bridge does not find them |
| most looked at had no constants to read | the bones are in the card's own memory, or bound through a buffer view (SRV): the next look has to be there |
| all had constants, none was an enemy's | another form than a matrix, or not in world space |

### The live test

1. `rubiconvr_wreck.txt` with the one word `probe` before the start. Native stereo as always.
2. A mission with MTs. Stay within 200 m of a few of them for 10 s, some of them moving.
3. Kill one by the sword and one by a gun. After each stay within sight for 20 s: the report comes that late.
4. The same with an AC, in the test hangar or an arena.
5. Add the word `copy` to the file while the game runs. 20 s near the same kinds of enemies.

## Its cost

[offline, 270 draws a list, Windows' software device] 27 ns a call on the recording threads, 0.002 ms a frame at the submits, 0.01 ms a frame on our own thread. A
mission has some 20,000 calls a frame on up to eight threads, of which about half concern it: 0.2 to 0.5 ms a frame, spread over them [guess]. The log has the real number.

## In the code

`src/wreck/EnemyDraws.h` (matrices, whose, vertices; pure), `Roster.h` (who is in the world; pure), `EnemyMesh.cpp` (the module), `MeshCopy.cpp`; the calls come from
`render/ListMirror.h SetWreckEvent`, `render/NsProbe.cpp HkEcl`, `render/PresentHook.cpp`. `effect/PipelineBook.*` keeps the input layouts. Self-test:
`enemy_mesh_selftest`, with a made-up game on Windows' software device (`tests/wreck_rig.h`).
