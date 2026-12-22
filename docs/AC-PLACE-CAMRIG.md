# Where the AC is, read the way the chase camera reads it (2026-12-21)

One of three routes the owner asked to swarm ("Swarm it") after five live runs of the AC eyes' search
(AC-EYES.md 1b) found nothing or the wrong thing: the AC's world position for the head camera. This
route asks the third-person camera itself: a chase camera always knows what it follows.

Method: our own read-only static reading of `armoredcore6.exe` 1.9.0.0 (no ASLR; `+X` is the RVA, the
address is `0x140000000 + X`): a Python scan of the plain first `.text` and `.rdata` (pefile, capstone,
numpy; a RIP-relative cross-reference index, the `.pdata` function bounds, the engine's own UTF-16 debug
labels), as in RE-NOTES.md. Nothing copied from other projects. Tags as there: **[static]** read from the
exe, **[guess]** to confirm live. Arxan's code (the second `.text`) is never read; where a function jumps
into it, the trail stops and the live probe takes over.

## 1. The camera rig [static]

| What | Where | How it was found |
|---|---|---|
| **ChrCam**, the player's camera rig, a perspective camera (0x1190 bytes; its own matrix at +0x10 like CSCamera's cameras) | **`[WorldChrMan +0x4E0F598] + 0xA790`** (and `[+0x4E14790] + 0x31A0`) | created at `+0x1269CCC` (`new 0x1190`, constructor `+0x6BEE50`), the pointer stored at `+0x1269DB3`; WorldChrMan `+0xA798` holds a second camera made next (0x1B0 bytes, constructor `+0x6F29A0`) |
| ChrCam's vtable | `+0x37C7470` | its constructor (after the base camera constructor `+0x128FB70`) |
| ChrCam's update | `+0x6C02B0` (this, dt in xmm1, **r8 = the followed character**, r9 = the Havok world) | called at `+0x126E291` with **r8 = `[WorldChrMan] + 0xA5A0`, the PlayerIns**, r9 = `[CSHavokMan +0x4E210F8] + 0x78` |
| Its sub-cameras | `+0x130` (0xAD0 bytes, constructor `+0x6CA5F0`: the follow camera), `+0x138` (0x290, `+0x6BCC50`), `+0x140` (`+0x6F4C60`), `+0x148` (0x1A0, `+0x6F3990`), `+0x150` (`+0x6E9F90`) | the constructor's allocations (the stores to +0x138 and +0x148 happen in Arxan's code; their order and the update's calls place them) |
| The camera mode | ChrCam `+0x15C`, an int 0..8 (a jump table at `+0x6C07D1`); blend time left `+0x160`, blend length `+0x164` | the update's switch; the labels `Follow`, `FollowToAim`, `FollowToThrowing`, `AimToFollow`, `Throwing`, `ThrowingToFollow`, `Garage`, `FallDie` (`+0x37C7270`..) name the modes, their numbers are not read |
| The update's ending | `+0x6C0D21`: tells the character the camera's yaw and pitch from ChrCam's own forward row (+0x30) | so ChrCam's matrix is the chase camera's result |

Every mode calls the active sub-camera's update (`vtable +0x20`) with the same three arguments: the
camera always follows the character the caller passes, the PlayerIns.

### The follow camera (ChrCam +0x130)

