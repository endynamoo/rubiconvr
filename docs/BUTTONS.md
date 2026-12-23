# The buttons: what the game writes, what you press

The owner, 2026-12-22: "We need to change the button icons to the icons of the OpenXR input". The game knows only an Xbox pad and draws
that pad's buttons. This page says which part of the VR controllers does each of them, and `src/ui/ButtonArt.h` draws it.

Where each line comes from: **[code]** `src/input/PadMap.h` (`kDefaultLayout`), `src/input/PlayButtons.h`, `src/input/StickDpad.h`, `src/xr/XrBindings.h`, held against each other
by `button_art_selftest`; **[old]** the earlier project's look at the game's own "Type A" screen ([PRIOR-WORK.md](PRIOR-WORK.md) 4); **[public]**
[RESEARCH-AC6.md](RESEARCH-AC6.md) and the wiki it names; **[guess]**.

## The table

| The game writes | In play it is | You press in play | In a menu it is | You press in a menu |
|---|---|---|---|---|
| A | jump, rise [old] | A | OK | A |
| **B** | boost on or off [old] | **X** | back | B |
| **X** | quick boost, the dodge [old] | **B** | as the menu says | X |
| Y | access, shift control [old] | Y | as the menu says | Y |
| LB, RB | left, right shoulder weapon [old] | left, right **grip** | as the menu says | left, right grip |
| LT, RT | left, right arm weapon [old] | left, right **trigger** | as the menu says | left, right trigger |
| L3 | assault boost [old] | click the left stick | as the menu says | the same |
| R3 | target assist [old] | click the right stick | as the menu says | the same |
| left stick | move | left stick | choose [old] | left stick |
| right stick | turn, look | right stick to the sides; up and down: your head | as the menu says | right stick |
| D-pad up | repair kit [public] | **right stick up** | choose | left stick up |
| D-pad down | scan [public] | **right stick down** | choose | left stick down |
| D-pad left | drop a weapon; option, left [public] | **nothing** | choose | left stick left |
| D-pad right | option, right [public] | **nothing** | choose | left stick right |
| L3 + Y | core expansion [public] | left stick click + Y | | |
| Menu | menu | the left controller's menu button | the same | the same |
| View | not known | **nothing** | not known | **nothing** |

On an Index the left hand's A and B are X and Y, and Menu is a firm press on the left trackpad [code]. On a Steam Frame A, B, X and Y are
all on the right controller, X and Y also on the left one's D-pad (down and up), and Menu is the View button [code, from Valve's list]. The simple controller has only the two
triggers and Menu [code]; it gets Touch's pictures all the same.

What a button does beside this is the mod's own and has no picture of the game's: a grip behind a shoulder stows the weapon
([HOLSTERS.md](HOLSTERS.md)), a grip at a hip takes a magazine ([RELOAD.md](RELOAD.md)), a short pull with a sword brings it out
([GAME-SWORD.md](GAME-SWORD.md)).

## The repair kit and the scan: the right stick

In play **push the right stick up for a repair kit, down for a scan**. One push is one press; the right hand feels a tick, a harder one for the kit. The
head looks up and down in VR, so that way of the stick was free. `src/input/StickDpad.h`, `stick_dpad_selftest`.

There are three kits in a mission and the same stick turns the AC, so a push counts only if

| | up, the kit | down, the scan |
|---|---|---|
| it begins in the middle | within 0.25 | the same |
| it goes out this far | 0.85 | 0.75 |
| and never further sideways than | 0.35 | 0.42 |
| it is there within | 0.35 s | the same |
| and stays for | 60 ms | 45 ms |
| the last turn or click of the stick was | 0.2 s ago | the same |
| the last one of its kind was | 1 s ago | 0.3 s |

- The game sees the button for 120 ms: at least twice, down to 22 frames a second [test].
- **In play the game gets none of the stick's up and down.** It would tilt the game's own camera, which nobody sees and the assault boost climbs with. So the boost
  is steered by the head alone; pushing the stick up in it is a repair kit too ([BOOST-STEER.md](BOOST-STEER.md)). While a push is under way its little bit of sideways is
  held back as well, so that the view does not swing.
