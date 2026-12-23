# Is the drawn gun where the player's hand is, and when?

`src/body/ArmTrace.h/.cpp` writes, for every frame, the real hand and the drawn one. `tools/arm_truth/arm_truth.py` makes one table of it.

**Record it.** Next to the game's exe: `on` in `rubiconvr_arm_trace.txt`, `trace` in `rubiconvr_hands.txt`. They write
`rubiconvr_arm_trace.csv` (up to 160 MB) and `rubiconvr_hand_trace.csv`. A run that fills the whole table: 10 s standing with the
hand still and level; 15 s starting and stopping a boost, the hand still; lift the hand and hold it, five times; then 20 s swinging
the gun up and down in view, the head still.

**Read it.** `python tools/arm_truth/arm_truth.py D:/RubiconVR-recordings/run71` (`--hand l`, `--no-picture`, `--from <second of the
video> --seconds 20`, `--flashes`). The picture part needs OpenCV, SciPy and ffmpeg (`FFMPEG` names it). Not while the headset is in use.

| Part | What it says |
|---|---|
| PLACE | Degrees from the real hand's direction to the drawn one's, as seen from the head: up +, right +. Origin: how far above the camera the arm is measured from. It should be 0. |
| SINKING | The real hand held still: how far the drawn one wanders from it. |
| AFTER A LIFT | The error's course in the 1.5 s after a quick lift. |
| LAG inside the mod | The solved hand against the controller's path, from the arm's own origin. |
| IS IT DRAWN AS SOLVED | What the game's pose array holds when the render thread starts. |
| THE GAME'S OWN ARM | With `--flashes`: how many pictures of the video do not have the gun where the pictures around them have it. |
| LAG in the picture | The gun followed in the video, against the head pose of the same picture. Mostly NOT CERTAIN, see below. |

The goal and hand points are the player's own point: the gun's grip with `hand palm`, the hand bone with `hand wrist`.

**What it cannot say**

- PLACE is about the game's numbers: goal and hand come from one solve, so 0.0° says the arm reached its goal, not that the picture
  is right. In run71 it said 0.0° while 6 % of the pictures had the wrong arm in them.
- Whether the picture is of this frame's answer or the last one's cannot be read from the pose array: with `at pose` the answer is in
  it right after the solve. Nor do the array's wrong frames match the picture's.
- One frame of lag. On run70 the picture part gave 6 ms from one choice of points and 74 ms from another. No lag from it has held up.
- The video is the game's window. What the headset adds after it is not in it (HAND-LEAD.md).
- A run without an arm trace (up to run70) is judged once a second from the log. Sinking and lag are not measured then.

`python tools/arm_truth/arm_truth_test.py` checks the tables against a made-up run with known errors. It does not cover the picture part;
that checks itself in every run by planting a lag of 0 in its own points, and says NOT CERTAIN when it cannot tell.

## `--flashes`

For each picture: the gun's patch against the median of its neighbours', each moved so that the gun lies still. A picture that is less
like them than they are like each other, by 0.25 or more, is counted. The threshold was set on 58 pictures of run71 labelled by eye, then
tried on a fresh sample, labelled before the scores were seen: 22 of 26 counted ones were real, 1 of 12 just under the threshold was
missed, and none of 23 further down. Only the right gun was checked. Pictures without the gun in view are not counted.

## Findings

- **Place, run69 and run70 (measured, log and hand trace).** The arm was measured from a point 0.9 m under the camera standing and
  about 2 m boosting. A level hand was drawn 12 to 18° too low standing and 25 to 28° boosting. The point followed the animated Head bone
  through a 0.5 s filter, so a hand held still sank another 10 to 15° when a boost began (calculated from those two places).
- **Place, run71, the origin at the camera's own eye (measured, 24 pictures read by eye).** The muzzle 1.4° off standing, 2.1°
  boosting (medians), at worst 10.8°. About 1° of it is up in nearly every picture.
- **The game's own arm (measured).** run71: 6 % of the pictures, about 3 flashes a second, standing, boosting and firing alike. Our own
  analysis ran on six processes during that run and may have raised it. run70, without that load: 3.7 %, 2 a second.
- **They come in a rhythm (measured).** The commonest gap is 0.30 to 0.35 s in both runs (24 of 75 in run70, 48 of 239 in run71). run71
  also has a frame of over 25 ms every 0.32 s; 36 % of its flashes fall on a frame over 20 ms, against 7 % of all pictures. run70 has few such frames
  and the same rhythm, so a long frame is not needed for a flash. What runs three times a second is not known.

## The gun in the picture (`drawn_gun.py`, 2026-12-23)

`python tools/arm_truth/drawn_gun.py D:/RubiconVR-recordings/run93 13:16:36.4 13:16:39.0`

The trace says where the arm was solved, not where it is drawn. This tool follows the gun in the recording and says how far it stands from its solved place, and which lateness explains that: the last answer on this frame's body, on this
frame's hips, as made from the local array, and more. The hand must be still and the gun in view for a few seconds. It finds the picture's own clock by the head's nodding (0.11 to 0.16 s from the start file's, another in every run).

- On run91, whose cause is known (VRIK-V1-BUILD.md 15), it finds it: correlation 0.99, size 1.06, 0.5 px left over.
- A cause is one with a **size near 1.0** and a small rest. A correlation alone is not.
- New columns in the trace since then: `hips_*` (the bone the chest hangs from, as the solve took it), `chest_*` (the game's own chest), `made`, `made_l_*`, `made_r_*` (the hands as the game would make them from the local
  array after our last write) and `made_hips_*`.
