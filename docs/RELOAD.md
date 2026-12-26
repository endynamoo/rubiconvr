# Manual reloads

The owner, 2026-12-22: "grab a magazine with the thumbrest of either hand even if it's occupied to reload, it should
be magnetic like our animations we did for genko on the bow and finishers", and "Magazines can still auto kick out
but you have to manually reload them." The parts and what they hand each other: `src/reload/ReloadTypes.h`.

The same evening, after run65: "once the magazine is ejected, you can grab a magazine from your left hip, let's say, or
right hip, wouldn't matter. Even if you just bring the weapon towards your left hip, holding grip and thumb rest, it should
reload that weapon for you. But in case you want to do the actual hand motion and slam it in there, you can do that, and
we'll make it so that when you do that, you get a few extra rounds. It's like a perfect reload bonus."

## What the player does

Status: the first version ran in the headset 2026-12-22 with made-up magazines (run64, run65: taking one and putting it in
works). **run71, the same day: with the game's own magazines.** The gun stayed empty until it was loaded; slams of 172 and 141
cm/s gave 35 of 30 rounds, and they stayed; 64, 73 and 110 cm/s gave 30. The owner: "Reloading works okay but we need to
iterate". Not tried yet (🧪): the flick, and the weapon's own parts. Code: `src/reload/ReloadFlow.h` (what happens when), `ReloadConfig.h`
(the words), `ReloadSim.h` (the stand-ins), `Reload.cpp` (the live part), `src/carry/CarryFlow.h` (whose squeeze it is),
`src/input/TriggerHold.h` (the withheld trigger). Self-tests: `reload_flow_selftest`, `carry_flow_selftest`.

**First the old one is out.** A weapon that runs empty throws its magazine out; its trigger now only clicks. While one is
still in a gun, with a single round left or all but one, no hand gets another for it: the thumb at the hip feels one short
buzz, and the log says why. (To throw out a part-used one on purpose: "The flick", below.) Then one of two ways:

**What to reach for glows.** While a gun needs a magazine, one hangs at each hip with an orange outline, slowly pulsing;
steady and brighter when a hand, or the gun itself, is near it: "The magazines at the hips", below.

**Quick: the gun onto a hip's magazine.** Hold grip and thumbrest, and bring the empty gun down onto the glowing magazine, at
either hip. Close to it the magazine jumps up under the gun; push the gun down onto it and it is in, or wait 0.3 s and it goes
in by itself. Only then are the rounds there. Let go before that and it is back at the hip. No extra rounds.

**By hand: a magazine to the gun.**

1. The OTHER hand goes to a hip, either one, and its thumb comes down on the thumbrest, with or without the grip. It takes a
   magazine although it holds a gun: its trigger keeps working.
2. The thumb stays down and the hand brings the magazine to the empty weapon.
3. Within 35 cm of the well's line the magnet takes it: the magazine turns onto the line, the AC's hand goes along, both
   hands feel it.
4. It goes in by itself, faster the nearer it is, and seats with a thump. The thumb may be off by then, and the hand on its
   way: a flick at the weapon is enough.

**Slammed in, it is a perfect reload**: 120 cm/s or more toward the well, along its line, as it goes home. A harder sound that
rings, a longer and stronger blow in both hands, and 15 % more rounds than the magazine holds (5 on 30), out of the reserve.
What the magnet does by itself is never one.

The thumb lifted anywhere else drops the magazine: it falls, and nothing is lost. With nothing in reserve the hand stays
empty and gets one short, dull buzz. One magazine at a time. Shoulder weapons are not part of this.

## The hands

**A thumb rests on the thumbrest most of the time**, so a touch alone says little. A magazine is taken by

- a **new touch** (the thumb was off for 0.17 s or more) at a hip, or made up to a second before the hand gets there; or
- a hand that **arrives** at a hip with its thumb already down, once per arrival. `arrive off` leaves only the new touch; or
- **thumb and grip together** at a hip, in either order, 0.3 s apart at most.

All three only for a weapon whose magazine is out. Thumb and grip load this hand's OWN weapon when that is the empty one;
when both are, its own first. So when both are empty a thumb alone waits 0.3 s for a grip before it takes a magazine for
the other.

A hand that hangs at the hip never takes one, and neither does a hand in front of the body. The sensor itself reads off
for up to 150 ms in a steady rest (measured in Genkō), so a held magazine survives 250 ms. An empty hand that comes to
the hip while the weapon wants a magazine feels one tick: here it is.

**One squeeze, one thing.** A grip fires the shoulder weapon, and behind the shoulder it stows and draws. A thing is held with thumb
and grip, and in run65 the grip came 0.24 s before the thumb, with it, and 0.03 s after it. So while a magazine is out, a grip at a hip
waits 0.3 s for its thumb before it fires. `carry/CarryFlow.h` decides that, also when `rubiconvr_holsters.txt` is not there: HOLSTERS.md
"The magazines at the hips"; the three moments are a test. Behind the shoulder no magazine is taken.

**A small place to grab** (`src/reload/HipReach.h`, `grab reach`). The grip alone takes magazines now, and a grip is also a shot. The
owner, 2026-12-22: "The hip magazine clips need smaller grab anchors so they dont squash shoulder fire shots". With the zone of 45 cm,
24 grabs of runs 76 and 78 were such shots: the left hand rests in front of the belly, 28 to 54 cm from the hip, and squeezed there
for the shoulder cannon. They stood against 19 real grabs, whose magazine ended in the gun:

| | real | squashed shots |
|---|---|---|
| from the magazine's place | 2 to 19 cm | 14 to 43 cm |
| the eyes | 21 to 59 degrees down | 20 of 24 within 10 of straight ahead |
| the hand's way in the last 0.8 s | 9 to 29 cm | 1 to 19 cm |

The place is 24 cm out, 42 under and 6 ahead of the neck, the middle of the real ones: between the hip and the magazine that hangs there.
A grip is the magazine's within 12 cm of it (`grab_size`), for a hand that just came there, or within 9 when it lies there with the eyes on it; with the
eyes down and the hand moving, up to 21 cm. After that it may hover, within 14 cm: as long as it moves, and 1.5 s when it lies there. Somebody who never looks down finds it by feel: the spot
itself, however slowly, and the tick. None of the 19 was done so, which makes that rule a guess. Every other grip fires the shoulder weapon, at once.
A tick in the hand says when a grip now takes the magazine. One that closes there with the eyes ahead and opens again within 0.3 s,
the hand still in its place, was a shot after all: the game gets it then, as long as it was. Nothing of this without a magazine that is wanted.
`grab zone` is the big zone of before, with `zone_size`, `zone_front` and `zone_keep`.

The owner's recorded hands (runs 71 to 78) through both flows (`reload_replay_selftest hands.csv`, made by `tools/replay_hands.py`):

| | shots that stayed silent, of 63 | shots that became a grab | reloads that loaded, of 28 |
|---|---|---|---|
| zone 45 / 30 / 12 (run78) | 46 | 29 | 26 |
| zone 30 / 20 / 3 (run79) | 23 | 9 | 27 |
| `grab reach` | 3, and 1 late | 2 | 27 |

The trace has no grips: they are inferred from the log, some hundredths of a second off. The rule was set on these same hands, so new
ones will do worse than this. From the grip to a loaded gun it is as quick as before (0.5 to 1.8 s): what this mends is the shots.

**The hips** follow from the headset alone: under the neck, half a metre down for a player of 175 cm (`height`), 20 cm to
each side. Nodding and glancing do not move them; turning round does. With the thumb (`take thumb`) or `grab zone`, within 45 cm
takes, and at most 30 cm ahead of the body (run64: with 26 and 10, round the joint itself, the hands never got there). Standing or
sitting makes no difference.

