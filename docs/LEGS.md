# Every kind of legs

The first version of the VR body was made and tested on ONE AC with two legs. This page: what the other three kinds are to
the code, what broke on them, and what is still only known from made-up ACs. Code: `src/body/Legs.h`; test:
`legs_selftest` on the made-up ACs of `tests/legged_acs.h` (no game data).

## 1. What the game has

One skeleton per kind of legs, read from the game's memory in our own runs (rest pose, metres over the AC's origin):

| Skeleton | Bones | In play | Legs | Hips bone (Pelvis) | Head | Told apart by |
|---|---|---|---|---|---|---|
| c0001 | 130 | 130 to 136 | two legs | 6.65 | 9.73 | two thighs (`L_Thigh`, `R_Thigh`) |
| c0200 | 182 | 185 | reverse joint | 6.91 | 9.61, 0.87 ahead of `Spine1` | `L_Thigh_A` and `L_Thigh_B` |
| c0100 | 210 | 264 | four legs [its bones were never listed] | ? | 8.85 | its name, or four thighs |
| c0300, c0301, c0302 | 136 | 304 | tank | 2.00 | 6.84 | `Tank_Height` |

- The AC in play has its own copy, named after it (`c0001_CSSkeleton`), with its leg part's own bones on top
  (`AP_LG_1400_100`: leg part 1400) and with its own parts' sizes: 133 bones, head at 9.57. On two legs and reverse joints
  those are a handful, on four legs 54 (part 1410) and on a tank 168 (part 1510) [live, run90].
- **Room for 512 bones** (`src/body/PerBone.h`). The most of a bare skeleton (210) and the most of a part (168) make 378, which no AC
  has together; a third on top. An AC with more keeps the game's arms, and the log says how many it has. Only the bones that
  exist are read, solved, copied or written, so the room itself costs memory and no time.
- From the hips up all kinds have the same bones, names and parents: `Root` > `Root_Rot_XYZ` > `BD_Root` > `Spine` > ... >
  `Spine1` > `Neck` > `Head` and both arms; the legs hang from `Pelvis` beside them. So the chest and the arms are solved the
  same way on all of them.
- Which way it faces: the right stick turns the game's camera, and with it where the AC aims, on every kind of legs; the legs
  (or tracks) follow in their own time. The view and the chest are placed against that camera and against the AC's own
  matrix, never against the legs, so a tank whose hull points elsewhere is the same to them as two legs walking backwards.

## 2. What broke, and what was done

| On | What happened | Now |
|---|---|---|
| four legs | no VR arms at all: an answer held 192 bones, the skeleton has 210 and more | it held 256 then, as many as the drawn body's side (`palette::kBones`) |
| four legs and tanks (run90, the first time in play) | the arms stayed the game's: 264 and 304 bones with their parts' own, and room for 256. The log named four reasons at once | room for 512 (above), and the log names the one it is |
| all, worst on a tank | the pose was refused as torn when the hips were under half or over one and a half times their height at rest: a tank over 2.9 m, two legs crouched for the launch | what carries the chest is judged by metres (`kHipsMove`), the arms as before |
| all | the eyes began on the first skeleton found, often a tank's (head at 6.84 m), until the AC's own was known, up to a second later | the AC's own is asked for first |
| legs that slide (springs, folding) | the pose's place was refused when fewer than 80 % of ALL bones sat at their rest length | then everything from the chest up has to fit (`FitBody`) |
| all | one missed read of the physics module put the eyes 6 m up for that frame (`source body`) | a missed read: the camera holds its last place, brought along with the AC |
| two legs on uneven ground (run77 to run81) | the arms went to the game's and back once to twice a second, most of all standing still. The game sets the feet down in the model array alone, legs and hips; that was taken for a torn look, since everything above the hips is ours by then and only the legs were left to ask | the legs are not asked, and the hips are taken where they are drawn (`TakePose`; `footing off` in `rubiconvr_vrik.txt` is the old way) |
| a point not 6 m over the feet | the game's point on the AC (+0x5F0) would look like a target that never goes away | its height over the feet is measured (`AcPlace::Learn`) |

