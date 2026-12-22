# The AC's own head, out of the view only (M3): research and the first step

Date: 2026-12-21; section 9 (the draw-level route, built) 2026-12-22. Code: `src/body/HeadHide.h` (pure), `src/body/HeadHide.cpp` (the thread), self-test
`head_hide_selftest`. DESIGN 5e / M3: the VR camera sits at the AC's eyes; its own head must not block the
view, but should keep its shadow (and reflections where the game has them): "hidden in the view only".

Rules as in [RE-NOTES.md](RE-NOTES.md): our own read-only static reading of `armoredcore6.exe` 1.9.0.0
(Python `-I` with pefile/capstone, outside the game folder, the game not run). Tags: **[static]** read from
the exe here, **[Genkō]** from Genkō's docs (MIT, same author), **[guess]** to confirm live.

## 1. What Genkō learned [Genkō]

From `docs/HEAD-SHADOW-PLAN.md` and `docs/HEADWEAR.md` on `test/beta`:

- **Collapsing the head's bones is rejected.** One pose feeds every pass, so the shadow lost its head; the
  owner turned `show_head`/collapse down for good (it stayed only as a fail-safe).
- **The D3D12 level was a dead end.** Two draw traces (2026-12-03, 12-05) found none of the head's index
  counts and almost no character draws: (index buffer, count) keys did not identify anything.
- **What worked:** a per-pass skip on the engine's CPU side, where a draw list is walked: the list's own
  camera compared with the main camera, the head's records (by mesh key) skipped in the main view only.
  Shadows draw through their own cameras, so they kept the head. Confirmed in the headset (0.2).
- That needed mid-hooks inside the exe. **Here that is ruled out** (Arxan: data only, hooks only in
  system DLLs). So the AC6 route must be a data flag the engine already honours per pass.

## 2. What the exe offers [static]

