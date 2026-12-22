# The head's true transform

The owner, 2026-12-22, in the headset: the camera "keeps disconnecting" from the AC's head; "can't we grab
the vector of its space and just hand that to our camera?" That is: the head bone's own world transform
(position and orientation) from the game each frame, handed to the camera as it is.

**Short answer.** Yes, and the mod already had the numbers. The moving pose it found is real and was read
correctly. What was wrong is how it was put into the world: on the wrong origin (6 m too high, and a frame
or two of travel away from the body), and without the AC's rotation (so every bone landed on the AC's
vertical axis). The head file's new `source` word chooses the head on the character's own matrix
instead. **Built and self-tested; not run in the game yet.**

Code: `src/body/BodyPose.h` (hkaPose's stale bones, the character's matrix), `src/body/BodyFind.h`
(`ReadPoseBone`, `ReadHead`), `src/body/HeadXf.h` (the sources, the scan of a draw's constants, the
tracker; pure) and `HeadXf.cpp` (its thread, the probe's log), the anchor thread in `src/body/AcEyes.cpp`,
the looks in `src/render/DrawHide.cpp`. Self-test: `head_xf_selftest`, and checks in `cam_config_selftest`.

## 1. What the "moving pose" array is

Logs read: `D:\RubiconVR-recordings\run32\rubiconvr_body_probe.log` (the walk, the skeletons, the pose
candidates, the bone lines), `run41\rubiconvr_head_probe.log` (the part entities),
`run33\rubiconvr_place_camrig.log` and `rubiconvr_place_havok.log`, the `cam:`, `drawhide:` and `facing
live:` lines of runs 41 to 48, and run51's `vrik: probe:` lines.

| Fact | Evidence |
|---|---|
| The object at PlayerIns `+0x58 +0x120 +0xA0` is a Havok **hkaPose**: skeleton pointer `+0x60`, local pose `+0x68`, model pose `+0x78`, bone flags `+0x88`, then the two sync bytes | run32: two candidates of 133 bones 0x10 apart, `+0x68` "local (42/83 at rest length, 81/83 at rest offset)" and `+0x78` "hierarchical (81/83 at rest length, 0/83 at rest offset)"; run51: `+0x60` IS the skeleton, `+0x88` an array of 133 words `0x0 x125 0x1 x8`, "then two bytes 1, 0" |
| `+0x78` is the pose in **model space** (the character's own frame), read with the right stride and fields | run32's heights above the origin, moving against rest: Pelvis 5.68 / 6.65, Spine1 7.10 / 8.07, Neck 8.37 / 9.34, Head 8.60 / 9.57: the same spine lengths (1.42, 1.27, 0.23), the whole body 0.97 m lower (knees bent), the hands 1.8 m lower (arms down from the rest pose). run51: local composed up the parents equals model for 133 of 133 bones (worst 0.0000 m); the arms are a proper skeleton (`L_UpperArm (2.309, 8.518, 0.405)`, `L_ForeArm (3.147, 6.140, 1.014)`, mirrored on the right) |
| The log's "every bone has the AC's x and z" came from **our placement**, not from the array | `BodyPlace.h PlaceModelPoint`: with no rotation known it keeps only the point's height. The placement was PlayerIns +0x5F0 with no rotation (run32: `turn: ... still looking` to the end). `head_xf_selftest` rebuilds run32's line `Head=(-2.31,14.60,-108.13) ... AC at (-2.31,6.00,-108.13)` from a model-space head and that function |
| The heights' 0.3 m rise and fall is the **animation** (the walk cycle, the boost's crouch, a landing) | the spine lengths stay constant while the whole body moves; run51: clavicles from y 8.85 (standing) to 7.2 (boosting), leaning 0.7 m forward |

Not enough bones were dumped in run32 to compose the local array offline (eight world positions, no raw
transforms); run51's live comparison (133 of 133) settles it.

## 2. What was wrong: the placement

**a. The origin was 6 m too high.** PlayerIns +0x5F0 is not the model's origin. The physics module's
position (`[[[[chr+0x80]+0x10]+0x320]+0x68]+0x60`, the one the game builds the character's world matrix from,
AC-PLACE-CAMRIG 2) is exactly **6.00 m lower in all 1169 samples of run33** (`AC at (87.41, 0.00, 54.54) ...
PlayerIns +0x5F0 (87.41, 6.00, 54.54), 6.000 m apart`): at the feet, on the AC test's floor at y 0. Model-space
heights were added on top of +0x5F0, so the eyes sat at 15.6 (rest) or 14 to 14.8 (pose) while the head is at 8
to 9.6. Cross-checks: run41's head part box (the `CSModelDispEntity(HD_M_4010)` at `+0x40`/`+0x50`) is
(181.34, 8.62, -201.49)..(183.19, 10.27, -199.48) around an AC standing at +0x5F0 (182.19, 6.00, -200.40): the
rest head on an origin 6 m lower (y 9.57) is inside it, the anchor of that moment (y 15.73) is 5.5 m above
it; run33's Havok bodies of the AC lie between y 4.2 and 9.3; run48's head hide found no drawn matrix within
1.2 m of the anchor (the nearest, 1.11 to 1.16 m, was the camera itself one `eye_up` below it), and one draw's
matrix 13.61 m from it: the character's root, at the feet. The owner's hand correction says the same:
`eye_up -6.0`, "good now".

**b. +0x5F0 is also a frame or two of travel away from the body.** Standing, +0x5F0 is straight above the
physics position (0.00 m aside in 1110 samples). Boosting at 85 to 89 m/s it is 1.2 to 2.1 m aside of it
(13 to 23 ms of travel), in reads a few microseconds apart. An anchor on +0x5F0 therefore slides against the
drawn body whenever the speed changes: the owner's "over time the camera disconnects from the head bone".
(51bfe59 already moved the anchor onto the camera rig's latched copy of the physics position, follow camera
`+0x160`, plus a slowly followed offset to +0x5F0.)

**c. No rotation.** The placement had none, so the head's horizontal offset in the model (it leans up to
0.7 m ahead when boosting) and the tilt of the body were dropped: the camera stayed on the vertical axis while
the head moved off it. The owner's `eye_forward 0.5` is that offset, fixed by hand for one stance.