**The quick reload is a movement** (`src/reload/QuickReload.h`). The owner of run71: "Quick reload at the hip" is to be iterated. That
version asked for a hand somewhere at a hip and then for 0.3 s: it was done from 39, 21 and 49 cm, and nothing was seen to
come from anywhere. Now the gun's own magazine well has to come within 25 cm of the magazine that hangs there (`quick_reach`),
with grip and thumb held, closed in any order and as long before as one likes. The magazine is at the gun after 0.18 s, 8 cm
under the well and in line with it. 5 cm of the hand's own way down (`quick_push`), or the way it came down with, sends it in, over
0.1 s: some 0.28 s in all. Held still it takes 0.58. A dip is enough: once it has its push it goes in, whatever the hand and the grip do
next. In a fight run76's pilot was down and up again in half a second, let go before the magazine had jumped, and got nothing. The
gun has to be brought there, though (its hand went 18 cm in the last 0.8 s, 11 with the eyes down, or the eyes are on it and the well is within 16), for a gun that only lies near the hip
fires its shoulder weapon; or its hand reaches for the hip as for a magazine, wherever the barrel points. A push of the arm that has the gun is the slam's little sister, and slower and
worth less than it. `quick_way hold` is the version before. While the gun is near a magazine it wants, that grip does not fire the
shoulder weapon.

**The magnet works in the well's own frame**, so neither the AC's speed (85 m/s is 0.7 m a frame) nor the weapon's arm
moving shows in the magazine's way. What it draws the AC's hand to is a place, eased over 0.16 s and given back over 0.2 s
(`Flow::pull`, `pullTo`); the arm is solved for the eased goal (`body/VrikFrame.h`, one call). By default that hand does
not turn, since it holds a gun and the barrel follows the controller; `turn 40` lets it. All distances are the player's;
the AC's arm is about 8.19 times as long, and the live scale of the arms is used.

**The slam** is judged by the magazine's own movement, not by where it is, because every well is still a guess. The hand's
speed is taken in the weapon's frame, so an AC at 85 m/s adds nothing, and a gun brought down onto the magazine counts as well.
It has to last: 0.03 s and more, on a way of its own; one leap of the tracking, or a hand lost and found nearer, is none. Most of
the movement has to go along the well's line: a hand that comes in fast from the side is only fast. Hands stop short of a
place they cannot feel, so the magazine need not be home at that speed: a slam while the magnet has it carries it home. While
the hand is still moving the magnet holds back for up to a quarter second, so that it does not seat what is about to be
slammed. In run65 the hands moved at up to about 100 cm/s along the line, mostly under 75; the log names both speeds
for every seated magazine.

**The flick**, `eject flick` (off without the word): with the thumb on its rest, roll the gun sharply about its own barrel by 60
degrees, as if to shake the magazine out, and a part-used one falls out; its rounds go back to the reserve with the reload.
Why this one: it needs no new button, both hands stay on their guns, and aiming never does it, since a barrel that swings round
does not roll. It does nothing at a hip, within 0.3 s of a shot, with a full magazine, with nothing in reserve, or while that
hand has a magazine. In the game it needs that arm held (`hold`, below), since the game's side has to take the rounds out.

**When something is missing.** The hand not tracked: the magazine is kept 2 s, and with the magnet on it goes in. The well
or the ammunition not read: a quarter and half a second. A menu: everything stands still, and every trigger is the menu's.
Out of play: forgotten.

**The left stick.** The left thumb leaves its stick to take a magazine, so the walk stops while the left hand reloads.
`keep_walk on` lets it go on as it was, for as long as the left hand has the magazine and at most 4 s; pushing the stick
ends it. It is off: a mech that walks on by itself is a surprise, and the moment without it is about a second.

**The dry trigger.** While a weapon that is reloaded by hand is empty, its VR trigger does not reach the game, so the game
does not start its own reload with it. A real gamepad's trigger still does. With the magazine in and a part of the weapon still
open it is the same, with a sound of its own.

**A weapon's own parts.** A cover to press down, a bolt to pull, a lever to swing, after the magazine and before the weapon is
loaded: [RELOAD-PARTS.md](RELOAD-PARTS.md). A weapon the mod has not learned yet, or `parts off`: the magazine alone loads it,
as described here.

### Where the numbers come from

Genkō's bow, scabbard and finishers (branch `test/next`, `src/game`), whose owner tuned them in the headset. The header of
`ReloadFlow.h` has the whole list.

| Number | From |
|---|---|
| the grab's 12 and 21 cm, its place, the eyes, the way | runs 71 to 78: 19 real grabs against 24 squashed shots |
| `grab zone`: 45 cm, 30 ahead; magnet 35 cm | run64, in the headset: 26, 10 and 20 were too small |
| a touch up to 1 s early | hands closed 17 cm short of the quiver, 0.2 s early |
| 250 ms and 0.17 s for the thumb | a steady rest that read off for 150 ms |
| lets go 8 cm further out | wiping the blade: takes at 9, lets go at 14 |
| on the line in 0.16 s | turning a sword onto its scabbard's line |
| in at 30 cm/s and more | the short sword's magnet |
| back in 0.2 s | the hand leaving the bow string |

Guesses: how much faster it gets near the well (4 times), the line's length (15 cm), where the magazine sits in the hand (its mouth
10 cm over the palm, so that the fist is round its handle), the hips' 20 cm to the side; the slam's 120 cm/s (over everything measured in run65, but no slam was
asked for then); the quick reload's 0.3 s, its 25 and its 5 cm; the bonus's 15 %; everything about the flick; where the magazines
hang at the hips, and the 5 cm a held one is beside the gun in that hand.

### Trying it without the game's magazines: `sim`

`sim` in the file gives both arms a made-up magazine of 30 rounds and 150 in reserve that empties while the trigger is held,
and a well under each fist, 8 cm below the grip, going up into it. The game's own weapon fires as usual until the made-up
magazine is empty; then its trigger is withheld until the new one is in. A weapon without a magazine (a sword) gets none. The
bonus is in the made-up count and in the log: `35 of 30`. (The weapon 4026531842 in run65's log is no weapon: it was the
mark of the made-up right magazine, 0xF0000002, handed on to the picture and the game's side. They now get the game's own
ammunition and never see the made-up one.)

### The words

`rubiconvr_reload.txt` next to the game's exe, read again every 250 ms. Without it nothing here runs. `arms on` in
`rubiconvr_vrik.txt` is needed. Lengths are the player's centimetres, times are seconds.

