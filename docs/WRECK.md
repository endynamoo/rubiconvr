# Enemies that come apart: their draws, their meshes

The owner, 2026-12-25: "implement mesh slicing like we have in genko", and "have the meshes of enemies be sliced with melee and explode into pieces
with gun shots [...] if we had pieces fly off the enemies that are their own mesh it would look even better".

The parts and what they tell each other: `src/wreck/WreckTypes.h`. This page is about the first question: which of the game's draws are an enemy's,
what is its mesh, and can it be drawn in pieces. A hook in the game's exe is not possible, so everything is read from its Direct3D 12 command lists.

Tags: **[live]** seen in our own run logs, **[static]** read in the exe on disk, **[offline]** proven by `enemy_mesh_selftest`, **[guess]** none of these.

**Status: `probe`, `copy` and `pieces` ran in the game on 2026-12-26 (runs 97 and 99, an AC in the test hangar): its 20 solid parts, 62,000 points, were read whole, each point hangs on ONE bone,
the bones are there as a draw is recorded (way a), the picture did not change, and a kill went by without a hitch. `break` joins it all and is self-tested only.**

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

**A crate is not a part.** Whatever stands near an enemy is as near to its feet as its own parts. So every metre an enemy goes it is asked which meshes went along and which
stayed where they were. Until a mesh has gone along once it is no part, where enemies of that kind were seen to move. Of one that never moves only this much is known: that the
same mesh is not drawn anywhere else, where nobody is. A single thing right beside a turret could be taken for a part of it [guess].

## The probe

`rubiconvr_wreck.txt` next to the game's exe, **there before the game starts** (the pipelines have to be noted as they are made). Its words are read again live.
It needs native stereo's hooks (`rubiconvr_native.txt`, as shipped).

| Word | |
|---|---|
| `probe` | looks and writes to the log; changes nothing |
| `copy` | ... and copies each kind's meshes out of the card's memory once, and says what they are |
| `range <m>` | how far off enemies are looked at, 200; the shipped words say 400: guns kill at that distance (run103) |
| `pieces` | the meshes and poses of the enemies near are kept ready, and one of them can be drawn in pieces (below). Needs no `probe`, and says little in the log |
| `way recorded\|submitted` | for tests: how a dead one's draws are told from others'. Without it what the draws themselves say decides |
| `off` | |

The file is shared: a line that begins with a word of the break, the motion or the watch on deaths is passed over here.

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

# A body taken, and drawn in pieces

```cpp
Body body;  TakeSay say;
Take(handle, &body, &say);          // alive or dead; say.poseMs: when that frame was; say.why when there is none
... Prepare, Break ...              // "The break and the motion", below
Show(broken, &why);                 // its draws are the pieces from the next frame on
Move(handle, rigid, n, age);        // every frame; age: the world's seconds since the death, by which the cuts cool
HowShown(handle);                   // in how many frames the game drew it for us, and when last
Drop(handle);                       // the game's again: Rose(), or an end. Drop(handle, true): its pieces are gone, its body stays hidden
```

From threads of ours, not from the game's: `Take` copies the meshes, `Show` builds and waits for a copy to the card, some milliseconds each. Without a `Move` for three seconds the
draws are the game's again, so `Move` has to go on in a pause too. A scene, a menu that ends the sortie, the player gone: everything is let go.

**Taken.** While an enemy is near, its meshes are copied out one by one and its poses are read some five times a second; once it is dead, in every frame. A pose counts only when it is whole: all
its draws of one frame, each with all its bones. An enemy must have been in sight for about a second. The same gun in both hands is two parts. [offline] to 0.13 mm.
The first pose from after a death is there some five frames later; until then `Take` gives the last one of the living, a fifth of a second old at most (`say.poseMs`). One that has been dead for more
than some twenty seconds is not followed any more.

## Drawn in pieces

**One draw stays one draw.** The game's shader moves each vertex by the rows of the palette that its joints name. So a piece needs no draw of its own: its vertices name rows of their own, and in
those rows stand the bones as they were at the death, moved with the piece. The vertices and indices are ours, on the card; the pipeline, the textures, the light, the shadows and the passes
are the game's (`PieceMesh.h`, `PieceSwap.h`).

- The rows go into the game's own buffer at the submit, as `render/Palette.*` does with the player's arms [live, run72]. It has room for more rows than the mesh uses: 38 of 64, 106 of 128,
  7 of 10 [live, run62]. A joint of one piece keeps its row; a joint of several gets a free one for each. When the room runs out, a piece's least used joints are folded into its main one: the
  vertices stay where they are.
