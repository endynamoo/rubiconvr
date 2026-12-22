# Native stereo: our own part of the frame made short

**State (2026-12-22): built, `ns_apply_selftest` passes, not tested in the headset.** The times below are run61's log or
arithmetic on it, and say which.

**Run76 (a fight in the arena):** the writes and the undoing take 0.62 + 0.61 ms a frame, 760 places, against 0.28 for both when it is quiet.
The worker's own steps fill 8 to 9.6 ms of each frame's 9.7 there: the seconds with the fullest worker are the slowest (4.5 ms: 114 fps; 9.4 ms: 99),
so this ms is on the way. The self-test in write-combined memory: 410 places 272 us both ways one by one, 89 us eight at a time.

## Why

Run61 (120 Hz, the AC test): standing still the game makes 120 frames a second, boosting 105 to 118. At 115 a frame
is 0.36 ms too long, at 110 it is 0.76 ms. The next frame's left eye cannot start on the GPU before the right eye is
drawn and its constants are put back, so everything of ours between the Present and that moment is in the frame:

    the left eye's last lists | our writes | the right eye's lists | our undoing | the next left eye
                              ^ the GPU waits for our thread       ^ and here

From `native: cost:` at 11:37:50 (115 frames a second), a frame:

| Part | Time | On the GPU's path |
|---|---|---|
| gathering what the lists bind (`prepare`) | 0.37 ms | when the left eye is done before the scan is |
| the scan (`read` 0.34 + `match` 1.62) | 1.96 ms | the same |
| the guard's verdict, our thread waking, the rest | about 0.4 ms | the same |
| the writes (`patch`) | 0.33 ms | always |
| the right eye's lists | 3.07 ms | the GPU's work |
| the undoing (`restore`) | 0.34 ms | always |

## 1. The writes and their undoing: `fastpatch`

410 places a frame at 0.8 us each, twice. A place is only written while it still holds the bytes the plan was made
from, so each write starts with a read, and upload memory is write-combined: an ordinary load goes to memory by
itself, and the next one waits for it.

`src/nstereo/PatchApply.h` takes eight places at a time: their rows are read with streaming loads, which run side by
side, then each place is compared and written. The rule is unchanged: a value the game has changed since is never
written over, before or after the right eye. `writes skipped` and `overwritten` in the cost line count as before.

Knowing what we wrote is not enough to leave the read out: the game may have written the place since, and only a look
tells.

- **What it should save:** 0.5 to 0.6 ms of the 0.67. The scan's own streaming read of the same memory takes 20 ns a
  64-byte line (1,054,035 bytes in 0.34 ms); 410 places are about 550 lines, so about 11 us to read, and about as
  much again to write. (Arithmetic, not a measurement.)
- **The offline test:** `ns_apply_selftest` compares both ways place by place (also with the game writing meanwhile,
  a page freed, and one write over another), then prints what both cost in write-combined memory with run61's 410
  places.
- **To compare in the game:** `fastpatch off` in `rubiconvr_native.txt`; `patch` and `restore` in `native: cost:`.
