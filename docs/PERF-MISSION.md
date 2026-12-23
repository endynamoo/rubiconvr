# Where a mission's frame goes

Status: 2026-12-22. The timeline is measured in run77, the first mission ever played in the mod (18:45:16 to 18:45:55, 29 to
63 frames a second, `rubiconvr.log`); the cure in "What was built" is tested offline and **not yet seen in the headset**.
Code: `src/nstereo/SlotTable.h` (pure, `tests/slot_table_selftest.cpp`), its use in `src/render/NsReplay.cpp`. Switch:
`slotmap old` in `rubiconvr_native.txt` brings the old way back, while the game runs.

Every number says whether it is measured (from a log, or a benchmark on the same PC) or estimated.

## The short answer

The right eye's chain (scan, writes, the GPU's second run, putting back) takes 14.5 ms, but it runs beside the game's work
for its next frame, not in front of it. Mission frames that had **no right eye at all** were only 2 to 3 ms shorter
(measured). What a mission frame waits for is the game recording its command lists, and there our own hooks made its
threads stand in line: every descriptor the game makes or copies went into one hash map behind one lock.

## The timeline of a mission frame

Medians of the 312 frames that `long` logged, and the means of the 45 `native: cost` lines (measured).
Times from the Present on; the frame is 20.9 ms.

| ms | The game's main thread | The queue (GPU) | Our worker | The game's recording threads |
|---|---|---|---|---|
| 0 | Present: our work begins | the left eye's last lists | | begin the next frame |
| 0 to 3.0 | prepare 1.8, copies and submits; then the real Present | left eye ends within 0.1 of the scan's start | scan 5.3 | recording |
| 3.0 to 8 | reads one fence again and again (190,000 reads a second) | **waits for the scan** (nearly every frame) | scan, then the writes 0.45 | recording |
| 8 to 13 | still reading | the right eye 5.1 | waits for the GPU | recording |
| 13 to 14.5 | still reading, until our held signals go out | right eye's copy, the held signals | puts the constants back 0.4 | recording |
| 10.6 (median end of the wait) | goes on: the game's own frame work | | | recording |
| 17.7 | the camera is written | | | |
| 18.4 | | | | the render thread's first list is submitted |
| 20.9 | the next Present | | | |

(The table's rows follow the means of a full frame, 14.5 ms; the median wait ends earlier, since some frames have no right
eye.) Who waits for whom:

- The **GPU waits for our scan**, about 5 ms, in nearly every frame.
- The **main thread waits for the GPU's end of the whole chain**, 6.9 ms a frame, and 0.7 ms for a signal we hold.
- The **right eye waits for nobody else**: scan, writes, second run and restore follow each other without gaps.
- The **next Present waits for the slower of two things**: the main thread's wait and what follows it, or the recording.