- In a menu the stick is the menu's. One that is still pushed as the menu opens stays out of it until it was back in the middle.
- `stick_dpad off` in `rubiconvr_hands.txt` gives the stick back to the game as it was. The pictures still show the stick then.
- The log has every push, `xr input: the right stick pushed up ...`, and why one did not count, `... is no push: the stick had just turned the AC`.
- Not known to the mod: how many kits are left. So there is no other tick for an empty one.

## What reads oddly

1. **The D-pad's left and right have nothing in play**: no dropping of weapons, no option. The game's own picture stays there. See the proposal below.
2. **B and X change places in play, and only there.** The same letter in the game's text stands for two different buttons. What counts is what the
   *action* is for: "X: quick boost" is the player's B also in a message that stops the game, while "B: back" under the same message is B.
   A place that cannot tell the two apart is wrong in one of them. The way out would then be the game's own Control Assignments: with quick boost on B
   and boost on X there, the game writes the right letters by itself, and `PlayButtons.h` is not needed.
3. This change and the stick's D-pad need the head camera (`AcEyesOn`) and a moving scene (`!SceneStill`). In play without the head camera B and X are what they
   say, and there is no repair kit.
4. **Core expansion is L3 and Y together.** On an Xbox pad these are two thumbs, on VR controllers both are the left one. Hardly possible. It is
   unlocked later in the game, so it does not hold up the first missions.
5. In a menu the left stick stands for the D-pad. It was seen to move the rows [old]. Whether **every** menu of the garage takes it, also left and right, is not
   checked.

## A proposal for the rest (for the owner; not built)

**Hold Menu and push the right stick** to the left: drop a weapon, to the right: option. With Menu held, A is View. The price: Menu itself could only open when it is let go,
about a tenth of a second later than now, for the mod cannot know before that whether the stick will follow. And a dropped weapon is gone for the mission.
The picture would be the right stick's arrow with the three lines of Menu in its corner.

**Later, in the mod's own way ("You perform the motion"):** the repair kit from your chest. An open hand to the chest, a tick, a squeeze.
The holsters have all it needs, but the zone has to be found in recordings: magazines go into guns right in front of the chest, and a kit used by
mistake is gone.

**Core expansion:** both sticks clicked together could give the game L3 and Y.

## The pictures

`Render` draws them out of a few lines and circles at whatever size is asked for; there are no picture files and nobody else's artwork, so
nothing to credit. (Kenney's CC0 set was the first idea. The maker's page could not be read by the tool, so its licence was not checked and nothing was
taken from it.)

- White lines, dark inside, a thin dark hem for snow and bright sky. `backed` false leaves the white alone.
- An L or an R is the hand. The face buttons of a Touch need none, those of an Index have it in the corner of their side.
- **Filled is pressed**: a stick's top for its click; the trigger on top of the handle, the grip at its inner side, each with an arrow that pushes it.
- Menu is three lines: no maker's sign.
- False, and nothing drawn, where nothing on the controllers does it: the game's own picture stays.

`Context` is what the action is for (point 2). `Family` comes from `xrinput::CurrentFamily()`: OpenXR's current interaction profile, looked at once a second, Touch until it
says otherwise. OpenXR only names profiles the mod offers bindings for (Touch, Index, Steam Frame, simple), so a Quest 3's Touch Plus or a Reverb G2 comes as the
one the runtime translates it to. The log says `xr input: the buttons are drawn as Index` when it changes.

All of them at 24, 32, 48 and 96 pixels: `cmake --build build --config Release --target button_sheet`, then `build\bin\button_sheet.exe <folder>` writes `contact.html`.

Status: 🧪 not seen in the headset yet. `button_art_selftest`: each picture's button, sent through the real mapping, gives the game that very button; no two
pictures look alike at 24 pixels; all stand out on black and on white.
