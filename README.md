# Rubicon Eyes: the Armored Core 6 VR mod

**Alpha release candidate 2, the flicker hotfix** · Total working hours: **27.8** (4 on December 21, 16.5 on December 22, 7.3 on December 23, 2026)

**Armored Core 6 in full VR, on PC, and you can download it now.** Rubicon Eyes is a free VR mod for Armored Core VI: Fires of
Rubicon (AC6). You see the planet from your AC's own head, in true stereo 3D with 6DOF head tracking, and you fight with your
hands: point the gun, swing the sword, load the magazine. The HUD and menus are on a curved screen in front of you.

**[⬇ Download](https://github.com/endynamoo/rubiconvr/releases)** · **[🌐 The mod's page](https://endynamoo.github.io/poiesis/armored-core-6-vr/)** ·
**[▶ A full mission](https://www.youtube.com/watch?v=WuAktipH0Jk)** · **[▶ Shorts](https://www.youtube.com/@sudosecretformula/shorts)**

- **Can you play Armored Core 6 in VR?** Yes, with this mod, your own copy of the game on Steam and a PC VR headset. It is an early
  test version: expect jank.
- **Which headsets?** It runs through OpenXR. We play it on a Quest 3 over Virtual Desktop; no other headset has been tried yet, so tell
  us how yours does.
- **Is it free? Can I play online?** It is free, and for offline play only.

## 🎮 On the way today: play without motion controls

**You want the headset for the view, and your own controls for the rest? The next update adds it, as an experiment:** the AC in full VR with a **gamepad**, with **keyboard and mouse**, or with
**flight sticks**, one for each hand if you like. Your guns shoot where you look. Motion controls stay as they are, and you switch in the launcher.

**When?** Planned for today, December 24, 2026, at around 2 PM US Eastern time. If something shows up when we test it in the headset, we fix it first and say so here. The launcher's
**Update** page will find it. Do you fly with sticks? [Tell us which ones](https://github.com/endynamoo/rubiconvr/issues/new/choose).

## 🔧 Out now: the flicker hotfix (release candidate 2)

**The flicker is gone.** Far objects that jitter when you turn your head, and flashes of the whole picture: that was a safety check of
our own, which took good pictures for bad ones and showed them turned for one frame.

**Also in it:**
- **FSR 4 for each eye**, on the launcher's new front page, next to resolution, scale and controllers. FSR 3.1 on cards that cannot do FSR 4.
- **Smoother edges** for each eye.
- **Your own arms on four legs and tank treads,** and a gun that stays in your hand and has a bit of weight.
- **The quick reload without a button:** slam the empty gun down onto the magazine at your hip.
- **Spectator:** your recordings and streams show the reticle, the gauges and the display.
- 🧪 **The Steam Frame's own controllers** are set up, but nobody has tried them yet. You have one? [Tell us how it goes](https://github.com/endynamoo/rubiconvr/issues/new/choose).

**You have the mod already?** Open the launcher's **Update** page. New here? **[Download it](https://github.com/endynamoo/rubiconvr/releases)**.

## 🚀 The job: "Grid 135 Cleanup"

**A job offer, pilot.** The mod cleared its first mission in VR on December 22, 2026, Grid 135 Cleanup, and the first version is named after it. Now we
hire you to clean up after us.

- **The job:** alpha release candidate 2 of Rubicon Eyes. **[Download it here](https://github.com/endynamoo/rubiconvr/releases)**.
- **The area:** the whole game. **Four missions out of four are fully playable: Grid 135 Cleanup, Illegal Entry, Destroy Artillery
  Installations and Destroy the Transport Helicopters**, and most likely the whole game is already; expect jank at the moment. We finished the first one
  in the headset, fought our way to the boss of the second, who won, played the third, and lost the fourth. Everything behind them is open ground.
- **The targets:** crashes, glitches and everything that feels wrong. Bring your own AC, legs and weapons, take the headset off
  and on, tab out, play for a long time.
- **The report:** press **Report** in the launcher, it makes the file and opens
  [the form](https://github.com/endynamoo/rubiconvr/issues/new?template=crash.yml). It did not crash for you?
  [Tell us that too](https://github.com/endynamoo/rubiconvr/issues/new?template=no-crash.yml). What we know already is in
  [docs/TESTING.md](docs/TESTING.md).
- **The pay:** a cleaner grid for everyone who comes after you, and our thanks.

It is for offline play only, and it is not signed yet, so Windows will warn you before it starts.

## YouTubers and press

**[📦 Press kit (Dropbox)](https://www.dropbox.com/scl/fo/acqev5nc0qg071nfcnm6b/ABbO-K3FdzSnSDMcTueWSOc?rlkey=qbtbiqemf8oyvfamqqiugg2pb&dl=0)**: the full first mission, a reel and ten short clips in 1080p with the game's own sound, 16 stills, key art in three sizes, a fact sheet
and texts to use. Everything is real play, one eye of the headset's view, and has bright flashes. Feel free to use any GIF or clip from this page or [CLIPS.md](CLIPS.md)
as well. A link back to the repo is appreciated.

**Making a video?**
- Start in the AC test to find your hands, then fly Grid 135 Cleanup, the mission we finished ourselves.
- Read [what we know is broken](docs/TESTING.md#already-known) first, and please say that it is an early test version.
- **Show what you see:** switch on **Spectator** on the launcher's Graphics page, then record the game's window. It shows one eye's view with the curved
  display, the reticle and the menus, as you have them in the headset (new; words for the field of view and more in
  [docs/VR-UI.md](docs/VR-UI.md#8-the-spectator-view-the-window-as-the-pilot-sees-it-2026-12-23-featspectator)).
- If something breaks on camera, the launcher's **Report** page packs what we need to fix it.

## Not a one-to-one conversion

This will not be a true one-to-one VR conversion. We tweak the game, and reinvent some of its features where that suits VR
better, so that it feels like a game made for VR.

- **You perform the motion.** You swing the sword, take the magazine and seat it, and point the gun yourself, instead of
  pressing a button that plays an animation. A button stays only for what really needs one.
- **A modern character controller.** You walk where you face, your AC's arms are your arms, and your head steers the
  assault boost. How your AC moves and answers you is built for VR, not carried over from a gamepad.

## Install

1. Download the zip from [the releases page](https://github.com/endynamoo/rubiconvr/releases) and unpack it.
2. Open `RubiconVR.exe` and press **Install**.
3. Connect your headset and press **Play**.

Windows warns you, the game is not found, you want to do it by hand or take it out again: [docs/INSTALL.md](docs/INSTALL.md).

## Controls

| | |
|---|---|
| **Your hands** | Your AC's arms. Triggers fire what they hold, grips fire the shoulder weapons |
| **Left stick, right stick** | Move, turn. Click the left one for the assault boost and steer it with your head |
| **B, A, X** | Dodge, jump, boost on or off |
| **Right stick up, down** | Repair kit, scan |
| **Sword** | Left trigger draws it, your swing strikes |
| **Reload** | Quick: slam the empty gun down onto the magazine at your hip. By hand: take the magazine, seat it, pull back the part on top. Or set it to Auto in the launcher |

Everything else, with the reload step by step, is in **[CONTROLS.md](CONTROLS.md)**. The launcher's **Controls** page shows the same.

## Where it stands: the alpha is planned for Friday, December 25

The second release candidate is out: the AC test and four missions play in VR from inside your AC. We test it in the headset
every day (Quest 3 over Virtual Desktop), and the **alpha is planned for Friday, December 25, 2026**.

**Working in the headset today:**
- True native stereo: both eyes are drawn from the same moment of the game, not one after the other.
- The camera sits at your AC's real head, with head tracking, and stays there in a turbo boost.
- Your arms are the AC's arms. The right gun shoots where you point it, and the shoulder weapons hit where you look.
- You swing the AC's green sword yourself, and a swing at an enemy in range carries you all the way there and hits.
- Your head steers the assault boost: look up to climb, look down to dive.
- You reload by hand, with a magazine from your hip.
- You walk where you face, backwards too, with your upper body still facing forward.

**Before the alpha:** what the first testers find, ACs that are not like ours (other legs, arms and weapons), and more missions.

The plan is in [docs/DESIGN.md](docs/DESIGN.md).

### Seen in the headset

Six clips, newest first, all watched in the headset. A clip is one eye's view from the game's window, recorded on the PC; the pilot name is blurred.
**[▶ All 32 clips and pictures: CLIPS.md](CLIPS.md)**

**This is what you see in there.** With the new spectator view the game's window shows it all: your guns, the reticle with its gauges, and the display.

<p align="center">
  <img src="assets/spectator-view.gif" width="640" alt="One eye's view with the round reticle, its gauges and the display in it: the rifle fires, then the AC boosts along a wall and a blue beam from a shoulder cannon crosses the hall">
</p>

*The AC test through the spectator view (day two): reticle, gauges and display as the pilot has them.*

**Out of rounds? Slam the gun down on your hip.** An empty gun throws its magazine out, and fresh ones glow orange at your hips. Bring the gun
down onto one of them and it is loaded, in less than half a second. No button needed. By hand, with a magazine in your other hand, works too, and brings extra rounds.

<p align="center">
  <img src="assets/quick-reload.gif" width="600" alt="Magazines glow orange at both hips of the AC; the player lifts the empty rifle, slams it down onto the one on the right, comes up again and fires at once">
</p>

*The quick reload (day two): up, down onto the glowing magazine, and firing again.*

**Every kind of legs plays in VR, and on every one the arms are yours.**

<p align="center">
  <img src="assets/legs-tank.gif" width="600" alt="From the head of a tank AC in yellow and green camouflage: the left gun comes up while the right one fires, both fire, then both guns are lifted and turned, each on its own">
</p>

*Tank treads (day two): each gun goes where the player's own hand goes.*

<p align="center">
  <img src="assets/illegal-entry-boss.gif" width="600" alt="From the AC's head: a huge flying boss with a bright lamp comes at you firing, the green sword sweeps across it in a line of sparks, and missiles streak past">
</p>

*Illegal Entry, the boss (day one): it comes at you firing, and one swing of your arm draws the sword
right across it.*

<p align="center">
  <img src="assets/grid-135-shoulder-guns.gif" width="600" alt="From the AC's head in a dark underground railway: a blue beam from the right shoulder gun hits an enemy far away, an explosion goes off on the right, and a beam from the left shoulder gun hits it again">
</p>

*Grid 135 Cleanup (day one): one shoulder gun, then the other, at an enemy far down the line.*

<p align="center">
  <img src="assets/fight-dodge.gif" width="600" alt="From the AC's head: the rifle fires, missiles come in and pass on the right as the AC dodges, then two more pass on the left and turn round">
</p>

*Dodging missiles (day one): a quick boost as they come in. The first ones pass on the right, the next two on the left, and
none of them hit.*

**[▶ More: every leg type, more sword fights, reloads, and how it all began](CLIPS.md)**

## Changelog

The newest changes in short. ✅ means seen working in the headset. **[Every change, with how it works: CHANGELOG.md](CHANGELOG.md)**

**December 23, 2026: release candidate 2**
- ✅ **No more flicker:** far objects stay still when you turn your head, and the picture no longer flashes.
- ✅ **FSR 4 for each eye,** on the launcher's new front page, and smooth edges.
- ✅ **Your own arms on every kind of legs,** and a gun that stays in your hand and has a weight.
- ✅ **Quick reload without a button:** slam the empty gun down onto your hip.
- ✅ **Spectator:** people see your reticle, gauges and display too.

<details>
<summary><b>The days before</b></summary>

**December 22, 2026: release candidate 1, "Grid 135 Cleanup"**
- ✅ Four missions play in VR, and we finished the first one.
- ✅ The green sword is in your hand, carries you to the enemy, and slows the world down at a kill.
- ✅ Reloading by hand, with a magazine from your hip.
- ✅ The gun shoots where you point it, and shoulder weapons hit where you look.
- ✅ Your head steers the assault boost, and you walk backwards while you look forward.
- ✅ The HUD, menus and cutscenes on a curved screen.

**December 21, 2026: the first evening**
- ✅ The game loads in VR, with motion controls and screens that follow you.
- ✅ Your head drives the game's own camera.

</details>

## What it will be

- The whole game in a PC VR headset (OpenXR): missions, the garage, menus, briefings and cutscenes.
- A head camera from the AC's head, with your own head tracking and room scale on top.
- The AC's own head hidden from your view, so nothing blocks it.
- The HUD on one flat panel, and comfort options for the game's speed.
- **Motion controls**, a priority for the first release: your hands drive the AC.
- **Without motion controls, if you like it better** (players asked for it, and it is next on our list): the headset for the view, your
  gamepad for everything else, and one switch in the launcher.
- **A VR body for your AC:** its arms follow your hands. Weapons in holsters you reach for, real
  hand-to-hand melee in place of the boost kick, and lock-on that picks targets around where you aim.
- **Everything else stays the game's own,** on a theater screen: menus, the garage, briefings and cutscenes.
- **Sharp at the headset's rate:** native stereo with AMD FSR per eye (FSR 4's ML upscaling on RX 9000 cards).
- No cockpit: the game has no cockpit model, and building one is a project of its own. If your team wants
  to take that on, fork this repo; we'd be glad to link to it.

## Offline only

Rubicon Eyes runs **only when the game is started without Easy Anti-Cheat**, for offline play. It never
patches, disables or works around the anti-cheat, and it refuses to load when the anti-cheat is running.
Online play and PvP are never touched. Back up your saves; the launcher will do this for you before the first
VR start.

Can you trust the files? What they do, what they never do and how to check a download: [docs/TRUST.md](docs/TRUST.md).

## Built on

What we learned making [Genkō: Fallen Tsushima](https://github.com/endynamoo/tsushimavr), a VR total
conversion for another PC game: its OpenXR and DirectX 12 plumbing, launcher, CI and self-tests carry over
(MIT, credited in each file they come from).

## Sound credits

The reload sounds coming with the alpha are layered from real recordings in the
[Sonniss GDC 2026 Game Audio Bundle](https://sonniss.com/gameaudiogdc/), which Sonniss gives away to game makers
every year. Thank you to Sonniss, and to the people whose recordings you will hear:

- **344 Audio:** climbing gear, an antique typewriter, antique luggage and small metals, historical weapons
- **Sonic Bat:** a vintage radio
- **SoundBits:** motorcycles and a Mustang
- **InMotionAudio:** the doors and switches of a hotel
- **Epic Stock Media:** locks, mechanisms and game materials

The recordings belong to their makers and are not in this repository: their licence lets them ship inside the
finished mod, not as sound files on their own. If you want them, get the bundle from Sonniss.

## Reviews and listings

- [UnflatVR: Rubicon Eyes](https://unflatvr.com/game/pcvr/rubicon-eyes-endynamoo/), graded **B (80/100)**, listed on 2026-12-23
- [Game Mashups: "Rubicon Eyes RC1 Ships Full PC VR for Armored Core VI"](https://game-mashups.com/blog/rubicon-eyes-ac6-vr-rc1/), article (2026-12-23)
- [VR Xtrem: "God of War Ragnarök Is Now First-Person in VR + Armored Core 6 VR | PCVR Mod News #13"](https://www.youtube.com/watch?v=CSdEMPD6a-c&t=95s), video by
  [VR Xtrem](https://www.youtube.com/@VRXtrem) (2026-12-23), Rubicon Eyes from 1:35

Made a video, wrote about the mod or listed it? [Let us know](https://github.com/endynamoo/rubiconvr/issues/new/choose) and we add you here.

## Building

From a fresh clone to a mod that runs, step by step: [docs/BUILDING.md](docs/BUILDING.md). Third-party code is listed in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Licence

[MIT](LICENSE). This is a fan project, not affiliated with or endorsed by the game's developer or
publisher. You need your own copy of the game.
