# Comfort

🧪 Built on 2026-12-26, tested offline, **not tried in the headset yet**. All of it is off until you ask for it.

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
| light | 40 | 62 (never more than 85 %) | 0 / 10 % / 45 % |
| medium | 30 | 48 | 48 % / 100 % / 100 % |
| strong | 20 | 35 | 100 % / 100 % / 100 % |

- **Light** leaves all that both eyes see as it was. In a study with subtle restrictors most of those who had them did not notice
  ([Fernandes and Feiner 2016, the university's own report](https://www.eurekalert.org/news-releases/825213)).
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
