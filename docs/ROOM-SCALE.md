# Room scale

Status (2026-12-21): built on `feat/room-scale`, tested offline (`room_scale_selftest`, 81 checks; all 26
self-tests pass). **Not in the headset yet**, and not yet wired into the camera: the camera's one call
(below) is added when this merges with the AC eye anchor (`feat/ac-eyes`). Off unless
`rubiconvr_roomscale.txt` is next to the game's exe.

The owner, 2026-12-21: "Wouldn't be a bad idea to start building roomscale since it depends on the camera
and being locked right there with it." The design (DESIGN.md 2, M3): the head camera with "the same room
scale we did for Genkō". You sit or stand in your room; your head moves the view inside the AC's head
(lean, crouch, look around); when you physically walk away from the AC's centre, the AC follows you so the
view never detaches from its body; recentring puts you back at the AC's eyes.

Code: `src/roomscale/RoomScale.h` (pure: the room, the follow, the settings), `RoomScaleInput.h` (pure: the
stick merge), `RoomScaleLive.cpp` (the file, the camera's call, the log), `RoomScaleInput.cpp` (the stick).
Tests: `tests/room_scale_selftest.cpp`.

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

- **`scale 1` by default.** A 20 cm lean moves the view 20 cm inside the AC's head: you lean in a
  cockpit-sized head, not across the battlefield. The AC is about 10 times a person (its head 1.5 to 2 m
  across), so the default reach fits in it.
- **`reach 0.6 0.4 0.6 0.4 0.6`** (AC metres: forward, back, side, up, down), Genkō's bubble times about 4:
  short to the back and wider down (a crouch), so the eye stays inside the head's shell. The last 15 % is
  the soft edge.
- **`bubble 0.30`** (room metres): a lean (Genkō's 35 cm lean start) never walks the AC; a step does. It is
  capped at 80 % of the reach's smallest level half axis over the scale, so a larger `scale` cannot make the
  reach hold the view before the follow can start.
- **The neck-to-eye lever is not scaled**: nodding feels like your own head at any scale.
- **The follow's push** (`stick 0.5` at most; never under 20 % of it while following, or the last
  centimetres are never walked): grows with the distance (smoothstep from `stop` over 0.35 m), rises at most
  2.5 a second and falls at most 6, and is cut to zero whenever the AC's speed toward you would close the gap
  within its coast: `brake` (0.3 s) plus the push's fall plus the speed's smoothing. The AC's speed per
  stick and its momentum are not known yet: `stick` and `brake` are the live words.

## 3. How a frame goes (RoomScale.h `Step`)

1. The neck: the head (CamWrite's `HeadDelta`: position and rotation since its reference, game handedness)
   less the neck model.
2. Recentre (asked, the first pose, or a jump): the origin is the neck, the view is at the eyes.
3. The AC's move since the last step, in the frame (the game camera's yaw now; the eye anchor's later).
4. While our push or its coast moves the AC toward you, the origin slides as far (never past you, and not
   at all while your own stick drives it).
5. Past the reach, the excess is dropped from the room.
6. The follow: outside the bubble for `hold` starts it; under `stop` ends it; 1.2 s without 3 cm of progress
   is a wall.
7. The push, in the stick's frame.
8. The view: the neck inside the soft reach, times `scale`, plus the eye's swing about the neck since the
   recentre, plus `height`.

## 4. The call sites

**The camera** (not added here: CamWrite belongs to the eye-anchor work). In `CamWrite.cpp Compose`,
inside `if (s.head && g_haveHead)`, in place of `p = HeadCamera(p, h, s.headCfg.scale);` (and
`#include "roomscale/RoomScaleLive.h"`); compiled against today's main:

```cpp
        float scale = s.headCfg.scale;
        // --- Room scale --- (src/roomscale/RoomScaleLive.h): the neck held in the AC's reach, the AC
        // walked after you; in place of the head's raw movement times scale.
        roomscale::CameraIn rin;
        rin.head[0] = g_head.pos.x; rin.head[1] = g_head.pos.y; rin.head[2] = g_head.pos.z;
        rin.q = g_head.q;
        rin.acValid = true;                              // or the eye anchor's pose (acEyes::Latest)
        rin.ac[0] = p.pos.x; rin.ac[1] = p.pos.y; rin.ac[2] = p.pos.z;
        rin.frameYaw = roomscale::YawFromForward(p.fwd.x, p.fwd.z);  // HeadCamera's YawFrame
        float room[3];
        if (s.headCfg.position && roomscale::OnCamera(rin, room)) {
            h.pos = {room[0], room[1], room[2]};
            scale = 1.0f;                                // already scaled
        }
        p = HeadCamera(p, h, scale);
```

and `roomscale::Recentre();` where CamWrite takes a new reference (`g_haveRef = false`). With the eye
anchor: `rin.ac` is the AC's position and `rin.frameYaw` its yaw (the frame the eye offset is placed in);
`rin.stickYaw` the game camera's yaw if the stick moves along the camera and not the body. Calls within
2 ms of each other share one step, so several cameras per frame are fine.

**The input** (added): `xr/XrInput.cpp Sync`, after the left stick is read and before `padmap::Map`:
`roomscale::MergeLeftStick(&c.lx, &c.ly);` (marked `--- Room scale ---`). The follow arrives in the raw
units PadMap's dead zone expects. Known limit: with a real gamepad, a follow on the VR stick overrides the
real pad's left stick (PadMap's `Merge` takes the VR stick when it is off centre).

**The recentre** (added): `xr/XrScreen.cpp`, at `XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING`.
**Start** (added): `loader/AsiMain.cpp`, `rv::roomscale::Start()` (a thread that reads the file every
0.5 s and writes the log).

## 5. The switch

`rubiconvr_roomscale.txt` (the words are in `RoomScale.h`): `scale`, `bubble`, `hold`, `stop`,
`follow on|off`, `seated` / `standing` (seated: no follow unless `follow on` comes after it), `stick`,
`brake`, `reach` (one or five numbers), `height`. An empty file is all defaults. Read every half second;
a change recentres.

The log: `room: rubiconvr_roomscale.txt there: room scale ON (standing): scale 1.00, bubble 0.30 m ...`,
then once a second while the camera calls it:
`room: head offset (x, y, z) m in the AC's frame (M at most; N of N steps placed); follow ON|off (...; S
started, W walls); stick added (x, y), A at most, the follow's share F; origin drift D m from the recentre
(slid A, dropped B this second); R recentres`.

## 6. The headset test (after the camera call is in)

Start from the launcher with `rubiconvr_cam_head.txt` and `rubiconvr_roomscale.txt` (empty), in a
mission or the training area, standing, a clear 2 m of floor. Record the bout.

1. **Lean** forward, sideways, crouch (each under 30 cm): the view moves 1:1 inside the AC's head; the AC
   does not move. Log: `follow off`, `stick added (0.00, 0.00)`.
2. **Look around** (turn on the spot, nod): no follow, no drift. Log: offset under 0.1 m.
3. **Step forward one pace** and stand: after about a quarter second the AC walks forward and stops under
   you; the world does not jump. Log: `follow ON`, then `off`; `origin drift` about the pace.
   Too eager or too far: `stick 0.3`; it overshoots (the world slides past you): `brake 0.5`.
4. **Step back, to the sides**: the same, each way.
5. **Hold the left stick while stepping**: the stick wins (no tug of war); let go, the AC finishes the follow.
6. **Walk into a wall** (step toward one): the AC pushes, gives up within about 1.2 s; `walls 1`.
7. **Recentre** (hold the Quest's Oculus button): the view back at the AC's eyes. Log: `recentres` +1.
8. **Seated**: `seated` in the file: leaning moves the view, the AC never walks.