Two kinds of seconds: in about half of them only 3.4 to 6 ms follow the wait (the chain is close to being the limit), in
the others 10 to 20 ms (the game's CPU side is).

### What it depends on

| Compared | Frame time | |
|---|---|---|
| 38 mission frames without a right eye, against their neighbours | 20.1 against 22.9 ms | the median difference is 2.2 ms, the mean 0.6: all the chain costs |
| The same in the AC test (run73, run76; 202 frames) | 0.0 and 0.2 ms | |
| Frame length against the end of the wait, inside each second | r = 0.01 | shortening the wait alone does little |
| Mission seconds with 7,000 to 9,000 descriptor tables bound a frame | 17.2 ms | |
| 9,000 to 12,000 | 22.7 ms | |
| Over 12,000 | 27.4 ms | about 2 ms for each 1,000 tables; the AC test has 1,500 to 3,500 and takes 8.4 to 9.6 |

| Run78, 56 mission seconds: frame time against the tables bound | r = 0.91 | 6.3 ms and 1.5 ms for each 1,000 tables |

The last rows do not prove the cause: a scene with more tables is more work for the game itself too.

## The cause we can remove

`CreateConstantBufferView` and `CopyDescriptors*` are hooked, since at the Present the replay must know which constant
buffers a table names (NATIVE-STEREO-RESEARCH.md 8u). Each call took one exclusive lock and, for every descriptor, one or
two look-ups in a hash map of up to a million entries; a constant buffer took two more locks. The game does this on all its
recording threads at once, and the Present thread held the same lock while it looked the frame's tables up.

A benchmark plays that alone (`slot_table_selftest.exe 8 10000 8 2`: 8 threads record 10,000 tables of 8 descriptors, 2 of
them made and 6 copied, with 0.5 microseconds of the game's own work a table). Measured on the owner's PC, a frame's
recording in ms:

| Descriptors a table (made + copied) | Without us | The map | The new table |
|---|---|---|---|
| 4 (1 + 3) | 0.64 | 5.9 (5.8 to 7.0) | 0.80 |
| 8 (2 + 6) | 0.64 | 9.6 (8.6 to 13.9) | 0.86 |
| 16 (3 + 13) | 0.64 | 17.1 (14.5 to 23.3) | 0.91 |
| 8, but 2,500 tables (the AC test) | 0.16 | 3.3 (2.7 to 4.6) | 0.26 |

(Medians of five runs, the map's range beside it. One thread alone with 10,000 tables of 8: 5.0 without us, 7.7 with the map,
5.4 with the table. So most of the cost is the threads getting in each other's way.)

The benchmark is the worst case: its threads do little else, the game's do more between two calls and meet less often. How
many descriptors the game's tables have was in no log either. So what the mission gains is an **estimate with a wide
range, 1 to 9 ms** of a 25 ms frame. The new log line measures it.

## What was built

- **A table for each heap** instead of the map: a plain array, one entry a descriptor, found by the handle's distance from
  the heap's start. No lock on the recording threads. Direct3D itself forbids two threads to write one descriptor at the
  same time, or one that a submitted list still reads, so nothing more is needed. Every heap of buffers and textures is
  known now, not only those the shaders see: the game makes its descriptors in the others and copies them.
- **The frame's constant buffers** are collected in lanes, one for each thread, and joined at the Present.
- **The discovery** (every 2 s, its own thread) walks the tables instead of a list every creation had to enter.
- **A heap made before our hooks** (never seen so far) still goes through a small locked map; the log counts its slots.
- The answers are the map's: 180,000 random steps over four heaps give the same constant buffers, sizes and ages.

`slotmap old` in `rubiconvr_native.txt` switches back and forth while the game runs. The log, each second:

    native: per second: descriptors (slotmap new): 21000 constant buffers made and 60000 descriptors copied a frame, in
    30000 calls; noting them took 0.60 ms a frame, all recording threads together; 40 heaps, 0 slots in no heap we saw made

(The numbers there are made up.) How to read a run:

1. Same place in a mission, `slotmap old` for 20 s, then without it: frames a second in the `pace:` line, and `noting them
   took`. The old way's figure divided by the threads that record (about 8) is what each of them lost.
2. `prepare` in `native: cost` should fall too: the tables are looked up in arrays, and no recording thread has the lock.
3. `slots in no heap we saw made` should be 0. If it is not, those descriptors still go the slow way.
4. If the frames are no faster although `noting them` fell: the game's own recording is the limit, and the next cost of
   ours on those threads is the mirrors (4.0 to 6.5 ms over all threads, measured).

## When the scan takes 1.5 ms

The scan is now shared by four threads (feat/int-all; 3.8 ms on average in run78, with more to read). At 1.5 ms the chain is 1.8 (prepare) + 1.2 (submits) + 1.5 + 0.45 +
5.1 + 0.4, about 10.5 ms with run77's writes (estimate). The next limit **inside the chain** is then the GPU's second run (5.1), then prepare.
The **frame** gains only where the chain was the limit: 2 to 3 ms in about half of the seconds, nothing in the others
(estimate, from the frames without a right eye). To reach 8.3 ms a frame the recording side has to get shorter first.

## The budget for 72 frames a second

The target is 13.9 ms, the slow seconds counted. Run78 (feat/int-all with the scan on four threads and the raised caps, so
nearly every frame has its right eye) has 17 mission seconds of 25 ms or more; they are the base here. Two paths run side by
side, and **both** have to fit: 12 ms off one of them alone changes little.

**Path 1, the chain and what the game does after it.** The main thread waits for the chain's end, then writes the camera,
submits and presents. That tail took 3.5 ms at its fastest tenth, 5.9 at the fastest quarter (measured). At 4.9 ms for the
tail, the chain has 9.0:

| Part | Now, ms (measured) | Budget (a target) | Whose |
|---|---|---|---|
| Prepare | 2.4 | 0.8 | the descriptor map (its look-ups; no lock to wait for), then RECORD |
| The other submits and copies on the Present thread | 1.3 | 0.7 | PIPE |
| The scan | 4.7 | 1.5 | the main session: the match is still one thread |
| The writes | 1.8 | 0.5 | PIPE and STALL |
| Putting them back | 1.75 | 0.5 | PIPE and STALL |
| The right eye on the GPU | 4.9 | 4.5 | GPU |
| Our thread's wake-ups between them | 0.5 | 0.5 | |
| **The chain** | **17.3** | **9.0** | |

**Path 2, the game recording its frame, with our hooks in it.** It has the whole 13.9 ms:

| Part | Now, ms | Budget (a target) | Whose |
|---|---|---|---|
| Our descriptor map | unknown in the game; 1 to 9 (estimate) | 0.3 | this change |
| The mirrors | 5.5 over all recording threads (measured); 1 to 3 of the frame (estimate, by how evenly the threads share it) | 1.0 | RECORD |
| The game itself, with the driver | what is left of 26.3 | 12.6 | the game's settings (GPU) |

The second path decides, and its largest number is not known: **no run shows what this mission costs the game without our
hooks.** At 11,000 tables a frame, 13.9 ms allows 0.7 ms for each 1,000 tables, against 1.5 now. The map is 0.5 to 1.6 ms for
each 1,000 in the benchmark, so it may be enough alone or it may be a third of the way. One minute of the same mission
without `rubiconvr_native.txt` at the start of the game (then nothing of native stereo is hooked) would give the floor. If
that is over about 12.6 ms, 72 in the slow seconds needs less work for the game (its settings), not only a cheaper mod.

Also unknown: the left eye's time on the GPU. The left eye, the wait for the scan, the writes, the right eye and putting back
follow each other on one queue. With the budget above the last four take 7.5 ms with their wake-ups, so the left eye has
about 6.

### Reading it off a run

`tools/mission_budget.py` prints the budget beside what a run's log says:

    python -I tools/mission_budget.py D:/RubiconVR-recordings/run79/rubiconvr.log                 its mission
    python -I tools/mission_budget.py run78/rubiconvr.log run79/rubiconvr.log                     two runs
    python -I tools/mission_budget.py run79/rubiconvr.log --slotmap                               `slotmap old` against new
    python -I tools/mission_budget.py run79/rubiconvr.log 19:20:00 19:20:30 19:21:00 19:21:30     two stretches

"now" is the slowest third of the seconds. Two stretches are also compared by the seconds that draw about as much, with how sure
that is. Run77 against run78 (measured): the chain got 2.8 ms longer, since the right eye was then patched in every frame, and
a frame at the same number of tables took 0.1 ms less (+-0.5). Once more: the chain is not what the frame waits for.

The `frames:` line counts every frame of the game, each second with `log` in `rubiconvr_pace.txt`, else every 5 s: median, the
slowest tenth, the worst, how many were over 13.9 ms, all without our hold too (a fast game waits there for the headset). It is
written with native stereo hooked or not and says which, so **the game without our hooks** is a start without
`rubiconvr_native.txt`, the same mission, and `mission_budget.py <that log> <from> <to> <the other log>`. It is not written with
`rubiconvr_flat.txt`: nothing of the VR side runs then.

## The other candidates

| Candidate | What it would save | Judgement |
|---|---|---|
| Shorter hold of the signals | The main thread waits 0.7 ms a frame for one we hold (measured), 14 to 76 ms when it is caught, 1 to 8 times a second | See below: the hold cannot go while the replay reads the game's memory. Fewer long waits will show whether they came from the slow recording |
| The scan as each list is submitted | Up to the whole scan, 1.5 ms once it is fast (estimate) | After the next run. A list's constants need not be complete when it is submitted, only when the GPU gets there: a frame scanned too early would have places missing in the right eye. Needs a second look at the Present, which costs what it saves while the scan is short |
| The right eye's lists in parts | Lets the GPU start before the scan ends: at most the scan's time (estimate) | Same limit; each part needs its own wake-up of our thread (about 0.1 ms each) |
| Two frames in flight | Nothing yet | There are already four sets of lists and three jobs; it is the game that waits for its own frame's fence |
| The right eye's own copy of the constants | The writes, putting them back and two wake-ups: 0.9 to 1.5 ms of the chain in run77, about 4 in the slow seconds of run78 (estimate, from the measured parts) | After the alpha, below |

### Why the signals are held, and what a copy of the constants would not change

In 1 to 8 frames a second the game's main thread reads its page allocator's fence for work of the **same** frame, before it
presents. All of the frame's signals (about 42) are ours to give at that moment, and the frame has not ended, so there is no
right eye to wait for: the watch lets them go, and that frame has no right eye.

Giving the right eye its own constants does not make the hold unnecessary. The second run also reads the game's other
upload memory (bones, moving vertices, instance data, all in the same recycled pages), its descriptors and its command
allocators. Each of those is given back to the game by the same signals. All of it would have to be copied, not only the
constants.

What the copy itself would take: a twin of the game's shader-visible heap (1,000,000 descriptors) kept equal by five hooks on
the recording threads, the very place where the time goes now; every table handle of the mirrors shifted into it; a buffer
of ours for the patched constants, and new descriptors for them before the right eye runs. A mistake there is a GPU fault,
which ends the game. The writes themselves can get most of that cheaper first (the budget: 3.5 to 1.0 ms), without that
risk. It does not belong before the alpha.
