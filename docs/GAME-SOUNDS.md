# The game's own sounds in a reload

The manual reload should be heard with the game's own sounds, played by the game (the owner, 2026-12-22: "let's just reuse what
the game already has instead of making new sounds"). This page has what is known so far. **[static]**: read in the exe's plain code or its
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

## What the recordings say

Runs 67 to 71, lined up on the moment the magazine ran empty (rifle 10020100). [audio]

- In all of them there are tones at about +0.05 and +0.37 s.
- The six automatic reloads of runs 67 to 70 have a textured stretch from about +1.0 to +1.5 s, probably the reload's own clunks. [guess]
- Run 71's held reloads have a burst that none of the six has. It could be timed in 7 of the 9 and comes 0.32 to 0.35 s after the game's own
  reload began (a spread of 26 ms; from the last round it is 80 ms), and no event of our synthesized set is in the log there. So it is most
  likely the game's, on the reload's own clock. [guess] Two things speak for care: our set was on in every one of these runs, and why the
  automatic reloads do not have it is not explained (their logs do not say when the game's reload began).
- At least one held reload (16:22:51.9) is quiet where the automatic ones have their stretch, so the hold may keep the later clunks from
  coming. [guess]
- Whether the game has a click of its own for a trigger on nothing: not looked at yet.

Run 72 has a part without our set and without the hold, which tells the game's sounds from ours.
