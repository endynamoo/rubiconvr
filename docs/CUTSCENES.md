# Cutscenes, movies, menus and loading: the states and where to read them (2026-12-21)

The owner: "Let's start getting an idea of the memory structures and addresses that we need for handling
cutscenes." Why (DESIGN 2, 5e): everything that isn't flying and fighting goes on the **theater screen**;
the head camera and native stereo are for play. So the mod must know, every frame, which of these is
showing: **play**, a **pre-rendered movie**, a **real-time scene**, a **briefing/dialogue**, a
**menu/pause**, a **loading or black screen**, and whether a scene can be skipped.

Rules as in [RE-NOTES.md](RE-NOTES.md) and [NATIVE-STEREO-RESEARCH.md](NATIVE-STEREO-RESEARCH.md):
`armoredcore6.exe` 1.9.0.0, image base `0x140000000`, no ASLR, `+X` = RVA, address = `0x140000000 + X`;
our own read-only static reading (dumpbin, Python `-I` string/cross-reference scans, private disassembly
to read what a reference does: no listings here); the game not run; no game data copied (the movie table
below lists names, sizes and the Bink header's size/rate fields only). Tags: **[static]**, **[public]**
(linked, our own words), **[Genkō]** (`docs/CUTSCENE-*.md` of Genkō, MIT, same author), **[guess]**.
Arxan and EAC are not analysed; only noted where they make a choice risky.

---

## Found since (2026-12-22): the two signs, and no hook

[static] unless marked; both read by `bridge/SceneObjects.h` for the director ([DIRECTOR.md](DIRECTOR.md)), logged at each
change. **Both seen live in the AC test's intro (run 68): on with the scene and the movie, off as control came.** In a mission: not yet. They replace the plans below for a Bink hook (that DLL ships with the game: it stays
untouched) and for reading step pointers.

**2.2 A real-time scene.** `+0x4E17A80` is `CSRemo` (vtable `+0x3A38FE0`); at `+0x08` it holds the `CSRemoMan` (vtable
`+0x3A3E818`). Bit 0 of the manager's `+0x150` is "a scene plays": the small function `+0x11DD630` reads just that and is
called from 62 places in the game. It is set in the Prologue steps, stays through Update and Epilog, and is cleared in
FinishWait and Finish.

**3.2 A full-screen movie.** `+0x4F2ECF8` is `CSMovie` (vtable `+0x3B4A188`, 0x170 bytes, made at `+0x1682E9C`). It keeps five movies: the
main one at `+0xF0`, and four at `+0x58`, 0x28 bytes apart [guess: the pictures inside menus]. A movie (`CSMovieIns`, vtable
`+0x3B4B438`) has "busy" at `+0x168` and "stop asked" at `+0x169`; `+0x16EE560` answers "is movie n busy" with the first. Busy goes on
with the request, before the first picture, and off in Wait_Request after the end. Who asks for the main one: the cutscene code
(`+0x11D10D6`), the title, and menus with a movie in a dialog (`+0x1004160`), so "busy" can also be a help page with a clip. In a
mission that is the big screen too, which is where a page like that can be read.

## 0. The short answer

1. **Movies: hook Bink in `bink2w64.dll`, not the exe.** The exe imports 23 Bink 2 functions
   (`BinkOpen`, `BinkNextFrame`, `BinkClose`, `BinkGoto`, `BinkPause`, `BinkShouldSkip`, ...) [static].
   Inline hooks on those exports in RAD's DLL give movie start/stop, the file, its size and frame timing,
   without touching Arxan's code. **But a Bink movie is not always full screen**: 4 movie texture slots
   (`SYSTEX_MOVIE_00..03`), a `MovieModelTex`, and many small movies (870x530, 1048x590) say movies also
   play inside menus and on models. Size + file name + the menu jobs decide "theater screen or not".