- **The motion vectors:** the bones of the frame before are ours too, whether the game keeps that frame's buffer or copies them anew. In the very first frame they are the game's, but for the new rows.
- **Both eyes:** native stereo replays the same list with the same rows.
- **Both sides:** where the pipeline leaves out what is seen from behind, every triangle is there twice, once turned round. The light on such a back is that of its front.
- The body under them goes on burning and toppling in the game's own bones. The pieces do not.
- A new vertex is put where the cut made it, on its strongest bone alone.

**Whose is this draw?** Several enemies share the mesh. Two ways, and the draws themselves say which (`As the draw was recorded` in the probe's log):

| | when | how |
|---|---|---|
| (a) | the bones are there as the draw is recorded | they are read and held against where that body's bones were in the last frame. His: ours is recorded in its place. Another's: untouched |
| (b) | they come later | both are recorded, each under a condition (`SetPredication`); at the submit the bones say whose it is, and one of the two is let through. This way is right in either case, (a) is cheaper |

**When in doubt** the game's draw stays: bones not reachable, a pass not looked at yet (it is, in the next frame), a condition of the game's own in the list. A pass whose vertices are not the ones the
pieces were made of is left without that body.

## Our own painter

`WreckPass.*` (the card), `WreckDraw.*` (both finished eyes, beside the sword and the magazines, under them):

- **The faces of the cuts:** white-hot, orange, dark metal after some three seconds; the rim cools last. Hidden by the scene's depth.
- **The pieces, when the game does not draw that body in a frame**, from that very frame on: after the explosion, or where the game leaves it out because the place it died at is out of view. Plain
  metal with soot, in the colour the game showed the body in last: eight small patches of the picture are read back while it still does.

Not there: the game's textures on these pieces, a shadow of theirs, a glow around the hot faces, smooth edges.

## What is still open

| | |
|---|---|
| Are an enemy's bones bound as the player's, in three rows of world space | the probe. Any other form: `Take` never finds it whole |
| Are the places of the vertices plain floats | the probe. In a normalised format a new vertex may not fit: `Show` says so |
| A pass that reads other vertices (a shadow mesh of its own) | the probe's `passes`; the pieces would have no shadow |
| What the game puts there at the explosion | the probe. A wreck of the game's own beside our pieces would have to be left out as well |
| Another level of detail after the break | its draws are the game's: a whole body beside the pieces |

## Its cost

| The pieces, a frame | |
|---|---|
| on the recording threads | 2 microseconds a draw [offline]. An enemy AC may have 100 draws: 0.2 ms, spread over the threads |
| at the submits | 0.2 microseconds a draw way (a), 0.5 way (b), more with more bones |
| at Present | 0.002 ms |
| the card | that enemy's own draws, with twice the triangles |
| our painter | 0.014 ms an eye at 320 x 180 on this PC's card [offline]; the headset's size is not measured |

The probe: [offline, 270 draws a list, Windows' software device] 27 ns a call on the recording threads, 0.002 ms a frame at the submits, 0.01 ms a frame on our own thread. A
mission has some 20,000 calls a frame on up to eight threads, of which about half concern it: 0.2 to 0.5 ms a frame, spread over them [guess]. The log has the real number.

## In the code

`src/wreck/EnemyDraws.h` (matrices, whose, vertices; pure), `Roster.h` (who is in the world; pure), `EnemyMesh.cpp` (the module), `MeshCopy.cpp`; the calls come from
`render/ListMirror.h SetWreckEvent`, `render/NsProbe.cpp HkEcl`, `render/PresentHook.cpp`; the painter's from `render/NsReplay.cpp`. `effect/PipelineBook.*` keeps the input layouts.
`EnemyMesh.cpp` is one module in several files: `DrawsHeard.h` (what the game's threads keep), `PieceSwap.h` (draws made ours), `PiecesKept.h` and `EnemyStudy.h` (our own thread).

Self-tests, both with a made-up game on Windows' software device (`tests/wreck_rig.h`): `enemy_mesh_selftest` (the probe) and `enemy_pieces_selftest` (the body against the game's own mesh and bones;
the pictures and the motion of both eyes against the pieces drawn by themselves; the whole way from `Take` through the real break and motion to the cold faces). The second one with `--png <folder>`,
`--gpu` on this PC's card, `--debug` for our own lists under Direct3D's debug layer.

# Joined: `break`

`BreakUp.*` ties the parts together, on two threads of ours. The word `break` in `rubiconvr_wreck.txt` switches it on (and `pieces` and the watch on deaths with it).

- **While they live**, the maker learns each kind of mech once (`Prepare`, some 50 ms, below the game's priority).
- **At a kill of the pilot's** it waits for the first pose from after the death (160 ms at most; else the last one alive), breaks, and shows. [offline] 47 ms from the death to the pieces.
- **The mover** wakes with each of the game's frames and moves all that lies about by the world's own seconds: slowly in the slow motion, not at all in the pause menu.
- **Eight at once.** The oldest gives way. After `life` seconds the pieces sink away; while the game still draws that body it stays hidden.
- **AP again** (the test hangar's AC comes back): the game draws it whole at once. **Not in play** any more: everything is let go.
- **Left to the game**, with the reason in the log: killed by others, taller than `tallest` (120 m), not in sight when it died, a mesh that cannot be read.

**Whose draw is it, once more.** Small mechs share one mesh, and who is where lags a frame behind the draws. One that had just come beside a dead one was taken for it, for good. Now a claim has to be
possible (that character stands within its own height of there) and must not be better explained by somebody who lives; and a palette that we wrote in the last frame counts as ours only while what we wrote
still stands there (`WhichOf`, `OursThere` in `PieceSwap.h`).

The log: `breakup: learnt a mech while it lives`, `breakup: enemy X cut: 12 pieces in 4 bodies ...`, `... is left to the game: <why>`, `... pieces are gone after 22.0 s of the world`.

## What a mission taught (2026-12-26, the Wall and the dam)

In the AC test every enemy came apart; on the Wall 16 of 40, at the dam 18 of 38. The rest blew up in one piece, "not seen whole yet" or "not all read yet":

- **Houses were taken for parts.** What stands within reach of a mech is asked for its bones: what never changes by a bit, while others move, is built into the map; what is much larger than the mech is no part of it.
  Sparks and smoke are strips, and are not looked at at all: they had filled the table of draws.
- **One copy per part.** All parts of a model lie in the same buffers, so one copy now serves them all, and a mesh that nobody sees no longer blocks the next for two seconds. One that dies before everything is read
  comes apart as long as a quarter of it at most is missing.
- **A gun of the player's for the enemy's.** The same part hangs on several mechs. Once it is known where a mesh reads its bones, only those say whose a draw is.
- **The wrong place for its bones.** Beside a mesh's bones other numbers are bound that can look like bones. Now only bones near the mech count, and a place that has too few for the mesh is forgotten and looked for anew. Before, the
  mech's pose stood still from then on.
- **The lists were full** (Illegal Entry, run104: 24 of 39 came apart). A kind of enemy remembers 400 meshes, and those were the houses it had stood beside: nothing of a mech seen for the first time later on had room.
  What does not belong and is out of sight is let go of now, once a second, also while somebody has just died. And the constants behind a wall's one place in the world changed from frame to frame, so walls seemed
  alive: only bones are compared now.
- **Which place holds the bones** is the same for all draws with one root signature. Meshes with many bones say it for those with one, which had been told by the place in the world beside it.
- **Too far off.** Guns kill at 300 m; enemies were looked at up to 200 m. The shipped words say `range 400`.

With all of that the dam again (run105): 34 of 39; at least one of the other five is a metre-high thing of the mission that never stirs.

`enemy_pieces_selftest --many` runs only the crowded street and the mech of 36 parts, in ten seconds. It should pass every time: one run in two failed while the last two faults were in.

# The break and the motion

How a killed enemy's mesh comes apart, how the pieces move, and who says that somebody died. **Status: built and self-tested on a made-up mech; it has not run in
the game.** The tags are those of the top of this page.

| | |
|---|---|
| The sword | one clean cut through everything by the blade's real plane; a beat, then the top slides off along the cut and tips over; the legs stand a moment and buckle |
| ... straight down | the halves peel apart, each on the leg it has |
| A stab | it stays whole: a glowing hole where the blade went in and one where it came out. It stands a moment, sinks to its knees and falls over |
| A gun | limbs, torn halves of the torso and small plates fly away from the shot. A weak shot leaves part of it hanging together, and that part falls where it stood |

## For whoever joins it

```cpp
Prepared p;  Prepare(body, &p);                                   // when a mesh is captured, on our own thread (50 ms for 150,000 triangles)
deaths::Listen({&Died, &Rose});  deaths::Want(true);              // DeathWatchLive.h
// Died(d), with that moment's palettes in body:
breaker.Break(p, body, d, config, &broken, &say);                 // 1 to 12 ms; false: leave the enemy to the game
deaths::GroundNear(body.origin, 60, &patch.at);                   // GroundTrail.h; the patch must live as long as the motion
motion.Begin(broken, d, body.origin, config, &GroundPatch::Fn, &patch);
// each frame:
motion.Step(seconds * deaths::WorldSpeed());                      // 0 in a pause
draw piece i at motion.Now()[i];  if (motion.Over()) let go;
```

- A new vertex is mixed from its two ends' **posed** places at the death, not the bind pose's; its ends may be earlier new ones (a torso torn twice).
- Draw the pieces **from both sides**: most shells are open at the back.
- A cut's faces lie in `Broken::caps`, with each point's distance to the rim (`Cap::edge`: the rim is brightest). `Cap::wound` is a stab's hole, 3 cm off the hull.
- `Rose(handle)`: one we called dead has AP again. Let the game draw it at once.
- `Broken::pieces` with the same `Piece::body` hang together by `Broken::joints`. That is the motion's business only.

## The break

`ShellPrep.h` learns what it can while the enemy lives, `Break.h` does the rest at the death, `CapFill.h` closes the cut.

**A mech is not one skin.** It is hundreds of hard shells, stuck into each other or laid over one another, many open at the back. Cut by its connections alone it falls into
forty loose plates. So what hangs together is decided by touch: two shells touch where both have surface in one cube of about 5 cm, in the **bind** pose, where no arm
rests on a hip. After the cut a touch counts only where both sides of it are on the same side of the blade. Then shells of one bone side by side are one (a chest's front and
back plate), and what is too small for a piece goes with its nearest. A waist cut gives the trunk, the legs, and the hands that hung below the blade.

**Bones without names.** Each draw has a palette of its own. Rows with the same matrix are one bone, whatever draw they are in. When most of a palette is the same (nothing is
bent), the row's number is all there is; and what follows one matrix in two places, like both feet of one that stands straight, is two bones.

**Limbs.** Each part is then divided at its bones, small ones with their neighbour, into 12 pieces at most with joints between them: hips, knees, shoulders, elbows.

**The faces.** A line the plane draws through a shell often does not close. Nothing asks whether it does: every triangle of the plane asks how far all lines together go round it
(the generalized winding number, [Jacobson and others, 2013](https://igl.ethz.ch/projects/winding-number/)), and more than half round is metal. So closed shells fill, shells in shells
fill once, a hollow wall stays hollow, a bent plate alone gets a face as deep as it is bent, and a chest made of a front and a back plate is closed between them. A sheet that is hardly
bent stays a sheet. `BreakReport` counts each kind.

**A graze.** The smaller side of a cut has at least 12 % of the surface (`least`): a blade that only touched a shoulder is brought nearer to the middle, and the log's `moved` says how far.

**Bad input** (an index out of range, a place that is no number, weights that do not add up) is left out and counted. A bone that is nowhere at the death: nothing is broken.

## The motion

`PieceMotion.h`: rigid bodies in steps of 1/240 s of the **world's** time, whatever the frame rate; shown is what lies between the last two steps. The same death falls the same way
at 30 and at 144 frames. Real gravity: something eight metres high falls slowly to the eye. The two faces of a clean cut lie on each other with little friction; other pieces meet box against
box once they have been apart. Everything lies still within 7 s, and sinks away after 20.

## The ground

We do not have the game's collision.

| Way | | |
|---|---|---|
| The enemy's own feet, flat | solid for one that stood | built in, without a `GroundFn` |
| Where anybody stood: the game says of each character how long ago it was on the ground (physics `+0x248`, `+0x271`) and where | [live] for the player's AC, [guess] that it is as good for enemies: the same class | `GroundTrail.h`: slopes and steps that somebody walked on, the ground under one shot down in the air |
| The scene's depth, read back a frame late | later | everything in view, walls too; needs a small copy on the card |
| The game's own rays | not from our threads (PHYSICAL-WORLD.md 1.1) | would need a place on the game's thread |
| Havok's shapes read out of memory | not worth it | the map's compressed meshes would have to be decoded |

One that dies in the air over ground nobody knows falls out of sight.

## Who died

`DeathWatch.h` (the rule), `DeathWatch.cpp` (the thread): in play each character near is looked at every 12 ms, about twenty small guarded reads each; nothing is written.

In Hybrid mode (docs/HYBRID.md) there is no sword of ours. A death counts as the sword's there when a melee weapon's trigger was pulled within the last 1.8 s and the enemy's hull was within
18 m of the player, and no gun was fired within the last 2 s. If one was, the blow must have taken a twentieth of its AP: the pulse blade's strike takes 836 of an AC's 11250, a rifle's bullet 31 to 93 [live, run108].
Until run108 a tenth was asked for in any case; so no AC could ever be cut, and one killed by the last strike burst. The game's own swing has no plane we know: the cut is level, a little aslant, one way or the other
by the enemy's number.

| | |
|---|---|
| Dead | no AP, or the game's "it is to die" bit, and it was seen alive before |
| By the sword | the sword's hits say so (`blade::hits::LastKilled`). Its plane: the slash's own, a frame after the touch; 60 ms later the blade's own turning |
| By a gun | who hit it last (`+0x310`) is the player, and the sword says nothing. The way: the gun's ray when it points at the enemy, else from the gun to the enemy |
| By others, an ally, a boss between two halves of its fight | `By::Other`: nothing is broken |
| How strong | the largest loss of the last second against its whole AP: a rifle on an AC 0.4, a bazooka 0.7, a small machine by one shot 1 |

Not told apart: in Hybrid mode a gun's bullet that kills in the same two seconds as the game's own sword strikes.

## The words

In `rubiconvr_wreck.txt`, read by `ParsePieces` (`PieceConfig.h`). `deaths`: each death in the log.

| Word | Default | |
|---|---|---|
| `stab fold\|tear\|burst` | fold | what a deadly stab does; `tear`: it breaks in two at the wound |
| `parts`, `crumb`, `least` | 8, 0.012, 0.12 | a cut: parts at most; a smaller share goes with its neighbour; the smaller side's share at least |
| `limb`, `limbs` | 0.022, 12 | a bone with less goes with the next; pieces at most |
| `chunks`, `plates`, `rough` | 14, 20, 0.05 | a gun's kill at full strength; how rough a tear is |
| `fold` | 0 | a shot weaker than this leaves it whole, and it folds and falls |
| `hole` | 0.32 | m, a stab's |
| `beat`, `slip`, `apart` | 0.07, 2.1, 0.35 | s, m/s, m/s: the sword's moment |
| `stand`, `give`, `nudge` | 0.75, 0.35, 0.7 | s until the legs go, s for a joint to give way, m/s |
| `burst`, `up`, `along`, `torso`, `spin` | 8.5, 0.55, 0.75, 0.35, 5 | m/s; shares of it; rad/s |
| `keep` | 0.75 | of its own speed when it died |
| `gravity`, `friction`, `hot`, `bounce`, `stiff`, `bend`, `snap` | 9.81, 0.65, 0.1, 0.18, 2.5, 75, 9 | `hot`: friction on the fresh cut; `snap`: m/s, landing so hard a limb comes off |
| `life`, `sink` | 20, 2 | s |

## Measured

[offline, Release, this machine with other builds running]

| | |
|---|---|
| Preparing, once a mesh | 21 ms at 21,000 triangles, 51 at 163,000; 54 at 132,000 in 4,092 shells |
| A sword's cut | 1 to 2 ms at 21,000, 3 to 10 at 163,000, 5 to 11 with 4,092 shells |
| A gun's kill | 2 to 3, 7 to 9, 10 to 13 ms |
| The motion, 12 to 34 pieces | 0.020 to 0.030 ms a frame at 72 a second while they move, 0.1 at the most; then nothing |

Self-tests: `wreck_break_selftest`, `wreck_motion_selftest`, `death_watch_selftest`. The first two draw contact sheets with `--png <folder>`, on a made-up mech
(`tests/wreck_test_mech.h`), and measure with `--time`.

## The live test

1. `rubiconvr_wreck.txt` with the word `deaths`. Kill an MT with the sword across, one with a stab, one with the rifle, one with a rocket; an AC the same.
2. For each the log must have one line within 100 ms: `deaths: enemy ... by the sword, told 24 ms after it was seen: ... its plane known`, `by a gun of the player's`. Let an ally or a wall
   kill one: `by others`.
3. `... has AP again`: note which enemy that was.
4. One shot out of the air: `in the air` at the end of the line.