| Word | Without it | What it does |
|---|---|---|
| `sim` | off | the stand-ins above; `sim_rounds 30`, `sim_reserve 150`, `sim_rate 8` a second |
| `zone hip` / `zone any` | hip | a new touch takes a magazine at a hip, or anywhere |
| `grab reach/zone` | reach | a small place round the magazine, for a hand that went there or eyes that are on it; or the big zone below |
| `grab_size` | 12 | its size; the eyes down and the hand moving, 9 more |
| `zone_size` | 45 | `grab zone` and `take thumb`: this near a hip |
| `zone_front` | 30 | no further ahead of the neck than this, with either of the two |
| `zone_keep` | 6 | past both by this the hand has left |
| `height` | 175 | the player's height, for the hips |
| `hip OUT DOWN BACK` | 20 0 5 | the hips from the neck instead; DOWN 0 is from the height |
| `arrive on/off` | on | a resting thumb that arrives takes one |
| `arrive_time` | 0.12 | and stays there this long |
| `touch`, `lift`, `grace`, `early` | 0.05, 0.17, 0.25, 1 | the thumb: down this long, off this long before a new touch, off this long and still holding, this long before the hip |
| `pair` | 0.3 | thumb and grip count as together when this far apart |
| `after` | 0.5 | this long after a hand had a magazine its grip still moves no weapon |
| `quick` | 0.3 | the quick reload: its magazine waits this long under the gun for the push, then goes in by itself; `off` |
| `quick_way push/hold` | push | the gun comes down onto the hip's magazine; or: a hand at a hip is enough, loaded in `quick` seconds |
| `quick_reach` | 25 | the gun's well this near the hip's magazine takes it |
| `quick_push` | 5 | this much further down sends it in |
| `quick_grip on/off` | on; it ships `off` | off: an empty gun brought down onto the magazine by 10 cm or more takes it without the grip |
| `rack need/always/off` | need | the magazines at the hips: while a gun needs one; plain ones the rest of the time as well; never |
| `rack_at OUT LIFT AHEAD` | 22 18 30 | their mouths: sideways from the body's middle, over the hip, ahead of it |
| `slam` | 120 | cm a second toward the well for a perfect reload; `off` |
| `slam_wait` | 0.25 | the magnet holds back at most this long for a hand still on its way |
| `bonus` | 0.15 | a perfect one's extra rounds, as a share of the magazine; `off`. In the game not with `perfect off`, below |
| `eject flick` / `eject off` | off | the flick; `eject flick 80`: degrees |
| `hold UP AHEAD [INWARD]` | 10 0 5 | the held magazine's mouth from the palm; INWARD: beside the gun, while that hand has one |
| `reach` | 35 | the magnet, from the well's line |
| `span` | 15 | that line's length |
| `leave` | 8 | past the reach by this it lets go |
| `angle` | 180 | the magazine may lean this many degrees off the line (180: any) |
| `lock` | 0.16 | onto the line |
| `pull_in` | 30 | cm a second at the line's far end, four times that at the well |
| `back` | 0.2 | the hand given back |
| `arm on/off` | on | the AC's hand goes along |
| `turn` | 0 | and turns with it by at most this many degrees |
| `withhold on/off` | on | an empty weapon's trigger is kept from the game |
| `keep_walk on/off` | off | the walk goes on while the left hand has a magazine |
| `hint on/off` | on | the tick at the hip |
| `haptics` | 1 | the vibrations' strength, 0 to 2 |
| `parts on/off`, `parts_zone`, `parts_wait`, `perfect_parts`, `parts_haptics` | on, 11, 1.5, 1.2, 1 | the weapon's own parts: [RELOAD-PARTS.md](RELOAD-PARTS.md#the-words) |
| `log on/off` | on | the line a second |
| `off` | | the whole feature |

### For the other parts

`reload::LatestFlow` gives the newest `Flow` to any thread. `reload::Use(Parts{...})`, once at the start, hands in the
weapons' ammunition, the wells, and a call for every event (`Flow` itself holds only the newest one). A well is asked for
with the AC's place as the hands were placed (`Carrier`): made from a place read at another moment it would be up to 0.7 m
off at full speed. `Flow::eventWeapon` is the weapon an event is about. `Flow::perfect` and `bonus` come with Seated, `thrown`
with an OldOut the player asked for, and `own` says the magazine goes into the weapon of the hand that has it (`WeaponOf`).
`Parts::ejects` says whether anybody can take a thrown magazine out. In the hand a magazine's z is up out of the fist
and its y the way the fingers point.

## The magazine and its well

Status: written 2026-12-22, **untested in the headset** (🧪). Code: `src/reload/MagazineView.cpp` (the live part),
`MagScene.h` (what a frame shows), `MagMesh.h` (the shapes), `WellMath.h` (the wells, the words), `MagMotion.h` (falling,
sparks, both eyes, the light), `MagDraw.cpp` and `MagShaders.h` (the drawing), `WeaponBones.h` (a look at the weapons' own
bones). Self-tests: `magazine_selftest`, and `magazine_draw_selftest` (the drawing on Windows' software device).

### What the weapon models have

| What | From | How sure |
|---|---|---|
| Every weapon model has a Havok skeleton of its own: WP_R/L_4610 18 bones, WP_R/L_1820 7, WP_L/R_8955 4 | the body probe's logs, runs 12 to 27 | seen |
| One of WP_1820's materials is `P[WP_1820]_Mag`: its magazine is a surface of its own, so probably a draw of its own | the head probe's log, run 14 | seen for that weapon only; what follows from it is a guess |
| A hand's palette with 7 entries, all rigid with `R_Weapon_00`, 15990 indices | the palette log, run 62 | seen; that it is a 7-bone weapon like WP_1820 is a guess |
| Which bone is the magazine | nowhere yet | **not known**: no log has a weapon bone's name. `well bones` writes them down |
| Whether the game moves that bone in a reload | nowhere yet | **not known** |

**Two routes.** The one built is **our own magazine**, made in code and drawn into both finished eye images: it needs
nothing from the weapon models. The other, moving the weapon's **own** magazine by its entry in the palette
(`src/render/Palette.h`, BONE-PALETTE.md), is not built: which entry it is is not known. To find out: `well bones` for the
names, and the palette log through one reload of the game's own. The entry that leaves the weapon and comes back is the
magazine's. Then the palette's writer needs one more source beside the arms, "entry N of the palette on this arm's weapon
is at this place", which `MagScene.h` already works out for our own.

### The well

A place in the WEAPON's frame: metres right, up and forward of the weapon bone, whose axes come from HAND-RAY.md (the
right gun's seen live, the left one's mirrored by a guess). **The default, 0.20 down and 1.80 forward with the foot leaning
8 degrees ahead, is the rifle 10020100's**, measured on 2026-12-22 with a grid laid over the drawn gun in two of run70's
pictures: its magazine is the box under the barrel, ahead of the grip, about 1 to 2.6 forward and down to 1.1 below the bone.
(The guess before it, 0.90 up and 0.80 forward, lay on top of the gun; it came from a muzzle that was wrong too.) For any
other weapon it is a guess. The table of single
weapons' numbers (`BuiltInWells`) is empty: they are to be found live with `well id`, then moved there. The log says once
for each weapon which numbers it got, and names a weapon that has no well, with why: the game's side then never holds
its reload.

### The picture

- **The shapes** are plain and our own: a box (24 rounds and more), a short box (up to 8), a drum (80 and more), one
  large shell (weapons with a single shot). A box is a T from the side: a wide head that goes into the gun, 1.3 m long as the
  rifle's own, and under it the handle the fist closes round. Bare metal at every corner, rounds behind a window and at the
  mouth, and one orange band that shines a little by itself. (The first ones, half a metre wide and dark, were hard to see:
  "How the magazine looks", the owner after run71.)
- **In the hand** it is in the PALM (`HandIn::palm`, where that hand holds its gun), not at the wrist, 0.64 m behind it, as in run71.
- **Into the finished image, before it goes to the headset**, each eye with its own camera and the frame it was drawn from
  (`render/NsReplay.cpp`): the left eye's before the frame's lists run again for the right, the right eye's after. Only
  with native stereo. With the VR UI's split on, the HUD is not in these images; without it, a magazine covers the HUD.
- **Hidden by what is in front**: the scene's own depth, found as the depth target of the picture's shape that is drawn
  with three or more colour targets, and used only when the frame's own barriers say what state it is in. If the game
  puts something else into it before the frame ends, there will be holes or no hiding: `mesh nodepth` tells.
- **The light** is Genkō's way for its gadgets: the brightness and tint of the picture just around the magazine, a few
  frames old and eased, and from the brighter side.
- **What is on the AC moves with the AC of that frame.** On the well's line the magazine also follows the gun as it is
  now, not as it was when the hands asked.
- **The old magazine** is pushed out when the hands say so (`OldOut`), one that is let go falls; both keep the AC's speed,
  tumble, and fade after 1.5 to 2.1 s. The game throws one of its own out of an emptied weapon: should there be two,
  `mesh noold` leaves the game's. Sparks for a third of a second when one seats.

### The magazines at the hips

The owner, after run71: "Having an orange highlight at the magazine clip on either hip would help too". `src/reload/HipRack.h`.