2. **Real-time scenes are FromSoftware's "Remo" system**, with step machines whose step tables are in
   `.data` at fixed addresses: **`CSRemoMan`** (`+0x4E17FD0`, 9 steps: Init, RegistWait, Prologue,
   PrologueWait, **Update**, Epilog, EpilogWait, FinishWait, Finish), `CSRemoIns` (`+0x4E17D50`),
   `CSRemoRes` (loading, `+0x4E18260`), `RemoPlayerImpl` (`+0x4FE6640`: Play, PlayFinish, **Jump**)
   [static]. A step object points at (or indexes) its current entry, so "which step is current" is a
   **data read** once the instance is found live. Lead for the instance: the global **`+0x4E17A80`**,
   written once with a new 0x128-byte object next to the `CSRemo`/`CSRemoStep` code [static, class by
   locality].
3. **The game already sorts its own states** for the audio engine: Wwise parameters named
   `IsPlayingCutScene`, `IsPlayingMovie`, `IsPlayingBriefing`, `IsPlayingInterlude`, `IsPause` [static].
   Exactly our list; their setters were not reached statically (by name, through Wwise), so they are a
   naming guide and a probe target, not yet a signal.
4. **Mission vs title/garage**: the game flow steps `TitleStep`, `InGameStep`, `MoveMapStep` (tables
   below): `MoveMapStep::STEP_MoveMap` = in a mission's world, every other step = loading or leaving.
5. **Skip**: the Options/Menu button skips scenes [public]; the game shows a menu job
   **`01_CutsceneKeyGuide`** (the key prompt) [static]; `BinkShouldSkip` and `BinkGoto` are imported.
6. **Not reused**: the old project's "empty depth = menu" (failed in missions, PRIOR-WORK 2) [live].

## 1. Pre-rendered movies (Bink 2)

### The files [static, read-only listing of `Game\movie\`]

**285 files, all `.bk2` (Bink 2, signature `KB2j`), 12.23 GB.** Frame rate 30 (278) or 29.97 (7).

| Group (names) | Count | Size (Bink header) | Length | Reading [guess] |
|---|---|---|---|---|
| `s10_..`, `s20_..`, `s30_..`, `s50_.._cutNNNN_00` | 7 | 3840x2160 | 20-144 s, 121-839 MB | story cutscenes rendered to movie; the name is the scene id format `s**_**_****_cut****_**` the exe knows (`+0x3B4A4E0`) |
| `s00_00_0000_cut0000_01`, `s00_20_*` | 3 | 1920x1080, one 4K | 2-5 s | short intros/logos |
| `1010`-`1012`, `1210`, `1840` | 5 | 870x530 / 1920x1080 | 23-126 s | mixed |
| `2000`-`2080` | 9 | 1920x1080 | up to 106 s, 917 MB | chapter movies |
| `20100`-`22500`, `30110`-`35000`, `40000`-`41100`, `50100`-`51100`, `60000`-`60200`, `79000`-`79900` | ~48 | 1920x1080 (some 1048x590) | 11-146 s | per-mission movies (briefing/intermission ids) |
| `6000`-`6310` | 17 | 870x530, 800x300 | 7-11 s | small panels (menus) |
| `7000`-`7130` | 8 | one 4K, 1920x1080, 1280x720 | up to 232 s | 7010/7030 ~230 s: endings/staff roll |
| `8000`-`8508` | 120 | 1806x1016 | 12-28 s | many short clips: help/tutorial or arena previews |
| `14100`-`16200` | 46 | 1048x590 mostly | 7-30 s | small panels; `16100`/`16200` = 1.5 MB, 180 s: placeholders |
| `dummyMovie`, `menu_monitor_noise` | 2 | 1920x1080, 1066x460 | | menu filler (`MENU_Dummy*Movie` names `+0x3B48598..`) |

So **size alone is a usable hint**: 4K and 1920x1080 long movies are full-screen scenes; 870x530,
1048x590 and 1806x1016 are probably drawn into a menu window [guess]. The exe also asks for
`movie:/2k/` (`+0x3B4A300`), a folder this install does not have [static].

### The exe's side [static]

