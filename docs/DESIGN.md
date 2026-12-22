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
headset. Played with **motion controls** (a v1 priority, the owner, 2026-12-21: "motion controls are first")
or a gamepad, offline, **without Easy Anti-Cheat**.

**Widened on 2026-12-22 (the owner):** this will not be a true one-to-one VR conversion. Some features are tweaked or
reinvented where that suits VR better, to bring the game to a native VR feel: a modern character controller, and the
player performs the motion instead of pressing a button, unless it is something that really needs to be on a button.
Where an older line in this document says a feature stays exactly the game's own, this paragraph wins.

Not the Genkō way: no new game systems, no economy, no story rework. A conversion that is finished and
stable beats one that is ambitious and half-tested.

## 2. Scope

### In v1
| Part | What the player gets |
|---|---|
| Stereo view | **Native stereo from the start** (section 5b): both eyes rendered from the same moment each frame, at the headset's own rate, never capped below it |
| Head camera | First person from the AC's head; head tracking (rotation and position) on top of the game's camera; room scale: leaning and stepping move the view within limits |
| Culling | The AC's head, camera unit and anything that sits in front of the eyes hidden from the view only (shadows and reflections keep them) |
| Motion controls | **A v1 priority** (section 5c): the controllers drive the AC (move, boost, fire each arm, lock-on), through OpenXR actions sent straight to the game's input, not a fake gamepad. A real gamepad keeps working |
| VR body and physical play | **The few physical systems** (section 5e): the AC's arms follow your hands (VRIK), weapons in **holsters** you reach for, **physical hand-to-hand melee** in place of the flat game's boost kick, and **aim-cone targeting**: lock-on picks targets within a radius of where your weapon points. "That's about as crazy as I want to get with converting things" (the owner, 2026-12-21) |
| Aim | The game's own aim and lock-on stay underneath; aim-cone targeting (5e) chooses what they lock onto from where your weapon points. The head looks freely within the camera's frame |
| HUD | The game's HUD drawn on one flat quad in front of the player (Genkō's lesson: one flat quad, sized from the headset's resolution) |
| Menus, garage, briefings, cutscenes | A **theater screen**: everything that isn't flying and fighting stays the game's own, on a large flat screen in the headset; cutscenes in stereo where the camera allows, the screen otherwise |
| Rendering | Native stereo (5b) with **AMD FSR per eye** (section 5d): FSR 4's ML upscaler on RX 9000 cards, FSR 3.1 (MIT) everywhere else |
| Comfort | Vignette on boosts and fast turns (on by default, adjustable); a recentre; seated or standing calibration |
| Launcher | Install, update, uninstall, a VR or flat start, the game folder check, offline only (refuses to start with EAC) |
| Releases | Built on GitHub Actions from the repo, as Genkō's are since 2026-12-21 |

### Not in v1 (maybe later, each its own decision)
- A modelled cockpit (the game has none: a Nexus commenter on the first-person camera mod notes there is no
  cockpit model). The owner, 2026-12-21: a cockpit "will likely need to be another team forking this"; the
  README invites one.
