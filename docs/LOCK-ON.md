# Lock-on: the view, the walk and the pause

The owner, 2026-12-22, in the headset (run56): "Native stereo also seems to need coding for when you are
locked on an enemy the camera gets stuck and locomotion breaks".

Status: **untested in the headset.** Built and self-tested (`lock_on_selftest`, `body_lock_selftest`). The live
recipe is in section 7, what is still a guess in section 6.

## 1. What the game does with a target

### 1.1 The camera was put on the enemy (run56's log and video: the cause of "stuck")

`PlayerIns +0x5F0` was taken for "where the AC stands, 6 m up". It is that only **without a target**:

| run56 | the AC (physics module) | `+0x5F0` | apart |
| --- | --- | --- | --- |
| no target (all of run55 too, 398 reads) | anywhere | the AC + (0, 6.00, 0), up to 2.55 m aside at speed | 6 m |
| 10:58:22 to 24, 10:58:27 to 31, from 10:58:34 | (47, 0, -290) to (-11, 0, -174), later (-64, 20.7, -156) | **(0.00, 8.17, -165.04)**: the enemy | 7.6 to 133 m |
| 10:58:25 to 26, 10:58:32 to 33 (the target dropped) | | the AC + 6 m again, at once | 6 m |

So it is the point the AC aims from or at. The head's rest pose was placed on it. A correction to the physics
position existed, but only under 10 m, so with a target it was skipped and **the head camera stood at the
enemy** (`cam:` lines: ours at (-0.17, 11.7, -164.2) with the AC 17 to 133 m away; the desktop video shows the same).
The AC walked on while the view stood still: "the camera gets stuck and locomotion breaks".

The same jump shut the AC eyes' gate: a place that jumps over 20 m disarms it (`has not moved 3 m yet`,
10:58:25.160), and the game camera was then over 100 m from "the AC" (10:58:25.987). For about 2 s the headset had
the chase camera, and the body lock engaged again at the mech's front: a jump of the view.

### 1.2 Two kinds of lock

