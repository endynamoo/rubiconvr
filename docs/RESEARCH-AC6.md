# Rubicon Eyes: public research on Armored Core VI (2026-12-21)

Clean room: public sources only (news, Steam forum posts, wikis, mod pages' descriptions and READMEs).
No other mod's code was read; no decompiled code; nothing about defeating EAC. Every fact has a link.
**[guess]** marks anything inferred. **[snippet]** marks a fact taken from a search engine's summary of a
page that refused our fetch (Nexus Mods, PCGamingWiki, me3.help and Destructoid return 403 to automated
reads): treat those as leads to confirm by hand.

The game was still downloading, so nothing here comes from the install. Everything about files must be
checked against the real folder once it lands.

---

## 1. Starting without EAC

### Install layout and exe names
- The Steam install has a `Game` folder holding **`start_protected_game.exe`** (the Easy Anti-Cheat start
  program, which Steam runs on Play) and **`armoredcore6.exe`** (the game itself).
  [Steam thread A](https://steamcommunity.com/app/1888160/discussions/0/597389252535259264),
  [Steam thread B](https://steamcommunity.com/app/1888160/discussions/0/3820795131606576823)
- Same pattern as Elden Ring (`start_protected_game.exe` + `eldenring.exe`).
  [Windows Central](https://windowscentral.com/how-disable-anti-cheat-elden-ring)
- The Steam store page lists **Arxan** (anti-tamper) and **Easy Anti-Cheat**; no Denuvo.
  [Gamepressure](https://www.gamepressure.com/newsroom/ac6-will-use-arxan-and-easy-anti-cheat/z85c79),
  [PCGamesN](https://www.pcgamesn.com/armored-core-6-fires-of-rubicon/steam-drm),
  [VideoGamer](https://www.videogamer.com/guides/armored-core-6-denuvo-drm-protection)

### How players start offline without EAC
- **Most common in public posts:** rename `start_protected_game.exe` (to `.old`/`_bak`), copy
  `armoredcore6.exe` and name the copy `start_protected_game.exe`, so Steam's Play button starts the game
  exe. Undo by restoring the original; Steam's "verify files" also restores it. (thread A, thread B)
  - This changes the install folder and is undone by verification. Not our route (section 8).
- **Starting the exe directly:** a forum post says to put a **`steam_appid.txt` containing `1888160`** in
  `Game` and run `armoredcore6.exe` [snippet; exact thread not pinned down]
  ([lead](https://steamcommunity.com/app/1888160/discussions/0/3820795131605404845)). This is the standard
  Steamworks way to run a Steam game outside Steam's launch path [guess]. Steam must be running.
- **Mod launchers start the game exe themselves:** the AC6 co-op mod's launcher
  (`ac6_for_coop_launcher.exe`) "does not enable Easy Anti-Cheat or connect to FromSoftware's matchmaking
  servers" [snippet] ([PCGamesN](https://www.pcgamesn.com/armored-core-6-fires-of-rubicon/co-op-mod-download));
  ModEngine2's `launchmod_armoredcore6.bat` is used for modded play while Steam's Play stays vanilla
  [snippet] ([Nexus 252](https://nexusmods.com/armoredcore6firesofrubicon/mods/252)).
- The ac6-freecam README: its DLL must be injected "without EAC enabled".
  [vswarte/ac6-freecam README](https://github.com/vswarte/ac6-freecam)

### What the game does without EAC
- Players report it **drops into offline mode automatically** ("should automatically kick you into
  Offline Mode", thread A; "blocks you from going online completely", thread B).
- Lost offline: AC share codes, PvP, ranked (thread A).
- The campaign is fully playable offline; the game has a launch setting to skip connecting.
  [Destructoid](https://destructoid.com/?p=397309) [snippet]
- Players advise not taking a no-EAC save back online — anecdotal (thread B).

### Saves
- `%APPDATA%\ArmoredCore6\<steam id 64>\`; main save **`AC60000.sl2`** plus `AC60000.sl2.bak`.
  [GamerTweak](https://gamertweak.com/save-file-location-ac6),
  [PartitionWizard](https://www.partitionwizard.com/news/armored-core-6-save-file-location.html)
- Back up the whole numbered folder: mod tools add other extensions (`co2`, `mprev`, `ff`). [snippet]
  ([guide](https://androidexperto.com/how-to-back-up-armored-core-6-saves-before-installing-mods/))
- Close AC6 before sleeping the PC or risk the save.
  [PC Gamer](https://pcgamer.com/psa-shut-down-armored-core-6-before-putting-your-pc-to-sleep-or-risk-your-saves)
- **How offline mods keep saves apart: a different extension.** *alt-saves* (Elden Ring and AC6) makes the
  game use **`.mod`** instead of `.sl2` (`.mod.co2` for co-op), set in `altsaves.toml`; it warns that a
  *late* load lets the game touch the vanilla save first. Archived; its README says save override is now
  built into **me3**. [alt-saves README](https://github.com/vswarte/alt-saves)
- The co-op mod uses its own save (users duplicate `AC60000.sl2`; one page names `AC60000.MOD.co2`)
  [snippet, unclear which is current] ([Nexus 6](https://nexusmods.com/armoredcore6firesofrubicon/mods/6?tab=posts)).

## 2. Loading a DLL

- **ModEngine2** (archived, succeeded by me3): its launcher "starts the game with modengine2.dll already
  loaded"; sideloading as `dinput8.dll` is optional. AC6 builds use `launchmod_armoredcore6.bat` and
  `config_armoredcore6.toml`, whose **`external_dlls = [...]`** loads extra DLLs.
  [ModEngine2 README](https://github.com/soulsmods/ModEngine2),
  [ac6-freecam README](https://github.com/vswarte/ac6-freecam)
- **me3** (Mod Engine 3, Apache-2.0, `garyttierney/me3`): "extends FROMSOFTWARE games with the ability to
  load custom assets and code"; ME3 Manager lists AC6; AC6 mods ship `.me3` profiles.
  [SignPath](https://signpath.org/projects/me3), [ME3 Manager help](https://2pz.github.io/me3-manager-help),
  [Nexus 349](https://www.nexusmods.com/armoredcore6firesofrubicon/mods/349) [snippet]. me3.help's AC6
  steps unverified (403).
- **ChurchGuard's Lazy Loader**: proxy DLL + `dllMods` folder next to the exe; listed by ac6-freecam as an
  AC6 option. [ac6-freecam README](https://github.com/vswarte/ac6-freecam),
  [DS3 post](https://www.nexusmods.com/darksouls3/mods/677?tab=posts) [snippet]
- **Elden Mod Loader** (same engine family): a `dinput8.dll` proxy loading a `mods` folder.
  [EldenRingModLoader](https://github.com/techiew/EldenRingModLoader)
- **ERVR** (Elden Ring VR): a **ReShade add-on via ReShade's `dxgi.dll`**, or from a dinput8 loader's mods
  folder. [snippet] ([Nexus ER 10711](https://nexusmods.com/eldenring/mods/10711))
- **Proxy names AC6 is known to load:** no AC6-specific statement found. [guess: `dinput8.dll` works, as on
  ER/DS3/Sekiro; `dxgi.dll` works but collides with ReShade.] Confirm with Process Monitor.
- **Ultimate ASI Loader** works as `dinput8.dll` in x64 games; no AC6 report found.
  [Ultimate-ASI-Loader](https://www.github.com/ThirteenAG/Ultimate-ASI-Loader)
- **Protections:** Arxan is present. Reports of it crashing modded AC6 are anecdotal
  ([Steam](https://steamcommunity.com/app/1888160/discussions/0/3820795131606778624)).
  [guess: some game code is integrity-checked, so a hook in the wrong game function can crash later, not
  at the hook; hooks on system DLLs (DXGI/D3D12/OpenXR/XInput) are lower risk.] Not found: which AC6
  functions are guarded.

## 3. Renderer

- **DirectX 12** (minimum spec "DirectX: Version 12", GTX 1650 / RX 480).
  [Yahoo/PC Gamer specs](https://tech.yahoo.com/general/articles/armored-core-6-pc-specs-190445434.html)
- **Engine:** FromSoftware's in-house engine, the one behind Elden Ring and Sekiro (Lance McDonald, 2023).
  [mp1st](https://mp1st.com/news/report-armored-core-6-engine-is-the-same-as-elden-ring-and-sekiro).
  Public name/version: not found.
- **Frame caps:** 30 / 60 / 90 / 120 fps.
  [PC Gamer](https://pcgamer.com/armored-core-6-has-a-120-fps-option-a-fromsoftware-first-on-pc)
- **Upscalers:** none at launch (no DLSS/FSR/XeSS); none found in later patch notes.
  [PC Gamer review](https://www.pcgamer.com/uk/armored-core-6-fires-of-rubicon-review/)
- Borderless window, V-Sync toggle; **ray tracing only in the garage**. (PC Gamer, above)
- **Ultrawide:** a user reports menus/cutscenes at 21:9 max, gameplay full width.
  [Steam](https://steamcommunity.com/app/1888160/discussions/0/3828665650626713306) [snippet]
- **FOV/camera mods (descriptions only):**
  - Static FOV mods ship an edited **`regulation.bin`** (the parameter file). [snippet]
    [guess: camera distance/FOV live in camera params in the regulation, as on Elden Ring]
  - *Camera-Adjust* (Nexus 325): live camera distance, height and an **FOV multiplier**; updated for a
    **2025-12-16** game update; uses ModEngine2. [snippet]
    ([Nexus 325](https://www.nexusmods.com/armoredcore6firesofrubicon/mods/325))
  - *Camera Tweaks* (ME2 plugin): max distance, FoV, Y offset. [snippet]
    ([PCGamingWiki file](https://community.pcgamingwiki.com/files/file/3539-armored-core-6-camera-tweaks-mod-engine-21-repack/))
  - *ac6-freecam* re-enables the **developer debug freecam**, hides the HUD, scales game time; relies on a
    "camera movement vftable" (credited to Dasaav); 1.06.1 only; archived 2025-07-08.
    [README](https://github.com/vswarte/ac6-freecam). Fact for us: the engine has a debug camera and a
    whole-HUD hide switch.

## 4. Camera / first person

- **No first-person mode** in the game.
  [Gamepressure](https://www.gamepressure.com/newsroom/armored-core-6-is-there-cockpit-view-fpp-explained/z05de2)
- *First Person Camera* (neburas, Nexus 30): a **`regulation.bin` edit** (installed with WitchyBND); author
  warns against online use. [snippet] ([Nexus 30](https://www.nexusmods.com/armoredcore6firesofrubicon/mods/30?tab=posts))
- *Nexus 305* (built on it): visible mech, **no object/model fade-out**, 120° FOV; the camera **falls back
  to third person after some actions**, returning after a few seconds. [snippet]
  ([Nexus 305](https://www.nexusmods.com/armoredcore6firesofrubicon/mods/305))
  - [guess] The close-camera fade of the player's AC is a real system to turn off in our view only;
    scripted actions switch camera modes.
- No cockpit model [guess, from "no first-person mode"]; the owner has put a cockpit out of v1 scope.
- No public frame unlocker past 120 found. [guess: 90 and 120 Hz headsets fit the caps; 72/80 Hz needs our
  own pacing.]
- View/projection structure: not found beyond the freecam's vftable note.

## 5. Prior VR on this engine

- **AC6:** no public VR mod, VorpX profile or R.E.A.L. VR coverage found.
- **Elden Ring, Luke Ross R.E.A.L. VR** (2022, Patreon): first person plus third person/"Closer" modes;
  level horizon; controller only. Reported: disorienting first-person combat (camera dives on rolls),
  armour clipping into view, camera vs attack direction mismatch.
  [Road to VR](https://roadtovr.com/elden-ring-vr-mod-luke-ross/),
  [UploadVR](https://uploadvr.com/elden-ring-vr-mod-gameplay-hand-on/). Rendering method not stated.
- **Elden Ring, ERVR** (Ilya, Nexus 10711, free): **native stereo OpenXR**, 6DoF, first person,
  motion-controller melee, floating HUD; ReShade add-on with its own OpenXR session; offline only, never
  with EAC. [snippet] ([Nexus ER 10711](https://nexusmods.com/eldenring/mods/10711)). The best public
  evidence that native stereo and motion controls are doable on this engine family. Performance and
  method details: not found.
- **Dark Souls (original), Luke Ross**: announced, first person, gamepad.
  [UploadVR](https://uploadvr.com/dark-souls-vr-mod-coming/)
- Sekiro / DS3 VR: not found.
- AER background: each eye every other frame; users report double images.
  [Meta forum](https://communityforums.atmeta.com/discussions/dev-general/simple-alternate-eye-rendering-sdk-sample--why-is-alternate-eye-rendering-produc/769164)

## 6. Updates

- PC patches: ... 1.07 / 1.07.2 (regulation) ... **1.08 / 1.08.1 (2025-03-21)**, **1.09 (2025-05-23)**.
  [Bandai Namco 1.08.1](https://www.bandainamcoent.com/news/armored-core-vi-fires-of-rubicon-patch-notes-v-1-08),
  [Bandai Namco 1.09](https://www.bandainamcoent.com/news/armored-core-vi-fires-of-rubicon-patch-notes-v-1-09),
  [Automaton](https://automaton-media.com/articles/newsjp/armored-core-6-20250523-340500/)
- **1.10**, PlayStation only, no new content (mp1st, "September 18", year unclear).
  [mp1st](https://mp1st.com/title-updates-and-patches/armored-core-6-update-1-10-1-010-rolled-out-september-18)
- A Steam update on **2025-12-16** is implied by Camera-Adjust's notes [snippet].
- [guess] Cadence slowed to a few patches a year, mostly balance (regulation), but exe-changing builds
  still ship (mods re-release per version). Signatures stay necessary.

## 7. Input and aiming

### How the PC game reads input
- Controller support is good on PC; guides say either Steam Input or the game's own handling works;
  wired DS4/DualSense advised; a troubleshooting article fixes conflicts by turning Steam Input off for
  the game. [WhatIfGaming](https://whatifgaming.com/?p=115981),
  [TechBriefly](https://techbriefly.com/2023/09/07/armored-core-6-controller-not-working)
- [guess] Native pads are read through **XInput** (Steam Input presents any pad as an XInput pad); whether
  the game also uses DirectInput/raw input or Steam Input's action API: **not found**. Mouse/keyboard are
  native ("the first game in FromSoftware's history truly born for mouse and keyboard").
  [PC Gamer](https://pcgamer.com/after-years-of-good-enough-pc-ports-armored-core-6-is-the-first-game-in-fromsoftwares-history-truly-born-for-mouse-and-keyboard)
- Its own input layer (action map, internals): **not found** publicly. [guess: the engine maps device
  buttons to game actions via its key-config, which the options menu edits]
- **Remapping:** yes, in the input device settings ("Edit key bindings"); several controller presets
  exist (community calls them Type A/B; exact names unverified).
  [Sportskeeda](https://sportskeeda.com/gaming-tech/armored-core-6-best-controller-settings),
  [Dot Esports layout](https://dotesports.com/armored-core/news/armored-core-6-best-controller-layout-in-ac6)

### Actions (default PlayStation layout)
Move (LS), camera (RS), **Boost** (○), **Quick Boost** (□), **Assault Boost** (L3), **Jump/Ascend** (✕),
**Left arm** (L2), **left shoulder** (L1), **right arm** (R2), **right shoulder** (R1), **Target Assist**
(R3), **Scan** (D-down), **Repair Kit** (D-up), **Purge weapon** (D-left), **Shift control / Access** (△),
**Core Expansion** (L3+△), **Menu** (Options). On PC, Assault Boost defaults to Ctrl in one guide.
[Fextralife Controls](https://armoredcore6.wiki.fextralife.com/Controls),
[Sportskeeda](https://sportskeeda.com/gaming-tech/armored-core-6-best-controller-settings)
- **Shift control** (in some sources "Shift Operation") swaps a shoulder button to a hand weapon in the
  other slot/weapon bay. [guess from the name and guides; verify in game]

### How aiming works
- **Automatic lock-on** (often called soft lock): weapons track whatever the reticle is over within FCS
  range; the FCS part sets tracking by range band (close < 130 m, medium 130-260 m, long 260+ m).
  [Prima FCS](https://primagames.com/tips/armored-core-6-how-does-the-fcs-work-in-ac6),
  [Gfinity](https://www.gfinityesports.com/guides/armored-core-6-lock-on)
- **Target Assist** (R3, often called hard lock): the camera follows the target automatically and attacks
  go to it. [PC Gamer](https://pcgamer.com/armored-core-6-is-even-more-like-classic-armored-core-than-i-thought),
  [Prima hard lock](https://primagames.com/tips/how-to-hard-lock-onto-enemies-in-armored-core-6-ac6)
  - Sources disagree on "soft/hard" naming (Dot Esports calls Target Assist a soft lock).
    [Dot Esports](https://dotesports.com/?p=944110)
  - A Steam post claims hard lock lowers ranged accuracy (unverified).
    [Steam](https://steamcommunity.com/app/1888160/discussions/0/3808406007548705689)
- **Manual Aiming** (an OS Tuning unlock): "independently control your firing reticle"; after it, a long
  press of R3 toggles hard lock on/off. (PC Gamer above; [Game8](https://game8.co/games/armored-core-6/archives/425274))
- Aim is **camera-driven**: the reticle sits at screen centre and both arms fire at the reticle's target
  [guess from all of the above]. **Each arm aiming separately: not found** (no source says it exists).
- Mods/tools changing controls or aim: **no AC6 mouse-aim, aim-assist or gyro mod found.** Community
  **Steam Input** layouts exist on SteamInputDB (e.g. adjusted deadzones, a "Type B Retro" with Boost on
  the right trigger for AC4/ACFA-style turning; some use gyro/mouse).
  [SteamInputDB AC6](https://www.steaminputdb.com/app/1888160)

---

## 8. What this means for Rubicon Eyes

### M0 recommendations
1. **Start method:** never rename or replace `start_protected_game.exe`. The launcher starts
   **`Game\armoredcore6.exe` directly** with `SteamAppId=1888160` / `SteamGameId=1888160` in the child's
   environment [guess: Steamworks equivalent of `steam_appid.txt`, no write into the game folder];
   fall back to `steam_appid.txt` only if needed, and say so. Steam must be running; Steam's Play button
   stays vanilla with EAC. Matches how ME2/me3 and the co-op launcher are described.
2. **Loading the DLL:** since our launcher starts the process, **start it suspended and load our DLL
   before the game runs** [guess: cleanest; no file in the game folder, loaded before D3D12 and before the
   save opens]. Fallback / for loader users: a `dinput8.dll` proxy (ASI loader pinned by hash, as Genkō)
   after confirming with Process Monitor that the game loads it; avoid `dxgi.dll` (ReShade's). Document
   running as an me3 native.
3. **Detect EAC (refuse to run, log + launcher message):** parent is `start_protected_game.exe`; an
   `EasyAntiCheat*` process/service is running; an EAC module is loaded in our process [guess: confirm
   names from the install's `EasyAntiCheat` folder]. Detection only, never touching EAC.
4. **Saves:** back up `%APPDATA%\ArmoredCore6\<id>\` before the first VR start and each update. Then a
   **separate VR save extension** (e.g. `.rvr`), the alt-saves idea (from its README, not its code),
   switched before the game first opens the save; offer a one-time copy of `AC60000.sl2`.
5. **Frame rate:** set the game's cap to the headset rate (90 or 120); 90 Hz is the realistic native-stereo
   target. No game upscaler: our own FSR per eye (as Genkō).
6. **First person:** plan to turn off the player AC's close-camera fade in our view only, and expect camera
   mode switches during scripted actions (Nexus 305).
7. **Motion controls without an emulated gamepad:** drive the game's actions where the game reads them,
   in-process: OpenXR actions → our action map → (a) best, the game's own **action/key-config layer**
   (write "Boost", "Right arm", ... as game actions, found by our own RE) so prompts and remapping stay
   right; (b) first working step, our hook on the game's **XInput read** filling the returned state from
   VR actions (Genkō's PadInject idea; no virtual device, no ViGEm) [guess: confirm the game uses XInput].
   Aiming: since aim is camera-driven, aim by **setting the camera/reticle direction from the head (or a
   hand ray)** and keep Target Assist/hard lock as a button; Manual Aiming makes a free reticle possible
   later. Per-arm independent aim isn't in the game: v1 fires both arms at the one reticle, each trigger on
   its own hand (left trigger = left arm, grip = shoulder).

### Risks
- **Arxan**: in-exe hooks may trip integrity checks with delayed crashes; prefer system-API hooks
  (DXGI/D3D12/OpenXR/XInput), keep in-exe hooks few, signature-found, tested per patch.
- **Native stereo**: one public precedent on this engine (ERVR), details unknown.
- **Saves**: a late DLL lets the game write the vanilla save first; a bad switch looks like lost progress.
- **Online**: must stay offline; players report it goes offline without EAC — verify on our install.
- **Input**: the game's input path is undocumented; if it reads Steam Input's action API rather than
  XInput, route (b) changes. Head-aim moves the camera, which in VR must not rotate the view against the
  player's head (comfort).
- **Patches**: rare but exe-changing (2025-12-16).
- Many facts came from search summaries of blocked pages: confirm by hand.

### Not found
Engine name/version; proxy DLLs AC6 loads; Arxan-guarded functions; view/projection layout; any AC6 VR
attempt or VorpX profile; Sekiro/DS3 VR; unlocker past 120; me3's AC6 docs; ERVR's method; the game's input
API and action layer; per-arm aiming; any AC6 aim/gyro/mouse mod.
