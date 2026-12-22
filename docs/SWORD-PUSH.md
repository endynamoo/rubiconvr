# The push behind a sword swing

The owner, 2026-12-22: "it moves the player forward magnetically to you. That would be a good feeling thing, is that there's
momentum behind the swings, and the harder you swing, you get a little harder push moving you forward. And if you're in the
air, it should be a big push."

**Status: built and self-tested. Nothing of it has moved the AC in the running game yet.** Facts about the game are marked
**[live]** (measured in the owner's runs 33, 63 and 65), **[static]** (read in the exe on disk) or **[guess]**. armoredcore6.exe 1.9.0.0.

## How it plays

- Each counted swing of the sword ([GAME-SWORD.md](GAME-SWORD.md), or the blade of [BLADE.md](BLADE.md)) pushes the AC once, at once. Two swings, two pushes.
- **On the ground** 4 m for a light swing to 8 m for a hard one, level. **In the air** 14 to 30 m, also up or down at the enemy.
- It starts fast and eases out. A swing that is still getting faster makes its own push bigger.
- **At whom:** the locked enemy; else the nearest within 35° of your view; else straight ahead, level, half as far.
- It stops 7 m short of the enemy's hull. The sword is 8 m long.
- It never stacks. While the AC already goes as fast that way (a boost, the game's own dash), the swing adds nothing.
- Only the AC moves. The view is not turned.
- It ends at once at a wall, when the enemy dies or is passed, and in a menu, a scene, a loading screen or at your own death. Putting the sword
  away ends it too; the sword going in by itself after its last swing does not.

The shape of it is that of Genkō: Fallen Tsushima (ours, MIT). None of its hooks fit here; the numbers were chosen anew.

## Three ways to move the AC

| | Safety | Feel | |
|---|---|---|---|
| a. The game's own melee dash | safe: only the trigger | 31 to 38 m at up to 158 m/s, always the same; it comes 0.36 to 0.73 s after the trigger and costs 279 energy [live] | **no.** Too late for a real swing, and it cannot be made stronger. By default the sword does not start the game's attack any more |
| b. The game's quick boost, through the VR pad | safe: only the pad | at once, but always about 45 m in 0.5 s, up to 106 to 155 m/s ([guess]: that these bursts of run63 were quick boosts). Costs energy; how much is not known, and the log will say. Cannot stop short | **`way boost`**, the fallback |
| c. A velocity handed to the game's movement | a checked write of 17 bytes for each frame of the push, on the known build only | any distance and direction, stops anywhere, free | **`way velocity`**, the default |

### How the game moves the AC [static]

The player's module table holds the physics module (place, ground) and at `+0x118` the movement module (velocity). Each frame the game's step
(`+0x84E4E0`):

1. works out the AC's own velocity: sticks, boost, gravity, speed limits;
2. **adds what others ask for.** One such ask is the vector at `+0x6C0` with the byte `+0x6D1`. The game uses it itself for one of the AC's actions;
3. moves the AC through the world. Walls and floors stop it;
4. takes the added part out of the AC's own velocity again (`+0x84FCB0`), and forgets the ask one frame later.

We make that same ask, once for each frame of the push. So:

- the AC's own velocity is never written. After the push it flies on as before;
- walls hold, because the game itself does the moving;
- if our thread is late or dies, the push ends by itself after two frames;
- an ask of the game's own is never written over.

`way carry` is a second channel of the same step: what the game does when something rams an AC (`+0x460`, byte `+0x454`). It raises the AC's speed to
ours and leaves it there, and the game slows it down. More momentum, but it cannot brake before the enemy.

### Before anything is written

That these numbers are the velocity is so far only read in the exe. So the mod checks it in each run: while you move, it compares the velocity with the
way the AC really went, frame by frame. 30 of the last 40 frames must agree, otherwise nothing is written and the log says
why. Usually that is less than a second of walking. 60 wrong frames in a row take it back. Class, owner, range and flag are checked before every write.

### In the air or on the ground

The game counts the seconds since the AC stood on the ground: physics `+0x248`, from "something carries it" (`+0x82`) and "it touches the ground"
(`+0x271`) [static]. Over 0.05 s is the air. The game also says "carries" while nothing pulls the AC down, so steep rising or falling
counts as the air as well. **Not seen live yet:** what it says while hovering. The log has all of these numbers for each swing.

## The words

`rubiconvr_sword_push.txt` next to the game's exe, read again every 250 ms. An empty file is on; no file is off.

| Word | Default | |
|---|---|---|
| `on` / `off` | on | |
| `way velocity\|carry\|boost` | velocity | see above |
| `ground <light> <hard>` | 4 8 | metres; one number for both |
| `air <light> <hard>` | 14 30 | metres |
| `ground_time`, `air_time` | 0.15 0.25, 0.25 0.40 | seconds, light and hard |
| `reach <m>` | 90 | an enemy further off is not pushed at |
| `stop_short <m>` | 7 | from the AC's middle to the enemy's hull |
| `min_speed`, `full_speed` | 40, 130 | the sword's tip in m/s: the least push and the most |
| `cooldown <s>` | 0.35 | from one push to the next |
| `cone <degrees>` | 35 | how near to the view an enemy must be, without a lock |
| `free <0..1>` | 0.5 | this much of the distance with nobody there; 0: none |
| `most <m/s>` | 160 | a push is never faster, it gets longer |
| `quick_room <m>` | 40 | `way boost` only with this much room |
| `sim` | off | says what it would do, moves nothing |
| `probe` | off | once a second, and at each lift-off and landing: place, velocity, ground |
| `log on\|off` | on | a line at the start and the end of each push |

**The numbers.** All are first values, modest on purpose. The AC walks at 5 to 14 m/s, cruises at 29 to 33 and boosts at up to 155 [live]. The hard ground push peaks at 64 m/s:
a step you feel, not a boost. The hard air push peaks at 150 m/s over two thirds of a quick boost's way. A counted swing has 45 m/s at the tip,
and the AC's arm reaches about 160, so 130 is a hard swing. If it feels weak, raise `air` and `ground` first.

## The log

`push: the velocity is the AC's: a swing may push`, then for each swing (an example, not a measurement) `push: swing 3 at 96 m/s (strength 0.62), in the AIR (0.84 s off the ground, ...), at the locked enemy
[...], 41 m off: 23.9 m in 0.34 s, [...]` and `push: swing 3: done: 23.7 of 23.9 m given [...]; the AC went 25.1 m that way, at most 139 m/s; 15.2 m to the enemy's
hull`. A swing without a push says why.

## In the code

`src/push/PushMath.h` (which swing, at whom, the push, the proof; pure), `PushConfig.h` (words), `PushPad.h` (`way boost`), `SwordPush.cpp` (the thread), `src/bridge/MoveObjects.h` (the
game's two modules, the ask). Self-test: `sword_push_selftest`, with a fake game that plays the four steps above. The two class tables have signatures in
`bridge/Addresses.h`. For other parts: `Mover::Read` gives the AC's own velocity, the travelled one and the time off the ground.

While the sword is out the thread looks for the game's next frame about every millisecond, one small read. Otherwise it sleeps.

## To test in the headset

1. `rubiconvr_vrik.txt` with `arms on`, an empty `rubiconvr_sword.txt`, a pulse blade on the left arm. Put `sim` and `probe` into `rubiconvr_sword_push.txt`. Start the AC test.
2. Walk and boost for ten seconds. The log must say `the velocity is the AC's`. If it does not, stop here: the probe lines show why.
3. Stand, jump, hover for three seconds, land. The probe lines must say `OFF THE GROUND` and `ON THE GROUND` at the right moments, and more than 0.05 s while you hover.
4. Take `sim` and `probe` out. Lock the enemy from about 60 m, stand on the ground, draw the sword and swing once, lightly. A short step at the enemy.
5. Swing hard. A longer one.
6. Do both in the air. A big push at the enemy, up or down as well.
7. Swing in the air from 20 m. It must stop short, and the sword must still reach.
8. Swing at a wall, beside the enemy without a lock, and with nobody in view. It must stop at the wall, go to the enemy you look at, and go half as far straight ahead.
9. Open the menu in the middle of a push, and put the sword away in one. The AC must not go on.
10. Boost and swing. No double speed.
11. Write `way carry`, then `way boost`, and swing in the air again. Say which feels best. After `way boost` the log says what the boost cost.

## Not known

- Everything above in the running game: whether the ask takes in every state (hover, assault boost, the game's own attack).
- Which of the AC's actions uses `+0x6C0` itself. While it runs, the push ends with a line in the log. If ours is there when it starts, it may skip one height it stores [guess].
- The energy a quick boost costs.
- Whether a push of up to 150 m/s is comfortable. The view does not turn, but it is fast. `air 8 15` is half of it.