- **Where.** At either hip of the player's body as the hands' part has it (headset alone, not a controller), put into the AC the
  way the hands are. The mouth 22 cm to the side, 18 over the hip joint and 30 ahead of it. At the joint itself nobody would
  see it: the game's picture ends 42 degrees under its middle, and run71's pilot looked 46 to 59 degrees down for each take. There it
  comes into the picture at some 40 degrees down, and it is never in it while looking ahead (`magazine_selftest`).
- **Whose.** At each hip the one for the OTHER hand's gun, if that needs one; else the one for the gun that does. The hand that takes
  it has that very magazine: it goes from the hip into the hand in 0.12 s, and is gone from the hip.
- **The orange.** A line of 3 cm (AC) round it, a soft glow of more than a metre, and its turned edges. It pulses every 1.7 s; from 38 cm to
  20 cm of a hand it gets steady and bright, for a gun that is brought to it a little further. A line, because orange is also a boosting AC's
  own light, and that light has no edges.
- **Behind the AC's own body** it stays, at just under half: its hips are where the AC's thighs and chest plates are.
- **`rack need`** is the default: an orange magazine that comes when a gun runs dry says so by coming. `rack always` leaves plain ones there.

### The part to press

The owner: "The part that needs to be pressed to reload should also be highlighted like that when it's empty", then: "After the
mag goes in". `src/reload/PartGlow.h`. *Not seen in the headset yet.*

- **The order.** Gun empty: the hips' magazines glow. Magazine in: they are gone, and the weapon's own part glows, bright at once
  and brighter from 30 cm to 8 cm of the palm. Shut, by hand or by itself: nothing. Of several parts the one whose turn it is. Never a gun's
  magazines and its part together (`reload_flow_selftest` counts it over all its reloads); the other gun has its own.
- **What.** A line of 3 cm and a soft glow round a plate that is fitted to the part, and nothing over the part itself: that is the game's.
- **Where.** On the part's bone as it is this frame: the pose our hold keeps in the gun (RELOAD-PARTS.md), else the game's own. So
  it goes down under the hand, and back with a shot. There is no clock in it.
- **How large.** The rifle 10020100's cover was measured, by run71's picture and the gun's pose then, to some 5 cm. Another weapon's
  cover: the same plate, twice as long as that gun's bones reach along the barrel. A bolt, a lever: 0.55 m where the hand meets it. Both
  *guesses*: `part_box` sets them, and the log gives the size it took.
- **A plan without a bone** (the plain rack, RELOAD-PARTS.md): the plate of 0.55 m alone, on top of the gun; it goes with the hand.
- **No plan (`slide off`), or a bone that cannot be read**: nothing glows, and the log says why.

**What it costs.** Nothing without the file, and nothing for the hips' magazines while they are out of the picture. With it, some arithmetic once a frame, and only while there is something to
draw one short list an eye: a depth buffer cleared, about a thousand triangles for each magazine, at most 36 pixel
patches copied. In `magazine_draw_selftest --gpu`, without the game, on the PC of 2026-12-22, 2560x1440: 0.020 ms an eye for one in
the hand, 0.028 with both hips glowing, 0.012 for a part to press. In the game it is **not measured yet**: `mesh cost` puts it in the log. The limit is 0.2 ms for both eyes.
The Present thread never waits: with nothing ready, nothing is drawn.

### The words

In `rubiconvr_reload.txt`, read again every 250 ms.

| Word | What it does |
|---|---|
| `mesh show` | a magazine in each well and one beside each hand, all the time |
| `mesh test 4` | one turning 4 metres ahead of the camera: the drawing alone, no arms needed |
| `mesh drop` | every 2.5 s each weapon's old one falls out, with sparks |
| `mesh nodepth`, `mesh xray` | drawn over everything; faint where hidden |
| `mesh box`, `short`, `drum`, `shell`, `auto` | the shape for every weapon |
| `mesh size 1.2`, `mesh light 1.5` | larger, brighter |
| `mesh noold`, `mesh nosparks` | without ours falling out; without sparks |
| `mesh lag N` | the AC of N frames later (-3 to 3): if it swims against the gun at boost speed, the N that stops it |
| `mesh cost` | the GPU's time in the log |
| `mesh off`, `off` | nothing is drawn |
| `part_glow off` | no glow on the weapon's own part; the magazines' stays |
| `part_box LENGTH WIDE THICK [AHEAD OUT]` | every weapon's plate there, metres of the AC's: its size, then its middle from where the hand meets the shut part: ahead, and out of the gun. The rifle's is `2.94 0.34 0.27 0.34 0.235` |
| `part_box id N ...` | the same for one weapon, by the id the log gives |
| `well R U F [TILT [ROLL [SIZE]]]` | every weapon's well: metres right, up, forward; degrees; the magazine's size |
| `well left ...`, `well right ...`, `well id N ...` | one arm's; one weapon's, by the id the log gives |
| `well bones` | the weapon models' bones into the log, once an AC (read only) |
| `well bone` | the well where the weapon's learned plan has its magazine (RELOAD-PARTS.md); without a plan at its magazine bone, where one is named so |

### Not known

- Where any weapon's magazine well really is.
- The weapon bone and its model's origin are taken to be the same place (`well bone` only).
- Whether the depth still holds the scene at the end of the frame, in the missions as in the AC test.
- The weapon's own magazine stays visible in the gun while ours comes, unless the game's animation hides it.

## The sign at the gun

The owner, 2026-12-24: "Reloading, We need better indicator of reload needed per weapon but we can do this another time." The glows above say
where to reach, for a pilot who looks there. The sign says that the gun wants something at all, and what: to the corner of the eye, for each gun
by itself. Behind `rubiconvr_reload_sign.txt`; without that file nothing of it runs. 🧪 *Not seen in the headset yet.*

### What it shows

| The gun | The picture | Told from the others by |
|---|---|---|
| has a fifth of its magazine left, or less | small and quiet: a magazine with one or two rows of rounds in it, and how many are left | the only one with a number |
| is **empty**, and nobody has a magazine for it | the gun as a hollow **amber** outline in a thick amber ring that breathes, once in 1.7 s, with the magazines at the hips; under it a blue magazine that goes up into it | the only one with a ring |
| ... the other hand has one, or the gun itself is on the one at the hip | the same, the ring gone and the gun pale: go on | a magazine that moves |
| has it, and its part on top wants to be **pulled** | the part, blue, goes back and snaps home, an arrow over it | the part moves backward |
| ... wants to be **pressed** | the part comes down onto the gun | ... downward |
| is empty, and the reserve is too | an amber magazine, struck out; after 4 s only half as bright, for nothing can be done | the bar |
| is loaded | nothing, at once | |

Two rules make it readable without a word and without colours: **amber and hollow** is what is missing, **blue and solid** is what to do. The gun's side
is seen as its pilot sees it, with the barrel to the middle of the view, so the left gun's is the right one's mirrored; the number never is.

Nothing for what no hand reloads (energy weapons, single shells, the sword, the shoulders), for a gun in its holster, while a weapon's parts are
learned from a reload that runs by itself, in menus, the garage, scenes and loading. In Hybrid, and with reloads on Auto, the hands' part does not run, and a sign
lives only on its word. How hot an energy weapon is, is not known to us.

**What a gun needs is decided in one place**, by the hands' flow (`ReloadFlow.h`): the same answer lights the hips' magazines, the part on the gun and this. So
they never contradict each other. With both guns empty each has its own step.

### How it comes and goes

It is whole within 0.2 s of the last shot and gone within 0.2 s of the last step, always eased. In between, a step of the reload shows at once; going back
(a magazine dropped) waits until the picture before was there for a third of a second, so nothing flickers, whatever the counts do. A gun that is
not read for a moment keeps its sign for half a second. Between the last step and the game's count of the rounds (0.36 s in run91) a loaded gun reads 0: no sign.
When the hands say nothing for a tenth of a second, it goes out by itself.

### Where it is

