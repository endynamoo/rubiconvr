# Manual reloads

The owner, 2026-12-22: "grab a magazine with the thumbrest of either hand even if it's occupied to reload, it should
be magnetic like our animations we did for genko on the bow and finishers", and "Magazines can still auto kick out
but you have to manually reload them." The parts and what they hand each other: `src/reload/ReloadTypes.h`.

## What the player does

Status: written 2026-12-22, **untested in the headset** (🧪). Code: `src/reload/ReloadFlow.h` (what happens when),
`ReloadConfig.h` (the words), `ReloadSim.h` (the stand-ins), `Reload.cpp` (the live part), `src/input/TriggerHold.h` (the
withheld trigger). Self-test: `reload_flow_selftest`.

1. A weapon runs empty. The game throws its magazine out; its trigger now only clicks.
2. The OTHER hand goes to a hip, either one, and its thumb comes down on the thumbrest. It takes a magazine although it
   holds a gun: its trigger and grip keep working.
3. The thumb stays down and the hand brings the magazine to the empty weapon.
4. Within 20 cm of the well's line the magnet takes it: the magazine turns onto the line, the AC's hand goes along, both
   hands feel it.
5. A sixth of a second later it is on the line and goes in by itself, faster the nearer it is, and seats with a thump.
   The thumb may be off by then, and the hand on its way: a flick at the weapon is enough.

A weapon that still has rounds is reloaded the same way; its old magazine goes out when the new one is on the line, not
before, so changing one's mind never leaves an open gun. The thumb lifted anywhere else drops the magazine: it falls, and
nothing is lost. With nothing in reserve the hand stays empty and gets one short, dull buzz. One magazine at a time.
Shoulder weapons are not part of this.

## The hands

**A thumb rests on the thumbrest most of the time**, so a touch alone says little. A magazine is taken by

- a **new touch** (the thumb was off for 0.17 s or more) at a hip, or made up to a second before the hand gets there; or
- a hand that **arrives** at a hip with its thumb already down, but only when the weapon it would feed has half its
  magazine or less, and once per arrival. `arrive off` leaves only the new touch.

A hand that hangs at the hip never takes one, and neither does a hand in front of the body. The sensor itself reads off
for up to 150 ms in a steady rest (measured in Genkō), so a held magazine survives 250 ms. An empty hand that comes to
the hip while the weapon wants a magazine feels one tick: here it is.

**The hips** follow from the headset alone: under the neck, half a metre down for a player of 175 cm (`height`), 20 cm to
each side. Nodding and glancing do not move them; turning round does. Within 26 cm takes, and at most 10 cm ahead of the
body: hands that aim are further forward. Standing or sitting makes no difference.

**The magnet works in the well's own frame**, so neither the AC's speed (85 m/s is 0.7 m a frame) nor the weapon's arm
moving shows in the magazine's way. What it draws the AC's hand to is a place, eased over 0.16 s and given back over 0.2 s
(`Flow::pull`, `pullTo`); the arm is solved for the eased goal (`body/VrikFrame.h`, one call). By default that hand does
not turn, since it holds a gun and the barrel follows the controller; `turn 40` lets it. All distances are the player's;
the AC's arm is about 8.19 times as long, and the live scale of the arms is used.

**When something is missing.** The hand not tracked: the magazine is kept 2 s, and with the magnet on it goes in. The well
or the ammunition not read: a quarter and half a second. A menu: everything stands still, and every trigger is the menu's.
Out of play: forgotten.

**The left stick.** The left thumb leaves its stick to take a magazine, so the walk stops while the left hand reloads.
`keep_walk on` lets it go on as it was, for as long as the left hand has the magazine and at most 4 s; pushing the stick
ends it. It is off: a mech that walks on by itself is a surprise, and the moment without it is about a second.

**The dry trigger.** While a weapon that is reloaded by hand is empty, its VR trigger does not reach the game, so the game
does not start its own reload with it. A real gamepad's trigger still does.

### Where the numbers come from

