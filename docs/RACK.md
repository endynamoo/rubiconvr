# The rack

The last step of a reload by hand, as the owner wants it (2026-12-22): "keep the rack on there instead of it expanding and make the
animation a simple rack pull and release". The magazine goes in, the free hand takes hold of the part on top, draws it straight
back and lets go; it snaps home and the gun is loaded.

This page has what was looked up, the numbers taken from it, and why. All numbers are *untested* in the headset. Sources are
public pages, for facts and ideas only. The code: `src/reload/PartWork.h` (the motion), `PartSlide.h` (which part), `PartPlan.h` (what is
learned of a weapon). `slide off` in `rubiconvr_reload.txt`: the part is lifted and pressed shut, as the game has it.

## What was found

**Real guns**

- Pulled all the way back and **let go**, never led home by the hand: [Gun Digest][gd], [Athlon Outdoors][ath]. So the hand's work
  ends at the back; what follows is the spring's.
- Home again fast. A 9 mm pistol filmed at high speed has its slide at the rear 18 ms after the trigger and home at 63 ms: 45 ms
  ([Bookstaber][bk]). A .22 pistol with 34 mm of travel: about 20 ms forward, a cycle of 58 ms ([slide accelerometer][ha]).
- **It bounces.** The same accelerometer shows two small bounces on the .22 and one very small one on two others.
- The gun dips forward as the slide lands. One owner measured it: a lighter spring made the dip smaller on one pistol, and changed
  nothing on another ([SIG forum][sig]).
- Not found: a maker's figure for a slide's or a charging handle's travel.

**VR games**

- Meta's advice for a bolt in VR: a loose grab, a loose travel, and the handle weighing more than the rest of the gun, so that the
  hand does not take the wrong thing. Too much of it feels "floaty or mushy" ([Be Generous][gen]).
- What players complain about: the pistol jumps into the off hand when they reach for its slide, and nobody knew which button takes
  it ([Into the Radius][itr]). "You accidentally grab the gun instead of the reloading mechanism" ([BONELAB][bon]). An animation that
  tears "where your hand actually is" from what is seen, and makes the reload wait for it ([Pavlov][pav]).
- What is praised: a breech that shuts with a push from anywhere, or a flick ([Road to VR on Half-Life: Alyx][rtv]).
- For vibration: brief, clear signals, short pauses between them, and exactly with the sound and the picture ([Meta, haptics][hap]).
- Not found: a talk or article by a VR shooter's makers that gives their slide's numbers.

**The hand that is seen and the hand that is felt**

- Reaching, people do not notice a hand drawn 7 % faster or 12 % slower than their own ([Zenner and Krüger 2019][zen]). A hand that
  lags more reads as something that resists: the idea behind pseudo-haptics ([Lécuyer and others 2000][lec]).

