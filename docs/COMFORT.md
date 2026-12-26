# Comfort

🧪 Built on 2026-12-26, tested offline, **not tried in the headset yet**. All of it is off until you ask for it.

## The anchors

Your inner ear says that you sit still. If something you can plainly see says the same, the flying world is easier to take for a picture outside a window. That only works for things that
stay with your **room**: they stand still when you turn your head, and no boost, no turn of the AC and no snap turn moves them. Three of the four here do that. It can help; studies
disagree on how much, and an earth-fixed horizon has the best evidence of them
([one](https://link.springer.com/article/10.1186/s41235-024-00593-3), [two](https://pmc.ncbi.nlm.nih.gov/articles/PMC11522211)).

| Words in `rubiconvr_comfort.txt` | What you see |
|---|---|
| `around cockpit` | The inside of a machine's head, in metres of your own size: two struts at 36 to 39 degrees, a low rim with a thin light in it, an arch over your eyes, rails past your shoulders. Fixed to your seat |
| `around visor` | A helmet's soft dark rim at the outermost of the view, with a faint line and a small scale. Fixed to your **head**: a frame for the eye, no rest for the ear |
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
