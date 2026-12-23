# Room scale

Status (2026-12-22, evening): a real step of yours is now **a step of the AC's, at its size** (section 3; branch
`feat/room-step`). Tested offline: `room_scale_selftest`, `room_camera_selftest`, `cam_config_selftest`, and 57 minutes of
recorded heads. **Not in the headset yet.** Off unless `rubiconvr_cam_head.txt` says `roomscale on` (section 5).

**How it ships:** in one place, `src/common/ShippedSwitches.h`: what a player without files gets. Its `rubiconvr_cam_head.txt`
does not have `roomscale on` yet; it goes in there once it has been tried in the headset.

The owner, 2026-12-21: "Wouldn't be a bad idea to start building roomscale since it depends on the camera
and being locked right there with it." The design (DESIGN.md 2, M3): the head camera with "the same room
scale we did for Genkō". You sit or stand in your room; your head moves the view inside the AC's head
(lean, crouch, look around); when you physically walk away from the AC's centre, the AC follows you so the
view never detaches from its body; recentring puts you back at the AC's eyes.

The owner, 2026-12-22: "Let's also set up roomscale movement since we are in a good spot now".

Code: `src/roomscale/StepWatch.h` (pure: what is a step), `WalkGate.h` (pure: when the AC may walk),
`RoomScale.h` (pure: the room, the walk, the settings and their words),
`RoomScaleInput.h` (pure: the stick merge), `RoomScaleLive.cpp` (the settings from the head file, the
camera's call, the AC's ground, the log), `RoomScaleInput.cpp` (the stick); in the camera write, `camwrite/CamMath.h`
`RoomCamera` (pure) and `render/CamWrite.cpp` `RoomView` (marked `--- Room scale ---`). Tests:
`tests/room_scale_selftest.cpp`, `tests/room_camera_selftest.cpp`, the words in `tests/cam_config_selftest.cpp`.

## 1. What Genkō taught (test/beta, 088f0ed6b)

Read from Genkō's `docs/EYE-ANCHOR.md`, `CAMERA-ANCHOR.md`, `LEAN-AND-BODY.md`, `COMFORT.md`,
`src/game/RoomFollow.h`, `src/xr/BodyFollow.h`. What held up in the headset, and the complaints that shaped it:

| Genkō | Numbers | Why (the owner, the bouts) | Here |
|---|---|---|---|
| **The bubble holds the neck, not the eye** | neck model: the eye 10.5 cm in front of and 14.7 cm over the neck pivot | Turning and nodding swing the eye about the neck; clamping the eye made "the world swim" and pushed the view into the body | Same model. Looking around never counts as a step and is never clamped |
| **The anchor is rigid; no eases in series** | CP2077's port: "a VR view must be raw" | Bout 189, "it feels like a ball on a chain": a 0.25 s spring, a 0.05 s guard and a 0.2 s lean each lagged the view | The view is the head 1:1 (scale 1); no easing on it at all. Only the stick push is ramped |
| **The view's bubble** | ellipsoid 15 forward, 5 back, 15 side, 10 up, 5 down cm; last 3 cm a cushion (exponential, same speed at its start) | "I still see through my body": the back and the bottom are short so the eye stays in front of the collar | `reach`, scaled to the AC's head (section 2); the cushion is the last 15 % |
| **What is past the edge is dropped** | `lead` 10 cm at a wall, the rest "consumed" | Stepping back from a wall must move the view at once | The same: past the reach the origin slides with you |
| **The room moves with the body** | strict mode, 8.1: "the camera does not move when he does: the room's centre moves as far" | The view stays where the head is while the body catches up | The AC takes a step of its own size, so the view goes with the AC's walk and comes back to its eyes by the same share |
| **The follow's dead zone** | legacy: start at 8 cm (35 for a lean), stop at 0.5 cm, 14/s of the gap, at most 400 cm/s | Strict (no dead zone) was asked for later ("super sensitive") because the body could be placed exactly | An AC is moved by the stick, not placed: only a step starts it (`bubble` 0.30 m, at a step's height and speed: section 3) |
| **Not while the stick moves him** | `PlayerMoving()`; later the player's moves add on top | The stick is the player's; room scale must not fight it | The player's stick wins at once; the follow fades back over 0.4 s |
| **Walls** | a push back = a wall; let go within 1 cm, turning away, or a 0.5 cm try every 0.3 s | Pushing into a wall forever | No progress for 0.7 s of pushing = a wall, the walk is over; only a new step walks again |
| **Recentre** | the runtime's recentre (`REFERENCE_SPACE_CHANGE_PENDING`) | Put back at the eyes | The same event, the file's change, and a jump no head can make (0.25 m in a frame) |
| **Comfort** | snap turn, vignette; never lower the frame rate | Motion sickness | No new motion that the player did not make, except the AC's own walking |

