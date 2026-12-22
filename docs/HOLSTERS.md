# Holsters at the hips

The owner, 2026-12-22: "figuring out holsters for left and right hip to stow weapons and grab them". The parts and what
they tell each other: `src/carry/CarryTypes.h`.

## Sound and feel

Status: built 2026-12-22, self-tests pass, **untested in the headset** (🧪), and nobody has listened to it in the game yet.
Code: `src/carry/CarrySynth.h` (the sounds), `CarryWatch.h` (what happened), `CarryFeel.h` (vibrations), `CarrySource.h` and
`CarrySound.cpp`. The player, the output, the volume mixer's mute and the preview page: docs/BLADE.md "Sound and feel".
Self-test: `carry_sound_selftest`.

| When | What it is | In the hand |
|---|---|---|
| Near | one soft tick of a servo, at most twice a second | a tick |
| a weapon starts for a hip | the magnet: a servo running up over a hum, cut short by the clunk | |
| Stowed | the clamp snaps, the weight lands, the hip rings out for more than a second, the servo locks it | a hard thump, then its ring |
| a weapon starts for a hand | the clamps let go, steel slides, a servo rises | |
| Drawn | it locks into the hand (without a way before it: the whole sound of the draw) | a kick |
| Refused | a dull double knock | two knocks |

The clunk comes with the weapon: Stowed and Drawn are told as `way` reaches 1. A weapon that turns back on its way ends the
magnet and is heard leaving, without a clunk. Each sound is at its hip or hand as the head turns; the hips are taken from
the headset (0.68 m under the eyes, 20 cm to each side, turned as the body is).

A Carry older than 0.25 s, a menu, a pause: nothing is played, and nothing of it afterwards.

The words, in `rubiconvr_holsters.txt`, read once a second; without the file there is no sound of the holsters: `sound on` or
`off`, `volume 0..2` (1), `volume_near`, `volume_stow`, `volume_draw`, `volume_refused` (0..2, 1 each), `haptics 0..2` (1).

The live test: bring a hand to a hip (the tick), stow (the magnet, then the clunk as the weapon arrives, not before), turn the
head while it rings (it stays at the hip), draw, and try a full holster (the double knock). The log: `holster sound: on ...`,
`holster sound: its 18 sounds are made`, `holster sound: the first one plays`.