Genkō's bow, scabbard and finishers (branch `test/next`, `src/game`), whose owner tuned them in the headset. The header of
`ReloadFlow.h` has the whole list.

| Number | From |
|---|---|
| hip zone 26 cm | the hip quiver's reach, 30 (25 was too small) |
| a touch up to 1 s early | hands closed 17 cm short of the quiver, 0.2 s early |
| 250 ms and 0.17 s for the thumb | a steady rest that read off for 150 ms |
| magnet 20 cm | the bow string's 25 (14 was too small), smaller because a well is a point |
| lets go 8 cm further out | wiping the blade: takes at 9, lets go at 14 |
| on the line in 0.16 s | turning a sword onto its scabbard's line |
| in at 30 cm/s and more | the short sword's magnet |
| back in 0.2 s | the hand leaving the bow string |

Guesses: how much faster it gets near the well (4 times), the line's length (15 cm), the half magazine of `arrive`, where
the magazine sits in the hand (8 cm over the grip, 3 ahead), and the hips' 20 cm to the side.

### Trying it without the game's magazines: `sim`

`sim` in the file gives both arms a made-up magazine of 30 rounds and 150 in reserve that empties while the trigger is held,
and a well under each fist, 8 cm below the grip, going up into it. The game's own weapon fires as usual until the made-up
magazine is empty; then its trigger is withheld until the new one is in.

### The words

`rubiconvr_reload.txt` next to the game's exe, read again every 250 ms. Without it nothing here runs. `arms on` in
`rubiconvr_vrik.txt` is needed. Lengths are the player's centimetres, times are seconds.

| Word | Without it | What it does |
|---|---|---|
| `sim` | off | the stand-ins above; `sim_rounds 30`, `sim_reserve 150`, `sim_rate 8` a second |
| `zone hip` / `zone any` | hip | a new touch takes a magazine at a hip, or anywhere |
| `zone_size` | 26 | this near a hip |
| `zone_front` | 10 | no further ahead of the neck than this |
| `zone_keep` | 6 | past both by this the hand has left |
| `height` | 175 | the player's height, for the hips |
| `hip OUT DOWN BACK` | 20 0 5 | the hips from the neck instead; DOWN 0 is from the height |
| `arrive` | 0.5 | a resting thumb that arrives takes one at this share of the magazine or less; `off` |
| `arrive_time` | 0.12 | and stays there this long |
| `touch`, `lift`, `grace`, `early` | 0.05, 0.17, 0.25, 1 | the thumb: down this long, off this long before a new touch, off this long and still holding, this long before the hip |
| `hold UP AHEAD` | 8 3 | the magazine in the hand, from the grip |
| `reach` | 20 | the magnet, from the well's line |
| `span` | 15 | that line's length |
| `leave` | 8 | past the reach by this it lets go |
| `angle` | 180 | the magazine may lean this many degrees off the line (180: any) |
| `lock` | 0.16 | onto the line |
| `pull_in` | 30 | cm a second at the line's far end, four times that at the well |
| `back` | 0.2 | the hand given back |
| `arm on/off` | on | the AC's hand goes along |
| `turn` | 0 | and turns with it by at most this many degrees |
| `withhold on/off` | on | an empty weapon's trigger is kept from the game |
| `keep_walk on/off` | off | the walk goes on while the left hand has a magazine |
| `hint on/off` | on | the tick at the hip |
| `haptics` | 1 | the vibrations' strength, 0 to 2 |
| `log on/off` | on | the line a second |
| `off` | | the whole feature |

### For the other parts

`reload::LatestFlow` gives the newest `Flow` to any thread. `reload::Use(Parts{...})`, once at the start, hands in the
weapons' ammunition, the wells, and a call for every event (`Flow` itself holds only the newest one). A well is asked for
with the AC's place as the hands were placed (`Carrier`): made from a place read at another moment it would be up to 0.7 m
off at full speed. `Flow::eventWeapon` is the weapon an event is about. In the hand a magazine's z is up out of the fist
and its y the way the fingers point.

## Sound and feel

