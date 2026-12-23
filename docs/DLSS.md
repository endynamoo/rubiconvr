# NVIDIA DLSS per eye

Written 2026-12-23 (feat/dlss). **DLSS has never run in this mod.** There is no NVIDIA card here: everything below was compiled, run against stand-ins, or run
up to the point where NVIDIA's own library says no to a card of another maker. What only an RTX card can show is listed under
[What has never been tried](#what-has-never-been-tried).

It is a second upscaler beside FSR ([UPSCALE.md](UPSCALE.md)), behind the word `dlss` in `rubiconvr_upscale.txt`, which the launcher's Upscaling sets. It is an
experiment, **not out yet: it waits for [NVIDIA's approval](#nvidias-licence)**, and an [add-on](#the-add-on): the mod has no line, library or
file of NVIDIA's in it, and without the add-on, or on any other card, `dlss` draws as `spatial`.

Facts marked with a number are from NVIDIA's DLSS Programming Guide 310.6.0 (its section), names and values from the headers of the DLSS SDK v310.9.16.
Both are in [NVIDIA's repository](https://github.com/NVIDIA/DLSS/tree/v310.9.16).

## What happens with `dlss` in the file

1. **At the start** the mod looks for the add-on, `rubiconvr_dlss.dll`, and for `nvngx_dlss.dll` beside `rubiconvr.asi`, and checks that they are what they say they are
   ([whose file it is](UPSCALE.md#whose-file-it-is-2026-12-23)). It loads neither.
2. **When the headset's session begins**: is the headset's graphics card NVIDIA's? Only then the add-on is loaded, and NGX, NVIDIA's library in it, is asked whether
   card, driver and Windows can do DLSS, and started. On an AMD or Intel card nothing of it is ever loaded.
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

## The add-on

NVIDIA's software may not become part of an open source project (their licence, 4.e), and most players have no use for it. So it is a zip of its own beside the mod's
in the same release, `RubiconVR-v<version>-DLSS.zip`, with exactly these files, which go beside `rubiconvr.asi`:

| File | What it is |
|---|---|
| `rubiconvr_dlss.dll` | Our thin layer with NVIDIA's static NGX library linked in: the only file of ours with NVIDIA's code |
| `nvngx_dlss.dll` | DLSS itself, unchanged, signed by NVIDIA |
| `DLSS-README.txt` | What it is, whose it is, how to be rid of it ([its text](../third_party/nvidia-dlss/DLSS-README.txt)) |
| `licences\NVIDIA-DLSS-SDK.txt` | NVIDIA's licence |
| `licences\NVIDIA-DLSS-third-party.txt` | The notices of the software inside NVIDIA's DLL |

- **The mod is one build for everybody.** It asks the add-on for one table of functions (`DlssAddon.h`): plain data, one exported function, a number that goes up with
  every change of the table.
- **It takes only its own.** The add-on must have the mod's version and the table's number. Any other is left alone, with one line that says why. A build may also be told the one hash
  to take (`RUBICONVR_DLSS_ADDON_SHA256`); our releases are not, so that the add-on can be added to a release that is out already. That the file is ours is checked
  when it is fetched, against the release's `SHA256SUMS.txt`.
- **Nothing in it can end the game.** It is loaded by its full path, and every call is guarded: an exception or a crash inside it ends in `spatial`; after a crash it is not
  called again in that run.

## In the code

| File, in `src/upscale/` | What it is |
|---|---|
| `DlssMath.h` | Modes, sizes, flags, what inputs must be, each reason why not. Pure |
| `DlssApi.h` | What we ask of NGX, as a table of calls with no type of NVIDIA's |
| `DlssEyes` | Is it there (`Runtime`); two features, one per eye, each with its own history (3.17) (`Eyes`) |
| `DlssStereo` | What `StereoUpscale.cpp` calls: the files, the card, the features' own command list |
| `DlssLoad` | The add-on from the mod's side: checked, loaded, guarded |
| `DlssAddon.h` | The contract between the two |
| `DlssAddon.cpp`, `DlssNgx`, `DlssAddon.rc` | The add-on: only with `RUBICONVR_DLSS=ON`. `DlssNgx` is the only file that sees a header of NVIDIA's; it compares all our numbers with theirs while it compiles |

- NGX is not thread safe (5.2.4): the XR thread calls it, and while the features are made only the thread that makes them does.
- It changes the command list's descriptor heaps, root signature and pipeline (5.4). `Record` sets our heap again, `SpatialPass::Draw` all the rest.
- Old features are released only with the headset's queue idle (5.5). New ones are made aside ([UPSCALE.md](UPSCALE.md#no-stall-at-the-start-2026-12-23)); `spatial` draws until then.
- Each eye's very first picture from new features is drawn there too, from empty textures, and never shown: such a picture is said to come out half black at times. Nobody here
  has seen that.
- NGX may write into `%LOCALAPPDATA%\RubiconVR\ngx` and nowhere else that we know of. Uninstall removes it. Its log lines come into `rubiconvr.log`, at most 60.

## Build it

Off by default. `RUBICONVR_DLSS=ON` builds the add-on as well; the mod itself is the same either way.

```powershell
powershell -ExecutionPolicy Bypass -File tools\fetch_dlss_sdk.ps1 -Out D:\sdk\nvidia-dlss-310.9.16
cmake -S . -B build\nvidia -DRUBICONVR_DLSS=ON -DRUBICONVR_DLSS_SDK=D:/sdk/nvidia-dlss-310.9.16
cmake --build build\nvidia --config Release --target rubiconvr rubiconvr_launcher rubiconvr_dlss dlss_ngx_selftest
powershell -ExecutionPolicy Bypass -File tools\make_dlss_package.ps1 -Sdk D:\sdk\nvidia-dlss-310.9.16 -Out D:\dlss-addon
powershell -ExecutionPolicy Bypass -File tools\make_nvidia_test_package.ps1 -Sdk D:\sdk\nvidia-dlss-310.9.16 -Out D:\nvidia-test
```

The first line fetches ten files from NVIDIA's repository at the tag v310.9.16 and checks the SHA-256 of each. They stay outside this repository. The library is
`nvsdk_ngx_s.lib`, the one for the static C runtime, which our DLLs have (5.1.1). The last two pack: the add-on alone, as a release has it, and the private tester's folder, with the
mod and the add-on together; add `-Amd` and `-Sounds` for the two files a release gets from elsewhere.

`tools\check_release_files.ps1` keeps the two apart: anything of NVIDIA's in the mod's own package fails, code or licence; with `-Addon` it wants exactly the five files, NVIDIA's DLL
and licence by their hash. The release workflow builds the add-on only when asked, in a job of its own, and then drafts both zips ([RELEASING.md](RELEASING.md)).

## NVIDIA's licence

Read on 2026-12-23: *NVIDIA RTX SDKs License*, v. March 14, 2024, with its supplement. This is our reading, not a lawyer's. The mod's own MIT licence does not change.

| Clause | What it says | What we do |
|---|---|---|
| 1.c | We may "Distribute any software and materials within the SDK [...] as incorporated in object code format into a software application" | The add-on is part of the mod, for the mod alone |
| 2.a | "An application must have material additional functionality, beyond the included portions of the SDK." | A whole VR mod; DLSS is one way it can draw |
| 2.b | The notice "This software contains source code provided by NVIDIA Corporation." with derivative works of their sample code | We have none of their sample code; their helper headers are compiled in, so the notice is in `DLSS-README.txt` and in the DLL's own details |
| 2.c | "terms at least as protective as the terms of this license", with the grant, the restrictions and NVIDIA's rights; protect the users' privacy | [TERMS.txt](../third_party/nvidia-dlss/TERMS.txt), accepted in the launcher before anything is fetched; the whole licence comes with the files, holds for the player too, and counts where it differs |
| 2.d | Tell NVIDIA of use against the licence that we know of | The maintainer, if it happens |
| 4.a | No reverse engineering, no notice removed | `nvngx_dlss.dll` is unchanged, checked by its hash; forbidden to the player in the terms |
| 4.b | "you may not distribute or sublicense the SDK as a stand-alone product" | The add-on does nothing without the mod: our DLL gives its table to the mod of the same version only |
| 4.c | Not "sponsored or endorsed by NVIDIA" | Said in the terms and in `DLSS-README.txt`; in the launcher's About with the words of supplement 7.1 b |
| 4.e | Not "in any manner that would cause it to become subject to an open source software license" | A zip and a DLL of their own; nothing of NVIDIA's is in the repository or in the mod's zip; MIT asks nothing of what lies beside it |
| 4.f, 15 | No critical use; export rules | In the terms |
| Supplement 1 | "only for their use in systems with NVIDIA GPUs" | The launcher offers it only there, the mod loads it only there |
| Supplement 6.1 | NVIDIA may update it over the internet | In the terms |
| Supplement 6.2 | Technical issues of a public release: "you will work to quickly address" them; NVIDIA may switch it off as a last resort | One zip can be taken out of a release without touching the mod |
| Supplement 7.1 b | "you must attribute the use of the applicable SDK and include the NVIDIA Marks on splash screens, in the about box of the application (if present), and in credits" | **Open:** while DLSS waits for the approval, the launcher's About says only that. The words must go in there before the add-on is public (`src/launcher/Pages.cpp`). They are in `DLSS-README.txt`; there is no splash screen. The Marks, as 7.2 c names them, are the words "NVIDIA RTX" and "NVIDIA GeForce RTX" |

The programming guide (4.2.3) asks for the notices of the software inside the DLL: `third_party/nvidia-dlss/THIRD_PARTY.txt`.

**What a human has to decide**, before the add-on is public:

1. **To accept the licence** in their own name, as an adult (its second paragraph); 4.g is a promise to pay for damage from use against it.
2. **NVIDIA's approval of the Marks.** 7.2 c: "submit a sample of each proposed use of NVIDIA's Marks at least two (2) weeks prior to the desired implementation of such use to
   obtain NVIDIA's prior written approval". 7.1 a asks the same for naming NVIDIA as a supplier on a website. So the About text, the readme and any post that says
   "NVIDIA DLSS" should go to them first. Whether the words are enough or a logo has to be shown is a question for that letter; we read "NVIDIA Marks" as the
   words. No clause we found lets this wait until after the release.
3. **To tell NVIDIA of the release.** Supplement 4 asks for it "prior to commercial release of an application (including a plug-in to a commercial application)". The mod is free, but
   it is for a game that is sold. Telling them costs a form: <https://developer.nvidia.com/sw-notification>.
4. **Questions on the licence** go to <nvidia-rtx-license-questions@nvidia.com> (19): whether a free, open source mod with a closed add-on is what they mean by 1.c would be a good one.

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
version first (both have the same number, and the launcher would open the old one), Install, choose DLSS, play, compare Quality, DLAA and Standard while playing,
answer five questions, send the report. The add-on's files lie there already, so the launcher fetches nothing. No Repair and no Update: they fetch the public files.

## Tested, 2026-12-23

On a PC without an NVIDIA card, with Direct3D's debug layer.

| Test | What it shows |
|---|---|
| `dlss_math_selftest` | The words, the fallback, modes and sizes, flags, what inputs must be, and every reason why not |
| `dlss_eyes_selftest` | Against a stand-in for the table: two features, each eye its own textures, jitter, vectors and new starts, never both mixed; NGX not touched without an NVIDIA card, file or folder; features released before NGX stops |
| `stereo_upscale_selftest` | The stereo path itself on the graphics card, with a stand-in that paints one colour: each eye gets its own picture, `spatial` whenever DLSS has nothing or refuses, live changes, no error from the debug layer. With AMD's DLL beside it, `fsr` runs through the same place for real |
| `dlss_addon_selftest` | The add-on from the mod's side, against a stand-in DLL: missing, not the right file, of another version, throwing when it starts or makes a feature, crashing while it draws or while it is loaded: always a reason, `spatial`, and no crash |
| `checked_dll_selftest` | Whose file it is, and that nobody can swap it between the look and the load |
| `dlss_ngx_selftest` (only with `RUBICONVR_DLSS=ON`) | The real add-on with NVIDIA's real library. Their helpers write our values under the right names; on this PC the mod says "the graphics card is not NVIDIA's", with nothing of NVIDIA's loaded. Asked all the same, through the add-on, NGX answers "platform error" and "feature not supported" and comes back at once |

The last one makes two features and draws eight frames if it finds an RTX card and `nvngx_dlss.dll` beside it. That part has never run.

## What has never been tried

- **DLSS itself**: that NGX starts, that the features are made, what they draw, how long it takes and how much memory they need, and whether it goes well inside the
  game's process.
- That NGX takes our project id, and that it finds the DLL in the mod's folder when it is asked from a DLL of ours beside it.
- The render sizes a mode really takes. Ours have to be at least half of the output; the guide does not promise that for every mode.
- The signs of the jitter and of the vectors. A wrong one shakes or smears the picture, and only looking at it shows which (`dlss_flip`).
- Whether the first picture is really bad, whether K is the best model for this game, and the picture in motion.
- The answers for an old driver, an old card and a denied program: the texts are tested, the cases are not.
