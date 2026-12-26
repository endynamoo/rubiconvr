# Settings: what ships, what you choose, what stays ours

Every part of the mod reads a small text file beside the game's exe, `rubiconvr_*.txt`. We write those files by hand for our tests. A player never
needs one: what our tests run with is in the mod itself, and the launcher's pages change the rest.

## Why this was needed

Most parts are off without their file. Before 2026-12-22 a new player, who has no files, would have had **none** of this:

| File | What was missing without it |
|---|---|
| `rubiconvr_native.txt` | 3D: both eyes out of one frame |
| `rubiconvr_cam_head.txt` | your view from the AC's head |
| `rubiconvr_vrik.txt` | the AC's arms following your hands |
| `rubiconvr_vr_ui.txt` | the game's display on a layer of its own |
| `rubiconvr_upscale.txt` | the sharpening |
| `rubiconvr_reload.txt` | reloading by hand |
| `rubiconvr_holsters.txt` | stowing a weapon behind your shoulder |
| `rubiconvr_sword.txt`, `_sword_push`, `_sword_slash` | swinging the sword yourself, its pull and its slash |
| `rubiconvr_aim.txt`, `_aim_dots` | shots along your hands, the line at the gun |
| `rubiconvr_body_lock.txt`, `_boost_steer` | the AC turning after your head, steering a boost by looking |
| `rubiconvr_pace.txt` | only its word `buffer`: a finished pair may wait for the next headset frame |

The game's own graphics settings were missing too: START set only what `rubiconvr_native.txt` named.

## Who wins

For each file, the mod takes (`src/common/ShippedSwitches.h`, `Switches.h`):

1. **The file beside the game**, if there is one: wholly, whoever wrote it. An empty file is a file.
2. Else, if there is `rubiconvr_x.txt.off`: **off**. Nothing ships for it and no choice counts. This is how a test switches a part off.
3. Else **what ships**: the text in `ShippedSwitches.h`.
4. Else the part is off, as ever.

Under 1 and 3 come **the player's choices** from `%LOCALAPPDATA%\RubiconVR\launcher.ini`: `reload.mode=off` counts as a last line `off` in
`rubiconvr_reload.txt`. In every parser the last word wins.

- The launcher writes `launcher.ini` only, never a `rubiconvr_*.txt`, and never touches one you wrote.
- A choice that says what would be so anyway is taken out again, so a better default reaches everybody later.
- **Default** on a page takes that page's lines out.
- The mod looks at `launcher.ini` at most every 250 ms. Comfort and Combat work while you play.
- Deleting a file no longer switches its part off: rename it to `.txt.off`.
- `rubiconvr.log` says at the start which parts are as shipped, from a file, off, or chosen.

`shipped_switches_selftest --against <game folder>` (read only) shows where the files there differ from what ships. Look at it before a release.

## What START sets in the game's own file

`src/launcher/SettingsStart.h`, `StartValues(gameDir)`. The game's `GraphicsConfig.xml` is backed up first, and the player's own values come back after
the game (`GraphicsSession.h`).

| The folder | What is set |
|---|---|
| no `rubiconvr_native.txt` (a player) | the whole tested block below |
| a file written by hand | its own `gamesetting` lines, nothing else |
| renamed to `.off` | nothing from it |
| a card picked on the Graphics page | the tested block and that card, over any of the above but `.off` |

The tested block: window, `FpsType` Type3, V-sync off, finding its own values off; `QualitySetting` CUSTOM; textures, shadows, lighting, effects, shade,
volumetric effects, GI, SSAO, reflections and water LOW; decals HIGH; antialiasing DISABLE (ours instead, `edges smaa`); motion blur, depth
of field and ray tracing DISABLE. The words are LOW, HIGH and DISABLE: the game takes `OFF` for a quality as HIGH.

| Card | Over the tested block | |
|---|---|---|
| Speed | nothing: this is what is tested | runs 78 and 79 |
| Balanced | textures and shadows HIGH | 🧪 never run |
| Quality | also SSAO, reflections and water HIGH | 🧪 never run |

**The first start of all:** the game has not written that file yet. It picks its own resolution, and the values are set from the second start on. The
launcher says so.

## The player's settings

One list, `kSettings` in `src/launcher/Settings.h`. `launcher_settings_selftest` sends every value of every one through the mod's own parsers.
🧪: marked so on the page too, not proven in the headset. As they ship, all of them ran in our tests; other values mostly did not.