## 2. The AC's scale

- **`roomscale_scale auto` by default: the eyes' own scale, 1 unless set.** The two eyes are drawn the
  headset's IPD apart times the stereo file's `scale` (or, without stereo, the head moves by the head file's
  `scale`). A lean has to move the view by that same factor: if it moved more, the parallax from moving and
  the parallax between the eyes would disagree and the world would seem to slide whenever you lean (Genkō:
  "a VR view must be raw"; AC-EYES.md 2: "the inner ear and the eye distance agree"). At 1, a 30 cm lean moves
  30 cm inside the AC's head: the AC's rest head is 9.61 m up (AC-EYES.md 1), so it is about six people tall
  and its head 1.5 to 2 m across, roomy for the 0.6 m reach. A 1:1 lean looks small next to the AC, but it is
  the size your eyes measure the world at; leaning moves nearby things (the AC's own arms and weapons) the
  way they should.
- **To feel the AC's size** (the world small, your lean as big as its head): raise the stereo file's `scale`
  (say 4): the eyes and the lean grow together and `auto` follows, so the world stays one size. A number for
  `roomscale_scale` moves only the lean (the eyes keep theirs): for trying, and the log warns about the mismatch.
  A change of the scale in use recentres.
- **`roomscale_radius 0.6`** (AC metres) sets **`reach 0.6 0.4 0.6 0.4 0.6`** (forward, back, side, up,
  down: the radius forward, sideways and down, two thirds of it back and up), Genkō's bubble times about 4:
  short to the back and wider down (a crouch), so the eye stays inside the head's shell. The last 15 % is
  the soft edge: the view slows to a stop there (no snap; it never moves further in a frame than your head
  did); past the reach the excess is dropped, so stepping back moves the view at once.
- **The neck-to-eye lever is not scaled**: nodding feels like your own head at any scale.

**The AC's walk is at the AC's size, the view inside its head at yours.** The arms already work at the AC's size: 1 cm of yours
is 8.19 cm of the AC's (VRIK's scale, from its arm's length; the logs say 8.19 to 8.38 by the parts). So `roomscale_step 8.19`:
a step of 50 cm asks for 4.1 m of the AC's, the same step for its size. `1` is as it was before (the AC goes only as far as
you did), but the recordings speak against it: a stride of the AC's own is already 1 to 2.5 m, so it cannot walk 50 cm.

## 3. A step

### 3.1 How the AC answers the left stick (runs 63 to 79)

The log holds the stick only once a second (`lock:` line); the AC's place for each frame is in `rubiconvr_arm_trace.csv` (runs
71 to 78). `rubiconvr_ac_path.csv` is no help: every folder from run 63 to run 79 holds the same file, written in run 63.

| | measured |
|---|---|
| Walking | **28.7 m/s**, every direction. 17.6 while one arm fires, 14 with both |
| Boost on (X) | about **91 m/s** |
| Between | nothing steady. With the boost on, a stick at 0.70 to 0.78 gave the same 91 |
| Start | full speed after 0.2 to 0.6 s: about 130 m/s2, now and then after a first stride of 0.2 to 0.4 s at 4 to 8 m/s |
| Stop, walking | within 0.05 to 0.1 s of letting go; now and then a last stride of 1 to 2.5 m in 0.3 to 0.6 s |
| Stop, boost | 0.4 to 0.8 s, 15 to 40 m |