- Imports from `bink2w64.dll` (IAT `+0x53CA5EC`): `BinkOpen`, `BinkClose`, `BinkNextFrame`, `BinkWait`,
  `BinkGoto`, `BinkPause`, `BinkShouldSkip`, `BinkDoFrameAsyncMulti`, `BinkDoFrameAsyncWait`,
  `BinkStart/RequestStop/WaitStopAsyncThread`, `BinkRegisterFrameBuffers`, `BinkGetFrameBuffersInfo`,
  `BinkGetRealtime`, `BinkControlBackgroundIO`, `BinkSetIOSize`, `BinkSetMemory`, `BinkSetSoundTrack`,
  `BinkSetSoundSystem2`, `BinkOpenXAudio2`, `BinkSetVolume`, `BinkSetSpeakerVolumes`. A second copy of
  the names sits in `.rdata` `+0x4CA6E1A..` [guess: resolved again by name]. **Decoding runs on Bink's
  own async threads into frame buffers the game registers; the game converts them to a texture itself**
  (no Bink GPU API is imported).
- `CSMovie` (`..\Source\Sys\Movie\CSMovie.cpp`, `+0x3B49AB8`) and a per-movie step machine **`CSMovieIns`**,
  table `+0x4F2EDB0` (10 entries of 16 bytes {function, name}): Init, Wait_Request, Init_Setup,
  Wait_Setup, Finish_Setup, Init_Play, **Wait_Play**, Finish_Play, Wait_Finish_Play, Finish.
  Script hooks `MovieSetup`/`MovieEnd`; `movie:/%s%s.bk2` (`+0x3B49A70`); `CutSceneMovie`,
  `MovieModelTex`, `SYSTEX_MOVIE_00..03` (four slots), a debug `%smovielog.txt`.
- Menu jobs that show a movie: `01_Movie` (`+0x38F0E50`), **`01_MovieForBriefing`** (`+0x38F0E68`),
  `02_HelpMovie`, `05_StaffRoll`; `EndingStep` (`+0x4E18DC0`: PlayEndingMovie, PlayEndingMovieWait,
  NextLapQuestion); `CSMissionResultMenuViewModel::GetPlayIntermissionMovieIDs` (`+0x395EE90`).

### The proposed primary movie signal: hooks in `bink2w64.dll`