**d. The front.** The model's front is its **-Z**: the hands, fingers and weapons point there (run51: fingers
(0.25, -0.39, -0.88), `L_Weapon_00` z -1.5 to -2.7 with the elbows at z +0.5 to +1.1), and its left side is
+X. The physics quaternion turns the model as it is, so the AC's front in the world is that quaternion's
-Z. Its +Z (the `physics` yaw of the `facing live:` lines) is the AC's back: 167 to 200 degrees from the
chase camera's yaw in every line of run51 (`physics -93, chrcam 85`; `92 / 274`; `56 / 216`). This is the
"180 degrees in one of our frames" of runs 33 and 35. Nothing needs flipping when the model is placed by the
quaternion itself; only a yaw taken from the quaternion's +Z does (`HeadXf.h FrontOf`).

**The correct read:**

```
character matrix C = (the rig's latched place, else the physics position ; the physics quaternion)
head in the world  = C x (the head bone's model-space transform)        position AND orientation
```

## 3. hkaPose fills its model pose lazily

Havok's public `hkaPose.h`: each bone has a flag word; `F_BONE_LOCAL_DIRTY = 1`, `F_BONE_MODEL_DIRTY = 2`. A
bone whose model transform has not been recomputed since its local one changed keeps an **old** value in the
model array and carries the model-dirty bit. Read from another thread, the model array's entry alone can be
this frame's head in one read and an older frame's in the next. run51's snapshot shows the game's pose in
sync when it was looked at (flags `0x0 x125 0x1 x8`, both arrays equal), so this is a guard, not a found
fault.

`ReadPoseBone` reads the three hkArrays in one read; when the bone's flag says its model entry is stale and
the local array is there, the bone is composed from the nearest in-sync ancestor down (`PoseBoneModel`, what
Havok itself does on demand); when the neighbours are not what an hkaPose has (another count, words that are
not flags), the model entry is used as before, and the probe's line says which happened.

## 4. Where the renderer's own matrices are

In this engine family a skinned draw gets its bone matrices from a palette the engine uploads per model, and
a rigid part gets one world matrix. Our D3D12 layer sees those uploads: the list mirror's detours tell
`DrawHide.cpp` what each draw binds, and the probe's mapping of the game's upload memory lets it read those
constants when the draw is recorded. A matrix found there is the transform the frame **is being drawn with**:
no timing error at all, which is the ideal source for a VR camera.

What the logs say so far: run48's `drawhide: learn` lines show rigid matrices in root-table CBVs at `+0x140`
(column vectors) and `+0x2D0` (three rows), and one 13.61 m from the old anchor, at the AC's feet: the
character's root matrix. No matrix was within 1.2 m of the old anchor, which is now explained (it was 6 m above
the head). Whether the head part is drawn with its own world matrix or skinned from the root with a palette
is open (HEAD-HIDE 9, question 2); the probe below looks for both:

- a rigid matrix whose **translation** is within 3 m of a head candidate ("as a world matrix");
- a rigid matrix that moves the **rest pose's head** to within 1 m of one ("applied to the rest head"): a
  skinning matrix of the head bone lands exactly on the animated head; the model's own matrix lands on the
  rest head;
