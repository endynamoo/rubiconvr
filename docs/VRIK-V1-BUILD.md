# The VRIK body, first build (V1): the plan and what was built (2026-12-22)

The owner: "get the VRIK body in": the AC's arms follow the player's motion controllers, and the body sits
under the head camera, the game as it is, in VR. The research is [VRIK-BODIES.md](VRIK-BODIES.md) (route
(a): pose the game's own AC, so the equipped parts and weapons move by themselves); the eyes are
[AC-EYES.md](AC-EYES.md). This page is the concrete plan from what the probes found live on 2026-12-21/22,
and the description of what `feat/vrik` builds: a live probe and writer behind `rubiconvr_vrik.txt`.

Tags as in the other docs: **[live]** seen in a run's log (which run), **[static]** read from the exe in
VRIK-BODIES, **[Genkō]** from Genkō (MIT, same author), **[guess]** to confirm live. Nothing here was read
from the running game for this page; nothing in the exe is hooked or changed by the code.

**Status: run live on 2026-12-22 (run51).** `at pose` shows on screen, `at camera` does not. The arms "spin
like crazy" (the owner): the causes and the second build are in [section 12](#12-the-second-build-one-answer-per-frame-2026-12-22),
which **replaces** the writer's flow (5, 6), the defaults (7) and step 4 of the recipe (8) where they differ.
The second build is self-tested, NOT yet run in the game.

---

## 0. The short answer

- **Bones:** the AC skeleton has a full arm on each side: `ArmJoint` > `Root_UpperArm` > `UpperArm` >
  `ForeArm` > `Wrist` > `Root_Hand` > `Hand`, with twist and armour-link helpers beside them, **five fingers
  of three joints each** and a weapon bone on the hand [live, run32]. So the AC has hands and fingers.
- **Space:** the AC eyes found the pose as a **model-space** array of `hkQsTransform` at `+0x78` of an
  object reached from the player by `+0x58 +0x120 +0xA0`; the same search found a **local**
  (parent-relative) array of the same count at `+0x68` of the same object [live, run32]. Two arrays one
  `hkArray` apart, local first: the shape of Havok's `hkaPose` (skeleton pointer, local pose, model pose,
  bone flags, two sync bytes) [guess]. The probe checks each part of that by data.
- **The open question** is whether a write into those arrays reaches the picture: whether they are the pose
  the draw step skins from or an input the game copies out of earlier in the frame, and whether the
  animation overwrites them before that copy. The frame order in the exe says the character's draw pose is
  made (`ChrIns_UpdateDraw`) **before** `CameraStep` [static], so a write at our earliest hook point (the
  game wrote its camera) is probably too late for that frame and replaced by the next frame's animation.
  That is why V1 is first of all a measuring tool.
- **What was built:** `probe` (read-only), `test raise` (one fixed pose, with held/reverted counts at every
  hook point), `arms on` (two-bone IK for both arms toward the controllers), all switched live, all off
  without the file, and nothing ever written unless the AC eyes' gate is on.

## 1. What is known, what is to be learned

| | Known | How |
|---|---|---|
| The player | `[WorldChrMan +0x4E0F598] + 0xA5A0`, a `PlayerIns`; its position at `+0x5F0` | [live, run27] |
| The AC's skeletons | `hkaSkeleton`s found by walking from the player; the AC's own is a copy named after its kind of legs, `c0001_CSSkeleton` (133 bones, two legs) and so on; `c0300` (136 bones) is the game's stock for a tank ([LEGS.md](LEGS.md)) | [live, run32] |
| The moving pose | `+0x58 +0x120 +0xA0`, then `+0x78`: 133 `hkQsTransform` (0x30 each), hierarchical (81 of 83 bones at their rest length from their parent), near the origin (model space), moving | [live, run32 line 675] |
| A second array | the same object, `+0x68`: 133 `hkQsTransform`, local (81 of 83 at their rest offset), moving | [live, run32 line 676] |
| The mech's heading | `ChrFollowCam2.m_camRot.y`; the body's rotation: the physics module's quaternion, `+Z` forward | [live, run33/35] |
| The eyes | the head camera at the `Head` bone, from the model array, every frame | [live, run41] |