Inline hooks (our usual hook library) on the DLL's exports, installed when the DLL is loaded; **no
patch in the exe and no IAT write** (the exe's import table may be watched; RAD's DLL is a third-party
module like `dxgi.dll`) [guess, measured by the probe's tolerance run]:

| Hook | Logs / gives |
|---|---|
| `BinkOpen(name, flags)` → handle | start; the name (a path or a `movie:` handle: the probe shows which); the handle's width/height/frames/rate are also in our own read of the same file's header |
| `BinkNextFrame` / `BinkDoFrameAsyncMulti` | a frame per call: "playing now", frame timing (30 fps vs the headset), stalls |
| `BinkPause`, `BinkGoto` | paused (pause menu over a movie), seek (skip) |
| `BinkShouldSkip` | the game asking whether to drop a frame |
| `BinkClose` | end, and how long it played |

**Full-screen rule [guess, to tune live]:** a handle that is open and advancing, 1920x1080 or 4K, while
no menu job other than `01_Movie`/`01_MovieForBriefing` is shown → theater screen at the movie's
16:9. 870x530/1048x590/1806x1016 → leave it to the menu logic (it is inside a menu).
Lesson from Genkō: a movie runs on its own decoder clock, so the game's fast-forward does not skip it,
and "movie ran in the last 0.3 s" is the robust test, not open/close alone [Genkō CUTSCENE-SKIP/POV].

## 2. Real-time scenes (Remo)

| What | Where | Tag |
|---|---|---|
| Classes | `CSRemo` (`+0x3A38C4C`), `CSRemoMan` (`+0x3A3DF40`), `CSRemoIns`, `CSRemoStep`, `CSRemoRes`, `CSRemoEnv` (+ Sfx/Sound slots), `FD4RemoManager` (`+0x4238AE8`), `RemoPlayerImpl`, `FD4RemoHkxRepository`, `CSFD4RemobndFileCap`; folder name `FD4/Core/Remo` | [static] |
| **`CSRemoMan` steps** | table **`+0x4E17FD0..+0x4E18060`**: Init, RegistWait, Prologue, PrologueWait, **Update**, Epilog, EpilogWait, FinishWait, Finish | [static] |
| `CSRemoIns` steps (one scene) | `+0x4E17D50`: Init, Play_Init, Play_WaitSoundRes, **Play_Wait**, Finish, Finish_Wait, DummyForWarp_Init/Update/Finish | [static] |
| `CSRemoStep` | `+0x4E17B20`: Init, Update, Finish | [static] |
| `CSRemoRes` (loading a scene) | `+0x4E18260`: 15 steps from Load_Init to ResourceIsReady, Unload, ResourceIsEmpty | [static] |
| `RemoPlayerImpl` (the player) | `+0x4FE6640`: Empty, Load, LoadWait, Unload, UnloadWait, Stop, PlayStart, **Play**, PlayFinish, **Jump**, PartialUpdate | [static] |
| Instance lead | global **`+0x4E17A80`**: set once to a new 0x128-byte object (`+0x11E042A`), constructor `+0x11DC9D0`, beside the `CSRemo` reflection code `+0x11DC99A` | [static], class [guess] |
| Files | `cutscene:/%s.cutscenebnd` (`+0x3A41D38`), `cutscene:/%s_%02d.tpfbnd`, `data0:/cutscene` | [static] |
| Scene graphics | `CutsceneGPARAM`, `CutsceneGparamWeatherParam`, `CutsceneGparamTimeParam`, `Cutscene.IsCutsceneUsePlanarReflection` (`+0x3B5B720`), `Cutscene.IsCutsceneUseAc4KTex`, `GarageCutsceneParam`, `SoundCutsceneParam`, `CutsceneMapIdParam` | [static] |
| Debug overlay | `Cutscene.DbgLayout.*` (CutName, Phase, Frame, Timer, FPS), `[CutScene] %s`, `cutScenePhase.txt` | [static] |
| A Remo scene may be swapped for a movie | `CutSceneMovie` + the `s**_cut**` movie names | [static] + [guess] |

**FD4 step tables** are 16-byte entries {step function, wide name} written at start-up (e.g. `+0x1C7C08`
on for `CSRemoMan`) [static]. The step object's current step is then a pointer into, or an index of,
that table [guess: the usual FD4 step template]. So: **find the instance once, then one aligned read per
frame names the current step**, no code touched.

**Which camera:** the AC's camera is `ChrFollowCamACV` (`+0x37D2E78`); `CSCamera` (`+0x4E09E80`) holds four
perspective cameras [static, NATIVE-STEREO 2]. Which of the four a Remo scene drives is **not known**
[guess: the scene writes the rendered camera while the follow camera stops updating]. The probe compares
each of the four 4x4s with the view in the main pass's constant buffer (NATIVE-STEREO 1) per frame.
Genkō's warning applies: a cutscene sets its own near plane and depth of field per shot, made for its
camera, not the player's eyes [Genkō CUTSCENE-FLICKER]; stereo for a scene must keep our own near/DoF.

## 3. Menus, briefings, dialogue, loading, fades

| State | Names and addresses | Tag |
|---|---|---|
| Game flow | `TitleStep` `+0x4E1A710` (InitMenu, BeginLogo, BeginTitle, BeginNewGame, **PlayGame**, GameStepWait, EndFlow, NextLap, **MenuJobWait**, Finish); `GameRootStep` `+0x4E19000`; `TitleFlowStep` `+0x4E08200` | [static] |
| In a mission | `InGameStep` `+0x4E19530` (… MoveMap_Init, **MoveMap_Update**, MoveMap_Finish); `MoveMapStep` `+0x4E19B00` (20 steps: MsbLoad … ScriptLoad … CreateDrawPlan … TexStabilizeWait, **MoveMap**, Cleanup, Finish); `InGameStayStep` `+0x4E192C0` | [static] |
| Mission end | `CSEventShowResultMapExitStep` `+0x4E13520` (ShowResult, Save, WaitMapExit); `02_MissionResult` | [static] |
| Menus | `CSMenuMan` (`+0x38F1F28`, instance lead: global **`+0x4E155E0`**, made once at `+0xCD3F00`, near the class [guess]); `CSMenuAutoNavigation` `+0x4E14A20` (Wait_TitleGarageIngame, Navigating_InGarage, Ingame_Wait…); menu jobs (Scaleform screens) `01_GarageTopMenu`, `02_Mission_Top`, `02_Mission_Preparing`, `02_Title`, `05_000_Title` | [static] |
| Briefing | `01_MovieForBriefing`, `BriefingMenu`, `Condition:BriefingMenu` (`+0x3882518`); Wwise `IsPlayingBriefing` | [static] |
| Radio/dialogue | talk debug fields `m_isTalking`, `m_isSkipDisable`, `m_curTalkerId`, `m_curBlockTalkId` (`+0x3B7D9C0..`); `CSWorldTalkMan`, `CSChrTalkModule`; `03_060_TalkChoice1..3`; Wwise `IsPlayingInterlude` [guess: the between-mission talks] | [static] |
| Loading | `04_NowLoading`, `02_NowLoading_Sortie`, `02_903/904_NowLoading2/3`; `CSNowLoadingHelper`; `CSFakeLoadingScreen`; `CSRemoRes` loads | [static] |
| Fades / black | `CSFade` (`+0x3A75E2C`), `01_FadeScreen_Middle/Low`, `01_900_Black`, `01_MessageBox_BlackBG`, `CameraFadeParam` | [static] |
| Pause | Wwise `IsPause`, `SystemPause`/`SystemResume` (`+0x3B1C418`) | [static] |
| Audio state names | `IsPlayingCutScene` `+0x3B1C0A8`, `IsPlayingMovie` `+0x3B1C320`, `IsPlayingBriefing` `+0x3B1C358`, `IsPlayingInterlude` `+0x3B1C388`, `IsPause` `+0x3B1C2F8`; each built at start-up into a `.data` record (e.g. `+0x4E2AB10`, `+0x4E2AFE0`) with a qword at +0x30 and a float 1.0 at +0x38 | [static]; whether the record holds the live value: [guess, the probe reads it] |

**Telling "player has control" apart (proposal):** control = `MoveMapStep` on `STEP_MoveMap` **and**
`CSRemoMan` not in Prologue..EpilogWait **and** no full-screen Bink handle advancing **and** no pause/menu
job **and** not a black fade. Each piece is a read; the order of trust is set by the probe (section 5).

## 4. Skipping

- The **Options (PS) / Menu (Xbox)** button skips cutscenes; one guide says pre-mission chatter is
  skippable too [public: [Destructoid](https://www.destructoid.com/?p=397916),
  [xboxplay.games](https://xboxplay.games/armored-core-6/how-to-skip-cutscenes-in-armored-core-6-44118)].
  The PC key is not confirmed.
- The game shows a **`01_CutsceneKeyGuide`** menu job (`+0x38F0E90`, used at `+0xCCE039`) [static]:
  the on-screen skip prompt. A Remo scene can jump (`RemoPlayerImpl::STEP_Jump`); a movie can seek or
  close (`BinkGoto`, `BinkClose`); talk has `m_isSkipDisable` [static].
- **For the mod:** in VR the player's Menu button goes to the game's own skip (input via our OpenXR
  intents, DESIGN). We only need to **see** that a skip happened: `BinkClose` early (frames played <
  frames) or `RemoPlayerImpl`/`CSRemoMan` jumping to Epilog. Whether a scene is skippable: the key-guide
  job showing [guess]. Genkō's lesson: a scene may opt out of skipping, and "seen before" did not matter
  there [Genkō CUTSCENE-SKIP].

## 5. Live probe plan (read-only, armed by `cutscene_probe.txt`)

All reads from **our own thread** (the Present hook's thread or a 30 Hz timer), each through a guarded
read (`VirtualQuery` + SEH), never writing game memory. Log to `Game\rubiconvr_cutscene.log`; one line per
**change**, plus a 1 s summary. The run is recorded (record every test).

**A. Hooks (outside the exe only):**
1. DXGI `Present` (exists): frame count, back-buffer size, and the **mean luminance of a 16x16 downsample**
   of the back buffer every 10th frame (black fades, letterbox bars: top/bottom rows black).
2. New: `bink2w64.dll` exports as in section 1; log open (name/handle, WxH from the handle or our header
   read, frame count, rate), first and every 30th frame, pause, goto, close (frames played).

**B. Data reads each frame (addresses absolute = `0x140000000 + RVA`):**
3. Step tables (fixed): for each of `CSRemoMan`, `CSRemoIns`, `CSRemoStep`, `RemoPlayerImpl`, `CSMovieIns`,
   `InGameStep`, `MoveMapStep`, `TitleStep`, `EndingStep`, `CSMenuAutoNavigation`,
   `CSEventShowResultMapExitStep`: keep the entry range.
4. **Instance discovery, once per minute:** take the candidate globals (`+0x4E17A80`, `+0x4E155E0`, and
   every `.data` qword written by a "create once" site, ~1 400 from our static list shipped as a table);
   follow each pointer; scan the object's first 0x400 bytes for (a) a qword inside a step-table range
   (current entry pointer) or (b) a pointer to an object that has one. Log `global → offset → class`.
   This finds `CSRemoMan`, `CSMovieIns` and the flow steps without any code hook.
5. Once found, per frame: each step object's **current step name**; log every change with the time.
6. The five Wwise records (`+0x4E2AB10` … +0x30/+0x38): log any change (go if they flip with the state).
7. `CSCamera` (`+0x4E09E80`): for the four cameras, which matrices changed this frame and the distance
   between camera 1's position and the others; flag when the rendered camera stops matching the follow
   camera.

**C. The session (one run, the owner plays):** title (logo movie) → garage → mission select →
briefing → sortie loading → mission start (movie or Remo) → gameplay → pause menu over play → an
in-mission scene/radio talk → a skip (Menu button) in one scene and one movie → mission end → result →
back to garage. The owner says each transition aloud or presses F9 (a marker line in the log).

**D. Go / no-go per signal:**

| Signal | Go if | Safety |
|---|---|---|
| Bink hooks | every full-screen movie has open→frames→close; sizes match the table; menu panels are the small sizes | DLL hooks; no-go if the game faults or Arxan reacts after install (then fall back to the `CSMovieIns` step read) |
| `CSRemoMan`/`RemoPlayerImpl` step | Prologue..Epilog brackets every in-engine scene, Idle/Init in play, also when skipped | data read only |
| Flow steps (`MoveMapStep`, `TitleStep`) | `STEP_MoveMap` exactly while in a mission world | data read only |
| Wwise records | they flip with movie/cutscene/briefing/pause | data read only; may be names only (then dropped) |
| Luminance/letterbox | black frames line up with fades and loads | our own image read |
| Camera compare | the scene's camera is one fixed slot | data read only |

Ranking before the probe (reliability × safety): **1 Bink DLL hooks** (movies), **2 Remo step read**
(scenes), **3 flow steps** (mission vs everything else), **4 menu jobs via `CSMenuMan`** (briefing, pause,
loading: needs its layout found live), 5 Wwise records, 6 image luminance (a tie-breaker, never alone:
the old depth heuristic shows image guesses fail).

## 6. Not done here

- `CSMenuMan`'s list of shown menu jobs (the layout is found live from the job name strings above).
- Which perspective camera a scene drives; whether scenes allow stereo (their near/DoF; Genkō's fixes).
- The PC skip key, and whether `01_CutsceneKeyGuide` shows for every skippable scene.
- Licences: no outside structures library was used (the FromSoftware structures library with a non-AI
  licence was not read).
