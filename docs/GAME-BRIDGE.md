# The game bridge

Date: 2026-12-21. Code: `src/bridge/`. Self-tests: `bridge_memory_selftest`, `bridge_signature_selftest`,
`bridge_addresses_selftest`, `bridge_objects_selftest`. Tool: `tools/bridge_signatures.py`.

## Why

The game ships Arxan anti-tamper (RE-NOTES 2, RESEARCH-AC6 2). We don't remove, evade or study it: we
simply never touch the game's code. What we do touch is data: the game's objects in memory, read and
written as data, and hooks in system DLLs only (`render/HookTarget.h`). The bridge is the one module that
does all of that, so the rule is kept in one place and checked by tests, and so one place changes when the
game is patched. It is not a stealth layer: nothing in it hides from anything.

Genkō grew without one and ended with a 20 000-line `CameraProbe.cpp` where every feature had its own
addresses, reads and guards. Here features talk only to the bridge, never to raw addresses.

## The rules

1. **Never the code.** No patch, no inline hook, no breakpoint, no protection change anywhere in
   `armoredcore6.exe`. The bridge never calls `VirtualProtect`.
2. **Reads** are checked against the page (`VirtualQuery`: committed, readable, no guard page; cached per
   region for 250 ms and dropped after a fault) and copied under `__try`. The plain code may be read as
   data (the signature check); Arxan's second `.text` is never read.
3. **Writes** are refused:
   - anywhere in the exe's code sections (both `.text`) and read-only data (`.rdata`, `.pdata`, the headers,
     `.rsrc` ...), always;
   - in the exe's writable data (`.data`, `.tls`, `.idata`) **unless that exact address was opted in**
     (`Memory::AllowImageData`): the singleton pointers live there, and nothing writes them today;
   - on any executable page in any module, and on any page that is not already writable.
   The objects we do write (the cameras) are heap objects, and each write first checks the object's vtable.
4. **Pointer chains** are walked a step at a time: each step readable, non-null, a plausible user-mode
   pointer (8-aligned, 64 KB to the top of user space); a failure names its step.