- **The automatic lock** (a target under the reticle; run56): the arms track the target, the camera does
  not. M (the follow camera's `m_camRot.y`) stood at -45.5 deg, rate 0.0, through 10:58:22 to 23 with the enemy at
  bearing -20.7 and -16.9. The right stick, ours too, still turned M. Travel followed M (heading -34.5 / -42.9
  with M at -27 / -38).
- **Target Assist** (R3): the camera is turned to the target. **Not seen in run56**: no R3 press is in the
  log, which keeps only a run's first 40 button changes. From the exe on disk (static read, 1.9.0.0), the
  follow camera's update `+0x6CDFF0`:
  - `+0x5A8` (byte) set: the branch `+0x6D0705..+0x6D12E2` turns `m_camRot` toward the direction of the target from
    the camera's pivot, by a share of the way each frame. The target's id is at `+0x5A0` (-1: none).
  - With `+0x5A8` set the stick's own turn is **skipped** (`+0x6D17B4` jumps over `+0x6D9CB0` and `+0x6D5D50`).
    So a stick cannot turn the camera under Target Assist, ours or the player's.
  - The update clears `+0x5A8` at its end (`+0x6D4166`) and keeps the frame's value at **`+0x5AA`**
    (`+0x6D414B`): that byte is steady between updates, so it is the one to read.
  - `+0x5AC` with `+0x5B0..+0x5C0` is a timed ease of `m_camRot` to a stored pair (asked for by `+0x5AB`; it looks
    like the camera's reset to the front). FACE-LOOK.md 2.2 called it lock-on tracking: corrected there.

**What the right stick does under Target Assist** is not settled. Players' reports disagree: "moving your right
stick even a tiny amount will break hard lock"
([GameFAQs](https://gamefaqs.gamespot.com/boards/389513-armored-core-vi-fires-of-rubicon/80554893), and Steam's
forum), against guides that say moving the camera switches the target
([Prima](https://primagames.com/tips/how-to-hard-lock-onto-enemies-in-armored-core-6-ac6),
[Gfinity](https://www.gfinityesports.com/guides/armored-core-6-lock-on)). These are search extracts: the pages refuse
automated reading. Both readings say the same for us: a stick the player did not mean for the lock must not
reach the game, and a deliberate one must.

### 1.3 The pause menu

M and the AC stand still, but the head moves on, so the auto-turn injected a full stick into the menu (run56
10:57:55 to 10:58:00; run57 11:04:35, `off body by +124.7 deg; injecting +1.00; cam rate +0.0`), and the measured rate
of a stick decayed to nothing. As the menu closed M span on by itself: +232 deg at up to 141 deg/s, 10:57:15 to 16,
with no stick from the player, and with `follow all` the view went along (base 180 to 52.3).

## 2. The rules

1. **The AC's place is the physics module's position**, whatever `+0x5F0` says.
2. **The game never turns the view.** Its base B turns only with the player's own stick.
3. **Walking goes where the player looks**, always: the left stick is turned by (view yaw - M).
4. **The mech stays the game's under Target Assist**: M is not fought; the auto-turn waits.
5. **While the game stands still nothing is injected**, and when play resumes the view is where it was.

Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author) follows rule 2 in `src/game/CameraMath.h`
`ViewHeading`: "The game camera also turns by itself (follow, turn animations, lock-on); only a turn the player
asked for with the stick may rotate the player"; its `Turn(radians)` adds the player's own turn without the game's
camera, as B does here under lock. Rule 3 has no counterpart there: its game walks relative to the drawn view, so its
stick goes in unturned.

## 3. The design

### 3.1 The AC's place (`body/LockOn.h` `AcPlace`)

- The physics module readable (as `CamRig.h` reads it, the player's own character): the AC is at its position
  + 6 m, and the rest pose is moved there with it, at any distance from `+0x5F0`.
- Not readable: `+0x5F0` is used only when it is where the AC can be (5 m + 100 m/s since the last good
  place); else the read fails and the camera's 250 ms hold applies. A build where the physics was never
  readable: `+0x5F0`, as before. A new player object starts over.
- `+0x5F0` over 5 m from that place (back under 3.5 m): **a target**, and its position.

### 3.2 Who turns M (`body/LockOn.h` `SteerWatch`)

| | Found by | Then |
| --- | --- | --- |
| **flag** | the follow camera's `+0x5AA` is 1; gone after 0.1 s of 0 | Target Assist: the lock state |
| **bearing** | only while the flag was never seen: no stick from anyone for 0.3 s, M within 6 deg of the target's bearing, and both turned 4 deg together; or half a stick or more for 0.6 s that leaves M there; gone when M parts from it (15 deg for 0.3 s, or the bearing moves 6 deg without M) or the target is lost for 0.5 s | the same |
| **turning** | M over 20 deg/s for 0.15 s with no stick from anyone; gone after 0.3 s under 5 deg/s | the auto-turn waits, nothing else |

All reads go through `src/bridge` on the anchor thread, which already reads the follow camera each frame.

### 3.3 The lock state (`body/BodyLock.h` `State::Locked`)

- B does not follow M, not even over a jump. Nothing is injected.
- The player's right stick X turns **B**: `turnrate` 120 deg/s at full stick, linear from 0.1, up to speed in 0.2 s,
  stopping at once.
- The VR right stick is **withheld from the game** (X and Y read 0), so it neither breaks the lock nor changes the target.
  A real gamepad's stick is not touched.
- **A flick is passed on**: from rest to over 0.85 and back under 0.3 within 0.25 s gives the game a full stick that
  way for 0.12 s. The game does with it what it does (next target, or the lock let go). `flick off` keeps it.
  R3 always reaches the game.
- When it ends, B stays. The auto-turn waits 0.25 s, then starts gently: its stick is held to `minstick` at first and
  rises to `maxstick` over `gentle` (1 s).

### 3.4 Walking (`input/StickFrame.h`)

The game moves the AC along M turned by the left stick. The controller publishes `r = wrap(B + head - M)` each frame
(one atomic word with its time; over 150 ms old: 0) and the input hooks turn the stick by it in the three places the
game can read it (Steam with our handles, Steam with its own, XInput):

    x' = x cos r + y sin r,   y' = -x sin r + y cos r     (x right, y forward)

The length is kept, a stick at rest stays at rest, and because r holds M's newest value the walk's direction in the
world stays put while M spins (one frame behind: 1.5 deg at 141 deg/s and 90 Hz). r is taken against `m_camRot.y`
itself, not the facing file's `offset` or `flip`. It fades in over 0.15 s and is 0 at once in a menu.

- **Boost and quick boost** go where the left stick points [public controls], so they follow the same vector. A quick boost with the
  stick at rest is the game's own choice of direction: not changed.
- **Assault boost** (L3) flies along the camera's heading, not the stick. So L3 starts the auto-turn even inside
  the threshold (when over `release`), and M comes to where the player looks. Under Target Assist it goes to the target.
- **Room scale's follow** is a push of the same left stick, so its frame is now M + r (`CamWrite.cpp` `RoomView`):
  otherwise the hooks would turn it a second time. It rests in the pause menu too.

### 3.5 Standing still (`State::Still`)

- `gameeyes::SceneStill()`: native stereo saw the game draw no scene (the pause hold).
- Without native stereo there is no such sign: Start pressed and then nothing moves (the AC's place and M) for
  0.15 s; over when something moves. Once `SceneStill()` was ever seen only it counts.
- Nothing is injected, the stick's measured rate is not touched, the left stick is not turned (menus), B stays.
- **When play resumes the view stays as it was last seen**: B is unchanged and the view is B + the head, so the
  world is where the held picture was, wherever the head went meanwhile. M's own turning on the way out is not
  followed. The auto-turn starts gently, as after a lock.
- A last guard: 0.6 s of injected stick that turns M less than 1 deg: it stops, until something moves or 4 s
  are over.

## 4. Words in `rubiconvr_body_lock.txt` (re-read live)

```
lock on            # off: no lock state (the auto-turn and the stick as without a lock)
turnrate 120       # under lock: what the player's full stick turns the view, deg/s (5..360)
flick on           # off: a flick of the stick under lock is kept from the game too
gentle 1           # seconds the auto-turn takes to its full stick after a lock or a pause (0..5)
move head          # body: the left stick as the player has it (along the mech's front)
follow stick       # the default now; all: the view follows the game's own turns too (outside a lock)
```

`off` (or no file) switches all of it off, but not the AC's place (3.1): that is always right.

## 5. The log

Once a second while the body lock is on, beside `turn:`:

`lock: OFF|ON (flag +0x5AA|M tracks the target|M turns by itself|-); game flag 0, id -1; target 83.2 m at -20.7 deg|no target; M -45.5, B
52.3, head -98.3; left stick (+0.00,+1.00) -> (-0.64,+0.77), turned by -40.0 deg, the game read it 88 times; M turned: player 0.0, auto-turn
+12.1, game 0.0, still 0.0 deg; right stick to the game|withheld|flick`

And at each change: `lock: ON: ...`, `lock: off: ...`, `lock: a target: ...`, `lock: the game stands still: ...`.

## 6. Not proven

- [guess] `+0x5AA` is Target Assist. The branch turns the camera to a target and skips the stick, but nothing has
  been read live yet. The `lock:` line shows it (`game flag`), and the bearing rule stands in if it never comes on.
- [guess] The AC walks along M under Target Assist too (seen without it).
- What a flick does in the game, and what a quick boost does with the stick at rest.
- Why M span on after the pause menu (1.3). With nothing injected in the menu it may be gone.

## 7. Live test

1. AC test, body lock `on`. Point at the enemy until the box appears. The view must stay in the AC. The log says `lock: a
   target: ...` and `lock: OFF`.
2. Look 40 deg aside and push the left stick forward: the AC walks where you look, at once.
3. R3. Expect `lock: ON (flag +0x5AA)`. If M turns to the enemy and the line stays `OFF` for over a second, the flag is
   wrong: send the log.
4. Under lock: look away from the enemy (the view follows only the head), turn with the right stick (the view turns, the
   lock stays), walk, boost and quick boost: all along the view. Fire: the arms stay on the enemy.
5. Flick the right stick: say what happens (next target, or the lock lets go).
6. R3 again: the view does not jump, the mech comes round gently.
7. Pause, look 90 deg aside, press the d-pad and the left stick: the menu moves only as pushed. Resume: the view
   stays put, no spin. The log says `state still`, `injecting +0.00`.
