# Room scale

Status (2026-12-22): built on `feat/room-scale`, **wired into the camera write** on `feat/int-roomscale`
(with the AC's eyes and native stereo), tested offline (`room_scale_selftest`, `room_camera_selftest`,
`cam_config_selftest`). **Not in the headset yet.** Off unless `rubiconvr_cam_head.txt` says `roomscale on`
(section 5); the separate `rubiconvr_roomscale.txt` of the first build is no longer read.

The owner, 2026-12-21: "Wouldn't be a bad idea to start building roomscale since it depends on the camera
and being locked right there with it." The design (DESIGN.md 2, M3): the head camera with "the same room
scale we did for Genkō". You sit or stand in your room; your head moves the view inside the AC's head
(lean, crouch, look around); when you physically walk away from the AC's centre, the AC follows you so the
view never detaches from its body; recentring puts you back at the AC's eyes.

Code: `src/roomscale/RoomScale.h` (pure: the room, the follow, the settings and their words),
`RoomScaleInput.h` (pure: the stick merge), `RoomScaleLive.cpp` (the settings from the head file, the
camera's call, the log), `RoomScaleInput.cpp` (the stick); in the camera write, `camwrite/CamMath.h`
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
| **The room moves with the body** | strict mode, 8.1: "the camera does not move when he does: the room's centre moves as far" | The view stays where the head is while the body catches up | The origin slides by the AC's move toward you; the view stays put in the world |
| **The follow's dead zone** | legacy: start at 8 cm (35 for a lean), stop at 0.5 cm, 14/s of the gap, at most 400 cm/s | Strict (no dead zone) was asked for later ("super sensitive") because the body could be placed exactly | An AC is moved by the stick, not placed: a dead zone (`bubble` 0.30 m, about Genkō's lean) and a `hold` |
| **Not while the stick moves him** | `PlayerMoving()`; later the player's moves add on top | The stick is the player's; room scale must not fight it | The player's stick wins at once; the follow fades back over 0.4 s |
| **Walls** | a push back = a wall; let go within 1 cm, turning away, or a 0.5 cm try every 0.3 s | Pushing into a wall forever | No progress for 1.2 s = a wall; let go 10 cm back, 45 degrees away, or try again after 3 s |
| **Recentre** | the runtime's recentre (`REFERENCE_SPACE_CHANGE_PENDING`) | Put back at the eyes | The same event, the file's change, and a jump no head can make (0.25 m in a frame) |
| **Comfort** | snap turn, vignette; never lower the frame rate | Motion sickness | No new motion that the player did not make, except the AC's follow, which keeps the view still in the world |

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
- **`bubble 0.30`** (room metres): a lean (Genkō's 35 cm lean start) never walks the AC; a step does. It is
  capped at 80 % of the reach's smallest level half axis over the scale, so a larger `scale` cannot make the
  reach hold the view before the follow can start.
- **The neck-to-eye lever is not scaled**: nodding feels like your own head at any scale.
- **The follow's push** (`stick 0.5` at most; never under 20 % of it while following, or the last
  centimetres are never walked): grows with the distance (smoothstep from `stop` over 0.35 m), rises at most
  2.5 a second and falls at most 6, and is cut to zero whenever the AC's speed toward you would close the gap
  within its coast: `brake` (0.3 s) plus the push's fall plus the speed's smoothing. The AC's speed per
  stick and its momentum are not known yet: `roomscale_stick` and `roomscale_brake` are the live words.

## 3. How a frame goes (RoomScale.h `Step`)

