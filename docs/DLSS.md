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
3. **Each pair of eye images** that comes with both eyes' own depth, lens and camera goes to DLSS, each eye into its own feature with its own history, then
   through our RCAS. `dlss` brings what that needs with it (`temporal on`). A pair that comes without is drawn by `spatial`, both eyes, with `edges smaa` if
   that is on; the next one starts both histories again.

Anything that goes wrong on the way ends in `spatial` with one line in the log that says why. It never falls back to `fsr`.

### Why it never runs on single frames

`fsr` can take a finished picture by itself. DLSS could be made to, and we decided against it:

- It builds its picture "from information gathered over a series of frames" (2.2). Without motion vectors the history would have to be thrown away at every
  frame. That is what its reset is not for: "Improper use of this can result in temporal flickering, heavy aliasing or other visual artifacts" (3.13).
- It belongs before tone mapping (3.1). For finished pictures there is a mode that "operates at lower precision and quantizes the data to 8 bits" (3.1.2).
- "Incorrect or poor precision motion vectors are the most common cause of visual artifacts" (3.6). None at all is the worst case of that.

What would be left is a costlier `spatial`, at best as good. So the word `dlss_single on` is there only to try the way through a real card: features made, both
eyes drawn, colours right, how many milliseconds. It says so in the log.

## The inputs

What DLSS needs for each eye. All of it comes from `src/upscale/EyeTemporal.h` ([EYE-TEMPORAL.md](EYE-TEMPORAL.md)), the same for `fsr`: what is seen to be right
with `fsr` on an AMD card is right here too, for the two take the vectors and the jitter in the same directions.

| Input | What DLSS wants | What it gets |
|---|---|---|
| Colour | The eye's part at render size, any format. HDR and linear with the HDR flag, else finished and sRGB-like (3.1.2) | The finished picture as the game drew it, 8 or 10 bits. The scene before tone mapping would be better, but what DLSS returns goes straight to the headset: somebody then has to tone-map it |
| Depth | The same size, one channel or depth-stencil; the game's is reversed, which has a flag (3.8.1) | The eye's own, copied beside its image |
| Motion vectors | `RG16F` or `RG32F` at render size, from a pixel to where it was in **this eye's** last picture, in render pixels, +x right, +y down (3.6). Never dilated by us | Worked out from that depth and the eye's two cameras. Enemies and shots have none of their own |
| Jitter | What was put into this eye's projection, in render pixels, within ±0.5, in the vectors' directions (3.7); at least 16 positions, 32 or more preferred (2.2) | What the frame's own constants show, with `jitter on`; else none. 16 positions for DLAA, 18 for Quality (`dlss::Phases`) |
| New start | Set on the first picture after a cut (3.13) | An eye's first picture, after 250 ms or a pair without one, after a jump of 25 m or 60 degrees, another size |
| Exposure | A 1x1 texture. Only the J and K models use it; else DLSS estimates (3.9, 3.10) | Estimated |
| Mask for smoke, sparks, glow | "Should not be used" with the models of today (3.15) | Not passed on |
| Texture detail | The game's mip bias lowered by log2(render / output) - 1 (3.5) | Not done: textures stay a little softer than they could be |

**What is lost without the jitter**: the guide counts on it (2.2, 3.7). Without it a standing picture gains less: fine detail that no pixel hits is never seen. While the
head or the AC turns, the turning does the same work. Measured with FSR 4, not DLSS: [EYE-TEMPORAL.md](EYE-TEMPORAL.md) section 3.

All textures begin at (0, 0) with the eye's kept part and are in `NON_PIXEL_SHADER_RESOURCE`, the output in `UNORDERED_ACCESS` (3.4). Anything else is refused
before NGX sees it, and the log says what was wrong.

**Sharpness**: DLSS does not sharpen any more (3.11), so our RCAS runs after it, with `sharpness` as ever.

## Sizes and modes

The game draws at one size whatever we choose, so here a mode sets how large the **output** is: the kept part times the mode's stretch, and never more than the
headset's own size. The headset stretches the rest.

| Word | Stretch | Phases |
|---|---|---|
| `dlaa`, or `dlss_mode dlaa` | 1.0, only better edges | 16 |
| `dlss_mode quality` | up to 1.5 | 18 |
| `dlss_mode balanced` | up to 1.724 | 24 |
| `dlss_mode performance` | up to 2.0 | 32 |
| `dlss_mode auto` (default) | the gentlest that reaches the headset's size, at most Performance | |

With what we draw for a Quest 3 at 100 % (each eye keeps 2082 x 1440 of the game's 2560 x 1440, and the headset takes 3151 x 2161, 1.51 times as many):

| | Each eye is drawn at | Pixels, both eyes | On an RTX 3080 Ti, both eyes, preset K |
|---|---|---|---|
| `dlaa` | 2082 x 1440 | 6.0 million | about 1.7 ms, 240 MB |
| `quality`, and so `auto` | 3123 x 2160 | 13.5 million | about 3.4 ms, 500 MB |
| `balanced`, `performance` | 3151 x 2179 | 13.7 million | about 3.5 ms, 510 MB |

The times and sizes are read off the guide's table for output sizes (2.4), which has no RTX 3090: the 3080 Ti is the nearest to it. They were taken with a quarter of the
output's pixels going in, where we put in a half (`quality`) or all (`dlaa`), so a little more is likely [guess]. A frame has 13.9 ms at 72 a second. Presets L
and M would take 8.7 and 7.2 ms for `quality`: not on that card.

**So `auto` is right for an RTX 3090**: it comes to Quality, which gives the headset all the pixels it can show for 3 to 4 ms a frame. `dlaa` is the way back when that is too
much; the headset then stretches the picture 1.5 times itself, which is softer. At this size Balanced and Performance draw the same as Quality: the game's own size
does not change with the mode. They differ when the headset asks for more (the launcher's `scale`).

NGX itself is asked which render sizes a mode takes (3.2.2); if ours is not among them the next mode is tried, and then `spatial`. The output always has the shape of the
render (3.2.2.1).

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
| `` upscale: `dlss` is ready on this card: ... `` | It draws every pair that comes with its inputs |
| `upscaling: dlss draws, Quality` | It draws. With `standard draws, not dlss: ...` it does not, and the rest says why ([UPSCALE.md](UPSCALE.md#what-draws)) |
| `upscale: temporal: per second: ...` | How many pairs came with their inputs, how often a history began anew, the jitter |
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