| Fact | Where |
|---|---|
| Part models are named `HD_M_` (head), `BD_M_` (core), `AM_M_` (arms), `LG_M_` (legs), `BS_A_`, `WP_*` | UTF-16 at `+0x3AFAA68..+0x3AFAAD8` |
| `CSModelDispEntity`: one display entity per model, with the debug fields `DrawCategoryMask`, `DrawGroupMask`, `Dither Fade Alpha [%f]`, `ShadowLodOffset[%d]` and a display state `defaultON / defaultOFF / forceOFF / forceON` | labels `+0x3A735D2..+0x3A736D0`; the state picked at `+0x12C6EA4` (`cmp eax, 2` → forceOFF) |
| The entity names its AABB exporter `CSModelDispEntity(%s).m_aabbExporter` (the exporter at **entity `+0x210`**, its name at exporter `+0x48`; `%s` from the entity's vfunc `+0x30`); the same code reads a model item's `+0x658` (`m_drawExporter`, VRIK-BODIES 2.2) | `+0x12C5EA8..+0x12C5EE3` |
| **The draw-parameter block** (the engine's material debug panel): `ReplaceShader` `+0x46`, **`DitherFade` `+0x47` (bool)**, **`ShadowDitherFade` `+0x48` (bool)**, `CameraDitherFadeID` `+0x58` (int), a 128-bit **`Primitive Display Mask`** `+0x60` (groups 0-63) / `+0x68` (64-127), `ColMul` `+0x70`, `ColorSet`/`Col[%d]` `+0x80`, **`DitherFadeAlpha` `+0xEC`** (float, slider 0..1), light ids `+0xD8..+0xE4`, `UserClipPlane` | labels `+0x3E4F010..+0x3E4F3F8`; field offsets from the widgets' `lea r8, [rsi+X]` at `+0x2355B70..+0x2356B60` |
| The camera fades the player model when it is close: `CamFadePlayerModelTargetAlpha`, `CamFadePlayerFadeDist` (follow camera), `CameraFadeParam`, `g_GX_DisableCameraFade` | `+0x37CF54E`, `+0x3B01158`, `+0x3E6DF58` |
| Per-map-part reflection flags `common_parts_draw_by_reflect_cam`, `…_draw_only_reflect_cam`; `g_GX_bDisableShadowCasting` (global) | `+0x384C480`, `+0x3E6DAC0` |
| The garage's AC is its own model (`CSGarageModelCtrlStep`, `ChrGarageCam`), not WorldChrMan's player [guess from the names] | `+0x3B8B710`, `+0x37D3830` |

Static reading stops early: the code around these fields is cut into fragments that jump into Arxan's
encrypted second `.text`, so where the block lives (in the entity, its model item, or a material object) and
who writes it each frame are left to the live probe.

**The key point:** the block has **separate** `DitherFade` and `ShadowDitherFade` switches. [guess] With
dither fade on for the view, off for the shadow, and `DitherFadeAlpha` 0, the head's pixels are dithered
out of the main view while the shadow passes draw it whole: the view-only hide, by data alone.

## 3. The routes, ranked

1. **(a) Data: the head's own display entity** (section 4, since run 14): its four display states (one
   per kind of view, if the guess holds), its draw-category mask, or failing those its colour alpha or
   drawn bit (all passes: a check we hold the right object). The draw-parameter block of section 2 (separate
   `DitherFade`/`ShadowDitherFade`) was the first try; run 14 showed the object found was shared by every
   part, so it stays a probe-only lead (`deep`).
2. **(b) GPU: skip the head's draws in the main view.** Only through D3D12 hooks in the system runtime
   (`NsProbe.cpp`'s pattern, a new hook, merge point with `feat/eye-render`). Genkō's traces say the
   per-draw keys may not exist (instancing, indirect draws); try only if (a) fails, starting with a count
   of draws per pass that read the head's vertex buffers.
3. **(c) Near plane from the eye anchor.** The projection is per view, so shadows are untouched, but it
   also clips the AC's own arms, weapons and anything close; `feat/ac-eyes`/`feat/eye-render` expose `near`.
   A stopgap only.

Never: collapsing or scaling the head's bones (Genkō's rejected way: it takes the shadow).

## 4. Run 14 (2026-12-21, AC TEST): the block was the wrong object; the entity is the right one

**What run 14 showed** (`D:\RubiconVR-recordings\run14`, build `94b52a1`): the walk was capped at 20 000
objects every time and wandered into other characters (84 `ChrIns` names); the place it trusted,
`[owner+0x80]+0x0`, led every part's entity to **one and the same object** (`0x7FF4FA8BF300` for head,
core, arms, legs, weapons and boosters), so it is a shared object, not per-model settings. Writing it
(`all alpha 0.5`) changed nothing on screen; the game did not crash. The ranking now marks a place reached
through one shared object as **shared** and never trusts it; the block search stays only in the probe's
`deep` mode.

**What it found instead** [live]: the player's part entities. From the player (`[WorldChrMan]+0xA5A0`):
`+0x50 -> [0] -> X`, `X+0x18 ->` an array whose slots 1.. are the `CSModelDispEntity`s of `HD_M_4010`
(head), `BD_M_1010` (core), `AM_M_1400`, `LG_M_1400`, the weapons and boosters, all of class vtable
`+0x3A73A78`; and `+0x58 -> Y`, `Y+0x18 ->` the entity of `c0001` (the base character model). Each entity's
exporter at `+0x210` carries its name, so the finder needs no address: an object is an entity when its
exporter is named `CSModelDispEntity(<model>)`, and the player's AC is the array holding a head and three
or four frame parts of one class.

**The entity's fields** [static: its own small setters in the plain code, `+0x12C5B80..+0x12C67CE`;
values live from run 14's dumps]:

| Field | Offset | Run 14 | Setter / reader |
|---|---|---|---|
| translucent | `+0x141` byte | 0 | `+0x12C6560`: the colour setter sets it to 1 when the colour's alpha is below a constant, else 0; `+0x12C6620` sets it directly |
| **display states** | `+0x142..+0x145`, 4 signed bytes | -1 -1 -1 -1 | `+0x12C65D0` (one, by index), `+0x12C65F0` (all four); the debug view names `defaultON/defaultOFF/forceON/forceOFF` (2 = forceOFF at `+0x12C6EB2`) [guess: one per kind of view, e.g. main / shadow / reflection] |
| flag | `+0x15C` bit 2 | | `+0x12C6740` |
| float | `+0x14C` | | `+0x12C67B0` |
| **draw-category mask** | `+0x160` 128 bits | `FFFFFFFF FFFFFFFF FFFFFFFF 80000000` | `+0x12C6700` (dirty `+0x209`) |
| colour | `+0x170` float4 (alpha `+0x17C`) | 1 1 1 1 | `+0x12C6560` |
| dirty | `+0x208` byte | | raised by every setter: the render side re-reads the entity |
| flags | `+0x230` (bit 0 drawn, 9 by `+0x12C6640`) | `0x0F` | |
| fade | `+0x234` float | 1.0 | |
| **draw-group mask** | `+0x250` 256 bits | all set | `+0x12C60E0` |
| AABB, transform | `+0x40/+0x50`, `+0x2C0..` | moving | |

