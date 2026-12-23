# Every kind of legs

The first version of the VR body was made and tested on ONE AC with two legs. This page: what the other three kinds are to
the code, what broke on them, and what is still only known from made-up ACs. Code: `src/body/Legs.h`; test:
`legs_selftest` on the made-up ACs of `tests/legged_acs.h` (no game data).

## 1. What the game has

One skeleton per kind of legs, read from the game's memory in our own runs (rest pose, metres over the AC's origin):

| Skeleton | Bones | Legs | Hips bone (Pelvis) | Head | Told apart by |
|---|---|---|---|---|---|
| c0001 | 130 | two legs | 6.65 | 9.73 | two thighs (`L_Thigh`, `R_Thigh`) |
| c0200 | 182 | reverse joint | 6.91 | 9.61, 0.87 ahead of `Spine1` | `L_Thigh_A` and `L_Thigh_B` |
| c0100 | 210 | four legs [by elimination: its bones were never listed] | ? | 8.85 | its name, or four thighs |
| c0300, c0301, c0302 | 136 | tank | 2.00 | 6.84 | `Tank_Height` |

- The AC in play has its own copy, named after it (`c0001_CSSkeleton`), with a few bones more for its leg part
  (`AP_LG_1400_100`: leg part 1400) and with its own parts' sizes: 133 bones, head at 9.57.
- From the hips up all kinds have the same bones, names and parents: `Root` > `Root_Rot_XYZ` > `BD_Root` > `Spine` > ... >
  `Spine1` > `Neck` > `Head` and both arms; the legs hang from `Pelvis` beside them. So the chest and the arms are solved the
  same way on all of them.
- Which way it faces: the right stick turns the game's camera, and with it where the AC aims, on every kind of legs; the legs
  (or tracks) follow in their own time. The view and the chest are placed against that camera and against the AC's own
  matrix, never against the legs, so a tank whose hull points elsewhere is the same to them as two legs walking backwards.

## 2. What broke, and what was done

| On | What happened | Now |
|---|---|---|
| four legs | no VR arms at all: an answer held 192 bones, the skeleton has 210 and more | it holds 256, as many as the drawn body's side (`palette::kBones`) |
| all, worst on a tank | the pose was refused as torn when the hips were under half or over one and a half times their height at rest: a tank over 2.9 m, two legs crouched for the launch | what carries the chest is judged by metres (`kHipsMove`), the arms as before |
| all | the eyes began on the first skeleton found, often a tank's (head at 6.84 m), until the AC's own was known, up to a second later | the AC's own is asked for first |
| legs that slide (springs, folding) | the pose's place was refused when fewer than 80 % of ALL bones sat at their rest length | then everything from the chest up has to fit (`FitBody`) |
| all | one missed read of the physics module put the eyes 6 m up for that frame (`source body`) | a missed read: the camera holds its last place, brought along with the AC |
| two legs on uneven ground (run77 to run81) | the arms went to the game's and back once to twice a second, most of all standing still. The game sets the feet down in the model array alone, legs and hips; that was taken for a torn look, since everything above the hips is ours by then and only the legs were left to ask | the legs are not asked, and the hips are taken where they are drawn (`TakePose`; `footing off` in `rubiconvr_vrik.txt` is the old way) |
| a point not 6 m over the feet | the game's point on the AC (+0x5F0) would look like a target that never goes away | its height over the feet is measured (`AcPlace::Learn`) |

A body that cannot be used (no arms found, more than 256 bones, no pose) keeps the game's own arms; the camera sits at the head
as long as there is one, else the game's camera is left alone.

## 3. The log

One line for each AC, three seconds after the camera is at its head:

    legs: a tank (by its Tank_Height bone), leg part 4000, skeleton 'c0300_CSSkeleton' with 139 bones; the eyes 7.15 m up, its
    head 6.80 m at rest; the hips 3.60 m up, 3.90 at rest; the arms are yours, scale 8.19 to 1

or `... the arms stay the GAME'S: <why>`. (The hips here are `Spine`, the bone the chest turns at.)

## 4. Not seen in the headset yet

Everything but two legs: untested. The sizes of an AC's own copy of c0100, c0200 and c0300, the four-legged bones' names, and how
low each stands are not known until the line above is in a log.