Vtable `+0x37D0320` [guess: `ChrFNRFollowCam2`; the labels `ChrFollowCam2`, `ChrFNRFollowCam2` sit by it],
derived from `+0x37D01A0` (the follow cameras' base); its update is `+0x6CDFF0` (vtable slot 4). That
update checks its own results for NaN with debug labels that name its fields [static]:

| Field | Offset | Label |
|---|---|---|
| `m_worldPositions.chrOrgPos` (the character's root plus the `chrOrgOffset`) | **+0x170** | `+0x37C9B90` at `+0x6D1D5C` |
| `m_worldPositions.fulcrumPos` (the pivot the camera swings round) | **+0x180** | `+0x37C9BF0` at `+0x6D2604` |
| `m_worldPositions.targetPos` (where it looks) | **+0x190** | `+0x37C9CB0` at `+0x6D2A3E` |
| the character's root (w = 0) | +0xA80 | `chrRootPos` at `+0x6CFE0F` |
| a translation delta added to the three (a world re-base [guess]) | +0x160 | `+0x6D0230` |

Other follow-camera classes [static]: `+0x37D3100` (constructor `+0x6E0730`, 0x1600+ bytes, its update
`+0x6E2F30`; next to the `ChrFollowCamACV` label, so [guess] the AC's own), `+0x37C9938` (`ChrExFollowCam`),
`+0x37C6260` (`ChrAimCam`), `+0x37D3DB8`, `+0x37D5DE0`. Which one ChrCam +0x130 holds in a mission is
logged live (its vtable).

## 2. The AC's position, as the camera reads it [static]

Both follow-camera updates (`+0x6CDFF0` at `+0x6CE1E4`, `+0x6E2F30` at `+0x6E305F`) get the followed
character's position from `+0x73CA10(chr, &out)`:

```
X     = [chr + 0x80]               // +0x73CA10
C     = [X + 0x10]                 // +0x7030C0: the character whose position is read [guess: chr itself]
phys  = [[C + 0x320] + 0x68]       // the modules (AC-EYES 0) and the physics module in slot +0x68
pos   = phys + 0x60 (x, y, z, w)   // +0x8C8470
if [phys + 0x310] == [phys + 0x6EC]:  pos.y += [phys + 0x6F0]   // +0x2A0's state (+0x8E00D0 reads +0x70)
```

- The same physics module, `[[PlayerIns + 0x320] + 0x68]`, is read in ChrCam's update itself (`+0x6C06EC`):
  its 16 bytes at **+0x210** go to the follow camera each frame [guess: the velocity, for
  `shoulderOverChangeDirectionVelocityThreshold`].
- The character's world matrix (`+0x8C8630`) is built from a quaternion at **+0x50** (x, y, z, w, passed
  through `+0x8CEDC0` with +0x254 and +0x27B first) and the position above: the AC's facing is that
  quaternion's +Z [guess: the tilt step does not change the yaw].
- These are data reads only; nothing in the exe is called or changed.

Open: whether `[[PlayerIns + 0x80] + 0x10]` is the PlayerIns itself; whether the physics position is in
the camera's frame (the follow camera mixes it with its own matrix at `+0x6E3203`, so [guess] yes); the
active follow camera's class in a mission; the mode numbers. The probe answers each.

## 2b. After run27: the facing and "the chase camera is drawn"

run27's motion search found the AC's world position at **PlayerIns +0x5F0** (steady at (0, -5.5, 26.2)
in the chase camera's frame). The probe logs it against the physics module's +0x60 each second (how far
apart), so the two sources check each other. What it adds:

- **The AC's facing:** the physics module's quaternion at +0x50, the one the character's world matrix is
  built from (`+0x8C8630`): its +Z on the floor is the yaw (`rig: facing:`), logged with the velocity's
  heading and the camera's yaw (boost forward: all three agree), and every unit quaternion in PlayerIns
  +0x5A0..+0x61F as a second candidate.
- **The chase camera is drawn:** ChrCam is a camera of its own (its matrix at +0x10 is the chase
  camera's result: its update ends by aiming the character with that matrix's forward row, `+0x6C0D21`).
  When any of the game cameras 0, 1, 3 equals it (5 cm, 2.5 deg) the drawn camera is the chase camera;
  in the garage, a menu with its own camera or a cutscene another camera writes them and they part
  (`DRAWN` / `NOT DRAWN`, one line at each change, and `Place::chaseCamDrawn`). With our camera write
  on, cam 1 is ours: cams 0 and 3 (the game's copies) still decide. ChrCam's mode (+0x15C, `Garage` is
  one of its eight labels) is logged beside it; its numbers are read live.
- **The rig's yaw and pitch:** ChrCam's own matrix (logged: position, yaw, pitch), and the follow
  camera's chrOrgPos, fulcrumPos and targetPos against the AC.

## 3. The probe (`rubiconvr_place_camrig.txt` next to the game's exe; read-only)

`src/body/CamRig.h` (pure, self-tested: `cam_rig_selftest`) and `CamRig.cpp` (the thread). Every read goes
through the bridge's guarded memory; nothing is written. A thread reads the rig every 8 ms and publishes
the newest place (`acplace::CamRig::Latest(&pos, &yawDeg)`: a copy, no game memory, no lock; false when
older than 100 ms or the read failed). Four times a second it looks at the game camera too; each second it
logs to `rubiconvr_place_camrig.log`:

- `rig: player` the PlayerIns, the character the camera reads (SAME or DIFFERENT), the physics module, the
  AC's position (raw and with the height offset), its yaw, the velocity;
- `rig: camera` the game camera (cam 1, else 0, 3), the AC in the camera's frame (right, up, forward), its
  distance; ChrCam's pointer, vtable, mode, blend and its own matrix against cam 1 (are they the same);
- `rig: follow` the follow camera's vtable and its chrOrgPos, fulcrumPos and targetPos, each against the
  AC, and the camera's distance to the fulcrum;
- `rig: chase` over the last 10 s: how far the AC went, its spread in the camera's frame, how many looks
  had it 5-40 m ahead: **CONSISTENT with a chase camera** when it moved 15 m, stayed within 2 m (or a fifth
  of its distance) in the camera's frame and was ahead in 80 % of the looks;
- `rig: followers` (every 5 s): the float triples in ChrCam and in its follow camera that stay near the
  AC while it moves (offset, mean offset from the AC, spread): the rig's own copies of its target;
- once per object: the sub-cameras' vtables, and where ChrCam and the follow camera hold the PlayerIns'
  pointer (the followed-character field).

### The live test (with the two other probes, one session)

Files next to `armoredcore6.exe`: `rubiconvr_place_camrig.txt` (empty). AC test: stand 10 s, boost
straight about 30 m, then orbit the camera with the right stick.

| The log shows | Meaning |
|---|---|
| `chase: ... CONSISTENT` after the boost and the orbit, `follow:` targetPos a few metres from the AC | the route works: `Latest()` is the AC's position, for the eyes |
| `rig: camera` distance 5-40 m from the start, standing | the position is right before the AC moves (the old search needed 15 m) |
| `DIFFERENT` on the player line | the camera reads another character than the PlayerIns: the log names it |
| the AC far from the camera, or wrong frame | the physics position is in another frame than the camera: the `followers` lines give the rig's own copy |
| yaw lines that follow the camera's yaw while boosting forward | the quaternion is the AC's facing |

## 4. Integrated with the Havok probe and the head hide (feat/int-probes, 2026-12-22)

In the integrated build (native stereo, AC eyes, render size) the two place probes and the head hide are
all built in, each **off until its file is next to the game's exe, and switched live**: a thread of ours
(`body/PlaceProbes.cpp`) checks `rubiconvr_place_camrig.txt` and `rubiconvr_place_havok.txt` twice a
second (the head hide's own thread checks its two files every 250 ms, as before). Removing a file stops that
probe's reads at once; putting it back starts it afresh (same session, no rebuild, no restart). The two
probes' types are now `RigPlace` and `HavokPlace` (they were both `Place` in one namespace: a redefinition
in one file, and two layouts behind one name across the DLL); the shared maths is `body/PlaceMath.h`.

Threads: each probe has its own (the rig every 8 ms, Havok four times a second, the head hide every 2 ms
while it holds fields); none reads the game on the camera watcher's or the render thread's path. The
watcher still reads only the AC eyes' published anchor; the probes share only the bridge's region cache
with the AC eyes' anchor thread (one short lock per read).

**The `facing:` line** (rubiconvr.log, once a second while either place probe is on), from published
copies only (no game memory):

```
facing: camrig yaw=Y havok yaw=Y aceyes=Y (a quaternion at +0x5A0) stick-cam yaw=Y view yaw=Y | heading H at S m/s | vs heading: camrig E deg over N looks (offset O, steady C, P% within 20); havok ...; best camrig
```

- `camrig`: the physics module's quaternion (+0x50); `havok`: the +Z of the Havok body at PlayerIns
  +0x5F0; `aceyes`: the facing the head camera uses (its turn search's field), `camera` while it has
  none (the view then takes the game camera's yaw), `none (why)` without an anchor (no `anchor ac`, the
  garage, a load); `stick-cam`: ChrCam's own camera (+0x10), which the right stick orbits; `view`: the
  camera as drawn (ours while the camera write owns it). `off` = that probe's file is not there,
  `no-read`/`no-body` = on but nothing fresh.
- The heading is the AC's travel over the last second (camera rig's position, else Havok's, else the AC
  eyes'), counted at 5 m/s or more. Each yaw is scored against it four times a second: the mean error, the
  fixed `offset` (a source right up to an axis turn shows e.g. 90 or 180 with `steady` near 1), and the
  share within 20 deg. `best` names the lowest mean error under 30 deg after 12 looks.

Each probe also logs one compact line a second in rubiconvr.log: `rig: 1s:`, `havok place: 1s:`,
`headhide: 1s:`.