| Page | Setting | As it ships | `launcher.ini` | |
|---|---|---|---|---|
| Home, Graphics | Upscaling: Standard, FSR, DLSS | Standard | `upscale.mode` | FSR and DLSS 🧪, [below](#upscaling) |
| Home, Graphics | Mode, of FSR and of DLSS | Quality | `upscale.fsr_mode`, `upscale.dlss_mode` | 🧪 [below](#upscaling) |
| Home, Graphics | Resolution: Auto, or a headset's | Auto | `resolution`, `upscale.out` | the others 🧪, [below](#resolution-and-scale) |
| Home, Graphics | Scale, 50 to 200 % | 100 | `scale` | [below](#resolution-and-scale) |
| Home, Controls | Controllers: Auto, Touch, Index, Frame | Auto | `icons.buttons` | Index and Frame 🧪, [below](#controllers) |
| Home, Controls | Play mode: Motion, Hybrid | Motion | `motion.mode=off` for Hybrid | ✅ [HYBRID.md](HYBRID.md) |
| Home, Controls | Controllers in Hybrid: Gamepad, Sticks, Keyboard | Gamepad | `motion.with` | the VR controllers as a gamepad ✅, the others 🧪 |
| Controls | what each part of a flight stick does | a layout for one and for two sticks | `sticks.*` | 🧪 |
| Graphics | Quality: Speed, Balanced, Quality | the tested block | `quality` | above |
| Graphics | Sharpness | 100 | `upscale.sharpness` | |
| Graphics | Edges: smooths the stairs of slanted edges | on | `upscale.edges` | [UPSCALE.md](UPSCALE.md) |
| Graphics | Spectator: the game's window shows what you see in the headset | off | `spectator.mode` | 🧪 [VR-UI.md](VR-UI.md) 8 |
| Headset | Height, 100 to 230 cm | 175 | `reload.height` | where your hips are |
| Headset | Interface, 50 to 150 % | 100 | `vr_ui.scale` | 🧪 |
| Headset | World, 50 to 200 % | 100 | `native.scale` | 🧪 |
| Comfort | Cards: Off, Light, Strong | Off | `comfort.preset` | 🧪 sets of the choices below, [COMFORT.md](COMFORT.md#the-cards) |
| Comfort | Vignette: Off, Light, Medium, Strong | Off | `comfort.vignette` | 🧪 |
| Comfort | Shape: Round, Sides, Floor | Round | `comfort.shape` | 🧪 |
| Comfort | Narrow, 0 to 30 degrees a side | 0 | `comfort.narrow` | 🧪 |
| Comfort | Blink | off | `comfort.blink` | 🧪 |
| Comfort | Frame: None, Visor, Cockpit | None | `comfort.around` | 🧪 |
| Comfort | Crosses, Horizon: Off, Moving, Always | Off | `comfort.crosses`, `comfort.horizon` | 🧪 |
| Comfort | Turn: Smooth, 30, 45, 60, 90 degrees | Smooth | `comfort.snap` | 🧪 |
| Comfort | Speed of the stick's turn, 20 to 200 % | 100 | `comfort.turnspeed` | 🧪 only with Smooth |
| Comfort | Steady | off | `comfort.steady` | 🧪 |
| Comfort | Rumble, 0 to 100 % | 0 | `comfort.rumble` | 🧪 |
| Comfort | Follow: the AC turns after your head | on | `body_lock.mode` | |
| Comfort | Angle, 5 to 60 degrees | 15 | `body_lock.threshold` | |
| Comfort | Steer: look up and down in a boost | on | `boost_steer.mode` | |
| Combat | Reload: Hands or Auto | Hands | `reload.mode` | Auto: self-tests only, not run in the game yet |
| Combat | Volume of your reload | 50 | `reload.sound` | |
| Combat | Sword: Swing or Button | Swing | `sword.mode` | |
| Combat | Holsters | on | `holsters.mode` | ✅ |
| Combat | Line at the gun | on | `aim_dots.mode` | |
| Combat | Weight: Off, Light, Heavy | Light | `weight.mode` | [WEAPON-WEIGHT.md](WEAPON-WEIGHT.md) |
| Combat | Vibration, 0 to 200 % | 100 | `reload.haptics`, `holsters.haptics`, `sword.haptics` | |

The settings on Home are the very same ones as on their own pages: one piece of code draws them (`PictureRows.h`) and one place keeps them
(`SettingsBook.h`), so the two cannot show different values. `settings_pages_selftest` changes each on one page and looks on the other.

**A card of the Comfort page** is one line, `comfort.preset=preset light`, and a single choice over it another one after it. So a better Light reaches everybody who picked Light.
The card is lit while everything under it is as the card has it, and the page says Custom otherwise. Picking a card takes the single choices away.

**The headset's rate** is only shown: you set it in the headset's own app, and nothing of ours lowers it.

**Reload on Auto** gives the game its own reload back at any moment, also in the middle of one: the magazine is loaded by the game, no round is made or
lost, and the next reload takes its full time (`weapon_ammo_selftest`, switched at every 4 ms of seven kinds of reload).

## Upscaling

One control, on Home and on Graphics. It says who makes the game's picture as large as the headset wants it.

| Choice | Line in `launcher.ini` | On which card | |
|---|---|---|---|
| Standard | none: it ships | every one | our own EASU and RCAS with smooth edges ([UPSCALE.md](UPSCALE.md)); this is what we play with |
| FSR | `upscale.mode=fsr` | every one: FSR 4 on a Radeon RX 9000, FSR 3.1 on all others | AMD's DLL is in every download, so nothing is fetched |
| DLSS 🧪 | `upscale.mode=dlss` | NVIDIA RTX | fetched when you pick it ([INSTALL.md](INSTALL.md#dlss)). Not out yet: it waits for NVIDIA's approval. Never yet seen on an NVIDIA card by us |

- **Mode** belongs to FSR and DLSS: `fsr_mode native`, `quality`, `balanced`, `performance`, and for DLSS `dlss_mode dlaa` in place of `native`. The game draws at one
  size whatever the mode, so a mode does not make the game faster: it says **how far** that picture is enlarged, up to 1, 1.5, 1.7 or 2 times each way, and never beyond
  the size below. Quality is the first one on every card, because 1.5 times is what a Quest 3 needs at 100 %. Each of the two keeps the mode you gave it.
- As with every setting, the value is the line for the switch file: `upscale.dlss_mode=dlss_mode quality`.
- A mod that does not know one of these words refuses the line and keeps what it had. With `dlss` that is Standard.
- **Which card** (`Card.h`, `CardWin.cpp`): DXGI names the maker and the card; of two, the one with more memory of its own counts. NVIDIA writes `RTX` into the name of every card
  that can do DLSS; with `GTX`, `GT` or `MX` it cannot. Any other name of NVIDIA's, or no answer from DXGI: DLSS is offered, and the mod asks NVIDIA's library on the headset's own card. If that
  said no in the last game, the line under the control says so, with its reason out of `rubiconvr.log`.
- FSR may be chosen while you play: its file is loaded then, and Standard draws for the few seconds that takes. DLSS counts from the next start on.

## Resolution and Scale

**Resolution** is how large each eye is drawn at a scale of 100 %, **Scale** is a percentage of it, and the page shows what comes of the two: `Now 2688 x 2880 for each eye`.

| Resolution | Each eye | `resolution` |
|---|---|---|
| Auto | what your headset's software asks for | none |
| Quest 3 🧪 | 2064 x 2208 | `quest3` |
| Quest 3S, Quest 2 🧪 | 1832 x 1920 | `quest3s`, `quest2` |
| Index 🧪 | 1440 x 1600 | `index` |
| Frame 🧪 | 2160 x 2160 | `frame` |
| Pico 4 🧪 | 2160 x 2160 | `pico4` |

The named ones are the pixels of that headset's screens. Auto is usually more than that: the lenses squeeze the middle of the picture, and the headset's software makes up for it.
So a named one is lighter and softer.

- `EyeSize.h` is the only place that writes them, all lines at once: `resolution`, `scale`, and with a resolution other than Auto the product in pixels, `upscale.out=out 2064x2208`, which the mod
  takes as it is. With Auto the mod reckons it from the headset's own size and `scale`. `launcher_settings_selftest` holds the two against each other for every resolution at every scale.
- The start sets the game's own resolution from the same size, in 16:9 (`GameResolution.h`). **The game never draws larger than your monitor** ([RENDER-SIZE.md](RENDER-SIZE.md)): above that, more
  scale makes the picture for the headset larger, not the game's.
- Nothing here changes the frame rate, or anything while you play.

## Controllers

What the choice does: the pictures of the buttons in the game (`buttons index` in `rubiconvr_icons.txt`, [BUTTON-ICONS.md](BUTTON-ICONS.md)) and the words and pictures of the Controls page, both at once.
**Auto** is what OpenXR says, which is right for nearly everyone; the page shows the controllers of your last game, out of `rubiconvr.log`, and Touch before there was one.

What it does not do: change a binding. The mod offers OpenXR every set it has (`src/xr/XrBindings.h`), and the headset's software takes the one for the controllers that are really there. To offer only the
chosen set would win nothing, and a wrong choice would leave you without any buttons.

Only controllers with a set of bindings of their own are in the list. On the Steam Frame X and Y are on the right controller, and also down and up on the left D-pad.

## Every switch file

**On for everybody.** The words are what ships; each part's header lists all it knows.

| File | Ships as | Its words |
|---|---|---|
| `native` | `eyes`, `fit width`, `fovscale 1.16`, `nopause`, the `gamesetting` lines | `src/camwrite/StereoConfig.h` |
| `cam_head` | `anchor ac`, `source body`, `eye_forward 1.0`, `eye_up 0.35` | `src/camwrite/CamConfig.h` |
| `vrik` | `arms on`, `at pose`, `aim_offset -22 0 0`, `arm_length 1.1`, `arm_stretch 0.4`, `torso_limit 180`, `muzzle 3.6 0.37 0` | [VRIK-BODIES.md](VRIK-BODIES.md) |
| `vr_ui` | `on`, `tilt 0` | [VR-UI.md](VR-UI.md) |
| `upscale` | `spatial`, `sharpness 1`, `edges smaa` | [UPSCALE.md](UPSCALE.md) |
| `pace` | `on`, `buffer` | [FRAME-PACING.md](FRAME-PACING.md) |
| `body_lock` | `on` | [BODY-LOCK.md](BODY-LOCK.md) |
| `boost_steer` | `on` | [BOOST-STEER.md](BOOST-STEER.md) |
| `aim` | `aim slots`, `shoulder reticle` | [SHOT-AIM.md](SHOT-AIM.md) |
| `aim_dots` | `on` | [HAND-RAY.md](HAND-RAY.md) |
| `reload` | `on`, `sound on`, `grab zone`, `zone_size 30`, `zone_front 20`, `zone_keep 3`, `reach 35`, `eject flick`, `quick_grip off` | [RELOAD.md](RELOAD.md), [RELOAD-PARTS.md](RELOAD-PARTS.md) |
| `holsters` | `on` | [HOLSTERS.md](HOLSTERS.md) |
| `sword` | `hits kill`, `swing_from 55`, `swing_sweep 6` | [GAME-SWORD.md](GAME-SWORD.md) |
| `sword_push`, `sword_slash` | `on`; empty, which is enough | [SWORD-PUSH.md](SWORD-PUSH.md), [SWORD-SLASH.md](SWORD-SLASH.md) |
| `weight` | `light` | [WEAPON-WEIGHT.md](WEAPON-WEIGHT.md) |
| `icons` | `on` | [BUTTON-ICONS.md](BUTTON-ICONS.md); `buttons` is the launcher's Controllers |
| `spectator` | `off`: the launcher's **Spectator** switches it on | [VR-UI.md](VR-UI.md) 8 |
| `comfort` | `preset off`: the launcher's **Comfort** page asks for what you want | [COMFORT.md](COMFORT.md) |

`hits kill` lets the sword take an enemy's last point; `hits on` leaves it, as every run up to 79 did.

**The same without a file.** `facing` (where the AC's front comes from), `hands` (the hands' prediction; `stick_dpad off` takes repair kit and scan off
the right stick), `focus` (the game goes on when you click the desktop: `on`, `off`, `mouse`).

**Ours, and off for everybody.** Nothing here is needed to play, and most of it writes files or costs time.

| For | Files |
|---|---|
| measuring | `flicker`, `arm_trace`, `cam_trace`, `body_probe`, `head_probe`, `energy_probe`, `reload_probe`, `input_probe`, `ns_probe`, `ns_burst`, `place_camrig`, `place_havok`, `head_xf` |
| test pictures | `screen_test`, `screen_fixed`, `stereo_test`, `cam_test`, `flat` (no VR at all) |
| older ways | `stereo` (one eye after the other), `face_look`, `palette`, `render_size`, `roomscale` (no longer read) |
| not ready | `director`, `sword_effect`, `blade`, `head_hide` |
| forcing one way in | `input_off`, `input_steam`, `input_xinput` |

Single words that are off in the parts above: `trace`, `watch`, `log`, `probe` and `test` wherever they exist; in `native` also `cut`, `gputime` and
`hudonce`.

**Not switches:** `reload_plans`, `bridge_status` and `eye_snap` are written by the mod.

**`launcher.ini` also has** `game_dir` (the folder you chose), `update_check` (look for a newer version by itself) and `dlss_terms` (which text of NVIDIA's terms you accepted).

## To add one

- **A new default:** its line in `kShipped`, and the tested text in `shipped_switches_selftest`. Read the file with `switches::Read`, never by hand.
- **A setting for the player:** one entry in `kSettings` and one `One(kit, Id::...)` on its page. The test then asks for a way to read it out of the mod's
  own parser.
