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

1. **(a) Data: the head's draw-parameter block** — `DitherFade`=1, `ShadowDitherFade`=0,
   `DitherFadeAlpha`=0 on the `HD_M_` model only. Per pass by the engine's own design, no hook, no game
   code. Risks: the game rewrites the alpha each frame (the camera fade) → we rewrite it and count reverts;
   dithered pixels can shimmer under TAA/FSR at alpha between 0 and 1 (at 0 they should be gone); the
   block may be shared by every model of a kind (then `all` heads change: enemies' too). Fallbacks inside
   (a): the display mask (`+0x60/+0x68` = 0, probably all passes: a test that we hold the head), the
   entity's `forceOFF` state or `DrawCategoryMask` (if a category is "main view"), found by the probe's diffs.
2. **(b) GPU: skip the head's draws in the main view.** Only through D3D12 hooks in the system runtime
   (`NsProbe.cpp`'s pattern, a new hook, merge point with `feat/eye-render`). Genkō's traces say the
   per-draw keys may not exist (instancing, indirect draws); try only if (a) fails, starting with a count
   of draws per pass that read the head's vertex buffers.
3. **(c) Near plane from the eye anchor.** The projection is per view, so shadows are untouched, but it
   also clips the AC's own arms, weapons and anything close; `feat/ac-eyes`/`feat/eye-render` expose `near`.
   A stopgap only.

Never: collapsing or scaling the head's bones (Genkō's rejected way: it takes the shadow).

## 4. The probe: `rubiconvr_head_probe.txt` (read-only) → `rubiconvr_head_probe.log`

Through the bridge (`Has(PlayerRead)`), on its own thread:

- **Every 10 s, a walk** from the player (`[WorldChrMan]+0xA5A0`, PlayerIns' vtable checked), breadth first
  through objects whose first word is a vtable in `.rdata` (and once through a plain block, e.g. a vector's
  array); WorldChrMan and other characters skipped. Caps: depth 6, 20 000 objects, 0x300 bytes per object,
  0x1000 of the player; the file's words `depth <n> nodes <n> span <hex> rootspan <hex>` change them. It
  logs per-depth counts and whether it was capped.
- **Every named object** (a debug name at `+0x48`): its name, address, vtable RVA, owner and path from the
  player. A name with `HD_M_`/`BD_M_`/`AM_M_`/`LG_M_` makes its owner a **part anchor**.
- **The block's places:** in each anchor's owner (0x400 bytes) and one pointer away (0x300 bytes), every
  8-aligned place where the shape fits (the three bools 0/1, the id -1..100000, the alpha in [0,1], the
  mask not empty and not a pointer, ColMul a plain number); places ranked by how many parts have them,
  then the head's fuller mask. Logged with each part's values at the best place.
- **A hex dump** of each head owner (0x400 bytes, once per address) and, **every second, the changes** in the
  head owner and its best block (dword, was > now, as float): the fade alpha moving when the camera comes
  close, or a state flipping, shows here.

## 5. The toggle: `rubiconvr_head_hide.txt` (writes; known build only)

Needs `PlayerRead` and the known build. Words (empty = `fade`, the head, the best place):

| Words | What |
|---|---|
| `fade` | `DitherFade`=1, `ShadowDitherFade`=0, `DitherFadeAlpha`=`alpha` (default 0) |
| `alpha <0..1>` | the fade's alpha (0.5 shows the dither pattern: proof the field is live) |
| `mask` | the display mask cleared (expected: head gone from view **and** shadow) |
| `all` | every part, not only the head (the whole AC: the quickest proof the field is right) |
| `place <hop\|-> <at>` | the block's place by hand, from the probe's ranking (hex) |
| `raw <off> <u8\|u32\|f32> <value>` | one field of the head's owner (under 0x400), for a flag the probe's diffs point at |

The place is trusted only if the shape is found in three or more parts. Each write checks the owner's
vtable first and goes through the bridge (never into the exe); every 2 ms the fields are read and written
again if the game changed them (counted as "reverted" in the log every 10 s). **Removing the file puts the
game's values back** (also on new words, a new player, or a changed object). Log lines start `headhide:`.

## 6. The live test (owner, flat screen)

Garage first only to see whether there is a player (probe line `no player` means the garage AC is its own
model); the real test is **AC TEST** (from the garage), third person, the AC in view.

1. `rubiconvr_head_probe.txt` next to the game. Garage, then AC TEST: stand 30 s, then back into a wall
   until the camera fades the AC (if it does), 10 s. Send `rubiconvr_head_probe.log` and `rubiconvr.log`.
2. Still in AC TEST, create `rubiconvr_head_hide.txt` with `all alpha 0.5`: does the whole AC dither? Then
   `all` (alpha 0): does it vanish and **its shadow stay**? Then empty (head only). Delete the file: does it
   come back?
3. Success: the head (or AC) disappears from the view, its shadow stays, it comes back on delete, `reverted`
   stays low. Failure modes, each with its next step: nothing changes (`hide waits` line → the probe's
   ranking, `place`; or the block is a copy → find the live one by diffs); the shadow goes too (then
   `ShadowDitherFade` isn't per pass → route (b)); enemies change too (the block is shared → per-entity
   flags); flicker (the game rewrites each frame faster than 2 ms → needs a write at the draw step).
