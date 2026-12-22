# Face-look: the AC turns and aims where you look (M3)

Date: 2026-12-22. Status: research done offline, probe and write path built behind a switch, **untested in
the game**. Code: `src/camwrite/FaceLook.h` (pure), `src/probe/FieldScan.h` (pure), `src/render/FaceLook.cpp`
(the thread), the bridge's `ChrCam`/`FollowCam` views. Self-tests: `face_look_selftest`, `field_scan_selftest`,
`bridge_objects_selftest`.

The owner, 2026-12-21 (DESIGN.md M3): "we need to face the mech front of where we're looking after we fix the
native stereo, right now it drives like a tank when we should feel in control."

## 0. The problem

The camera write (`render/CamWrite.cpp`) overwrites the **render** camera (CSCamera's cameras, NATIVE-STEREO-RESEARCH
6) from the headset, at the AC's head (AC-EYES.md). The game's own **logical** camera, the chase-camera rig
`ChrCam`, keeps its own orientation from the right stick, and the AC moves, turns and aims relative to that
rig. So looking around in the headset never steers or aims the AC: the stick does, as on a flat screen.

Face-look makes the headset's yaw (and, as an option, its pitch) drive the rig's orientation, while the render
camera stays derived from the head, never from the rig after we wrote it (no feedback loop, section 4).

## 1. Sources and method

