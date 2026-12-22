# The AC's eyes (M3, first step)

The owner, 2026-12-21: "Want to start hooking VR camera in mech?" DESIGN 5e / M3: the head camera sits at
the AC's eyes, your head moves it (Genkō-style room scale: lean and look around inside the AC's head), the
AC's own head is hidden from the view and nearby geometry culled, with a VRIK body later.

Status: built on `feat/ac-eyes`, self-tested, **not run in the game yet**. Everything about where the
game keeps the AC's pose is a guess until the first live run's `rubiconvr_body_probe.log`.

Code: `src/body/BodyPose.h` (bone maths), `src/body/Havok.h` (hkaSkeleton, RTTI, debug names),
`src/body/BodyFind.h` (the player, the walk, the skeleton, the pose, the frame read), `src/body/AcEyes.h`
and `.cpp` (the eye anchor, the finder thread, the probe's log), wired into `src/render/CamWrite.cpp` in
blocks marked `--- AC eyes ---`. Self-tests: `body_pose_selftest`, `body_find_selftest`,
`ac_eyes_selftest`, and new checks in `cam_config_selftest` and `bridge_objects_selftest`.

## 1. Finding the AC's bones (read-only, through the bridge)

VRIK-BODIES.md 6, V1 steps 1-4b and 6. Every read goes through `bridge::Mem()` (guarded, page-checked);
nothing is written; nothing in the exe is touched.

| Step | How | Guess until live |
|---|---|---|
| 1. The player | `[WorldChrMan] + 0xA5A0`, checked by PlayerIns' vtable; else the first pointer in WorldChrMan's 0xAF00 bytes with that vtable (the log says "FOUND BY SCAN" and the offset) | `+0xA5A0` [guess, VRIK-BODIES 2.3] |
| 2. The walk | pointers out of the player, breadth first: 5 levels, 6000 objects, 0x2000 bytes of the player, 0x800 of an object with a vtable, 0x200 of one without (followed only 2 levels deep); never into the exe's image, never out of another PlayerIns or WorldChrMan, never past an hkaSkeleton. Each object keeps its path (the offsets from the player). The probe names each object by its **RTTI class** (the locator at vtable - 8) and its debug name at +0x48 | that the AC's skeleton and pose are within 5 levels; that RTTI is present for the game's classes |
| 3. The skeleton | walked objects with hkaSkeleton's vtable, parsed with Havok's public 64-bit layout (parents, bones {name, lock}, reference hkQsTransforms as hkArrays {pointer, int32 size, int32 capacity}); the arrays are tried at +0x18, +0x10 and +0x20, the parents must form a tree, 90 % of the names must read. The AC's is the nearest with `Neck` and `Pelvis` | the field layout (tried three ways) |
| 4. The pose | any {pointer, count = bones} or {begin, end} pair in the walked objects whose buffer holds that many plausible hkQsTransforms (0x30) or 4x4 rows (0x40), and fits the skeleton: **local** (each bone at its rest offset) or **hierarchical** (each bone its rest length from its parent: true in model and world space alike, with no axis convention assumed). The reference pose is left out. A hierarchical buffer near the camera is world space; near the origin, model space, which then needs a **placement**: a rigid world matrix, in the pose's object or its parents first, that puts the anchor bone within 40 m of the camera | all of it: which buffer the game draws from (`m_drawPose` +0x640?), and the placement |
| Ranking | usable (world, or model + placement) > moving (two looks 300 ms apart) > world > hierarchical > nearer the player | |

A pose buffer seen from two objects keeps the smaller offset (the walk reads past an object's end, so a
large offset may be the neighbour's field).

**Every frame** the chosen paths are followed again from the player (each step re-read, the end's vtable
checked, the buffer's count checked): a moved or freed object is refused, never read as something else.
About a second of failed reads makes the finder look again; a new player object (a new sortie) too.

## 2. The anchor rule

```
eye    = anchor bone (Head, else Neck; `bone NAME`) + eye_up (world up) + eye_forward (along the facing, on the floor)
facing = the game camera's yaw (default) | the AC body's yaw (`facing body`: the placement's +Z, when known)
view   = eye + the head's room-scale movement in the facing's frame x scale;  orientation = facing's yaw x head rotation
```

- **Nothing is smoothed.** The bone is read right after the game writes its camera, and the game draws the
  AC's pose (`ChrIns_UpdateDraw`) before `CameraStep` (VRIK-BODIES 2.2): the eye is this frame's.
- **Facing: the camera's yaw by default.** The game turns the AC to where the camera aims, the camera's
  matrix is already verified, and a body yaw needs the model's placement (and which axis is its forward),
  both unknown until live. `facing body` is there to compare; the probe logs both yaws every second.
- **Scale 1 by default (real metres).** Leaning 30 cm moves the eye 30 cm: inside the AC's head, as the
  owner asked, and matched to what the inner ear feels and to the (unscaled) eye distance, so the world
  keeps its size. An AC is about 10 m tall; `scale 5` makes you the AC (a 30 cm lean is 1.5 m, out of
  the head), for trying.
- **Defaults 0.8 m forward, 0.6 m up** from the bone: in front of an AC head's face (about a metre deep),
  so the head mesh is behind the camera; tuned live.
- **Fall-back:** no anchor (not found yet, a menu or the garage, a failed read) uses the game camera's own
  position, exactly `anchor camera`, with one `cam:` log line each way.

## 3. The near plane and hiding the head

`near N` (metres) writes the camera's five near-plane copies (+0x9C +0xA0 +0xA4 +0xB4 +0xB8, NATIVE-STEREO
6; the game's is 0.1 in missions) through the bridge's camera view (vtable checked, heap only), the FOV
write's way: a value that is not ours is the game's, ours replaces it, removing the word puts the game's
back. It is the quick cull while the head (or the core's top) fills the view. The log line each second
says the game's near and ours.

The real head hide (view only, the shadow keeps the head) is later work. In order (VRIK-BODIES 3):
1. **The camera fade** (`CamFadePlayerModelTargetAlpha`, `CameraDitherFadeID`, separate `DitherFade` and
   `ShadowDitherFade`): the game already fades the AC near the camera, maybe per part and view-only. Test
   with the camera inside the head: does the head fade, the whole AC, or nothing?
2. **The Helmet slot's model**: the probe lists the part models (RTTI `...PartsModel...` / `...ModelItem`)
   with their debug names; find the head's, then a per-model display mask (`primDispMask_00..31`,
   `DivisionDrawMask%d`) or visibility flag that the main view honours and the shadow pass does not.
3. **Its draw calls** (Genkō HEAD-SHADOW-PLAN 6): mark the head part's draws by the NS probe's pass data
   (its bone palette's constant buffer or its vertex buffers) and skip them in the main view only.

Never collapse the head's bones: one pose feeds every pass, so the shadow would lose the head too (Genkō
HEAD-SHADOW-PLAN 2).

## 4. The body probe (`rubiconvr_body_probe.txt`)

An empty file next to the game's exe. Without it, the finder still runs when the head file says
`anchor ac`, with its summary in `rubiconvr.log` (`body:` lines). With it, `rubiconvr_body_probe.log`
next to the exe gets, once per player object:

- `find:` the player (and whether it was at +0xA5A0 or found by scan), the camera;
- `walk:` every walked object with a vtable to depth 2, and deeper ones whose class names a skeleton,
  pose, model, animation, dummy point, part, physics, behaviour or chr (800 lines at most): path,
  address, vtable RVA, RTTI class, debug name;
- `skeleton:` each hkaSkeleton: path, name, bone count, whether it is the AC's body;
- `bones:` the AC skeleton's every bone `index name<parent>`, 8 a line;
- `arm:` below `L_ArmJoint` and `R_ArmJoint`, every bone with its parent and rest length (step 4b: are
  there fingers?);
- `pose:` every candidate buffer: path, layout, local or hierarchical (how many bones fit), world or model
  space, placement, the anchor bone's position, moving or still; `find: CHOSEN`;
- `dummy:` the model items' `+0x650` (`m_mdlDmypolyPose`) and `+0x640` (`m_drawPose`) targets: their rigid
  matrices and each one's distance from the anchor bone (step 6: the eye's dummy point);

and every second: `bones:` Pelvis, Spine1, Neck, Head, the clavicles and arm joints in the world next to
the camera; `arm:` each ArmJoint and two bones down with the segment lengths; `yaw:` the placement's yaw
against the camera's.

## 5. The live test

Files next to `armoredcore6.exe`:

- `rubiconvr_body_probe.txt`: empty.
- `rubiconvr_cam_head.txt`:
  ```
  anchor ac
  ```
  (add `near 1` if the head fills the view; `facing body` to compare; `eye_forward`/`eye_up` to tune).

Where: a mission (or the AC test / simulator), standing, then moving, boosting and turning; also the
garage and a menu to see the fall-back.

| What you see | What it means | Next |
|---|---|---|
| The view from the AC's head: the arena at the AC's height, the arms and weapons below when you look down; lean and look around from there | it works | tune `eye_forward`/`eye_up`/`near`; then the head hide |
| The chase camera as before, `cam: AC eyes: no anchor (...)` in rubiconvr.log | the bones were not found or the read fails | `rubiconvr_body_probe.log`: which step (`find:` / `skeleton:` / `pose:`) |
| The view inside or blocked by the head or the core | the eye is inside the mesh | `near 1` (or 2), or `eye_forward 1.5` |
| The view jumps between two places, or floats away from the AC | a pose copy or the wrong placement chosen | the `pose:` lines: which buffer moved; the `yaw:` line |
| The view lags or wobbles behind the AC when boosting | the pose is a frame late against the camera | the `cam:` per-second line: the anchor's distance from the game camera |

Sources: VRIK-BODIES.md 2-3 and 6, NATIVE-STEREO-RESEARCH.md 6; Genkō (MIT, same author)
`docs/EYE-ANCHOR.md` and `CAMERA-ANCHOR.md` (one rigid anchor, no smoothing chain), `HEAD-SHADOW-PLAN.md`;
Havok's public SDK headers for the hkaSkeleton/hkArray/hkQsTransform field order; MSVC's documented RTTI
layout (the complete object locator and type descriptor).
