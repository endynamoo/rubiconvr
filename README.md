# Rubicon Eyes

**A VR mod for Armored Core VI: Fires of Rubicon on PC.** See the planet through your AC's own eyes: a
first-person head camera with 6DOF head tracking and room scale, the HUD and menus in front of you, and
motion controls to fly and fight with your hands.

## 🚀 Tonight: "Grid 135 Cleanup", the first version you can download

**A job offer, pilot.** The mod cleared its first mission in VR today, Grid 135 Cleanup, and the update is named after it. Now we
hire you to clean up after us.

- **The job:** alpha release candidate 1 of Rubicon Eyes, out tonight, December 22, 2026, on the
  [releases page](https://github.com/endynamoo/rubiconvr/releases).
- **The area:** the whole game. **Two missions are fully playable so far, Grid 135 Cleanup and Illegal Entry**, and most likely the
  whole game is already; expect jank at the moment. We finished the first one in the headset and fought our way to the boss of the second, who
  won. Everything behind them is open ground.
- **The targets:** crashes, glitches and everything that feels wrong. Bring your own AC, legs and weapons, take the headset off
  and on, tab out, play for a long time.
- **The report:** open an [issue](https://github.com/endynamoo/rubiconvr/issues) with what you did, your headset and your graphics
  card. It did not crash for you? Tell us that too.
- **The pay:** a cleaner grid for everyone who comes after you, and our thanks.

It is for offline play only, and it is not signed yet, so Windows will warn you before it starts.

## Not a one-to-one conversion

This will not be a true one-to-one VR conversion. We tweak the game, and reinvent some of its features where that suits VR
better, so that it feels like a game made for VR.

- **You perform the motion.** You swing the sword, take the magazine and seat it, and point the gun yourself, instead of
  pressing a button that plays an animation. A button stays only for what really needs one.
- **A modern character controller.** You walk where you face, your AC's arms are your arms, and your head steers the
  assault boost. How your AC moves and answers you is built for VR, not carried over from a gamepad.

## Controls

| | |
|---|---|
| **Your hands** | Your AC's arms. Triggers fire what they hold, grips fire the shoulder weapons |
| **Left stick, right stick** | Move, turn. Click the left one for the assault boost and steer it with your head |
| **B, A, X** | Dodge, jump, boost on or off |
| **Right stick up, down** | Repair kit, scan |
| **Sword** | Left trigger draws it, your swing strikes |
| **Reload** | Magazine from your hip, seat it, pull back the part on top. Or set it to Auto in the launcher |

Everything else, with the reload step by step, is in **[CONTROLS.md](CONTROLS.md)**. The launcher's **Controls** page shows the same.

## Developer preview: the alpha is planned for Friday, December 25

Rubicon Eyes is now a **developer preview**. The game's AC test plays in VR from inside your AC, and we test it in the
headset every day (Quest 3 over Virtual Desktop, 120 Hz). The first release candidate comes out tonight, and the **alpha is
planned for Friday, December 25, 2026**.

**Working in the headset today:**
- True native stereo: both eyes are drawn from the same moment of the game, not one after the other.
- The camera sits at your AC's real head, with head tracking, and stays there in a turbo boost.
- Your arms are the AC's arms. The right gun shoots where you point it, and the shoulder weapons hit where you look.
- You swing the AC's green sword yourself, and a swing at an enemy in range carries you all the way there and hits.
- Your head steers the assault boost: look up to climb, look down to dive.
- You reload by hand, with a magazine from your hip.
- You walk where you face, backwards too, with your upper body still facing forward.

**Before the alpha:** the hands and guns that can look mangled in a fight, the holsters, better reloads, and
then the missions: two are fully playable in VR, and the next ones have to be tried.

Until the release candidate is up there is nothing to download yet. Its code lands here in a pull request first. The plan is
in [docs/DESIGN.md](docs/DESIGN.md).

### Seen in the headset

Newest first. Everything here was watched in the headset. Unless a caption says otherwise, a clip is the flat game window,
recorded on the PC; the pilot name is blurred.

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

**2026-12-22, day one**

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

Visual Studio 2026 (C++ desktop) and CMake 3.25 or later:

```
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release -- -m
powershell -File tools\run_selftests.ps1
powershell -File tools\check_formats.ps1
```

`build\bin\rubiconvr.asi` is the mod; loaded into the game, it writes `rubiconvr.log` next to the
game's executable. Third-party code is listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Licence

[MIT](LICENSE). This is a fan project, not affiliated with or endorsed by the game's developer or
publisher. You need your own copy of the game.