**Not known (a guess):** whether a half-tilted stick walks slower: no recording holds one steady while walking. The code works
both ways (tested): it steers by the AC's measured speed, not by the stick. Whether the boost is on cannot be read either; the
brake goes by the speed, and with the boost on it goes further (section 3.4).

### 3.2 What is a step (`StepWatch.h`)

The neck, not the eye, so turning and nodding are nothing. Counted from **where you last stood** (within 6 cm for 0.6 s), so
slow drifting never adds up. A step is:

- **`bubble` 30 cm** level or more (a brisk one from 20 cm: a third less at 1 m/s, by degrees from 0.6 m/s),
- **at a step's height**: leaning swings the neck about the hips (55 cm), so 30 cm of lean lowers it 9 cm, 35 cm 13 cm; a step of
  50 cm lowers it about 4 cm at most. More than 60 % of a lean's drop (or 3.5 cm), down or up, is a lean, a crouch or getting up,
- **faster than 0.35 m/s** at its best, for `hold` 0.05 s,
- while the AC may walk (3.3) and your stick is at rest. Otherwise it is forgotten: a step in a menu or in the air is not walked later.

**The recorded heads** (runs 69 to 78, 57 minutes, 17 of them in play), with every gate of 3.3 taken away: **no walk in play**, three
outside it (run 74, 14 to 18 s in, before the mission: 31 cm at a level height, so by their numbers real steps). The longest movement in play was
21 cm, slow. The margin: at `bubble` 0.20 still none in play, at 0.15 one. They also showed one trap: after a menu the headset's pose
stood still and then leapt 13 and 17 cm in 8 ms (run 69), which first counted as a very quick step. A leap no neck makes (5 cm in one look
and faster than 4 m/s) now starts the count again from there. To repeat it (the recordings stay on the PC):
`build\bin\room_scale_selftest.exe --heads <run>\rubiconvr_hand_trace.csv ...` (`rubiconvr.log` beside it tells what was in play).
Nobody in those recordings meant to step, so how a meant step looks is still a guess.

### 3.3 When the AC may walk (`WalkGate.h`)

