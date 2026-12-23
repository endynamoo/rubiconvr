# NVIDIA DLSS per eye

Written 2026-12-23 (feat/dlss). **DLSS has never run in this mod.** There is no NVIDIA card here: everything below was compiled, run against stand-ins, or run
up to the point where NVIDIA's own library says no to a card of another maker. What only an RTX card can show is listed under
[What has never been tried](#what-has-never-been-tried).

It is a second upscaler beside FSR ([UPSCALE.md](UPSCALE.md)), behind the word `dlss` in `rubiconvr_upscale.txt`. It is in **private test builds only**: a
public build has no line, library or file of NVIDIA's in it, and `dlss` draws as `spatial` there.

Facts marked with a number are from NVIDIA's DLSS Programming Guide 310.6.0 (its section), names and values from the headers of the DLSS SDK v310.9.16.
Both are in [NVIDIA's repository](https://github.com/NVIDIA/DLSS/tree/v310.9.16).

## What happens with `dlss` in the file

1. **At the start** the mod looks for `nvngx_dlss.dll` beside `rubiconvr.asi` and checks that NVIDIA signed it.
2. **When the headset's session begins**: is the headset's graphics card NVIDIA's? Only then NGX, NVIDIA's library, is asked whether card, driver and Windows
   can do DLSS, and started. On an AMD or Intel card nothing of it is ever called.
3. **Each pair of eye images**: DLSS draws if each eye's own depth and motion vectors are there. They are not yet, so `spatial` (EASU + RCAS) draws, exactly as
   without the word.

Anything that goes wrong on the way, now or later, ends in `spatial` with one line in the log that says why. It never falls back to `fsr`.

### Why it waits, and does not run on single frames

`fsr` runs on the finished picture alone today. DLSS could be made to, and we decided against it:

- It builds its picture "from information gathered over a series of frames" (2.2). The eye images come without motion vectors, so the history would have to be
  thrown away at every frame. That is what its reset is not for: "Improper use of this can result in temporal flickering, heavy aliasing or other visual
  artifacts" (3.13).
- It belongs before tone mapping (3.1). For finished pictures there is a mode that "operates at lower precision and quantizes the data to 8 bits" (3.1.2).
- "Incorrect or poor precision motion vectors are the most common cause of visual artifacts" (3.6). None at all is the worst case of that.

What would be left is a costlier `spatial`, at best as good. So the word `dlss_single on` is there only to try the way through a real card: features made, both
eyes drawn, colours right, how many milliseconds. It says so in the log.

## The inputs

What DLSS needs for each eye, and who has it. The one place where they come in is `SetSceneInputs` in `src/upscale/StereoUpscale.h`; its comment is the
contract. It serves `fsr` as well, which then keeps a history too.

| Input | What DLSS wants | Each eye today | Comes from |
|---|---|---|---|
| Colour | The eye's part at render size, any format. HDR and linear with the HDR flag, else finished and sRGB-like (3.1.2) | The finished picture | We have it. The scene before tone mapping would be better, but what DLSS returns goes straight to the headset: somebody then has to tone-map it |
| Depth | The same size, one channel or depth-stencil; the game's is reversed, which has a flag (3.8.1) | None (a texture of zeros) | Each eye's own scene, `fill` |
| Motion vectors | `RG16F` or `RG32F` at render size, from a pixel to where it was in **this eye's** last picture, in render pixels, +x right, +y down; a scale brings other units there (3.6). Never dilated by us | None (zeros) | `fill`, with `mvScale` (`MotionVectorScale` in `UpscaleMath.h`) |
| Jitter | What was put into this eye's projection, in render pixels, within ±0.5, in the vectors' directions (3.7); at least 16 positions, 32 or more preferred (2.2) | None: the game's picture is not jittered by us | `fill`; how many: `dlss::Phases` in `DlssMath.h` |
| New start | Set on the first picture after a cut (3.13) | Set by us at an eye's first picture, after 250 ms without one, after a jump | `fill` adds the game's cuts and `ownPrevious` |
| Exposure | A 1x1 texture. Only the J and K models use it; else DLSS estimates (3.9, 3.10) | Estimated | `fill`, with `shape.autoExposure` false |
| Mask for smoke, sparks, glow | "Should not be used" with the models of today (3.15) | Not passed on (`reactive`, `transparency` are FSR's) | |
| Texture detail | The game's mip bias lowered by log2(render / output) - 1 (3.5) | Not done | Nobody yet: it is not one of the inputs |

All textures begin at (0, 0) with the eye's kept part and are in `NON_PIXEL_SHADER_RESOURCE`, the output in `UNORDERED_ACCESS` (3.4). Anything else is refused
before NGX sees it, and the log says what was wrong.

**Sharpness**: DLSS does not sharpen any more (3.11), so our RCAS runs after it, with `sharpness` as ever.

## Sizes and modes

The game draws at one size whatever we choose, so here a mode sets how large the **output** is: the kept part times the mode's stretch, and never more than the
headset's own size. The headset stretches the rest.

| Word | Stretch | Phases |
|---|---|---|
| `dlss_mode dlaa` | 1.0, only better edges | 16 |
| `dlss_mode quality` | up to 1.5 | 18 |
| `dlss_mode balanced` | up to 1.724 | 24 |
| `dlss_mode performance` | up to 2.0 | 32 |
| `dlss_mode auto` (default) | the gentlest that reaches the headset's size, at most Performance | |

An example from the self-test: an eye keeps 1118 x 1207 pixels and the headset wants 2688 x 2904, 2.4 times as many each way. `auto` takes Performance and draws
2234 x 2414. NGX itself is asked which render sizes a mode takes (3.2.2); if ours is not among them the next mode is tried, and then `spatial`.

Other words: `dlss_preset K` (default), `J`, `L`, `M` or `default`, NVIDIA's models. K is their default for all modes but Performance, and lighter than L and M.
`dlss_single on` is the test above. `dlss_flip x`, `y` or `xy` tells DLSS the jitter with the other sign, for a picture that shakes: by the guide's words (3.7.3)
ours is right as it is, but nobody could look. All of them are read again while you play; `dlss` itself has to be in the file when the game starts.

## In the code

| File, in `src/upscale/` | What it is | In a public build |
|---|---|---|
| `DlssMath.h` | Modes, sizes, flags, what inputs must be, each reason why not. Pure | yes, no NVIDIA code |
| `DlssStereo.h` | What `StereoUpscale.cpp` calls | yes, every answer is no |
| `DlssApi.h` | What we ask of NGX, as a table | no |
| `DlssEyes` | Is it there (`Runtime`); two features, one per eye, each with its own history (3.17) (`Eyes`) | no |
| `DlssStereo.cpp` | The file, the card, the features' own command list | no |
| `DlssNgx` | The table with NVIDIA's library behind it. The only file that sees a header of theirs; it compares all our numbers with theirs while it compiles | no |

- NGX is not thread safe (5.2.4): it is only called on the XR thread.
- It changes the command list's descriptor heaps, root signature and pipeline (5.4). `Record` sets our heap again, `SpatialPass::Draw` all the rest.
- Features are made and released only with the headset's queue idle (5.5). That is one short pause, as when FSR's contexts are made.
- Each eye's very first picture from new features is not shown (`spatial` draws it): such a picture is said to come out half black at times. Nobody here has
  seen that.
- NGX may write into `%LOCALAPPDATA%\RubiconVR\ngx` and nowhere else that we know of. Uninstall removes it. Its log lines come into `rubiconvr.log`, at most 60.

## Build it

Off by default: `RUBICONVR_DLSS`. NVIDIA's files stay outside this repository, for their licence forbids what would make them part of an open source project (4.e).

```powershell
powershell -ExecutionPolicy Bypass -File tools\fetch_dlss_sdk.ps1 -Out D:\sdk\nvidia-dlss-310.9.16
cmake -S . -B build\nvidia -DRUBICONVR_DLSS=ON -DRUBICONVR_DLSS_SDK=D:/sdk/nvidia-dlss-310.9.16
cmake --build build\nvidia --config Release --target rubiconvr rubiconvr_launcher dlss_ngx_selftest
powershell -ExecutionPolicy Bypass -File tools\make_nvidia_test_package.ps1 -Sdk D:\sdk\nvidia-dlss-310.9.16 -Out D:\nvidia-test
```

The first line fetches ten files from NVIDIA's repository at the tag v310.9.16 and checks the SHA-256 of each. The library is `nvsdk_ngx_s.lib`, the one for the
static C runtime, which the mod has (5.1.1). The last line makes the tester's zip and checks it; add `-Amd` and `-Sounds` for the two files a release gets
from elsewhere.

In this build `dlss` is on without a file (`src/common/ShippedSwitches.h`), and the launcher's Help page names NVIDIA. `tools\check_release_files.ps1` fails on
such a build unless it is told `-Nvidia`, so that none gets into a release by mistake.

## NVIDIA's licence

Read on 2026-12-23: *NVIDIA RTX SDKs License*, v. March 14, 2024. This is our reading, not a lawyer's.

- **Why the DLL is in the tester's zip** instead of being fetched: we may "Distribute any software and materials within the SDK [...] as incorporated in object
  code format into a software application" (1.c) with "material additional functionality, beyond the included portions of the SDK" (2.a). Only not "as a
  stand-alone product" (4.b).
- **The tester is bound too**: "subject to the terms at least as protective as the terms of this license" (2.c). So their licence is in the zip, and
  `NVIDIA-TEST-BUILD.txt` says that NVIDIA's parts are not under our MIT licence, not to be passed on and not to be taken apart (4.a).
- **For NVIDIA cards**: "licensed for you to develop applications only for their use in systems with NVIDIA GPUs" (supplement, 1). The zip goes to people with one.
- **Attribution**: "you must attribute the use of the applicable SDK and include the NVIDIA Marks on splash screens, in the about box of the application (if
  present), and in credits for game applications" (supplement, 7.1 b). The Help page, under About, and the note have it as text; we have no splash screen.
- The guide (4.2.3) asks for the notices of the software inside the DLL: `third_party/nvidia-dlss/THIRD_PARTY.txt`.

**Before anything public**, the maintainer has to settle: how NVIDIA wants its marks used and approved (supplement, 7.2 c), whether to tell them of the release
(supplement, 4, for commercial ones), and how an MIT project can offer a build that contains parts which are not.

## What the log says

Look for `dlss` in `rubiconvr.log`.

| Line | Meaning |
|---|---|
| `dlss: available: nvngx_dlss.dll 310.9.16.0, NGX started in ... ms` | Card, driver and file are right |
| `dlss: not available: ...` | With the reason: not an NVIDIA card, the file missing or not NVIDIA's, the driver too old and the version it needs, no RTX card, denied, ... |
| `` upscale: `dlss` is ready on this card and waits: ... `` | Depth and motion vectors are not there yet: `spatial` draws |
| `` upscale: `dlss` draws ... `` | It is on |
| `dlss: two features made, one per eye: ...` | Mode, model, sizes, flags, video memory |
| `upscale: per second: dlss (...); ... GPU ms per eye: ...` | It is drawing, with its time and how often it had to start anew |
| `upscale: DLSS refused the left eye's frame (...)` | `spatial` from then on, until the file changes |
| `dlss: NGX: ...` | NVIDIA's own words |

NVIDIA's release DLL can also show a line of its own in the picture: the DWORD `ShowDlssIndicator` = 1024 under
`HKEY_LOCAL_MACHINE\SOFTWARE\NVIDIA Corporation\Global\NGXCore` (3.18). A developer's tool; testers need not touch their registry.

## For the tester

The steps in plain words are in the zip: `NVIDIA-TEST-BUILD.txt` ([its text](../third_party/nvidia-dlss/NVIDIA-TEST-BUILD.txt)). In short: uninstall the public
version first (both have the same number, and the launcher would open the old one), Install, play, read the log, send the report. No Repair and no Update: they
fetch the public files.

## Tested, 2026-12-23

On a PC without an NVIDIA card, with Direct3D's debug layer.

| Test | What it shows |
|---|---|
| `dlss_math_selftest` | The words, the fallback, modes and sizes, flags, what inputs must be, and every reason why not |
| `dlss_eyes_selftest` | Against a stand-in for the table: two features, each eye its own textures, jitter, vectors and new starts, never both mixed; NGX not touched without an NVIDIA card, file or folder; features released before NGX stops |
| `stereo_upscale_selftest` | The stereo path itself on the graphics card, with a stand-in that paints one colour: each eye gets its own picture, `spatial` whenever DLSS has nothing or refuses, live changes, no error from the debug layer. With AMD's DLL beside it, `fsr` runs through the same place for real |
| `dlss_ngx_selftest` (only with `RUBICONVR_DLSS=ON`) | NVIDIA's real library linked in. Its helpers write our values under the right names; on this PC the mod says "the graphics card is not NVIDIA's" within a millisecond, with nothing of NVIDIA's loaded. Asked all the same, NGX answers "platform error" and "feature not supported" and comes back at once |

The last one makes two features and draws eight frames if it finds an RTX card and `nvngx_dlss.dll` beside it. That part has never run.

## What has never been tried

- **DLSS itself**: that NGX starts, that the features are made, what they draw, how long it takes and how much memory they need, and whether it goes well inside the
  game's process.
- That NGX takes our project id, and that it finds the DLL in the mod's folder.
- The render sizes a mode really takes. Ours have to be at least half of the output; the guide does not promise that for every mode.
- The signs of the jitter and of the vectors. A wrong one shakes or smears the picture, and only looking at it shows which (`dlss_flip`).
- Whether the first picture is really bad, whether K is the best model for this game, and the picture in motion.
- The answers for an old driver, an old card and a denied program: the texts are tested, the cases are not.
