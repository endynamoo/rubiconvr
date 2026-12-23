# The camera trace

The instrument for "the camera ping-pongs slightly back and forth" and "over time the camera disconnects
from the head bone" (the owner, run46 to run48, 2026-12-22). Three fixes were guessed from once-a-second
log lines and none cured it; nobody had seen the per-frame signal. The trace records every camera write
for a few seconds and names the series that reverses.

Status: built and self-tested (C++ and Python, synthetic traces). **Not run in the game yet.**

Code: `src/camtrace/CamTrace.h` (pure: the switch file, the record, the ring, the CSV, the statistics),
`src/render/CamTraceLive.cpp` (its low-priority thread: the file, the ring's memory, the CSV, the log),
the blocks marked `--- Cam trace ---` in `src/render/CamWrite.cpp` (the record of one camera of one pass)
and in `src/body/AcEyes.h/.cpp` (`Anchor::tr`: what the anchor read was made of),
`tools/cam_trace_report.py`. Tests: `cam_trace_selftest`, `python -I tests/cam_trace_report_test.py`.

## Using it

1. In a sortie, with the head camera on, save `rubiconvr_cam_trace.txt` next to the game:

   ```
   on
   seconds 10
   ```

   Words: `on` / `off`; `seconds <n>` (1 to 120, default 10); `reversal_mm <x>` (the kink that counts as a
   ping-pong, default 1). Every save with `on` records the next window; save the file again to record
   again. A file already there at start-up records nothing (the log says so).
2. Move as when the ping-pong shows (walk, boost, turn; stand still for a second or two as well).
3. When the window is over the mod writes `rubiconvr_cam_trace.csv` next to the game and logs
   `cam trace:` lines in `rubiconvr.log`: one per series and a summary.
4. `python -I tools/cam_trace_report.py <path>\rubiconvr_cam_trace.csv`
   (`--cam N`, `--reversal-mm X`, `--smooth-seconds S`).

## What it costs

Off: one relaxed atomic load per game write of a camera, and a thread that looks at the file's time four
times a second. On: per record two atomic adds, one load and 256 bytes of stores, no lock, no allocation,
no I/O (the ring, 65536 records = 16 MB, is allocated and touched by the trace's thread before it arms,
and freed after the dump). The anchor thread always fills `Anchor::tr` (one QueryPerformanceCounter and
about 70 bytes more in its published copy). The CSV and the statistics are made on the trace's thread at
the lowest priority after the window.

## The record

One per camera slot per game write the watcher saw, and one per new value of ours without a game write
(the head moving between game writes, without stereo). 256 bytes (`camtrace::Record`):

| Offset | Field | |
|---|---|---|
| 0 | `int64 qpc` | QueryPerformanceCounter when the game's write was seen (else at ours) |
| 8 | `uint64 present` | real Presents so far |
| 16 | `int64 anchorQpc` | QPC of the anchor thread's read (the age is `qpc - anchorQpc`) |
| 24 | `uint32 seq, anchorSeq, anchorKick, headFrame, waitUs, flags` | the record's number; the anchor's read counter and the Kick it came after; the head pose's frame id; KickAndWait's wait; the flags |
| 48 | `uint8 cam, source, lockState, acState; int8 eye; pad[3]` | slot 0..3; 0 watcher / 1 Present / 2 main / 3 GX; body lock 0 waiting / 1 idle / 2 turning / 3 locked / 4 still; the AC eyes' state; the eye (-1 not stereo) |
| 56 | `float game[6]` | the game's camera: position, forward |
| 80 | `float ours[6]` | what we wrote: position, forward |
| 104 | `float bone[3], acPos[3]` | the anchor as used (after the shift onto the rig and the step ahead) |
| 128 | `float rawBone[3], rawAc[3]` | the bone and PlayerIns +0x5F0 as read |
| 152 | `float rig[3], rigOff[3]` | ChrFollowCam2 +0x160 as read; the averaged offset to +0x5F0 in use |
| 176 | `float headPos[3], headQ[4]` | the head from its start (metres; x, y, z, w) |
| 204 | `float baseYaw` | the yaw the view turned from (radians) |
| 208 | `float lockBase, mechYaw, inject, lockHead` | body lock: the view's base, the mech's front (degrees), the auto-turn's stick, the head's yaw |
| 224 | `float room[3]` | room scale's head centre |
| 236 | `float shift` | native stereo: the right eye's distance |
| 240 | `float step[3], gameFov` | the step ahead added to the anchor (the AC's velocity x the read's age, 3027ef0); the game's vertical FOV |

Flags: 1 game write, 2 ours written, 4 an anchor, 8 bone from the moving pose, 0x10 kicked, 0x20 the
kick was waited for and timed out (never set since 3027ef0 took the wait out), 0x40 the anchor was a held one (the newest read failed), 0x80 the rig was read, 0x100 the
gate on, 0x200 a head pose, 0x400 room scale, 0x800 stereo, 0x1000 native stereo, 0x2000 the view turned
from the body lock's base, 0x4000 the eyes faced the body's yaw.

## The CSV

One row per record, 80 columns (`camtrace::kCsvHeader`; the report's test checks the two lists match):

```
seq,t_us,present,cam,source,flags,game_write,wrote,have_anchor,from_pose,kicked,kick_timeout,wait_us,
anchor_held,rig_ok,gate_on,have_head,room_on,stereo,native,view_yaw_lock,body_facing,ac_state,
game_x,game_y,game_z,game_fx,game_fy,game_fz,ours_x,ours_y,ours_z,ours_fx,ours_fy,ours_fz,
bone_x,bone_y,bone_z,ac_x,ac_y,ac_z,raw_bone_x,raw_bone_y,raw_bone_z,raw_ac_x,raw_ac_y,raw_ac_z,
rig_x,rig_y,rig_z,rig_off_x,rig_off_y,rig_off_z,anchor_seq,anchor_kick,anchor_age_us,
head_x,head_y,head_z,head_qx,head_qy,head_qz,head_qw,head_yaw_deg,head_frame,base_yaw_deg,
step_x,step_y,step_z,lock_state,lock_base_deg,mech_yaw_deg,lock_inject,lock_head_deg,
room_x,room_y,room_z,eye,eye_shift,game_fov
```

`t_us`: microseconds from the window's start. `anchor_age_us`: -1 without an anchor. Positions in metres
(the game's world), 10 µm steps.

## The statistics

For a series `p` (one value per frame of the analysed camera: the slot with the most writes of ours;
with alternate-eye stereo the left eye's frames only):

- `step_i = p[i+1] - p[i]`
- `kink_i = p[i] - (p[i-1] + p[i+1]) / 2`: how far the sample sits off the line through its neighbours.
- A **reversal**: two kinks in a row that oppose, each by more than the threshold along the other: the
  step between them goes against the steps before and after. A smooth path's kinks (acceleration,
  `a dt² / 2`) keep their side and never count, whatever the speed; an alternation of ±a makes kinks of 2a
  that swap sides on every frame. Yaws use 0.1 degree per mm of threshold.

The log has one line per series (frames, step min/avg/max, kink max/rms, reversals and per second, the
box it stayed within) and a summary naming the input with the most reversals. The series: camera (ours),
game camera, anchor bone, acPos, bone as read, PlayerIns+0x5F0, rig follow+0x160, rig offset, step ahead,
acPos before the step, head, room offset; the differences camera - acPos, camera - bone, camera - rig, camera - game camera, bone - acPos,
+0x5F0 - rig, game camera - acPos; the yaws of the camera, the game camera, the head, the view's base,
the mech and the body lock's base.

## The report

`tools/cam_trace_report.py` prints the same table, then:

- **The camera against the AC, second by second** (mean of camera - acPos), and the distances that should
  hold: the bone from acPos, acPos from the rig's place, and camera - bone in the view base's frame
  fitted as `eye offset + scale x head` (or room scale's offset): what the head does not explain, and how
  it moved from the first quarter to the last, is the "disconnect".
- **What is left after a smooth fit** (a quadratic over 1.5 s around each frame), taken against a
  reference the game itself moves with the AC (the rig's +0x160, else the game's camera), so that uneven
  frame pacing, which moves every world position alike, is not called a ping-pong: the size of the
  every-other-frame alternation (half the frame rate: a frame-phase error), the largest wave between
  0.5 Hz and 0.45 of the frame rate (a walk cycle's bob shows at 1 to 3 Hz), and for each input its own
  reversals, its alternation, its size at that wave, and its correlation with the camera's (kinks at
  -1/0/+1 frames; the leftovers).
- **A verdict**: PING-PONG (every frame or now and then, and which inputs it comes in with, read along
  the chain +0x5F0 → shift onto the rig → step ahead → acPos → bone → camera), BOB, DISCONNECT, a shaking yaw, the head's own movement
  (expected), uneven pacing only, or SMOOTH.

Limits: the trace sees the camera's values, not the picture. It does not record where the AC's mesh was
drawn in that frame (`+0x5F0 - rig` is the nearest thing), nor the right eye's replay; a window that the
report calls smooth while the owner saw the ping-pong points there.
