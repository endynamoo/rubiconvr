# Comfort

For pilots who get sick in VR. Everything here is off until you ask for it, on the launcher's Comfort page or in `rubiconvr_comfort.txt` beside the game's exe (read again
four times a second). It can help; it does not help everybody.

## Turning

Turning with the stick is the worst motion of all for most people: the whole world goes round, and your body feels nothing. In a review of 88 papers snap turns were among the
aids with the best evidence, after a view that narrows while it moves ([Ang and Quarles 2023](https://www.frontiersin.org/journals/virtual-reality/articles/10.3389/frvir.2023.1027552)).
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
