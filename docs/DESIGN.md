# Rubicon Eyes: a VR mod for Armored Core VI: Fires of Rubicon (design)

Status: design (2026-12-21). No code yet. Owner: endynamoo. Repo: `endynamoo/rubiconvr`; files and
binaries keep the `rubiconvr` / RubiconVR name, the public name is **Rubicon Eyes** (the owner, 2026-12-21). Built with what we learned on Genkō: Fallen
Tsushima (TsushimaVR, `C:\Apps\tsushimavr`; its rules in `AGENTS.md`, its lessons in
`docs/AI-RESEARCH.md`).

## 1. The goal, in the owner's words

"Let's keep this one simple and just get everything that normally works, working." The whole game,
played as it is, in a PC VR headset: a **head camera** (first person from the AC's head, 6DOF tracked,
with room scale as in Genkō), the AC's own head and camera geometry **culled from the view**, and
everything else (missions, the garage, menus, briefings, cutscenes, the HUD) working and readable in the
headset. Played with a gamepad, offline, **without Easy Anti-Cheat**.

Not the Genkō way: no new game systems, no economy, no story rework. A conversion that is finished and
stable beats one that is ambitious and half-tested.

## 2. Scope

### In v1
| Part | What the player gets |
|---|---|
| Stereo view | Both eyes, the headset's own rate, never capped below it |
| Head camera | First person from the AC's head; head tracking (rotation and position) on top of the game's camera; room scale: leaning and stepping move the view within limits |
| Culling | The AC's head, camera unit and anything that sits in front of the eyes hidden from the view only (shadows and reflections keep them) |
| Aim | Aiming stays the game's (the right stick and lock-on); the head looks freely within the camera's frame, so the game plays as designed |
| HUD | The game's HUD drawn on one flat quad in front of the player (Genkō's lesson: one flat quad, sized from the headset's resolution) |
| Menus, garage, briefings, cutscenes | On a large flat screen in the headset; cutscenes in stereo where the camera allows, a screen otherwise |
| Comfort | Vignette on boosts and fast turns (on by default, adjustable); a recentre; seated or standing calibration |
| Launcher | Install, update, uninstall, a VR or flat start, the game folder check, offline only (refuses to start with EAC) |
| Releases | Built on GitHub Actions from the repo, as Genkō's are since 2026-12-21 |

### Not in v1 (maybe later, each its own decision)
- Motion controls, a modelled cockpit (the game has none: a Nexus commenter on the first-person camera
  mod notes there is no cockpit model), hand-held weapons.
- Online play of any kind, PvP, or anything touching EAC.
- New missions, balance changes, or the AC's parts.

## 3. Offline only, without EAC (the owner, 2026-12-21: "Yes this will be without EAC")

- The mod runs only when the game is started without Easy Anti-Cheat, the way the community runs
  FromSoftware games with mods [to verify for AC6: the game's own exe started directly, with its app id,
  instead of the EAC start program]. The mod never disables, patches or bypasses EAC: it is simply not
  started.
- Online features are off while the mod is loaded: the mod checks at start that it runs without EAC and
  refuses to load otherwise (logged, and the launcher says why).
- **Saves:** modded offline play and the player's online saves must not mix. v1 backs the save folder up
  before the first VR start and on every update, and the launcher says plainly that VR play is offline.
  A separate save file for VR play is the better answer [research: how other offline mods do it, public
  sources only].
- The README says all of this in its first screen.

## 4. What carries over from Genkō

Copied with credit (both MIT), adapted, never linked across repos:

