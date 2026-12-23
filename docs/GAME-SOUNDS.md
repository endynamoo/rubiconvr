# The game's own sounds in a reload

The manual reload should be heard with the game's own sounds, played by the game (the owner, 2026-12-22: "let's just reuse what
the game already has instead of making new sounds"). Beside them the mod plays the recorded set the owner then chose, at the moment of each movement
(docs/RELOAD.md "The recorded sounds"); whether a part's own clunk and the game's closing sounds after it are too much together is to be heard
in the headset. This page has what is known so far. **[static]**: read in the exe's plain code or its
export table. **[live]**: seen in the running game. **[audio]**: from a recording of the game's audio. **[guess]**: neither.

Nothing of the game's is in this repository: no sound, no bank, no piece of a recording.

## The engine

- The game's sounds are played by Audiokinetic Wwise, linked into `armoredcore6.exe`; its public `AK::` functions are among the exe's
  exports, by name. [static, 1.9.0.0]
- Every sound that is started gets the next number of one counter, `g_PlayingID` (exported by name too). The number is taken
  *before* the sound is written into the table of what plays, so a reader may have to look twice. [static]
- That table has, for each sound that plays: the event's number, the object it was started on, its own number. A second table has the
  objects and their places, a third the events that are in memory. [static]

The four addresses are in the bridge's registry (`SoundCounter`, `SoundPlaying`, `SoundObjects`, `SoundEvents`), each with a signature;
the layouts are in `src/bridge/SoundObjects.h`. The counter has a kind of its own there, `AddrKind::Counter`: the code never loads
it, it only counts it up (`lock xadd`), so neither the load nor the lea the other signatures are made of exists for it.

How it was read: from the plain code section. A first version of the reading script followed the exported query functions' jumps a few
instructions into the exe's second code section, which this project does not read; it was then bounded, and nothing here comes from there.

## The watch

`src/reload/SoundWatch.h` (pure), `src/reload/GameSounds.cpp` (live). It writes down which sounds the game starts around a reload and around a
trigger pulled on nothing. It only reads, through the bridge's guarded reads, on one thread of ours, about 500 looks a second, and only in play
and only when asked. It calls, hooks and writes nothing of the game's, and takes none of its locks: a table caught in the middle of a change gives
a sound too few, which is counted and said.

`rubiconvr_reload.txt`, re-read live:

| word | |
|---|---|
| `sounds watch` | the lines below, in the log |
| `sounds watch all` | and every sound of the game in `rubiconvr_sounds.csv` next to the game (at most 48 MB) |
| `sounds off` | nothing: the default |

Lines, each beginning with `sounds: `:

- `the game's sound engine is read: N sounds started so far`: it works. `... is NOT read`, or `the bridge cannot read ...`: it does not.
- `R arm 10020100: the game's reload: N sound(s) in ... s`, then one line for each with its time from the last round, the event, the object, how far
  that is from the AC, the reload's own count then, and how long it lasted.
- `ALWAYS in the game's reload, 3 so far`: from the second reload of a weapon on, the events that come every time. A line with `NOT STEADY` or many
  `elsewhere` is most likely another sound of the fight.
- `the trigger on nothing`: the same for a pull on an empty weapon. With `withhold on` the game never sees that pull, and the line says so.

**Not yet run in the game.** The tables' layouts are [static] only.

## How the reload gets them

By the game's own reload, which runs anyway while we hold it. Nothing of the game's is called.

- The first sounds: heard today, held or not (below).
- The later sounds: they seem to come with the reload's count, and `time now` (ready at once) leaps over the place where they are. `time game` lets
  all of what is left run after the magazine is seated, `time N` only the last N seconds (0.05 to 0.8). `time plan`, the default, takes N from the
  weapon's plan: from 0.25 s before the first of it closes. The gun still stays empty until the hand has loaded
  it; it is then ready N seconds later instead of at once.
- For the rifle 10020100 the later sounds begin about 0.25 s before the count's end, so `time 0.35` should begin just ahead of them. [guess]: from one
  free reload, and whether a count that leaps to there still sets them off is not known. Other weapons will have other times: the watch shows them.
