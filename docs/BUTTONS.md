# The buttons: what the game writes, what you press

The owner, 2026-12-22: "We need to change the button icons to the icons of the OpenXR input". The game knows only an Xbox pad and draws
that pad's buttons. This page says which part of the VR controllers does each of them, and `src/ui/ButtonArt.h` draws it.

Where each line comes from: **[code]** `src/input/PadMap.h` (`kDefaultLayout`), `src/input/PlayButtons.h`, `src/xr/XrBindings.h`, held against each other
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
| right stick | turn, look | right stick | as the menu says | right stick |
| D-pad up | repair kit [public] | **nothing** | choose | left stick up |
| D-pad down | scan [public] | **nothing** | choose | left stick down |
| D-pad left | drop a weapon; option, left [public] | **nothing** | choose | left stick left |
| D-pad right | option, right [public] | **nothing** | choose | left stick right |
| L3 + Y | core expansion [public] | left stick click + Y | | |
| Menu | menu | the left controller's menu button | the same | the same |
| View | not known | **nothing** | not known | **nothing** |

On an Index the left hand's A and B are X and Y, and Menu is a firm press on the left trackpad [code]. The simple controller has only the two
triggers and Menu [code]; it gets Touch's pictures all the same.

What a button does beside this is the mod's own and has no picture of the game's: a grip behind a shoulder stows the weapon
([HOLSTERS.md](HOLSTERS.md)), a grip at a hip takes a magazine ([RELOAD.md](RELOAD.md)), a short pull with a sword brings it out
([GAME-SWORD.md](GAME-SWORD.md)).

## What reads oddly

1. **In play four buttons of the game's have nothing: the D-pad.** So in VR there is **no repair kit**, no scan and no dropping of weapons. The game's own
   picture stays there. See the proposal below.
2. **B and X change places in play, and only there.** The same letter in the game's text stands for two different buttons. What counts is what the
   *action* is for: "X: quick boost" is the player's B also in a message that stops the game, while "B: back" under the same message is B.
   A place that cannot tell the two apart is wrong in one of them. The way out would then be the game's own Control Assignments: with quick boost on B
   and boost on X there, the game writes the right letters by itself, and `PlayButtons.h` is not needed.
3. The change needs the head camera (`AcEyesOn`) and a moving scene (`!SceneStill`). In play without the head camera B and X are what they say.
4. **Core expansion is L3 and Y together.** On an Xbox pad these are two thumbs, on VR controllers both are the left one. Hardly possible. It is
   unlocked later in the game, so it does not hold up the first missions.
5. In a menu the left stick stands for the D-pad. It was seen to move the rows [old]. Whether **every** menu of the garage takes it, also left and right, is not
   checked.

## A proposal for the D-pad and View (for the owner; not built)

**Hold Menu and push the right stick.** Up: repair kit. Down: scan. Left: drop a weapon. Right: option. With Menu held, A is View.
A short press of Menu is the menu as before, only it comes when you let go.

- Nothing happens by accident. The thumbrests, the obvious choice, are no good: a thumb lies there most of the time
  ([RELOAD.md](RELOAD.md)), and the first turn of the right stick would use up a repair kit.
- It costs what it costs on the pad: the left thumb leaves the stick for a moment.
- It works on Touch and Index, in play and in the garage, and is one small class beside `PlayButtons.h`, with a test. While Menu is held the right
  stick must not turn the AC.
- The picture would be the right stick's arrow with the three lines of Menu in its corner.

**Later, in the mod's own way ("You perform the motion"):** the repair kit from your chest. An open hand to the chest, a tick, a squeeze.
The holsters have all it needs, but the zone has to be found in recordings: magazines go into guns right in front of the chest, and a kit used by
mistake is gone. For the alpha the button is the safer way.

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
says otherwise. OpenXR only names profiles the mod offers bindings for (Touch, Index, simple), so a Quest 3's Touch Plus or a Reverb G2 comes as the
one the runtime translates it to. The log says `xr input: the buttons are drawn as Index` when it changes.

All of them at 24, 32, 48 and 96 pixels: `cmake --build build --config Release --target button_sheet`, then `build\bin\button_sheet.exe <folder>` writes `contact.html`.

Status: 🧪 not seen in the headset yet. `button_art_selftest`: each picture's button, sent through the real mapping, gives the game that very button; no two
pictures look alike at 24 pixels; all stand out on black and on white.
