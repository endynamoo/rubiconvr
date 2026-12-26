# Comfort: fast flight without feeling sick

🧪 Built on 2026-12-26, tested offline, **not tried in the headset yet**. All of it is off until you ask for it.

AC6 is harder on the stomach than most games: up to 229 m/s in an assault boost, quick boosts of 0.3 s, sudden stops, knock-backs, landings. Your eyes see all of it and your body feels none of it.
What is here takes some of that sight away, gives your eyes something that stays still, or takes out movement you did not ask for. **It can help. It does not help everyone,
and nothing here is a treatment.** Take breaks, and stop as soon as you feel unwell.

None of it touches the headset's frame rate: a steady one is the first thing that helps.

## What there is

| | In the launcher | |
|---|---|---|
| The view | Vignette, Shape, Narrow, Blink | the edges darken while the AC moves you |
| Anchors | Frame, Crosses, Horizon | things that stay with your room or your seat |
| Turning | Turn, Speed | steps in place of a smooth turn |
| The camera | Steady, Rumble | no shakes; the push goes to your hands |

## The cards

| | Off | Light | Strong |
|---|---|---|---|
| Vignette | off | light, the floor stays in sight | strong, the floor stays in sight |
| Horizon | off | while moving | while moving |
| Crosses | off | off | while moving |
| Frame | none | none | cockpit |
| Turn | smooth | smooth | steps of 45 degrees |
| Blink | off | off | on |
| Steady | off | on | on |
| Rumble | 0 | 40 % | 60 % |

A single choice changed after a card stands over it, and the page says Custom. The sets are `Preset` in `src/comfort/ComfortConfig.h`.

## The words

`rubiconvr_comfort.txt` beside the game's exe, read four times a second, for tests by hand. The launcher writes the same words into `launcher.ini` ([LAUNCHER-SETTINGS.md](LAUNCHER-SETTINGS.md)).
The last word on a thing counts.

| Word | Values | As it ships | In the launcher |
|---|---|---|---|
| `preset` | `off`, `light`, `strong` | `off` | the cards. It sets every word below, so it comes first |
| `vignette` | `off`, `light`, `medium`, `strong` | `off` | Vignette |
| `shape` | `round`, `sides`, `floor` | `round` | Shape |
| `narrow` | 0 to 30: degrees off each side, always | 0 | Narrow |
| `blink` | `on`, `off` | `off` | Blink |
| `around` | `none`, `visor`, `cockpit` | `none` | Frame |
| `clear` | 0 to 1: how clearly that is seen at rest | 0.5 | no |
| `crosses`, `horizon` | `off`, `moving`, `always` | `off` | Crosses, Horizon |
| `snap` | 0 (smooth), or 15 to 90 degrees | 0 | Turn |
| `repeat` | `on`, `off`: a stick held to the side steps on | `off` | no |
| `turnspeed` | 0.2 to 2, times the stick's own | 1 | Speed |
| `steady` | `on`, `off` | `off` | Steady |
| `lunge` | `auto`, `soft`, `hard` | `auto`: soft while `steady` is on | no, for comparing the two |
| `rumble` | 0 to 1 | 0 | Rumble |
| `test` | 0 to 1: holds how far everything has come out | not set | no, for looking at the pictures |
| `off` | nothing of it | | |

## The evidence

Studies disagree, and none of them is about a game this fast.