A body that cannot be used (no arms found, more than 512 bones, no pose) keeps the game's own arms; the camera sits at the head
as long as there is one, else the game's camera is left alone. How low the AC stands (3) is not measured then: the eyes stay 0.35 m
over the head of the REST pose. So it was in run90 on four legs and the tank: the camera 0.33 to 0.36 m over the resting head (9.09 and
7.30 m up) all through, while on reverse joints it went 0.28 m up after the first measurement.

## 3. The eyes' height and place

The owner chose the camera's place on a two-legged AC: `eye_up 0.35` over the REST pose's head and `eye_forward 1.0` ahead of
it. That AC stands 0.43 m under its rest pose, its hips (6.74 of 7.17 m, run81) and its head alike: in runs 73 to 81 the camera
is 0.77 to 0.79 m over the head as it stands, with either of the owner's two heads. So the choice was "0.78 m over the head as it
stands, 1.0 m ahead of it", and that is what the other legs get (`src/body/LegEyes.h`), from the AC's own bones:

- **Height.** While the AC stands still on even ground, its hips are measured against its rest pose for 0.7 s. What they are lower
  than 0.43 m, the camera goes down (at most 2 m, or 1 m up, half a metre a second). Of several stances the tallest counts. Not
  measured in the air, on the move, in a paused game, or where the game shifts the hips for uneven ground.
- **Place.** Over the axis the chest turns on, the head's own distance ahead of it the way the player faces. On the rest pose's
  head, as before, the camera of an AC whose head is carried ahead of its hips would swing round them when the legs turn.
- **Two legs: as tuned**, to the byte. The log still says what the rule would do there: that is the rule's own check in the game,
  and should be a few centimetres.
- Legs of a kind not known, no head, no hips, not measured yet: the rest pose's head, as before.

`own_eyes off` in `rubiconvr_cam_head.txt` is the old way for all. It needs `source body` (as shipped).

    legs: it stands 0.90 m under its rest pose (the AC the eyes were tuned on: 0.43), its head 0.20 m ahead of its hips: the eyes
    go 0.47 m down

## 4. The log

One line for each AC, three seconds after the camera is at its head:

    legs: a tank (by its Tank_Height bone), leg part 4000, skeleton 'c0300_CSSkeleton' with 139 bones; the eyes 7.15 m up, its
    head 6.80 m at rest; the hips 3.60 m up, 3.90 at rest; the arms are yours, scale 8.19 to 1

or `... the arms stay the GAME'S: <why>`. (The hips here are `Spine`, the bone the chest turns at.) The why is the one that holds, with
its number or name: "it has 613 bones, and there is room for 512", "its left arm is not whole: no L_ForeArm", "it has no Head bone".

## 5. What run90 showed, and what it did not (2026-12-23)

The game's training lessons on all three other kinds, played for the first time: "They need tuning but are ok for today".

| Lesson's AC | Skeleton in play | Arms | Eyes |
|---|---|---|---|
| reverse joints | c0200, 185 bones | the player's | it stands 0.15 m under its rest pose, the camera went 0.28 m up to 11.07 m |
| four legs | c0100, 264 bones | the game's (too many bones) | 9.44 m up, not measured |
| tank | c0300, 304 bones | the game's (too many bones) | 7.65 m up, not measured; over the axis of the chest, as the legs rule wants it |

- **Head, rest pose and hips bone** were found on both: the log's head heights come from them.
- **The tank's arms** have the names and parents of all others [live, run17's list of c0300]. **The four legs' arm names** are still from the
  others: only `L_Weapon_00` and `R_Weapon_00` are proven there (both guns stood 6 cm from them, 11:48:38).
- **Not seen yet:** the player's arms on four legs and on a tank, and how low those two stand. A tank that never leaves its hips to the
  animation (springs, uneven ground) would never be measured and keep the height above: then there is no line `legs: it stands ...`.