| To learn | The log line that tells (section 8) |
|---|---|
| Is the object an `hkaPose` (skeleton pointer before the arrays, a flags array and two bytes after)? | `vrik: probe: the pose's object ...` |
| Are the two arrays one pose (local composed up the parents = model), and at which moments of the frame? | `vrik: probe: local composed up the parents equals model ...`, `vrik: local composes into model ...` |
| When in the frame does the game write the pose, in terms of our hook points? | `vrik: the game changed the arms' bones between hook points ...` |
| Does a value we write hold until the frame is drawn, and until the next frame? | `vrik: still ours at the first look from each hook point after a write ...` |
| Does a held write show on screen, and from which array? | the headset: `test raise` puts the right arm 60° up |
| Which way do the arm's bones run in their own frames, where is the elbow's hinge, which way do the hands lie? | `vrik: probe: R arm: upper ... the upper arm runs along its own ...` |
| Is the model's front `+Z`, and its right `+X`? | `vrik: probe: the rest pose's shoulders ...` |

## 2. The bones [live, run32]

The names are the same in every AC skeleton seen; the numbers differ per skeleton, so the code finds bones
by name every time a new skeleton is published (`FindArm`), never by number.

| Part | Bone (left; right is `R_`) | Parent | `c0001_CSSkeleton` # | `c0300` # |
|---|---|---|---|---|
| Torso | `Spine1` | `Offset_Spine1` | 57 | 60 |
| Eyes | `Head` < `Neck` < `Spine1` | | 59 | 62 |
| Shoulder | `L_Clavicle` < `Offset_L_Clavicle` < `L_ClavicleLink` < `Offset_ClavicleLink` < `Spine1` | | 64 | 67 |
| Shoulder joint | `L_ArmJoint` | `L_Clavicle` | 65 | 68 |
| **IK shoulder** | `L_UpperArm` | `Root_L_UpperArm` < `L_ArmJoint` | 69 | 72 |
| **IK elbow** | `L_ForeArm` | `L_UpperArm` | 70 | 73 |
| **IK wrist** | `L_Wrist` | `L_ForeArm` | 74 | 77 |
| Hand (the grip point) | `L_Hand` | `Root_L_Hand` < `L_Wrist` | 76 | 79 |
| Helpers that ride the upper arm | `L_UpArmEX_A`, `L_UpArmEX_B`, `L_UpArmTwist` | `L_UpperArm` | 93-95 | 96-98 |
| Helpers that ride the forearm | `L_Elbow`, `L_ForeArmTwist`, `L_HandTwist` | `L_ForeArm` | 71-73 | 74-76 |
| Fingers | `L_Finger0`, `L_Finger01`, `L_Finger02` ... `L_Finger4`, `L_Finger41`, `L_Finger42` | `L_Hand`, then each other | 77-91 | 80-94 |
| Weapon | `L_Weapon_00` | `L_Hand` | 92 | 95 |

Right arm in `c0001_CSSkeleton`: `R_ArmJoint` 99, `R_UpperArm` 103, `R_ForeArm` 104, `R_Wrist` 108, `R_Hand`
110, fingers 111-125, `R_Weapon_00` 126. Everything under `UpperArm` is 27 bones a side.

**The pieces.** A model-space array has no hierarchy: turning one bone does not carry its children. So the
upper arm, the forearm and the hand are each moved as one **rigid piece with every bone below it** (the
twist helpers, the armour links, the fingers, the weapon bone), as Genkō's native arms do [Genkō,
`src/game/NativeArms.h`]. No bone changes its distance to its parent. Lengths are measured from the live
pose every frame (the arm part equipped decides them), never constants.

## 3. Local or model: what we found, and what the other one is

- **Found:** the array at `+0x78` is **hierarchical** (each bone sits its rest length from its parent; the
  Head bone's height matches the AC), near the origin while the AC is hundreds of metres away: **model
  space**, read every frame for the eyes [live].
- **The other:** `+0x68`, one `hkArray` (pointer, count, capacity: 0x10) before it, is the **local**
  (parent-relative) pose of the same skeleton: 81 of 83 bones have their rest offset as translation [live].
- **What that makes the object** [guess]: an `hkaPose`, which keeps both arrays and brings each up to date
  from the other on demand, with one flag word per bone saying which of its two values is stale, and two
  bytes saying whether a whole array is in step. In that layout the skeleton's pointer is 8 bytes before
  the local array (`+0x60`), the flags array follows the model array (`+0x88`), then the two bytes
  (`+0x98`, `+0x99`). The probe reads exactly those and says whether they are what the guess expects; the
  code depends on none of them.
- **What it means for a write:** if the game's later steps read **model** values and the flags say model
  is fresh, a write to local alone is never seen; if they read **local** and recompose, a write to model
  alone is overwritten. V1 therefore writes **both, consistently** by default (`space both`): the model
  values for every bone of the moved pieces, and the local value of each bone whose place in its parent
  changed (three per arm: upper arm, forearm, wrist; the rest ride along). `space local` and `space model`
  write one alone, to find out which one the game goes on from. The flags are not touched in V1.
- **Scale:** the composition used (`VrikMath.h` `Mul`, `Inverse`) is exact for scale 1; a moved bone (or its
  parent) more than 20 % off it refuses the whole write, with the reason logged (10 % until run81: the game goes to 1.11). The probe marks a scaled local
  bone `SCALED`.

## 4. Where and when to write

The game's frame, from the task table in the exe [static, VRIK-BODIES 2.2]: ... `ChrBehavior` (animation)
... physics ... `ChrIns_UpdateDraw_Begin/UpdateDraw/End` (the character's draw pose) ... `CameraStep` ...
the draw step; the render thread (`GXRenderThread`) turns the result into command lists.

Our hook points (all in system DLLs or our own threads; **never the exe**: Arxan):

| Word | Where it runs | Relative to the game's frame | What it can do |
|---|---|---|---|
| `at camera` | our thread, woken when the camera write's watcher sees the game write its camera | right after `CameraStep`: after this frame's animation and (by the task order) after `UpdateDraw` | holds through the frame's drawing if nothing rewrites it; too late if the draw pose was already copied |
| `at render` | `GXRenderThread`, its first `ExecuteCommandLists` of the frame (D3D12Core.dll's hook) | the render thread starts submitting; the game thread may already be in the next frame | a second, later moment on another thread |
| `at present` | inside the game's `Present` (dxgi.dll's hook) | the end of the frame's rendering; the next frame's animation may not have run yet | a write here is the EARLIEST one for the NEXT frame: it shows only if the next frame's animation does not rewrite the arrays |
| `at pose` | a second thread of ours that polls the bones we wrote and writes again the instant they are no longer ours | right after the game's own write of the pose (its animation), before whatever reads it next | the only way without a foothold in the game thread to land between the animation and `UpdateDraw`; racy by nature (a known-racy check, VRIK-BODIES V2), and it costs a thread that yields in a loop |

Every hook point is also a **look**: with `probe` or `test raise` the pose is read there whether or not it
is the chosen write point, so one run shows the whole frame. With `arms on` alone, the game's threads
(`present`, `render`) are visited only when they are the write's own hook point.

## 5. How we learn whether a write holds

Two pieces of book-keeping (`VrikPlan.h`, self-tested):

1. **The ledger.** Every bone we write is remembered with our bytes and the game's bytes it replaced. At
   each later look, each array's written bones are compared with ours: all the same is **held**, none is
   **reverted**, some is **partly**. Counted once per write per hook point, per array, per second:
   `vrik: still ours at the first look from each hook point after a write: model array: render 120 held / 0
   partly / 0 reverted, present 120 held ..., camera 0 held / 0 partly / 120 reverted | local array: ...`
2. **The clock.** At every look the arms' bones are hashed; a hash that differs from the one left at the
   previous look is a write by the game between those two hook points:
   `vrik: the game changed the arms' bones between hook points: model array: present>camera 120 | ...`
   That line alone (with `probe`, writing nothing) says in which part of the frame the animation writes.

Reading them together:

| The log says | The headset shows | Meaning | Next |
|---|---|---|---|
| held at render and present, reverted at the next camera | the arm up, steady | the array feeds the draw step and a write after the camera is in time | `arms on` at that hook point |
| held at render and present | nothing | the draw pose was copied out before our write (or this is not the drawn pose) | `at pose`; then `at present`; then the draw pose (section 9) |
| reverted already at render | nothing or a flicker | something rewrites the array between the camera and the draw | `at render`, `at pose` |
| `at pose`: taken back N times a second, and the arm is up (maybe flickering) | | the array IS upstream of the picture; only the timing is missing | a real timing point (section 9) |
| `at pose`: taken back and nothing ever shows | | the array is not what the draw step reads | the draw pose search (section 9) |
| model held, local reverted (or the other way) | | which array the game recomputes from which | write the one it goes on from |
| held everywhere, across frames (never reverted) | arm up | the game is not rewriting the pose now (a pause); the base pose is kept from the ledger so the write is not stacked | fine |

A held write is never built on itself: while a bone still holds our bytes, the next pose starts from the
game's bytes kept in the ledger.

## 6. The writer

### `test raise`
One bone (default `R_UpperArm`) turned by `deg` (60) about a model axis (`axis z`) around its own place,
with every bone below it (`subtree on`): the right arm lifted, plain to see. The local array gets that one
bone's new turn. Other words: `bone <name>`, `axis x|y|z`, `deg`, `subtree off` (the one bone alone: in the
model array that tears the mesh at the joint, which is itself a visible answer).

### `arms on`
Per frame, at the chosen hook point, per arm (`left`/`right`):

1. **The player's hands.** The controllers' OpenXR **grip poses** in LOCAL, located each headset frame on
   the XR thread for the frame's display time (`xr/XrInput.cpp` `LocateHands`, a new `hand_pose` action bound
   to `.../input/grip/pose` on every profile), published lock-free; the head from the same frame
   (`xrstereo::ReadPose`), and the head's reference pose (`camwrite::HeadReference`: the pose the view's
   base yaw belongs to).
2. **The mapping** (`VrikMath.h` `MapHand`): `goal = anchor + turn(head's movement x 1 + (hand - headset) x
   scale)`, in the reference's yaw frame, mirrored from OpenXR (right-handed, -Z forward) to the game
   (left-handed, +Z forward).
   - **Origin:** the headset onto the **`Head` bone** (`origin head`, the default), so a hand is seen in the
     direction the real hand is in. `origin shoulder` maps the player's shoulder (estimated under the
     headset) onto the AC's instead, which reaches better when the AC's shoulders sit differently from a
     person's.
   - **Scale:** `scale auto`: the AC's arm length (upper + fore + wrist-to-hand, measured from the pose)
     divided by `human_arm` (0.60 m, shoulder to grip). `scale <n>` fixes it.
   - **Yaw frame:** the view's base yaw (`camwrite::LastFacingYaw`, which body lock and face-look own)
     minus the model's own yaw (the physics module's rotation), plus `yaw_offset`; `yaw mech` assumes the
     view's base is the mech's front. `flip_x` for a mirrored model [guess: not needed].
3. **Two-bone IK** (`SolveArm`): shoulder = `UpperArm`, elbow = `ForeArm`, wrist = `Wrist`; the wrist's
   target is the goal less the wrist-to-hand offset as the hand will be turned.
   - **Elbow hint:** out to its own side, down and back of the torso (`elbow 0.5 0.8 0.35`), made
     perpendicular to the reach and kept in the lower half of its circle [Genkō, `ElbowDirection`]. The
     torso's own directions come from the two shoulders each frame, so the hint turns with the upper body.
   - **Limits:** the elbow's inner angle between 20° and 175° (never folded through itself, never quite
     straight, so its plane stays defined); the upper arm within a 150° cone round its rest direction, taken
     in the shoulder joint's frame (`limit 20 175 150`). Out of range, the arm points at the goal and the log
     says `out of range` or `shoulder cone`.
   - **The pieces' turns:** each piece is turned so its bone AND the elbow's hinge go where the solve puts
     them. The hinge now is the normal of the plane the arm is bent in; when the arm is straighter than 3°
     the shortest turn is used instead. `hinge x|y|z|-x|-y|-z` fixes the hinge as an axis of the upper arm's
     own frame once the probe has shown which it is (that removes any twist pop near straight).
4. **Hands:** `wrist on` (default) turns the hand piece so the fingers point along the controller's fingers
   (OpenXR grip: -Y) and the thumb side along its thumb side (-Z) [Genkō, `TargetFromGrip`]; the AC hand's
   own directions are measured from its bones each frame (hand to the middle finger's first joint; little
   finger to index). `wrist off`: the hand rides the forearm.
5. **Fingers:** the skeleton has them, so the probe lists them. `fingers on` is a first hold pose only: every
   finger joint closes with its hand's trigger (up to `finger_deg`, `finger_flip` if they open instead).
   VRIK-BODIES 6b's contact fingers (Genkō's `FingerPose.h`, `HandDepth.h`: fingers bending round what they
   touch) need the world's surfaces ([PHYSICAL-WORLD.md](PHYSICAL-WORLD.md)); they are not in V1.
