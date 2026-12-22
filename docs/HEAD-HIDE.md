# The AC's own head, out of the view only (M3): research and the first step

Date: 2026-12-21. Code: `src/body/HeadHide.h` (pure), `src/body/HeadHide.cpp` (the thread), self-test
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