**The game itself** (run72's trace, the rifle 10020100)

- Every shot throws its top cover back **0.27 m, straight along the barrel**, nothing up or across. That is 3.3 cm for the player, and
  the only way back the game itself shows to be clear. In its reload the cover goes up and forward, not back.

## The numbers

| What | Number | Why |
|---|---|---|
| Where it is taken | 14 cm beside it, anywhere on 24 cm of its length (`parts_zone`) | A loose grab. The whole hand's width beside it, and more |
| Whose grip it is there | the part's, 10 cm further out than that too (`grip_room`) | A squeeze meant for the rack must never fire the shoulder weapon |
| How far the part goes | as far as its own shots throw it, 0.2 to 0.45 m; 0.3 m where that is not known | It can neither leave the gun nor cut into it where the game takes it itself. 0.3 m is a *guess* |
| The hand's way for it | that way in the player's cm, but at least 5 cm | 3.3 cm is over before it is felt. The part then goes 2 cm for 3 of the hand's, which reads as weight |
| Which way counts | along the barrel, and a third of what goes sideways with it | A pull 45 degrees off counts nine tenths: nobody follows a line they cannot feel |
| Resistance | the part starts at a third of the hand's speed and has caught up at the stop | The latch gives, then it runs. It lags by 0.4 cm of the player's at most |
| Lag in time | none | The part stands where the hand has it, in that very frame |
| The stop | the part stops, and the drawn hand with it, however far the player's goes on | A stop that is seen and heard, for there is none to feel |
| Slips off | 12 cm past the stop, or out of the zone | A pull that never lets go of the grip racks the gun all the same |
| Counts as pulled | three quarters of the hand's way, with the way it would still go in 30 ms | Hands open before the arm stops |
| Let go before the stop, but counted | the part runs on to the stop in 40 ms at most, then home | The whole motion is seen and heard, however sloppy the pull |
| Home | 70 ms, faster and faster: a quarter of a swing | A spring's own motion. It takes as long from half the way. 70 ms is 5 frames at 72 Hz; the real 20 to 45 would be 2 or 3 |
| Bounce | one, 6 % of the way, 50 ms | Real ones do; a second is not seen |
| Loaded | as it hits home | With the sound of it, not after the bounce |
| Heard | at the stop: its last teeth and a stop. Home: a double clack 28 and 82 ms after it lands, so the second is the bounce | Recorded steel ([RELOAD.md](RELOAD.md#the-recorded-sounds)). Only the slam is louder |
| Felt | six ticks on the way back, each harder; a hard one at the stop; home, two at full strength in both hands | Each where its sound is. The hand has let go, but it still holds the controller |
| Led home by the hand | counts too | Wrong on a real gun, no reason to punish it |
| Not far enough | home by itself, nothing happens | It can be tried again at once |
| Nobody comes | after `parts_wait` the part goes back in 90 ms and snaps home by itself: loaded | What is heard is seen |
| The quick reload | loaded with the magazine, and the part does the same | Both hands are busy; it is only seen |
| A grip closed on the way | takes it too, at two thirds of the zone | Nobody should have to open the hand first |

## The motion

All of the player's hand's way is `h`, 0 to 1; the part's own is `s`.

- **Pull**: `s = 0.35 (h - 2h² + h³) + 3h² - 2h³ + 0.7 (h³ - h²)`: slope 0.35 at the latch, 0.7 at the stop, never backwards.
- **Run on**: straight to `s = 1`, at the hand's speed or faster, never more than 40 ms.
- **Home**: `s = s₀ cos(90° · t / 70 ms)`: at rest where it was let go, fastest as it lands.
- **Bounce**: `s = 0.06 sin(180° · t / 50 ms)`.

## The drawn hand

From the grab on, the AC's hand is on the part, at the place on its length where the player's was. It goes with it to the stop and
stays there. Let go, it stays where it let go and becomes the player's again in 0.2 s; it does **not** follow the snap.

## Left out

The gun nudged forward as the part lands: real ones do a little, but the hold moves the gun's parts only, and moving the gun would
move the muzzle, the well and the hand with it. The pulse in the hand stands in for it.

## Which part, on another weapon

The plan says it by itself; there is no table of weapons.

1. A part that the game itself draws back and lets go once the magazine is in: a bolt. Just so, as far as the game takes it.
2. Else what its reload opens and shuts on top or at a side, not under the barrel; of several the one furthest out from the barrel's
   line, for that is where a hand finds it. Straight back, as far as its shots throw it.
3. Else, when its reload opens nothing, what most of its shots throw straight back and that lies 0.25 m or more off the barrel's line:
   a slide. A barrel that recoils lies on that line and is none.
4. Else none: the magazine loads it. Only a hatch under the barrel: pressed shut, as before.

A part that **turns** (a drum that swings out, a gun that breaks open) has to stand open for the magazine. It stays the player's to
shut, before the rack; alone it is the last step. Every other part the game's reload moves is held at home while the player has the
gun, a bolt that it cycles as a shot does too: on the rifle that is bone 5, 0.45 m back and forth beside the rack.

How far the shots throw a part, and which bolt only cycles, is learned with the plan. A plan from before this knows neither: it pulls
0.3 m, and that bolt still moves. `parts learn` in `rubiconvr_reload.txt` for a moment has it learned again, from one reload that runs by
itself; a gun of kind 3 finds its slide only then.

[gd]: https://gundigest.com/rifles/ar-15/ar-basics-mastering-the-nuances-of-charging-handle-and-bolt-release/amp
[ath]: https://athlonoutdoors.com/article/3-ways-use-charging-handle/
[bk]: https://david.bookstaber.com/Interests/2017/08/chronos-high-speed-video-camera-for-shooter-diagnostics
[ha]: https://hackaday.io/project/175064-pistol-slide-acceleration-measurements/details
[sig]: https://sigforum.com/eve/forums/a/tpc/f/430601935/m/4590003824
[gen]: https://developers.meta.com/vr/blog/be-generous-vr-design-tips-to-reduce-player-frustration/
[itr]: https://steamcommunity.com/app/1012790/discussions/0/5221353200089407734
[pav]: https://steamcommunity.com/app/555160/discussions/0/3175575850985012105
[bon]: https://steamcommunity.com/app/1592190/discussions/0/3395175706735256154/?ctp=2
[rtv]: https://www.roadtovr.com/inside-xr-design-best-shotguns-in-vr-what-makes-them-great-feedback/2/
[hap]: https://developers.meta.com/vr/design/haptics-best-practices/
[zen]: https://umtl.cs.uni-saarland.de/paper_preprints/zenner-krueger-hand-redirection-thresholds-vr-19-pre-print.pdf
[lec]: https://hal.archives-ouvertes.fr/hal-00844954/file/vr2000.pdf
