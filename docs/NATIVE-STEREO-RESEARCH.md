# Native stereo for Armored Core VI: research for M2 (2026-12-21)

The owner (DESIGN 5b): "The game is only going to have one camera so we will need to add another and then
hook it up to both eyes." This note answers five questions before any M2 code: how a frame is made, where
the camera is, which way to a second eye fits this engine, what the two renders would share, and the plan
with the first live probe.

Rules as in [RE-NOTES.md](RE-NOTES.md): our own read-only static reading of `armoredcore6.exe` 1.9.0.0
(SHA-256 `e003771e…a610d6`, image base `0x140000000`, no ASLR, so `+X` below is the RVA and the address is
`0x140000000 + X`), the game not run. Tags:

- **[static]** read from the exe here with a Python string/RTTI/cross-reference scan (and private
  disassembly to read what a reference does; no listings copied here)
- **[live]** from our own M1 logs (`Game\rubiconvr*.log`, 2026-12-21) or the old project's logs
  ([PRIOR-WORK.md](PRIOR-WORK.md))
- **[public]** a public source, linked, described in our own words; claims, not facts, until a probe agrees
- **[Genkō]** method or pitfall from Genkō's `docs/NATIVE-STEREO.md` (MIT, same author), Part B
- **[guess]** inferred, to confirm live

Arxan and EAC are only noted where they make a choice risky; how they work is not looked at.

---

## 0. The short answer

- **The camera is found statically, and it is the same shape the Elden Ring community documents.** The
  `CSCamera` singleton's pointer lives at **`+0x4E09E80`** (`.data`); the object (0x40 bytes) holds four
  perspective cameras (0x130 bytes each) at +0x08/+0x10/+0x18/+0x20, each with a 4x4 camera matrix at
  +0x10, initialised to identity by the base constructor [static]. FOV, aspect, near and far are found
  live by the first probe. Reading and writing these is data only: no code patch.
