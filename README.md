# Rubicon Eyes: the Armored Core 6 VR mod

**Alpha release candidate 1, "Grid 135 Cleanup"** · Total working hours: **20.5** (4 on December 21, 16.5 on December 22, 2026)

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

## 🔧 On the way: the flicker hotfix, planned for tonight

**We found the flicker.** Far objects that jitter when you turn your head, and flashes of the whole picture: that was a safety check of
our own, which took good pictures for bad ones and showed them turned for one frame. It is fixed, and in our last run in the headset
it was gone.

**When?** Planned for tonight, December 23, 2026 (US Eastern time), as soon as our last flight with it goes well. If something shows up in that flight, we
fix it first and say so here.

**What else is in it:** smoother edges for each eye, FSR 4, your own arms on four legs and tank treads, a gun that stays in your hand and has a
bit of weight, and a new front page in the launcher. If you have the mod already, the launcher's **Update** page will find it.

## 🚀 Out now: "Grid 135 Cleanup", the first version you can download

**A job offer, pilot.** The mod cleared its first mission in VR on December 22, 2026, Grid 135 Cleanup, and this version is named after it. Now we
hire you to clean up after us.

- **The job:** alpha release candidate 1 of Rubicon Eyes. **[Download it here](https://github.com/endynamoo/rubiconvr/releases)**.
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
and texts to use. Everything is real play, one eye of the headset's view, and has bright flashes. Feel free to use any GIF or clip from this page
as well. A link back to the repo is appreciated.

**Making a video?**
- Start in the AC test to find your hands, then fly Grid 135 Cleanup, the mission we finished ourselves.
- Read [what we know is broken](docs/TESTING.md#already-known) first, and please say that it is an early test version.
- **Show what you see:** switch on **Spectator** on the launcher's Graphics page, then record the game's window. It shows one eye's view with the curved
  display, the reticle and the menus, as you have them in the headset (new; words for the field of view and more in
  [docs/VR-UI.md](docs/VR-UI.md#8-the-spectator-view-the-window-as-the-pilot-sees-it-2026-12-23-featspectator)).
- If something breaks on camera, the launcher's **Report** page packs what we need to fix it.

## Reviews and listings

- [VR Xtrem: "God of War Ragnarök Is Now First-Person in VR + Armored Core 6 VR | PCVR Mod News #13"](https://www.youtube.com/watch?v=CSdEMPD6a-c&t=95s), video by
  [VR Xtrem](https://www.youtube.com/@VRXtrem) (2026-12-23), Rubicon Eyes from 1:35

Made a video, wrote about the mod or listed it? [Let us know](https://github.com/endynamoo/rubiconvr/issues/new/choose) and we add you here.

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

The first release candidate is out: the AC test and four missions play in VR from inside your AC. We test it in the headset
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

Newest first. Everything here was watched in the headset. Unless a caption says otherwise, a clip is the flat game window,
recorded on the PC; the pilot name is blurred.

**This is what you see in there.** With the new spectator view the game's window shows it all: your guns, the reticle with its gauges, and the display.

<p align="center">
  <img src="assets/spectator-view.gif" width="640" alt="One eye's view with the round reticle, its gauges and the display in it: the rifle fires, then the AC boosts along a wall and a blue beam from a shoulder cannon crosses the hall">
</p>

*The AC test through the spectator view (day two): reticle, gauges and display as the pilot has them.*

**Out of rounds? Slam the gun down on your hip.** An empty gun throws its magazine out, and fresh ones glow orange at your hips. Bring the gun
down onto one of them and it is loaded, in less than half a second. (In today's download you hold the gun's grip while you do it; the hotfix needs no button.) By hand, with a magazine in your other hand, works too, and brings extra rounds.

<p align="center">
  <img src="assets/quick-reload.gif" width="600" alt="Magazines glow orange at both hips of the AC; the player lifts the empty rifle, slams it down onto the one on the right, comes up again and fires at once">
</p>

*The quick reload (day two): up, down onto the glowing magazine, and firing again.*

<p align="center">
  <img src="assets/quick-reload-four-legs.gif" width="600" alt="From the head of a four-legged AC in a fight: magazines glow at both hips, the right gun is slammed down onto one and comes up loaded while missiles pass">
</p>

*The same in a fight, on four legs (day two).*

**Every kind of legs plays in VR, and on every one the arms are yours.** These three clips are from the game's own training lessons, one eye's view, in the
build we are testing now; it comes with the flicker hotfix.

<p align="center">
  <img src="assets/legs-tank.gif" width="600" alt="From the head of a tank AC in yellow and green camouflage: the left gun comes up while the right one fires, both fire, then both guns are lifted and turned, each on its own">
</p>

*Tank treads (day two): each gun goes where the player's own hand goes.*

<p align="center">
  <img src="assets/legs-four.gif" width="600" alt="From the head of a four-legged AC: both long guns are aimed down a hall, fire, explosions go off far away, then the guns are lowered and raised again">
</p>

*Four legs (day two): two long guns, one in each hand, and a long hall to use them in.*

<p align="center">
  <img src="assets/legs-reverse-joint.gif" width="600" alt="From the head of a yellow AC on reverse joints: a rifle in each hand, a boost past a red wall of light through an explosion, and tracers passing on both sides">
</p>

*Reverse joints (day two): a rifle in each hand, both pointed by the player's own arms.*

The next six clips are from real missions: the first four from Illegal Entry, the last two from Grid 135 Cleanup. They show
the build we are testing now, one eye's view.

<p align="center">
  <img src="assets/illegal-entry-boss.gif" width="600" alt="From the AC's head: a huge flying boss with a bright lamp comes at you firing, the green sword sweeps across it in a line of sparks, and missiles streak past">
</p>

*Illegal Entry, the boss (day one): it comes at you firing, and one swing of your arm draws the sword
right across it.*

<p align="center">
  <img src="assets/illegal-entry-reload.gif" width="600" alt="The boss roars past overhead, the left hand takes a glowing magazine from the hip and pushes it into the rifle, pulls back the glowing part on top, and the rifle fires at the boss again">
</p>

*Reloading under the boss (day one): it flies right over you while you take a magazine at your hip, push it in, pull back
the part that glows, and fire again.*

<p align="center">
  <img src="assets/illegal-entry-flight.gif" width="600" alt="From the AC's head: jetting through a dark gap under the wreckage, past pipes and scaffolding, and out into a burning slope with the mountains behind it">
</p>

*On the way in (day one): through a gap in the wreckage and out over the fire.*

<p align="center">
  <img src="assets/illegal-entry-sword.gif" width="600" alt="From the AC's head: a small enemy walks up a railway track shooting, the green sword cuts across it in a shower of sparks, and it blows up beside the tracks">
</p>

*It shoots, you are already there (day one): one swing of the sword finishes it.*

<p align="center">
  <img src="assets/grid-135-shoulder-guns.gif" width="600" alt="From the AC's head in a dark underground railway: a blue beam from the right shoulder gun hits an enemy far away, an explosion goes off on the right, and a beam from the left shoulder gun hits it again">
</p>

*Grid 135 Cleanup (day one): one shoulder gun, then the other, at an enemy far down the line.*

<p align="center">
  <img src="assets/grid-135-gate.gif" width="600" alt="From the AC's head: a heavy gate rises over a railway track, then the AC boosts out through it and along the curving rails">
</p>

*Grid 135 Cleanup, the start (day one): the gate goes up, and you boost out along the rails.*

The next six clips show the build we are testing now, which is not released yet. The enemy's AI is switched on in the
first five of them. All six are from AC test, one eye's view.

<p align="center">
  <img src="assets/fight-sword.gif" width="600" alt="From the AC's head: an assault boost through enemy fire, the green sword comes out, and one swing cuts the enemy AC, which is right in front of the view">
</p>

*Sword against an enemy that shoots back (day one): boost in through its fire, one swing of the arm, and the cut lands.*

<p align="center">
  <img src="assets/fight-dodge.gif" width="600" alt="From the AC's head: the rifle fires, missiles come in and pass on the right as the AC dodges, then two more pass on the left and turn round">
</p>

*Dodging missiles (day one): a quick boost as they come in. The first ones pass on the right, the next two on the left, and
none of them hit.*

<p align="center">
  <img src="assets/fight-cannons.gif" width="600" alt="From the AC's head: the enemy AC lands close by and both shoulder cannons fire blue beams, but it jets away and shoots back">
</p>

*The enemy moves (day one): it lands close by, gets away from both shoulder cannons, and shoots back.*

<p align="center">
  <img src="assets/reload-in-the-fight.gif" width="600" alt="The left hand takes a glowing magazine from the hip and pushes it into the rifle, then pulls back the glowing part on top while shots come in, and the rifle fires again">
</p>

*Reloading by hand in the middle of the fight (day one): take a magazine at your hip, push it in, pull back the part that
glows and let it snap home. Then fire.*

<p align="center">
  <img src="assets/reload-perfect.gif" width="600" alt="A glowing magazine at the hip is taken by the left hand and slammed into the rifle, the part on top glows, is pulled back and snaps home as the enemy shoots">
</p>

*A perfect reload (day one): slam the magazine in and finish quickly, and you get five extra rounds.*

<p align="center">
  <img src="assets/reload-close-up.gif" width="600" alt="Close to the rifle: the magazine goes in, the long part on top lights up orange, and the left hand pulls it back and lets it go">
</p>

*The last step, without an enemy (day one): the magazine goes in, the part on top glows, and your hand pulls it back.*

<p align="center">
  <img src="assets/dive-slash.gif" width="600" alt="Diving from high above the arena with the sword raised, then a slash across the training AC as the AC reaches it">
</p>

*A sword slash from the air (day one): the swing starts 55 m away and pulls the AC down to the enemy. In AC test, one eye's
view; the flat game window, recorded on the PC.*

<p align="center">
  <img src="assets/ground-slash.gif" width="600" alt="A short assault boost along the floor, then a slash that leaves a green line and a shower of sparks across the training AC">
</p>

*A slash along the floor (day one): the green line and the sparks lie along the real cut.*

<p align="center">
  <img src="assets/boost-slash.gif" width="600" alt="From the AC's head: an assault boost across the whole arena with the green sword held out, ending in a slash right in front of the training AC">
</p>

*Assault boost into a slash (day one): the sword held out, then one real swing of the arm. The swing carries the AC the rest
of the way and lands. In AC test, one eye's view; the flat game window, recorded on the PC.*

<p align="center">
  <img src="assets/shoulder-cannons.gif" width="560" alt="From the AC's head: both shoulder cannons swing up beside the view, charge, and fire together at the training AC, which is staggered">
</p>

*Both shoulder cannons against the training AC (day one): the grips charge and fire them, the hit staggers it. In AC
test, one eye's view; the flat game window, recorded on the PC.*

<p align="center">
  <img src="assets/arms-firing.gif" width="560" alt="The right gun fires while held up by the player's own hand, then a shoulder cannon fires a blue beam over both raised guns">
</p>

*Firing with your own arms raised (day one), when the shots still went to the game's reticle. Since then the right gun
shoots where your hand points it.*

<p align="center">
  <img src="assets/arms-follow-hands.gif" width="560" alt="Both of the AC's arms and the guns in its hands lift, turn and lower as the player moves the motion controllers">
</p>

*Your arms are the AC's arms (day one): both arms, hands and guns follow the motion controllers. The arms still
drop out for single frames; that is being fixed.*

<p align="center">
  <img src="assets/weapon-firing.gif" width="640" alt="Firing from the AC's head in AC test: the right arm's gun flashes, then both shoulder cannons swing forward beside the view and fire a blue beam">
</p>

*Firing from the cockpit (day one): the arm gun, then both shoulder cannons folding forward past your head and
firing. In AC test, one eye's view; the flat game window, recorded on the PC.*

<p align="center">
  <img src="assets/smooth-locomotion.gif" width="640" alt="The view from the AC's head in AC test: the player looks to one side and the AC turns to follow, while the view stays steady">
</p>

*Smooth locomotion (day one): you walk where you face, and when you look more than 15° to the side the AC
turns to follow while your view stays steady. In AC test, one eye's view; the flat game window, recorded on
the PC.*

<p align="center">
  <img src="assets/ns-right-eye-before-after.jpg" width="800" alt="The right eye's image sent to the headset: before, with dark walls and vertical streaks; after, clean and lit like the left eye">
</p>

*Native stereo (day zero), the right eye as the headset gets it (captured from the mod's eye images, not the flat
window): before (left), its lighting was broken, with dark walls and vertical streaks; after (right), clean
and lit like the left eye. A live bisect found the one camera patch that broke the lighting passes.*

<p align="center">
  <img src="assets/native-stereo-left-eye.gif" width="560" alt="The left eye's view in the training arena, wide and moving with the player's head as they look around">
</p>

*Native stereo, first light (day zero): the left eye's render, with the player's head driving the game's camera at a
wide headset field of view, in AC test. Both eyes were drawn from the same game frame, but the right
eye's lighting was still broken, so only the left is shown. The flat game window, recorded on the PC.*

<p align="center">
  <img src="assets/fov-zoom.gif" width="640" alt="The garage view at the game's field of view, then much wider with our field of view of 1.2 radians">
</p>

*The FOV write (day zero): the same camera at the game's field of view, then at ours (1.2 rad), much wider. The switch
itself happened behind the system menu, so this is a cut from just before to just after.*

<p align="center">
  <img src="assets/head-camera.gif" width="640" alt="The garage view turning and tilting as the player moves their head in the headset">
</p>

*Your head drives the game's camera (day zero): the garage view turns and tilts as the head moves in the headset
(3 s; the rest of that test was behind the game's system menu).*

<p align="center">
  <img src="assets/camera-write-toggle.gif" width="640" alt="The garage view jumping between the game's own camera angle and a 15 degree turn every two seconds">
</p>

*The camera write (day zero): every 2 s our write switches on and off, and the garage view jumps between the game's own
angle and a 15° turn. Our values reach the game's camera.*

<p align="center">
  <img src="assets/m1-title-screen.gif" width="640" alt="The game's title screen, the mech coming out of the dark behind the logo, running with Rubicon Eyes loaded">
</p>

*The title screen running with Rubicon Eyes, the first evening of the project: captured on the PC during the
first headset session; in the headset it plays on the big M1 screen, 2560 x 1440 at 90 Hz.*

## Changelog

Newest first. Every pull request that lands something adds its line here. ✅ means seen working in the
headset; 🧪 means built and tested but not tried in the headset yet.

**2026-12-23, day two**
*✅: seen working in the headset. 🧪: built, not tried yet or not by us.*
- ✅ **No more flashes and no more jitter on far objects:** our own check for bad frames took good ones for bad when little was in view, and showed
  each of them turned by one frame of your head's movement. It now tells them apart ([docs/CAMERA-GUARD.md](docs/CAMERA-GUARD.md)) (#64).
- ✅ **FSR 4 for each eye:** AMD's upscaler builds each eye's picture from several frames, with that eye's own depth, motion and memory. Far lines are calmer
  and sharper, at a steady 72 pictures a second. Choose **FSR** under Upscaling: FSR 4 on Radeon RX 9000 cards, FSR 3.1 on others
  ([how](docs/EYE-TEMPORAL.md)) (#64).
- ✅ **The settings most of you want are on the launcher's front page:** **Upscaling** (Standard or FSR), **Resolution**, **Scale**, and **Controllers** for the right
  button names on Touch, Index and Steam Frame ([docs/LAUNCHER-SETTINGS.md](docs/LAUNCHER-SETTINGS.md#upscaling)) (#64).
- ✅ **People can see what you see:** with **Spectator** on the launcher's Graphics page the game's window shows one eye's view with the curved display, the
  reticle and the menus, for recordings and streams ([docs/VR-UI.md](docs/VR-UI.md#8-the-spectator-view-the-window-as-the-pilot-sees-it-2026-12-23-featspectator)) (#64).
- ✅ **The quick reload needs no button any more:** bring the empty gun down onto the magazine at your hip, and that is all. `quick_grip on` in
  `rubiconvr_reload.txt` asks for the grip again ([docs/RELOAD.md](docs/RELOAD.md)) (#63, #64).
- ✅ **Your gun stays in your hand while you fire on the move:** in a long burst the gun and the fingers slid off the hand; now each weapon has one hold
  ([docs/VRIK-V1-BUILD.md](docs/VRIK-V1-BUILD.md#14-the-hold-of-a-weapon-2026-12-23-after-runs-88-and-89)) (#64).
- ✅ **All leg types play in VR, and on all of them the arms are yours:** two legs, reverse joints, four legs and tank treads, tried in the game's own training
  lessons. The height of your eyes needs some tuning ([docs/LEGS.md](docs/LEGS.md#5-what-run90-showed-and-what-it-did-not-2026-12-23)) (#59, #60, #64).
- ✅ **Smooth edges, for each eye on its own:** the stairs on slanted edges are gone and small text stays crisp. It replaces the game's own anti-aliasing, which
  mixed your two eyes; **Edges** on the launcher's Graphics page ([docs/UPSCALE.md](docs/UPSCALE.md#smooth-edges-2026-12-23-featedge-aa)) (#64).
- ✅ **Your weapons have a weight, and your hands are steadier:** a gun turns a little after your hand, by the weight the game gives it, and its
  shots go where it is seen to point. **Weight** on the launcher's Combat page: Light (as it ships), Heavy or Off ([docs/WEAPON-WEIGHT.md](docs/WEAPON-WEIGHT.md)) (#64).
- ✅ **No more jumps of the whole view while you turn with the stick:** four times a second one picture stood back by a
  frame of the turn, because the mod looked at its settings files at the wrong moment ([docs/CAMERA-PATH.md](docs/CAMERA-PATH.md)) (#64).
- ✅ **Your gun no longer shifts aside while you strafe,** as long as you do not fire: the picture showed your arms as they stood one frame before. While you fire and strafe with
  your arm stretched out it still moves a little; we are on it ([docs/VRIK-V1-BUILD.md](docs/VRIK-V1-BUILD.md#15-the-facing-the-frame-is-drawn-with-2026-12-23-settled-after-run91)) (#64).
- 🧪 **Your gun stays put while you fire and strafe (untested in the headset):** while you fire, the AC keeps its facing and its hips turn under you, and your arms went along for a moment with every new direction. The likely cause
  is met; the next run says whether it was the one ([docs/VRIK-V1-BUILD.md](docs/VRIK-V1-BUILD.md#16-the-chest-on-the-hips-that-turn-while-you-fire-on-the-move-2026-12-23-after-run93)).
- 🧪 **The Steam Frame's own controllers:** buttons where they are written, and X and Y under your left thumb as well. If SteamVR does not
  know them, they work as Touch controllers, as before (nobody has tried it on a Frame yet) (#64).
- 🧪 **Shots that leave straight out of your barrel and still hit:** with `bend flight` in `rubiconvr_aim.txt` the aim help no longer bends a shot at the gun; it guides
  the bullet a little on its way. Off as it ships ([docs/AIM-ASSIST.md](docs/AIM-ASSIST.md#7-straight-out-of-the-barrel-and-still-a-hit-bend-flight)) (#64).
- 🧪 **DLSS and DLAA are built, but not in the download yet:** for each eye, with its own depth and motion, for GeForce RTX cards. NVIDIA's licence asks for
  their approval before anybody may publish it, so we have to wait for that. It has never run on an NVIDIA card yet ([docs/DLSS.md](docs/DLSS.md)) (#61, #64).
- 🧪 **FSR can gather finer detail (off until it has been tried):** with `jitter on` in `rubiconvr_upscale.txt` the camera moves by less than a pixel from picture to
  picture. The mod gave the first try up by itself; the fault we found is mended ([docs/EYE-TEMPORAL.md](docs/EYE-TEMPORAL.md#c-the-jitter)).
- 🧪 **The mod keeps going when AMD's upscaler does not:** an error inside AMD's file could have closed the game; now you get the usual picture and a line in the log. And only
  AMD's own file is loaded, unless you name another ([docs/UPSCALE.md](docs/UPSCALE.md#whose-file-it-is-2026-12-23)) (#64).
- 🧪 **The flicker meter also finds whole flashes:** with `jumps` in `rubiconvr_flicker.txt` it says when a
  picture does not sit where its pose says, for one frame or for good ([docs/FLICKER-METER.md](docs/FLICKER-METER.md)) (#64).
- 📣 **The flicker hotfix is announced:** what made far objects jitter and the picture flash, and when it comes (#56, #57, #58, #62).
- 📣 **The mod has a page of its own:** [Armored Core 6 in VR](https://endynamoo.github.io/poiesis/armored-core-6-vr/), with clips, the
  full mission and how to get in. This README says where the mod stands today, and has a few tips for a video (#55).
- 📣 **This page says what people look for:** Armored Core 6 in VR, and answers to the first questions (#54).

**2026-12-22, day one**
- 📣 **Alpha release candidate 1, "Grid 135 Cleanup", is out**, with a press kit for videos and articles (#51).
- ✅ **A fourth mission plays, Destroy the Transport Helicopters;** we lost it (#51).
- ✅ **The green sword no longer flashes:** swung back past your head, its glow filled the whole view and went out at once; and
  for a third of a second it could be gone while you held it ([docs/BLADE.md](docs/BLADE.md)) (#50).
- ✅ **A third mission plays, Destroy Artillery Installations:** a steady 72 pictures a second and not one hitch in it (#50).
- ✅ **Slow motion at a sword's kill:** the world slows down for 1.5 s; your head, your hands and the picture do not; `slowmo off` in
  `rubiconvr_sword.txt` leaves it out ([docs/KILL-SLOWMO.md](docs/KILL-SLOWMO.md)) (#50).
- ✅ **Flicker in missions, the last of it:** a thread of ours sat on processors the game keeps for its own
  threads, so now and then its own camera got through and the picture jumped. Moved off them in the running game, a whole mission held 72 pictures a
  second without a hitch; the build now does that by itself ([docs/FRAME-PACING.md](docs/FRAME-PACING.md)) (#50).
- ✅ **Cutscenes, menus and the garage on a curved screen:** bent round you like the HUD; `curve off` in
  `rubiconvr_vr_ui.txt` flattens both ([docs/VR-UI.md](docs/VR-UI.md)) (#50).
- ✅ **A sword worth swinging:** a full swing now takes 5000 AP instead of 1000 ([docs/GAME-SWORD.md](docs/GAME-SWORD.md)) (#50).
- ✅ **The rifle never leaves you waiting:** if you do not rack it after the magazine, it racks itself after 1.5 s, not
  4. By hand, and quickly, still brings the extra rounds ([docs/RELOAD-PARTS.md](docs/RELOAD-PARTS.md)) (#50).
- ✅ **Back is B in every menu:** in the pause menu B and X stayed traded as they are in play, so X went back (#50).
- ✅ **Shots that would just miss now hit:** a shot of an arm's gun that leaves within 5
  degrees of an enemy goes to it, falling to no help at 12. Your arm, the gun and the aim stay with your hand; `assist off` in `rubiconvr_aim.txt` leaves it out ([docs/AIM-ASSIST.md](docs/AIM-ASSIST.md)) (#50).
- 🧪 **Up is up in the failed mission's menu (untested in the headset):** with your view turned away from the wreck, up and down were swapped there (#50).
- ✅ **The game shows your controller's buttons:** where it drew an Xbox pad's button stands the one you really press,
  in the menus, on the HUD and in a training's messages ([docs/BUTTON-ICONS.md](docs/BUTTON-ICONS.md)) (#50).
- ✅ **The shoulder weapons get the same help:** the enemy under your reticle gets the shot, else the one you have locked,
  also where your AC does not face. What launches upward stays the game's; `assist shoulders off` leaves it out ([docs/AIM-ASSIST.md](docs/AIM-ASSIST.md)) (#50).
- 🧪 **Your eyes at the right height on every AC (untested in the headset):** on four legs, tank treads and reverse joints the camera finds its own
  place from how the AC really stands; on two legs nothing changes ([docs/LEGS.md](docs/LEGS.md)) (#50).
- ✅ **Your arms keep their length:** now and then one arm grew a tenth too long and stayed so, because the mod took
  its own longer arm for a new part (#50).
- 🧪 **Your arms stay yours on uneven ground (untested in the headset):** standing on a slope they let go to the game's animation and came
  back about once a second ([docs/LEGS.md](docs/LEGS.md)) (#50).
- 🧪 **Hints in one piece (untested in the headset):** the mission's hint box was cut in two where the reticle's own layer began (#50).
- ✅ **Repair kit and scan from the headset:** right stick up and down (#50).
- 🧪 **One button from the download to the game (untested in the headset):** the launcher has its own window now. The big button on its
  first page says the next thing to do: Install, then Play, and Repair or Browse when something is missing, with one sentence on why. System
  shows every check of your PC and takes the mod off again; Update asks GitHub only when you tell it to. Your own graphics settings
  come back after each session ([docs/INSTALL.md](docs/INSTALL.md), [docs/LAUNCHER-DESIGN.md](docs/LAUNCHER-DESIGN.md)) (#50).
- 🧪 **A crash leaves a report you can send (untested in the headset):** the launcher watches from outside how a run ends, and says so. Report
  makes one zip of the logs with your name, PC and Steam account taken out; nothing is sent until you attach it yourself
  ([docs/TESTING.md](docs/TESTING.md), [docs/CRASH-REPORT.md](docs/CRASH-REPORT.md)) (#50).
- 🧪 **Nothing to set up, and pages for the rest (untested in the headset):** everything we play with is on from the first start, without a
  single file by hand. The launcher has pages for it: Graphics, Headset, Comfort, Combat and Controls, the guide with a picture for each
  movement. Reload on **Auto** gives you the game's own reload back, also in the middle of a mission. Switch files you wrote yourself still
  count and are never changed ([docs/LAUNCHER-SETTINGS.md](docs/LAUNCHER-SETTINGS.md)) (#50).
- 🧪 **Your right eye in every frame of a mission (untested in the headset):** the mod took the game's long pauses for waiting, and in the
  first mission 2 to 9 of 100 frames came without a new right eye. It now looks at how long the game really waits
  ([docs/DROPOUTS.md](docs/DROPOUTS.md)) (#50).
- 🧪 **The hitches of a tenth of a second (untested in the headset):** the thread that watches the game's camera could keep one of the
  game's own threads off the processor for 100 ms, about once a second. It now steps aside as soon as a frame is late
  ([docs/FRAME-PACING.md](docs/FRAME-PACING.md), "Our spinning threads") (#50).
- 📖 **Two guides:** [docs/INSTALL.md](docs/INSTALL.md) for putting the mod in, by the launcher or by hand, and taking it out again;
  [docs/BUILDING.md](docs/BUILDING.md) for building it yourself. This page keeps the three lines you need (#50).
- 🧪 **More of the processor left to the game (untested in the headset):** the thread that watches the game's camera rests for the part of
  each frame in which the game cannot write it, and the one that holds your arms in place takes less from the game's threads
  beside it; files and the log are written by threads no frame waits for. `rest off` in
  `rubiconvr_native.txt` lets the first one watch all the time, as before ([docs/FRAME-PACING.md](docs/FRAME-PACING.md)) (#50).
- 🧪 **Reading the game's memory never makes it wait (untested in the headset):** what the mod knows of the game's memory is now kept page by
  page, without a lock; one page that is gone no longer costs a look at gigabytes of it (#50).
- 🧪 **Slam it in, then press the gun shut (untested in the headset):** the part that springs up on an empty gun waits for your
  hand: magazine in, press it down, loaded. The mod works out a weapon's magazine, its parts and their way from your own first
  reload of it; until then, and for a gun it cannot work out, there is a plain rack on top of the gun. A part nobody presses
  shuts after four seconds, and the quick reload at the hip shuts them all. `parts off` leaves them to the game
  ([docs/RELOAD-PARTS.md](docs/RELOAD-PARTS.md)) (#50).
- 🧪 **No gun that cannot be loaded (untested in the headset):** a gun you leave empty for 15 seconds is loaded by the game
  (`loads_itself`). Single-shot weapons, energy weapons, blades and shields are the game's, always
  ([docs/RELOAD.md](docs/RELOAD.md)) (#50).
- 🧪 **No flashes of the game's own arms (untested in the headset):** with `arms` in `rubiconvr_palette.txt` your arms go into
  the bones each frame is drawn from, so the game cannot take them back for a frame
  ([docs/BONE-PALETTE.md](docs/BONE-PALETTE.md)) (#50).
- 🧪 **One director for the view (in the headset it only watches so far):** you are in the cockpit in stereo while you have control; a scene, a
  movie, a load or the wreck goes to the big screen, and the cockpit is back at once when control is, without walking three
  metres first. Arms, aim, sword and reloads let go with it. Off without `rubiconvr_director.txt`; `watch` in it only
  writes down what it would do ([docs/DIRECTOR.md](docs/DIRECTOR.md), [docs/MISSION-TEST.md](docs/MISSION-TEST.md)) (#50).
- 🧪 **Reloads by hand, the second round (first try in the headset 2026-12-22, being tuned):** a magazine only once the old one is out, from either hip.
  Quick: the empty gun itself to a hip, grip and thumbrest together, and it is loaded. By hand: take a magazine and slam it in,
  and a perfect reload kicks in both hands and brings a few extra rounds out of the reserve (35 of 30; `perfect off` leaves
  them out). Seen in the game on 2026-12-22: two slams at 141 and 172 cm/s, and the five rounds stayed. Thumb and grip at a hip no longer put a weapon away as well. `eject flick`: shake
  a part-used magazine out ([docs/RELOAD.md](docs/RELOAD.md)) (#50).
- 🧪 **Your head steers the assault boost up and down (untested in the headset):** look up to climb, down to dive, level to
  fly level. It moves the game's own camera as the right stick would. Afterwards the
  camera goes back to level. Off without `rubiconvr_boost_steer.txt`; `gain`, `dead` and `invert` in it set the feel
  ([docs/BOOST-STEER.md](docs/BOOST-STEER.md)) (#50).
- 🧪 **The sword finds its enemy (untested in the headset):** put the reticle on an enemy up to 50 to 90 m away and swing: your AC
  flies all the way to it, and the swing lands as you arrive, once. The reticle picks the enemy, not the lock. Only the pulse blade is
  swung for now; every other melee weapon keeps the game's own attack, and guns in both hands stay guns. `magnet off` in
  `rubiconvr_sword_push.txt` turns it off ([docs/SWORD-PUSH.md](docs/SWORD-PUSH.md)) (#50).
- 🧪 **Momentum behind your sword (untested in the headset):** each swing pushes your AC at the enemy, and a harder swing
  pushes further: a step on the ground, a big lunge in the air. It goes to the enemy at the reticle
  and stops just short of it. Walls stop it, and your view does not turn. `rubiconvr_sword_push.txt`; `sim` in it only
  writes down what it would do ([docs/SWORD-PUSH.md](docs/SWORD-PUSH.md)) (#50).
- 🧪 **A slash along your real cut (untested in the headset):** each swing of the sword leaves a bright line with sparks at the angle
  you cut, where you touched the enemy or where the blade passed. It is ours and made to look like the game's.
  `rubiconvr_sword_slash.txt`; `turn` and `move` tune it while you play ([docs/SWORD-SLASH.md](docs/SWORD-SLASH.md)) (#50).
- 🧪 **The game's own green sword, first look (untested in the headset):** `probe` in `rubiconvr_sword_effect.txt` writes down what a real
  attack brings with it, its effects and its draws, so that the real blade can be held out in place of our copy. A first try at
  keeping it from fading is in, off by default ([docs/SWORD-EFFECT.md](docs/SWORD-EFFECT.md)) (#50).
- 🧪 **One swing for each draw (untested in the headset):** the sword now comes out for one real swing, then it cools down. Drawing
  your arm back first is part of that swing, not a second one. `swings 2` in `rubiconvr_sword.txt` brings the second back (#50).
- 🧪 **The green sword in your hand (untested in the headset):** the left trigger brings the pulse blade's sword out along your
  forearm and puts it away again, both for nothing. Your first real swing pays for the attack, you have two, and they land
  when the blade touches. Then it goes, and the weapon cools for the game's own five seconds. `rubiconvr_sword.txt`; `pay hit`
  makes a miss free, `attack game` adds the game's own attack ([docs/GAME-SWORD.md](docs/GAME-SWORD.md)) (#50).
- 🧪 **Files you can check (untested in the headset):** both of our files say who made them and what they are, the launcher has
  an icon, both are built with Windows' own guards on, and every build on GitHub is checked for it. Releases will come with
  hashes and GitHub's proof of where they were built; signing is prepared. For you: [docs/TRUST.md](docs/TRUST.md) (#50).
- 🧪 **Holsters at the hips: the hands (untested in the headset):** bring an open hand to either hip, feel a tick, squeeze the
  grip, and that hand's weapon goes there; the same again draws it. That grip never fires the shoulder weapon; one squeezed
  without a tick always does. A stowed weapon's trigger and aim dot are off. Nothing drops when the headset loses a hand.
  `rubiconvr_holsters.txt`; `sim` in it tries the gesture before the weapons move ([docs/HOLSTERS.md](docs/HOLSTERS.md)) (#50).
- 🧪 **An energy blade in your hand, the hand's part (untested in the headset):** with `rubiconvr_blade.txt` a melee
  weapon's trigger becomes a switch: pull it to light the blade, pull again to put it out, hold it for the game's own
  slash. The blade follows your hand and knows how hard you swing it, whatever the AC does under you
- 🧪 **Energy blade, the picture (untested in the headset):** a white-hot beam with a coloured glow out of the AC's
  weapon, a trail when you swing it and a flash when it comes on, in both eyes, each with the blade of its own frame.
  `colour`, `core`, `glow`, `width`, `trail` and more in `rubiconvr_blade.txt`; `test` shows one without a weapon
  ([docs/BLADE.md](docs/BLADE.md)) (#50).
- 🧪 **The sound and feel of the holsters and the energy blade (untested in the headset):** a servo, a magnet and a clunk that
  rings out in the hip; an electric crack and a roar, a deep hum that rises and tears with your swing and bends past your
  head, a hissing cut. All computed by the mod (a weapon stowed or drawn is a recorded sound since), each heard at its hand or hip as you turn, and both hands
  feel it. Under 15 % energy the hum stutters. `sound`, `volume` and `haptics` in `rubiconvr_holsters.txt` and
  `rubiconvr_blade.txt` ([docs/BLADE.md](docs/BLADE.md), [docs/HOLSTERS.md](docs/HOLSTERS.md)) (#50).
- 🧪 **Manual reloads: the hands (untested in the headset):** a thumb on the thumbrest at either hip takes a magazine, even
  while that hand holds and fires a gun; near the other arm's weapon a magnet turns it onto the magazine well's line, draws
  the AC's hand along and seats it with a thump. A thumb that just rests takes nothing. An empty weapon's trigger is kept
  from the game. Both controllers vibrate. `rubiconvr_reload.txt`; `sim` in it tries the gesture with made-up magazines
  ([docs/RELOAD.md](docs/RELOAD.md)) (#50).
- 🧪 **True 3D in the missions:** a mission holds more camera values than the test arena, and a safety limit threw half of its frames back to a
  flat picture. The limit now fits, and the search for those values runs on four threads instead of one (#50).
- 🧪 **The hitch three times a second:** the mod's own safety check of the game's memory held the whole game up for about 15 ms, three times a second.
  Frames were lost, and the game's own arms flashed up in exactly those frames. It now takes a millionth of a second (#50).
- 🧪 **The whole upper body is yours:** the chest stands upright under your head and the shoulders hold still on it. The game's own lean, recoil and
  turning movement no longer reach them, and the arms go straight into what is drawn, so the game's arms should not flash up when you shoot or
  turn. `upper game` in `rubiconvr_vrik.txt` brings the game's movement back (#50).
- 🧪 **Repair kit and scan (untested in the headset):** in play push the right stick up for a repair kit, down for a scan. One push, one press, with a tick in
  your hand; turning never sets it off. `stick_dpad off` in `rubiconvr_hands.txt` turns it off ([docs/BUTTONS.md](docs/BUTTONS.md)) (#50).
- 🧪 **B dodges:** in play B is the quick boost, a burst the way your left stick points, and X switches the boost on and off. In menus B still
  goes back (#50).
- 🧪 **Manual reloads: rack it:** the part on top of the rifle stays on the gun. With the magazine in it glows: grip it, pull it back, let go, and it
  snaps home, loaded. You feel its teeth as you pull, hear it stop, and it slams shut with a double clack of real steel, felt in both hands. Taking
  hold is forgiving, and a grip near it is never your shoulder weapon's. `slide off` in `rubiconvr_reload.txt` brings the raised cover back (#50).
- 🧪 **Manual reloads: the grip does it all:** no thumb rest any more. A grip takes a magazine at your hip when a gun is empty, loads the gun you hold over
  one, and pulls the rack; everywhere else it fires your shoulder weapon. `take thumb` for the old way (#50).
- 🧪 **Manual reloads: real metal (untested in the headset):** recorded clicks and clunks, layered from real things made of steel, beside the game's own
  sounds: click, click, click on an empty gun, a magazine taken from the hip, drawn in, home, slammed home, the gun's part
  pressed shut, a weapon stowed and drawn. Each knock is felt where it is heard. They come with the download and are not in this
  repository; a mod you build yourself is silent there. `sound on`, `off`, `0..1` or `made`, and `sound_part off` in `rubiconvr_reload.txt`
  ([docs/RELOAD.md](docs/RELOAD.md#the-recorded-sounds)) (#50).
- 🧪 **Manual reloads: their first sounds:** the set made by the mod, now silent unless `sound made` asks for it; the game's own go on beside either
  ([docs/GAME-SOUNDS.md](docs/GAME-SOUNDS.md)). The made set: grabbing a magazine, the old one leaving, the magnet
  taking hold and letting go, the magazine seated, dropped, none left, and a dry trigger. All computed by the mod when
  it starts, no recordings: heavy steel, hydraulics and a low end, heavier for a bigger magazine, panned to the hand.
  Vibration patterns go with the reload either way. Listen
  without the game in `docs/reload-sounds/index.html` ([docs/RELOAD.md](docs/RELOAD.md)) (#50).
- 🧪 **Manual reloads, the game's side (first try in the headset 2026-12-22):** with `rubiconvr_reload.txt` there an arm weapon
  that has thrown out its magazine stays empty until yours is in, then is ready at once, or, for a weapon whose plan is learned, after the last
  piece of the game's own reload with its own sounds (`time plan`, not tried in the headset yet); the shoulder weapons reload as
  always. In a menu, a cutscene, or with the other hand lost for two seconds, the game finishes the reload by itself.
  `rubiconvr_reload_probe.txt` logs what the mod reads of all four weapons, and writes nothing
  ([docs/RELOAD.md](docs/RELOAD.md)) (#50).
- 🧪 **Manual reloads: the magazine you see (untested in the headset):** a magazine of our own in both eyes, in the hand, on
  its way into the gun and falling out of it, hidden by what is in front and lit by what is around it. Its shape follows
  the weapon: a box, a drum or one large shell. Where each gun's magazine well is starts as a guess and is tuned live:
  `mesh show` and `well` in `rubiconvr_reload.txt` ([docs/RELOAD.md](docs/RELOAD.md)) (#50).
- 🧪 **The energy blade burns the AC's own energy (untested in the headset):** while it is lit it takes 6 % of the EN gauge a
  second, and 3 % once as it lights, the same way a boost does, so the recharge delay and the empty generator stay the
  game's; at zero it goes out. `rubiconvr_energy_probe.txt` only watches, to hold the numbers against the gauge
  ([docs/BLADE.md](docs/BLADE.md)) (#50).
- 🧪 **The energy blade cuts (untested in the headset):** swing the lit blade through an enemy and it loses AP: more the
  harder and the deeper you cut, once per swing, and a blade held still in an enemy burns a little. It never touches your own AC
  or your allies. `rubiconvr_blade.txt`: `hits log` only says what you would have hit (the default), `hits on` leaves an
  enemy its last point, `hits kill` finishes it ([docs/BLADE.md](docs/BLADE.md)) (#50).
- ✅ **The gun shoots where you point it (seen with the right one; a gun in the left hand is still to try):** both barrels follow their controllers, and the shots leave along the barrel
  instead of being pulled to the reticle (the right gun, 150 shots: typically 0.1° off the controller's line, wherever the
  reticle was). `aim_offset` in `rubiconvr_vrik.txt` tilts the guns in your hands (#50).
- 🧪 **A stowed weapon hangs at the AC's hip (untested in the headset):** it flies the last bit between your hand and the
  hip, and the empty hand opens. `show both` in `rubiconvr_holsters.txt` hangs both there to look at (#50).
- 🧪 **Longer arms that stretch a little (untested in the headset):** `arm_length` makes the AC's arms longer, and
  `arm_stretch` lets them grow a bit more when your hand is out of their reach (#50).
- 🧪 **The log says what made a frame long (untested in the headset):** `long` in `rubiconvr_pace.txt` writes a line for
  each game frame over 11 ms: which part was late (our work, the Present, our hold, the render thread, the game's camera),
  whether the game was waiting for a signal the mod holds, which threads really ran, page faults, files read and shaders
  made; and once a second the counts and the worst three. Off without the word. The `pace:` line also says which skipped
  pairs were kept back by the camera guard and which never had a right eye
  ([docs/FRAME-PACING.md](docs/FRAME-PACING.md)) (#50).
- ✅ **Shoulder weapons fire with the grips and hit where you look:** tried with both cannons, and with a lock on the
  training AC. The reticle moves with your head and the mech follows later, so a shoulder shot could leave well beside
  it; now it leaves along your view, even 37° off the mech's own aim. `shoulder reticle` in
  `rubiconvr_aim.txt` sends the shot along your line of sight through the reticle, with the HUD in the picture or on
  its own panel. With a target locked the game aims as before, missiles that launch upward stay the game's, and so does
  each shoulder's first shot, which shows where its muzzle is. The grips are settled: left and right fire that shoulder's
  weapon, hold for a charged one, and do nothing else in play ([docs/SHOULDER-AIM.md](docs/SHOULDER-AIM.md)) (#50).
- ✅ **No more flicker in a turbo boost:** the camera now stays exactly on the AC at any speed (0.0 cm off in every
  frame at up to 172 m/s). Before, in about one frame in ten the camera was
  put where the AC had been a frame earlier (0.8 m behind at 90 m/s), so its body jumped forward and back. The AC's
  place is now read at the moment the camera is written, with nothing predicted or smoothed; `step old` in
  `rubiconvr_cam_head.txt` brings the old way back to compare, and the log's `path:` line gives the largest distance in
  cm each second ([docs/CAMERA-PATH.md](docs/CAMERA-PATH.md)) (#50).
- 🧪 **Where the shots go, the game's side of the hand aim (untested in the headset):** each weapon slot's shots can be
  sent along a line of ours through the shot matrix the game keeps for that slot, with no pull toward the lock; the
  arms take the hands' lines, the shoulders keep the reticle. `rubiconvr_aim.txt`: `probe` logs what every shot
  followed (the barrel, the reticle, the lock), `aim slots` writes, and `test 30` proves it without hands
  ([docs/SHOT-AIM.md](docs/SHOT-AIM.md)) (#50).
- Fixed a hang: the picture could freeze for good when the frame rate dropped, two threads each waiting for the other.
- 🧪 **No more tenth-of-a-second freezes in heavy scenes (untested in the headset):** the game sometimes waits for a
  signal the mod keeps back for the right eye, and only a 100 ms limit let it go; two of those also switched the headset
  to the flat screen for a moment. The wait is now noticed within a few milliseconds
  ([docs/NATIVE-STEREO-RESEARCH.md](docs/NATIVE-STEREO-RESEARCH.md) 8w) (#50).
- 🧪 **Locked on an enemy: the view stays in your AC, and you walk where you look (untested in the headset):** with a
  target the game keeps the enemy's place where the mod read the AC's, so the camera stood at the enemy while your AC
  walked away; it now always follows the AC's body. Pushing the left stick goes where you look, whatever the mech
  faces. Under Target Assist the mech stays on the enemy, the right stick turns your view without breaking the lock,
  and a flick of it still reaches the game. In the pause menu nothing is pushed any more, and the view is where you
  left it when you resume ([docs/LOCK-ON.md](docs/LOCK-ON.md)) (#50).
- 🧪 **The camera guard no longer throws away good frames (untested in the headset):** it held back frames "drawn with
  the game's camera", but nearly all of them were ours: the game copies our camera from slot to slot, and a few
  left-over views outvoted the 145 other values of a frame. Each one held back made the world stand still for a frame.
  It now knows which frame every camera value belongs to, counts everything, and names what it finds: this frame's
  camera, ours of an older or newer frame, or the game's own ([docs/CAMERA-GUARD.md](docs/CAMERA-GUARD.md)) (#50).
- 🧪 **The guns point where you point (untested in the headset):** each arm weapon's barrel now runs along its
  controller's aim ray instead of lying as the grip is held; the aim is steadied (2.5 ms late at 100 degrees a second),
  the wrist stays inside its limit and the elbow goes behind the gun. The ray from each muzzle is published for the
  shots to follow, and `on` in `rubiconvr_aim_dots.txt` shows a short faint line out of each gun. The shoulder weapons
  keep the game's reticle ([docs/HAND-RAY.md](docs/HAND-RAY.md)) (#50).
- 🧪 **The right eye patches only what it reads (untested in the headset):** at 120 fps the scan for camera values also
  matched memory the game had already given to its next frame: up to 80 writes a frame were skipped, and now and then
  the mod's write could land on top of the game's. The constant buffers are now taken from exactly what the right
  eye's command lists bind (each table's size from its root signature), and the log counts what the game changes
  under them: both counts in `native: cost:` should read 0; `unbound` in `rubiconvr_native.txt` brings the old way
  back to compare ([docs/NATIVE-STEREO-RESEARCH.md](docs/NATIVE-STEREO-RESEARCH.md) 8u) (#50).
- 🧪 **The VR UI no longer freezes the picture (untested in the headset):** with `rubiconvr_vr_ui.txt` on, the game's
  picture stood still while the game ran on, because the scene's own image gets the same clear as the HUD's at the
  title and was taken for it. The HUD's image is now found by what it does over many frames, the scene's
  final write is never redirected, and if the scene still stops reaching the screen the split switches itself off
  and says so in the log. `dump` in the file writes the HUD and the game's picture to PNG files, live
  ([docs/VR-UI.md](docs/VR-UI.md)) (#50).
- 🧪 **No finished picture is passed over any more (untested in the headset):** at 120 fps in a 120 Hz headset the
  game's frames ended just before or just after the headset took one, so up to 28 times a second one pair of eyes was
  shown twice and the next one never: a double step, seen as flicker while boosting. With `buffer` in
  `rubiconvr_pace.txt` the pairs are shown in order, one may wait for the next headset frame, and a late game is never
  held; the `pace:` log line counts what is left ([docs/FRAME-PACING.md](docs/FRAME-PACING.md)) (#50).
- 🧪 **Slow stretches keep both eyes (untested in the headset):** when a fight got slow, the mod took it for a loading
  screen and dropped to the flat screen for seconds, and it sometimes held the game up for a tenth of a second itself.
  Now a slow frame in play stays in stereo; without a new pair of images the last pair stays up, for 2 s at most, and
  a load is told by other signs. `loadrule`, `stallwatch` and `pairhold` in `rubiconvr_native.txt` compare it with how
  it was ([docs/DROPOUTS.md](docs/DROPOUTS.md)) (#50).
- 🧪 **Less of each frame spent on the second eye (untested in the headset):** boosting fell from 120 to 105-118 fps
  partly because the graphics card waits while the mod writes the right eye's values into the frame and takes them out
  again. Both are now done eight places at a time with faster reads; `fastpatch off` in `rubiconvr_native.txt` is the
  old way ([docs/NATIVE-STEREO-SPEED.md](docs/NATIVE-STEREO-SPEED.md)) (#50).
- 🧪 **The arms written into the picture itself, against the flicker (its first run showed the game's arms for seconds and a hand without its gun; mended since, untested):** about 1 frame in 15
  still showed the game's own arms, because the pose was written in a race with its animation. The mod can now find
  the bones each part is drawn with, in the memory the graphics card reads, and put your arms in there just before
  the game submits the frame: no race, and both eyes and the shadows get the same arms. Put `arms` in
  `rubiconvr_palette.txt` before the start, then walk, turn and aim for some seconds. The write into the pose goes on all
  the time: until every part is known the arms are as without the file, and they are again when you take the word out
  ([docs/BONE-PALETTE.md](docs/BONE-PALETTE.md)) (#50).
- 🧪 **A flicker meter for both eyes (untested in the headset):** put `on` or `snap` in `rubiconvr_flicker.txt` and every
  pair of eye images is looked at as it goes to the headset. The log then says each second how many flickered, where,
  in which eye and with which known cause, and how many with none; `snap` keeps pictures of the worst ones
  ([docs/FLICKER-METER.md](docs/FLICKER-METER.md)) (#50).
- 🧪 **The headset runtime's crash when the game closes (untested in the headset; run against a stand-in runtime):**
  our session was still alive when the game's process ended, and Virtual Desktop's runtime crashed destroying it.
  The mod now stops first: from the window's close on nothing of the game's is written, held or replayed; at
  ExitProcess (hooked in Windows' kernel32.dll) the session is ended and our threads leave, in 3 s at most. The
  rarer crash in the game's own heap is not explained; one way we could have caused it is closed. The recordings
  were silent because the game is muted in Windows' volume mixer; `record_run.ps1` now shows the recorder's warning
  ([docs/EXIT.md](docs/EXIT.md)).
- 🧪 **The head's true transform (untested in the headset):** the camera sat 6 m above the AC's head and on its
  vertical axis, because the bone was placed on a point 6 m over the model's origin and without the AC's
  rotation (the pose itself was read correctly). The head file's new `source` word puts it on the character's
  own matrix: `body` (the rest head: steady), `pose` (the animated head, with its orientation) or `draw` (the
  head as it was drawn); `rest`, the default, is as before. `rubiconvr_head_xf.txt` logs every candidate side
  by side once a second, with the matrices the frame is drawn with
  ([docs/HEAD-TRANSFORM.md](docs/HEAD-TRANSFORM.md)).
- 🧪 **The VRIK body, second build: the arms' spinning found and fixed, and the chest comes under your head (untested in
  the headset):** the first build solved the arms again every time the game wrote its pose, often from a half-blended
  one, and each bad look started the fade over; now the game's pose is read once per frame at the camera write, the
  arms are solved once, and those same bytes are put back. Losing the hands or the pose for a quarter of a second
  changes nothing. The AC's upper body turns at the waist toward where you look (`torso on|off`, `torso_limit`,
  `torso_smooth`), because a standing AC keeps its legs the other way; the elbows no longer pop when an arm goes
  straight, and a `SPIN` number in the log says how much any bone turned in one frame. A self-test replays the
  failed run ([docs/VRIK-V1-BUILD.md](docs/VRIK-V1-BUILD.md) section 12) (#50).
- 🧪 **One game frame for each headset frame (untested in the headset):** the game ran 120 frames a second
  against the headset's 72, so each headset frame showed the world one or two game steps on in turn, and the
  camera "ping-ponged" whenever the AC moved. The mod now holds the game's Present (in dxgi.dll, never the
  game's exe) so the game makes exactly one frame, one pair of eyes, per headset frame, finished 1 to 3 ms
  before the headset takes it, and draws it with the head pose predicted for the headset frame that shows it.
  A cap at the headset's own rate only: a slower game is never held and the headset's rate is never touched.
  `rubiconvr_pace.txt` (`on|off`, `lead <ms>`, `log`, `ahead on|off`); the `pace:` log line counts pairs shown
  once, repeated and skipped ([docs/FRAME-PACING.md](docs/FRAME-PACING.md)) (#50).
- 🧪 **No more one-frame flashes of the game's own camera (untested):** now and then the game drew a whole frame
  from its third-person camera before the head camera replaced it. In native stereo the mod now checks each
  frame's camera at Present and keeps such a frame from the headset (the one before stays up for that frame),
  and the head camera is written sooner after the game's. `guard off` in `rubiconvr_native.txt` turns it off,
  `guard log` logs each frame (#50).
- 🧪 **The AC's own head out of your view, a second way (untested):** the entity fields tried so far did not
  hide the head in play, so the mod can now leave the head's draw calls out in its own D3D12 layer, for both
  eyes, in the passes that draw your view only, so the head's shadow stays. `learn` in
  `rubiconvr_head_hide.txt` lists the draws nearest the head bone in the log, `draws on` leaves them out;
  never in the garage or menus, and nothing in the game is written (#50).
- 🧪 **The VRIK body, first build:** behind `rubiconvr_vrik.txt` (off without it, switched live): `probe`
  logs the AC's arm bones (it has hands with five three-joint fingers) and when the game writes its pose;
  `test raise` lifts the right arm by a fixed angle and counts, at three points of the frame, whether what
  the mod wrote is still there; `arms on` makes both arms follow the motion controllers (two-bone IK, the
  hands' grip poses from OpenXR, scaled to the AC's arm). Only while the head camera sits at the AC's eyes;
  whether the write shows on screen is the first thing to test
  ([docs/VRIK-V1-BUILD.md](docs/VRIK-V1-BUILD.md)) (#50).
- 🧪 **Body lock and auto-rotate:** behind `rubiconvr_body_lock.txt` (`on`), the right stick still sets where
  the AC's front points, your head looks around freely, and once you look more than 15° away from the AC's
  front the AC turns itself toward where you look and stops within 3°, without your view turning with it.
  The turn is a right-stick value handed to the game through the mod's input layer, so the game turns the AC
  itself and nothing is written into it; every number is tuned live in the file. With no
  `rubiconvr_facing.txt`, the facing verified in the headset is now the default (#50).
- 🧪 **Native stereo's dark, streaked right eye, the cause found and fixed (untested in the headset):** the
  right eye's patch mistook a row of other data followed by the three-row view for a view-projection and wrote
  into that row (a texel size: the streaks; the inverse projection: the dark lighting). The match now checks the
  matrix really is a projection times the view; `snap` writes a note with what made each picture and compares
  the two eyes in numbers, and `zeroshift`, `nopause`, `lists` and `skiplists` join the live bisect words (#50).
- 🧪 **Native stereo's frame rate, the 29 ms scan made about 1 ms (untested in the headset):** the right eye was
  right at 21 pairs a second because finding the camera's matrices in 1.1 MB of constants took 29 ms a frame
  with the GPU waiting. The scan now runs while the GPU draws the left eye and only looks closely where a quick
  check says a camera value could be (same result, bit for bit: `verifyfast` compares live); a 200 ms look that
  held every other second's frame moved to its own thread; a `native: cost:` log line says where each frame's
  time goes (#50).
- 🧪 **Which way the AC faces, three ways at once:** the two read-only probes of the AC's place (the chase
  camera's own chain and the physics world) and the head hide are now in the stereo build, each switched on
  and off live by its file next to the game, without a restart; once a second the log lines up the AC's
  facing by each probe and by the AC eyes against the way the AC travels, so one test run shows which is
  right (#50).
- 🧪 **The AC faces where you look (face-look), first build:** behind `rubiconvr_face_look.txt`, your
  headset's turn (and, if you ask, its up and down) turns the game's own camera, so the AC turns and aims
  where you look instead of steering like a tank; the stick still turns you, smoothly, and your view never
  chases the AC's turn. A read-only probe finds the camera's angle fields live, writes stop on their own if
  the game puts its own back, and nothing is written in the garage or outside normal play (#50).
- 🧪 **Room scale: take a step, and your AC takes one:** with `roomscale on` in `rubiconvr_cam_head.txt`, a real step in
  your room makes the AC walk as far for its size (50 cm of yours, about 4 m of its own; `roomscale_step`), on the ground and
  in play only; your stick always wins, and leaning, crouching, turning or swinging the sword is meant never to walk it.
  Your head moves the view from the AC's eyes, in the AC's facing, and the view slows to a stop at the edge of
  its head (`roomscale_radius`, 0.6 m) instead of leaving it; both eyes, native stereo's right eye included,
  move together; recentring the headset puts you back at the AC's eyes, facing its front. The lean is 1:1 with
  the eyes' own scale by default (`roomscale_scale auto`), so the world keeps its size; off by default
  (docs/ROOM-SCALE.md) (#50).
- 🧪 **Tab out without pausing:** while the headset shows the game, clicking the desktop (to type, say) no
  longer tells the game it lost the focus, so it keeps running; keys typed and the mouse moved on the
  desktop never reach it. Windows' own messages and answers are adjusted in the mod's process only (never
  the game's code); `off` in `rubiconvr_focus.txt` gives the game the truth (docs/BACKGROUND-FOCUS.md) (#50).
- 🧪 **The VR UI, curved:** the HUD wraps round you on one curved layer, 1.4 m away and 60 degrees across, so
  every gauge is the same distance away and faces you; tilted 8 degrees down to where your eyes rest. Falls
  back to the flat quad on runtimes without curved layers. Size, distance, angle and tilt change live from
  `rubiconvr_vr_ui.txt`; untested in the headset (#50).
- 🧪 **A sharper picture in the headset (upscaling per eye):** each eye now keeps only the part of the game's
  image it can see, and draws it at the headset's own resolution with AMD's sharp upscaler (FSR 1's EASU and
  RCAS, our own shaders) instead of letting the headset stretch it. Or, with `fsr`, through AMD's FidelityFX
  DLL beside the mod (FSR 4 on RX 9000 cards), which you can swap for another. Off unless
  `rubiconvr_upscale.txt` is next to the game; settings change live. FSR's full temporal mode needs each eye's
  depth and motion, which comes later.
The ✅ lines were seen in the headset on the day-one test build; their code lands in pull requests still to come.
- ✅ **A second mission is fully playable: Illegal Entry.** Twelve minutes to its boss and into the fight, at a steady 72 frames a
  second. The boss won. Most likely the whole game is playable by now; nobody has tried the rest yet. (#49)
- 📼 **New clips from real missions:** four from Illegal Entry, with its boss, and two from Grid 135 Cleanup, at the top of the
  clips. (#49)
- **A guide to the controls:** every button, what your hands do, and the reload step by step, in [CONTROLS.md](CONTROLS.md). (#48)
- 📣 **The first version is called "Grid 135 Cleanup"**, after the first mission finished in VR. The whole game should be playable; expect
  jank. (#47)
- ✅ **The first mission is finished in the headset, from its start to its end.** It ran at about 75 to 100 frames a second, up from about 45,
  with short hitches that we are working on. (#47)
- 📣 **The first version comes out tonight, as an alpha release candidate, and we are looking for testers.** (#46)
- ✅ **The flicker is gone, in the build being tested now.** One of the mod's own safety checks held the whole game up three times a second, and in
  exactly those frames the game's own arms flashed up. It now takes next to no time, and your arms stay with your hands. (#45)
- 🧪 **The first mission has been played in the headset.** It loads and plays, but not smoothly yet: that is what we are working on. (#45)
- 📼 **New clips: a fight with an AC that fights back, and reloading by hand.** Six clips above, from the build being tested
  now. The dodge on B, taking a magazine with the grip alone and pulling back the part on top of the rifle are in that
  build and not in this repository yet. (#45)
- **Credit where it is due:** the reload sounds coming with the alpha are made from real recordings in the Sonniss GDC 2026
  bundle, and the README now names Sonniss and the five sound makers behind them.
- ✅ **The HUD on a curved panel of its own:** it is off the picture and wraps round you, sharp and easy to read, and the
  picture no longer freezes with it. Being built: the reticle and the gauges round it on a layer that is locked to your
  head. (#43)
- ✅ **Quick reload and perfect reload:** bring the gun to your hip and it reloads itself, or slam the magazine in by hand
  and get a few extra rounds. (#43)
- ✅ **Holsters over your shoulders, first try:** reach over a shoulder and squeeze the grip to stow or draw. With your arms
  relaxed at your sides, the grips fire the shoulder weapons again. (#43)
- **Still open:** the arms do not follow your hands closely enough yet, and they still flash into the game's own pose for
  single frames. Five pieces of that are being worked on. (#43)
- 📼 **The clips above now run newest to oldest.** (#43)
- ✅ **The sword carries you to the enemy:** swing with an enemy in range and your AC is pulled all the way to it, and the
  cut lands as you arrive. In today's test all 7 swings in range hit, from standing still, from a boost and from 55 m away
  in the air. The range is 50 to 70 m on the ground and 70 to 90 m in the air, further with a harder swing. Three clips
  above. (#42)
- ✅ **One swing for each draw:** the sword comes out for one real swing, then it cools down. Drawing your arm back first is
  part of that swing. (#42)
- ✅ **A slash along your real cut:** a bright line with sparks at the angle you swung. It is ours, made to look like the
  game's. (#42)
- ✅ **Your head steers the assault boost up and down:** look up to climb, down to dive. The AC climbed 0.95° for each degree
  the camera tilted. (#42)
- 🧪 **Feel the boost and the sword:** a kick as you swing, a rumble in both hands that grows while you are pulled in, two
  thumps when you hit, and a low rumble during the assault boost. Not tried in the headset yet. (#42)
- **Still open:** hands and guns can still look mangled. The new arms that should end that did not switch on in today's test;
  the cause is found and being fixed. (#42)
- 📣 **Not a one-to-one conversion:** the top of this page now says what kind of VR mod this is: features are tweaked or
  reinvented for VR, and you perform the motion instead of pressing a button. (#42)
- 📣 **Developer preview:** what works today is at the top of this page, and the alpha is planned for Friday, December 25. (#41)
- ✅ **Walk backwards while you look forward:** the AC's legs turn and walk, and its upper body keeps facing where you
  look. (#41)
- ✅ **Swing the sword yourself:** the left trigger brings the green sword out for free, your first swing pays the game's
  normal energy, and you get two swings before it cools down. In the air a swing pulls you to the enemy, from up to 70 m
  away in today's test. Still open: some swings did not count because the arm froze for moments, and the game's own attack
  sometimes started beside yours. The cause is found, and the fix is built but not tried yet. Being built: the reticle
  picks the enemy you strike. (#41)
- ✅ **Reload by hand:** an empty gun throws out its magazine. Rest your thumb on the thumbrest at either hip to take a
  new one, bring it to the gun, and a magnet seats it. For now it runs beside the game's own reload, which
  still fills the gun by itself. Being built: a quick reload with the gun brought to your hip, and a few extra rounds
  when you slam the magazine in yourself. (#40)
- ✅ **The AC's own sword follows your hand:** the green blade comes out along your real forearm. Still open: the game's
  attack animation plays on the arm at the same time. Being built: the trigger only brings the sword out, and your own
  two swings are the attack. (#40)
- 🧪 **Holsters at your hips:** bring an open hand to a hip, feel a tick, squeeze, and the weapon is stowed; the same again
  draws it. It answers in the headset, but the stowed weapon still shows in your hand, and taking a magazine could stow
  the sword by accident, so it is switched off until both are fixed. (#40)
- 🧪 **Longer arms that stretch a little:** the AC's arms are 10 % longer and give a little more when you reach out. The
  first version changed length from frame to frame; it now measures a steady length. (#40)
- ✅ **Shoulder weapons fire with the grips and hit where you look:** the reticle moves with your head and the mech
  follows later, so a shoulder shot used to leave well beside it. Now it leaves along your view, even 37° off the
  mech's own aim. With a target locked the game's own lock aims them. Clip of both cannons against the training AC. (#39)
- ✅ **The right gun shoots where you point it:** its shots follow your hand instead of being pulled to the reticle,
  typically 0.1° off the controller's line over 150 shots. A gun in the left hand is still to be tried. Still open: the
  hands and guns can look mangled for single frames, most of all in a fight with a target locked. (#39)
- ✅ **No more flicker in a turbo boost:** in about one frame in ten the camera was put where the AC had been a frame
  earlier. It now stays exactly on the AC, measured at up to 172 m/s. (#39)
- 📼 **Weapons from the AC's head:** clips of the arm guns and the shoulder cannons firing, seen from inside.
- ✅ **Native stereo, both eyes lit right:** the right eye's dark walls and streaks are gone. The mod had mistaken
  other data for a camera value and written over it. Finding the camera values takes about 1 ms a frame, down
  from 29.
- ✅ **The camera sits at the AC's real head, and stays there:** it was on a copy of the AC's position that fell up
  to 8 m behind in a boost. Measured along the ground against the head as the game draws it, it now stays within
  about 15 cm at every speed.
- ✅ **Your arms are the AC's arms:** the AC's arms, hands and guns follow the motion controllers, and its chest
  turns under your head. The first try spun wildly and then lagged: the game was being read while it was still
  mixing its animation, so up to 80 of 105 updates a second were thrown away. Such a read is now recognised, and
  the arms move every frame. Still open: they drop out for single frames, about 1 in 15.
- 🧪 **A sharper picture:** each eye is upscaled on its own, to the headset's own resolution.
- 🧪 **Tab out without pausing:** the game keeps running while you type on the desktop, and the desktop's mouse no
  longer turns the AC.
- 🧪 **Smooth locomotion:** you walk where you face; when you look more than 15° to the side, the AC turns
  to follow your look, through the game's own stick input, and your view stays steady. Seen working in
  the headset on a test build; this pull request is the clip and this note, and the code lands with the
  integrated build in a pull request still to come.
- **The builds on GitHub no longer fail at random:** the test runner lost the exit code of a test that
  finished very fast and counted it as failed, and one test failed when its threads started late. Both
  fixed, at the cause. (#35)

**2026-12-21, day zero**
- 🧪 **The VR UI in native stereo:** the HUD comes off both eyes' pictures, not just the left: the mod now
  takes the HUD out inside the same drawing it copies for the right eye, so both eyes get the scene alone and
  the HUD is drawn once, on its own flat quad. Only while the eyes show the game; menus and the garage keep
  their HUD on the theater screen. Off by default (`rubiconvr_vr_ui.txt`); untested in the headset (#50).
- 🧪 **The VR UI, first build:** the game's HUD comes off the picture and onto one flat quad of its own, 60
  degrees wide at 1.4 m, sized from your headset's resolution and following lazily like the screen. The game
  draws its HUD into a layer of its own; the mod sends that layer to the headset instead, so the eyes get the
  scene alone. Off by default (`rubiconvr_vr_ui.txt`: `watch`, then `on`); untested in the headset (#50).
- 🧪 **True stereo, first build:** the game draws each frame for your left eye, then the mod runs that same
  frame's drawing again for your right eye, with the camera moved by the distance between your eyes. Both
  eyes come from the same moment, and shadows, culling and animation are shared. Behind a test file, with
  an unchanged-replay check first. The game re-records its drawing lists before each frame ends, so the mod
  records a copy of every drawing command as the game makes it, and runs the copy again for the right eye.
  No code in the game is touched (#28).
- 🧪 **Toward true stereo (both eyes from the same moment):** the probe now searches the game's GPU-side
  memory for where it keeps the camera's view for drawing, the place a second eye's view has to go. The
  plan replays each frame's drawing for the second eye, so shadows, culling and animation are shared by
  both eyes from the start, and no code in the game is touched (#28).
- 🧪 **The game in stereo, first try:** behind a test file, the game draws one frame for your left eye and
  the next for your right, each from that eye's place in your head, with a field of view that covers what
  each eye sees; every image goes to the eye it was drawn for, tagged by the camera write itself, and the
  headset shows each eye from where it was drawn. Per-second pacing and mismatch counts in the log, a
  check mode to prove the eyes are not swapped, and a switch for the game's anti-aliasing and motion blur
  while the eyes alternate (#28).
- 🧪 **The AC's eyes:** the head camera can sit in your AC's head (`anchor ac`): the mod finds your AC
  by watching it move with the camera (read-only), puts the view just in front of its head and lets you
  lean and look around from there at real scale; in the garage and anywhere the camera isn't following
  the AC, the game's camera is left alone. A near-plane setting keeps the AC's own head out of the view
  until it can be hidden, and a body probe logs the skeleton (the ACs have five-fingered hands) (#50).
- 🧪 **Sharper than the monitor:** the game capped its resolution to the monitor's (2560 x 1440), so each eye
  had half the headset's rows. With `rubiconvr_render_size.txt` beside the game, the mod tells the game the
  monitor also takes the headset's size (from Windows' own display DLLs, never the game's code) and the
  launcher sets 16:9 at the eye's full height (5120 x 2880 on a Quest 3 at Ultra; heavy until FSR is wired
  in). Off by default (#50).
- 🧪 **Native stereo: the right eye's lighting fixed (in a test mode).** The right eye had unlit walls and
  streaks; a live bisect traced it to one camera patch, and with that held back both eyes' lighting matches
  in the headset. Next: full depth with correct lighting, the head camera merged in (#34).
- 🧪 **Native stereo, first light:** the game's whole frame is now drawn a second time for the right eye in
  the same game frame (stable through loads, the garage and missions); the left eye is right and follows
  your head, the right eye's view is being fixed. GIF of the left eye added (#33).
- 🧪 **FSR per eye, the upscaler:** two AMD FSR contexts, one per eye, at the headset's full eye size from a
  smaller render, through AMD's own signed FidelityFX DLL beside the mod (swappable, never built in). Offline on
  an RX 9070 XT, AMD's driver gave both eyes FSR 4; wiring it into each eye's render comes with native
  stereo (#32).
- 🧪 **The AC's head out of your view (first step):** research, a probe that finds the AC's own part models
  in the game (seen working in AC TEST), and switches that try each of their display settings, the first
  test to hide the head from your view while its shadow stays; not yet seen working (#50).
- 🧪 **Room scale (built, not yet in the game's camera):** lean, crouch and look around inside the AC's head;
  walk away from its centre and the AC walks after you on the left stick (your own stick always wins), then
  stops under you; recentre puts you back at its eyes. Genkō's room-scale rules, scaled to an AC; off by
  default (docs/ROOM-SCALE.md) (#50).
- ✅ **The game bridge:** everything the mod reads or writes in the game now goes through one guarded layer:
  data only, never the game's code; every address is checked by its signature at start, and a feature whose
  address moved after a game update switches off cleanly instead of crashing (#31).
- 📼 GIFs of the day's verified tests (#30).
- 📐 **A physical world for the hands:** research and design for hands and forearms that rest on walls,
  rocks, other ACs and the ground instead of going through: the game's own Havok physics world asked from
  the game thread, the depth buffer and the ground under the feet as the fallback, Genkō's hand contact
  scaled to the AC's hand, and one collision layer for hands, weapons and melee (#29).
- ✅ **The game's camera, driven by us:** a data-only write (no patch to the game) moves, turns and widens
  the game's own camera, landing in time on 100 % of frames with no flicker; your head can drive it. This
  is the base for rendering each eye (#27).
- 📐 **Hands in the plan:** if the AC's hands have fingers, they get Genkō's finger and hand contact (fingers
  bend round what they touch and stop at surfaces); the body probe checks for finger bones first (#28).
- ✅ **Screens follow you:** turn away from the screen and after half a second it glides smoothly round in
  front of you, keeping its distance; recentring snaps it; one shared piece of code for every floating
  panel, menus and cutscene screens next (#26).
- ✅ **The game's camera found, live:** a read-only probe of the GPU's passes and the camera data showed the
  game camera (position, facing, FOV, 16:9 aspect) updating every frame in the title, the garage and
  missions, ready for a per-eye camera; the render thread does about 90 % of the GPU work (#25).
- ✅ **Native stereo, headset side:** each eye gets its own image on a projection layer at the headset's
  full per-eye resolution (2688 × 2880 on a Quest 3 at Virtual Desktop's Ultra), 90 pairs a second, poses
  and FOVs published for the game's camera (#21).
- ✅ **Motion controls:** the VR controllers drive the game directly through its own Steam Input, no
  virtual gamepad, no driver (#20).
- ✅ **Sharper screen:** the launcher reads the headset's resolution and sets the game's to match, with a
  percentage to scale it up or down in 10 % steps (#16).
- ✅ **The game loads in VR:** the launcher starts the game offline with the mod loaded, and the game plays
  on a big screen in front of you, placed where you're facing and moved again when you recentre (#9, #10,
  #13).
- Recording of every test run: only the game's window and its own sound (#14, #18).
- Research, from public sources and our own read of the exe: starting the game without anti-cheat, the
  renderer, the camera, input, cutscenes, the AC's skeleton and the VR body plan, frame generation and
  upscaling for VR (#5, #7, #8, #15, #19, #22, #23).
- FSR will be swappable: AMD's own signed DLL beside the mod, so the driver's FSR 4 upgrade or a player's
  own upscaler tool can replace it (design 5d).
- The design: native stereo from the start, motion controls in v1, VR bodies, holsters, physical melee,
  aim-cone targeting, FSR per eye (#1, #3, #4, #11, #12).
- The project starts: the repo, the skeleton DLL, self-tests and builds on GitHub (#1, #2, #6).

## What it will be

- The whole game in a PC VR headset (OpenXR): missions, the garage, menus, briefings and cutscenes.
- A head camera from the AC's head, with your own head tracking and room scale on top.
- The AC's own head hidden from your view, so nothing blocks it.
- The HUD on one flat panel, and comfort options for the game's speed.
- **Motion controls**, a priority for the first release: your hands drive the AC. A gamepad still works.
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

## Building

From a fresh clone to a mod that runs, step by step: [docs/BUILDING.md](docs/BUILDING.md). Third-party code is listed in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Licence

[MIT](LICENSE). This is a fan project, not affiliated with or endorsed by the game's developer or
publisher. You need your own copy of the game.