- **A view that narrows while it moves helps on the whole, not every time.** A meta-analysis of 97 studies found it, and backgrounds that do not move with the world, consistently linked with less sickness
  ([2025, seen as an abstract only](https://www.epistemonikos.org/en/documents/d98741ce00bf8461d40a29f033f6f03b52d8ef9a)). An earlier review counted 4 of 10 papers with a clear effect, and 7 of 11 for changes to the
  camera such as turning in steps ([Ang and Quarles 2023](https://www.frontiersin.org/journals/virtual-reality/articles/10.3389/frvir.2023.1027552)).
- **More at once is not always better.** With 201 people in a shop-bought VR game, a narrowed view helped and so did turning in steps; both together helped no more, and in some cases no more than nothing
  ([Kelly and others 2024, listed here](https://par.nsf.gov/biblio/10432383)). Strong does both: if it does not help you, try Vignette alone or Turn alone.
- **With the ground left in sight** a narrowed view was more comfortable, with no drawback found ([Wu 2022](https://conservancy.umn.edu/items/f0022589-b561-45da-8495-3943f2df02c8), its abstract). That is the shape Floor.
- **A frame near the eyes is unsure.** Most papers on such frames found no clear effect (Ang and Quarles), and a virtual nose did nothing for 32 people
  ([Yip and others 2024](https://pmc.ncbi.nlm.nih.gov/articles/PMC11522211)).
- **Views that swing to and fro make it worse** (the meta-analysis): the reason for Steady.

## The measure

How much is your view being moved just now, by anything that is not your own head? The vignette and the anchors follow that number. `src/comfort/MotionLevel.h` works it out (pure), `MotionLive.cpp` runs it once a
frame at the camera write (`PublishEye` in `src/render/CamWrite.cpp`), so it is of the frame that is being drawn.

- **What it takes:** the AC's place, the yaw your view turns from ([BODY-LOCK.md](BODY-LOCK.md)), and your eyes' place *without your head's own movement* (`DrawnEye::base`). Your head, a lean and the room's offsets
  ([ROOM-SCALE.md](ROOM-SCALE.md)) are not in it. While the AC walks after a step of yours, its walk does not count either.
- **The speed** is the way over the evened frame time. The AC goes the same way each frame while the clock between two looks jumps: in run 76 the speed by the clock was 21 m/s off from one frame to the next, this one
  1.5. So a push is seen in the frame it comes.
- **What counts:**

| | Share |
|---|---|
| Walking 29 m/s, boosting 90, an assault boost at 229 | 0.14, 0.38, 0.53; a third less once it has stayed the same for some seconds |
| A push: falling (45 m/s²) and a bend while boosting | nothing under 80 m/s² |
| starting to walk 130, letting go of a boost 100 to 220, a boost 450 and more, a landing | up to all of it at 420 |
| A smooth turn | nothing under 8 degrees a second, all of it at 120 |
| A snap turn (over 12 degrees in one frame) | nothing: there is no movement to follow |

- **The level** (`amount`) goes up within 0.08 s, waits, and comes down within 0.35 s, later after an assault boost. While one boost follows another it stays, because edges that open and close all the time are worse
  than edges that stay. In five boosts within five seconds (run 76) it goes down half as far in all as a plain follower would.
- **It ends by itself.** 100 ms after the last camera write everything begins to fade, at 250 ms it is 0: a load, the pause menu, the headset off.
- **Cost:** some additions once a frame on our own camera thread; nothing is read from the game, nothing waits. While all is off, only a look at the file four times a second.

For the other parts: `LatestMotion(Motion*)` and `LatestConfig(Config*)` in `src/comfort/MotionLive.h`, any thread, never waiting.

The log says the words at every change, and every ten seconds in play:

```
comfort: vignette light, shape floor, narrow 0, around none, clear 0.5, crosses off, horizon moving, snap 0, blink off, turnspeed 1, steady on, rumble 0.4
comfort: 10.0 s in play (720 frames): amount 0.41 mean, 0.93 most; moving 0.22, 0.44; pushing 0.15, 1.00; turning 0.02, 0.31 | the AC 61 m/s mean, 154 most, pushed 1980 m/s2 at most, the view turned 44 deg/s at most, shake 0.52 at most
```

(The second line's numbers are made up here.) Self-tests: `comfort_motion_selftest`, with stretches of runs 76, 77 and 95 as they were flown (`--trace <csv>` runs it over another flight), and `comfort_config_selftest`.

## What it cannot do

- It does not make you immune, and it cannot know how you feel. Nobody has measured yet whether it helps in this game.
- The numbers of the measure are ours, set against recorded flights, not against people who got sick.
- It cannot take out what the AC does with you: the speed, the jumps and the stops are the game.
- Scenes, menus and the garage are not covered: nothing is drawn there.

## Turning

Turning with the stick is the worst motion of all for most people: the whole world goes round, and your body feels nothing. In a review of 88 papers changes to the camera
such as snap turns had a clear effect in 7 of 11 ([Ang and Quarles 2023](https://www.frontiersin.org/journals/virtual-reality/articles/10.3389/frvir.2023.1027552)).
Status: 🧪 built and self-tested (`turning_selftest`), **not flown yet**.

| Word | | |
|---|---|---|
| `snap 45` | 0 (off), 15 to 90 | a flick of the right stick turns your view by that many degrees at once |
| `repeat on` | off | a stick held to the side steps again every 0.35 s |
| `blink on` | off | a short dark at each step (the view's part) |
| `turnspeed 0.6` | 0.2 to 2, 1 as it is | smooth turning, slower or faster. Not used while `snap` is on |

They need the body lock ([BODY-LOCK.md](BODY-LOCK.md)), which is on by default.

### What a snap does

1. The stick goes from the middle past 0.7, plainly sideways (at most 31 degrees askew): one step. It has to come back within 0.35 before the next, and two are 0.25 s apart.
2. The **view's base** B steps, and does nothing else: no sweep, no easing. The game never gets the stick.
3. The **AC comes after the view** as it does after your head, by the game's own turning through the auto-turn's stick, from 3 degrees on and not only from 15. Several flicks add up
   while it is still on its way; past half a turn it takes the short way round.
4. A light tick in the right hand.

The AC is there quickly: the game's full stick turns it 104 to 130 degrees a second [log, runs 63 to 96]. In the made-up game of the self-test it is within 5 degrees 0.4 s after a flick of 45 and
0.8 s after one of 90.

**Up and down stay the repair kit and the scan.** A push up or down is no step, not even when it rolls over to the side, and pressing the stick in (Target Assist) is none either. 4000 made-up
pushes in every direction: none was both.

### While the AC is behind the view

It is the state you are in after every quick look over your shoulder, only on purpose. So most of it is known:

| | |
|---|---|
| Walking, boosting, quick boosts | along the view from the first moment: the left stick is turned by the angle between the two ([LOCK-ON.md](LOCK-ON.md) 3.4) |
| Arm guns, the sword (Motion) | follow your hands in the view's frame; the chest turns under your head by itself, up to all the way round |
| Shoulder weapons | to the reticle, at most 60 degrees off the AC's front ([SHOULDER-AIM.md](SHOULDER-AIM.md)): after 45 at once, after 90 when the AC has come a third of the way |
| Arm guns in Hybrid | to the reticle; the arms are the game's and point along the AC until it is there |
| Assault boost | flies along the **AC**, so for the half second it needs it still goes the old way |
| Target Assist | the view steps, the AC stays with its target, the lock stays. **The flick is no longer passed on** to the game there, so it changes no target; the click still does what it did |
| A lock in the making | [not known] whether the game looks for targets along its own camera (then new ones come when the AC is round) or along ours. Only a flight can say |
| The quick turn (an upgrade of the AC) | [guess] if it wants the right stick to the side, it no longer gets it with `snap` on |
| Where your eyes are | they stand a metre ahead of the AC's head joint along the AC's front, not the view's. While it comes round they slide sideways: 0.8 m of the AC's, 9 cm of yours, at 45 degrees. As after every look aside today |

### Turning speed

- **Under 1** the stick reaches the game weaker, and AC and view turn together as always. The game's camera takes nothing up to 0.49 of the stick and then in proportion [run53's trace; one pilot's
  settings], so only what is over that is made less: 0.5 is half as fast at every push.
- **Over 1** the game gets a stronger stick as far as it goes. What is still missing only the view turns: it goes ahead, the AC comes after it when you let go. At most 110 degrees, and slower from 80 on.
- Under Target Assist the view turns by itself; there it is `turnrate` times this.
- What a full stick turns is measured as before: against the stick the game gets.

### In Hybrid

| You turn with | Snap | Turning speed |
|---|---|---|
| a gamepad's right stick | the same flick. Also when the game reads the pad by itself, past us | yes |
| a flight stick, or the twist of a single one | the same: past 0.7 and back. `repeat on` suits a stick that is slow to come back | yes |
| the VR controllers as a gamepad | the same | yes |
| the mouse | none: a mouse has no flick, and a turn in steps under a hand that moves smoothly is worse. The game has its own mouse speed | no |
| keys | none: the game reads them by itself | no |

### What else turns the view

From the code, and from 8487 seconds of play in the logs of runs 73 to 96, where B moved in 86 of them:

| What | How often | With comfort |
|---|---|---|
| your stick, and 0.2 s after it | 70 | `snap`, `turnspeed` |
| your stick under Target Assist | 1 | the same |
| a jump of the AC's front by over 45 degrees in one frame, or the lock beginning anew: a menu closes on another shot, a retry, a teleport | 15 | they were steps already; with `blink on` they are dark too |
| Target Assist, the auto-turn, a knock-back, the assault boost, the camera's own easing | never | B does not follow them (`follow stick`) |
| with the mouse only (`follow all`): every turn of the game's, for nobody can tell it from the mouse's | - | as it was. Telling them apart needs the mouse's own movement out of `DState`: not built |

So in Motion, and in Hybrid with a pad or sticks, **no smooth turn of the view is left with `snap` on.**

### How it is built

`comfort/Turning.h` (pure) stands between the stick and the controller in `body/BodyLock.h`: it takes the stick away and hands it a step (`Inputs::snap`), or a weaker stick and the view's share
(`share`). `comfort/TurnStick.h` carries the whole stick from the headset's thread. `comfort/TurningLive.cpp` has the words, the tick, the blink and the log, on the AC eyes' anchor thread.

The game writes three cameras in one frame and our thread reads in between, so a step could be in the last and not in the first: `StepLatch` in `render/CamWrite.cpp` lets it wait for the next frame.

With `snap 0` and `turnspeed 1` nothing is changed: the old controller and the new one gave the same bits in 2.4 million random ticks.

### The log

- `turn: comfort: snap 45 deg a flick of the right stick ...` when the words change.
- `turn: snap +45 deg: the view's base is 57.3 now, the head +46.1 deg off the mech's front`, at most one a second.
- `turn: snap: the AC came round in 0.52 s`: within 15 degrees.
- `turn: snap: THE AC DOES NOT COME AFTER THE VIEW: ...` when it has turned less than 5 degrees for 2 s. Not under Target Assist or in a menu.

### Live test, Motion (5 minutes)

1. `snap 45`. In the AC test, stand still, flick right. The view is round at once and then **stands still** while your AC turns under it. Say if anything slides or flickers.
2. Four quick flicks: half a turn. Does the AC come round? The log says how long it took.
3. Hold the stick to the side: one step only. Then `repeat on`: steps while you hold it.
4. Walk forward and flick: you go where you look, at once. The same in a boost, then in an assault boost: how long does it fly the old way?
5. Push up (repair kit), down (scan), then flick left and right quickly: no kit is taken by a flick, no step by a push.
6. Fire the arm guns and a shoulder weapon right after a flick of 90. With an enemy to the side: flick to it. When does the target box come, at once or when the AC is round?
7. Target Assist on an enemy, flick: the view steps, the lock stays. Off: the AC comes to the view.
8. Pause, push the right stick aside, close the menu with it still out: no step.
9. `snap 0`, `turnspeed 0.5`, then `2`: AC and view, do they stay together, does it feel even?

### Live test, Hybrid (3 minutes)

1. With a pad: `snap 45`, 1, 2, 4 and 7 from above. The AC must not turn on by itself while you hold the stick.
2. Fire right after a flick: where do the shots go?
3. With sticks: twist, or the right one to the side. Does one twist give one step? If it is hard to come back, `repeat on`.
4. With the mouse: everything as before.

## The camera's own movement

What moves your view that you did not do and do not expect, how hard it is, and what can be done about it. Status: 🧪 built and self-tested (`comfort_steady_selftest`), **not flown
yet**.

| Word | Without it | |
|---|---|---|
| `steady on` | off | falls and jumps begin and end softly for your eyes |
| `rumble 0.4` | 0 | 0 to 1: a soft hum in the hand a push comes from, and a bump at a landing |
| `blink on` | off | also a short dark at a boost |

### What the flights show

Eleven flights of the owner's (runs 71 to 95), 33 minutes, every frame. "Yours" are your metres: the AC's divided by 8.19.

| What happens | The camera: up and down | The camera: over the ground |
|---|---|---|
| Standing, turning, walking, boosting on the ground | nothing, to the bit | the AC's own way, from frame to frame even to 0.2 to 0.3 cm of the AC at a steady 72 pictures a second (0.03 cm of yours); 5 cm where the frame rate swings (run78) |
| Firing your own guns (standing) | nothing | at most 0.7 cm of the AC |
| Taking a hit (16 seconds with hits while standing, up to 1419 AP) | nothing | nothing in 15 of them, 7 cm of the AC in one |
| A landing (52) | the fall stops within 20 ms: from 5.3 m/s of yours in the middle, 13 in one of ten, 19 at the most | as before |
| A jump or a launch (36) | 7 m/s of yours in three frames, 11 at the most | as before |
| A quick boost, or another way in a boost (some 460) | little | 8 m/s of yours **in one frame**, 14 in one of ten, 35 at the most |
| An assault boost begins (15) | 1.5 m/s of yours | 18 m/s of yours in one frame |
| ... and ends, or any fast stop (88) | nothing, then a fall | 6 m/s of yours in one frame, 16 at the most |
| The sword's lunge (8; `src/push`, ours) | little | **up to 27 m/s of yours in one frame**: the hardest of all. With `steady on` at most 3 (below) |
| The slow motion at a kill | the same way as the AC | see below |
| Being staggered | **not seen**: no stagger falls into a recorded flight | |

(Boosts are told apart by the AC's speed and the log; no trace has the buttons.) So most of it is steady already, and this is why (`source body`, as shipped, [HEAD-TRANSFORM.md](HEAD-TRANSFORM.md)):

- **No bob, no dips, no crouch.** The camera sits 9.92 m over the AC's feet on its resting head, whatever its body does. The AC's own head bobs 9 cm while it walks and sinks by up
  to 2.4 m of the AC (29 cm of yours) in a boost or after a landing. None of that reaches you. With `source pose` all of it would.
- **No pitch, no roll.** The view's base is upright. The AC's own matrix never leaned either: 0.000 degrees in all 150,000 frames.
- **No shake.** What looks like one in the numbers is the clock: the game moves the AC by its evened frame time, and we look at uneven moments.

What is left are blows: a speed that changes at once.

### `steady on`: a soft seat, up and down

The eye keeps its own speed for a moment when the AC's changes at once. Falling, it hangs up to 0.6 m of the AC (7 cm of yours) over its place; at the touch-down it goes on, brakes over
all of that room down to 0.6 m under its place, and is home again in half a second, slowly, never past it. It is a critically damped spring, with an even braking where the
spring alone would pass the limit (`src/comfort/SteadyEye.h`).

| The hardest change in one frame, m/s of yours | off | on |
|---|---|---|
| a landing at 53 m/s of the AC (run95) | 4.9 | 2.3 |
| one at 80 m/s (run73) | 6.8 | 3.1 |
| the hardest, 153 m/s (run76) | 11.6 | 10.8: there is no room for more |
| a small one, under 10 m/s (the middle of 13) | 1.0 | 0.2 |

- **Over the ground nothing is changed, ever:** no lag at 229 m/s. A steady climb or fall is not touched either.
- **Only the eye.** The AC, your guns and your hands stay where they are in the world; both eyes move alike. After a landing they stand up to 7 cm higher against your eyes for a moment.
- You do not get to see your AC from inside: its own head goes down after a landing too, and the sunk eye was 0.9 m over it in the middle of the 52. In two it was under it, where the
  AC lifts its (hidden) head to the eye's own place anyway.
- A pause, a load, another place: it waits, or begins at home. `off`: the camera as before, to the bit.

### The sword's lunge

🧪 Built and self-tested (`soft_lunge_selftest`), **not flown yet**. The lunge is ours, so it need not be hidden: with `steady on` it begins and ends softly. It gathers speed evenly over the first third of the
way, goes on, and slows down over the last third, with rounded corners; [SWORD-PUSH.md](SWORD-PUSH.md#the-soft-lunge) has how.

| The lunges of run97 and others, at 72 pictures a second | The hardest change in one frame, m/s of yours | The blow lands after |
|---|---|---|
| | before, now | recorded, before, now |
| run97 swing 8: 25 m, a light swing | 14.4, 1.5 | 0.22 s, 0.24, 0.28 |
| run97 swing 9: 27 m, the kill | 20.6, 3.0 | 0.12 s, 0.19, 0.23 |
| run97 swing 11: 61 m, out of a boost and a fall | 12.7, 2.7 | 0.33 s, 0.38, 0.43 |
| run71 swing 1: 57 m, from walking | 23.4, 1.6 | 0.40 s, 0.41, 0.45 |
| from standing: 10, 25, 60, 84 m | 16.3 to 26.9, 1.2 to 2.7 | -, 0.08 0.16 0.44 0.64, 0.13 0.24 0.47 0.68 |

("Recorded" is the log's. "Before" and "now" are the present rule and the soft one in the self-test's made-up game, which gives the recorded lunges' 23 m/s to within 2.)

- **Same enemy, same range, same damage**, a swing or a stab. The limit is 195 m/s² of yours, a third of a usual quick boost's push.
- **It lets go softly too:** when the blow kills, when the enemy dies on the way, when you put the sword away. A wall stops the AC as it always did.
- **`steady off`, or `lunge hard`: the lunge as it was, to the bit.** 23,000 made-up flights with both gave the same asks.
- **The view knows before.** As a soft lunge of 8 m or more begins, the vignette begins to close (`OnLunge`), and not when the measure has seen it.

**Trying it:** `steady on` and `lunge hard` in `rubiconvr_comfort.txt`, an enemy 40 to 60 m off, a few swings; then `lunge soft` and the same. The file is read while you play. The log says for each swing
`push: swing 9: felt: 2.9 m/s of yours from one frame to the next at the most, 1.3 as it ended (SOFTLY); the game took 17 of 18 asks in time` (made-up numbers).

### A push that is coming

A quick boost cannot be made softer: it is the game. But a view that begins to close when the boost is seen is late: the AC is at full speed in the frame that shows it.
Your button is known before (`src/comfort/SteadyExpect.h`):

- **Assault boost: it winds up for 0.39 to 0.51 s** after the click (ten of them). The view closes in time: to 0.9 in the frame of the kick, 0.19 without the button (run95's
  boost, in the test).
- **Quick boost: the delay between button and push is not known.** No recording has the button. The log measures it: `comfort: a quick boost: the push came N ms after the button`.
  Whatever it is, the view gains that time, and the 80 ms the measure needs to rise.
- A press that brings nothing (no energy) closes the view for half a second, once. Keyboard players get no warning: the game reads the keys by itself.
- With `blink on` it also goes dark for a moment: at the press of a quick boost, and just before an assault boost's kick.

### The push in your hands

`rumble`: a push to the right presses into your left hand first and a moment later, less, into the right one, like the side of a seat. Ahead: both. Only while the speed changes: a steady
boost is silent. A landing is one bump. It is a hum of the hands' shared player (`sound/Hands.h`): a shot, a reload and the sword always come first. The evidence that vibration alone helps
against sickness is weak, so it is kept low: it is there for the feel of the machine. Only VR controllers: a gamepad has the game's own.

### The slow motion at a kill: its way back is no jolt

| The AC's own speed | going slow (0.1 s) | coming back (0.3 s) |
|---|---|---|
| 30 m/s | 0.5 m/s of yours in one frame | 0.2 |
| 90 m/s | 1.6 | 0.5 |
| 229 m/s | 4.1 | 1.4 |

(Worked out from the rule in `KillSlow.h`; no recorded flight has one.) At its worst the way back is a sixth of a quick boost's push. The way *in* is three times as hard as the way
back. A longer way back would gain next to nothing, so there is no word for it.

### Trying it

1. `steady on` alone. Jump and land a few times, small hops and from high up; then `steady off` and the same. Look at the ground, not at the reticle. The log says
   `comfort: steady: 1 landing(s), the hardest from 43 m/s down: the eye went on to 0.60 m under its place (7.3 cm of yours)`.
2. Watch your guns in a landing: they rise by a few centimetres against you and come back. Too much of it is the thing to report.
3. Walk, boost, assault boost in level flight: no difference at all may be seen.
4. `rumble 0.4`: quick boosts to the left and right, then ahead. The hand on the side the push comes from hums first. Fire at the same time: the shots must feel as ever.
5. Any vignette on: quick boosts and assault boosts. The view closes before the push; the log has the delays.
6. `blink on`, with a few quick boosts in a row.

## The view

What sweeps past at the edge of your view is what makes most people feel that they move. So the edges can close: with the AC's movement, or for good.
It can help; it does not help everyone. The words stand in `rubiconvr_comfort.txt`; the launcher's Comfort page writes the first four for you.

| Word | Values | What it does |
|---|---|---|
| `vignette` | `off`, `light`, `medium`, `strong` | the edges close while the AC moves you, never for your own head |
| `shape` | `round`, `sides`, `floor` | a circle; only left and right, upright; or a circle that leaves the ground in sight |
| `narrow` | 0 to 30 | degrees off either side, always, also at rest |
| `blink` | `on`, `off` | a short dark at a snap turn and at a quick boost |
| `tint` | `picture`, `grey`, `black` | what the edges close to (for tests) |
| `blinkhold`, `blinkdark` | 20 to 300 ms; 0.3 to 1 | how long the short dark stays, and how dark, times what the moment asks for (for tests) |
| `test` | 0 to 1 | holds the edges that far closed, to look at them |

**Which one?** `floor` first, above all with your own arms: hands, guns and the reload at the hip stay in sight, and people liked a restrictor better that leaves the ground free
([Wu and others 2021](https://par.nsf.gov/servlets/purl/10343217)). `round` closes the most. `sides` keeps all of the height.

### How far

Half angles, from straight ahead of your head. A Quest 3 shows 54 degrees to the outside and 40 to the nose; the game's picture ends 42 up and down.

| | Clear to | Closed from | Dark at 40 / 48 / 54 degrees to the side |
|---|---|---|---|
| light | 34 | 54 (never more than 90 %) | 8 % / 65 % / 90 % |
| medium | 30 | 48 | 48 % / 100 % / 100 % |
| strong | 20 | 35 | 100 % / 100 % / 100 % |

- **Light** only begins where both eyes see. It was 40 to 62 degrees at first, after a study with subtle restrictors which most of those who had them did not notice
  ([Fernandes and Feiner 2016, the university's own report](https://www.eurekalert.org/news-releases/825213)). In the headset on 2026-12-26 it could not be told from none, so it came closer.
- **Strong** is three quarters closed at 30 degrees, where the restrictors of [Wu and Suma Rosenberg 2022](https://doi.org/10.1145/3562939.3565611) were closed (60 degrees across, as we read it).
- **The middle 40 degrees are never touched**, with any of it.
- **It comes from outside and out of nothing**, over at least 0.16 s, and goes over at least 0.35 s; the measure (Motion) is slower still. Half the motion closes it about half way.

### Where the edge stands

Both eyes get the same angles, from straight ahead of the head and not of each eye's own lopsided picture. So the edge lies in one direction for both and floats at infinity. The eyes look at things tens
of metres off, nearly parallel, so an edge there is single. A circle in the middle of each eye's own view would stand 14 degrees apart in the two and be seen twice. The test sends the edge through both eyes' parts
of the picture: 0.02 degrees apart, which is less than a pixel.

`floor` opens by the world, not by the head: from the horizon down, wholly open 22 degrees below it, out to 26 degrees to either side and closed at 60. Look down and it is all ground, look up and none of it is; tilt
your head and it stays under you.

### The tone

Black edges look like a hole. So they close to a dim tone of the picture's own: a quarter of its brightness, half its colour, half a blue-grey, never more than half as bright as the picture (else the dark would glow
in a dark hall). 768 pixels of the middle are looked at four times a second, and the tone follows over 4 seconds: an explosion moves it by one step of 255. A pattern of less than one step keeps the ramps from
showing rings. `narrow` goes to black instead: it is always there and ends as the headset's own view ends.

### `narrow` makes it faster

Past its black nothing is upscaled or sent to the headset any more (`SetSideLimit`, upscale/StereoUpscale.h). The part that is left is as sharp as before.

| `narrow` | Clear to | Black from | Less to upscale | With `cut on` as well, fewer pixels drawn |
|---|---|---|---|---|
| 5 | 42 | 49 | 16 % | 6 % |
| 10 | 37 | 44 | 23 % | 10 % |
| 15 | 32 | 39 | 35 % | 19 % |
| 20 | 27 | 34 | 46 % | 27 % |
| 30 (on a Quest 3 as 28) | 20 | 26 | 61 % | 38 % |

FSR 4 took 3.5 ms of the card a frame for both eyes in run96, so `narrow 10` should spare about 0.8 ms and `narrow 20` about 1.6 ms. **Estimated from the pixels, not measured in play.** Only with an upscaler on.

- The picture is given up only once the dark has stood there for 0.1 s, and it is wanted back 0.3 s before the dark goes: pictures on their way are always covered.
- A change of `narrow` makes the headset's swapchains anew, and FSR's memory: a short hitch, at the change only.
- With `cut on` (docs/GPU-COST.md) neither eye would draw the far sides, and bloom and exposure, which read the whole image, would find an old picture there. So each eye draws its side out to the end in every
  other frame (`InTurns`, nstereo/EyeCut.h): nothing there is older than two frames, and every frame costs the same.

### The short dark

`comfort::Blink(strength)`, from any thread: 1 at a snap turn, at most 0.85 at a quick boost. Dark within 40 ms, held for 60, clear 100 later. Never more than two in a second, whatever is asked for. Boosts less than 0.6 s
apart do not flicker: from the second on it stays half dark, and readable, until 0.6 s after the last.

### How it is drawn

`VignetteShape.h` (where) and `VignetteStory.h` (when) are pure; `VignettePass.*` draws, `VignetteLive.*` carries the values. Drawn into both finished eyes after the world, the sword and its sparks (`render/NsReplay.cpp`), before
the upscaler. The display, the reticle and the guns' lines are layers of their own above it, so they stay as bright as they were; with the VR UI off (`rubiconvr_vr_ui.txt`) the display is in the picture and darkens with it. The window
and recordings show it too. Guns, hands and the sword darken with the edge. What must stay in sight over the dark (visor, crosses, horizon) is to be drawn after it.

Only the band that may be dark is drawn, so the clear middle is untouched to the bit. On an RX 9070 XT, both eyes together: 0.03 to 0.06 ms at the game's 2560x1440, 0.05 to 0.15 ms at 2944x3216. Off: one load a frame.

`comfort_view_selftest`; `--png <folder>` for pictures, `--gpu` for the time.

### In the log

`comfort view: vignette medium, shape floor; narrow 10: ...` at each change, and every five seconds while it is seen `comfort view: 5 s: 720 eyes drawn, closed by up to 63 %, ...`. `ONE EYE ONLY` must be 0.

### Not known yet

- How it looks through FSR's history. AMD's own advice is to put a vignette
  after the upscaler ([its guide, "Placement in the frame"](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/super-resolution-temporal/)); ours is before it, with everything else we draw. If the edge smears in a fast turn, that is the reason.
- Whether 0.85 at a boost is too dark in a fight.

## The anchors

Your inner ear says that you sit still. If something you can plainly see says the same, the flying world is easier to take for a picture outside a window. That only works for things that
stay with your **room**: they stand still when you turn your head, and no boost, no turn of the AC and no snap turn moves them. Three of the four here do that. It can help; studies
disagree on how much, and an earth-fixed horizon has the best evidence of them
([one](https://link.springer.com/article/10.1186/s41235-024-00593-3), [two](https://pmc.ncbi.nlm.nih.gov/articles/PMC11522211)).

| Words in `rubiconvr_comfort.txt` | What you see |
|---|---|
| `around cockpit` | The inside of a machine's head, in metres of your own size: two struts at 36 to 39 degrees, a low rim with a thin light in it, an arch over your eyes, rails past your shoulders. Fixed to your seat, and it comes round with the mech when that turns after your head |
| `around visor` | A helmet's soft dark rim, 40 degrees to a side, 33 up and 36 down, with a thin line of light and a small scale. Fixed to your **head**: a frame for the eye, no rest for the ear |
| `clear <0..1>` | How clearly either of them is seen at rest. In flight it comes up to all of it. From about 0.4 on the cockpit is solid metal, and its lamps come up with the flight; at 0 it is there only while the AC moves you |
| `crosses moving` or `always` | Small thin crosses, 5 m around you, about 15 degrees apart, more of them below than above |
| `horizon moving` or `always` | A fine level line at the height of your eyes, 12 m around you, a tick every 15 degrees and a longer one every 45 |

`moving`: they come up with the measure (`Motion::amount`) and go when the flight ends. `always`: at 60 % at rest, all of it in flight. Every change takes 0.3 s; nothing pops.

### What stays free

- **The middle 40 degrees of wherever you look.** Turn your head to a strut and it opens before you; crosses and the horizon do the same. What you aim at is the game's own picture, to the bit.
- Looking ahead, nothing solid stands where enemies are: from 12 degrees below your eyes to 28 above, as far as 33 degrees to either side. Of the ground ahead of you 80 % stays in sight.
- Menus, the garage, scenes and loading screens show none of it, and it goes when you pause.

### The seat

The seat is taken where your head is when the view is (a mission's start, a recentre). Lean, look round, tilt your head: it stays. If you stand up, sit down elsewhere or turn your chair round for more
than 2.5 s (over 0.42 m to a side, 0.28 m up or down, or 75 degrees), all of it goes out, the seat is taken anew, and it comes back. You never see it move.

**The cockpit faces where the mech faces.** The mech comes round after your head once you look more than 15 degrees off its front ([BODY-LOCK.md](BODY-LOCK.md)), and so does the cockpit, by the same
rule: softly, to within 3 degrees, never past your head. It follows your head itself and not the mech, so no jolt of the game's gets into it. When the stick turns the mech, it stands still under you as
before. The crosses and the horizon never follow: they stay with the room. Without the body lock the cockpit stays with the room too.

### How it is made

- **Where it is** needs nothing of the game. A picture's eye has a pose in the room, the one the headset is told with that picture; the anchors are placed from that pose alone. So a late frame or 229 m/s
  cannot shake them. Both eyes get them from their own places, at the distance they have.
- **Life size.** With the world's size as it ships, one of the game's metres is one of yours to your eyes, so a strut 0.9 m off is drawn 0.9 m off, and the AC's own hands, 1.6 m and more away, are behind
  it, as they would be. If you change the world's size, the cockpit keeps yours. The scene's depth decides what is nearer; the crosses and the horizon stand behind your guns and hands.
- **Drawn last**, after the sword, the sparks and the vignette: the frame is nearest to your eyes, and what stands still has to be seen just where the view closes.
- **The visor does not lag behind your head.** A rim that swims against the head would be one more thing that moves and that the ear knows nothing of.
- **The metal** is worked out for each pixel, by code: worn paint, screws, holes, seams. It is lit by twelve small spots of the picture itself, evened over a third of a second, so it belongs to a dark hall and to a
  bright sky, and an explosion outside does not flash in here. Edges are smooth by themselves; whatever is finer than a pixel fades out.
- Code: `src/comfort/AnchorsShape.h` (the shapes), `AnchorsFlow.h` (when and where), `AnchorsShaders.h`, `AnchorsPass.*`, `AnchorsLive.*`. `comfort_anchors_selftest`; `--png <folder>` writes pictures, `--gpu` times it.

### What it costs

On this PC's card, both eyes together [measured offline]:

| | 2560x1440, as the game draws it | 2944x3216 |
|---|---|---|
| The cockpit | 0.07 ms | 0.16 ms |
| The visor | 0.05 ms | 0.11 ms |
| The crosses, the horizon | 0.01 ms each | 0.01 ms each |
| Cockpit, crosses and horizon | 0.07 ms | 0.16 to 0.21 ms |

About 0.04 ms of the Present thread for both eyes. Off: one look at a flag.

### In the log

- `comfort: anchors: on`, then `comfort: anchors: they can be drawn: 2560x1440, ...` some tenths of a second into the first mission.
- Every 10 s while something is seen: `comfort: anchors: 10 s: 1440 eyes drawn ( cockpit crosses), ... ONE EYE ONLY 0; GPU 0.070 ms for both eyes`. `ONE EYE ONLY` must stay 0.

### Not known yet

- Nobody has worn it. Whether the struts at 0.9 m are pleasant beside a world that is far away (they are seen double while you look far off, as in a real cockpit) is the first thing to find out.
- **FSR and the struts.** Each eye's history takes a pixel's movement from the scene's depth, and the struts are not in it: in a boost they are taken for the world behind them. The upscaler
  throws such a history away where it does not fit, as it does for magazines and enemies ([EYE-TEMPORAL.md](EYE-TEMPORAL.md)), so the struts may be a little rougher in flight than at rest. If that is seen: draw
  the anchors into the headset's own picture, after the upscaler.