- **The engine splits the frame into a game-thread "draw step" and a separate `GXRenderThread`** that turns
  display lists into D3D12 work [static]. So the render half is separable in principle (Genkō's way B), but
  re-running it means calling or hooking code inside the exe, where Arxan's stubs sit between the game's
  functions [static]. That is the risk to measure first, with one harmless hook, before building on it.
- **Recommended route: B, staged.** Probe (D3D12 + camera reads, no exe code touched) → data-only camera
  writes per eye → a one-hook Arxan tolerance test → the second render by re-running the draw step with the
  clock held. A data-only fall-back ("paired frames", section 3c) is kept as plan C. Way A (an extra view)
  has real leads (a sub-camera, planar reflections, cube captures, the garage preview) but none is a full
  main view with lighting and TAA.

## 1. The frame, seen from outside

### What is known

| Fact | Tag |
|---|---|
| D3D12 on the system runtime (no Agility SDK); factory via `CreateDXGIFactory(1)` | [static] RE-NOTES 3, 5 |
| Swap chain made by the legacy `IDXGIFactory::CreateSwapChain`, 3 buffers, `R8G8B8A8_UNORM` (28), flip-discard, windowed; back buffers at the game's resolution setting, not the window's | [live] M1 log 19:14:01.580, PRIOR-WORK 2 |
| **One DIRECT present queue** (priority 0); 120 presents/s at 1280x720 in menus with the 120 cap | [live] M1 log |
| Scene depth **reversed-Z**, DSV format 20 (`D32_FLOAT_S8X24_UINT`) at frame size; depth targets rebuilt on leaving the title; in missions the old "last DSV" pick read empty | [live] PRIOR-WORK 2 |
| `GXRenderThread`: a named thread created by the GX layer (name string `+0x3E75BB8`, used at the thread creation near `+0x24A0A7C`) | [static] |
| `GXDrawSystem` (`..\Source\Base\System\GXDrawSystem.cpp`, `+0x3E3B7B8`) with a Begin/End bracket ("GXDrawSystem::Begin~End", `+0x3E6C2F0`) and timers `m_gxDrawSystemBeginPreDlTime`, `…BeginPostDlTime`, `…EndPreDlTime`, `…EndPostDlTime`, `…PresentPreDlTime`, `…PresentDlTime` (`+0x3B76CC6` on) | [static] |
| Game-thread steps: `CSGraphicsStep::STEP_BeginDrawStep` and `CSGraphicsStep::STEP_WaitFinishDrawStep` (names at `+0x3A67F30`, `+0x3A67FB0`, used at `+0x1CB27A`, `+0x1CB2B2`), and a `CSDrawStep` with Init/Update/Finish (`+0x3A653F0`, used at `+0x1CAFC5`, `+0x12913DA`); `MoveMapStep::STEP_CreateDrawPlan` | [static] |
| `GXCommandAllocator.cpp` (`+0x3FA4940`): the engine pools its own command allocators | [static] |
| Engine: Dantelion2/FD4 (the Elden Ring/Sekiro family) | [static] PRIOR-WORK 2, [public] RESEARCH-AC6 3 |

**Reading [guess, to check live]:** "Dl" is a display list. The game thread runs the frame's steps; the
graphics step *begins* a draw step (which builds the frame's display lists from the scene and camera) and
later *waits* for it to finish; `GXRenderThread` turns display lists into D3D12 command lists and submits
them, then presents. So the CPU side is pipelined: the game may simulate frame N+1 while the draw step and
render thread work on N. This matches what Elden Ring modders describe (a render thread one frame behind
the game) [public, general; no first-hand source found worth citing as fact].

### What a frame should look like on the queue, and how to tell the passes apart

All of this is measurable from our system-DLL hooks (D3D12 command-list and queue vtables, as the old
project did; nothing in the exe):

| Pass | Marker in D3D12 calls [guess, the probe decides] |
|---|---|
| Shadows | DSV-only render passes (no RTV), square depth targets: a `CascadedShadowAtlas` (`+0x3E45090`) and cached maps (`CacheShadowMap[%d]` `+0x3E61448`, `CacheRenderShadowMap` `+0x3E61470`); viewports that are tiles of one big texture |
| Main view (G-buffer/forward) | several RTVs plus the reversed-Z DSV at render size (1280x720 or the dynamic-resolution size: `Performance.IsEnableDynamicResolution` `+0x3B5CD60`) |
| Lighting, volumetrics, SSAO | compute dispatches reading that depth; `GXViewSpaceShadowVolume_*` shaders with `…Reproj` variants (`+0x3FB5D90` on): these reproject last frame's result, i.e. temporal |
| TAA | `TempAA.ppo`, `TempAAFirstFrame.ppo`, `DilateMotionVector.ppo`, `StencilAndMotionVectorPreprocess.ppo` (`+0x3E600A8` on), two history copies `TempAA Copy Buff[0]/[1]` (`+0x3E60770`) |
| Post, tone map, HUD | full-size passes to the back buffer's size; Scaleform for menus and HUD |
| Present | `Present` on the DIRECT queue |

### Propose: what the first probe logs (read-only)

For **one burst of 3 frames** in each of: title, garage, a mission in combat (a debug key or a file
`ns_probe.txt` arms it), and a 10 s summary otherwise:

1. **Queue level:** per `ExecuteCommandLists`: queue (type, priority), list count, the thread id (is it
   always `GXRenderThread`'s?), time since the last Present; fences signalled/waited per queue. Count of
   compute and copy queues the game makes (`CreateCommandQueue`).
2. **Per command list** (hook `OMSetRenderTargets`, `ClearDepthStencilView`, `ClearRenderTargetView`,
   `RSSetViewports`, `Draw*`/`Dispatch`, `ResourceBarrier`, `BeginRenderPass` if used): a compact pass
   record: RTV formats and sizes, DSV format/size, clear values (depth clear 0 = reversed-Z), viewport
   rects, draw and dispatch counts. Group consecutive draws with the same targets into one "pass" line.
3. **Constant buffers:** on `SetGraphicsRootConstantBufferView` / `SetComputeRootConstantBufferView` and
   CBV creation, note GPU VAs; for upload-heap buffers (mapped once, CPU-visible), read the first 1 KB of
   each distinct CB used by the main pass and search it for **4x4 float matrices**: a perspective
   projection with reversed-Z shape (P23 or P32 = ±1, P22 near 0, P00/P11 = 1/tan of the game's FOV), a
   view matrix (orthonormal 3x3 rows), and a pair that differs by sub-pixel offsets in P20/P21 frame to
   frame (TAA jitter). Log the CB's GPU VA, offset and the matrices found.
4. **Camera (data read only, from our own thread at Present):** `[0x144E09E80]` → CSCamera; its four
   perspective-camera pointers; for each, the 4x4 at +0x10 (our static reading: the base constructor's
   identity), and a scan of the object's first 0x130 bytes for floats that look like a vertical FOV
   (0.5..2.5 rad), an aspect (1.0..3.0), a near plane (0.01..1) and a far plane (>100): the camera's other
   fields are found live, not taken from elsewhere. Then compare with the CB matrices from 3: the inverse of
   one should match the other's view part, and FOV/aspect/near/far should build the projection found.
5. **Pacing:** game presents/s, `ExecuteCommandLists` per present, time from the main pass's first draw
   to Present (how long the GPU half is), and the headset's rate (already logged).

Go: the main pass, its depth and its projection CB are identified in all three scenes and the camera read
agrees with the CB. No-go: the matrices are not in readable upload memory (then read them from the
camera objects only, and build our own projection).

## 2. The camera

### Found here [static]

| What | Where | How it was found |
|---|---|---|
| `CSCamera` singleton pointer | **`+0x4E09E80`** (`.data`) | written by the creator `+0x6F1910` after allocating 0x40 bytes and calling the constructor; tested for null before |
| `CSCamera` constructor | `+0x6EF070`; vtable `+0x37D4200` | zeroes +0x08..+0x30, then allocates **four 0x130-byte objects** into +0x08, +0x10, +0x18, +0x20 |
| Perspective camera constructor | `+0x128FB70`; vtable `+0x38D7050` | calls the base constructor, then sets six small interpolator blocks at +0x50, +0x74, +0x98, +0xBC, +0xE0, +0x104 |
| Base camera constructor | `+0x128D2E0`; vtable `+0x38D7030` | writes an **identity 4x4 at +0x10..+0x4F** |
| Class name strings | `CSCamera` `+0x37D40E8`, `CSCameraStep` (+`STEP_Init/Update/Finish`) `+0x37D4270`, `CSCam` `+0x3A64B48`, `ChrCam` `+0x37C7368`, `ChrFollowCamACV` `+0x37D2E78` (the AC's follow camera), `CSDebugCamPad` | reflection registrations (`+0x1BD175`, `+0x6EF03A`) |
| Camera params (regulation) | `LockCamParam` `+0x3B000E0`, `CameraFadeParam` `+0x3B01158`, `DirectionCameraParam`, `SubWindowCamParam` `+0x3AFDFE8`, `GarageCameraAnimParam` | UTF-16 names |
| Debug labels that name fields | `FovY`/`FovX` in degrees, `camRot`, `nextCamMtx.row[0..3]`, `lockCamParamIdCur`, `CamDist`, `CamFadePlayerModelTargetAlpha`, `CamFadePlayerFadeDist`, `stepBackFovYCur` (`+0x37C9E4E` on) | the follow camera's debug view |
| The AC fading itself near the camera | `CamFade…` labels above; `g_GX_DisableCameraFade` `+0x3E6DF58`, `g_GX_CameraFadeParamId`, `Camera (Dither) Fade Enable` | M3's "hide the head" has an engine switch to look at |
| Garage camera FOV option | `Garage.Cam.Fov` `+0x3B5B770` (used at `+0x17208CC`) | a config name |
| Projection helpers | only Scaleform's `PerspectiveOffCenterLH/RH` (the menu renderer's own math) | not the scene's |

- **No RTTI for game classes:** 1 972 type descriptors, almost all Havok, Wwise, Scaleform and `std`; game
  classes (`CS…`) show up only inside template names [static]. Class names come from the engine's own
  reflection strings instead.
- The old anchors `SetCameraEmuSwingSpeedH/V` are at **`+0x3790FD0` / `+0x37911A0`** (the old notes'
  `0x37901d0`/`0x37903a0` were file offsets, 0xE00 lower) and are used only in a table at `+0x1B8084`..,
  [guess] a script command list for AI/events: **not a lead to the matrices**.
- `Game.AreaTime.IngameTimeScale` (`+0x3B5E668`) names an in-game time scale [static]; the archived
  `ac6-freecam` also scaled game time [public]. Relevant to holding the clock (section 3).
- Code near the camera constructor jumps into the second, high-entropy `.text` (e.g. from `+0x6EF011`
  into `+0x5CFF97C`) [static]: Arxan's code is interleaved with the camera code. A patch there is risky;
  reading the objects is not.

### Public descriptions [public]

- A public Rust library of Elden Ring structures was consulted and is **not used here**: its licence is
  an "MIT NON-AI" variant that forbids machine-learning use, outside this project's MIT/BSD/Apache rule
  (2026-12-21). The camera's fields (the mask, FOV, aspect, near and far) are found live by the probe
  instead; what's above is our own reading of the exe. [guess] the first of the four cameras is the one the
  frame is drawn from.
- FOV mods for Elden Ring change the FOV in memory at run time as a percentage
  ([EldenRingFpsUnlockAndMore](https://github.com/uberhalit/EldenRingFpsUnlockAndMore)); AC6's
  Camera-Adjust offers an FOV multiplier, and static FOV/first-person mods edit camera params in
  `regulation.bin` ([RESEARCH-AC6 3-4](RESEARCH-AC6.md)). None documents a view or projection matrix.
- The FP-camera mods report the camera **falling back to third person after some actions** and **no
  model fade-out** [public, RESEARCH-AC6 4]: scripted camera modes overwrite the camera each frame, so our
  write must come after the game's own update (or be re-applied where the frame reads it).

### How to get the live view and projection (probe step 4)

1. Follow `[0x144E09E80]` → camera 1 → matrix at +0x10 (camera-to-world) and FOV/aspect/near/far. Check:
   rows 0-2 orthonormal; row 3 near the AC; FOV in radians around the game's ~60-70°; near ~0.1, far
   ~2000 (the old depth reading's values [live]).
2. Match against the main pass's constant buffers (1, item 3): the CB's view should be this matrix's
   inverse; its projection should be reversed-Z from the same FOV, aspect and near/far, plus jitter.
3. Whichever is right, the **written** side is the camera object (data), and the projection's asymmetric
   per-eye frustum needs either FOV/aspect widened to cover both eyes (Genkō's first gate) or a written CB
   projection (later; see 4, item 1).

## 3. Ways to the second eye

### 3a. Way A: an extra view in the same frame

The engine does render more than one view [static]: shadow cascades and cached shadow maps, a
**`SYSTEX_SUBCAMERA`** texture (`+0x3AE2190`, used at `+0x151B388`) with a `SubWindowCamParam` (a
picture-in-picture camera), **planar reflections** (`PlanarReflection`; `Cutscene.IsCutsceneUsePlanarReflection`
`+0x3B5B720`), **cube captures** (`CubeCameraCB` `+0x3E5D158`), and the garage's model renders
(`CSMenuModelRend`, `CSMenuAsmModelRend`). The sub-camera is the closest to "another scene view", but
[guess] it is a reduced pass (no full lighting/volumetrics/TAA chain) at a small size, and turning it into a
full-quality right eye means re-plumbing render passes in code. **Not the first choice**; worth one look in
the probe (what the sub-camera pass draws, when it runs: a mission feature or menus only).

### 3b. Way B: run the render half twice (Genkō's Part B)

Genkō ran the tick's render half a second time after frame end, with the clock frozen, the camera moved
and every shared state handled (B1-B13) [Genkō]. Here the render half is visibly separable:
`CSGraphicsStep::STEP_BeginDrawStep` → `CSDrawStep` → `STEP_WaitFinishDrawStep`, then `GXRenderThread`
[static]. The second render would be: after the first draw step's wait, set the camera to the right eye,
start the draw step again (same frame id, clock held), let the render thread submit it, then restore.

- **Pro:** both eyes from one game moment, full renderer, one tick per pair (exactly 5b).
- **Con, and the deciding risk:** it needs code in the exe to be called at the right time (a hook at the
  wait's return, or a call of the step's update from our code). Calling the game's own functions does not
  change its bytes; an **inline hook does**, and Arxan's stubs are interleaved with game code [static].
  Hooks in our system-DLL layer can see the *render thread's* work (D3D12) but cannot start a second draw
  step on the *game thread* without some foothold.
- Footholds that keep the exe's code bytes unchanged [guess, to test in order]: (1) a hardware breakpoint
  (debug registers on the game thread, handled by our vectored handler) at the return of the wait; (2) a
  vtable slot swap in a **writable data** table, if the step's vtable or a step-task list lives in `.data`
  (the step names suggest an FD4 step-task object with a function table; most vtables are in `.rdata`,
  read-only, and changing their protection is itself a change Arxan may check); (3) a single inline hook
  as a controlled test, behind a switch, run for 30 minutes to see whether anything breaks late.

### 3c. Plan C: paired frames with the clock held (data only)

Let the game render two ordinary frames per headset frame: the left eye with time moving, the right eye
with the game's time scale written to 0 (`IngameTimeScale` or the frame delta), the camera written per eye
from our thread, and our Present hook keying each image to its eye by the frame's id. No code in the exe is
touched at all. Costs: the simulation step still runs twice (CPU), the game's 120 fps cap limits pairs to
60/s unless a data value sets the cap, TAA history alternates between eyes (needs per-eye history swap on
the GPU side, 4 item 2), and anything not scaled by that time value (animation, particles, physics
substeps) may still move between the eyes [guess]. It is close to alternate-eye rendering in pacing and
is **a fall-back, not the goal** (5b: AER only as a developer switch); it is listed because it needs no
foothold and can test the per-eye camera write and the stereo image early.

### Verdict

**B**, with the Arxan question answered by the first hook test before any design depends on it; **C** as
the fall-back if no foothold survives; **A** only if the probe shows the sub-camera is a full scene view.

## 4. The shared state list (DESIGN 5b items 1-9) for this engine

| # | Item | What is known here | Tag |
|---|---|---|---|
| 1 | Per-eye camera and projection | Camera object found (2). Projection built from FOV/aspect/near/far somewhere in GX; the off-axis frustum must go either into the CB projection (written at the draw step or in our D3D12 hook before the main pass) or be approximated by a widened symmetric FOV first | [static]+[guess] |
| 2 | Temporal history | Own TAA (`TempAA*`, jitter `JitterCount`, `TempAA Auto Jitter`), **motion vectors exist** (`DilateMotionVector`, `StencilAndMotionVectorPreprocess`), two history copies `TempAA Copy Buff[0]/[1]`, a `TempAAFirstFrame` reset path; `…Reproj` shadow volume passes; `FogVolumeUpscaling`. Each eye needs its own history: swap the history textures per eye in our D3D12 hooks, or keep the previous-camera values per eye as Genkō did (B5 step 5). The motion vectors are also FSR's input (5d) | [static] |
| 3 | CPU-written buffers | Unknown until the probe lists upload-heap CBs and how they are ring-buffered (per frame index vs per draw step); Genkō's fix was each render's own copies or a fence wait (B11-B12-A) | [Genkō]+[guess] |
| 4 | Shadows | Cascaded atlas with cascade distances and fade, plus **cached static shadow maps** (`Draw.StaticShadowCacheCascadeMask`, `CacheShadowMap[%d]`): a cache helps (static casters drawn once), but the fit to the camera must be done once per pair (left eye or both), as Genkō's B10 found | [static]+[Genkō] |
| 5 | Culling, occlusion | Frustum culling with an epsilon (`View Frustum Culling Epsilon`), an occlusion graph (`MSPOcclusionGraph…`), a debug `DispCullCamFrustum`. Cull from a frustum covering both eyes first (Genkō B3/B12-E) | [static]+[Genkō] |
| 6 | Things built from the camera's position | Camera dither fade (the AC fades when the camera is close: matters doubly in first person), sfx distance (`DrawStep_SfxCalCamDist`), "Light/Geometry Follow Camera", lens/vignette FOV dependence | [static] |
| 7 | Skinning and animation ready | Havok animation; skinning on GPU [guess]; the second draw step must run after the first's skinning is final (or reuse it) | [guess] |
| 8 | Pacing and keying | One DIRECT queue, Present per frame [live]; key each image by a frame id we stamp at the draw step or at our camera write, never by Present order (Genkō B12-C) | [live]+[Genkō] |
| 9 | No silent fall-back | As Genkō B8: if the second render cannot run, the log, the headset and the launcher say so; plan C only as a labelled developer mode | [Genkō] |

Also from the old project: the mission's depth target was not the "most recent DSV" [live]; dynamic
resolution may change the main pass's viewport inside a fixed-size target (the eye copy must use the
viewport, not the texture size) [static name + guess].

## 5. The M2 plan

Each step ends with a go/no-go in the log; the coordinator runs the live tests.

| Step | What | Touches the exe? | Go | No-go → |
|---|---|---|---|---|
| **P1 probe** | Section 1's log (queues, passes, CBs, camera reads), title/garage/mission | No (D3D12 vtables in system DLLs; reads only) | Main pass, depth, projection CB and camera 1 identified; camera matrix inverse ≈ CB view to 1e-3 | Camera 1 not the drawn one → log all four and the mask; CB not readable → camera-only path |
| **P2 camera write** | Write camera 1's matrix (head offset, then a fixed 6.4 cm sideways shift) and FOV from our thread right before the draw step reads it; find when the game overwrites it (log the value at our write and at the next main pass) | Data only | The image moves by exactly the shift, stable for 60 s in a mission and in the garage | The game overwrites after our write → write from the D3D12 side into the CB instead, or find the step that copies camera 1 |
| **P3 Arxan foothold test** | One harmless foothold at the draw step's wait return (debug register first; one inline hook second), counting calls only | Yes, minimal, behind a switch | 30 min of missions, menus, loading: no crash, no stutter, counts = frames | Inline hook breaks late → foothold (1) only, or plan C |
| **P4 second render, same camera** | Re-run the draw step once per frame with the clock held, same camera (Genkō's first gate) | Through the P3 foothold | Two submissions per frame, picture unchanged, frame time logged | Faults in a named call → log it, off for the run |
| **P5 the right eye** | Second render with the right eye's camera; both images to OpenXR keyed by frame id; symmetric widened frustum first | Data + foothold | Fuses in the headset (owner), no doubling at 2-30 m | Doubling → culling/occlusion (4 item 5) |
| **P6 shared state** | Items 2-6 of section 4 one by one, each with its own switch and log line (Genkō's order: history, buffers, shadows, culling, camera-built effects) | As needed | No flicker or ghosting on shadows, TAA, fog, sfx | — |
| **P7 off-axis and FSR** | Per-eye off-axis projection; FSR 3.1/4 per eye from the game's own motion vectors and depth (5d) | — | Sharp, aligned eyes; FSR history per eye | Spatial FSR until the vectors are right |

### What the first probe build should log (P1, read-only)

- Startup: queues the game creates (type, priority), the swap chain, the camera pointer chain
  `[0x144E09E80]` → four cameras (null or not).
- Per armed burst of 3 frames (title, garage, mission): per `ExecuteCommandLists` (queue, thread id, list
  count, ms since Present); per command list a pass summary (RTV/DSV formats and sizes, clear values,
  viewports, draw/dispatch counts); for the main pass's root CBVs on upload heaps, the matrices found
  (perspective with reversed-Z shape, view, jitter between frames), with their GPU VA and offset.
- Per frame in the burst: each camera's matrix and FOV/aspect/near/far; the camera mask; the best match
  between camera 1 and the CB view (error), and the FOV the CB projection implies.
- Every 10 s: presents/s, lists per present, the main pass's GPU-side span, whether `GXRenderThread`
  (by its thread name) is the only submitter.
- Nothing written, no exe code touched; a switch file arms it, as Genkō's `probe` word did (B4).

### Risks

- **Arxan:** the second render needs a foothold in the exe; a hook may crash late and far away. Mitigation:
  P3 before any design depends on it; data-only paths first; plan C as the floor.
- **Render-thread timing:** the draw step and `GXRenderThread` run behind the game thread [guess]; a
  camera write at the wrong moment lands in the wrong frame (eyes swapped or a frame late). Key by frame id
  (4 item 8) and log the frame the CB actually carried.
- **CPU cost:** a second draw step on the game thread; AC6's 120 cap and fast camera mean 90 Hz pairs need
  both renders under ~11 ms. The headset rate is never lowered (DESIGN 5b); render size and FSR carry it.
- **Scripted cameras** overwrite camera 1 (third-person fall-back reported by FP mods) [public].
- **Dynamic resolution and the title's depth rebuild** move targets under the probe [static/live].
- **Updates:** the exe is pinned by hash; every address above is a starting point for signatures.

Sources: [EldenRingFpsUnlockAndMore](https://github.com/uberhalit/EldenRingFpsUnlockAndMore)
(FOV changed in memory), [ac6-freecam](https://github.com/vswarte/ac6-freecam) and the Nexus camera/FP
mods via [RESEARCH-AC6.md](RESEARCH-AC6.md) sections 3-4; Genkō `docs/NATIVE-STEREO.md` Part B (B1-B13).

## 6. P2: the first camera write (2026-12-21)

### The camera, from the probe's live log [live]

From run6 (`rubiconvr_ns_probe.log`, title, garage and two missions; our own logs):

| Field | What the log shows | Reading |
|---|---|---|
| `[0x144E09E80]` → CSCamera, vtable `0x1437D4200` | the same object all session | as the static reading |
| cam0, cam1, cam3 (+0x08, +0x10, +0x20) | bit-identical matrices every frame, moving in the garage and missions | the game camera and its copies; which one the draw step reads is what P2 tests |
| cam2 (+0x18) | identity, lens 0.75049, near 1, far 5e5 | unused in play |
| +0x10..+0x4F | rows: right (-0.490, 0, -0.872), up (-0.094, 0.994, 0.053), forward (0.867, 0.108, -0.487), position (-17.48, 3.31, 12.52), w column 0,0,0,1 | **row-vector world matrix, rows right / up / forward / position; right × up = forward with +Y up: DirectX's left-handed frame; units look like metres** |
| +0x54 +0x58 +0x5C +0x6C +0x70 | 0.48869 garage (28°), 0.7854 missions (45°), 0.75049 title (43°) | **vertical FOV in radians** (16:9 at 45° vertical is 74° horizontal); five copies in the interpolator block at +0x50 (current / target / start ... [guess]) |
| +0x78 +0x7C +0x80 +0x90 +0x94 | 1.7778 | aspect, the block at +0x74 |
| +0x9C +0xA0 +0xA4 +0xB4 +0xB8 | 0.1 (1 in the title) | near plane, the block at +0x98 |
| +0xC0 +0xC4 +0xD8 +0xDC | 10000 (5e5 in the title) | far plane, the block at +0xBC |

The pattern in each 0x24-byte block (the constructor's six interpolators): values at +4, +8, +0xC, +0x1C,
+0x20. Which copy the renderer reads is not known: P2's FOV test writes all five by default and can write
any subset (`fovfields`).

### What P2 does (render/CamWrite.h, src/camwrite/)

Data writes only, into the perspective cameras (heap objects), each checked by its vtable before every
write; the pointer chain re-read every pass; nothing in the exe's code. Two switch files next to the exe,
both absent by default:

- `rubiconvr_cam_test.txt`: `offset x y z` (metres along the camera's right/up/forward), `yaw deg` (about
  world up, positive right), `fov rad`, `fovfields`, `cams`, `timing`, `window` (camwrite/CamConfig.h).
- `rubiconvr_cam_head.txt`: the head-tracked camera: game position + the head's movement since head mode
  began (in the game camera's yaw frame, `scale`), orientation = the game camera's yaw × the head's
  rotation; the game's pitch and roll are dropped, its FOV kept.

Timing points, all ours: `thread` (a watcher thread at highest priority polls the matrices and writes
right after it sees the game's write; `window N` makes it sleep between expected writes), `present` (our
Present hook), `main` (the game thread's first ExecuteCommandLists on the present queue in a frame: our
hook runs on the game's own thread there), `gx` (GXRenderThread's first ExecuteCommandLists, expected too
late). Every second the log says when the game wrote (ms after Present), how long ours took after it, when
the game thread and the render thread began their GPU work, and in how many frames our matrix was still in
place when the render thread began (camwrite/CamTiming.h: in time / overwritten / late / no write).

What it cannot tell by itself: whether the frame was DRAWN from our value. The draw step reads the camera
on the game thread before GXRenderThread runs [guess]; "held at the render thread's start" is a proxy. The
headset decides: a steady shifted view = the write is read; flicker between two views = some frames take
the game's value; no change = the drawn camera is elsewhere (a copy made before our write, or another
object) → next: find the copy (a data search for the matrix after CameraStep) or write the CB side.
