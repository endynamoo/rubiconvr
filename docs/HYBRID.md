# Hybrid mode: the game's own controls, in full VR

**The game one to one, with our VR systems hooked in:** the headset is your view, from your AC's real head and in true stereo, with the curved display, and you play with the game's own
controls. You aim by looking. The other play mode is **Motion**, where your hands are the AC's arms and you reload yourself. We recommend Hybrid to begin with, and Motion
for advanced pilots.

Players asked for it on 2026-12-23. **Tried in the headset on 2026-12-24, with the VR controllers as a gamepad: "It feels great!"** (run95). An Xbox pad, flight sticks, and keyboard and mouse
are built and untested 🧪.

**To switch it on:** **Play mode** on the launcher's front page, **Hybrid**; beside it, under **Controllers**, what you play with. It also works while you play. **Motion** brings motion
controls back, with the reload, sword and weight settings you had.

**The head aims, and nothing else does** (the owner, 2026-12-24: "make sure you aim with the head and nothing else or else it will surely break"). Sticks and mouse turn the AC. A lock draws
no shot to itself; only what homes, slow missiles, still needs one, and the first shot of a weapon may follow it, until its speed is known.

## What it changes

Two lines in `launcher.ini`, `motion.mode=off` and `motion.with=gamepad`, `sticks` or `keyboard`. They go over everything else, your own choices and switch files beside the game too (`src/common/ShippedSwitches.h`,
`kWithoutMotion`); a part switched off with a `.off` name stays off.

| Part | Without motion controls |
|---|---|
| `vrik` | `arms off`: the AC's arms are moved by the game |
| `aim` | `arms reticle`: the arm guns shoot at what is under the reticle, with the help the shoulder weapons have ([AIM-ASSIST.md](AIM-ASSIST.md)) |
| `reload` | `off`: the game loads every gun by itself. Nothing of ours holds a reload, and a gun that waits for your hand when you switch goes back to the game |
| `sword` | `off`: the trigger strikes |
| `holsters`, `weight`, `aim_dots` | `off` |
| `icons` | `off`: the game's own Xbox buttons |
| `boost_steer` | `always on`: the game's camera goes up and down with your head all the time, so that its arms point there too. Not if Steer is off |

What stays: both eyes, the camera at the AC's head, the curved display, turning after your head, FSR, the spectator view.

## How the gamepad gets to the game

The game asks Steam Input for its controller. Started from the launcher it finds none there, so the mod reports the VR controllers as one
(`src/input/InputHooks.cpp`), and from then on the game never asks XInput. **A gamepad alone was never seen by the game in VR.** `src/input/RealPad.cpp` now reads it, 250 times a
second, and `src/xr/XrInput.cpp` lays it over the VR pad in each headset frame. So everything of the mod that looks at the sticks sees the same as the game.

- The VR controllers work beside it, as a gamepad. In a mission their B and X change places, as with motion controls: **B dodges, X switches the boost**. Until 2026-12-28 B was B, and the dodge sat
  on X, under the thumb that walks: "In arena I can't dodge" (run107). A real gamepad keeps its own layout, its X dodges. The game's hints still say X for the dodge; ours for the VR controllers
  are not shown in this mode yet.
- In a mission the right stick's up and down is not passed on: you look up and down with your head.
- Only with motion controls off. Some headset software shows its controllers as an Xbox gamepad too, and each press would come twice.
- Like the VR controllers, it counts while the headset has the game in front: not while the headset's own menu is open.

**Why the pad does not come through OpenXR.** The VR controllers do, in this mode too. For a gamepad OpenXR has a way of its own (`/user/gamepad`,
`/interaction_profiles/microsoft/xbox_controller`), but the headset's software has to deliver it. Virtual Desktop's takes the bindings and never gives a value: "We only support hands
paths, not gamepad etc." ([action.cpp](https://github.com/mbucchia/VirtualDesktop-OpenXR/blob/main/virtualdesktop-openxr/action.cpp), read on 2026-12-23). SteamVR's and Meta's were not
looked at. For software that does deliver it, the bindings would be one more profile in `src/xr/XrBindings.h`.

## Flight sticks

Who plays this game with sticks has two of them, one for each hand: VKB's Gladiator NXT (often the Omni Throttle on the left), Thrustmaster's T.16000M, Virpil's Constellation Alpha
(players' videos, looked at on 2026-12-24). They all put a program in between, AntiMicroX or Joystick Gremlin, since the game knows no sticks. Here none is needed.

- `src/input/StickReader.cpp` reads them through DirectInput, in the game and in the launcher, beside whatever else has them open. Any stick Windows knows works, up to eight axes,
  128 buttons and four hats each. Xbox pads are left out: those are **Gamepad**.
- `src/input/StickMap.h` has the layout: the left stick walks and has the left weapons, the right one turns and has the right ones. Which is which comes from the name (L, R) or the
  order; **Swap** turns it round. A single stick walks, and its twist turns.
- The launcher's Controls page shows each act and what does it; **Set**, then move or press. A line each in `launcher.ini`: `sticks.jump=231d-0200-1 b3`. **Default** takes them all out.
- Pedals, throttles and boxes do nothing until they are set. A gamepad of another make, or vJoy, is only taken when there is no real stick.
- With Joystick Gremlin or a virtual pad running, switch that off, or choose **Gamepad**.

To see what is there: `stick_map_selftest.exe --live`.

## Keyboard and mouse

The game reads both by itself (`GetAsyncKeyState`, DirectInput). What we add: the view goes along with every turn the mouse makes (`follow all` in the body lock), and in a mission the mouse's
up and down is held back (`src/input/InputHooks.cpp`, `DState`). The game's window has to be in front, else it hears no key ([BACKGROUND-FOCUS.md](BACKGROUND-FOCUS.md)).

## Not there yet

- Nothing rumbles.
- PlayStation and other pads: only if Steam or another program shows them as an Xbox pad.

## What the log says

`pad: HYBRID mode` and with what, then `pad: a gamepad in slot 0`, or `pad: no gamepad yet`. In the `aim:` lines, `THE ARMS TOO: without motion controls`.

## To try first

1. In the menus: stick, A, B. In a mission: walk, turn, jump, boost, each weapon.
2. Look at an enemy and fire each gun: does it hit where you look? The same with a target locked.
3. Empty a gun: it has to load by itself. Then switch to Touch and back in the middle of a mission, with a gun empty.
4. Do the arms point where you look, up and down too, and do they stay calm?
