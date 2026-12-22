# Holsters at the hips

The owner, 2026-12-22: "figuring out holsters for left and right hip to stow weapons and grab them". The parts and what
they tell each other: `src/carry/CarryTypes.h`.

## The hands

Status: written 2026-12-22, **untested in the headset** (🧪). Code: `src/carry/CarryFlow.h` (what happens when),
`CarryConfig.h` (the words), `Carry.cpp` (the live part), `src/input/HolsterHold.h` (what the game does not get).
Self-test: `carry_flow_selftest`.

### What the pilot does

1. Bring a hand to a hip, either one. A tick says: here.
2. Squeeze the grip. The weapon leaves the hand and flies the last bit into the holster, a fifth of a second.
3. The hand is empty. Its trigger does nothing, its aim dot is gone, and it can do other things.
4. Bring it back to that hip and squeeze again: the weapon flies into the hand and fires as before.

Each weapon belongs to its own arm's hand: the left hand draws the left arm's weapon, from whichever hip it hung it on.
A holster holds one weapon. A full one, or a hip where this hand has nothing to draw, refuses with an event of its own.

### Where a hip is

The place and its zone are the magazines' (`docs/RELOAD.md` "The hands"), from the headset alone: half a metre under the
neck, 20 cm to each side, within 26 cm, and at most 10 cm ahead of the body. By the numbers of a body 175 cm tall:

| The hand | From the hip | A squeeze is |
|---|---|---|
| on the hip | 3 cm | a holster's |
| at the thigh, where a pistol hangs | 20 cm | a holster's |
| the arm hanging straight down | 25 cm | a holster's, just |
| the arm down and a little ahead | 32 cm | the shoulder weapon's |
| elbows bent, guns at the waist | 33 cm, 28 ahead | the shoulder weapon's |
| on a seated pilot's knees | 47 cm, 42 ahead | the shoulder weapon's |

So a pilot who stands with hanging arms and squeezes a grip for the shoulder missiles stows a gun. That is where a hip
holster is, but it is the first thing to look at in the headset; `zone_size 20` or `hip 20 45 5` moves the edge up.

### Whose grip is it

In play a grip fires that side's shoulder weapon. The game reads the pad at moments of its own, up to a frame before we see
the same press, so deciding after the press would be too late: the missile is gone. The grip is therefore taken **before**
it is squeezed, while an open hand is at a hip or up to 8 cm outside (`band`). A press there reaches only us, and then:

| The hand at that moment | The grip is |
|---|---|
| at the hip | the holster's until it opens, wherever the hand goes |
| just outside and coming nearer | nobody's yet: up to 0.2 s for the hand to arrive, then the shoulder weapon's |
| just outside, not coming nearer | the shoulder weapon's, one game frame late |
| holding a weapon that fired within 0.3 s (`guard`) | the shoulder weapon's: that is a fight at the hip, not stowing |
| swinging past at more than 4.5 m/s (`slow`) | the shoulder weapon's |
| anywhere else, or already squeezed when it came | the shoulder weapon's until it opens |

A press that was not taken beforehand never moves a weapon, so no press does both. The self-test runs the headset at 72 to
125 Hz against 22 to 90 game frames a second and has the game read the pad every millisecond.

The grips are taken from the VR pad on its way to the game (`HolsterHold.h`), as an empty weapon's trigger is
(`TriggerHold.h`). A stowed weapon's trigger goes the same way; the reload holds a trigger for its own reason, and either
one is enough. A real gamepad is never held back. The values are 400 ms old at most: when our thread stops, everything is
the pilot's again. In a menu, every grip and trigger is the menu's.

### A magazine at the same hip

The thumb takes magazines and the grip moves weapons, and neither looks at the other. A hand can do both, in any order or
at once: it stows its weapon with a magazine on its thumb, and still has the magazine. The one rule between them: a weapon
that is not in its hand takes no magazine. A magazine that was on its way to it is let go after half a second, and nothing
is lost.

### Lost hands and everything else that goes away

- **The headset loses the hand**, which it does at the hips: the hand is where it was, and a squeeze within a second still
  counts there. Later the grip is the shoulder's.
- **The controller goes away** (asleep, off, out of range): its grip reads open, but nothing ends and nothing begins. When it
  comes back with the grip held, that is not a new squeeze.
- **Nothing but a squeeze moves a weapon.**
- **The pause menu**: the weapons stay where they are.
- **A scene, the garage, a loading**: for every other part both weapons are in the hands. After 3 s, or with another
  player object, they really are.
- **Death** is not looked for by itself: the holsters are empty at the next sortie.

### What the others do with it

`carry::Latest(&c)`, any thread, lock-free; false means both weapons are in their hands. `carry::Ready(c, i)`: weapon `i` is
in its hand and has arrived.

- The hands' rays (`body/Vrik.cpp`): none for a weapon that is not ready. So its aim dot is hidden, and `aim slots` leaves its
  slot to the game (`aim/ShotAim.cpp` asks by itself too, also for `test`).
- `Weapon::way` runs evenly from 0 to 1. A weapon can be turned back on its way: `way` then becomes 1 - `way`. A picture that
  eases it the same from both ends (a smooth step) shows no jump. `from` says where it comes from, which a draw needs: with
  `sides either` that can be the other hip.
- `Stowed` and `Drawn` come when it arrives. The start is `way` leaving 1.
- One event a write; `events` counts them. `eventWeapon` is the weapon, `eventSide` the hip, `eventHand` the hand that feels it.

### The words

`rubiconvr_holsters.txt` next to the game's exe, read again every 250 ms. Without it nothing here runs. `arms on` in
`rubiconvr_vrik.txt` is needed. Lengths are the pilot's centimetres, times are seconds.

| Word | Without it | What it does |
|---|---|---|
| `sim` | off | to try the hands without the picture and the sound: this part vibrates, and logs each tick |
| `sides either` / `sides own` | either | either hip for either hand, or each hand its own |
| `zone_size` | 26 | this near a hip |
| `zone_front` | 10 | no further ahead of the neck than this |
| `zone_keep` | 6 | past both by this the hand has left |
| `height` | 175 | the pilot's height, for the hips |
| `hip OUT DOWN BACK` | 20 0 5 | the hips from the neck instead; DOWN 0 is from the height |
| `band` | 8 | the grip is watched this far outside the zone |
| `early` | 0.2 | a squeeze there waits this long for the hand |
| `way` | 0.2 | the weapon's flight; 0 is at once |
| `guard` | 0.3 | no stowing this soon after the trigger |
| `slow` | 450 | nor by a hand faster than this, cm a second |
| `withhold on/off` | on | a stowed weapon's trigger is kept from the game |
| `hint on/off` | on | the tick at the hip |
| `haptics` | 1 | `sim`'s own vibrations, 0 to 2 |
| `log on/off` | on | the line a second, while something goes on |
| `off` | | the whole feature |

`height`, `hip` and the zone are also words of `rubiconvr_reload.txt`, with the same defaults. Change them in both.

### Where the numbers come from

Genkō's scabbard, back slot and quiver (`src/game`), whose owner tuned them in the headset: 0.16 s to turn a sword into the
hand and 0.2 s to leave a bow string (`way`), 0.3 s after a parry before the katana may be sheathed (`guard`; 1.5 s was
"hard to get in a fight"), 450 cm/s for the back slot (`slow`; 300 refused real ones), hands that closed 0.2 s early
(`early`). Guesses: `band`, the second a lost hand still counts, the 3 s of a scene.