- **Beside the gun**, 12 cm of the pilot's outward from its back, a little nearer to the eyes than the gun, 10 cm across, turned to the pilot and upright. Real
  depth, both eyes; it goes with the gun of the very frame, and not with the head.
- **Never in the way.** In the middle 20 degrees of the view it fades, all of it over 5 degrees, and also where either gun is aimed at.
- **Never out of sight.** Hands that rest hold the guns 50 to 75 degrees down, and the game's picture ends at 42. In the arm traces of runs 91 and 96 the right gun's sign
  would have been out of the picture 4 % and 56 % of the time, and the left one's nearly always. So the sign of such a gun waits at the picture's edge nearest to it, some 28 degrees down and 30 to the
  side, whole in both eyes' pictures. There it goes with the head. It gets there softly.
- **Behind the gun or an arm** a fifth of it stays to be seen. Behind a pillar too: it is an arm away.

With the hands of three recorded flights (`reload_sign_selftest --trace`) it is wholly there 97 % of the time and more, on average 24 to 31 degrees to the side and 11 to 28 down.

### The tick

The gun's hand already feels its magazine fly out, four short pulses in 0.4 s (`ReloadFeel.h`, `kOut`), once, as it runs empty. So no second one was added. `tick on` gives one short,
soft tick as the gun gets **low**, once a magazine, and never over another vibration. It is off.

### What it costs

Nothing without the file; with it, a few numbers a frame on the arms' thread, without a lock, and as little at Present; the card gets
nothing to do while no sign is there. With one: a short list an eye, two squares, no texture. `reload_sign_selftest --gpu`, both guns, on the PC of 2026-12-26 and without the game: 0.014 ms for both eyes at 2560x1440 (0.021 at 2944x3216), and some 35 us of the Present thread for both. In the game the log says it every 5 s.

### The words

`rubiconvr_reload_sign.txt` next to the game's exe, read again every 250 ms. An empty file is on.

| Word | Without it | What it does |
|---|---|---|
| `on`, `off` | on | |
| `size` | 1 | 0.5 to 2 times as large |
| `bright` | 1 | 0.2 to 2 times as bright |
| `low` | 0.2 | the share of a magazine that counts as low, 0 to 0.5; 0: never |
| `count on/off` | on | the rounds left beside a low magazine |
| `tick on/off` | off | the tick as a gun gets low |
| `edge on/off` | on | off: the sign of a gun that is out of the picture is out of it too |
| `test low/empty/magazine/rack/press/off` | off | that picture on both guns, in play, without a fight |
| `log on/off` | on | each change of a sign, and the counts every 5 s |

### Where the code is

`src/reload/SignFlow.h` (what it says, when), `SignPlace.h` (where), `SignConfig.h` (the words), `SignShaders.h` (the pictures), `SignPass.cpp` (the drawing), `SignLive.cpp` (between the
threads). It is drawn last of all, over the cockpit and a closing view, because it is nearer than both. `reload_sign_selftest`: the shipped reload with the hands' own flow for either gun and for both, ten reloads with the times of
runs 91 and 96, quick turns, silence, 40,000 places of both hands, and the drawing on Windows' software device; `--png <folder> --back <folder>` writes pictures over frames of a recording.

**Guesses**, to be tuned in the headset: how large, how far out from the gun, how solid behind it, where the edge is, the share that is low. No recording has a left gun that is reloaded by hand, so two signs at
once have only been drawn, never flown.

## Sound and feel