In play (the head camera at the AC's eyes: no garage, menu or scene), the game going on, and by the AC's own movement
(`bridge/MoveObjects.h`, read once a game frame on the AC eyes' thread): on the ground (off it for 0.05 s: no walk begins; for
0.12 s: one under way ends, so an edge ends it and a bump does not), not held up by the game (an assault boost), its speed not set by
an animation. **What cannot be read is a no**, and the log says why. `roomscale_ground off` leaves the ground out, for trying only.

### 3.4 The walk (`RoomScale.h`)

It is a left-stick push: the AC walks on its own legs. The push aims at your own speed times `step`, plus what is still to go; it is
let go when the AC would arrive by its coast (`brake`, 0.1 s of its speed). It ends when the AC has gone `step` times your way (within
`stop`, 6 cm of yours); when you come back to it; at a wall (0.7 s of pushing without 25 cm); when it slides along one (3 m, of
which less than 30 % your way); **at once** when you move the stick, leave the ground or recentre. After a wall it does not try again
until your next step.

The simulated AC (the numbers of 3.1), a step of 50 cm in 0.6 s, 4.1 m asked:

| | goes | begins after | walks for |
|---|---|---|---|
| walking, with strides | 5.1 m | 0.33 s | 0.42 s |
| walking, without | 4.1 m | 0.33 s | 0.29 s |
| walking, 80 ms late | 6.0 m | 0.33 s | 0.53 s |
| walking, speed by the stick | 4.2 m | 0.33 s | 0.58 s |
| firing both arms | 4.3 m | 0.33 s | 0.57 s |
| boost on | 6.7 m | 0.33 s | 0.28 s |

Walking 2 m at 1 m/s: 16.9 m (16.4 asked) in one walk, 3.2 m behind at most. A step out and back: it ends where it stood.

**The view** stays your head 1:1 inside the reach and comes back to the AC's eyes by the share of the way the AC has walked: never by
itself, only as the AC moves (in the simulation at most 5 cm in a frame at 90 Hz, while the AC itself goes up to 43 cm).

**The hands, holsters and hips.** VRIK measures the hands from the drawn eye (the room's offset is in it) less the head's own movement,
so they stay where yours are from your head during a walk (the formula: `room_camera_selftest`); the holsters and hip zones hang on your neck in the room and know nothing of
the room's origin.

### 3.5 How a frame goes (RoomScale.h `Step`)

1. The neck: the head (CamWrite's `HeadDelta`: position and rotation since its reference, game handedness)
   less the neck model.
2. Recentre (asked, the first pose, or a jump): the origin is the neck, the view is at the eyes.
3. The AC's move since the last step, in the frame (the eye base's yaw: the AC's facing with `anchor ac`).
4. While it walks after you: its move toward you closes that share of what is left (`step` of its metres for one of yours), and the
   view's origin comes along by the same share. The AC moving by itself or by your stick moves neither.
5. Past the reach, the excess is dropped from the room.
6. A step begins a walk; 3.4 ends it.
7. The push, in the stick's frame.
8. The view: the neck inside the soft reach, times `scale`, plus the eye's swing about the neck since the
   recentre, plus `height`.

## 4. The call sites

**The camera** (`render/CamWrite.cpp`, marked `--- Room scale ---`). `RoomView` hands the room the head's
movement since CamWrite's reference (`g_head`: position and rotation in the reference's yaw frame), the AC's
position (the AC eyes' placement with `anchor ac`, else the game camera that follows it), the frame's yaw
(the eye base's: the AC's facing with `anchor ac`), the stick's yaw (the game's own camera) and the eyes'
scale (for `scale auto`), and gets back the view offset: AC metres in the eye base's frame, already scaled,
the neck held inside the reach. Calls within 2 ms share one step (several cameras a frame).

- `Compose` (the head file alone): `RoomCamera(eyeBase, head rotation, view, 0)` in place of
  `HeadCamera(eyeBase, head, scale)`.
- `ComposeEye` (stereo: the alternating eyes, and native stereo's left eye): `RoomCamera(eyeBase, the eye's
  rotation, view, the eye's offset from the head times ipd and scale)` in place of the eye's raw pose. Both
  eyes get the same `view`, so the eye distance is never squeezed by the reach. **Native stereo's right eye**
  is the replay's: the left eye's written camera moved by `sp.shift` (the eyes' distance) along its own right
  axis (`nstereo::Patch`), so it carries the same room offset; `room_camera_selftest` checks that the patched
  right eye equals the right eye composed on its own, inside the reach and held at it.
- What the headset's layer is told for each eye (its pose in LOCAL) is unchanged: the real eye pose, so the
  compositor's reprojection corrects only for the head's motion since the render.
- At scale 1 inside the reach the camera is exactly the camera from before (both paths; tested).

**The recentre.** CamWrite takes a new head reference (and calls `roomscale::Recentre()`) on the first pose,
on every edit of the head file (`recenter` is a word that says so), and, with room scale on, on the runtime's
recentre: `xr/XrScreen.cpp` passes `XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING`'s `changeTime` to
`camwrite::RecentreHead`, and the watcher re-takes the reference at the first pose at or after it (at most
1 s later), so the poses are already in the new space: the view goes back to the AC's eyes, facing its front.

**The input** (added): `xr/XrInput.cpp Sync`, after the left stick is read and before `padmap::Map`:
`roomscale::MergeLeftStick(&c.lx, &c.ly);` (marked `--- Room scale ---`). The follow arrives in the raw
units PadMap's dead zone expects. Known limit: with a real gamepad, a follow on the VR stick overrides the
real pad's left stick (PadMap's `Merge` takes the VR stick when it is off centre).
The input hooks then turn the whole left stick to where the player looks (LOCK-ON.md 3.4), so `stickYaw` is the
game camera's yaw plus that turn; and the follow rests while the game stands still (its pause menu).

**Start** (added): `loader/AsiMain.cpp`, `rv::roomscale::Start()` (the log thread).

## 5. The switch: words in `rubiconvr_cam_head.txt`

Room scale lives in the head camera's file (it needs the head camera; `anchor ac` puts it at the AC's eyes).
Off by default. Re-read every 250 ms; every edit recentres.

| Word | Default | What |
|---|---|---|
| `roomscale off\|on\|standing\|seated` | off | on = standing: a real step makes the AC take one of its own; seated: lean only, the AC never walks |
| `roomscale_scale auto\|<x>` | auto | AC metres of view per metre of your head; auto = the eyes' scale (section 2) |
| `roomscale_radius <m>` | 0.6 | the reach: forward, side and down; back and up two thirds of it (section 2) |
| `recenter` (or `recentre`) | | names the recentre that any edit of the file does |
| `roomscale_step <x>` | 8.19 | how far the AC walks for each metre of yours: 1..20; 1 = only as far as you |
| `roomscale_bubble <m>` | 0.30 | how long a step must be; shorter: sooner and more eager |
| `roomscale_brake <s>` | 0.1 | the AC's coast: more = the push is let go sooner (it goes too far), less = later (it stops short) |
| `roomscale_ground on\|off` | on | off: the ground is not asked before a walk (3.3), for trying only |
| `roomscale_<word>` | | the room's other words (`RoomScale.h`): `hold`, `stop`, `follow on\|off`, `stick` (the most pushed, 0.35..1), `reach` (one or five numbers; after `radius` it wins), `height` |

Room scale also needs the head's position (`position on`, the default, in the head file; in the stereo file
with stereo), and does nothing while the camera write leaves the game's camera alone (the garage, menus, the
AC not found with `anchor ac`).