- the matrix at the character's origin ("the character's root"), for the timing: is the body drawn where the
  physics position, the rig's latched place or neither says.

Limits: the first 4 KB of each root CBV and of the first four CBVs of each root table are read (a palette in a
structured buffer or past 4 KB is not seen); draws that are not `DrawIndexedInstanced` are not looked at.

**The camera cannot use this frame's draw directly**: the camera is written before the frame is recorded.
`source draw` therefore takes the drawn head **relative to the character's matrix** of the frame it was drawn
in and places it on this frame's matrix. A constant lag between our read and the drawn frame cancels out
(the relative transform carries it); what is left is one frame of the animation's own change. Writing the
view constants at record time (as native stereo's replay does for the right eye) would remove that too: later
work, if the probe shows it matters.

## 5. The head file's `source` word

In `rubiconvr_cam_head.txt` (re-read live), with `anchor ac`:

| Word | The anchor bone | Offsets |
|---|---|---|
| `source rest` (the default) | the rest pose on +0x5F0, height only: **as before**, 6 m high | the owner's `eye_up -6.0`, `eye_forward 0.5` |
| `source body` | the rest pose's head on the character's matrix: the real place, **steady** (no animation), turning and leaning with the AC | `eye_up 0`, `eye_forward 0` (the rest head is 0.11 m ahead of the origin, so `eye_forward 0.4` matches today's view) |
| `source pose` | the moving pose's head on the character's matrix: the **animated** head (it bobs with the walk and drops about a metre in the boost) | 0 |
| `source draw` | the drawn head (section 4); while none is tracked: pose, then body | 0 |

Every source but `rest` falls back to `rest` when the character's matrix cannot be read. The anchor carries
which was used (`Anchor::used`) and the bone's world orientation (`hasBoneRot`, `boneX/Y/Z`); the view's yaw
still comes from the facing, as before. Which of the bone's axes is its front is in the probe's `axes` line
(not assumed). A change of the source in use is one `headxf:` line in `rubiconvr.log`.

The default stays `rest` so nothing moves under the owner's tuned offsets. `body` is the steady one to move
to; `pose` is the raw animated head.

No game memory is read on the camera watcher's path: the anchor thread reads (one more guarded read for the
pose's three arrays, one for the bone; the whole pose only when the bone is stale), and the tracker's thread
reads the head part's entity for the probe.

## 6. The probe: `rubiconvr_head_xf.txt`

An empty file next to the game's exe (checked every 250 ms), read-only. It needs `anchor ac` in the head file
(the anchor thread does the reads, once per game frame) and, for the `draw` lines, native stereo's hooks.
`rubiconvr_head_xf.log` gets, once a second:

```
heads: 'Head' | origin (physics +0x60) (x,y,z), the AC's front (its -Z) yaw D; +0x5F0 = origin + (dx,dy,dz); the rig's latched place = origin + (dx,dy,dz) | speed S m/s | camera source rest, using the rest pose on +0x5F0 (height only)
heads: rest(today) (x,y,z) | pose(today) (x,y,z) | rest(chr) (x,y,z) | pose(chr) (x,y,z) model (x,y,z) [the model array's entry (in sync by its flag); 0 of the pose's bones stale; its flags 0x0] | head part box centre (x,y,z) size (sx,sy,sz)
heads: the pose head's axes in the world: X (..) yaw D | Y (..) yaw D | Z (..) yaw D (the AC's front: yaw D)
steady: std-dev of the frame-to-frame step while moving (m; - = under 2 steps): the pose's head in model space J (n steps) | +0x5F0 against the physics position J, wander W (n steps) | the rig's latched place against the physics position J, wander W (n steps) | the head part's box centre against the pose head J, wander W (n steps), on average (x,y,z) from it in the AC's axes | N reads
draws: looking; L looks, M matrices near a head, D samples dropped this second; P live places, the nearest K (...):
draw #1 (THE CAMERA'S with source draw): IB 0x.. count N first F, table 1 CBV 0 +0x140 cols, as a world matrix: at (x,y,z); F frames (f this second); xK draws at this place | from pose (x,y,z) D m wander W step J / (x,y,z) wander W step J (n steps) | from rest(chr) ... | from rest(today) ...
draws: the drawn head for `source draw`: table 1 CBV 0 +0x140 cols as a world matrix, (x,y,z) in the AC's axes from its origin
part: HD_M_4010's matrices within 3 m of a head candidate: +0x2D0 rows (x,y,z) D m from the pose head
```

- `today` = on +0x5F0, height only (`source rest`); `chr` = on the character's matrix (`rest(chr)` is `source
  body`, `pose(chr)` is `source pose`).
- Each `from`: the drawn matrix's mean offset from that memory source in the AC's own axes (x, up, z; the
  front is -z), how far the offset wanders (its standard deviation) and the standard deviation of its
  frame-to-frame step while the AC moves (over 2 m/s). Before the `/`: against our read made just before the
  draw was recorded; after it: against the read before that.
- The head part's box is the entity's own (`m_aabbExporter`), its matrices the rigid ones in its `+0x280`
  to `+0x680`.

How to read it:

| The log shows | Meaning |
|---|---|
| `+0x5F0 = origin + (0.00,6.00,0.00)` standing, a metre or two aside when boosting; with a target it is the target's point ([LOCK-ON.md](LOCK-ON.md)) | section 2a and 2b, live |
| a draw `from pose` about (0,0,0), wander and step near 0 under one pairing | the pose on the character's matrix **is** the drawn head, and that pairing is the read the frame was drawn from. `source pose` is exact |
| the same but `from pose` a constant offset (say (0, 0.3, 0)) | the drawn part's origin is not the bone: the offset is the part's own; `source draw` carries it, or `eye_up` takes it |
| the mean under one pairing is 0 and under the other a frame of travel along z (speed / frame rate) | which read belongs to the drawn frame (the lag); `source draw` cancels it either way |
| a step spread of centimetres or more under **both** pairings, at speed | ping-pong: the memory source is this frame's in some frames and an older one in others. Check `the rig's latched place against the physics position`: if that one steps, the origin is the cause; if `the pose's head in model space` steps while standing still, the pose read is |
| `draw` lines only "the character's root", or "applied to the rest head" at the rest head | the parts are skinned from the root: the head's matrix is in a palette this scan does not reach; `source pose` is the source, and the root's line gives its timing |
| `0 looks`, or "the list mirror is not installed" | the draws need native stereo's hooks (`rubiconvr_native.txt`) |
| `N of the pose's bones stale`, "composed from the local array" | section 3 happens live: the old read would have jumped in those frames |

The cost while the probe is on (or with `source draw`): per indexed draw in a view pass one hash and two
loads; at most 64 looks a frame of up to 4 KB per bound buffer, on the threads that record the game's lists,
never waiting (a sample is dropped when the tracker's thread holds the buffer). Off: one load per detour
event.

## 7. The live test

Files next to `armoredcore6.exe`; nothing needs a restart.

1. Add an empty `rubiconvr_head_xf.txt`. Stand 5 s, walk, boost in a few directions, turn, jump, land.
   `rubiconvr_head_xf.log` now has the table of section 6: read the `heads:` lines (the 6 m, the lag) and the
   nearest `draw #` lines.
2. In `rubiconvr_cam_head.txt`: `source body`, `eye_up 0`, `eye_forward 0.4` (in place of -6.0 and 0.5). The
   view should sit where it sat, now turning and leaning with the body, and stay on it while boosting.
   `rubiconvr.log`: `headxf: the eyes' source: body ... using the rest pose on the character's matrix`.
3. `source pose`, `eye_forward 0`: the view at the animated head: lower, bobbing with the walk. This is the
   "head bone's own transform". If it bobs too much for comfort, `body` is the steady one.
4. `source draw` (with native stereo on): as `pose` when a head matrix is tracked (`headxf: ... using the drawn
   head`), else it says what it fell back to.
5. Remove `rubiconvr_head_xf.txt` when done (the probe's looks stop).

With `source body` or `pose` the head hide's `learn` (HEAD-HIDE 9) can be run again: its radius is now
measured from the real head.

## 8. Open

- Whether the body is drawn at the physics position of the read, the rig's latched place, or an interpolated
  one: the root's `draw` line against the `steady:` line answers it.
- The physics position's height offset (its `+0x6F0`, on in one state, CamRig.h): the `heads:` line says when
  it is on; which of the two the model is drawn at is not known.
- A palette past 4 KB or in a structured buffer (an SRV) is not scanned.
- `source draw` leaves one frame of the animation's change; writing the view constants at record time would
  remove it.
- The bone's orientation is published but the view does not use it (the view's yaw is the facing's; a head
  bone's pitch and roll in a VR view would be felt as the world tilting).

Sources: this repo's logs (above) and docs (AC-EYES, AC-PLACE-CAMRIG, HEAD-HIDE 9, VRIK-BODIES); Havok's public
SDK headers for hkQsTransform (translation, rotation, scale, four floats each), hkArray and hkaPose's fields
and bone flags; Microsoft's D3D12 documentation for root CBVs and descriptor tables.