Status: the first set was heard in the headset in run71. The owner, 2026-12-22: "the sound design needs to be redone to be more
metal clunks ... It should sound more like a click, like the nail of the hammer of a trigger ... so it goes click, click, click
instead of boom, boom, boom." A second synthesized set did not do either. **What plays now is recorded**: the owner chose it by ear out of
three sets (version C), outside the game, and it was heard in the headset the same day ("The reloads feel pretty good"). The rack's two sounds came
after that and are **not heard in the headset yet** (🧪). Code:
`src/sound/Pack.h`, `PackFile.cpp` (the recorded set's file), `src/reload/ReloadSoundLogic.h` (the settings words, which sound, the ring, its voices),
`ReloadSound.cpp` (its part of the player), `ReloadSynth.h` (the made set), `src/sound/` (the thread, the output, the mixer), `ReloadFeel.h` (the
vibrations, how heavy a magazine is). Self-tests: `sound_pack_selftest`, `reload_sound_selftest`.

### The recorded sounds

One file, `rubiconvr_sounds.pak`, **next to `rubiconvr.asi`** (the launcher loads that from its own folder, so: next to `RubiconVR.exe`). The mod
reads it once at its start, 0.7 MB. Without it, or with one that is damaged, these moments are silent, the log says why in one line, and everything else
goes on:

`sound: rubiconvr_sounds.pak next to rubiconvr.asi: it is not there. The recorded sounds are SILENT (...)`

| In the pack | Takes | When (`ClipOf`) | Blows at, ms | Loudest 10 ms, 300 Hz to 5 kHz |
|---|---|---|---|---|
| `empty` | 3 | the trigger of an empty gun, also with a part still up | 0, 24 | -29 dBFS |
| `take` | 3 | a magazine taken from the hip | 0, 38, 78, 116 | -32 |
| `magnet` | 2 | it is drawn to the well: ticks, and a clack that has it | 0 to 56, **176**, 276 | -33 |
| `home` | 3 | it is in | 0, 58, 106, a rattle from 208 | -29 |
| `slam` | 3 | ... slammed in | 0, 114, 168, a rattle to 380 | -27 |
| `shut` | 2 | a part of the gun is shut, each of them | 0, **90**, 150 | -28.5 |
| `stow` | 2 | a weapon is in its holster ([HOLSTERS.md](HOLSTERS.md)) | 0, 42, **94**, 160, 202 | -30 |
| `draw` | 2 | ... leaves it | 0, 66, 98, 118 | -31 |
| `rackback` | 2 | the rack is at its stop ([RACK.md](RACK.md)) | 0, 12, **40**, 106, 142 | -30 |
| `rackhome` | 2 | ... it has snapped home, by itself too: a spring for 28 ms, then a double clack, its landing and its bounce | **28**, **82**, 136, 178, a rattle to 300 | -27.5 |

No take plays twice running, and each is up to 2 % faster or slower. All weapons have the same ones: a heavy one is felt harder, not heard deeper. The
other events of a reload are silent and only felt: the old magazine and the cover springing open have the game's own sounds
([GAME-SOUNDS.md](GAME-SOUNDS.md)).

**How loud.** The last column is what reaches the PC's output, both ears averaged, at the default volume. It was set from the game's own
mix (run 72): a rifle shot has -30 in that band (-21 over all: its weight is lower down), the game's own cover springing open -34, its closing clunks -41,
flying with the boosters -49 and never more than -44. So the dry click is 15 dB clear of the boosters, a slam has a shot's edge without its body, and
over all none comes within 5 dB of a shot. `tools/make_sound_pack.py` sets each take's level to it.

**The file.** `sound/Pack.h` describes it. Anybody can put a file there, so every size, offset, level and checksum is checked before it is
used, and with one thing wrong none of it is taken. A pack from before the rack is read as ever, with `take` and `shut` in place of its two sounds; the other way round it is
refused, since an older mod does not know those two: **a new pack goes out with a new `rubiconvr.asi`**. `sound_pack_selftest` tries 29 lies, a cut after every byte and 200,000 files with noise in the header, with
sounds of its own; `sound_pack_selftest --read <pack>` lists a real one.

**Why it is not here.** The sounds are layered and edited from recordings of the Sonniss GDC bundle ([credits](../THIRD_PARTY_NOTICES.md)). Its licence lets them go out in the mod's release; as files that can be taken out
of a public repository it does not. So neither the wavs nor the pack may ever be committed: git ignores them, and
`tools/check_release_files.ps1` fails on either. The maintainer makes the pack (`tools/make_sound_pack.py`) and adds it on release day
([RELEASING.md](RELEASING.md)). Whoever builds the mod gets one that is silent in these places; `sound made` has a set that needs no file.

### The made set

`sound made`. To listen without the game: open `docs/reload-sounds/index.html`.

Each is computed when it is first asked for, from the ringing modes of struck steel and what scrapes between the blows: no recording,
nothing of the game's, no file to ship. Three takes for each of three weights, 144 in all, 10.8 MB of memory. The seconds are for
a medium magazine; a light one takes 0.85 of them, a heavy one 1.25. PartUp and what follows it are for a weapon with a part of its
own to shut (docs/RELOAD-PARTS.md).

| Event | What it is | Seconds | Peak |
|---|---|---|---|
| Grabbed | two catches let the magazine go, the fist closes on it at 0.06 s | 0.26 | 0.62 |
| NothingLeft | two hollow ticks | 0.22 | 0.42 |
| OldOut | the bolt thrown back and stopped, a catch, the magazine scraping out and knocking on its way | 0.54 | 0.66 |
| MagnetOn | ticks, closer and closer for 0.34 s, and a clunk that locks | 0.50 | 0.58 |
| MagnetOff | ticks, further and further apart | 0.30 | 0.36 |
| Seated | the magazine stops in its well, two catches at 0.09 s, the bolt runs home at 0.27 s | 0.46 | 0.85 |
| Perfect | a magazine slammed in, instead of Seated: the hardest, brightest clank, the bolt at 0.12 s, a short ring of steel | 0.70 | 0.90 |
| Dropped | let go; the ground 0.26 s later, and two bounces | 0.76 | 0.55 |
| DryFire | **one click**: the hammer's nose on the firing pin, there within a millisecond, gone in 33 | 0.06 | 0.90 |
| PartUp | a catch, a short scrape, the part against its stop at 0.11 s | 0.28 | 0.62 |
| PartTouched | a tick for the hand, hardly heard: the quietest of all, 5 dB or more under the next | 0.05 | 0.20 |
| Halfway | the magazine is in, or a part shut, and a part is still up: a seating without its bolt | 0.24 | 0.60 |
| HalfwaySlam | ... slammed in: the clank without its bolt and ring | 0.30 | 0.78 |
| PartShut | the last part locks: the cover, a latch, the bolt running home at 0.10 s | 0.40 | 0.88 |
| PerfectEnd | ... after a slam: harder, the bolt at 0.08 s, a ring that climbs an octave | 0.80 | 0.90 |
| StillOpen | the trigger with a part still up: the same click as DryFire, and the loose part rattling after it | 0.20 | 0.86 |

**What went wrong the first time.** Every blow stood on a falling sine (`Canvas::Thump`): 50 to 76 % of a seating, a grab or the
magnet lay under 200 Hz, 31 % even of the dry click, and they took up to a second to die. That is the boom. Now there is no falling
sine, no hum, no air and hardly a room, and a high-pass takes out what is left below. **The self-test holds every take of every
weight to it**: under a tenth of the energy below 150 Hz (it is 0.3 % at most below 200), at least 60 % from 300 Hz to 5 kHz, no single
tone a third of a clunk (else it is a wooden "tock"), a longest time for each; and for the dry click nothing to speak of under
400 Hz, half of it over 1.5 kHz (it is 99 %), one attack, gone within 40 ms.

**What says "loaded".** Only four have the bolt and the ring: Seated and Perfect for a weapon that is loaded by its
magazine, PartShut and PerfectEnd for one whose part has to be shut after it. `HeardAs` chooses, from `Flow::partsLeft`,
`perfect`, `part` and `byHand`. The quick reload is one Seated; the parts that shut by themselves a step later are silent.

Each event has its own noise for good (`SeedOf`): it was the event's number, and adding events before Perfect had changed
Perfect's three takes without anybody asking.

**Weight** (`WeightOf`): `Feed::Single` or a magazine of 6 rounds or fewer is heavy, up to 24 medium, more is light;
not known is medium. Heavier is lower, longer and has more low end. The limits are a guess until the weapons' real
numbers are in.

**Playing them**, from any thread, at the frame an event happens (`Flow::eventSeq` changed):

```cpp
const Sensed s = SensedOf(flow, ammo[static_cast<int>(flow.eventWeapon)], tap, reloadsound::Recorded(), rack);  // how it is heard, where, how heavy
reloadsound::Play(s);
StartFeel(s, flow, partsHaptics, now, felt);  // felt: a PatternPlayer a hand
```

What happens at the weapon is heard at `flow.eventWeapon`, the rest at the hand (`SideOf`). `tap`: a part too short to push
(`PartStep::tap`) clicks lightly whatever the weapon. `rack`: the part is one that is pulled (`Output::eventPulls`): its PartUp by hand is the end of the pull,
its PartShut is home, and both have sounds of their own (`By`). MagnetOff, Dropped and a magazine that is in end a MagnetOn that
still hums.

**The player.** `Play` writes one 64-bit slot of a 16-slot ring and wakes the mod's sound thread: no lock, no wait, no
allocation; a full ring drops its oldest. The thread, its one output and the limiter are shared with the holsters and the
blade: `src/sound/Player.h`, described in docs/BLADE.md "The one stream". At most eight reload sounds play at once, bent
under full scale, each at its hand as the head turns. A sound asked for more than 0.3 s ago is left out.

**Switch**: `rubiconvr_reload.txt` next to the game's exe; without it nothing here runs. Read once a second, live; the vibrations stay whatever it says.

| word | |
|---|---|
| `sound on` | the default, also without any `sound` word: the recorded set, at 0.5 |
| `sound 0..1` | the recorded set, so loud: 1 is 6 dB over the default |
| `sound off`, `sound game` | neither set: only the game's own sounds |
| `sound made` | the made set, at 0.6, and the vibrations that go with it |
| `sound_part off` | a part shut, or the rack home, is left to the game, whose own closing sounds follow up to 0.35 s after it; `on` is the default: the hand is answered at once |

**When it is silent**, the log says why, one line each time it changes:

- `sound: MUTED`: the game is muted in Windows' volume mixer. Our sounds play in the game's process, in its
  own line of the mixer, so they are muted with it. The mod only reads this and never changes it.
- `sound: quiet`: no output, or it went away. Tried again every 5 s; a changed default output is picked up at the next
  sound, within a second while one plays.

### The vibrations

`FeelOf(event)` gives a pattern for the hand with the magazine and one for the weapon's hand; Seated has both. The
times are the sound's, so a knock is felt as it is heard; `Weighed` applies the weight. Pulses in a hand never
overlap, because a new vibration replaces the one running. The locking of a part is a double blow in both hands, the
second where the bolt is heard. With the recorded set the patterns are `RecordedFeelOf`'s: each knock where the recording has its blow (the
table above; `make_sound_pack.py` prints them), and as long for a heavy weapon as for a light one, since the sound is. `parts_haptics` (0 to 2) multiplies what the parts' own events give, on top of `haptics`.

**While a part is pushed** (`PartPull`): a pull from 0.10 to 0.62 that grows with how far the part has gone, as vibrations of
80 ms given every 30, so there is no hole; a part held still for a quarter of a second keeps a third of it.
**While the rack is pulled** (`PartTeeth`): a tick of 12 ms at each of six teeth along the part's own way, 0.33 to 0.55, none after the last but the stop; softer on a hand that
takes it home again, nothing while it is held still. Then a hard tick at the end of the pull, and let go, two kicks at full strength in both hands.
**While a part waits** (`PartReminder`, with `hint on`): two ticks in the gun's hand after 1.2 s, then every 2.5 s.

