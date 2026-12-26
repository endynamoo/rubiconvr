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
| Vignette | off | light, the floor stays in sight | strong, round |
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
| `turnspeed` | 0.2 to 2, times the stick's own | 1 | Speed |
| `steady` | `on`, `off` | `off` | Steady |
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
