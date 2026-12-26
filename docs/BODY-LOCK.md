# Body lock and auto-rotate

The owner, 2026-12-22, in the headset: "let's make it lock to body so our controllers control where the
front of the mech is and we can start auto rotating at 15deg like we did in genko".

Status: **untested in the headset.** Built and self-tested (`body_lock_selftest`); the live recipe is at the
end.

## What it does

- **M, the mech's front**, is the game's own heading: the follow camera's `m_camRot.y`, flipped (the facing
  verified live the same day, now the default when `rubiconvr_facing.txt` is absent). The right stick turns
  it, as before.
- **B, the view's yaw base**, is ours: the view is B + the head's yaw (OpenXR LOCAL). This is face-look's
  design (FACE-LOOK.md 3, "the view keeps its own yaw base"). B starts as M when the lock engages (no jump),
  follows the turns the player's stick makes, and does **not** follow the turns the auto-turn or the game
  itself makes. So the head's direction in the world stays what the head physically does.
- **The auto-turn:** `off` = B + head − M, the head against the mech's front, wrapped to ±180°. Over
  `threshold` (15°) the mech turns toward the head, the short way, until `off` is under `release` (3°).
- **The player wins:** while the player's right stick is off centre (0.1), nothing is injected and B
  follows the turn; 0.2 s after the stick is let go still count as the player's turn.
- **Lock-on, the walk and the pause** are in [LOCK-ON.md](LOCK-ON.md): under Target Assist the mech is the game's
  and the player's stick turns the view; the left stick always walks along the view; while the game stands still
  nothing is injected.

## How the mech is turned: the stick, not memory

Face-look wrote `m_camRot.y`; live on 2026-12-22 it held while standing (34/34) and the game put its own
yaw back on every tick once the AC moved (64 of 64). So the auto-turn is a **right-stick X value** the
game reads through its own input API, and the game turns the AC itself. Nothing is written into the game.

The controller publishes one value, −1..1 (`input/TurnInject.h`: an atomic word with its time; over 150 ms
old it reads as 0, so a stopped writer lets the stick go). The input hooks add it to the right stick's X,
only when that stick is at rest (within 0.1), clamped, at each place the game can read the stick
(`input/InputHooks.cpp`, `WithTurn`):

| Route | Hooked function (never armoredcore6.exe) | Where |
| --- | --- | --- |
| Steam Input, our own handles (the live route: the game is started without Steam's configuration, so `right_analog_controls` is handle `0x5256030000000002`, ours) | `ISteamInput006::GetAnalogActionData` in steamclient64.dll (vtable slot 21, found through steam_api64.dll's `SteamAPI_ISteamInput_GetAnalogActionData` thunk) | `SteamGetAnalog`, the virtual branch |
| Steam Input, Steam's handles (a real configuration) | the same function | `SteamGetAnalog`, after Steam's own answer |
| XInput | `XInputGetState` / `XInputGetStateEx` (ordinal 100) of the xinput DLL the game loaded | `OnGetState`, `sThumbRX` |

The first value that reaches the game is logged once: `input: the body lock's auto-turn reached the game:
right stick X +0.00 -> +0.31 (route steam)`.

## The controller (`body/BodyLock.h`, pure)