1. The neck: the head (CamWrite's `HeadDelta`: position and rotation since its reference, game handedness)
   less the neck model.
2. Recentre (asked, the first pose, or a jump): the origin is the neck, the view is at the eyes.
3. The AC's move since the last step, in the frame (the eye base's yaw: the AC's facing with `anchor ac`).
4. While our push or its coast moves the AC toward you, the origin slides as far (never past you, and not
   at all while your own stick drives it).
5. Past the reach, the excess is dropped from the room.
6. The follow: outside the bubble for `hold` starts it; under `stop` ends it; 1.2 s without 3 cm of progress
   is a wall.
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
| `roomscale off\|on\|standing\|seated` | off | on = standing: a step away makes the AC walk after you; seated: lean only, the AC never walks |
| `roomscale_scale auto\|<x>` | auto | AC metres of view per metre of your head; auto = the eyes' scale (section 2) |
| `roomscale_radius <m>` | 0.6 | the reach: forward, side and down; back and up two thirds of it (section 2) |
| `recenter` (or `recentre`) | | names the recentre that any edit of the file does |
| `roomscale_<word>` | | the room's other words (`RoomScale.h`): `bubble`, `hold`, `stop`, `follow on\|off`, `stick`, `brake`, `reach` (one or five numbers; after `radius` it wins), `height` |

Room scale also needs the head's position (`position on`, the default, in the head file; in the stereo file
with stereo), and does nothing while the camera write leaves the game's camera alone (the garage, menus, the
AC not found with `anchor ac`).

The log: `cam: rubiconvr_cam_head.txt: the head-tracked camera ON (roomscale on; ...)`, then `room: room
scale ON (standing, rubiconvr_cam_head.txt): scale auto (the eyes' scale), reach 0.60 0.40 0.60 0.40 0.60 m
...; recentred`, then once a second while the camera calls it:
`room: head offset (x, y, z) m in the AC's frame (M at most; N of N steps placed); scale S (auto: the eyes'),
bubble B m in effect; follow ON|off (...; S started, W walls); stick added (x, y), A at most, the follow's
share F; origin drift D m from the recentre (slid A, dropped B this second); R recentres`. A runtime recentre
adds `cam: the headset was recentred: the head's reference taken again in the new space (room scale) ...`.

## 6. The headset test

Start from the launcher with `rubiconvr_cam_head.txt` holding `anchor ac` and `roomscale on` (with native
stereo's `rubiconvr_native.txt` as in the eye-render tests), in a mission or the training area, standing, a
clear 2 m of floor. Record the bout.

1. **Lean** forward, sideways, crouch (each under 30 cm): the view moves 1:1 inside the AC's head; the AC
   does not move. Log: `follow off`, `stick added (0.00, 0.00)`.
2. **Look around** (turn on the spot, nod): no follow, no drift. Log: offset under 0.1 m.
3. **Step forward one pace** and stand: after about a quarter second the AC walks forward and stops under
   you; the world does not jump. Log: `follow ON`, then `off`; `origin drift` about the pace.
   Too eager or too far: `roomscale_stick 0.3`; it overshoots (the world slides past you): `roomscale_brake 0.5`.
4. **Step back, to the sides**: the same, each way.
5. **Hold the left stick while stepping**: the stick wins (no tug of war); let go, the AC finishes the follow.
6. **Walk into a wall** (step toward one): the AC pushes, gives up within about 1.2 s; `walls 1`.
7. **Recentre** (turn 90 degrees and step aside, then hold the Quest's Oculus button): the view back at the AC's
   eyes, facing its front. Log: `cam: the headset was recentred: ...` and `recentres` +1. Saving the head
   file (or adding `recenter`) does the same.
8. **Seated**: `roomscale seated` in the head file: leaning moves the view, the AC never walks.
9. **Both eyes**: close one eye, then the other, while leaning: both views move together and nothing doubles
   (the right eye is the replay's).
10. **Scale**: `roomscale_scale 2` (lean only, expect the world to slide: the log warns), then back to `auto`;
    then the stereo file's `scale 3` with `auto` (the giant: the world small, consistent).
11. **The reach**: lean far forward and down: the view slows to a stop just inside the AC's head and comes
    back at once; `roomscale_radius 0.3` makes it tighter.