Status: built 2026-12-22, **untested in the headset** (🧪), and nobody has listened to it in the game yet. Code:
`src/reload/ReloadSynth.h` (the sounds), `ReloadSoundLogic.h` (the settings word, the ring, the mixer),
`ReloadSound.cpp` (the thread and Windows' output), `ReloadFeel.h` (the vibrations, how heavy a magazine is).
Self-test: `reload_sound_selftest`. To listen without the game: open `docs/reload-sounds/index.html`.

### The sounds

Each is computed when the mod starts, from ringing modes, falling sines, filtered noise and a small room: no
recording, nothing of the game's, no file to ship. Three takes for each of three weights, 72 in all, 9.6 MB of
memory. The seconds are for a medium magazine; a light one takes 0.85 of them, a heavy one 1.25.

| Event | What it is | Seconds | Peak |
|---|---|---|---|
| Grabbed | two latches, the weight coming off its rack, the arm's hydraulics | 0.62 | 0.60 |
| NothingLeft | two dull clicks | 0.34 | 0.38 |
| OldOut | the bolt thrown back, a vent, the magazine sliding out and knocking on its way | 0.78 | 0.66 |
| MagnetOn | a hum rising for 0.34 s, faster and faster, that locks with a clank | 0.80 | 0.50 |
| MagnetOff | the hum falling away | 0.42 | 0.36 |
| Seated | the thump at once, two hard clicks at 0.09 s, the bolt slamming home at 0.27 s | 1.05 | 0.85 |
| Dropped | let go; the ground 0.26 s later, and two bounces | 1.10 | 0.62 |
| DryFire | one dry clack | 0.26 | 0.48 |

**Weight** (`WeightOf`): `Feed::Single` or a magazine of 6 rounds or fewer is heavy, up to 24 medium, more is light;
not known is medium. Heavier is lower, longer and has more low end. The limits are a guess until the weapons' real
numbers are in.

**Playing them**, from any thread, at the frame an event happens (`Flow::eventSeq` changed):

```cpp
reloadsound::Play(flow.event, HeardAt(flow.event, flow.hand), ammo[static_cast<int>(Other(flow.hand))]);
```

`HeardAt` puts OldOut and Seated at the weapon and the rest at the hand with the magazine. For a DryFire pass the
weapon's own arm and its own ammunition. MagnetOff, Seated and Dropped end a MagnetOn that still hums.

**The player.** `Play` writes one 64-bit slot of a 16-slot ring and wakes our thread: no lock, no wait, no
allocation; a full ring drops its oldest. That thread makes the sounds (one at a time, at the lowest priority, with
rests), mixes up to eight at once, bent under full scale, and feeds WASAPI in shared mode with 20 ms of buffer.
Between reloads the output is stopped. A sound asked for more than 0.3 s ago is left out.

**Switch**: `rubiconvr_reload.txt` next to the game's exe; without it nothing here runs. `sound 0..1` is the volume
(0.6 when the file does not say), `sound off` is 0. Read once a second, live.

**When it is silent**, the log says why, one line each time it changes:

- `reload sound: MUTED`: the game is muted in Windows' volume mixer. Our sounds play in the game's process, in its
  own line of the mixer, so they are muted with it. The mod only reads this and never changes it.
- `reload sound: quiet`: no output, or it went away. Tried again every 5 s; a changed default output is picked up at
  the next reload.

### The vibrations

`FeelOf(event)` gives a pattern for the hand with the magazine and one for the weapon's hand; Seated has both. The
times are the sound's, so a knock is felt as it is heard; `Weighed` applies the weight. Pulses in a hand never
overlap, because a new vibration replaces the one running.

**Who plays them.** `src/reload/Reload.cpp` runs one `PatternPlayer` a hand, once per camera write, times `haptics`. Each
pulse goes through `xrinput::Vibrate` (any thread; one waiting per hand, the newest wins) to the XR thread, which gives it in
`Sync` with `xrApplyHapticFeedback`. The `Haptic` action is bound to both hands' `output/haptic` in each profile. None is given
once the mod is leaving (`docs/EXIT.md`) or while the controls are not ours.