**Who plays them.** `src/reload/Reload.cpp` runs one `PatternPlayer` a hand, once per camera write, times `haptics`. Each
pulse goes through `xrinput::Vibrate` (any thread; one waiting per hand, the newest wins) to the XR thread, which gives it in
`Sync` with `xrApplyHapticFeedback`. The `Haptic` action is bound to both hands' `output/haptic` in each profile. None is given
once the mod is leaving (`docs/EXIT.md`) or while the controls are not ours.

## The game side

Status: written 2026-12-22, **nothing of it has run in the game yet** (🧪). Code: `src/reload/WeaponAmmo.cpp` (the
thread, the log), `AmmoConfig.h` (the words), `AmmoHold.h` (the hold), `AmmoProbe.h` (the probe's lines),
`src/bridge/AmmoObjects.h` (the game's weapon slots). Self-test: `weapon_ammo_selftest`, which plays the hold against
the game's own reload, rewritten from the exe, on a fake memory.

Everything marked **[static]** was read from armoredcore6.exe 1.9.0.0 on disk; the game not run, nothing in the exe
hooked or changed. `+X` in the text is an RVA. The game's memory is reached through the bridge only (GAME-BRIDGE.md).

### What the game keeps [static]

`[PlayerIns +0x320]` module table, `[+0x138]` CSChrWeaponModule (vtable `+0x3829510`, its character at `+0x08`), slot n
at `+0x10 + n * 0x480`: 0 left arm, 1 right arm, 2 and 3 the shoulders. A slot has one or two units (a weapon's
modes) at `+0x40`, 0x110 bytes each; how many at `+0x260`, the current one at `+0x264`.

| In the unit | What |
|---|---|
| `+0x14`, `+0x18` | the weapon's id; its parameter row (shared by everyone who carries it: **never written**; it need not start on 8 bytes, run63) |
| `+0x58` | rounds in the magazine (-1: without end) |
| `+0x5C` | the reserve (-1: without end) |
| `+0x60` | rounds put aside by a reload that began before the magazine was empty |
| `+0xA0` | 0: a magazine; 1: comes back by itself; -1: not updated yet |
| `+0xA4`, `+0xA8`, `+0xB0`, `+0xB4` | a reload runs (byte); its seconds; the seconds so far; the share |
| `+0xB8`, `+0xB9` | an animation asks for no reload in the next frame; in this one |
| `+0xD0`, `+0xD8` | heat (0 to 1000); overheated |

| In the row | What |
|---|---|
| `+0x244` | the magazine's size (0 or less: no magazine) |
| `+0x39C` | the reload, seconds |
| `+0x58C` | cooling a second: over 0, a weapon that heats |

**The reload** (`+0x907DB0` each frame, `+0x908940`). None running: it begins when the magazine is at 0, the reserve is
not, and no animation forbids it (`+0x90AEC0`). Running: the seconds are worked out again and the count goes up; past
them the game loads `size - aside - rounds` from the reserve, adds what was aside, and ends the reload.

**The game's own reload of a part-used magazine** (`+0x9059D0`) is two writes: the rounds go aside, the magazine is 0. The
rule above does the rest. It is called from a handler table (`+0x7CBA50`), I think by the reload animation's
event: that part is a guess.

**What a weapon takes** (`Ammo::feed`): a size over 0 and kind 0 is Magazine, or Single when the size is 1; kind 1 is Heat
(it comes back by itself); no size and a cooling is Heat; no size and rounds of -1 is Melee; else None. Only Magazine
is ever held. A single-shot weapon is empty after every shot, and a shell from the hip each time would be work, no fight: it is the game's.

**More rounds than the magazine holds** (for the perfect reload). All read from the exe [static]:

- The load itself (`+0x90BD60`) adds `clamp(n, 0, reserve)` and what was aside to the rounds and never looks at the size.
  Only where ammunition is free (`+0x904D90`) does it cut the rounds to the size, and only at the next load.
- "Not full" (`+0x900800`, `+0x900820`) is `rounds < size`: 35 of 30 counts as full, so no reload is offered.
- A supply (`+0x907750`) adds nothing to a magazine that is over its size, and takes nothing away.
- The HUD asks two getters, for the rounds (`+0x902C20`) and the size (`+0x902B80`). **What it draws for 35 of 30 is not
  known**, and neither is whether something that was not found cuts the number back.

### What the hold does

Whenever `rubiconvr_reload.txt` is there and nothing in it says otherwise (`hold off`, `sim`), only in the two arm slots, and
only these three fields: the seconds so far, the rounds, the rounds aside; without `perfect off` also the reserve.

- **Held.** While an arm's reload runs with 0 rounds, its count is kept 1 s under its end (half the reload, when that is
  shorter). The game goes on believing it reloads. The empty magazine flies out as always.
- **Seated**, and the weapon's own parts shut, if it has any. With a plan the count is put a quarter of a second before the first of the weapon closes
  (`closes_at`), and the game runs the rest, at most 0.8 s, with its own sounds. Without one, or with `time now`, it is put past the end: the game loads
  the magazine itself in its next frame. `time game`: the count is only let go, and what is left runs, up to a second. `time N`: its last N seconds run.
- **Thrown out** (the hands' flick, or `hold test N early`): the game's own two writes. Not with nothing in
  reserve (the game would never begin, and the rounds would be stuck), a full magazine, rounds aside already, or while
  a burst leaves. The rounds left in the old magazine are not lost: they come back with the new one.

- **Perfect**, unless `perfect off`: once the game has loaded the magazine, the extra rounds move from the reserve into it,
  both numbers in one step and only over the very two that were read, so a shot in between is never undone and there are never
  more rounds in all. A reserve of 2 gives 2. Then the count is watched for half a second: `the extra rounds STAYED`, or `the
  game CUT the magazine back to its size`, after which that arm gets no more until the game is started again. With `perfect off`
  nothing is written, and the log says how many it would have been.

**The trigger has no part in it.** The game reloads an empty weapon by itself, in the next frame, without a pull: only the
counts and the animation's byte are asked. So withholding the dry trigger does not keep a weapon empty; the held count does.

**How it lets go.** The game is never told to stop anything, so letting go is to stop writing, and the weapon is loaded
at most 1 s later. That happens when:

- the hands' flow has stopped (a quarter of a second), neither hand has been tracked for 2 s (either can reload it: one
  brings a magazine, the other the gun to a hip), or the weapon's magazine well has not been found for 2 s (or this build has no wells): a magazine that cannot be
  put in is never waited for;
- `hold off`, `off`, `sim`, or no file;
- the head camera is not at the AC's eyes in play (menu, scene, garage, loading), or the game is paused or closing;
- the AC, its module or the weapon is another, a check fails, or our thread dies;
- a supply has put rounds in, or the game has not taken a seated magazine within 2 s;
- nobody has loaded it for 15 s (`loads_itself`; a hand that has its magazine, or works its part, makes the time run half as fast).
  For that one reload it is the game's; the next one waits for the player again;
- with `parts free`: the weapon's parts can only be learned from a reload that runs by itself (`reload::RunsFree`, at most two of
  them per weapon and start; no magazine is asked for meanwhile, the log says so, and `learn off` forbids it).

Rounds put aside for a reload the game does not begin are put back after 1.5 s. A write that lands just after the game
ended the reload is taken back, or the next one would be over at once.

**Checked before every write**: the module's vtable and owner, the slot's owner and number, the weapon's pointer back
to its slot, every number's range, the known build, and the bridge's own rules.

### The words

`rubiconvr_reload.txt`, next to the game's exe, re-read four times a second. The file is shared with the other parts.

