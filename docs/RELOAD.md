# Manual reloads

The owner, 2026-12-22: "grab a magazine with the thumbrest of either hand even if it's occupied to reload, it should
be magnetic like our animations we did for genko on the bow and finishers", and "Magazines can still auto kick out
but you have to manually reload them." The parts and what they hand each other: `src/reload/ReloadTypes.h`.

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

**What is missing to play them.** `src/xr/XrInput.*` has no vibration at all (Genkō's was left out when it was carried
over). It needs:

1. In `src/xr/XrBindings.h`: a `Haptic` action (a new `Kind::Haptic`, per hand), bound to
   `/user/hand/left/output/haptic` and `/user/hand/right/output/haptic` in each profile.
2. In `XrInput.cpp`: that kind created as `XR_ACTION_TYPE_VIBRATION_OUTPUT`.
3. A call any thread may make, handed to the XR thread (OpenXR calls on the session stay there), and
   `xrApplyHapticFeedback` in `Sync` with an `XrHapticVibration`: `duration` in nanoseconds, `amplitude` the
   strength, `frequency` the pulse's `hz` (0 is `XR_FREQUENCY_UNSPECIFIED`).
4. For each hand, the event, its weight and when it began; each headset frame `Due(pattern, weight, last, now, ...)`
   gives the pulses to start.