The log: `cam: rubiconvr_cam_head.txt: the head-tracked camera ON (roomscale on; ...)`, then `room: room
scale ON (standing, rubiconvr_cam_head.txt): scale auto (the eyes' scale), reach 0.60 0.40 0.60 0.40 0.60 m
...; a step is 0.30 m in 0.05 s or longer, the AC walks 8.19 m for each of yours, ...; recentred`, then once a second while the
camera calls it: `room: head offset (x, y, z) m in the AC's frame (M at most; N of N steps placed); scale S (auto: the eyes'); <ready for a
step, WALKING after you, or no walk now: why>; longest movement D m, +H m up: <why it was no step>; stick added (x, y), A at most,
its share F; S walks, W walls, ...`. Each walk has two lines more: `room: a STEP (...): 0.32 m to +4 deg ..., -0.02 m up, 0.95 m/s; ...: it walks
after you` and `room: the walk is over (...): <why>; you went 0.51 m, the AC 4.6 m your way ...`. A runtime recentre
adds `cam: the headset was recentred: the head's reference taken again in the new space (room scale) ...`.

## 6. The headset test

In a mission or the training area, on flat ground, standing, a clear 2 m of floor, `anchor ac` and `roomscale on`. Record the bout.

1. **Play on the spot** for a minute: look around, lean, crouch, swing the sword, reach for the holsters and hips. The AC must not
   walk. Log: no `a STEP` line.
2. **One real step** forward, then back, then to each side, standing a second between: the AC takes one each time, about as far for its
   size, and the view is at its eyes again. The hands stay yours. Too far or too short: `roomscale_step`, `roomscale_brake`; too late:
   `roomscale_bubble 0.2`.
3. **Two or three steps on**, then the stick in the middle of a step: the AC keeps up; the stick wins at once.
4. **Step at a wall and at an edge**: it gives up within a second or so; over the edge it stops pushing.

Later: with the boost on (it goes further); firing (slower); the headset's recentre (the view back at the AC's eyes); `roomscale
seated` (leaning only); one eye closed, then the other, while leaning; far forward and down: the view slows to a stop inside the AC's head.

What only the headset can show: how it feels that the AC sets off a third of a second after you do; whether it goes as far as you expect;
whether a half stick walks slower; whether the game sets the AC's speed itself while it simply stands or walks (the log then says `in an
animation` all the time; `roomscale_ground off` gets past it).

## 7. Left for later

- **Moving the AC by the exact distance** (`bridge::Mover::Ask(Channel::Add)`: a velocity for one frame, as the sword's lunge uses): no
  overshoot, but the legs would not move: the AC would slide. Worth trying only for the last metre.
- Beginning with the lift of the foot (the neck's sway to the other side) instead of 20 to 30 cm on: the recordings do not hold enough
  steps to learn it from.