| Words | |
|---|---|
| `hold on` | an arm weapon's reload waits for the player's magazine. **On without a word**: the file alone is enough, and no arm weapon reloads by itself |
| `hold left`, `hold right`, `hold off` | one arm; none: the game reloads by itself, and the player's magazine is only a shortcut |
| `time plan` | loaded by hand: ready after the last piece of the game's reload, where the weapon closes, with the game's own sounds: [GAME-SOUNDS.md](GAME-SOUNDS.md). **On without a word**; one with the plain rack after the last 0.35 s; one whose parts are being learned after all that is left |
| `time now`, `time game` | ready at once; after all that the game's reload has left |
| `time N` | after its last N seconds (0.05 to 0.8), whatever a plan says |
| `loads_itself N`, `loads_itself off` | a weapon that nobody loads for N seconds (5 to 120) is loaded by the game after all. **15 without a word**; off: it waits for ever |
| `hold test N` | no hands needed: each magazine counts as seated N seconds after the reload began (1 to 60) |
| `hold test N early` | the same, and a reload begins 1.5 s after the last shot out of a part-used magazine |
| `hold test N perfect` | the same, and each one counts as slammed in: its extra rounds come too. `hold test N early perfect` is both |
| `perfect on`, `perfect off` | a perfect reload's extra rounds are written into the game. **On without a word** |
| `sim` | the hands play with made-up magazines: the game's own are left alone |
| `off` | nothing |

`hold` with two numbers is the hands' word. While `rubiconvr_reload_probe.txt` is there, the read-only probe logs all four
slots, once a second and at every change.

### For the other parts

`weaponammo::Start(well, also)` in `AsiMain.cpp` hands everything on (`reload::Use`, called there and nowhere else): the
ammunition, the events (OldOut, and what loads: `Loads()` in `ReloadTypes.h`, a Seated or the last PartShut; every event goes on
to `also`) and `well`, where a magazine well is. Both are the
picture's (`reload::view::WellOf`, `reload::view::OnEvent`).

A reserve of 0 is given as 0. One without end reads 9999, also where the game gives ammunition for free (`+0x904D90`: it
then keeps the number it had, and reloads even at 0). While a reload is held, `reloading` is true and `left` stays at the
1 s it still has.

### The live test

**1. The fields (AC test, about a minute; read-only).** An empty `rubiconvr_reload_probe.txt`; no `rubiconvr_reload.txt`, or `hold off` in it. With a
rifle or a handgun on each arm and anything on the shoulders:
one shot, then two more; empty the magazine; let it reload; fire three, then press the game's own reload; fire each
shoulder. The log must show:

- `reload: probe: 1s: R arm: weapon <id>, magazine | rounds N of SIZE, reserve ...`: the numbers on the HUD.
- `R arm: rounds 12 -> 11` at each shot (left out past 24 lines a second).
- `R arm: rounds 1 -> 0`, then `RELOAD BEGINS`, then `RELOAD ENDS` with the rounds back and the reserve down by as many.
- `the reload ran 2.5 s by our clock; its count went from 0.0 to 2.5 of 2.5 s`: **both times the same**. This line proves
  the field that is written.
- The game's own reload with rounds left: `rounds 9 -> 0, aside 0 -> 9`, then full again.
- A blade `melee`, an energy weapon `heat or recharge`, the shoulders as they are.

If a number is wrong, the `raw` lines (at the first sight, at empty, at a reload's start and end) hold every byte needed
to find the right one. `NOT READ: ...` or `weapon module is NOT found`: the route is wrong; nothing is written then either.

**2. The hold, without hands (30 s).** `hold test 4`. Empty the right arm: the magazine flies
out, the gun stays empty for 4 s, then is full at once. The log: `reload: R arm: held`, once a second `R arm WAITS for a
magazine`, `seated`, `loaded`. A shoulder reloads as always. Then take `hold test 4` out, leaving the file, with
the arms off: the gun must reload by itself as always (nobody can bring it a magazine). Then `hold test 4 early`: fire three, wait
1.5 s: `started early`.

**3. The extra rounds, without hands (30 s).** `hold test 3 perfect`. Empty the right arm's rifle
once. The log: `loaded`, `perfect: extra rounds out of the reserve`, then `the extra rounds STAYED` or `the game CUT ...`. Look at
the HUD: what does it say for 35 of 30, and does its gauge stay whole? Fire: it should count 35, 34, 33, and the next
reload should come at 0 as always.

**4. With the hands**: the file alone, empty or with `on`, after the wells are looked at (the next section has the whole order).

### Not known

- What the picture and the HUD do while a reload is held: the gauge should stand still a second before its end, and I
  expect the arm to be back in its place by then. A guess.
- Whether a lowered or raised arm animation lasts as long as the reload. If the gun stays down while it is held, say so:
  `kMargin` in `AmmoHold.h` moves the place where it waits.
- What the HUD shows for a magazine with more rounds than its size, and whether anything cuts it back.
- A weapon with two modes: only the current one's reload is held.
- Whether some weapons keep their burst count above 0 at rest: an early reload would then never begin (`burst left` in
  the probe's lines says so).

## The first runs, in order

Each step needs the one before it. `rubiconvr_reload.txt` may be changed while the game runs. Steps 1 and 2 need no hands;
from step 3 on `arms on` in `rubiconvr_vrik.txt` and native stereo's `eyes`.

1. **The ammunition is read right** (AC test, a minute, writes nothing): "The live test", part 1. Only the empty
   `rubiconvr_reload_probe.txt`.
2. **The hold** (half a minute): part 2, `hold test 4`. This is the first run that writes.
3. **The drawing** (ten seconds): `mesh test 4` and `mesh cost`. A dark magazine with an orange band turns 4 metres ahead (half
   a metre for the player), the same in both eyes, whole, sharp and at one depth when each eye is closed in turn. The log:
   `the magazines can be drawn`, then every 5 s `eyes drawn`, `hidden by the scene's depth`, the GPU's time.
4. **The wells** (a minute): `mesh show` and `well bones` instead. One magazine hangs from each gun and one stands beside
   each fist. They must stay with the guns while the arms swing and at boost speed, and hide behind the AC's own arms and
   behind walls. Then move the wells with `well R U F` until the magazine sits in the gun, `well id N` for each weapon.
   All of it in one eye only, or shaking: say which eye, and try `mesh nodepth`, then `mesh lag 1` and `mesh lag -1`.
5. **The gesture with made-up magazines**: `sim` alone. Empty a gun, other hand to the hip, thumb down, bring it under the
   fist that holds the gun. The magazine is drawn all the way, although the well is the hands' made-up one.
6. **The ways to reload, with made-up magazines** (`sim`, and `eject flick` as a second line; two minutes). The log's
   `reload:` lines name each.
   1. Fire a few rounds, not all. Other hand to the hip, thumb down, no grip: a short buzz and no magazine.
   2. Empty the gun. Look down: an orange magazine at each hip. Hold grip and thumb, bring THAT gun down onto the left one: it jumps
      to the gun and goes in with the push. Empty it again, the same at the right hip, and once without pushing. The log: `QUICK`, `PUSHED in`.
   3. Empty it. Other hand to a hip, thumb and grip together as you did in run65, and push the magazine in slowly: a
      thump, no bonus. No weapon goes into a holster and no missile leaves.
   4. Again, but slam it in from below: a harder sound that rings, a longer blow in the hands. The log: `PERFECT`, `35 of 30`, and
      the speeds. Five of each, slow and slammed: the speeds say whether 120 is right.
   5. Fire a few rounds, then roll the gun sharply to the side with the thumb on its rest: the magazine falls out. Then aim
      about quickly for ten seconds, and fire: it must not fall out.
   6. The holsters: `on` in `rubiconvr_holsters.txt`, both guns full: a grip at a hip fires the shoulder weapon, thumb or no thumb;
      behind the shoulder it stows and draws.
7. **All of it**: `on` alone. Empty a gun: it stays empty until a magazine from the hip is in. The shoulders reload by
   themselves. Slam it in: 35 of 30. If part 3 of "The live test" has shown that the game does not like that: `perfect off`.
8. **The weapon's own parts**: the same file, once the log has said `has a PLAN` for the weapon in the arm.
   [RELOAD-PARTS.md](RELOAD-PARTS.md).