5. **Hooks** only in system DLLs (`render/HookTarget.h`'s lists), never a target inside the exe.

## The layers

| Layer | File | What it does |
|---|---|---|
| Memory | `Memory.h/.cpp` | the exe's sections (from its PE headers), guarded `Read<T>`/`Write<T>`, the write policy, the region cache, chain walks, vtable checks. Pure, with a `Space` backend: `WinSpace` for real, a fake in the tests |
| Addresses | `Addresses.h/.cpp`, `Signature.h` | the registry: every address with its 1.9.0.0 RVA, signature, kind (global / table / vtable) and the doc it came from; the version gate; the resolver |
| Objects | `Objects.h` | typed views (`CameraManager`, `Camera`, `Player`) with 1.9.0.0's field offsets; every accessor re-checks the vtable |
| Timing | (phase 2) | when to write: today `camwrite/CamTiming.h` and CamWrite's watcher; moves here with CamWrite |
| Status | `Status.h`, `Bridge.cpp` | per-feature availability, the log lines, `rubiconvr_bridge_status.txt` |
| Features | everything else | ask `bridge::Has(Feature::X)`, then use Objects / `bridge::Address` / `bridge::Mem()` |

`bridge::Start()` runs first in the loader thread (`loader/AsiMain.cpp`).

## The registry (1.9.0.0)

All seventeen have signatures, made by `tools/bridge_signatures.py` and checked against the real exe both ways
All eighteen have signatures, made by `tools/bridge_signatures.py` and checked against the real exe both ways
(the fast check at their place, and a full scan as for an unknown build: each found exactly once, same
address).

| Address | RVA | Kind | Source |
|---|---|---|---|
| `CSCamera` | `+0x4E09E80` | global | NATIVE-STEREO-RESEARCH 2 |
| CSCamera vtable | `+0x37D4200` | vtable | its constructor |
| perspective camera vtable | `+0x38D7050` | vtable | NATIVE-STEREO-RESEARCH 2 |
| `WorldChrMan` | `+0x4E0F598` | global | VRIK-BODIES 2.3 |
| WorldChrMan vtable | `+0x383DAE8` | vtable | VRIK-BODIES 2.3 |
| PlayerIns vtable | `+0x38A9858` | vtable | VRIK-BODIES 2.3 |
| `CSMenuMan` [guess] | `+0x4E155E0` | global | CUTSCENES 3 |
| `CSRemo` | `+0x4E17A80` | global | CUTSCENES 2.2 |
| CSRemoMan steps | `+0x4E17FD0` | table | CUTSCENES 2 |
| hkaSkeleton vtable | `+0x3DD5F00` | vtable | VRIK-BODIES 2.2 |
| ChrCam vtable | `+0x37C7470` | vtable | AC-PLACE-CAMRIG 1 |
| ChrFollowCam2 vtable | `+0x37D0320` | vtable | FACE-LOOK 2.1 (its destructor) |
| CSChrShootModule vtable | `+0x3826040` | vtable | SHOT-AIM 2 (its constructor) |
| CSChrWeaponModule vtable | `+0x3829510` | vtable | SHOT-AIM 2 (its constructor) |
| `CSBulletManager` | `+0x4E09A00` | global | SHOT-AIM 3 |
| CSBulletIns vtable | `+0x37C2DE8` | vtable | SHOT-AIM 3 (its constructor) |
| CSEnergyModule vtable | `+0x3816F48` | vtable | BLADE, the energy (its constructor) |
| CSChrDataModule vtable | `+0x38067B8` | vtable | BLADE, "The hits" (its constructor) |
| table of sides | `+0x4CB31C0` | table | BLADE, "The hits" |
| CSRemo vtable, CSRemoMan vtable | `+0x3A38FE0`, `+0x3A3E818` | vtable | CUTSCENES 2.2 |
| `CSMovie` | `+0x4F2ECF8` | global | CUTSCENES 3.2 |
| CSMovie vtable, CSMovieIns vtable | `+0x3B4A188`, `+0x3B4B438` | vtable | CUTSCENES 3.2 |
| CSChrAsmModelIns, CSPartsModelIns, animation poser, animated pose vtables | `+0x39F8B10`, `+0x39FBC40`, `+0x3A79088`, `+0x3A7BA58` | vtable | RELOAD-PARTS, the watch |
| CSSfx manager | `+0x4E29820` | global | SWORD-EFFECT |
| CSFD4SingleSfxIns vtable | `+0x3B10358` | vtable | SWORD-EFFECT |
| CSFD4TraceSfxIns vtable | `+0x3B106D8` | vtable | SWORD-EFFECT |
| effect location, matrix vtable | `+0x3A78D00` | vtable | SWORD-EFFECT |
| effect location, character's matrix vtable | `+0x382D908` | vtable | SWORD-EFFECT |
| `CSFlipper`, the game's clock | `+0x4F30F38` | global | KILL-SLOWMO |
| CSFlipper vtable | `+0x3B773D0` | vtable | KILL-SLOWMO |

**How the signatures were made** (our own read of the exe, read-only, the game not run): numpy finds every
4-byte RIP-relative displacement in the plain `.text` that names the address; of those, the
`REX.W 8B /r` loads (globals) or `REX.W 8D /r` leas (vtables, tables) with a `[rip+disp32]` operand are
kept; capstone decodes the next bytes to wildcard the operand, other RIP-relative operands, `call`/`jmp`/`jcc`
rel32 targets and absolute image addresses; the shortest window (10 to 48 bytes) that matches once wins.

## When the game updates

At start the bridge:

1. **Checks the build**: the PE header's time stamp, the image size and the file version must equal
   1.9.0.0's (`kKnownBuild`). The file's SHA-256 (`kKnownSha256`) is for the launcher, which can hash the
   111 MB file before the start; the mod checks the cheap three.
2. **Resolves each address** from its signature in the plain `.text` only (the first executable `.text`;
   never the Arxan-encrypted second one):
   - known build: one compare at the signature's place, and its operand must name the 1.9.0.0 RVA → **OK**;
   - otherwise a scan: found once and naming the same RVA → **OK**; naming another → **MOVED** (used);
     not found, or found more than once → **MISSING**;
   - an address without a signature: OK on the known build, MISSING on any other;
   - then the section check: a global or table must land in writable data, a vtable in read-only data,
     never in code; otherwise **MISSING**.
3. **Decides the features**: a feature needs all its addresses (OK or MOVED). **A feature that writes also
   needs the known build**, because the objects' field offsets (the camera's FOV copies, the player's
   offset) are only checked for 1.9.0.0: on a patched game the reads may run and the writes stay off.
