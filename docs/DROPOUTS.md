# Dropouts: the eyes going away when frames get slow

2026-12-22. One piece of the flicker: native stereo switched itself off in slow play, the headset fell back to the flat
screen (or to one eye twice), and came back. **Untested in the headset.**

## 1. What the runs show

The in-play test: the AC eyes' gate on, and about 42 held signals a frame (the pause menu has about 34).

| Run | In play | What it was |
| --- | --- | --- |
| 53 | 10:27:08.7-11.6, 10:27:12.2-13.4, 10:28:33.2-37.0, 10:28:46.7-52.5, 10:29:34.5-44.8: about 24 s on the flat screen, at 4 to 60 fps | every frame skipped as "loading (slow frames)" |
| 60 | 11:26:37.9-39.7: 1.75 s flat, 120 frames skipped | a 184 ms frame. In nearly every second from 11:26:29 the longest frame was 100.4 to 107 ms: our own 100 ms limit on a held signal |
| 38-43 | "PATCHING PAUSED", 3 to 15 times each: 30 s of one eye twice | three frames over 50 ms within 2 s (`nopause` turns it off) |
| 58, 61 | none: every frame had its right eye (61: 45 s of play at 101-120 fps, no signal late) | - |

**Run61's slow stretch (11:38:56 to 11:39:29) was not play.** The pause menu was open from 11:38:14 to the end of the run
(`native: the game draws no scene now (27 lists a frame against 51: the pause menu?)`; the recording shows the menu; the
AC does not move). The flat screen belongs there while the HUD is in the picture. What was slow there was mostly the
whole machine: the busiest fence was read about 1.5 times a signal, against about 100 times in play, so nothing was
spinning on a held one. So the flicker seen in run61's play was not a dropout.

## 2. The three causes

1. **Any slow frame was a load.** `FrameSafety`: over 150 ms (with `eyes`), then 120 frames without the right eye. At
   20 fps that is 6 s; the headset drops to the flat screen after 300 ms without a new pair. The rule was made for run13
   (`NATIVE-STEREO-RESEARCH.md` 8i: a load gave memory back under a replay, and the GPU hung).
2. **We made some of the slow frames.** The game sometimes waits on the CPU for a signal of the same frame, which we hold
   until the Present. `StallWatch` (after run60) was to end that in a few ms, but: it counted any reading as a wait, also
   while the GPU was simply behind; what the 100 ms limit let go was learned as "good frames" (run61: 86 and 134 ms), so
   its own limit stood at 25 ms; and only the worker could let go, which sleeps while it waits for the right eye.
3. **The patch pause** looked at the game's frame time, not at the right eye's.

## 3. What is done now

**The load rule** (`src/nstereo/LoadWatch.h`, the Present thread). The sign of a load is not slowness:

- Our camera is not in the frame: nothing is replayed (there is no right eye to draw). The loads of runs 53,
  58, 60 and 61 were like that. After 30 such frames the game's signals are not held at all, so a load or a menu cannot
  wait for us.
- In play (the AC eyes' gate on, or on within 2 s) a frame is a load only if it is slow (150 ms) and also sent 100 or more
  lists to the copy queues (4051 until play begins; at most 76 in a whole second of play), or fewer than half of the usual
  lists; or if it took over a second. The right eye is back after 3 normal frames.
- Without the gate (the camera at another anchor) the old rule stays: nothing says there that it is play.
- An unsafe frame (a signal the game could see before the replay) is still never replayed. That is what protects the
  memory in play; the slow-frame rule was a second guess on top of it.

**The wait for a held signal** (`src/nstereo/StallWatch.h`). The exact sign: a fence is read again and again, nothing is
submitted, and the fence has reached every value we let through. Then only a value we hold can be what it reads for.

- Let go after 3 ms, or 1 ms over the longest such reading of the good frames (60 at most), by the reading thread itself;
  the worker only when that thread is inside a submit or the Present. No lock of ours is held (`SignalHold.h`, run60's hang).
- The game may also read a fence only to look (the busiest one is read about 100 times a signal). The reads alone cannot
  tell, so the next release comes later on purpose (1.5 times and 2 ms, 8 ms at most). The game's pause grew with it: it
  waits for us, and is let go at the limit from then on; one in nine asks again. The pause ended as before: that long is
  normal here, and the limit goes over it. So a wrong guess costs one or two right eyes. A wait that grew with ours is
  never learned as normal.
- A wait we cannot see: nothing submitted for twice as long as good frames are quiet, plus 5 ms (30 to 100 ms). This is the
  rare case: the events the game asks for (`SetEventOnCompletion`) come at the rate of the other queues' signals in runs 53,
  58, 59, 60 and 61, and those are not held.
- The same fences are used on several queues while uploads run (run61, 11:37:30: 12 signals a second on the present queue,
  20 on another). A signal from another queue now sends what we hold of that fence first. Before, ours came after it and
  set the fence back to the older value, and the game could wait for work long done. Not seen in a log, found by reading.
- A signal may be held for more than 100 ms while the game goes on submitting (250 at most): a slow frame that waits for
  nothing keeps its right eye.

**The headset** (`src/xr/PairHold.h`). Without a new pair the last good pair stays, with the poses it was drawn from:

- In play, for **2 s**: that is the oldest pair shown. Then the flat screen, with the reason in the log.
- In a menu or a load, 300 ms as before. In play means the game's newest frame has our camera, or had it within a second.
- Back after three new pairs that come within 250 ms of each other, so it cannot blink.

**The patch pause** (`PatchPause` in `LoadWatch.h`): three right eyes in 2 s that took the GPU over 100 ms each, then 5 s.
`nopause` still turns it off.

## 4. The words (`rubiconvr_native.txt`, read live)

| Word | |
| --- | --- |
| `loadrule new` / `old` | the load rule and the patch pause above, or as before |
| `stallwatch on` / `off` | the wait for a held signal; off: the 100 ms limit alone, as in run60 |
| `pairhold 2000` / `off` | ms the last pair stays in play (300 to 10000); off: 300 ms, and back at the first new pair |

## 5. The log

Each second:

- `xr stereo: pairs: N headset frames: A with a new pair, B kept the last one (the oldest M ms), C on the flat screen: why`
- `native: per second: ... skipped: ...`: the game's frames without a right eye, by reason (`loading`, `a signal the game
  could see before the replay`, `without our camera (a menu, a load)`), and `as the game waited for one N times, N of
  them for nothing`, with both limits.

When it happens: `native: a load (...)`, `native: the game waits for a held signal (...)`, `xr stereo: no new eye images for
N ms (why)`.

## 6. Tests

`dropout_selftest` plays the runs' timing through the old and the new rules: 120 fps, 20 to 50 fps for 30 s, 200 ms spikes,
run60's dropout, a load (**written without a build: a game was running; not compiled and not run yet**); then a 20 fps game that never waits, waits once a second, or waits in every frame, without the mod,
with the 100 ms limit and with `StallWatch`. `stall_watch_selftest` has the single cases. `signal_hold_selftest` is unchanged.

## 7. Not known yet

- Whether the game waits like this in every frame of a heavy scene. Then no frame there has a right eye (it is unsafe), the
  pair gets 2 s old and the flat screen comes after all. The log would say so: many `a signal the game could see before the
  replay` and as many `waited for one`. The answer then is not here but in what the game waits for.
- The load signs come from runs with `anchor ac`. The 4051 copy lists of a load are a sum from the game's start until the
  log's first second with the eyes, not measured frame by frame; `native: a load (...)` logs the frame's own number.
- What the right eye needs when a mission streams in more than 100 copy lists in one slow frame: three frames are lost.
