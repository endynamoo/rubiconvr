# Any AC: arms, cores and weapons

What the arms (docs/VRIK-V1-BUILD.md) do with whatever AC the player brings. Code: `src/body/BodyParts.h` (pure), wired in
`src/body/Vrik.cpp`; test: `body_parts_selftest`. Each statement is marked: [live] seen in a run's log, [test] shown by the
self-test on made-up bodies, [code] read in the code only, [guess].

## What is known of the game's skeletons

- The seven skeletons in the logs of runs 12 to 33 (c0000, c0001, c0001_CSSkeleton, c0200, c0300, c0301, c0302; 130 to 182 bones) have
  the same 81 bones from `BD_Root` up, with the same names and parents [live]. Other bone numbers, other legs, other measures. So the
  arms are found by name, never by number.
- `c0001_CSSkeleton` is put together from the parts the AC wears, and its rest pose has their lengths [live, one AC: rest 2.594 and
  2.320 m, the same in play]. That it is so for every arm part is a [guess]; if it is not, the lengths are learned (below).
- A hand's weapon hangs from `L_Weapon_00` / `R_Weapon_00`.

## The cases, and what happens

| The AC | What the mod does | |
|---|---|---|
| other arms or core, the skeleton says so | posed by its own measures | [test]: long, short, uneven, wide, high, narrow, low, on a tank, with 24 more bones |
| other parts under the same names at the same address | the rest pose tells; everything starts afresh, no frame with the old measures | [test], the live wiring [code] |
| the AC put together anew under the same player object | its pose names another skeleton: nothing is written until it was read again; the view stays | [code] |
| arms not as long as the skeleton says | refused as torn for 90 looks, then taken as the part's own; never a blend (every bone by one factor) | [test] |
| no arm at all by its measures | that arm alone is left to the game, its gun fires where the game aims | [test], the gun [code] |
| no Head bone, or not both arms by name | both arms are left to the game | [code] |
| a gun in each hand, also the same one twice | each along its own controller; nothing is shared between the hands | [test] |
| a blade, a lance, a pile bunker | pointed like a gun, as the pulse blade in every run | [live: the pulse blade only] |
| nothing in a hand, or thrown away in play | the hand follows the grip; no ray, no dot, the slot is the game's | [test], the slot [code] |
| a gun too long to hang on the back of a low AC | it leans further back, by its measured length ([HOLSTERS.md](HOLSTERS.md)) | [test], reading the length [code] |
| another weapon out of the bay in play | known within 0.25 s | [test], the timing [code] |

Whether a hand is empty comes from the game's own weapon slot (`bridge/AmmoObjects.h`) and its table of the AC's parts
(`reload/PartFind.h`). The row 2000xxxx with no model in the hand is taken for the bare fist's [guess].

**Open:** every gun is taken to point along +x of its weapon bone, as rifle 10020100 does (its model stands exactly 90 degrees round on
that bone in runs 72 to 77 [live]); `muzzle` is that rifle's. Another gun whose model stands otherwise would fire where the hand points
and look askew. Both are to be measured for each weapon.

## The words (`rubiconvr_vrik.txt`)

`bare_hands off`: an empty hand points like a gun, as before. `any_parts off`: other lengths are refused and no arm is ever left alone,
as before. `arms on` by itself now means the values the owner plays with: `at pose`, `aim_offset -22 0 0`, `arm_length 1.1`,
`arm_stretch 0.4`, `torso_limit 180`, `muzzle 3.6 0.37 0`: the same as what ships without a file (`src/common/ShippedSwitches.h`).

## The log

Once for every new AC, weapon or judgement, a line `vrik: parts: skeleton '...', ... bones; L arm: ... | R arm: ...` with each arm's
measures, what it holds (kind, id, type) and where it points. `LEFT TO THE GAME: ...` names an arm that is not posed and why; `NOTHING:
the hand follows the grip` an empty hand.