The engine's own "is it drawn" (`+0x12C5C90`): bit 0 of `+0x230`, `+0x234 > 0` and the colour's alpha
`> 0`. Run 14 backed into a wall but no fade field moved (only the AABB and the transforms), so the
camera's fade did not start there.

## 5. The probe: `rubiconvr_head_probe.txt` (read-only) → `rubiconvr_head_probe.log`

- **Every 10 s, the entity sets:** a short walk from the player (depth 2, 0x100 bytes per object, at most
  6000 objects, other characters skipped), every object checked for being an entity, grouped by the array
  or object holding them. Logged per set (`THE PLAYER'S AC` marks it) and per entity: model, part,
  address, vtable RVA, slot, and the fields above in one line, with `LAYOUT:` if the check fails. One hex
  dump (0x280 bytes) of the head and of every entity outside the player's set (c0001 and others: a model
  the game keeps hidden shows which field hides it).
- **Every second, the changes** of up to 32 entities' fields (`+0x100..+0x2A0`, the frame stamps left out).
- **`deep`** in the file adds run 14's full walk (named objects, block places with `SHARED` marked);
  `depth/nodes/span/rootspan` tune it.

## 6. The toggle: `rubiconvr_head_hide.txt` (writes; known build only)

Validated before any write: the player's AC must be found (a set with a head and three of four frame parts,
one class), and every target entity must pass the layout check (translucent 0/1, states -1..3, colour and
fade plain numbers in range, dirty flags 0/1, the category mask not a pointer). The log says
`validated: ...`, then each target's values before, then a **read-back a second after the first write**.
Each write checks the vtable, goes through the bridge, keeps the bits that are not ours, and raises the
dirty flag as the game's setters do; every 2 ms the fields are read and written again if the game changed
them ("reverted" in the log every 10 s). Removing the file puts the game's values back.

| Words | Field |
|---|---|
| `all` | every entity of the player's AC, not only the head |
| `state <0..3\|all> <-1..3>` | the display state(s) |
| `coloralpha <0..1>` | the colour's alpha |
| `fade <0..1>` | `+0x234` |
| `drawn <0\|1>` | bit 0 of `+0x230` |
| `translucent <0\|1>` | `+0x141` |
| `catmask <hex lo> <hex hi>` | the draw-category mask |
| `groups <0\|1>` | the draw-group mask all clear / all set |
| `raw <hexoff> <u8\|u32\|f32> <value>` | any field under 0x400 |

An empty file writes nothing (it says so).

Both files are checked every 250 ms, so the probe and the hide switch on and off live. While either is there,
one compact line a second goes into rubiconvr.log: `headhide: 1s: probe ON (N entities watched, N looks);
hide ON: N fields on 1 entity (the head): writes +N, reverted by the game +N, refused +N` (or `hide WAITING
(why)`). Integrated with the place probes on feat/int-probes (2026-12-22); the write route is unchanged.

## 7. The next live test (AC TEST, flat screen)

1. `rubiconvr_head_probe.txt` (empty) next to the game, AC TEST, stand 20 s. The log must show
   `THE PLAYER'S AC` with the head first.
2. **Validation, whole AC** (one line at a time in `rubiconvr_head_hide.txt`, each 10 s, say what you see;
   delete the file between lines): `all coloralpha 0`, `all drawn 0`, `all groups 0`. Success: the whole AC
   vanishes (or goes see-through) and comes back on delete. That proves the objects and the dirty flag.