4. **Says so once**: one log line for the build, one per address (`bridge: CSCamera OK at +0x4E09E80
   (signature at its place)`), one per feature (`bridge: camera write OFF: writes need the known build`), and
   the same in `rubiconvr_bridge_status.txt` next to the game, for the launcher to show later. A feature
   that is off is simply off for the run: never a crash.

On a patch: run `tools/bridge_signatures.py` on the new exe; where an address moved, find it again the way
its doc says, update the RVA in `Addresses.h` and the tool, take the new patterns, re-check the object
offsets live, then add the new build next to (or in place of) `kKnownBuild`.

## Features and availability

| Feature | Needs | Writes |
|---|---|---|
| `CameraRead` | CSCamera, its vtable, the perspective vtable | no |
| `CameraWrite` | the same | yes (known build only) |
| `PlayerRead` | WorldChrMan, its vtable, PlayerIns vtable | no |
| `BodyRead` | PlayerRead's + hkaSkeleton vtable | no |
| `MenuRead` | CSMenuMan | no |
| `CutsceneRead` | CSRemo, its vtable, CSRemoMan steps and vtable | no |
| `MovieRead` | CSMovie, its vtable, CSMovieIns vtable | no |
| `PartsRead` | those four (with `AmmoRead` and `BodyRead`) | no |
| `LookRead` | WorldChrMan, its vtable, ChrCam vtable, ChrFollowCam2 vtable | no |
| `LookWrite` | the same | yes (known build only): face-look's floats in the follow camera |
| `BodyWrite` | as `BodyRead` | yes (known build only): the arm bones in the AC's pose arrays (the VRIK body, [VRIK-V1-BUILD.md](VRIK-V1-BUILD.md)) |
| `AimRead` | WorldChrMan, its vtable, PlayerIns vtable, CSChrShootModule vtable | no |
| `ShotRead` | CSChrWeaponModule vtable, CSBulletManager, CSBulletIns vtable | no |
| `AimWrite` | as `AimRead` | yes (known build only): the four weapon slots' shot matrix and its valid byte ([SHOT-AIM.md](SHOT-AIM.md), the shoulders' [SHOULDER-AIM.md](SHOULDER-AIM.md)) |
| `ShotWrite` | WorldChrMan, PlayerIns vtable, CSBulletManager, CSBulletIns vtable (and `ShotRead`) | yes (known build only): which way a flying bullet of the player's arms goes on, never how fast, through `Swap64` ([AIM-ASSIST.md](AIM-ASSIST.md) 7) |
| `AmmoRead` | WorldChrMan, its vtable, PlayerIns vtable, CSChrWeaponModule vtable | no |
| `AmmoWrite` | the same | yes (known build only): the arm weapons' reload timer, and the two round counts of a reload started early ([RELOAD.md](RELOAD.md)) |
| `EnergyRead` | WorldChrMan, its vtable, PlayerIns vtable, CSEnergyModule vtable | no |
| `EnergyWrite` | as `EnergyRead` | yes (known build only): this frame's energy cost and its "spent" byte ([BLADE.md](BLADE.md)); the cost through `Swap32`, a compare-and-swap, because the game's threads add to the same float |
| `TargetRead` | WorldChrMan, its vtable, PlayerIns vtable, CSChrDataModule vtable | no |
| `TargetWrite` | WorldChrMan, PlayerIns vtable, CSChrDataModule vtable, the table of sides (and `TargetRead`) | yes (known build only): an enemy's AP, and at 0 its last attacker and its "is to die" bit ([BLADE.md](BLADE.md)) |
| `MoveRead` | WorldChrMan, PlayerIns vtable, the physics and movement modules' vtables | no |
| `MoveWrite` | the same | yes (known build only): a velocity asked for one frame, by the game's own two channels for it ([SWORD-PUSH.md](SWORD-PUSH.md)) |
| `EffectRead` | CSSfx manager, the two effect vtables, the matrix location's vtable | no by itself; with `on` and `way memory` in rubiconvr_sword_effect.txt an effect's clocks and its stop bit ([SWORD-EFFECT.md](SWORD-EFFECT.md)) |
| `ClockRead` | CSFlipper and its vtable | no |
| `ClockWrite` | the same | yes (known build only): the world's speed and its countdown, for a moment after a sword's kill ([KILL-SLOWMO.md](KILL-SLOWMO.md)) |

