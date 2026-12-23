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

## 7. P3: the first real stereo image, alternate-eye rendering (2026-12-21)

P2 proved that the write lands: the watcher wrote cams 0, 1 and 3 right after the game's own write (about 7 ms
after Present), and our camera held on 120 of 120 frames. Offsets, yaw, FOV and the head all showed on screen
with no flicker [live, run8]. P3 uses that same write to draw the eyes in turn. It is a **prototype of the
headset path** (capture, keying, FOV, layer), the labelled developer mode that DESIGN 5b allows. It is not
the goal: the goal is same-frame stereo (section 8), which reuses everything here except the alternation.
Switch: `rubiconvr_stereo.txt` next to the game (camwrite/StereoConfig.h). Without that file nothing
changes.

### 7a. Tagging and pairing (xr/AerTag.h, render/CamWrite.cpp, xr/GameEyeSource.cpp)

- **Frame k** is the stretch between Present k and Present k+1 (our Present hook counts them). When the
  watcher sees the game write its camera in frame k, it writes ALL live cameras for one eye: the other eye
  from the last frame it wrote (the left eye first). The eye never changes within a frame. A camera is never
  rewritten between game writes. The lens fields are kept at the frame's values whenever the game touches
  them.
- The eye's camera is the game camera's yaw frame plus the eye's pose in LOCAL, taken relative to the head
  pose at the start. That pose holds the head's movement, that eye's own offset from the head (±29.9 mm on
  run8's Quest 3) and the eye's rotation. The game's own pitch is dropped, as in P2's head mode.
- Each write goes into a **write log**: the frame, the eye, the eye's pose in LOCAL, the FOV the image covers,
  and the headset frame the pose came from. That record is the tag. The watcher knows what it wrote, and
  nothing is inferred from parity.
- **Lag**: the image presented at Present j was drawn from the camera of frame j − lag. The default is **2**.
  The reasoning: the game thread writes the camera in frame k (+7 ms), and the draw step builds display lists
  after that write. GXRenderThread makes D3D12 work in frame k+1: its first submit comes +0.5 ms after
  Present in the garage and +6.5 ms in missions [live, run8]. Both are before the next camera write, so it
  is drawing the previous camera. It then presents at Present k+2. This is inferred from the timing and
  still needs verifying. `lag N` overrides it, and `check on` proves it (7e).
- At each Present the tag is looked up:
  - **ok**: the frame has its own record.
  - **carried**: the frame had no game write, so the camera keeps the newest earlier record, up to 3 frames
    back.
  - **mismatch**: two eyes were written in one frame, a write failed, or no pose was there. The image goes to
    no eye.
  Each outcome is counted every second.
- **Copy and pairing:**
  - The image is copied on the game's present queue into that eye's ring: 4 slots per eye, following M1's
    ring rules. The game never waits. If no slot is free, the image is skipped and counted.
  - The XR thread pairs the newest finished image of each eye. The two come from different game frames.
  - **Each eye is submitted with its own image's pose and FOV**, so the compositor reprojects each image from
    where it was drawn.
  - With no new pair for 300 ms (menus and loading, where the camera is not written), the layer is dropped and
    M1's flat screen shows. Both transitions are logged.

### 7b. FOV and aspect (xr/EyeFrustum.h)

The game camera takes one vertical FOV and an aspect, so it always draws a symmetric frustum. Run8's eyes
are asymmetric: the left eye sees 54° out, 40° in, 44° up and 55° down, and the right eye is the mirror.

The decision is **one symmetric frustum that covers both eyes**, using the largest tangent on each axis:
- That is ±54° × ±55°: **FOV fields 1.920 rad (110°)** and **aspect fields 0.964**.
- Both are written with the matrix every frame and are the same for both eyes. The lens never alternates,
  so nothing that depends on it jumps between frames.
- For each eye, the projection layer gets the frustum the image actually covers (`fov` = ±54° × ±55°), not
  the eye's own FOV. The compositor maps each pixel where it belongs, so nothing is stretched. The outer
  parts of the image fall outside the eye's view.

Nobody knows yet whether the game builds its projection from the aspect fields (P2 tested FOV only).
- `aspect on` (the default) assumes it does.
- If the game ignores them, the image covers 110° vertically at the window's 16:9, which is ±68.5° across,
  while the layer says ±54°. Everything then looks squeezed sideways by about 1.8× in both eyes.
- In that case set `aspect off`: the aspect fields are left alone, and the layer is told ±68.5°. The
  vertical FOV is the same either way, because the vertical need is the larger one.

**What each eye gets** (eye_frustum_selftest, with run8's numbers):

| | Across | Up and down |
|---|---|---|
| Game image (capped at the monitor) | 2560 px | 1440 px |
| Game pixels per degree at the centre, `aspect on` | 16.2 px/deg | 8.8 px/deg (the pixels are tall: 16:9 image, 0.96:1 frustum) |
| Headset's own density | ≈21 px/deg | ≈21 px/deg |
| Share of the headset's density | about 77 % | about 42 % |

- The eye's own view holds about **2060 × 1207** game pixels, which is 67 % of the image. The headset's eye
  image is 2688 × 2880.
- Each eye gets 60 new images per second.
- With `aspect off` the pixels are square at 8.8 px/deg, and the eye's view holds about 1117 × 1207.

The fix for resolution is per-eye targets: each eye is rendered into the mod's own off-screen texture at
the headset's size. Section 8 gives each eye its own targets anyway. FSR per eye (DESIGN 5d) can then
upscale from the game's own motion vectors and depth.

Also from 7b: the HUD is in the back buffer, drawn at the same pixel in both eyes. It therefore sits at
infinity and conflicts with anything nearer. The fix is to capture the scene before the UI pass and put
the HUD on its own flat quad (DESIGN).

### 7c. Shared state: TAA, motion vectors, motion blur

Every frame the camera jumps by the IPD (60 mm) between the eyes. Anything that blends a frame with the
last one is now blending in the other eye's image.

- **TAA**: `TempAA.ppo` with two history copies `TempAA Copy Buff[0]/[1]` [static]. The projection jitter was
  not found in readable constant buffers (the probe logged "projection NOT FOUND") [live, run6].
- **Motion vectors** [live, run6 burst 4, a mission]: the classic velocity buffer, built twice per frame:
  - An `RG16F` 2560 × 1440 target is filled by one full-screen draw without depth: the camera's motion,
    worked out from depth and the previous view-projection.
  - The moving objects are then drawn over it with depth (30 and 24 instanced draws).

  With alternating eyes, the camera-motion part says the whole scene moved 60 mm every frame. TAA then
  reprojects the other eye's history by that amount, so near objects ghost or double and distant ones blur.
- **Motion blur** reads the same vectors, so it smears every frame by the IPD.
- Also temporal [static]: the `…Reproj` shadow-volume passes, the volumetric fog upscaling, and likely SSAO.

**The test switch** is the game's own settings file:
- `gamesetting Antialiasing OFF` and `gamesetting MotionBlur OFF` lines in `rubiconvr_stereo.txt` are written
  into `%APPDATA%\ArmoredCore6\GraphicsConfig.xml` by the launcher before the start, after a backup.
- To undo: `--restore-graphics` puts the first backup back. Or write the old values back the same way: the
  owner's file has `HIGH` for both.
- The mod logs the file's values when stereo turns on, and warns if TAA or motion blur is on.
- [To verify] that `OFF` is the value the game writes for "off"; its ray-tracing setting uses `DISABLE`
  instead. If the game resets an unknown value, set it once in the game's menu and copy the value it writes.

**The fix**: per-eye history (8c, step 4). Same-frame stereo needs it as well, so this work is not lost.
Turning TAA and motion blur off is the floor.

### 7d. Pacing

- **The rates:**
  - The game runs at its cap of 120 presents/s, so each eye gets 60 new images per second.
  - The headset at 90 Hz always submits the newest pair. Usually one image is one game frame newer than the
    other ("skew" 1).
  - The headset's own rate is never touched: the game's thread never waits on it, and it never waits on the
    game.
- **The once-a-second log** ("xr eyes: per second") counts:
  - presents;
  - images per eye;
  - presents that went to no eye, by reason (no write, too early);
  - **mismatches** (two eyes in a frame, or the game's own camera);
  - the same eye twice in a row;
  - no free slot;
  - new pairs and their skew;
  - each image's age from its Present to the headset frame that first shows it.
- **Expected values:** about 60 + 60 images, 0 mismatches, 0 same-eye repeats, about 90 new pairs, skew 1,
  and an age of about 5-10 ms (half a headset frame plus the copy).
- **The camera's own line** ("cam: stereo") counts the frames written per eye and the lens written.
- **Latency** from the pose to the photons is about 30 ms in all: about 7 ms to the write, plus 2 Presents
  (the lag), plus the age above. The compositor's reprojection from each image's own pose covers head
  rotation over that time.

### 7e. The first headset test

`Game\rubiconvr_stereo.txt`:

```
lag 2
check on
gamesetting Antialiasing OFF
gamesetting MotionBlur OFF
```

Start from the launcher and go to the garage or a mission. Close one eye at a time.

| What you see | What it means / what to do |
|---|---|
| The RIGHT eye's picture is smaller (it is drawn wider) and the left eye's is normal | The lag is right. Set `check off` (the file is re-read live): the world should show depth, steady, with no doubling, and should stay in place as you turn your head |
| The LEFT eye's picture is smaller | The lag is one off: set `lag 1` or `lag 3`, live |
| Both eyes flicker between sizes | The lag is not constant. The log's mismatch counts, "same eye twice" counts and per-frame write times say why |
| Everything looks squeezed sideways (thin and tall) | The game ignores the aspect fields: set `aspect off` |
| Depth is inside out (near things look far) | The eyes are swapped (report it) |
| Ghosting or smearing on edges as you move your head | TAA or motion blur is still on (see the log line "the game's settings") |
| The flat screen shows in menus and loading | Expected (no camera there) |

## 8. Same-frame native stereo: the build plan (after P3)

The owner's target (DESIGN 5b, again on 2026-12-21: "two images rendered at the same time in each eye"):
every game tick renders BOTH eyes, from the same game moment, each eye into its own image. Arxan rules out
any change to the exe's code. Everything below is data written into game memory, plus hooks in the D3D12
runtime (D3D12Core.dll / dxgi.dll), which is where the M1, P1 and P2 hooks already live.

### 8.0 The two lanes, weighed against Genkō's (credit: Genkō: Fallen Tsushima, endynamoo/tsushimavr, MIT, same author, `docs/NATIVE-STEREO.md` part B and `src/game/Stereo*.h` on test/beta)

Genkō renders both eyes in one tick by **running the engine's render half a second time** after the
tick's frame end, with the clock frozen and the right eye folded into the view-projection (B1-B5). It
could hook its exe. It then spent B7 to B13 on what that second CPU pass got wrong:
- the sun's cascades fitted again per eye, so the leaf shadows flickered (B9, B10: `cascades=left`,
  `shadow_maps=left`);
- the CPU-written buffers rewritten before the GPU had drawn the first eye (B11 `gpu_wait`, B12-A own
  streams);
- skinning not ready (B11 `skin_wait`);
- the job scheduler's counts after the flip (B5 step 1);
- one TAA, fog and screen-effect history for both eyes (B12-C `history_eyes`);
- LOD and occlusion radii per eye (B12-F, B13-radius), particles and fades stepped twice (B12-D, B13);
- a hang guard (B13).

Here the exe's code may not change (Arxan), so there are two lanes:

| | **Call the draw step twice** (Genkō's way, "call, don't patch") | **Replay the scene's command lists** (GPU side) |
|---|---|---|
| Where it runs | The game thread, after `STEP_WaitFinishDrawStep`, calling `CSDrawStep`/`CSGraphicsStep` functions with the right eye written. This needs a foothold on that thread at that moment without a byte changed. PHYSICAL-WORLD 1.2 has the same need for rays, and the same thread/TLS risk (Genkō's bout 234: no thread state, no rays). Debug registers are an anti-debug target, so not a safe foothold | Our ExecuteCommandLists hook in D3D12Core.dll, on GXRenderThread. It is already there (P1, P2) |
| What runs twice | The whole CPU render half: culling, LOD, shadow fit, skinning, particles, scheduler | Only GPU work. The CPU half runs ONCE |
| Genkō's B9-B13 problems | All of them again, each found and fixed by its own RE | **Gone by construction**: one shadow fit, one cull, one LOD and occlusion verdict, one skinning, one particle step, no CPU buffer race, no scheduler count. These are exactly the states Genkō forced to "left" one by one |
| What it needs | The draw step's functions and their order (static RE of FD4's step table), the frame's jobs and the GX thread's display-list ring | **The view constants' place** (8b), lists that can run twice, per-eye history by GPU copies |
| Per-eye camera | Write CSCamera per eye (P2 proves it) | Patch VP/view per eye on the GPU side: Genkō's B3 fold, VP' = T(-d)·VP about the centre camera, ports as is |
| Shared temporal state | Genkō's `history_eyes` (B12-C): a second set of the game's own history targets | The same idea with our own copies: copy each eye's TAA, velocity and fog history out and in around its run |

**Choice: the replay (C).** It keeps Arxan entirely out of it (system DLL hooks and data only). It
inherits Genkō's hardest-won lesson for free: the eyes share everything that is not the view. Genkō's
pieces are ported in from the start: the fold (`StereoGeometry`'s FoldOffset), the off-axis eye projection
(`EyeProjection`), per-eye history (`StereoHistory`), the pass cut (`StereoPassCut`: which passes are scene
and which are post or UI), present keying by frame id (`StereoKeying` here), and the no-silent-fall-back
rule (`NativeStereoFailure`). **Calling the draw step** stays the fall-back if the constants cannot be
patched. If it is ever built, it needs every B9-B13 fix and a foothold that does not touch the exe.

### 8a. The route: replay the frame's scene work for the second eye (way C), in our D3D12 hooks

The game builds each frame's GPU work once (GXRenderThread's command lists). D3D12 allows a closed command
list to be executed again, as long as its allocator is not reset before the GPU has finished with it. So:

1. **The camera write (kept from P2/P3):** the game camera is set to the head's centre, with the covering
   frustum of 7b. Culling, shadow fitting and LOD are then done once, for a view that contains both eyes.
2. **Left eye:** the frame's scene lists run as the game submits them. Just before they run, our
   ExecuteCommandLists hook puts the **left eye's view constants** into the frame's view constant buffer
   (8b). After them, the finished scene (the pre-UI target) is copied into the left eye's texture.
3. **Right eye:** our hook executes **the same scene lists again** on the same queue. Between the two runs a
   GPU copy writes the **right eye's view constants** into that buffer, and the per-eye history is swapped
   (8c, step 4). The finished scene is copied into the right eye's texture.
4. The rest of the frame (UI, present) runs once, on the right eye's scene. The back buffer, and therefore
   the monitor, shows the right eye; the headset gets both textures with the SAME frame id
   (StereoKeying.h's PairBook, which was built for exactly this case).

Everything is recorded by the game once and submitted twice. No game code is called, and only heap data
and our own GPU work change. Way B (a second draw step via a foothold in the exe) and way A (cam2 as a
second scene view) stay as fall-backs; section 3 has the details.

### 8b. What it needs from the probe (P1 extended)

| Need | How to find it | Status |
|---|---|---|
| **The view constants**: the view, projection, view-projection and previous-frame matrices the scene passes read | Write a **marker camera** from the watcher (P2's offset path with a distinctive position, e.g. x + 0.123456 m), then scan every UPLOAD-heap buffer the game maps for its inverse (the view matrix) and its view-projection. To get those buffers, hook `ID3D12Resource::Map` in D3D12Core.dll to keep each upload resource's CPU pointer and GPU address. Also check root constants (`SetGraphicsRoot32BitConstants`, already hooked by the probe) and copies from upload into default-heap buffers (`CopyBufferRegion` on the frame's lists) | Not found yet: run6's scan of root CBVs said "projection NOT FOUND". Next probe step |
| How the scene passes reach those constants (root CBV, descriptor table, or a copy into a default buffer) | The CBV's GPU address in the pass records (root CBV, or `CreateConstantBufferView` for tables), matched against 8b row 1 | The probe already logs root CBVs and tables per pass |
| **The scene part**: which lists hold the shadow maps, the G-buffer, lighting, TAA and post, and where the UI starts | The probe's pass records already show the targets: G-buffer (RGB10A2, RGBA8, RGBA8_SRGB, RG8, RGBA16F + D32S8), velocity (RG16F, 8c), the R11G11B10F lighting/post chain, and the UI on the RGBA8 back-buffer-sized target | Seen in run6; needs a per-list classification: shadow-only lists, scene lists, UI lists |
| **The pre-UI target** (the eye image) | The last R11G11B10F/RGBA8 2560 × 1440 pass before the first UI draw | Seen; to classify |
| **The temporal resources**: TAA history (`TempAA Copy Buff[0]/[1]`), the velocity target, and the reprojected shadow-volume and fog textures | Resources read in frame N+1 that frame N wrote (the probe sees writes as RTVs and UAVs, and reads as tables) | To add to the probe |
| One-shot resources that cannot be replayed (counters reset in the list, queries, `ExecuteIndirect` argument buffers filled earlier in the same list) | ExecuteIndirect and Resolve/Query calls per list (ExecuteIndirect is already hooked) | To add |

**How the second eye gets its own targets.** The scene lists write fixed resources, and their recorded
descriptors cannot be changed after recording. So the targets are not swapped. Instead the results are
**copied out** after each eye's run, into the mod's own per-eye textures (GameEyeSource's rings, as in
P3). At the window's size this is the same 2560 × 1440 limit as AER. Headset-size eyes come from FSR per
eye (DESIGN 5d) using the game's own motion vectors and depth, which the replay also produces per eye.
Rendering natively at the headset's size would mean making the game's targets the headset's size: the
game's resolution setting (the launcher's per-eye mode) or larger resources at creation time
(`CreateCommittedResource` is already hooked). That is a later step.

### 8c. The first experiments, each with a go / no-go

| Step | What | Go | No-go → next |
|---|---|---|---|
| 1. View constants | The marker-camera probe (8b, row 1) in the garage and in a mission | The view matrix of our marker found at a stable buffer and offset every frame, and the scene passes read that address | Not in upload memory → look for copies into default buffers and root constants; still not found → way B |
| 2. Replay, same camera | Execute the classified scene lists a second time, unchanged, straight after the first run; copy the pre-UI target after each run. Log both copies' checksums of a few pixels, the frame time, and any device removal, for 10 minutes in missions, the garage and menus | No device removal, the two copies the same (apart from temporal effects), and the frame time logged (expected: GPU scene time roughly doubled) | A list that resets state or one-shot resources (8b, last row) → leave those lists out of the replay; a device removal → log and turn it off for the run (no silent fall-back) |
| 3. Replay, right eye | Step 2 plus the right eye's view constants (a GPU copy into a default-heap CB, or a CPU write into a CB ring slot that only the replay reads) | Correct stereo in the headset: the left and right images from the same frame id; the owner fuses them, no doubling from 2 m to 30 m | Doubling at the edges → culling (the covering frustum is already in place); a wrong depth scale → projection/IPD units |
| 4. Per-eye history | Swap the TAA history, velocity and reprojection textures per eye: copy them out and in around each eye's run (start simple, alias later) | TAA back on with no ghosting | Leave TAA off until then (7c) |

### 8d. Risks

- **Arxan:** none of this touches the exe's code. It is D3D12 runtime hooks (already used since M1/P1),
  heap data writes into the camera (P2) and our own GPU copies. The remaining risk is that something the
  game checks reads the camera values we write. That has not happened in P2's run8 (120/120 frames held, no
  crash), but a 30-minute run is still owed.
- **Replay correctness:** command lists that are not idempotent: counters, queries, transient resources
  aliased within the frame, barriers that assume a state the first run already changed. Step 2 is there to
  find these.
- **The view constants may be baked** into several buffers (per pass, per instance stream), or rebuilt on
  the GPU from a single source. Patch the source if there is one, else every copy (8b).
- **CPU-written buffers:** if a CB ring slot is rewritten by the CPU for the next frame before the replay
  runs, the replay reads the next frame's constants. Our replay is submitted right after the original, before
  the game's next fence, but this must be checked per buffer (Genkō's B11 lesson).
- **The cost:** the scene's GPU work is doubled (the UI and present are not). At the game's 120 cap that may
  not fit. The headset's rate is never lowered: the game's own rate, the render size and FSR carry the cost.

### 8e. What the P3 prototype hands over unchanged

- The covering frustum and per-eye FOV math (xr/EyeFrustum.h). It is the culling frustum in 8a step 1, and
  the per-eye projection comes from StereoMath.h's `ProjectionReversedZ`.
- Each eye's pose in LOCAL (PrepareStereo in CamWrite.cpp). Its matrices become the patched view constants.
- The per-eye texture rings, their fences, the copy at the queue, the projection layer with each image's own
  view, the stale fall-back to the flat screen, and the pacing log (GameEyeSource.cpp, XrStereo.cpp).
- The switch file and the launcher's game settings (StereoConfig.h, GraphicsConfig.h), and the TAA findings
  and the history plan (7c).
- What goes: the alternation and the lag-based tagging (AerTag.h). Both eyes now carry the same frame id, and
  the pair is made by `PairBook` (StereoKeying.h) instead of `aer::NewestPair`. The write log stays as the
  record of which camera each frame used.

### 8f. Step 1, built: the view-constant search (2026-12-21)

The probe (`rubiconvr_ns_probe.txt`) now runs a search after each burst. Code: `probe/ViewConstScan.h`,
`ns_viewconst_selftest`, the search in `render/NsProbe.cpp`.

1. **The window.** For 30 Presents:
   - the main camera's world matrix is read at each Present (data reads; the newest 24 distinct frames are
     used);
   - every `CreateConstantBufferView` the game makes is noted (a new hook in D3D12Core.dll).
2. **The scan.** Every CPU-visible buffer the game made is scanned, smallest first, at most 64 MB each, for
   30 s at most, on the probe's thread, never the game's. The probe already maps these buffers itself. It
   looks for four triples, each as a row and as a column (stride 4):
   - the camera's position;
   - the view matrix's translation;
   - the right axis;
   - the forward axis, which is also the view-projection's w column whatever the projection.

   The signatures are rebuilt from the newest cameras every 100 ms while it scans.
3. **The report.**
   - `rubiconvr.log`: one line, `ns: view constants N: FOUND ... | NOT FOUND ...`.
   - The probe log: the best 12 buffers, each hit's kind and offset, the CBVs created over it in the window
     (so: a descriptor-table CBV or not), the 256 bytes around it with the 4×4 matrices found there, and
     whether the same place holds the newest camera 250 ms later (a fixed place, or a ring).

**Go:**
- FOUND with the translation or the forward/w column in a buffer, newest camera age 0-3, and CBVs over it.
  That is the view block the scene reads through a descriptor table.
- Next, step 2 of 8c, the replay with the same camera. Then step 3 patches that block per eye: for a fixed
  place, by a GPU copy between the two runs; for a ring, by writing the right eye's copy into a slot of our
  own and pointing a CBV at it.

**No-go:**
- NOT FOUND: the constants are built on the GPU or copied into a default buffer earlier. Next, record
  `CopyBufferRegion` sources on the frame's lists, and the root constants.
- FOUND only as the position, with no CBV: a lighting or fog parameter, not the view. Same next step.

### 8g. Steps 2 and 3, built: the replay and the right eye's constants (2026-12-21)

**What run10 showed** (step 1, live, the garage and a mission):
- The camera's matrices are in one 512 MB upload buffer (va 0x201310000), in **column-vector form**.
  - The view's row 0 is (R, −R·P).
  - The projections have row 3 = (0, 0, 1, 0). The garage's main one is 2.2561 / 4.0108 with the TAA jitter
    in column 2, reversed-Z, infinite far, near 0.1.
  - There are also texture-space variants, e.g. 1.128 / −2.005 with 0.5 offsets.
- **In the garage** they sit at a fixed place with no CBV created over it.
- **In the mission** they form a per-frame ring of 2 KB blocks. 245 descriptor-table CBVs were made over one
  block in 30 frames, and the block's place moved on within 250 ms.
- The view translation is not zero, so the world is drawn in world space and only the view-built matrices
  differ between the eyes.

**Built** (`render/NsReplay.cpp`, `nstereo/ReplayPlan.h`, `nstereo/EyePatch.h`, `nstereo_selftest`):
- **The switch:** `Game\rubiconvr_native.txt`, read live.
  - `replay` is step 2.
  - `eyes` is step 3 (it implies `replay`).
  - `patchpos off` leaves bare positions alone.
  - `lag N` and `gamesetting` work as in the AER file.

  The file's presence at start arms the probe's D3D12 hooks, CamWrite and the XR layer.
- **Per list, as the game records it:** its resource transitions (BEGIN_ONLY halves left out) and its root
  CBVs. Per frame: the lists submitted on the present queue between two Presents, and the CBVs created.
  The mod's own submissions from inside the Present detour are left out.
- **At Present** (step 2):
  - one list of ours restores every resource's first state from its last;
  - the frame's lists are executed again on the present queue, and the picture is the second run's;
  - the game's own signals on fences no queue ever waits on are held from the frame's start until this
    point, so its allocators cannot be reset under the replay. A signal held longer than 100 ms is released,
    and so is one on a fence that some queue is about to wait on.
- **Skipped frames** (counted, logged each second): no lists, a list re-recorded before the Present, our
  ring busy.
- **Step 3:**
  - CamWrite writes the LEFT eye's camera every frame (the covering frustum of 7b). The record keeps the
    written camera, the right eye's view and its distance `s` along the camera's right axis.
  - At Present: the left image is copied out. Then the queue signals our fence and waits.
  - The worker then patches every matrix built from the last 4 written cameras, in the frame's CBVs, root
    CBVs and learned places, from the left eye to the right: each row's w −= s·dot(xyz, R) for V and any
    K·V; P += s·R for the camera world; the inverses of the view-projections found; and bare positions.
  - The queue then runs the replay, waits again while the worker puts every changed float back (only where
    it still holds our value), and the right image is copied out.
  - Both images carry the same frame id, so the layer pairs only same-frame images.
  - Every 2 s the worker also reads all CBVs ever made, for the fixed places no frame's CBVs cover (the
    garage's).
- **Not yet:** per-eye history (TAA blends the other eye's last image: Antialiasing OFF for now), the
  off-axis projection per eye, and the HUD on its own quad.

**Arxan:** unchanged. The only hooks are the probe's, in D3D12Core.dll, plus dxgi.dll. The writes are data
into the game's own GPU upload buffers and the camera objects. No exe code is called or patched.

### 8h. Step 2 again: mirror recording (2026-12-21, after run11)

**Run11** (build `d6e826b`, `replay`, the title and menus) skipped every frame: "120 frames, skipped 120 a list
re-recorded before the Present". The game resets and re-records its command lists before the frame's
Present. D3D12 allows a list to be reset as soon as it is submitted, so the list objects no longer hold the
frame's commands when Present comes. The held signals were fine: about 30 a frame (3570 a second), all
released at each Present and none late.

**The options, and the choice:**
- **(a) Mirror recording.** Every command the game records into a DIRECT list is recorded again, right
  after, into a list of ours, with the same method and the same arguments. The game never resets those,
  so they can run again at Present. **Chosen:**
  - it is the general fix, and stays entirely in the D3D12 runtime's hooks (data only, no exe code);
  - the scene's passes depend on each other through shared targets, so only a whole frame run again in
    order is correct.

  Its cost: the game's command recording on the CPU roughly doubles, spread over its recording threads.
- **(b) Replay at each ExecuteCommandLists.** Wrong: the frame comes in about 30 submissions over shared
  targets. Running each one twice in place interleaves the eyes (the right eye's G-buffer would overwrite
  the left's before the left's lighting reads it), unless every target is duplicated.
- **(c) Delay the game's Reset.** Its recording thread needs the list at once. Holding it until Present
  stalls or deadlocks the frame that Present ends.
- **(d) Call the draw step twice.** Needs a foothold in the exe, plus all of Genkō's B9-B13 fixes. Stays the
  last resort.

**Built** (`render/ListMirror.cpp`, D3D12's C interface for every method's exact signature):
- 77 methods of `ID3D12GraphicsCommandList` (up to the newest version the runtime gives) are hooked inline
  in D3D12Core.dll, on top of the probe's hooks, so the probe and the replay's records see the mirrors'
  calls as well.
- Reset hands the game's list a free mirror (reset with the same pipeline state); every other method runs
  on the game's list, then on its mirror; Close closes both.
- At ExecuteCommandLists the replay takes each list's closed mirror, which stays pinned until our fence
  passes the replay. A list submitted again without a new recording keeps its mirror.
- Mirrors are reused only once our fence has passed. At most 4096 mirrors exist.
- If any method cannot be hooked, mirroring stays off and every frame is logged as "a list without a
  mirror".

### 8i. Run13: the title replays, the garage's load crashed (2026-12-21)

**What ran:** mirror recording, `replay`.
- In the title: 77 methods hooked, 120 of 120 frames replayed (23 lists each), 120 fps, the picture
  unchanged (the owner: "title looked good").
- Entering the garage: presents fell to 51, then 0.7 a second, while the LoadProcess threads submitted.
  The XR queue's copy stalled for 1.25 s, again and again (a GPU hang). Then an access violation in the
  game's own code, on `GXWorker:7`: a read at null+0x2c at `armoredcore6.exe+0x28F3210` (the minidump,
  read with our own parser: no debugger was installed).

**Why:** during the load, 104 signals a second went to fences some queue waits on. We never hold those
(holding them could deadlock that queue), so the game saw its loading uploads finish before our replay ran.
It then freed and reused their buffers while the replay still read them: a GPU fault, a hang, and the
game's own code met a null it does not expect.

**Fix:**
- A frame is replayed only if every signal the game made during it was held until the replay. A signal on a
  fence a queue waits on, or a held one released early (a queue's wait, or the 100 ms guard), makes the
  frame `unsafe`, and it is skipped.
- A frame more than 40 ms after the last one (a load), and the next 120 frames, are skipped as `loading`.
- Once a second the worker checks the device. If it was removed, the replay is off for the run, and the
  log names the reason (hung, removed, reset).

The rules are pure (`FrameSafety` in `nstereo/ReplayPlan.h`, tested). If the garage's steady frames turn
out to signal waited-on fences every frame, the skip count will say so, and the next step is tracking
which resources those signals free.

### 8j. Run14: every frame skipped as unsafe; the fences, classified (2026-12-21)

**Run14** (`7d4e59d`, `replay`, at the title) skipped 120 of 120 frames as "a signal the game could see
before the replay": about 990 signals a second on fences that some queue waits on. Run13's title had none,
so the game's queue setup differs between launches, or with what it streams. "Any waited-on signal makes
the frame unsafe" was too broad.

**What frees memory:** a queue's GPU-side Wait is synchronisation and frees nothing. The game recycles
memory when its CPU learns that work is done: `ID3D12Fence::GetCompletedValue` or `SetEventOnCompletion`.
Both are now hooked in D3D12Core.dll, so each fence the game's CPU watches is known.

**The policy** (`FencePolicyFor`, `nstereo/ReplayPlan.h`, tested) for the game's signals on the present queue:
- no queue waits on the fence: **held** until the replay is queued (as before);
- queues wait on it, the CPU never reads it: **passed at once**, and the frame stays replayable (GPU sync
  only);
- queues wait on it AND the CPU reads it: **unsafe**. It cannot be held (a queue would deadlock), and the
  CPU might recycle early, so the frame is skipped;
- a held signal released early (a queue's wait, or the 100 ms guard) makes the frame unsafe only if the CPU
  watches its fence.

The load skip and the device-removed stop stay.

**The log:** every 10 s, one line per fence used in the window:
- its signals a second, on the present queue and on others;
- its GPU waits a second (by the present queue or another);
- its CPU reads and events a second;
- the policy, and how many signals were held, passed or unsafe.

If a per-frame fence comes out UNSAFE (waited by a queue and read by the CPU), the next step is the
coordinator's first option: hold that fence's signals together with the waits queued behind them,
provided the replay does not depend on the waiting queue's work.

### 8k. Run15: step 2 holds; the AC test's one fence (2026-12-21)

**Run15** (`7f2abf2`, `replay`):
- No crash through the title, the garage's load, the garage and the AC test; 18 209 of 26 065 frames
  replayed, at 118-121 a second from the garage on. The picture was unchanged (the owner: "I'm in AC test
  all good").
- In the AC test every frame was skipped as unsafe, because of one fence: about 960 signals a second on
  the present queue, read by the CPU 1200 times a second, 0 GPU waits a second. It had been waited on
  during the load, and "ever waited" kept it unsafe for good.

**Fix:** a fence's use counts only for the last 2 s (`RecentUse`, tested). That fence is held again once the
load's waits are 2 s old.

**Not built (the coordinator's second option):** delaying another queue's Wait behind our held signal. That
would mean holding everything that queue submits after the Wait, and the game may reset those lists as soon
as it has submitted them (run11), so they would need mirrors of their own type (compute, copy). Frames with
a fence both waited on and CPU-read in the last 2 s stay skipped. The 10 s fence lines show how often that
happens.

### 8l. Run18: the first `eyes`, and what the constants were drawn from (2026-12-21)

**Run18** (`30a978b`, the AC test, TAA on). The owner: "The image is wrong possibly doubling. The camera
direction and view seems to be disconnected."
- The pairs flowed: 120 left and 120 right images a second, no mismatch, 90 pairs a second.
- From the steady AC test on (21:40:21), the right eye's patch matched NOTHING. Earlier, during the
  transition at about 50 fps, it had matched thousands of matrices a second. So the right eye was the left
  image submitted at the right eye's pose: doubling.
- The probe's camera reads at the same time show CSCamera's slots apart: cam0 held our camera, cam1 the
  game's own value (forward 0.563 against our 0.942), and cam3 stood still. In the mission the renderer
  most likely draws from a camera other than the one we write. That would explain both the unpatched
  constants and the view that does not follow the head.

**Built:**
- **The candidates.** The patch matches against every camera the renderer may have used, not only ours:
  each value the game wrote into a slot and each one we wrote, the newest 12 distinct
  (`camwrite::CameraCandidates`). It logs how many matrices matched ours and how many matched the game's
  slot 0/1/2/3.
- **What the constants say.** For the last frame the log shows:
  - the lens drawn: every main projection (P00, P11, the half-angles and the aspect);
  - our camera beside the view matrix found in the constants (its position and forward), matched or not;
  - for the first view patched, its x-translation before and after. They must differ: that proves the right
    eye's view differs from the left's.
- **The honest lens.** The layer is told the frustum actually drawn: the most common main projection of the
  last second, ±atan(1/P00) × ±atan(1/P11). If the game ignored our aspect and drew 16:9, each eye shows
  that 16:9 frustum unstretched.

### 8m. Run20: the steady frame's constants are elsewhere; read what the lists bind (2026-12-21)

**Run20** (`2b90a92`, the AC test, `eyes`). The owner: "The left eye looks better but the right eye has
artifacts, it looks like maps are incorrect somewhere."
- During the transition (about 55 fps) the matrices matched OUR camera about 3800 times a second, and none
  of the game's slots. So the renderer does draw from our camera, which is why the left eye follows the
  head.
- In the steady AC test (120 fps) nothing matched. 187 KB of constants were read a frame, against 533 KB
  during the transition. The steady frame's view constants are in none of the ranges we read: neither the
  CBVs made that frame nor the root CBVs. The right eye was the left's image at the right eye's pose.
- The lens drawn was ±68.5° × ±55° at aspect 1.778: the game keeps its 16:9 aspect. The layer is now told
  that frustum (8l).

**Built:** the mirror's detours (`render/ListMirror.cpp`) now report what each list binds by address:
- root CBVs, root SRVs and root UAVs (by GPU address);
- `CopyBufferRegion` sources: constants staged in upload memory and copied into GPU-only memory are patched
  at their source, and the copy runs again in the replay;
- descriptor tables, root-constant sets and immediate buffer writes (counted only).

The right eye's patch reads root CBVs, root SRVs and copy sources, next to the frame's CBVs and the learned
places. The per-second log says where its matches were found (CBV, root CBV, root SRV, root UAV, copy
source, learned) and how many of each binding the frame made.

**The search.** When a frame patches nothing (at most every 5 s), a thread of its own reads every
CPU-visible buffer, smallest first, for 1.5 s at most. It looks for any camera the renderer may have used.
For each hit it logs:
- its address, its buffer and the kind of matrix;
- whether the frame's ranges included it, and through which binding.

It then learns the 64 KB around the hit, so the following frames patch there. That answers where the steady
frame's view lives, even if it is bound by a way not yet recorded (descriptor tables made earlier, root
constants, immediate writes).

Per-eye TAA history is not built yet; the next run turns TAA and motion blur off (`gamesetting`).

### 8n. Run21: what the right eye still misses, tables resolved, a cheaper patch (2026-12-21)

**Run21** (`83b3c00`, TAA and motion blur off). The owner: "the right eye has the maps artifacts but they are
reduced."

From the log:
- The bindings: per second about 11 900 root CBVs, 645 buffer copies, 66 600 descriptor tables, no root SRVs
  and no root constants.
- The matches: views, view-projections and camera worlds of OUR camera were found and patched. The first
  patched view's x-translation moved by 0.06, so the right eye's view does differ.
- Never patched: the INVERSE view-projection, the one the passes that rebuild world positions from depth
  read (lighting, shadow lookups, SSAO, SSR, decals). That fits "maps incorrect".
- About 22 frames a second patched nothing.
- The search found nothing in 1.5 s.
- The patch took 8-12 ms a frame against 12 candidate cameras, and the game ran at 43-58 fps.
- An "unmatched view" whose forward has its y negated against ours: a planar-reflection camera, not
  patched yet.

**Built:**
- **The inverse view-projection, by its structure.** With the game's reversed-Z, infinite-far projection
  (near 0.1), VP^-1 has row 3 = (0, 0, 1/n, 0), columns 0 and 1 along R and U, and column 2 = P/n. The
  jitter is only in column 3, so the jittered and the unjittered inverse both match, either way round. It is
  patched as T(sR)·M: rows 0-2 gain s·R_i times row 3. Tested against the right eye's own inverse.
- **Three-row forms** (`float3x4`): a view (rows R|tx, U|ty, F|tz) and a camera world (column 3 = P), with
  other data in the fourth row.
- **Descriptor tables resolved:**
  - shader-visible CBV/SRV/UAV heaps are recorded (`CreateDescriptorHeap`);
  - each descriptor slot's CBV is recorded (`CreateConstantBufferView`, followed through
    `CopyDescriptorsSimple` and `CopyDescriptors`);
  - at Present every table the frame bound is resolved to its first 16 descriptors' CBV ranges. They are
    logged as "table CBVs".
- **A cheaper patch:** at most 6 candidate cameras, and the game's own slots only while they matched in the
  last 2 s (never so far). That is about half the classification work.
- **A dump every 10 s:** the 512 bytes around a view-projection of our camera, each 16-byte row with what
  the 4×4 starting there is (our camera's view, view-projection, camera world, inverse view-projection,
  3-row forms, a projection, or a view of another camera). It answers what else the block holds.

### 8o. Run23: a GPU hang from over-matching; one shadow map, like Genkō (2026-12-21)

**Run23** (`b793591`, the AC test, TAA and motion blur off):
- The good seconds patched about 1000 inverse view-projections a second, with views, view-projections and
  3-row views besides. The owner still saw "lighting map errors" in the right eye.
- At 22:01:46 the count jumped to 17 110 inverses in 21 frames: the structural test was over-matching.
- Presents then fell to 13 a second, then 0. At 22:01:57 the device was removed (`DXGI_ERROR_DEVICE_HUNG`).
- Then a crash: a fail-fast (`0xC0000409`) in `virtualdesktop-openxr.dll` on the XR thread. It is a
  consequence of the removed device, not our code.
- The dump at 22:01:42 shows per-draw constant buffers that hold the camera's view-projection beside
  translation-only object matrices. So view matrices are spread over many small per-draw buffers.
- The game makes 7 compute queues.

**The owner:** "I think we fixed maps by just using one map in genko." That is Genkō's B10: the sun's
cascades are fitted once and both eyes read one shadow map.

**Built:**
- **One shadow map for both eyes.**
  - Each list's passes are classified as the mirror records them: depth-only at a size other than the
    screen's is a shadow or light-map pass; anything else is another pass.
  - With `eyes`, a list with shadow passes only is left out of the right eye's replay. The right eye reads
    the maps the left eye's lists drew.
  - Such a list's constants and transitions are not touched.
  - Its lists still free their mirrors as before.
- **A stricter inverse view-projection.** Beside the shape, column 3 must be the forward axis (its forward
  part 1, length at most 1.01), and columns 0 and 1 must be a sane lens. A self-test makes the same shape
  with another column 3 fail.
- **Caps.** At most 512 views, 512 view-projections, 1024 camera worlds, 256 inverses, 2048 positions, 1024
  3-row views and 512 3-row worlds a frame. Over any of them, the whole frame's patch is put back before
  the replay runs, and the frame counts as "refused".
- **Every value written** must be finite and within ±10^7.
- **Back-off.** Three frames over 50 ms within 2 s while the right eye is patched pause the patching for
  30 s, logged.
- **The queues.** The log now counts the lists per second on the present queue (replayed) and on other
  direct, compute and copy queues. Those are not replayed: both eyes share their output. That says whether
  lighting work runs on async compute.

### 8p. Run24: no hang, lighting still missing in the right eye; a bisect kit (2026-12-21)

**Run24** (`3ebabc4`):
- No hang and no crash; 0 frames refused; 190 shadow-only lists left out of the right eye's replay.
- All kinds were patched every frame, but the owner saw "Right eye doesn't match the left. Missing
  lighting."
- The lists by queue: the present queue about 3200-9300 a second (replayed), our own XR queue (the "other
  direct" one, priority 100) about 340-660, and the game's 7 compute queues and its copy queue 0. So no
  async compute is involved.
- The 40 ms load rule kept firing on our own patched frames (about 50 fps), dropping the right eye for 120
  frames each time. While `eyes` is on, a frame now counts as a load only past 150 ms.

**The bisect kit** (`rubiconvr_native.txt`, live):
- `nopatch <kinds>`, the kinds being `view viewproj world invvp pos view3 world3`, or `all`: the right eye
  keeps the left eye's values for those kinds. With `all` the replay runs with the left eye's constants at
  the right eye's pose.
- `noskipshadow`: the shadow-only lists are replayed too.
- `snap`: when the word appears, the next frame's left and right images are written to
  `Game\rubiconvr_eye_L.png` and `_R.png` (uncompressed PNG, `nstereo/PngWrite.h`, tested). Remove the word
  and add it again for another snap.
- The log names the ranges the position patches are in (up to 3 a second), with the 48 bytes around the
  first one, to tell light or probe positions from eye-relative constants.

How to read the bisect:
- Lighting right with `nopatch all`: a patch kills it; add the kinds back one at a time.
- Still missing with `nopatch all`: the replay itself loses it. Then try `noskipshadow`, then compare the
  snaps.

### 8q. Run28: the bisect points at the view-projections; depth pyramids are not shadows (2026-12-21)

**The live bisect** (`16cb0af`, the AC test, TAA off; `D:\RubiconVR-recordings\run28\snap1-4.png`):
- **Everything patched:** the right eye shows dark unlit walls and vertical streaks.
- **`nopatch all`:** clean (the left's view).
- **`nopatch invvp`, `pos`, `world`, `view3`, `view`:** still streaked.
- **`nopatch viewproj`:** CLEAN.

So a patched view-projection feeds a screen-space pass that does not match its inputs. The likely
candidates:
- a half-resolution depth or Hi-Z level. The shadow classification took those for shadow maps and did not
  replay them;
- a previous frame's view-projection.

**Built:**
- **`ShadowTarget` (tested).** Only depth-only targets NOT in the screen's proportions are shared. The
  screen size and its halves are replayed for each eye.
- **`noprevvp`.** Earlier frames' view-projections are left alone.
- **`vpfrom <origins>`.** View-projections are patched only in ranges of those origins.
- **The log** splits the view-projection matches into this frame's camera and earlier ones, with their
  ranges.

### 8r. The integrated test build: AC eyes, the render size, the frustum (2026-12-21)

**Merged into `feat/eye-render`:**
- **`feat/ac-eyes` (2f7adbb).** With `rubiconvr_cam_head.txt` = `anchor ac`, the per-eye write puts the left
  eye at the AC's head ⊕ the head pose, and the right eye is that ⊕ the IPD. The AC-eyes gate also holds the
  stereo write: out of play, the game's camera, lens and near plane stay the game's, and that frame gives no
  eye images (the flat screen shows).
- **`feat/render-size` (33e79ae).** The render size above the monitor's, behind `rubiconvr_render_size.txt`,
  and FSR per eye (not wired).

**The view-projections.**
- `vp all` (the default) patches them everywhere they match. Run28's streaks are now explained by the Hi-Z
  and half-resolution depth that were skipped as "shadow", which 8q fixed.
- `vp scene` patches them only in what the lists that draw the scene bind: a list with a pass on the
  screen-sized depth target. Its root CBVs, bound buffers and resolved table CBVs carry a "scene list" flag.
- `vp none` leaves them alone (no parallax).

**The frustum.**
- **Shape.** Each eye is rendered with the game's symmetric 16:9 frustum, centred on that eye's own axis.
  The layer is told exactly that frustum, so the scale and convergence are right. An off-axis frustum per
  eye would need the left eye's projection changed before the game draws it; it cannot be patched after the
  fact like the right eye's.
- **Density.** With `fit cover` (the default) the frustum covers the eyes' full height (110°), and 16:9
  makes it 137° wide, more than the eyes need. That costs pixels per degree: at 2560×1440 about 8.8 px/deg
  at the centre, against the headset's 21. `fit width` covers the eyes' width instead (±54°). The top and
  bottom of the view are cut, but the density nearly doubles: about 16 px/deg at 2560 wide and about 24 at
  3840.
- **The log**, every second:
  - the swap chain's size (each eye's image);
  - the scene's colour and depth target sizes (the largest colour target drawn with depth);
  - each eye's pixels per degree against the headset's;
  - each eye's rendered frustum tangents beside the headset's left and right eyes.

### 8s. Run41: the dark, streaked right eye was a false view-projection match (2026-12-22)

**Run41** (`096a7a4`, the AC test, 3840x2160, `fit width`, TAA and motion blur off). The owner: the right eye
"dark again with streaks". Evidence: `D:\RubiconVR-recordings\run41\evidence` (the log, one snap pair, two
comparison sheets).

**What the comparisons really were** (the log's times against the code):
- A snap was taken only when the word `snap` first appeared. Changing another word while `snap` stayed in the
  file took no new pair: the four rows of `m_cmp.jpg` (09:03:18 to 09:03:43) are one pair, pixel for pixel.
- "PATCHING PAUSED for 30 s" started at 09:00:12.4, right after the first snap of `t_cmp.jpg` (the snap's own slow
  frames set it off). Its `vp scene` and `nopatch viewproj` rows (09:00:16, 09:00:20) were taken while nothing was
  patched (the per-second line: "71 frames with NOTHING patched"). They show the unpatched replay, not those words.
- So run41 tested two things only: the patched right eye is dark and streaked; the unpatched replay of the same
  lists is clean and equal to the left eye while standing still (so no state or feedback fault shows there).
- The right eye's view is NOT turned or moved by more than the eye distance: in the full-size pair the ceiling
  lights sit in the same places. The darkness made false edges.

**The cause** (the log's 512-byte dumps of the main view block, 09:03:14 and 09:01:53):

```
+0x030:  1.00000  1.00000   0.00104   0.00185     (1, 1, 1/960, 1/540): a quarter-size target's texel
+0x040: -0.91768 -0.00039  -0.39732 -30.79650     the view, as THREE rows: R | tx
+0x050: -0.05833  0.98930   0.13373  16.23738                              U | ty
+0x060:  0.39301  0.14590  -0.90789 -220.15332                             F | tz
+0x070:  3840     2160      0.00026   0.00046     the screen's size
```

and, in the other layout, the inverse projection's last row `(0, 0, 1, 0.0001)` right before the view.
- The matcher took a 4x4 as a view-projection K V when its last row was (F, tz) and its first row was not zero.
  The window one row early, `[other data; R|tx; U|ty; F|tz]`, passes that test.
- The patch for a K V takes s x dot(row's xyz, R) off every row's last value. For the view's own rows that is
  right (so the picture's geometry was right). For the row before it, it is a write into a neighbour:
  - the texel height 1/540 became 0.00185 - 0.06 x (R.x + R.y), about 30 times too big or negative: every
    lookup in that target clamps to its top or bottom row, which draws full-height vertical streaks;
  - the inverse projection's last row became (0, 0, 1, 0.0001 - 0.06 x R.z): the depth turned back into a
    distance is wrong by a few percent at 1 m and several times at 30 m, so lighting, fog and shadows are
    looked up in the wrong place "beyond a few metres".
  Both change as the head turns (R), as seen.
- It is a view-projection match, which is why `nopatch viewproj` cleaned run28's picture, and why `vp scene` and
  `noprevvp` could not.
- The inverse view-projection was never matched in run41 (0 in every second): the AC test's projection has a
  finite far plane (near 1, far 10000: depth row (0, 0, -0.0001, 1.0001)), and the structural test asked for
  an infinite one.

**Built:**
- **`PerspectiveTimesView` (tested with run41's numbers).** A 4x4 is a view-projection only if K = M V^-1 is
  shaped like a projection: clip x from view x and z, clip y from view y and z, depth from z alone. The false
  window has K10 = 1 and K11 = 0 and is now nothing; the scan moves on one row and patches the three-row view
  by itself, touching only its x-translation.
- **The inverse view-projection with a finite far plane** (row 3 = (0, 0, 1/B, -A/B), column 3 = F + P x -A/B).
- **`snap`** takes a new pair on every change of the file that has the word in it, and writes
  `rubiconvr_eye_snap.txt` beside the images (and the same lines to the log): the settings, whether the right
  eye was patched, PAUSED or refused, that frame's patch counts by kind, the left camera and the right one, and
  the two images compared in numbers: identical or not, the right eye's brightness as a share of the left's, and
  a streak ratio (run41's pair: 64 % and 4.1; `nstereo/EyeDiff.h`, tested).
- **`zeroshift`**: the right eye is patched with an eye distance of 0. Its picture must then be IDENTICAL to the
  left's; if not, the fault is state or feedback in the replay, not a matrix.
- **`nopause`**: no slow-frame pause while comparing. A new switch file also gives a second without the
  slow-frame count, and the log says once a second while a pause is on.
- **`lists`** logs the frame's lists (passes, bindings) once; **`skiplists A B`** leaves lists A..B out of the
  right eye's replay.
- **The log** counts camera rows left outside every matched matrix (an unknown layout), with the first one's
  neighbourhood.

**Not built, seen in the log:** the patch reads 1.2 MB of constants and takes 13 to 25 ms a frame (36 fps
patched against 71 paused at 4K). That cost, not the game, is what sets off the pause. A cheaper scan (only the
ranges that matched last frame, the rest every so often) is the next step for the frame rate.

**The live check** (after this build): `eyes`, `nopause`, `snap` in `rubiconvr_native.txt`; then read
`rubiconvr_eye_snap.txt`:
1. "patched", brightness 90 to 110 %, streak ratio under 2: fixed. Look in the headset for depth.
2. Still dark or streaked: add `zeroshift` (a new snap is taken by the change).
   - "IDENTICAL": the replay is sound and a patch is still wrong. Take `zeroshift` out and add `nopatch` kinds
     one at a time (`viewproj`, `invvp`, `world`, `pos`, `view3`, `world3`, `view`); the kind whose absence
     brings the brightness back is the one, and the log's "rows left UNPATCHED" line and the dump show its
     neighbourhood.
   - Not identical: state or feedback. `lists`, then halve with `skiplists A B` until the brightness returns;
     the list that matters is named by its passes in the `lists` table.

### 8t. Run44: the right eye is right, at 21 pairs a second; the scan made cheap (2026-12-22)

**Run44** (`52abab8`, the AC test, 3840x2160, `eyes`, `nopause`). The snap's note: the right eye at 100 % of the
left's brightness, streak ratio 1.00, the right camera 0.0603 m along the left's right axis. The owner: flicker
and judder. The log:
- `native: per second: 21..24 frames`, `xr eyes: 21.0 new pairs`, image age 91 to 108 ms.
- `right eye: 22 frames patched ... 1045 to 1277 KB of constants read a frame; patch 26 to 34 ms avg, 41 max;
  the worker waited for the GPU at most 9 to 13 ms`. A frame is about 45 ms; the patch is 29 of them.
- About 280 patches a frame in about 70 000 16-byte steps.

**Where the 29 ms went** (`ns_scan_selftest`'s benchmark: 1.2 MB made like the dumps, 4 cameras; the same loops
as the game ran, 28.6 to 34.7 ms on the build machine, so the benchmark stands for the live cost):
- Each step ran `Classify` for each camera (about ten shapes each), and nearly every step is nothing.
- When a view-projection was found, a second loop compared every step with up to 16 inverses (`SameMatrix`,
  which worked out its tolerance again for each of them).
- All of it ran AFTER the left eye's lists were done, with the GPU's queue waiting on our fence: the GPU stood
  still for the whole scan. The upload memory itself was already read once, with streaming loads (the second
  loop read it a second time).

**Built** (`nstereo/EyeScan.h`, `render/NsReplay.cpp`, `ns_scan_selftest`):
- **A plan, then the writes.** The scan no longer writes as it goes: it makes a plan (each place, the bytes
  expected there, the new bytes). It runs right at Present, WHILE the GPU draws the left eye. When the left
  eye's lists are done, the plan is written (a few hundred 16- or 64-byte writes) and the queue goes on. The
  queue waits for the writes, not the scan.
  - A write happens only if the place still holds the bytes the plan was made from. A place the game has
    written since (the next frame's constants in a neighbouring slot) is left alone and counted.
  - Putting back is unchanged: in reverse, only where our value is still there.
- **A prefilter before any matrix maths** (SSE2, four rows at a time). For each 16-byte row a few bits are set,
  each NECESSARY for one of the exact tests, with a wider tolerance: the row starts like a camera's right or
  forward axis or its position; its last value is the forward's; it is (0, 0, w, small) (an inverse
  view-projection's or a projection's last row) or (0, 0, 0, 1); and the transposed forms' rows. A step gets
  the exact tests only when its four rows' bits allow one. On the benchmark 6 % of the steps do.
- **The inverses' second pass** looks only where the largest value of one of the inverses sits (within
  `SameMatrix`'s own tolerance), found the same way, and reads our copy with the plan's writes in it instead of
  the upload memory a second time.
- **The exact tests are untouched** (`Classify`, `SameMatrix`, `Patch`). The scan's loop body is one piece of
  code, run with the prefilter or without it (the reference: the scan as it was). The self-test compares the two
  plans bit for bit: run44-like constants in ranges of 4 KB, 64 KB and 1.2 MB, every word of the bisect kit, a
  camera along the axes at the origin (zeros and identities then look like camera rows), a refused frame,
  matrices in a range's last rows, and 300 buffers made of the cameras' own numbers with matrices dropped in.
- **The benchmark** (1.2 MB, 4 cameras, 1242 patches, more than four times run44's): 28.6 ms without the
  prefilter, 1.15 ms with it (the row flags 0.33 ms, the step masks 0.14 ms, the rest the exact tests and the
  records). With 6 cameras: 32.7 ms and 1.2 ms.
- **Discovery off the patch thread.** Every 2 s the worker read every CBV range ever made for up to 200 ms,
  whenever no job had come for 5 ms; a job that came meanwhile waited, and the queue with it. It runs on a
  thread of its own now (as the search does). The worker runs above normal priority: the queue waits for it to
  wake twice a frame.
- **The cost line**, once a second:
  `native: cost: scan X ms (N bytes, M candidates; read + match), patch Y, restore Z, replay submit W (prepare,
  the two eye copies, the lists), wait V (the left eye's GPU, the right eye's); total T ms/frame (max); recording
  the mirrors R ms/frame (calls); S writes skipped`.
  - `scan` overlaps the left eye's GPU time; the queue is held only for `patch` and `restore`.
  - `wait`: the worker waiting on our fence: for the left eye's lists (what was left of them after the scan),
    then for the right eye's lists. The second is the right eye's GPU time.
  - `total`: from the Present to the constants being back, when the game's next lists can run.
  - `replay submit`: the Present thread's own time in our detour.
  - `recording the mirrors`: what the second recording and the bind observer add on the game's recording
    threads, estimated from every 61st call.
- **`verifyfast`**: every 16th frame both scans run over the same bytes; `native: verifyfast:` says each second
  whether the plans were the same and what each took (those frames hitch by the slow scan's 30 ms). **`slowscan`**
  runs the scan without the prefilter (still as a plan), to compare frame rates.

**Not built, and why:**
- **Remembering last frame's places** (a full scan only every N frames). The mission's constants are a
  per-frame ring (8g: a block's place moves on within 250 ms), so last frame's places are not this frame's,
  and a frame that misses one matrix shows it as a wrong picture in one eye. With the scan at about 1 ms and
  off the queue's path there is nothing left to win by skipping it.
- **A shadow copy of the game's writes.** The game writes through its own mapped pointer; seeing those writes
  would need a hook in the exe (never) or page guards on 512 MB (slow). One streaming read a frame is what
  remains (the cost line's `read`).
- **Passes that do not need the right eye** (beyond the shadow-only lists). It needs the live `lists` table;
  the cost line's `the right eye's` wait is the size of that prize.

**What to expect.** Run44's frame was about 45 ms with 29 ms of scan. Without it the frame is the game's own
work plus the right eye's GPU time: about 16 ms in that spot (60 pairs a second) if nothing else was hidden
behind the scan. Whether it reaches 90 is the GPU's two eyes at 4K; the cost line says which part is left.

**The live check:** `eyes`, `nopause`; read `native: cost:` and the `native: per second:` frames.
1. `scan` about 1 ms and `total` near `wait`: the scan is no longer the cost. The pairs a second are then set by
   `wait` (the GPU) and the game.
2. Add `verifyfast` for a few seconds: "the plans are the same, bit for bit". Then take it out.
3. `writes skipped` above a few a second: the game rewrites places between the Present and the left eye's end;
   look at which ranges (the next step would be to scan those after the wait).

### 8u. Run53/run54: the skipped writes at 120 fps; only what the lists bind (2026-12-22)

**Run53, run54** (`eyes`, the game at 120 fps, the headset at 120 Hz). The cost line: `N writes skipped (the game had
changed the place)` with N = 600 to 2500 a second (half of the seconds), 9814 at most: 5 to 80 places a frame. The
question was which places they are. (Run49, run51 and run54 read 0 at the median only because more than half of their
seconds were menus, where nothing matches; in every second with camera values there were skips, in those runs too.)

**What the logs say** (run53, 574 seconds with camera values; `[log]`):
- **The scan read more than the frame's lists bind.** It read every constant buffer made in the frame, the 64
  "learned" pages (any page where a camera's value was found before), and 16 descriptors of every table whatever its
  size (the frame binds about 1470 tables and makes about 2900 CBVs, run10: two or so a table).
- **The extra reading is where the extra matches are.** With the camera standing still at one place for minutes
  (pos 11.630 9.590 -83.206), the matches a frame go from 171 to 270 as the learned places' share goes from 67 to
  180: over the run, matches = 81 + 1.1 x learned. A still scene does not bind 100 more matrices from one second to
  the next; the learned pages hold them.
- **The skips follow it.** Median skips a frame by learned matches: 4 to 7 below 100, 11 at 100-120, 18 at 120-140, 22
  at 140-160, 24 at 160-180 (a line: 0.21 x learned - 9).
- **They grow with the frame rate.** Run53: 0 a frame at 20 fps, 4 at 40 to 60, 10 to 18 from 70 up. The right eye is
  done 7 to 8 ms after the Present whatever the rate, so the faster the game, the closer the next Present comes.
- **The pages are reused at once.** The first matches are in the same few pages at the start of the 512 MB upload
  buffer (0x201312000, 0x201313000, 0x201317000 ...) in every second and in every run since run10: the game hands
  out the lowest free page. Run10 (the game alone, no replay) made 245 CBVs over one 2 KB block in 30 frames, and
  that block held values of cameras 0, 5 and 19 frames old side by side.
- **No held fence leaks.** Every signal of the game on the present queue is held until the replay is queued (5040 a
  second held, 0 released late, 0 unsafe), what look like its per-frame fences (six, each signalled every sixth
  frame) and its page allocator's (11 a frame, read 95 000 times a second) among them. So a page the frame's lists
  read comes back to the game only after the right eye, as long as the game recycles by its fences.

**So** (`[inferred]`, until the new log lines confirm it): the skipped places are pages of the frame BEFORE. Its
replay ended 1 ms before this Present, its fence passed, the pages are free, and the game writes its NEXT frame into
them in the first 2 to 3 ms after the Present, which is when our scan has read them and our writes are due. They
matched because the cameras of the last frames are matched too. The right eye's lists do not read them, so **a skip
was not itself a wrong value in the right eye**.

**What it did do.** Of the places that were NOT skipped, the game was about to write some at that very moment. The
check ("still the bytes we scanned") and the write are two steps, about 0.7 us a place in write-combined memory, and
putting back is the same. When the game's write lands between them, ours wins: the game's next frame gets the old
frame's camera in one constant buffer, in the left eye or in both, for one frame. With about 8 such writes a ms over
0.7 ms of patching and restoring that is of the order of one place a second (`[estimate]`; played through in
`bound_places_selftest`). That is a flicker of one object or pass now and then, which the skip count never showed.

**Built** (`nstereo/BoundPlaces.h`, `render/RootSignatures.cpp`, `bound_places_selftest`):
- **The scan reads what the right eye's lists bind, and nothing else:** root CBVs and SRVs, copy sources, and the
  tables' constant buffers. `CreateRootSignature` is hooked (in D3D12Core.dll, like the others) and read with the
  runtime's own deserializer, so each table is read at its own size: exactly the descriptors that are constant
  buffers, also past the 16th. A table of textures is not looked at. A root signature we did not see: the first 16
  descriptors, as before. A null CBV written over a slot now empties it in our record.
- **The wider look stays as the fallback** for a frame whose bound ranges show nothing camera-like at all (no lens,
  no view, no matrix): a way of binding we do not see costs nothing that worked. Counted in the cost line.
- **`unbound`** (`rubiconvr_native.txt`) patches everything as before, to compare live.
- **The cost:** one more hook, called at loads; at each table bind one look-up; fewer ranges to gather, scan, write
  and put back. Every 32nd frame a read-only look at the rest (below), done while the GPU draws the right eye, when
  nothing waits for that thread.

**The log, once a second:**
- `native: cost: ... N writes skipped (the game had changed the place), M overwritten by the game while the right eye
  was drawn; F frames patched the old, wider way`. **N and M must be 0.** M was never counted before.
- `native: skipped:` only when N is not 0: how each place is bound, through how old a descriptor, its kind, whose
  camera it held and holds now, whether the same address was skipped in the frame before, the pages and offsets, and
  between which times after the Present it changed.
- `native: unbound:` from the 32nd frames: the places with a camera's value that nothing of the right eye binds, how
  many the game had written by the end of the frame, and with whose camera. If the reading above is right this is
  where the old skips are now, and they turn into **a newer camera's**.
- `native: bound:` table binds with and without a known root signature, ExecuteIndirect and bundles (what those bind
  is not seen), copies longer than the 64 KB we read.

**How to read it:**
1. N = 0 and M = 0: done. The unbound places' "a newer one" confirms why.
2. N or M not 0, `through a descriptor written more than a frame ago` about equal to N: a table's root signature has
   more constant buffers than its shaders use, and the unused descriptors still name old pages. Harmless to the right
   eye; leave those descriptors out.
3. N or M not 0, the same addresses every frame: buffers the game writes in place each frame. Then the right eye
   needs its own copies (below).
4. An object or pass without depth in the right eye that had it before: `unbound` brings it back, and the `unbound:`
   line's address says where its constants are (a structured buffer in a table is the first suspect: only CBVs are
   resolved there; looking up every texture and buffer slot of 1470 tables would cost the Present thread 2 to 3 ms).

**The right eye's own copies (not built).** Copy each constant buffer that needs a patch into a ring of ours, patch
the copy, and let the mirrors bind the copies. No write into the game's memory, nothing to put back.
- *Root CBVs:* the mirror's address is ours to choose, but at record time, before the constants are complete. A
  second upload buffer laid out like the game's (address + a constant) makes that possible: 512 MB more. No camera
  value was ever found in a root CBV.
- *Copy sources:* the same way, or a staging block of ours per copy: 13 a frame, easy.
- *Tables:* nearly all of the camera's constants. The mirrors would set a shader-visible heap of ours, a twin of the
  game's (1 000 000 descriptors), with every table handle shifted. Shader-visible heaps cannot be read back, so each
  descriptor the game writes or copies into its heap is written into the twin too (CBVs, SRVs, UAVs, both copy calls:
  five hooks on hot paths), and at the Present the patched CBVs get descriptors to our copies.
- *What it would save:* the queue stands still while we patch and put back, 0.38 + 0.34 ms in run53, and for two
  wake-ups of our thread: about 0.9 ms of an 8.3 ms frame, less now that fewer places are written. The scan would
  still have to end before the right eye starts, so the wait does not go away where the left eye takes less than the
  2 ms of the scan.
- *The verdict:* worth building only if case 3 above shows up. Otherwise it is a large, risky change (a wrong twin
  descriptor is a GPU fault) for about half a millisecond.

### 8v. Run58: 8u confirmed; the guard's "game's camera" was left-over views (2026-12-22)

**Run58** (8u merged; 41 seconds of play, 4347 frames): writes skipped 10 in all, in 4 frames (run57: hundreds a
second), all ten through a descriptor written more than a frame ago: a table's left-over descriptors still reach a
freed page now and then. The guard's "the game's" fell from 19 a second to 3.6, and those 149 frames were good ones
too: not one had nothing to patch, and the matches per frame rise, not fall, with their share. The evidence, the
corrected verdict and what the next run should read: [CAMERA-GUARD.md](CAMERA-GUARD.md).

Also settled there: the left eye is not drawn again from the mirrors (D3D12 removes the device when a list is
submitted while its last run is still on the GPU), and what would correct a frame of another camera without a second
replay, if the next run shows that enough of them are real.

### 8w. Run60: the hang (2026-12-22)

The game stopped presenting at 11:26:45, still running. The stacks of the hung process:

- our worker, in `FlushHeldLocked`: held `g_holdMutex` (it was releasing the game's late signals) and waited in Direct3D
  for the queue's own lock;
- the game's render thread, in `ExecuteCommandLists`: Direct3D held the queue's lock and called `Wait` for the swap
  chain, our `HkWait` -> `OnWait` waited for `g_holdMutex`.

A deadlock, in the code since the signals are held; it needs a late release (over 100 ms) to meet a submit, and the last
12 s ran at 40-70 fps with 45 late releases a second. The HUD split had no part in it.

Now `src/nstereo/SignalHold.h` keeps the signals: one thread issues at a time and never with the lock held. A game wait on
a signal that is on its way out waits for it; one from inside a submit waits 5 ms at most. `signal_hold_selftest` runs the
three threads against a fake queue's lock.

**The stalls behind it.** The late releases were not chance: in 113 of run58's 391 seconds (39 of 396 in run59, 19 of 246
in run60) the longest frame was about 107 ms, the 100 ms limit plus a frame. The game reads the busy fence 42.5 times a
frame in good frames and about 240 times more in each of these: it waits, within the frame, for work whose signal we
hold. Two in a row pass the 150 ms rule for loads: 120 frames without the right eye, the flat screen in the headset.

`src/nstereo/StallWatch.h` tells it: signals held, nothing submitted for longer than good frames are quiet (learned,
times 1.5 plus 1 ms, 3 to 25 ms), and a held fence still being read. Then the signals go early and that one frame has no
right eye. The per-second line counts them ("as the game waited for one N times, for nothing N times"); each of the first
is logged with the fence and the thread. If a heavy scene shows them every frame, the wait is part of the game's frame
there (an upload ring that is full?) and needs its own answer.

### 8x. Slow play is not a load (2026-12-22)

The slow-frame rule of 8i, the 30 s patch pause and the stall watch of 8w are replaced: `docs/DROPOUTS.md`.
