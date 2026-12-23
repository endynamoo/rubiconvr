# The camera's path

2026-12-22. Status: **untested in the headset.** What the self-test shows and what the next run should read are below.

The question: while the AC boosts, does the camera stay with it? If the camera is where the AC was in the frame before,
even for one frame, the whole body jumps by a frame's travel (0.8 m at 90 m/s, 2 m at 220) and back.

## What the recordings show

1. **The AC is drawn at the physics module's place (+0x60) of the same frame.** Run57, 11:04:31 and 11:04:33: the
   root matrix it was drawn with was 0.00 m from the place read just before the draw, and stayed there to the
   millimetre over 409 and then 620 frames, at about 89 m/s. Nothing in between: no interpolated place, no fixed step.
2. **The game writes its three cameras 37 microseconds apart: slot 3, slot 1, slot 0.** The picture is drawn from
   slot 0. Each write wakes the anchor thread (`body/AcEyes.cpp`), whose read takes 20 to 60 microseconds. So the camera
   write used a read made for an earlier write: for slot 3 always the frame before's, for slot 0 mostly this frame's.
3. **For slot 0 it is not always this frame's.** Run53's trace, 1427 frames: its anchor was over 2 ms old in 10 %. In
   the once-a-second samples at over 50 m/s, slot 0 stood exactly where slot 3 did, a frame behind, in 9 of 57 (runs 56 to
   61) and 2 of 10 (run62).
4. **The step ahead that should have covered this did nothing.** It moves an old read on by the AC's velocity, but
   the velocity was taken from any two reads and set to 0 when they were under 2 ms apart. The three writes make three
   reads a frame, 40 microseconds apart: the last of them always said 0. Slot 3 was 1.10 frames of travel (0.91 to 1.30)
   behind slots 0 and 1 in 48 samples: nothing was added to it.

The camera guard cannot see this: it compares the picture with the value we wrote, and the value is what was wrong.

Two things that looked like the cause and are not:

- `missed reads held` counts the watcher's looks, about a million a second, not frames. "held 2" is two looks
  a microsecond apart. (Fixed all the same: a held read is kept as it was read and brought to the frame like any other, and
  the box it comes from no longer sends a reader away: `common/NewestBox.h`.)
- The physics module's +0x210 is **not** the velocity: 0.0 in every one of 1378 lines of runs 33 and 35, also while
  the AC went 33 to 52 m/s.

## What the camera does now (`step live`, the default)

When the camera write sees the game write a camera, it reads the AC's place itself: one guarded copy of 0x70
bytes at the address the anchor thread checked a frame ago (vtable, unit quaternion, finite, within 50 m of the last
read). The eyes' anchor is carried there as one rigid piece, and the yaw the eyes face is read the same way.
Nothing is predicted and nothing is smoothed, so nothing lags and nothing overshoots. If the place cannot be read,
the last good read is stepped ahead as in `step ahead`.

The words, in `rubiconvr_cam_head.txt`, live:

| word | what it does |
|---|---|
| `step live` | the default: the place read as the camera is written |
| `step ahead` | the anchor thread's read, moved on by a velocity taken between frames |
| `step old` | as it was before, for the comparison |
| `path csv` | every frame into `rubiconvr_ac_path.csv` next to the game (ten minutes at most; `path off` ends it) |

`body/LivePlace.h` has the maths, `camwrite/AcPath.h` the meter; `ac_path_selftest` plays the game against both.

## Why not only a better prediction

`ac_path_selftest`: 105 to 120 frames a second, the anchor thread late in 8 % of the frames, 1 % of its reads missed. The
drawn camera's largest distance from the AC's place in the same frame, in cm (a model of the game, not the game):

| | `step live` | `step ahead` | `step old` |
|---|---|---|---|
| steady, 90 m/s | 0.0 | 0.8 | 85.7, over 5 cm in 351 of 3980 frames |
| steady, 220 m/s | 0.0 | 2.1 | 209.4, in 353 of 3980 |
| the same, the AC moved by the time of the frame before | 0.0 | 47.5 | |
| the first frame of a boost, 0 to 220 m/s | 0.0 | 208.8 | 208.8 |
| the speed changing all the time, 0 to 220 m/s | 0.0 | 105.3 | |

A prediction is only right while nothing changes. In a boost's first frame it knows nothing of the boost, whatever its
formula. An acceleration term does not help there, and in the next frame it does harm: the AC reaches its speed in one frame, the term
carries the change on for another, and the camera runs 209 cm ahead (without the term: 0).

The old velocity had a second fault: it was timed by when our thread got to run. After a late read it said 108 m/s for 90,
and once in 3980 frames the camera was 11 cm in front of the AC.

## What the next run should read

The `path:` line in `rubiconvr.log`, once a second while the head camera sits at the AC's eyes. It compares the place the
drawn camera was put at with the AC's place read again right after the write:

- `step live`: `MAX` under a few cm, `over 5 cm in 0 frames`, `the place taken at the write in` = the number of frames.
- `step old`: while boosting, `MAX` about the speed divided by the frame rate (80 cm at 90 m/s and 110 fps), and
  `over 5 cm in` about 5 to 12 frames a second.

With `step live` a small `MAX` is almost true by construction: both places are read within microseconds. What it cannot
show by itself is that this is the place the AC is then DRAWN at. Two other numbers do, below.

If `step old` shows that and the owner sees no difference with `step live`, this was real but not what they see.

**Still open:** that the place has always moved on to this frame before slot 3 is written. The reads that started within
40 microseconds of it had the new place, but nothing has watched the change itself. `path csv` does: the line then says how
long before the camera's write the place changed. If the place ever changes *between* the write and the draw, `MAX` stays
small and the AC would still jump; the times would show it (`next ... ms after it` near 0).

Also expected: `game writes` and `ours` on the camera's own line may differ by more than before. With all three slots at
one place, the game's copy often already holds our value bit for bit, and there is nothing left to write.

## 2026-12-23: the view's base, four times a second

`step live` read the AC's place and front at the write, but not the body lock's view base (body/BodyLock.h): that one came with the anchor thread's
read, and stayed a frame old whenever the read did.

- **How often** [log]: the `path:` line's "a frame old in" says 4 of 72 frames in nearly every second of runs 86, 87 and 88, 1 to 3 in run85. Four, because every 250 ms that thread asked the disk for its three
  switch files (facing, body lock, boost steer) between the game's first camera write, which wakes it, and the drawn one, 40 to 80 microseconds later. The files need not be there for that.
- **What it did** [seen + log]: while the pilot turns the AC with the stick, the base turns with it. In those frames the whole view stood back by one frame of that turn (1.1 degrees at 80 a second) and went on twice as far in the next.
  The pose the headset gets has the head in it, not the base, so the headset cannot put it right: a flash of the whole picture, in both eyes, four times a second for as long as the turn lasts. Turning with the head alone never does it.
  Run86 has two seconds with a stick turn in 48 of play, and all five such pictures lie in them (10:42:52.15, .40, .65, 10:42:55.15 and .40). At 10:42:55 the head turned against the stick: the picture nearly stood still and jumped all the same.
- **What changed:** the files are looked at after the frame's anchor is out; and the camera write adds to the base what the mech has turned since the read (`liveplace::BaseNow`), or, under Target Assist, the lock's own turn.
  A read can still be late now and then for other reasons: the base is right then too. The game's first camera (slot 3), which always had the base of the frame before, now has this frame's.
- `body_lock_selftest` plays it. **Untested in the headset.** In the log: "a frame old in" 0 or 1 of 72. Live: turn with the right stick, slowly, facing the arena's far wall.