The word `weapons` in rubiconvr_sword_push.txt reads the game's weapon rows and names once (`bridge/WeaponRows.h`): two fixed places in the known
build (`+0x4E27300`, `+0x4E256D8`), without signatures, read-only.

A feature module asks `bridge::Has(Feature::CameraRead)` once at its own start and stays off when it is
false, then reads through the views (`CameraManager::Find(bridge::Mem(), bridge::Table())`) or, for a
probe that logs raw bytes, through `bridge::Mem()` with `bridge::Address(Addr::...)`. A new address goes
into the registry (with its signature and doc) before any code uses it; a new feature into `Status.h`.

## Migration

Who touches the game today, and the order to move them:

| # | Module | Today | Status |
|---|---|---|---|
| 1 | `render/NsProbe.cpp` | the camera chain and the upload-buffer reads | **done (phase 1)**: reads through `bridge::Mem()`, addresses from the registry, on only with `Has(CameraRead)` |
| 2 | `probe/CameraScan.h` | the camera addresses and layout as constants | **done (phase 1)**: the constants are now the bridge's (`rva1900`, `layout`), kept by name for camwrite |
| 3 | `render/CamWrite.cpp` | its own `TryRead`/`TryWrite` (`__try` + `VirtualQuery`), the 0x140000000 base check, the CameraScan constants, the per-camera vtable checks | **phase 2**, after the per-eye render merges: `Has(CameraWrite)`, `CameraManager`/`Camera` views, `Mem()` |
| 4 | `camwrite/` (`CamTiming.h` ...), the watcher thread | when to write | **phase 2**: the Timing layer |
| 5 | `xr/XrStereo*`, `EyeSource.h`, `StereoKeying.h`, `StereoPose.h` | the headset side of the per-eye render (poses for the camera, no game memory) | **phase 2**, with CamWrite: they reach the game only through camwrite, which moves first |
| 6 | `render/PresentHook.cpp`, `input/InputHooks.cpp`, NsProbe's hooks | hooks in system DLLs, each with its own "inside the game's exe" guard | **phase 3**: one hooks layer in the bridge over `HookTarget.h` |
| 7 | the VRIK probe (VRIK-BODIES 6), the cutscene probe (CUTSCENES 5) | not built yet | built on the bridge from the start (`PlayerRead`, `BodyRead`, `MenuRead`, `CutsceneRead`) |

Not done here: nothing runs in the game yet with the bridge on (🧪); the first run should show ten OK lines
and every feature on, with the probe's camera lines unchanged.