3. **Per pass**, whole AC so it is easy to see: `all state 0 2`, `all state 1 2`, `all state 2 2`,
   `all state 3 2`, then `all catmask ffffffffffffffff 0`. For each: is the AC gone **and is its shadow
   still there**? The one that keeps the shadow is the view-only switch.
4. That line without `all` (head only). Success: the head out of the view, its shadow whole, back on
   delete, "reverted" low.

If no line hides anything: the render side copies the entity elsewhere (look for the dirty flag's reader),
or the data route is blind and route (b) comes next.

## 8. Route (b), if the data route stays blind

`feat/eye-render`'s `src/render/ListMirror.cpp` already hooks every recording method of the command list
in D3D12Core (forwarding each to the game's list and to its mirror). The head's draw skip would be a filter
in that forwarding: drop `DrawIndexedInstanced` calls in the main view's passes whose index/vertex buffers
belong to the head. The merge point is that template (owned by the eye-render work): a callback
`ShouldSkipDraw(list, args)` it asks before forwarding, which the head hide sets. Identifying the head's
buffers needs a per-pass draw log keyed by the head's AABB (from the entity, `+0x40/+0x50`) projected on
screen, since Genkō found index counts alone unusable.

## 9. Route (b), built (2026-12-22): the head's draws left out in our D3D12 layer

**Why now.** Run41/42 (`D:\RubiconVR-recordings\run41`, `run42`): the probe finds the player's AC (13 display
entities, head `HD_M_4010`), and `state all 2` holds (read-back `2 2 2 2`, reverted 0), but the head is still
drawn in play, and in the garage it showed highlighted. The day before, the fade and alpha route (39 fields) showed nothing either. So
the scene's draw does not read these fields in play. This route needs no field of the game's.

Code: `src/body/DrawHide.h` (pure), `src/render/DrawHide.cpp` (the running module), the detours in
`src/render/ListMirror.cpp` (`SetDrawEvent`), self-test `draw_hide_selftest`. **Untested in the game.**

**How a draw is left out.** The list mirror's detours (D3D12Core.dll, 77 methods) see every command the game
records. A `DrawIndexedInstanced` whose detour does not forward it is recorded nowhere: not in the game's own
list (the left eye) and not in its mirror (the right eye's replay), so both eyes agree. Nothing in the exe is
hooked, read or written.

**Which draws are the head's.**
- A draw's **key** is its index buffer's GPU address, its index count and its first index.
- A few draws a frame (at most 32) are **looked at**: the constant buffers bound for the draw are read from
  the game's upload memory through the probe's own mapping (the first 1 KB of each root CBV and of the first 4
  CBVs of each root descriptor table) and searched for a rigid transform at every 16 bytes, in three forms:
  row vectors (rows X, Y, Z, T), column vectors (translation in the fourth column), and three rows (a
  `float3x4`). Run42's dump shows both conventions side by side in the game's buffers.
- A transform whose translation lies within `radius` (1.2 m) of the AC's 'Head' bone (the AC eyes' anchor) is
  a **hit**. A key that hits in 3 of 4 looks is the head's. The verdict is kept per key, so every other draw
  costs one table look-up. The head's keys are looked at again every 16th draw, other keys rarely, and the
  counts are halved at 64, so a verdict follows a buffer the game reuses for another mesh.
- **The camera is at the head bone**, so its own matrices would be hits in every draw. Two guards: a
  translation within 2 mm of a camera position written lately (ours or the game's, `camwrite::CameraCandidates`)
  is left out; and a place (source, offset, form) that is within the radius in over half of its source's looks
  is ignored. A source's first 32 looks only teach its places.
- Looks are taken only while the head moves slowly enough (the constants may be a frame older than the bone
  just read): under about 13 m/s at the default radius. Stand still or walk while it learns.

**Where it is left out.** By the targets bound when the draw is recorded:

| Pass | Targets | The head's draw |
|---|---|---|
| view | colour and depth; or depth only in the screen's proportions (the pre-pass, its halves) | left out |
| shadow | depth only at another shape (`nstereo::ShadowTarget`, as native stereo's shared shadow map) | **kept**: the shadow stays (`shadows hide` leaves it out too) |
| flat | no depth target (post-processing, the HUD) | never looked at: a full-screen pass can never be taken for the head |
| unknown | a depth target of unknown size, or no screen size yet | kept |

**The gate.** Nothing runs without a draw word in the file. With one, the detours are live only while the AC
eyes' gate is on (`camwrite::AcEyesOn`: an anchor in a sortie, not the garage's FOV, the AC has moved, the game
camera near it) and the anchor is fresh; in the garage and in menus every draw is forwarded. The keys are
forgotten after 5 s with the gate off, and when the radius or the key lists change. It needs native stereo's
hooks (`rubiconvr_native.txt`): the list mirror, the probe's upload mapping and its target sizes.

**The words**, in `rubiconvr_head_hide.txt` beside the entity words of section 6 (re-read every 250 ms; the
entity toggle is handed the other words only):

| Words | |
|---|---|
| `learn` | each second in `rubiconvr.log`: the draws by pass, then the 12 nearest keys: index buffer, count, first index, verdict, draws, looks and hits, the nearest matrix's distance and place; then the places ignored as the camera's |
| `draws on` / `draws off` | leave the head's draws out (off by default) |
| `radius <m>` | 0.05..20, default 1.2 |
| `shadows keep` / `shadows hide` | default keep |
| `key <hex ib> <count>` | a key left out whatever its matrix (up to 16; copy it from a `learn` line) |
| `keep <hex ib> <count>` | a key never left out (up to 16: something else the radius catches) |

**The cost.** With no draw word, or the gate off: one atomic load in seven detours. Active: per indexed draw
in a view pass, one hash and one table read; per frame at most 32 looks of a few KB each (streaming loads),
and far fewer once the keys are decided. No frame-rate cap, no waiting.

**What the first `learn` run must answer** (the route's open questions):
1. Are the AC's parts drawn with `DrawIndexedInstanced` at all? The `learn` line counts indexed draws by pass
   beside "other draws" (not indexed, or `ExecuteIndirect`). If the view passes show almost none, the parts go
   through indirect draws and the keys must come from the indirect arguments instead.
2. Is there a matrix near the head? The nearest keys should show a handful at 0 to about 1 m from the bone,
   each `HEAD` after 4 looks, and the core, arms and weapons further away. If every key's nearest matrix is
   about 9.7 m away (the AC's placement: run42's head is 9.73 m above it), the parts are skinned from one root
   matrix with a bone palette, and the look must read the palette (an SRV buffer) instead.
3. `blind` looks (no readable constants): the draw's constants are in GPU-only memory (copied there from an
   upload buffer); the look would have to follow the copy's source.
4. Do the looks read this frame's constants? A look reads the buffers when the draw is recorded. If the game
   fills them later (before it submits the list), the distances jump about from second to second and nothing
   settles; the look would then have to run when the list is closed or submitted.
5. With `draws on`: is the head gone in both eyes, is its shadow still on the ground, is anything else gone
   (a lamp, the sky, a shoulder unit)? `radius` and `keep` are the levers.

**The live recipe** (AC TEST, native stereo on as in run42):
1. `rubiconvr_head_hide.txt` = `learn`. Sortie, boost 3 m so the AC eyes take over, then stand 5 s and walk a
   little. Read the `drawhide:` lines.
2. If keys are marked `HEAD`: add `draws on` (the file: `learn draws on`). Look down at the shadow, look
   around, boost, check both eyes. `SKIPPED +N draws` in the `1s` line says how many were left out.
3. Something else missing: lower `radius` (e.g. `radius 0.8`) or `keep <ib> <count>` from its `learn` line.
   Part of the head still there: raise `radius`, or `key <ib> <count>`.
4. Garage and menus: the `1s` line must say `gate OFF` and the AC must be whole.
5. Remove the words (or the file): every draw is forwarded again at once.

**Also in the probe** (`rubiconvr_head_probe.txt`, read-only, each 10 s walk): one line comparing the entity
sets with the last walk's (which set's objects are new from one sortie to the next, with the AC eyes' gate
then and now; the garage has no player object, so its AC is in neither set), and once per head entity every
pointer in its first 0x400 bytes: the target, its class, its debug name, where the draw-parameter block's
shape fits in it, and its first 0x40 bytes. That is the list to retry the entity route from.