- Hand-held weapon models (the AC's own weapons are on its arms; the VR body (5e) moves those).
- Any other conversion beyond 5e: the owner's line is VRIK bodies, holsters, physical melee and aim-cone
  targeting; everything else stays the game's own, on the theater screen.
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
| Native stereo: the second render and its per-eye state | `docs/NATIVE-STEREO.md` (Part B, B8-B12) | Genkō shipped alternate-eye rendering first and spent weeks making native stereo right; here it is the plan from day one (section 5b) |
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
7. Input: how the game reads the gamepad (XInput, its own input layer), where its actions (move, boost,
   quick boost, jump, each arm and shoulder weapon, lock-on, menus) can be set directly, and how it aims,
   so motion controls can drive them without an emulated pad (Genkō's lesson: no ViGEm).

## 5b. Native stereo from the start (the owner, 2026-12-21)

"I want native stereo off the bat. The game is only going to have one camera so we will need to add another
and then hook it up to both eyes." No alternate-eye rendering (one eye per game frame) as the shipped mode:
both eyes come from the same game moment, every frame, each with the game's full renderer.

### The second camera

The game renders one view per frame from one camera. Two ways to get a second, decided by the research
(section 5, items 2 and 3):

| Way | How | Trade-off |
|---|---|---|
| **A. A second view in the same frame** | If the engine already renders more than one view in a frame (reflections, shadow views, a picture-in-picture or menu preview), add one more view for the right eye with its own camera and target | Cheapest on the CPU, but only where the engine supports extra views |
| **B. The render half of the frame, run twice** | Genkō's way (NATIVE-STEREO.md Part B): after the frame's render, run the render half again with the game's clock held and the camera set for the other eye | Works with any engine; a second full render (roughly double the GPU, plus CPU) |

Either way: one game tick per pair of eyes, at the headset's rate.

### What two renders share, and must not (Genkō's list, B8 to B12)

Rendering twice is the easy part; the work is everything the second render would otherwise take from the
first. Each item gets a check in the log and a self-test where its logic is pure:

1. **Per-eye camera and projection**: each eye its own view matrix and an **off-axis** frustum (not one wide
   symmetric frustum for both), at the headset's per-eye size.
2. **Temporal history**: TAA/upscaler history, motion vectors, and any pass that blends with the last frame
   (volumetric fog, shadow masks, screen effects) need **one history per eye**, or the right eye ghosts the
   left's image.
3. **Buffers the CPU writes each frame** (instance streams, light and shadow buffers, view constants): the
   second render must not overwrite them before the GPU has drawn the first: its own copies, or a wait for
   the first eye's fence.
4. **Shadows**: the sun's cascades fit to the camera flicker if each eye fits its own; fit them **once per
   pair** (to both eyes) and reuse them.
5. **Culling and occlusion**: per eye (each eye's frustum, its own depth), or objects pop at the edges of the
   right eye.
6. **Things built from the camera's position**: the sky's sun and moon, fog rays, particle lighting, object
   fades: each needs the eye's own origin.
7. **Skinning and animation ready**: the second render waits for (or skips on) the frame's skinning.
8. **Pacing and keying**: one tick per pair at the headset's rate; each image keyed to its eye by the frame's
   id, not by the order of presents.
9. **No silent fall-back** (B8): if the second render can't run, the log and the launcher say so. A plain
   alternate-eye mode exists only as a developer switch for comparison, never as a quiet substitute.

### Cost

Native stereo roughly doubles the GPU's rendering work. The headset's frame rate is never lowered to pay for
it: render size and the upscaler (FSR per eye, as in Genkō) carry the cost, and the launcher picks them for
the GPU.

## 5c. Motion controls (a v1 priority)

The owner, 2026-12-21: "motion controls are first". The design, to be made concrete by research item 7:

- **The path:** OpenXR actions (the runtime's bindings for each controller) mapped to the game's own actions,
  written straight into its input, as Genkō did after retiring its virtual gamepad (ViGEm). No emulated pad,
  no driver for the player to install.
- **First pass (M5a):** every action on the controllers' buttons, sticks and triggers: the left stick moves,
  the right turns, the triggers fire the arm weapons, the grips the shoulder weapons, and the face buttons
  boost, jump, quick boost and lock on, with a menu button. Playable start to finish without a gamepad.
- **Second pass (M5b), physical where it helps:** what the hands themselves can do well: e.g. each arm
  weapon aimed where its hand points (if the game's aim can be driven per arm), a lean or throttle gesture
  for boost. Each one tried in the headset before it stays; a button binding always remains.
- **Comfort:** smooth or snap turning, as in Genkō's COMFORT.md.
- **A gamepad still works** throughout, for players who prefer it.

## 5d. AMD FSR per eye (the owner, 2026-12-21: "AMD neural rendering … whichever one can fit an MIT license")

Checked against the licence file in AMD's FidelityFX SDK repository (v2.4.0, 2026-10-28):

| | FSR 3.1 | FSR 4 ("Redstone": ML upscaling 4.1.2, ML frame generation, ray regeneration) |
|---|---|---|
| Neural | No (hand-written temporal upscaler) | Yes |
| Licence | **MIT, full source** (FidelityFX SDK 1.1.x) | **AMD's binary licence**: prebuilt signed DLLs, redistributable in binary form with AMD's notice, no reverse engineering. Only the SDK's samples and listed files are MIT |
| GPUs | Any | AMD RX 9000 (RDNA 4) |
| How it ships | AMD's signed FidelityFX API DLL (`amd_fidelityfx_dx12.dll`, SDK 1.1.x, MIT) beside `rubiconvr.asi`, called through the FidelityFX API: **swappable** (below) | AMD's DLLs bundled in the release zip (not in the repo), listed under "Bundled binary" in THIRD_PARTY_NOTICES.md with AMD's notice, called through the MIT API headers |

**The plan:** FSR 4 ML upscaling on RX 9000 cards, FSR 3.1 on every other GPU; the launcher picks by GPU and
the player can override. Our code stays MIT; AMD's DLLs carry their own licence beside it.

**Swappable on purpose** (the owner, 2026-12-21: "We should make it so it's swappable. So if you do want
to put AMDNR or something like that in there, you're able to."): FSR is never compiled into our DLL; we
call the FidelityFX API and load AMD's signed DLL from beside the mod, like any game that ships FSR 3.1.
That keeps two upgrades open to players without us shipping or linking anything else:
- AMD's driver can upgrade a signed FSR 3.1 DLL to FSR 4 on RX 9000 cards;
- third-party upscaler tools (OptiScaler, GPL-3.0; others as they appear) can intercept the FidelityFX
  calls or replace the DLL. Players install those themselves; we never ship, link or bundle them, and
  their licences stay theirs.
A short "Optional: third-party upscalers" section in the docs (unsupported, at your own risk, offline
only) is written once FSR is in and the swap has been tried: we run two FSR contexts per frame (one per
eye, at the headset's eye size), which a flat-game tool may not expect, so it's tested before it's
recommended.

**What it needs from the game:** a temporal upscaler takes the scene's **depth and motion vectors** and
jitters the projection. The owner's earlier project only managed spatial FSR because it never found motion
vectors; AC6 has its own TAA, so it makes them internally. Finding them is research for **M2**, done with
native stereo, since each eye needs its own history anyway (5b item 2). FSR runs per eye at the headset's
per-eye size. Frame generation (FSR 4's ML frame generation) is not planned: generated frames in VR need
care with head motion, and the headset's own rate is met by rendering, never by lowering it.

## 5e. The physical systems: VR bodies, holsters, melee and aim-cone targeting

The owner, 2026-12-21: "set up VRIK bodies for the mechs, and then have holsters for the weapons and any
other physical weapons, and then have physical hand-to-hand to replace that jump kick that the game has for
flat screen players, so that VR players have some sort of melee. And I think that's about as crazy as I want
to get with converting things. … And then we can implement the auto targeting to work with the radius of
where you aim your weapon. But I think as we play the game, it'll kind of show us how we need to actually
build these mechanics."

So these four are built **from play**: each starts as the simplest version that can be tried in the headset,
and the play decides what it becomes. Genkō's pieces (MIT, same author) are the starting points.

| System | First version | From Genkō | Research it needs |
|---|---|---|---|
| **VRIK body** | The AC's arms (and a little torso lean) follow the player's hands by inverse kinematics, so the arms in view are the player's; the head camera stays where 5b/M3 put it | The arm IK and body-follow work (`docs/` on native arms, spine, posture) | The AC's skeleton: where its bones are posed each frame and where a pose can be set before rendering (PRIOR-WORK.md lists the Havok skeleton's load sites as a start). Data writes, never code patches inside the exe (Arxan) |
| **Holsters** | Reach to a spot on the body (shoulder, hip, back) and grip to bring that weapon to hand: arm and shoulder weapons, and any other physical weapon | The weapon system's holster and back slots (`WeaponObjects.h`, `BackSlot.h`) | Which of the game's weapon-select and bay actions can be driven directly (research item 7) |
| **Physical melee** | A real punch or strike with the hand does the AC's melee in place of the flat game's boost kick: speed and direction from the hand, the game's own melee action underneath | The physical-hit work (speed thresholds, the swing classifier) | The game's kick/melee action and how to trigger it at a chosen moment; what a melee arm weapon (a blade) does when swung |
| **Aim-cone targeting** | Lock-on picks the target nearest to where the weapon hand points, within a cone (a radius around the aim), instead of the camera's centre | The aim and assist ideas from the bow and kunai | How the game's Target Assist chooses its target, and whether the choice can be steered |

Each one keeps a button fallback, and none of them runs until it feels right in the headset.

## 6. Milestones (each tested in the headset before the next)

| M | Goal | Done when |
|---|---|---|
| M0 | Repo, CI, launcher skeleton, the offline check | CI builds; the launcher refuses with EAC; the DLL loads and logs |
| M1 | The game on a flat screen in the headset | Menus and play visible on a screen in VR at the headset's rate |
| M2 | Native stereo first person | Both eyes rendered each frame from the AC's head (section 5b), each with its own camera and projection; no head tracking yet |
| M3 | In the AC, in missions: the eyes in its head, the VRIK body (5e) | The camera placed at the AC's head with head tracking and room scale on top; the head hidden from the view; culling; the AC's arms following the hands. HUD on one flat quad. **The AC faces where you look** (the owner, 2026-12-21: "we need to face the mech front of where were looking after we fix the native stereo, right now it drives like a tank when we should feel in control"): the AC turns its body toward the head's yaw, so moving and aiming follow your gaze instead of steering it like a tank |
| M4 | Quick holsters and the shoulder weapons (5e) | Grab the primary arm weapons from holsters, left and right; shoulder weapons stay on the shoulders and fire from the **thumb rest** (Touch controllers, as in Genkō); controllers without a thumb rest: open (section 9) |
| M5 | The rest of the motion controls (5c, 5e) | M5a: the whole game playable on the controllers; M5b: aim-cone targeting; M5c: physical melee. Each built from play, in the order play asks for |
| M6 | Menus, garage, cutscenes, comfort | Every screen of the game usable, with the controllers' laser or buttons; vignette on boosts |
| M7 | First public release | The whole campaign played through once in VR, a clean install, a release from CI |

**The order** (the owner, 2026-12-21): M1 the screen; then native stereo (M2); then, in missions, the
eyes hooked in at the AC's head with the head hidden, the culling and the VRIK body (M3); then a quick,
dirty holster system for the left and right primaries with the shoulder weapons on the thumb rest (M4);
the rest as play shows it's needed.

The README keeps one line of status and a short known-issues list from M0 on.

## 7. Risks

- **Native stereo's cost and its shared state.** A second render per frame doubles the GPU work, and every
  piece of state the two renders share is a possible flicker or ghost (section 5b). The list is known from
  Genkō; each item is checked before M2 is called done.
- **The VR body touches the game's animation.** Posing the AC's arms means writing bone data each frame
  before render; if the game rewrites it afterwards, or if the right place to write is inside Arxan's
  reach, the first version may be arms drawn by the mod over the game's (Genkō's gadget-mesh approach).
- **FSR needs motion vectors.** If AC6's TAA inputs can't be found, FSR stays spatial (RCAS sharpening only)
  until they are.
- **Speed and motion sickness.** AC6 is fast (boosts, quick turns, assault boost). The vignette and the
  recentre matter more than in Genkō; first person may need a comfort option to sit further back.
- **No cockpit.** First person from the head with nothing around the player can feel floaty. v1 accepts it;
  a cockpit is left to another team's fork (section 2).
- **Motion controls depend on the game's input.** If its actions can't be set directly, the fallback is
  writing the game's own gamepad state (as Genkō's PadInject does), never an emulated driver.
- **Updates.** Game patches move code: signatures, and the launcher's game-version check.
- **Anti-cheat.** Never touched: the mod only runs where EAC isn't started.

## 8. Working method (from Genkō, kept)

- One worktree per task, pull requests only, Sentinel for every GitHub write, a recorded security review
  before each merge, the owner confirms every merge and release.
- The headset decides: nothing is "working" until seen in it. Every build has a short test sheet.
- At most 5 agents at once; every hand-back checked line by line before it merges.
- Fix crashes at the root; features stay on; never lower the headset's frame rate.

## 9. Open questions for the owner

0. **Shoulder weapons on controllers without a thumb rest** (the owner, 2026-12-21: "we'll have to figure
   that one out"): Touch controllers fire the shoulder weapons from the thumb rest, as in Genkō; Index,
   Vive, PSVR2 Sense and others need another binding or gesture. Decided once M4 is played.

1. Third person as an option too (a VR camera behind the AC), or first person only?
2. Which headsets to test on beyond the Quest 3 over Virtual Desktop?
3. ~~The name~~: decided 2026-12-21, **Rubicon Eyes** (repo `rubiconvr`). Marketing names neither the
   game's publisher nor its developer, as Genkō's never names its base game; the README's description
   says which game it is for.
