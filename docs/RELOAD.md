# Manual reloads

The owner, 2026-12-22: "grab a magazine with the thumbrest of either hand even if it's occupied to reload, it should
be magnetic like our animations we did for genko on the bow and finishers", and "Magazines can still auto kick out
but you have to manually reload them." The parts and what they hand each other: `src/reload/ReloadTypes.h`.

## The game side

Status: built 2026-12-22, **nothing of it has run in the game yet** (🧪). Code: `src/reload/WeaponAmmo.cpp` (the
thread, the log), `AmmoConfig.h` (the words), `AmmoHold.h` (the hold), `AmmoProbe.h` (the probe's lines),
`src/bridge/AmmoObjects.h` (the game's weapon slots). Self-test: `weapon_ammo_selftest`, which plays the hold against
the game's own reload, rewritten from the exe, on a fake memory.

Everything marked **[static]** was read from armoredcore6.exe 1.9.0.0 on disk; the game not run, nothing in the exe
hooked or changed. `+X` in the text is an RVA. The game's memory is reached through the bridge only (GAME-BRIDGE.md).

### What the game keeps [static]

`[PlayerIns +0x320]` module table, `[+0x138]` CSChrWeaponModule (vtable `+0x3829510`, its character at `+0x08`), slot n
at `+0x10 + n * 0x480`: 0 left arm, 1 right arm, 2 and 3 the shoulders. A slot has one or two units (a weapon's
modes) at `+0x40`, 0x110 bytes each; how many at `+0x260`, the current one at `+0x264`.

| In the unit | What |
|---|---|
| `+0x14`, `+0x18` | the weapon's id; its parameter row (shared by everyone who carries it: **never written**) |
| `+0x58` | rounds in the magazine (-1: without end) |
| `+0x5C` | the reserve (-1: without end) |
| `+0x60` | rounds put aside by a reload that began before the magazine was empty |
| `+0xA0` | 0: a magazine; 1: comes back by itself; -1: not updated yet |
| `+0xA4`, `+0xA8`, `+0xB0`, `+0xB4` | a reload runs (byte); its seconds; the seconds so far; the share |
| `+0xB8`, `+0xB9` | an animation asks for no reload in the next frame; in this one |
| `+0xD0`, `+0xD8` | heat (0 to 1000); overheated |

| In the row | What |
|---|---|
| `+0x244` | the magazine's size (0 or less: no magazine) |
| `+0x39C` | the reload, seconds |
| `+0x58C` | cooling a second: over 0, a weapon that heats |

**The reload** (`+0x907DB0` each frame, `+0x908940`). None running: it begins when the magazine is at 0, the reserve is
not, and no animation forbids it (`+0x90AEC0`). Running: the seconds are worked out again and the count goes up; past
them the game loads `size - aside - rounds` from the reserve, adds what was aside, and ends the reload.

**The game's own reload of a part-used magazine** (`+0x9059D0`) is two writes: the rounds go aside, the magazine is 0. The
rule above does the rest. It is called from a handler table (`+0x7CBA50`), I think by the reload animation's
event: that part is a guess.

**What a weapon takes** (`Ammo::feed`): a size over 0 and kind 0 is Magazine, or Single when the size is 1; kind 1 is Heat
(it comes back by itself); no size and a cooling is Heat; no size and rounds of -1 is Melee; else None. Only Magazine
and Single are ever held.

### What the hold does

Only with `hold on`, only in the two arm slots, and only these three fields: the seconds so far, the rounds, the
rounds aside.

- **Held.** While an arm's reload runs with 0 rounds, its count is kept 1 s under its end (half the reload, when that is
  shorter). The game goes on believing it reloads. The empty magazine flies out as always.
- **Seated.** The count is put past the end: the game loads the magazine itself in its next frame. `time game`: the
  count is only let go, and the last second runs.
- **Early.** A magazine brought to a weapon that still has rounds: the game's own two writes. Not with nothing in
  reserve (the game would never begin, and the rounds would be stuck), a full magazine, rounds aside already, or while
  a burst leaves. The rounds left in the old magazine are not lost: they come back with the new one.

**How it lets go.** The game is never told to stop anything, so letting go is to stop writing, and the weapon is loaded
at most 1 s later. That happens when the hands' flow is gone for some 0.3 s, `hold off`, `off` or no file, the head
camera is not at the AC's eyes in play (menu, scene, garage, loading), the game is paused or closing, the AC, its
module or the weapon is another, a check fails, our thread dies, a supply has put rounds in, or the game has not taken a
seated magazine within 2 s. Rounds put aside for a reload the game does not begin are put back after 1.5 s. A write
that lands just after the game ended the reload is taken back, or the next one would be over at once.

**Checked before every write**: the module's vtable and owner, the slot's owner and number, the weapon's pointer back
to its slot, every number's range, the known build, and the bridge's own rules.

### The words

`rubiconvr_reload.txt`, next to the game's exe, re-read four times a second. The file is shared with the other parts.

| Words | |
|---|---|
| `hold on` | an arm weapon's reload waits for the player's magazine. **Off without it** |
| `hold left`, `hold right`, `hold off` | one arm; none |
| `time now`, `time game` | seated: ready at once (default), or after what the game's reload has left |
| `hold test N` | with `hold on`, no hands needed: each magazine counts as seated N seconds after the reload began (1 to 60) |
| `hold test N early` | the same, and a reload begins 1.5 s after the last shot out of a part-used magazine |
| `off` | nothing |

`rubiconvr_reload_probe.txt`: while it is there, the read-only probe: all four slots, once a second and at every change.

### For the other parts

```cpp
weaponammo::Latest(arm, &ammo)             // any thread, no lock; asking starts the reading. Parts::ammo
weaponammo::Use(&reload::LatestFlow)       // once at the start: where the hands' flow is read
```

A reserve without end reads 9999, also where the game gives ammunition for free (`+0x904D90`: it then keeps the number
it had, and reloads even at 0). While a reload is held, `reloading` is true and `left` stays at the 1 s it still has.

### The live test

**1. The fields (AC test, about a minute; read-only).** An empty `rubiconvr_reload_probe.txt`; no `hold` word. With a
rifle or a handgun on each arm and anything on the shoulders:
one shot, then two more; empty the magazine; let it reload; fire three, then press the game's own reload; fire each
shoulder. The log must show:

- `reload: probe: 1s: R arm: weapon <id>, magazine | rounds N of SIZE, reserve ...`: the numbers on the HUD.
- `R arm: rounds 12 -> 11` at each shot (left out past 24 lines a second).
- `R arm: rounds 1 -> 0`, then `RELOAD BEGINS`, then `RELOAD ENDS` with the rounds back and the reserve down by as many.
- `the reload ran 2.5 s by our clock; its count went from 0.0 to 2.5 of 2.5 s`: **both times the same**. This line proves
  the field that is written.
- The game's own reload with rounds left: `rounds 9 -> 0, aside 0 -> 9`, then full again.
- A blade `melee`, an energy weapon `heat or recharge`, the shoulders as they are.

If a number is wrong, the `raw` lines (at the first sight, at empty, at a reload's start and end) hold every byte needed
to find the right one. `NOT READ: ...` or `weapon module is NOT found`: the route is wrong; nothing is written then either.

**2. The hold, without hands (30 s).** `hold on` and `hold test 4`, two lines. Empty the right arm: the magazine flies
out, the gun stays empty for 4 s, then is full at once. The log: `reload: R arm: held`, once a second `R arm WAITS for a
magazine`, `seated`, `loaded`. A shoulder reloads as always. Then take `hold test 4` out, leaving `hold on`, with no
hands' flow: the gun must reload by itself as always (nobody tells it to wait). Then `hold test 4 early`: fire three, wait
1.5 s: `started early`.

**3. With the hands.** `hold on` alone.

### Not known

- What the picture and the HUD do while a reload is held: the gauge should stand still a second before its end, and I
  expect the arm to be back in its place by then. A guess.
- Whether a lowered or raised arm animation lasts as long as the reload. If the gun stays down while it is held, say so:
  `kMargin` in `AmmoHold.h` moves the place where it waits.
- A weapon with two modes: only the current one's reload is held.
- Whether some weapons keep their burst count above 0 at rest: an early reload would then never begin (`burst left` in
  the probe's lines says so).