- A trigger on nothing: if the game has a click for it, `withhold off` is enough to hear it. If it has none, none can be had from the game.
- Asking the sound engine to play an event (a call into the exe) is **not built**: it is only needed if the above does not do.

| `rubiconvr_reload.txt` | |
|---|---|
| `sound on`, `sound 0..1` | the default: the mod's recorded sounds beside the game's own (RELOAD.md "The recorded sounds") |
| `sound off`, `sound game` | the game's alone: they are not ours to switch off. The vibrations stay |
| `sound_part off` | only the closing of a part is left to the game's sounds |
| `sound made` | the set the mod computes, at 0.6 |
| `time plan` | the default: see above. A weapon without a plan is ready at once |
| `time 0.35`, `time now`, `time game` | whatever a plan says |

Which sounds then fall on which movement: the first ones (the cover opening) come by themselves about 0.3 s after the last round; pushing the magazine in
has none of the game's while a part is still open; the closing ones, the magazine's and the cover's together, come with **the last thing the hand
does**: the press that shuts the last part, or the magazine itself on a weapon without such parts.

## What the recordings say

Rifle 10020100, times from the moment the game's reload begins (its count starts; it is 1.50 s long). Run 72 is the measure: our synthesized
set was off in all of it, so what is heard is the game. It has one reload that was held and then let go, and one that ran free. [audio]

| | the free reload | the held one |
|---|---|---|
| the first sound (where the top cover opens) | +0.31 s | +0.31 s: **heard while we hold** |
| the later ones | from about +1.25 s, to +1.7 | not at +1.25; they begin at about +4.25 s, 0.4 s after it was let go with its count at 0.76 |

- So the game's reload has at least these two groups of sounds, and the first is the burst run 71's held reloads have too (0.32 to 0.35 s, seven of
  them).
- The later group seems to wait for the reload's count: let go at 0.76, it comes when the count is near 1.2, as in the free one. That is what
  letting the game's own reload make the sounds needs. **One reload only**, and there is other noise around it: to be seen again with the watch.
- **The weapon's animation follows the count too.** [live, `rubiconvr_reload_parts.csv`, the same two reloads] By the count, in both: bone 6 moves at
  0.30 to 0.37 and 0.43 to 0.54, bone 5 at 0.53 to 0.57; then all of them stand still until 1.35 (held) and 1.40 (free), and move to the end. While we
  held the count at about 0.75 for some 3.1 s, nothing moved. The first sound is where bone 6 first moves; the later ones begin about 0.15 s before the bones do.
- Which part is which (WATCH's reading of the same file and of run 68's picture): bones 3 and 4 are the magazine, down at 0.00 to 0.10 and up again at 1.36 to
  1.44 (held) or 1.44 to 1.50 (free); bone 6 is the top cover, up from 0.30, down from about 1.46; bone 5 is the bolt. So the first sound belongs to the
  cover's place in the reload. Whether the magazine's own drop makes one, under the last shots, is not known.
- **One stop is all this rifle has room for.** The new magazine goes up and the cover comes down with no gap between them, less than 0.15 s before the
  count's end. A second stop there (the magazine in, waiting for the cover) would leave our thread under 0.1 s: one stall, and the gun
  loads itself. So the later sounds come together, when the hand has done the last thing the weapon asks for. Other weapons may have room.
- Parts shut by hand stay shut while those last seconds run: the hands keep them until the rounds are there, at most 1 s (`kSettle`). [code] That is why
  no more than 0.8 s may run. `time game` can run a full second with a long reload, and its parts may then spring open for a moment.
- So this rifle's reload has a still stretch, from 0.57 to about 1.2, with neither movement nor (as far as heard) a sound of its own. The count may wait
  there, and a leap inside it should skip nothing. [guess]
- Loading by jumping the count to its end may therefore skip the later group. [guess]
- The tones about 0.05 and 0.37 s after the last round in the older runs are not in run 72: they are most likely our own set's. [guess]
- Whether the game has a click of its own for a trigger on nothing is **not known**: in run 72 the one pull was withheld from the game.

An earlier version of this page compared run 71 with "automatic reloads" of runs 67 to 70. That was wrong: those runs had `sim` on, whose magazines are
made up, so their last round was not the game's.