Each read of `m_camRot` (the AC eyes' anchor thread, once per game frame):

1. `turned` = M's change since the last tick. B += `turned` when it is the player's stick (or its 0.2 s tail) or
   a jump over 45° in one tick (a reset; not under a lock or as a pause ends), or, with `follow all`, any turn while
   idle and not within 0.25 s after an auto-turn (its coast). `follow stick`, only the first two, is the default
   since 2026-12-22 (run56: M turned 232° by itself as the pause menu closed, and took the view along).
2. Idle → turning when |off| > `threshold`; turning → idle when |off| < `release`, the player's stick
   moves, or the head pose is lost.
3. Turning: the rate wanted is `gain` × |off| deg/s, at most `speed`; the stick is that over what a full
   stick turns, at least `minstick` (the game's own dead zone), at most `maxstick`, toward the head.
4. **What a stick turns is measured live:** whenever a stick over 0.2 is in effect (the player's or ours),
   the stick is regressed against M's rate (3 s memory). Its sign gives the stick's direction against the
   yaw (`sign auto`), its size the deg/s of a full stick (`rate auto`; 120 assumed until known). A wrong
   first guess of the sign corrects itself within the first fraction of a second of a turn. Not measured while
   the game stands still or holds M on its target.
5. A stick over 0.2 that turns M less than 1° in 0.6 s with the AC standing lets go, until something moves or
   4 s are over (a menu nobody told us of).

Defaults, and Genkō's (endynamoo/tsushimavr `src/game/NativeTurn.h`, `BodyHeading`, same author, MIT):

| | Here | Genkō |
| --- | --- | --- |
| start | `threshold 15` (the owner's number), at once | `kStart` 50° held for `kWait` 0.5 s (standing) |
| stop | `release 3` | `kDone` 3° |
| approach | `gain 4` (deg/s per degree) | time constant 0.25 s (the same: 1/0.25) |
| cap | `speed 180` deg/s | `kFastest` 720 deg/s |

Genkō turns a drawn pose, so it can go as fast as it likes; here a stick turns the AC and the game's own
turn rate is the real limit.

## What turns it back (run81)

37 of run81's 128 auto-turns were followed by one the other way within a second. That looked like an overshoot. It is
none: the head's yaw was measured in the video (every picture against the one before, tied to the log's own head angle
once a second) and taken out.

- After letting go the mech turns on by about 1 degree (medians 1.4 and 0.6, 29 lettings go), so it ends on the near
  side of the head.
- In 19 of the 37 the video fits the log within 6 degrees. There the head went back by 12 to 30 degrees (median 19), and
  the mech swung the other way by 7 at most. The other 18 say the same, but the video is a poor witness there.
- They are looks aside and back: the mech follows both ways.

The same head put through this rule on a computer, only in the 258 seconds where the video fits the log and no
lock-on was on. The log has 62 turns there, 17 of them turned back; the replay 63 and 17.

| | turns | turned back | more than 15 degrees off |
| --- | --- | --- | --- |
| as it is | 63 | 17 | 12 % of the time |
| a stick that turned the mech with no delay at all | 60 | 15 | |
| the stick let go 0.08 s early, or `release 5` | 65, 64 | 13 | 12 % |
| `wait 0.15` | 51 | 11 | 14 % |
| `wait 0.25` | 47 | 6 | 16 % |
| `wait 0.5` | 36 | 2 | 19 % |

So `wait` is the word for it. It is 0, the owner's rule as it was, until it has been tried in the headset. The assault
boost's own turn never waits.

## The gate

Active only when all hold, else `turn: waiting: <why>` and nothing injected, the view from the mech's front:

- `on` in the file;
- the AC eyes' gate (the head camera sits at the AC's eyes in a sortie: never the garage, menus, scenes);
- the facing's source is `camrot` and it was read;
- ChrCam's mode is 0 (Follow);
- the VR controls are live (focused).

## The file: `rubiconvr_body_lock.txt` next to the game's exe

Re-read four times a second; a change applies at once. No file: off.

```
on                 # or off
threshold 15       # degrees before the mech turns (1..90)
release 3          # the turn stops within this (0..threshold)
wait 0             # seconds the head has to stay past the threshold before the mech turns (0..2)
speed 180          # the fastest turn asked for, deg/s (5..720)
gain 4             # deg/s asked per degree off (0.1..50)
maxstick 1         # the most stick injected (0.05..1)
minstick 0.25      # the least stick while turning (0..maxstick)
rate auto          # what a full stick turns, deg/s: auto (measured) or 10..1000
sign auto          # the stick against the yaw: auto (measured), 1 or -1
follow stick       # only the player's stick turns the view; all: the game's own turns do too
```

`lock`, `turnrate`, `flick`, `gentle` and `move`: [LOCK-ON.md](LOCK-ON.md) 4.

## The log

- `turn: rubiconvr_body_lock.txt: on, threshold 15, ...` at each change of the file (refused words after
  `IGNORED:`).
- `turn: body lock ON: ...`, `turn: waiting: <why>`, `turn: turning: head off body by +17.2 deg ...`,
  `turn: idle: ... (within the release angle | the player's stick took over | no head pose)`.
- Once a second while `on`:
  `turn: head off body by X deg; injecting Y; cam rate Z deg/s; state idle|turning|locked|still|waiting (mech, view base,
  head; player stick; a full stick turns N deg/s, measured|assumed|given; sign; the game read the turned
  stick K times)`.

## Live test

1. In a sortie, with the head camera at the AC's eyes, save `rubiconvr_body_lock.txt` with `on`.
   Expect `turn: body lock ON`.
2. Look 20° to one side and hold. Expect `turn: turning`, the AC's front coming round under the view, the
   view itself not turning, then `turn: idle: ... (within the release angle)`. In the per-second line:
   `injecting` non-zero, `cam rate` non-zero, `the game read the turned stick` over 0, and after the first
   turn `measured`.
3. If the AC turns **away** from the head for more than a moment: `sign -1` (or `1`) in the file.
4. If it stalls short of the head (`injecting` non-zero, `cam rate` 0): raise `minstick`. If it overshoots
   and swings back: lower `gain` or `maxstick`, or raise `release`.
5. Turn with the right stick: the view and the AC turn together, `off` stays.
6. Open the menu or the garage: `turn: waiting`, nothing injected.

## Known limits

- Snap turns, and a stick that turns slower or faster, are between the stick and this controller, off unless a pilot asks for them: [COMFORT.md](COMFORT.md#turning).
- Target Assist and the pause menu: [LOCK-ON.md](LOCK-ON.md). Without native stereo the pause is only guessed from Start
  and nothing moving.
- Switching the lock off (or the gate closing) puts the view back on the mech's front: the view jumps by
  the angle between B and M.
- A real gamepad's stick is seen only by the hooks (it wins there); the controller reads the VR stick, so a
  real pad's turn moves the view only with `follow all`.