- **Our own static read of `armoredcore6.exe` 1.9.0.0** (SHA-256 `e003771e…a610d6`, RE-NOTES.md 1), the
  same method as AC-PLACE-CAMRIG.md: a read-only Python scan of the plain first `.text` and `.rdata`
  (pefile MIT, capstone BSD, numpy BSD; recursive disassembly following jumps, RIP-relative cross references,
  the engine's own UTF-16 debug labels). The game was not run for this; nothing in the game folder was
  written; no game bytes are copied here. Arxan's second `.text` is never read: where a function jumps into
  it the trail stops (noted below). `+X` is an RVA; the address is `0x140000000 + X` (no ASLR).
- **Our notes:** AC-PLACE-CAMRIG.md (ChrCam, its update and mode, found 2026-12-21), AC-EYES.md (run27's
  remark that the chase camera "picks up our head's turn"), NATIVE-STEREO-RESEARCH.md 6 (the render camera).
- **No outside source is used.** Nothing here comes from another mod or project; `fromsoftware-rs`
  ("MIT NON-AI") is excluded by the owner's rule and was not consulted.

Tags: **[static]** read from the exe; **[notes]** our earlier docs; **[guess]** to confirm live.

## 2. Where the logical camera's yaw and pitch live

### 2.1 The chain [static, notes]

| Step | Where | How it was found |
|---|---|---|
| WorldChrMan | `[+0x4E0F598]`, vtable `+0x383DAE8` | the bridge registry (VRIK-BODIES 2.3) |
| **ChrCam**, the player's camera rig (0x1190 bytes, vtable `+0x37C7470`) | `[WorldChrMan] + 0xA790` | AC-PLACE-CAMRIG.md 1: `new 0x1190` at `+0x1269CCC`, constructor `+0x6BEE50`, stored at `+0x1269DB3` |
| **Its follow camera, ChrFollowCam2** (0xAD0 bytes, vtable **`+0x37D0320`**) | `ChrCam + 0x130` | ChrCam's constructor `+0x6BEE50` allocates 0xAD0 bytes (`+0x6BEE8C`), runs `+0x6CA5F0` and stores the result at `+0x130` (`+0x6BEEAF`). `+0x6CA5F0` sets the base vtable `+0x37D01A0` and continues in Arxan's code, so the final vtable is read from the destructor instead: `+0x6CBBA0` (called by the scalar deleting destructor `+0x6CC450`, slot `+0x08` of `+0x37D0320`) stores `+0x37D0320`, tears down a member at `+0x888` and falls back to `+0x37D01A0`. Slot `+0x20` of `+0x37D0320` is `+0x6CDFF0`, the update ChrCam calls in mode 0 (`+0x6C07F0`). The labels `ChrFollowCam2` / `ChrFNRFollowCam2` sit by its debug strings (`+0x37C9FD0`). The bridge signs this vtable at its store in the destructor (`+0x6CBBBB`) |

### 2.2 `m_camRot`, the rig's orientation [static]

The follow camera's update `+0x6CDFF0` checks its results for NaN with debug labels that name the fields
(AC-PLACE-CAMRIG.md found `m_worldPositions.*` the same way). The label **` m_camRot `** (`+0x37C9B66`) is
used at `+0x6D1AA6`, right after `movups [rdi+0x1E0], xmm0` (`+0x6D1A27`): **`m_camRot` is ChrFollowCam2
`+0x1E0`, four floats.**

What its lanes are:

| Lane | Offset | Meaning | Evidence |
|---|---|---|---|
| x | **+0x1E0** | **pitch**, radians | `+0x6D1468`/`+0x6D07CC`: the old x goes to `+0x6BF410`, which starts with `x*x + z*z` of a direction (the horizontal length; the rest is in Arxan's code: [guess] `atan2(y, |xz|)`, sign to confirm live) |
| y | **+0x1E4** | **yaw**, radians: `atan2(dir.x, dir.z)` (0 = +Z, positive toward +X), the old value kept when the direction is vertical | `+0x6D1451`/`+0x6D07AE`: the old y goes to `+0x6BF4E0` = `if (x == 0 && z == 0) return old; return atan2f(x, z)` |
| z, w | +0x1E8, +0x1EC | written 0 with the pair (`+0x6D148C`) | |

The two lanes are written as `(pitch, yaw, 0, 0)` at `+0x6D147C..+0x6D149C` and `+0x6D07DC..`. Other paths that
change them in the same update:

- **Reset behind the character** (`+0x6D0362`): `m_camRot = (0, yaw of (+0x150, 0, +0x158), 0, 0)`.
- **A timed ease** (`+0x6D14BA..+0x6D15B1`, flag byte `+0x5AC`, a timer `+0x5B0`): `m_camRot` moves toward
  a stored pair at `+0x5C0` by a rate (`+0x5B8`) times dt, the difference wrapped (`+0x6E0260`). Taken for lock-on
  tracking until 2026-12-22; it is asked for by `+0x5AB` and looks like the reset to the front.
- **Lock-on tracking (Target Assist)** (`+0x6D0705..+0x6D12E2`, flag byte `+0x5A8`, kept for readers at `+0x5AA`; the
  target's id `+0x5A0`): `m_camRot` goes toward the target's direction, and the stick's turn is skipped
  ([LOCK-ON.md](LOCK-ON.md) 1.2).
- **Looking at a point while the camera moves** (`+0x6D1DB1..+0x6D1F14`, flags `+0x6C9..+0x6CC`, `+0x740`):
  the yaw gets the change in yaw of the point `+0x750` as seen from the old and new places.
- **Pitch smoothing** (`+0x6D1A59..+0x6D1A9E`): `x = wrap(prev + wrap(x - prev) * f(dt * [+0x38C]))` from
  `prev = +0x210`; `wrap` is `+0x6C3900` (to ±π: π at `+0x4241524`, 2π at `+0x4241544`). `+0x210` takes x at
  several places (`+0x6D043E`, `+0x6D1A38`, `+0x6D1EDD`).
- `+0x200` holds a saved pair copied back into `m_camRot` on one path (`+0x6D0353`).

The right stick's own entry point was not pinned down offline: the update is long (4800 instructions) and
part of it runs in Arxan's code. **[guess]** the stick turns `m_camRot` before the matrix is built from it;
the probe (5) and the write's hold check (4.4) answer this live.

### 2.3 The modes [static]

ChrCam `+0x15C` is the mode, a switch over 9 cases (jump table `+0x6C0F00`, dispatched at `+0x6C07DB`). The
debug labels at `+0x37C7270` list nine names in the same order as the cases do what they say:

| Mode | Label | What the case does |
|---|---|---|
| **0** | **Follow** | the follow camera (+0x130) updates, ChrCam copies it (`+0x6BFE50`) |
| 1 | FollowToAim | blends into +0x138, then sets 3 |
| 2 | FollowToThrowing | blends into +0x148, then sets 5 |
| 3 | Aim | +0x138 only; also copies ChrCam's matrix to the character's `+0x2A0` |
| 4 | AimToFollow | blends back, then sets 0 |
| 5 | Throwing | +0x148 |
| 6 | ThrowingToFollow | blends back, then sets 0 |
| 7 | Garage | +0x150 |
| 8 | FallDie | no sub-camera: turns ChrCam to look at the character |

Face-look writes only in mode 0 (Follow), the normal one.

### 2.4 How the AC gets its aim [static]

After the mode's case, ChrCam's update calls `+0x6BFF40(ChrCam, chr)` (`+0x6C0D27`): from ChrCam's forward
row (`+0x30`) it builds `(-atan2(f.y, |f.xz|), atan2(-f.x, -f.z))` and hands it to the character
(`[+0x73C080(chr)]` → `+0x7111A0`). `+0x6BFE50` copies the sub-camera's matrix (and lens blocks) into ChrCam
first. So **the AC's aim and move frame come from ChrCam's matrix, which in mode 0 is ChrFollowCam2's,
which is built from `m_camRot`**: writing `m_camRot` steers the AC. Note the character's convention: its
yaw is the yaw of the camera's *backward* direction and its pitch is negated; whether `m_camRot` uses the
same convention (yaw + π, pitch negated) or the forward one is not readable offline (half of `+0x6BF410` is
in Arxan's code), so the write calibrates it live (4.2).

### 2.5 Known vs guessed

| Fact | Status |
|---|---|
| ChrCam at `[WorldChrMan]+0xA790`, vtable `+0x37C7470`, mode `+0x15C`, its matrix at `+0x10` | [static] (AC-PLACE-CAMRIG.md) |
| The follow camera at ChrCam `+0x130` is ChrFollowCam2, vtable `+0x37D0320`, 0xAD0 bytes | [static] (constructor size, destructor's vtable); live check: the probe logs the vtable |
| `m_camRot` at `+0x1E0`: x pitch, y yaw (`atan2(x, z)`), radians | [static] |
| Mode 0 = Follow; 7 = Garage | [static] |
| The AC's aim follows ChrCam's forward row | [static] |
| `m_camRot.y` = the camera's forward yaw, or that + π | [guess]: calibrated at engage, logged |
| The pitch's sign | [guess]: calibrated (`pitchsign auto`), logged |
| A written `m_camRot` holds until the next update reads it (the game does not rebuild it from something else first) | [guess]: the probe and the write's hold check |
| The stick adds to `m_camRot` | [guess]: the probe (5) |

## 3. Today's head camera, and why a naive write loops

`CamWrite` builds each eye as `HeadCamera(base, head)`: the base's **yaw frame** (the game camera's yaw, or the
AC body's with `facing auto|body`) times the head's rotation relative to the reference pose `g_ref`. If we fed
the rig the head's world yaw while the base was still the game camera's yaw, each frame would add the head's
turn again: `yaw(n+1) = yaw(n) + head` (a spin). So with face-look the base yaw is **ours**, not the game's.

## 4. The design

### 4.1 Two yaws

- **B, the view base** (world yaw, the game's convention): what "straight ahead" of the head's reference
  maps to. The render camera is `B + head` (yaw), with the head's own pitch and roll, at the AC's eyes:
  exactly as before, only the base changed. `B` changes only by (a) the engage (from the base the view
  used last: no jump), (b) the game's own turns (the stick, lock-on; `absorb on`, the default), (c) a new
  reference pose (recenter, a head-file edit), compensated so the view does not move.
- **S, the logical yaw**: what we write into `m_camRot.y` (plus the calibrated offset). Its target is where
  the head looks, `T = B + head`, through a dead zone; `S` follows `T` with an exponential time constant
  (`smooth`), the short way round ±180°. The render camera never reads `S` or the rig: no loop.

Each tick (once per game camera write, right after the game wrote it, so the rig's update has run):

```
R  = m_camRot.y read now;  delta = wrap(R - lastLeft)          // the game's own change since we left it
if |delta| > 45 deg: a jump (reset, respawn): B += delta        // follow it, count it
elif absorb: B += delta                                         // the stick turns the world, as flat
if the reference changed: B += refYaw(new) - refYaw(old)        // recenter: the view stays put
S  = wrap(R - offset)                                           // where the game's camera is now
T  = deadzone(T, B + headYaw, zone);  S = smooth(S, T, dt, tau)
write m_camRot.y = wrap(S + offset); lastLeft = that
pitch on: write m_camRot.x (and +0x210, the smoothing's start) = sign * clamp(headPitch, limit)
```

### 4.2 Calibration at engage

- **Yaw offset:** `wrap(m_camRot.y - yaw(ChrCam forward))` must be within 10° of 0 or of 180°; that becomes
  `offset`. Anything else: `m_camRot` is not the camera's yaw, face-look refuses (one log line).
- **Pitch sign** (`pitchsign auto`): from `m_camRot.x / pitch(ChrCam forward)` once the camera's pitch is over
  3° (the chase camera usually looks a little down): ±1 within 30 %, else undecided and pitch is not
  written. `pitchsign 1|-1` forces it.

### 4.3 The gate (never write outside normal play)

Writes need all of: `on`; the bridge's `player camera write` (the known build, every address signed);
**the AC eyes ON** (the camera write's gate: an anchor in a sortie, **not the garage's FOV 0.48869**, the game
camera within 100 m of the AC, with its hysteresis); **ChrCam mode 0 (Follow)** for 0.3 s; the follow camera's
vtable `+0x37D0320`; a head pose; a calibrated offset.

- AC eyes off (garage, menus, a cutscene camera, loading): **disengaged**, the head camera uses its own facing
  again (those are scene changes, where a turn does not matter).
- Another mode (aim, throwing, fall-die) while the AC eyes stay on: **suspended**: no writes, but `B` keeps
  following the game's turns so the view does not jump when writing resumes.

### 4.4 Fail-safes

- Every access through the bridge: guarded reads, vtables checked on every call (ChrCam and the follow
  camera), writes refused anywhere but a writable, non-executable heap page. Floats only, never code.
- **Hold check** (one tick per game frame, after each write of ours that moved the field 0.5° or more):
  **held** when the game's next value is within a quarter of that move from ours, **reverted** when it is
  within a quarter of it from the game's own value before our write (the stick moves both alike, so a tick
  it dominates counts as neither). A second with 10 or more reverts and three times more reverts than helds
  means the game rebuilds `m_camRot` from something else and our write is pointless or fights it: **writes
  stop** until the file changes (one log line). This is "a value the mod writes can be undone by the game a
  moment later" (AGENTS.md). The log also shows `undo`, the regression of the game's next change on ours
  (~0 held, ~1 undone), for the human.
- A jump (over 45° in one tick) is followed, not fought.
- Nothing is written over a float that is not finite or is beyond two turns (±4π), nor a value like that.

### 4.5 The switch file `rubiconvr_face_look.txt`

One word or setting per line, `#` comments. Off by default (no file, or an empty file: nothing).

| Word | Default | What |
|---|---|---|
| `probe` | off | the read-only probe (5) |
| `on` | off | the write path |
| `pitch on\|off` | off | write the pitch too (aim up and down) |
| `smooth <s>` | 0.06 | the logical yaw's time constant, 0..2 s (0: no smoothing) |
| `deadzone <deg>` | 0 | the head turns this far from the AC's facing before the AC follows, 0..45 |
| `absorb on\|off` | on | the game's own turns (stick, lock-on) turn the view base too; off: our write overrides them |
| `pitchsign auto\|1\|-1` | auto | the pitch convention |
| `pitchlimit <deg>` | 60 | the written pitch is clamped to ±this |
| `recenter` | | each time the file is saved with it: the head's reference is taken again (the view's position back at the AC's eyes); the view's yaw does not move |
| `field yaw\|pitch follow\|chrcam <hex>` | follow 1e4 / follow 1e0 | an escape hatch if the probe shows another field: write that float instead (4-aligned, inside the object, finite) |

## 5. The probe (`probe`)

Read-only. Each tick (the game's camera write, or every 33 ms) it reads ChrCam (0x1190 bytes), its follow
camera (0xAD0) and up to 24 objects one pointer down from either (heap pointers whose first qword is a vtable
in the exe's read-only data; 0x400 bytes each; listed once per object with their vtables). The camera's yaw
and pitch come from ChrCam's own matrix. Each second:

```
face: probe: cam yaw Y (d dY) pitch P (d dP) deg; mode M blend B; camRot (x, y) rad d(dx, dy); head d dH;
      fields changed N/T; yaw-like: follow+0x1E4 rad+ 4/4, ...; pitch-like: ...
```

A field is **yaw-like** when, over a second in which the camera turned more than 10°, its own change matched
the camera's within 20 % as radians or degrees, either sign; the count is hits over turning seconds. Every 5
seconds a longer `face: candidates` line lists the top ten with their values. `head d` is the headset's yaw
change over the second (game convention), so a camera that follows the head without the stick (run27's
remark) shows directly.

## 6. The live test (recipe)

Needs the integrated build (eye-render) with this branch; `rubiconvr_cam_head.txt` with `anchor ac`, and
native stereo as in the current test. In a sortie (AC test is fine), never in the garage.

1. **Probe:** `rubiconvr_face_look.txt` = `probe`. Stand still 5 s. Turn the right stick left for ~2 s, then
   right for ~2 s, twice. Tilt it up and down. Then leave the stick and look around in the headset for
   10 s. Then boost forward and turn with the stick.
   - Decides: `yaw-like: follow+0x1E4 rad+ n/n` (or `rad-`) → `m_camRot.y` is the yaw, as read statically.
     `pitch-like: follow+0x1E0 ...` → the pitch and its sign. `follow vt +0x37D0320` on the resolve line.
   - `head d` large while `cam ... d` stays ~0 → the game does not follow the head by itself (expected). If
     `cam d` follows `head d` → the run27 effect: tell the owner, face-look's absorb must be off.
2. **Yaw:** the file = `on` (and `probe` if wanted). Look left and right slowly, then fast; walk forward
   while looking 45° to one side; turn with the stick.
   - `face: ON: engaged; m_camRot.y = the camera's forward|BACKWARD yaw (offset 0|180 deg) ...` at engage;
     then each second `face: on: ...`: `held n/m, reverted 0`, `undo 0.0x` (good: under 0.2),
     `game turned d` (the stick), `jumps 0`.
   - In the headset: the AC turns to face where you look, smoothly; looking does not spin the view; the
     stick still turns you.
   - Bad: `reverted` large, `undo` near 1, then `NOT HOLDING` → the game rebuilds the yaw elsewhere: back to
     the probe. `REFUSED: m_camRot.y ... is N deg from the camera's yaw` → the field is not the yaw: probe.
3. **Pitch:** add `pitch on`. Look up and down; `face: pitch sign` line at engage; the AC's aim follows.
4. **Comfort words:** try `smooth 0.15`, `deadzone 10`; `recenter` after leaning.
