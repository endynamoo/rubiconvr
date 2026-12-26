# Comfort

For pilots who get sick in VR. Everything here is off until you ask for it, on the launcher's Comfort page or in `rubiconvr_comfort.txt` beside the game's exe (read again
four times a second). It can help; it does not help everybody.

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
| The sword's lunge (8; `src/push`, ours) | little | **up to 27 m/s of yours in one frame**: the hardest of all |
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