6. **Room scale:** the mapping takes the head camera as the `Head` bone plus the head's own movement at scale
   1 (the head file's default). With `roomscale on` the camera's place inside the AC's head is room scale's,
   so the hands' origin can sit a little off the eyes until the two share one number (a later step).
7. **Smoothing** is off (`smooth <seconds>` turns on a one-pole filter of the goal); a hand that appears or
   is lost fades in or out over a quarter of a second; `weight` scales the whole thing (0: nothing is
   written, the game's pose bit for bit).

## 7. The switch file: `rubiconvr_vrik.txt`

Next to the game's exe, re-read every 250 ms. No file, or none of the first three words: nothing runs.

| Word | Default | |
|---|---|---|
| `probe` | off | the read-only lines, once a second |
| `test raise` | off | the fixed pose |
| `arms on` | off | the IK (wins over `test raise`) |
| `at camera\|present\|render\|pose` | `camera` | the write's hook point |
| `space local\|model\|both` | `both` | which array is written |
| `bone`, `axis`, `deg`, `subtree` | `R_UpperArm`, `z`, 60, on | test raise |
| `left`, `right` | on | which arms |
| `scale auto\|<n>`, `human_arm <m>` | auto, 0.60 | |
| `origin head\|shoulder` | head | |
| `yaw view\|mech`, `yaw_offset <deg>`, `flip_x` | view, 0, off | |
| `wrist on\|off` | on | |
| `elbow <out> <down> <back>` | 0.5 0.8 0.35 | |
| `hinge auto\|x\|y\|z\|-x\|-y\|-z` | auto | |
| `limit <elbow min> <elbow max> <shoulder cone>` | 20 175 150 | degrees |
| `smooth <s>`, `weight <0..1>` | 0, 1 | |
| `fingers on\|off`, `finger_deg`, `finger_flip` | off, 60, off | |

## 8. The live recipe

Needs `rubiconvr_cam_head.txt` with `anchor ac` (the AC eyes) as in the current build, a sortie or the AC
test, and the AC moved a little so the eyes' gate is on. All lines are in `rubiconvr.log`, prefixed `vrik:`.

1. **Probe.** File: `probe`. Expect within two seconds:
   - `vrik: rubiconvr_vrik.txt: probe only (read-only)`;
   - `vrik: probe | the AC eyes' gate on | visits: camera N, present N, render N ...` (N about the frame
     rate; a gate `OFF` or zero visits stops here: the head camera is not at the AC's eyes);
   - `vrik: probe: skeleton '...', N bones, the pose at +0x58 +0x120 +0xA0 +0x78 ...`, the two chains with
     rest lengths, the finger bones, and `the rest pose's shoulders ... the model looks along (0,0,-1)`
     (`yaw_offset` stays 0 whatever it says, section 12.1);
   - `vrik: probe: the pose's object ...: local array +0x68 -> ..., model array +0x78 -> ...; the pointer
     before them (+0x60) IS the skeleton; after them (+0x88) an array: ... count N ...; then two bytes a, b`.
     **Decides:** `IS` + a flags array of the bone count = an `hkaPose`. `NOT a second array` = there is no
     local array: only `space model` can be written;
   - `vrik: probe: local composed up the parents equals model for N of N bones ...: the two arrays are one
     pose`. **Decides:** whether `+0x68` is trusted as the local array (it is written only after this passed
     once);
   - `vrik: probe: R arm: ...` twice per arm: the bones' places, the lengths, the elbow angle, the axes;
   - `vrik: the game changed the arms' bones between hook points: model array: A>B n, ...`. **Decides:**
     where the animation writes. `present>camera` about once a frame means it runs before the camera step
     (as the task order says); anything in `camera>render` or `render>present` means a later writer.
2. **Test raise at camera.** File: `probe`, `test raise`. Look at the AC's right arm from its eyes (down and
   to the right; its shadow on the ground shows it too): it should stand about 60° away from where the game
   holds it. Read:
   - `vrik: written at camera: N time(s) this second (27 model + 1 local bone(s) each; 0 refused ...)`. A
     `NOT written: <reason>` line says why not;
   - `vrik: still ours at the first look from each hook point after a write: model array: ... | local array:
     ...` and the table in section 5.
3. **The same at the other hook points.** Edit the file's `at` line: `at render`, `at present`, `at pose`
   (for `at pose` also read `vrik: at pose: the game took the bones back N time(s) this second`). Then
   `space model` and `space local` at the hook point that held longest. Each edit puts back what was
   written (`vrik: put back: N bone(s) ...`) before the new setting writes.
4. **Arms on.** Only at a hook point and space where `test raise` showed on screen. File: `probe`, `arms
   on`, `at <that>`, `space <that>`. Read once a second:
   `vrik: arms: L goal (x,y,z) hand (x,y,z) miss 0.01 m, elbow 95 deg, scale 6.10, fade 1.00 | R ... | yaw:
   view a, model b deg, used c deg`.
   - `NO hand pose`: the controllers are not tracked (the log has `xr input: the left hand's grip pose is
     tracked` once when they are);
   - hands crossed left-right and behind the AC: `yaw_offset` is not 0 (section 12.1: 0 is right);
   - hands too far or too near: `scale <n>` or `human_arm`; resting hands should hang, not reach: try
     `origin shoulder`;
   - the hand's turn wrong by a fixed angle: note it (a calibration offset is the next step), meanwhile
     `wrist off`;
   - elbows up or inward: `elbow` weights; a twist pop when the arm straightens: set `hinge` from the
     probe's `the hinge in the upper arm's frame` (the axis nearest ±1).
5. **Off.** Delete the file (or its words): `vrik: ... is gone: off (what was written is put back)`.

## 9. If the arrays are not the drawn pose

In order:
1. **`at pose`** already tells whether they are upstream at all.
2. **The draw pose.** `CSFD4ModelItem.m_drawPose` (`+0x640`) per part model [static, VRIK-BODIES 2.2]: the
   body probe's walk met no object named `...Model...` [live, run32], so the part models are not under the
   paths walked yet. Next probe: from the object that owns the pose (`+0x58 +0x120`, vtable `+0x3A79088`,
   next to the `...SkeletonToMdlObjIdxModifier` names in the exe) outwards, for arrays of 4x4 or 3x4
   matrices whose translations follow the arm bones' model positions; a write there at `at camera` is
   Genkō's Writer A (render only).
3. **The game's own hand IK** (route D1): the behaviour variables `IsEnableRightHandIK`,
   `RightHandIKTargetPos/Angle` [static], if the AC's graph has them: targets written as data, the game
   solves at the right moment.
4. **A timing point in the game thread** (shared with native stereo's foothold, NATIVE-STEREO P3) between
   the animation and `UpdateDraw`.

## 10. Safety

- Every read and write goes through the bridge (`bridge/Memory.h`): guarded copies, writes only into
  writable non-image, non-executable pages. The bridge feature `body write` needs the known build.
- The arrays are re-found from the player on every visit (the player's vtable, each step of the path, the
  array's pointer and count) and once more just before the write; a pose that moved in between is not
  written.
- Only finite, unit-quaternion, sane-place values are written, only into bones under an arm's `UpperArm`
  (or the test bone), ten floats per bone (the padding floats stay the game's).
- Writes only while `camwrite::AcEyesOn()` (the head camera at the AC's eyes, in play: not the garage, a
  menu, a scene or a load). When the gate closes, the file's word goes, or a posed bone is left to the game
  again, every bone that still holds our bytes gets the game's back. A new player object (a new layout)
  drops the ledger without writing: its addresses belonged to the old object.
- The game's threads (`at present`, `at render`) never wait for our lock (a busy visit is skipped and
  counted), never log and never read the file. `at pose` costs one thread of ours that yields in a loop
  while it is the chosen hook point; it is a test tool, not a way to ship.
- Nothing lowers or caps the headset's frame rate.

## 11. Files

| File | What |
|---|---|
| `src/body/VrikMath.h` | pure: hkQsTransform compose/invert, the arm by name, two-bone IK, limits, rigid pieces, the space mapping, smoothing (`vrik_math_selftest`) |
| `src/body/VrikPlan.h` | pure: the switch file, the bone writes of a new pose, the ledger and the clock (`vrik_plan_selftest`) |
| `src/body/VrikFrame.h` | pure: the game's pose taken whole, the frame's one solve (chest and arms), the answer into the arrays (`vrik_frame_selftest`, with run51's replay) |
| `src/body/VrikSolution.h` | pure: the published answer (`vrik::LatestSolution`) |
| `src/body/Vrik.h`, `Vrik.cpp` | the module: threads, visits, bridge reads and writes, the log |
| `src/body/AcLayout.h`, `AcEyes.cpp` | the AC eyes' layout (skeleton, pose path) handed to the VRIK body |
| `src/xr/HandPose.h`, `XrInput.*`, `XrBindings.h`, `XrScreen.cpp` | the hands' grip poses |
| `src/render/CamWrite.cpp`, `PresentHook.cpp`, `src/loader/AsiMain.cpp` | the three hook points' calls and the start |
| `src/bridge/Status.h` | the `body write` feature |

## 12. The second build: one answer per frame (2026-12-22)

### 12.1 What made the arms spin (run51, 10:17:57 to 10:21:28, 217 seconds with the arms on)

| Cause | Evidence |
|---|---|
| **The fade restarted about every frame.** A look at the pose while the game wrote it failed the sanity check; the failure put everything back and set both fades to 0 | 153 of 217 seconds at fade 0.00 with 82 full put-backs a second; 49 partly in with 64; only 15 at 1.00, with 4. Those 15 are the seconds the game itself ran slowly (41 camera visits a second against 235), not the ones the AC stood still in: it stood from 10:18:33 to 10:19:09 at fade 0 |
| **The game blends in these arrays.** Between its first sample and its last step every number is a weighted sum | 10:12:36: quaternions of length 0.022 at scale 0.022 in both arrays. At the camera write the two arrays are one pose in 49115 of 49163 looks; at `pose` in 54 % |
| **A fade began with a jump.** The weight moved the hand's goal only; the elbow was on the hint's side from the first hundredth | the self-test: 20 degrees of the upper arm at a weight of 0.004. Together with the restarts: the elbows were thrown back and forth at fade 0 |
| **`yaw_offset 180` put the hands behind the AC**, crossed: the left hand's goal at x -1.3, the AC's left shoulder at +2.3. The model looks along -Z and the physics body's rotation carries it as it is, so that rotation's +Z is the AC's **back** | physics yaw minus chase camera yaw is 180 degrees (within 30) in four of five seconds of the run, and the picture shows the AC from behind then. The probe's line "yaw_offset takes that" was wrong |
| **The body stands turned away.** An AC turns its body only when it moves or fires | its front was 20 to 40 degrees off the view in most seconds, over 100 in 39 of them |
| **Bones that are not the arms' were written.** Rounding in `QAngle` (acos near 1) made still bones look moved, and old values of the spine, the head and the legs went back in | 76 to 122 model bones a write where the arms have 54; 57 for `test raise`'s 27 |

### 12.2 The flow now

1. **At the camera write, once per game frame** (`Vrik.cpp` `SolveFrame`): the arrays are read, and `TakePose` makes
   the game's own pose of them, or says the look is torn. Bones that hold ours give the game's value from the
   ledger; a value the ledger caught half-blended is never used or put back. A torn look skips only itself: the
   last whole pose serves for up to 250 ms. Legs and hips that the game sets down on uneven ground in the model array
   alone are not torn (`footing on`, [LEGS.md](LEGS.md) 2); `vrik: footing:` says how many looks had that, and how far.
2. **One solve** (`BodySolver::Step`): the chest, then both arms from the turned shoulders. The arm is built from
   its rest pose on this frame's shoulder, so the answer does not depend on how the game holds it.
3. **Published** (`MakeSolution`, `vrik::LatestSolution`): every bone in model space, its place in its parent, the
   pose it came from, the frame's number and which bones moved. `at none` stops here: for a writer into the draw data.
4. **Written** (`ApplySolution`) at the chosen hook point. `at pose` puts the same bytes back each time the game
   overwrites them; nothing is solved there. What it puts back during a frame's animation is the last frame's answer.

**Failures never reset anything.** Hands, view or pose lost for up to 250 ms: nothing changes. Longer: out over
250 ms, by the clock, by turning each joint back to the game's. Only the gate (a menu, a scene, the garage) and
the file's words stop it at once.

**Smooth where the player is.** The chest's turn, the goals and the speed limit live in the view's frame, so the
game turning the body under the player is no motion of the arms.

### 12.3 The chest

- It turns at **`Spine`**, with everything above it: `Spine < BD_Root < Root_Rot_XYZ < Root`. The legs hang from
  `Pelvis < Root` beside it, so the pelvis must not be turned: it would turn the legs and not the chest.
- Its yaw is the player's: the head's, with 20 degrees of slack for a glance (then it follows at once; inside the
  slack it comes under the head over 1.5 s). The head's yaw is read from its right side, so looking straight down
  at the chest is not a turn. The chest's lean stays the game's.
- Past `torso_limit` (180 degrees from the body's front: never) it stops and the arms reach for the rest; the hands stay
  where the player has them, as far as the arm goes. Behind, it stays on its side until 30 degrees past straight
  behind, then comes round the front at 240 deg/s. Since run 66 it turns all the way round: walking backwards, the top half goes on looking ahead.
- **With body lock:** the lock compares the head with the game's **heading** (the follow camera's yaw, which the
  stick turns), not with the body, and turns that heading past 15 degrees. A standing AC's body does not follow
  its heading, so the chest fills the gap; as soon as the AC moves or fires the game turns the body to the heading
  and the chest's turn goes back toward 0. The two cannot feed each other: the chest is only written into the
  pose, which neither the heading nor the lock's view base is read from.

### 12.4 The arms

- **Hinge:** the upper arm's own +Y, on both sides, in every pose of run51 (`hinge auto` now means this, checked
  against the rest pose).
- **Elbow:** the hint's direction for an arm held down and ahead, carried to every other reach by the shortest
  turn (`ElbowField`): one bad direction left, up and behind the shoulder, instead of two in the middle of the
  workspace. From frame to frame it is carried along with the reach and turns about it by at most 360 deg/s.
- **Straight arm:** the last 7 % of the reach is eased (`SoftReach`); the hand stops up to a few centimetres short
  and the elbow does not snap.
- **Hand:** one fixed turn from the grip's axes to the hand bone's, from the skeleton's own finger joints (fingers
  along the grip's -Y, little finger to index along its -Z). `wrist_offset` turns the hand on the grip, mirrored left.
- **Origin:** the `Head` bone, evened out over half a second (the head camera does not bob with the walk), plus the
  head file's `eye_forward`.
- **Speed limit:** `joint_speed` (900 deg/s) holds back any posed bone, as the player sees it. In the replay it
  never acts; a number other than 0 in the log's `held back` is worth a look.

### 12.5 New and changed words

| Word | Default | |
|---|---|---|
| `at ... \| none` | `camera` | `none`: solved and published, written nowhere. **Only `pose` has shown on screen** |
| `torso on\|off` | on | the chest under the head |
| `torso_limit <deg>` | 180 | 0..180 from the body's front |
| `torso_smooth <s>` | 0.15 | |
| `torso_slack <deg>` | 20 | how far a glance may go |
| `joint_speed <deg/s>` | 900 | 0: no limit |
| `wrist_offset <pitch> <yaw> <roll>` | 0 0 0 | degrees |
| `hinge auto` | auto | now the skeleton's (+y), not the plane the arm is bent in |
| `yaw_offset` | 0 | leave it: 180 puts the hands behind the AC (the log says so) |

Numbers changed live leave the arms where they are; another hook point, array or test pose starts afresh.

The gun in the hand follows the controller's aim ray, with its own words: [HAND-RAY.md](HAND-RAY.md).

### 12.6 The lines to read, once a second

`vrik: body: 118 solve(s) for 118 game frame(s); torn looks skipped 0; answers kept 0 | fade L 1.00 R 1.00 chest
1.00 | torso +28.4 deg (asked +28.4; the AC's front is -28.6 deg from the view) | SPIN: the most one bone turned
between two frames 2.1 deg (R_Hand, 250 deg/s); held back by joint_speed 0`

- **SPIN** is the number for "the arms spin": a few degrees with moving hands, near 0 with still ones.
- Solves equal game frames. Fades stay at 1.00 while both hands are tracked, whatever `torn looks skipped` says.

### 12.7 The live recipe

1. File: `arms on`, `at pose`. **No `yaw_offset` line** (run51's file had 180). Head camera and body lock as they are.
2. Stand still, hands out in front: the AC's hands are there, left on the left. Read the `body:` line.
3. Turn with the stick while standing: hands and chest stay with you. Past 100 degrees the chest stops, the hands do not.
4. Walk, boost, fire: fades stay 1.00, SPIN stays small.
5. Cross the hands, reach out straight, reach up: no pop at the elbow.
6. A hand turned by a fixed angle: `wrist_offset`. A flicker between the game's arm and yours is the race of `at
   pose` (section 4), not the solve: the draw data's writer is the cure.

### 12.8 Known and open

- A write at `pose` is last frame's answer on this frame's body: one frame late when the game moves the body. Since 2026-12-23 a
  body that has turned away meanwhile gets the arms solved again for its new facing ([section 15](#15-the-facing-the-frame-is-drawn-with-2026-12-23-settled-after-run91)).
- The chest's turn uses the physics body's yaw only, not a tilt of the whole body, if the game ever gives it one.
- Weapons, back units and hit places that hang from the upper body turn with it on screen; what the game itself
  aims and fires from is not changed.
- The forearm's twist helpers stay as the game has them (but for the time of a shot or a reload, section 14), so a far-turned hand
  twists at the wrist alone.

Sources: our own run logs (run27, run32, run33/35, run41, run51) and docs ([VRIK-BODIES.md](VRIK-BODIES.md),
[AC-EYES.md](AC-EYES.md), [BODY-LOCK.md](BODY-LOCK.md)); the OpenXR specification for the grip pose's axes
([standard pose identifiers](https://registry.khronos.org/OpenXR/specs/1.0/html/xrspec.html#semantic-path-standard-pose-identifiers));
Genkō (MIT, same author): `src/game/NativeArms.h` (rigid pieces, `ElbowDirection`, `TargetFromGrip`),
`src/game/NativeSpine.h` (the chest that follows the gaze past a free angle, `TwistGoal`, `GazeHeading`), `src/game/NativePosture.h` (the chest
made square against the animation's own turn, `SquareChest`),
`src/game/FingerPose.h` (not ported yet). No other project's code was read.

## 13. The hand on the player's hand (2026-12-22, after run70)

**One eye (`eye camera`).** The hands are measured from the eye the camera was written from (`camwrite::DrawnEye`: place, the AC's
matrix, yaw and head pose of one write). Before (`eye bone`) it was the animated Head bone, evened out over 0.5 s, without `eye_up`:
run70 has that 0.9 m below the camera standing and about 2 m boosting [measured from the logs].

**The body gives way (`reach free`).** As a hand goes out: the shoulder joint comes along (`shoulder_give`, 0.45 m), the chest leans
(`chest_lean`, 10 deg), the arm grows for the rest. A hand at the shoulder pushes the joint back. The arms have no `joint_speed`, no
shoulder cone and, unless the file has the word, no `wrist_limit`: each took the hand or the gun off the player's. `reach eased`: as before.

**The palm (`hand palm`).** The gun's grip (the weapon bone, 0.64 m from the hand bone) goes to the player's hand, and the gun turns about
it. `hand wrist`: the hand bone, as before.

`vrik_frame_selftest <rubiconvr_hand_trace.csv>` plays a run's own hands against a moving AC. It assumes that the frame is drawn with
the answer and the matrix of its own camera write. (It does draw last frame's answer `at pose`: section 15.) Until then open: whether `at pose` draws last frame's answer (the test prints what that
costs), and arm snaps of up to 45 deg a frame when the body drops 3 m in a quarter of a second with the hand at the shoulder.

## 14. The hold of a weapon (2026-12-23, after runs 88 and 89)

The owner: "Look at my hand as it fires it sends the weapon to the left and breaks bones". Marked: **[seen]** in the recording,
**[log]**, **[calculated]** from the log's lines, **[static]** read in our source, **[test]** `arm_grip_selftest`, **[guess]**.

### What happened

- From one picture to the next the gun stands half a metre to the left of the hand, then the fingers come off too; the arm stays where it
  is, the barrel keeps its direction [seen: run88, video 24.05 to 25.9 s; run89, 20.1 and 134.2 s].
- The solve's own numbers have it: the gun's place against the hand's, from the ray, the goals and the angles in the once-a-second lines.
  It is 1.9 m along the barrel and 0.2 to 0.4 to the left as long as all is well. In the bursts that broke it went to 1.45 and 1.2 (run88,
  11:17:11), 0.8 and 1.5 (run88, 11:20:34 to 39), 0.9 and 2.4 (run89, 11:28:32 to 35) [calculated]. The same second says `miss 0.00 m` and `0.00 deg off
  the controller's ray`: the barrel of the weapon **as taken** was put on the ray.
- **Not our reload, and no other hold of the game's:** it came with the reload off (run89, 11:30:25 to 28). And the game's weapon bone lies at
  (0.573, 0.212, 0.175) in the hand, unturned, in every one of the probe's 13,722 lines of twenty runs [log, runs 58 to 75, 77, 78], among them 188 seconds with three shots or more.
- **What firing changes:** the game writes its pose four to five times a frame. In every second with eight shots or more, about 24 to 48 of
  those times only some of the bones we hold in the model array were written again, the others still held ours [log: 27 of 27 such seconds in runs 85, 88 and 89]. In nine of ten seconds without a shot it is 0 to 4 times.
  It is so standing and moving alike.

### Why it broke

`TakePose` took a bone whose two arrays disagree by its model value against its parent's model value [static]. For bones that hold ours, both came
from the ledger: what the game had there when we last wrote over it. While it fires, the hand's was this frame's and the weapon's an old
one. As long as the game's own arm stands still the two still fit: the burst on the spot in run89 held. When the AC walks, the game's arm swings
under them, and the old weapon lies beside the new hand by as much as that arm has moved.
With that pattern the replay shows 0.03 m standing and 0.64 m moving, in one frame, with the barrel 0.06 deg off the ray [test].

And it stayed: what was wrong went back into the game's arrays, and the game mostly leaves a bone's place there as it finds it. The weapon hung beside the
hand for up to 11 s after the last shot (run85, 23:28:50 to 23:29:01 [calculated]); the game's own local array had it 0.13 to 1.64 m off its place
in 10 of run76's lines, for four seconds on end at 18:40:57 [log].

Which pass of the game's writes only some of the bones is a [guess] (the recoil or the aim, laid over the finished pose).

### What it is now (`grip fixed`, `src/body/ArmGrip.h`)

- **Every bone of the arm has one place in its parent:** the skeleton's own. Bones do not stretch, and none is scaled.
- **The weapon and the fingers have one turn as well**, learned for each weapon and each hand: 40 equal looks in a row at values the game has just
  written, calm: a second after the last shot, slash or reload, and not on the way to a holster. Another place than the skeleton's is believed after
  eight equal sightings, up to 0.25 m and 45 deg away. Until then: the skeleton's place, the fingers as the game bends them.
- **Another weapon** is learned anew. A pause or a menu forgets nothing; another AC does.
- **The helpers** (the twist bones, the armour, the wrist's helper that the sword hangs on) turn as the game turns them, evened out over 0.1 s, and stand still
  while something is fired or reloaded.
- **All of it goes into both arrays** with every answer, so nothing old is left there for the game to build on; and when the arms are let go,
  a bone goes back to its own place.
- A model value kept by the ledger is no witness for a bone's place any more, in the whole upper body. **To watch:** a bone outside the arms that
  the game places in the model array alone would now stand where the local array has it. None is known.
- Nothing of the game's firing, recoil or bracing reaches the arm, the hand or the weapon. There is no recoil of our own.

`grip game` in `rubiconvr_vrik.txt` is the old way, to compare.

### The line in the log

```
vrik: grip: L the drawn weapon at most 0.000 m and 0.0 deg off its place in the drawn hand, any other bone 0.000 m, in 72 looks; the hold of weapon 20010000 learned;
  the game's own weapon up to 0.000 m off it, left out | R ... | the body never turned away between a solve and its picture
```

(Made-up numbers.) It reads the hand and the weapon back from the game's model array at every camera write, before the new answer goes in: not what was
solved but what stands there. In the old way it tells the fault by the metre [test]. It cannot see the weapon's own model, which hangs on that bone.

## 15. The facing the frame is drawn with (2026-12-23, settled after run91)

The owner, run91: "it still jumps when I turn while shooting"; by the left stick, left or right, with shots and without, the gun and the hand, in both eyes: "It shifts".

**The cause, seen in the picture.** The answer of the last camera write stands in the pose while the game makes its next frame (12.8), and that frame's body is drawn with it. Strafing
turns the AC's body by 2.50 degrees in every frame (180 a second) until it stands where the stick says: in 68 % of the frames of the owner's first test the arms, the guns and the
chest were turned round the pilot by one frame of that.

| The body turns, a frame | The gun in the recorded picture (640 px to the middle, 6.8 px a degree) | One frame late would be |
|---|---|---|
| 2.5 deg one way | 20.4 px to the left (663) | 20.6 |
| not at all | 684 | 0 |
| 2.5 deg the other way | 22.0 px to the right (707) | 20.8 |

Over 286 pictures with the hand held still within 0.7 cm: the gun is off by 1.02 times what one frame's lateness makes, and 0.7 px are left over (median). The solve's own numbers are right all the
time, so the log saw nothing. A snap by a quarter turn (docs/FLICKER-METER.md, kind 3: run86, -123 to 145 degrees) is the same fault at its worst.

**What was tried in between.** The first cure (2026-12-23, morning) solved again only from 4 degrees on, because of the stick that turns the view: it let the 2.5 of strafing through. Where it did act
it came in time: in six recorded turns of 12 to 38 degrees a frame the gun was 0 to 6 px off, late it is 97 to 403. **`torso off` is no cure:** it seemed so in the owner's test, but the gun was off by as much in it (0.95 times a
frame); the pilot strafed one way for 5.8 s and then stood and shot, so it changed sides once a second and not four times.

**Now** (`facing drawn`, `src/body/FacingNow.h`): with every quick look the pose thread reads the rotation of the AC's physics body. Whenever it has turned, the same solve is made again for the new
facing (the same hands, the same pose of the game's, the same moment) and written at once: 35 us with 512 bones [test].

- **The eyes** hang on the AC's own head by 0.106 m, which turns with the body, and stand 0.998 m ahead of it by the way the pilot looks [log: fitted to run91's 8834 frames]. The new solve moves them so.
- **A stick that turns the view**, with the body or on the spot, is the same lateness: the view is carried on by what it turned last. What is left is the first picture of such a turn. On the spot nothing of the
  body tells of the next frame, so the solve is made again when the game begins to write its next pose. [test; the view did not turn once in run91]
- **On run91's own facings** (`arm_grip_selftest <rubiconvr_arm_trace.csv>`, hands and head held still): the gun beside the pilot's hand by over a quarter of a degree in 5135 of 8771 pictures before, in none now.
- **What still moves in the arm while strafing:** the shoulders stand 0.04 m further left or right and 0.14 m nearer or further by the way the hips point, and sink by about 0.3 m as the AC begins to glide [log, run91]; the hand and the gun do
  not. In a whip of 63 degrees the elbow follows at its own speed, up to 0.19 m beside for two pictures [test].
- `facing solved` is the old way.

`vrik: grip:` says how often: `solved again 50 time(s), up to 2.5 deg off, 12.1 to 13.2 ms after the camera write` (made-up numbers).

## 16. The chest on the hips that turn while you fire on the move (2026-12-23, after run93)

The owner, run93 (with sections 14 and 15 in it): "Not shooting it stays put and shooting it doesn't stay put"; with the hand braced against the body it stays, with the arm out "it shifts".

### What the picture says [seen], measured with `tools/arm_truth/drawn_gun.py`

| Firing, the hand held still | The gun beside its solved place |
|---|---|
| on the spot (13:18:14) | swings 0.3 degrees, 32 pictures |
| on the move, five stretches of 2 to 3 s | swings 8 to 11 degrees about the AC's upright, 316 pictures |

- It leaves its place whenever the way the AC walks turns from one of four directions (ahead, back, left, right of its **body**) to the next, comes back within about 0.1 s, and stands right as long
  as the direction stays.
- The AC's body does not turn (0.00 degrees a frame): the game holds its facing while a gun is fired. So section 15 has nothing to do here.
- **Not the cause:** a shot's kick (nothing on the spot), the camera (the wall behind moves 1.2 px from picture to picture, the gun 22), the pilot's hand (still within 0.4 cm), `weight`, `torso off` and `upper game` (the
  owner's test: "No difference").

### What is not proven

**[guess]** The picture is made from the pose's **local** array. There the chest stands turned against the hips of the frame it was solved from. As long as the body turns to where it walks, the hips stand still in the model
and that is no difference. While the facing is held, the hips turn under the chest with every new direction, and the whole upper body is off by what they turned in one frame. It fits the times, the axis, the dying away, and the four
words that made no difference. The size could not be tested: no trace had the hips' turn yet. The way the AC walks stands in for it only roughly (correlation 0.53).

### What is built on it (`waist drawn`, `src/body/WaistNow.h`)

Each time the game has written its pose, the chest's turn in the local array is made anew for the hips it has just written, so that the game's own making of the bones comes out where the chest was solved. In the model array nothing
changes: if the guess is wrong, this does nothing. Only the turn; the chest's place in its parent is left alone (section 14). In the replay: 1.1 m and 14 degrees off before, 0 after, on all four kinds of legs [test]. `waist solved` is
the old way.

### How the next run settles it

1. `on` in `rubiconvr_arm_trace.txt`. Arm out, hand still, fire and strafe: ten seconds as it is, ten seconds with `waist solved` in `rubiconvr_vrik.txt`, on the recording.
2. `python tools/arm_truth/drawn_gun.py <the run> <from> <to>` for both. The trace now has the hips (`hips_*`), the game's own chest (`chest_*`) and the hand as made from the local array (`made_*`). In the second stretch the line `the
   last answer on this frame's hips` must say size 1.0 with a small rest: then it is proven. If another line does, that one is the cause.
3. The log, `vrik: grip:`: `the game's hips turned by up to 12.0 deg between a solve and its frame; made from the local array the hands would stand 0.002 m and 0.0 deg off at most` (made-up numbers).

**Seen on the way, not touched:** in seconds with shots the game moves four helpers at the end of the chest's bones (`Spine_EX`, `Spine1_EX`, `L_` and `R_ClavicleLink_EX`) in one of its two arrays alone, by up to 0.85 m and 32 degrees; an `_EX`
bone is then the worst of the pose in 10 % of the probe's looks, else in 0.2 % [log, runs 58 to 76]. Firing on the spot has them too and the gun stands still, so they are not this fault.