| Piece | Genkō source | Note |
|---|---|---|
| OpenXR session, swapchains, frame loop, layers | `src/xr/` | AC6 is DirectX 12 too [to verify], the same path |
| Stereo: alternate eye rendering first | `docs/NATIVE-STEREO.md` | Genkō shipped AER first and native stereo later; same order here |
| Frame pacing at the headset's rate | `docs/XR-ENDFRAME-STALL.md` | Never lower the headset's frame rate; fewer layers keep xrEndFrame fast |
| One flat HUD quad | `docs/VR-UI-SINGLE-QUAD.md`, `docs/VR-UI-WINDOW.md` | Not two curved quads |
| Eye/camera anchor, room scale | `docs/EYE-ANCHOR.md`, `docs/CAMERA-ANCHOR.md` | The head camera's model |
| View-only culling | `docs/BODY-CULL-PLAN.md`, `docs/HEAD-SHADOW-PLAN.md` | Hide in the main view, keep in shadows |
| Comfort | `docs/COMFORT.md` | Vignette, snap turn |
| Headset resolution and upscaling | `docs/HEADSET-RESOLUTION.md` | |
| Hooks: patched safetyhook | `externals/safetyhook` | **With the 2026-12-21 freeze patch** (docs/STARTUP-HANG.md): one freeze at a time, or start-up hangs |
| Signatures, not offsets | `docs/SIGNATURES.md` | Every address found by a byte signature, so patches don't break it |
| Launcher, installer, uninstaller | `src/launcher/` | Version details in every binary (`Launcher.rc`, `Mod.rc`); the uninstaller run through a .bat, no hidden PowerShell |
| Self-tests and the log format check | `tests/`, `tools/check_formats.ps1` | Logic in pure headers, tested |
| CI: build, test, draft releases | `.github/workflows/`, `tools/dev_release.ps1` | With 2026-12-21's fix: wait for each program, not its leftovers (57 to 22 minutes) |
| Settings as files, written once by the mod | `src/core/ShippedDefaults.h` | The launcher never writes a mod setting |

## 5. Research first (public sources only)

Clean room as in Genkō: facts and ideas from public docs, wikis, videos and papers, cited; never another
mod's code or assets, never decompiled code from other projects. Our own reading of the game's executable
for addresses is fine, as in Genkō's RE-NOTES.

To find, each written into `docs/RE-NOTES.md` with how it was found:
1. How the game starts without EAC, and how a DLL is loaded (an ASI loader as a proxy DLL, pinned by
   hash, as Genkō does).
2. The renderer: DirectX 12, the swapchain, the frame's main view, and where the HUD is drawn (a separate
   pass we can capture, as Genkō's UI capture does).
3. The camera: its world transform and projection each frame, written to set each eye (Genkō's
   CAMERA-INJECTION / EYE-ANCHOR path).
4. The AC's head bone or camera position, for the head camera.
5. What to cull: the draws of the AC's own head and camera unit in first person.
6. Loading screens, menus and cutscenes: how to tell them apart from play (for the screen vs the view).

## 6. Milestones (each tested in the headset before the next)

| M | Goal | Done when |
|---|---|---|
| M0 | Repo, CI, launcher skeleton, the offline check | CI builds; the launcher refuses with EAC; the DLL loads and logs |
| M1 | The game on a flat screen in the headset | Menus and play visible on a screen in VR at the headset's rate |
| M2 | Stereo first person (AER) | Both eyes from the AC's head, the game's camera, no head tracking yet |
| M3 | Head tracking and room scale | Looking and leaning move the view; recentre works |
| M4 | Culling and the HUD quad | No head geometry in the view; the HUD readable on one flat quad |
| M5 | Menus, garage, cutscenes, comfort | Every screen of the game usable; vignette on boosts |
| M6 | First public release | The whole campaign played through once in VR, a clean install, a release from CI |

The README keeps one line of status and a short known-issues list from M0 on.

## 7. Risks

- **Speed and motion sickness.** AC6 is fast (boosts, quick turns, assault boost). The vignette and the
  recentre matter more than in Genkō; first person may need a comfort option to sit further back.
- **No cockpit.** First person from the head with nothing around the player can feel floaty. v1 accepts it;
  a cockpit is a later decision.
- **Updates.** Game patches move code: signatures, and the launcher's game-version check.
- **Anti-cheat.** Never touched: the mod only runs where EAC isn't started.

## 8. Working method (from Genkō, kept)

- One worktree per task, pull requests only, Sentinel for every GitHub write, a recorded security review
  before each merge, the owner confirms every merge and release.
- The headset decides: nothing is "working" until seen in it. Every build has a short test sheet.
- At most 5 agents at once; every hand-back checked line by line before it merges.
- Fix crashes at the root; features stay on; never lower the headset's frame rate.

## 9. Open questions for the owner

1. Third person as an option too (a VR camera behind the AC), or first person only?
2. Which headsets to test on beyond the Quest 3 over Virtual Desktop?
3. ~~The name~~: decided 2026-12-21, **Rubicon Eyes** (repo `rubiconvr`). Marketing names neither the
   game's publisher nor its developer, as Genkō's never names its base game; the README's description
   says which game it is for.
