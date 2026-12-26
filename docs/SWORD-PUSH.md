# The push behind a sword swing

The owner, 2026-12-22: "it moves the player forward magnetically to you. That would be a good feeling thing, is that there's
momentum behind the swings, and the harder you swing, you get a little harder push moving you forward. And if you're in the
air, it should be a big push."

And after the first try (run66): "if we have enemies in those ranges, we should auto attack to them magnetically", "the actual
aiming for the sword is from the reticle", and one swing for each time the sword is out.

**Status: the push moved the AC in run66 [live]. The magnet, the reticle's choice and the hit on arrival are built and self-tested,
not yet seen in the running game.** Facts about the game are marked **[live]** (measured in the owner's runs 33, 63, 65 and 66),
**[static]** (read in the exe on disk) or **[guess]**. armoredcore6.exe 1.9.0.0.

## How it plays

- Each counted swing of the sword ([GAME-SWORD.md](GAME-SWORD.md), or the blade of [BLADE.md](BLADE.md)) moves the AC once, at once.
- **The magnet:** an enemy within 50 m (a light swing) to 70 m (a hard one) on the ground, 70 to 90 m in the air, is reached by every
  swing. The AC goes all the way, follows an enemy that moves, holds up its own strafe, and stops where the sword reaches: 5.5 m from
  the hull. One that is faster than we are gets away, and is not hit.
- **The swing lands as you arrive**, once, with its strength, wherever the blade is by then. If the blade's own sweep hit that enemy
  in the same swing already, arriving adds nothing. One swing never takes more than one full hit from an enemy.
- **Further off, or with nobody there:** a plain push. On the ground 4 to 8 m, level; in the air 14 to 30 m, also up or down at the
  enemy; straight ahead half as far.
- **At whom: the reticle says**, with a lock or without: the enemy it is on, or the nearest to it within 35°. Of two within 3° of
  each other the nearer one. A lock wins only while the reticle is not clearly on somebody else (on another, and more than 4° off the
  locked one). An enemy the magnet reaches goes before one it does not. Chosen as the swing is counted, and kept.
- It starts fast and eases out. A swing that gets faster makes its own way bigger or quicker, also when its wind-up was counted and
  the cut comes half a second later.
- It never stacks. While the AC already goes as fast that way (a boost, the game's own dash), the swing adds nothing.
- Only the AC moves. The view is not turned.
- **A pull of the magnet costs 150 units of energy** (🧪 2026-12-26, `lunge` in `rubiconvr_sword.txt`), since swings themselves are free by the sword's new rules
  ([GAME-SWORD.md](GAME-SWORD.md)). With less than that left there is none. The plain pushes are free, and with `rules swing` the pull is too: there the swing has its
  price. A mere contact of the blade never pushes.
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
way the AC really went, frame by frame. 30 of the last 40 looks must agree, otherwise nothing is written and the log says
why. A look is ten frames together: in run66 single frames agreed only 14 to 28 times of 40, while the way over a second fitted; the
place seems to be one frame behind [guess]. Usually that is less than a second of walking. 60 wrong looks in a row take it back. Class, owner, range and flag are checked before every write.

### In the air or on the ground

The game counts the seconds since the AC stood on the ground: physics `+0x248`, from "something carries it" (`+0x82`) and "it touches the ground"
(`+0x271`) [static]. Over 0.05 s is the air. The game also says "carries" while nothing pulls the AC down, so steep rising or falling
counts as the air as well. In run66 it was right at the lift-offs and landings in the log, and hovering counted as the air [live].

### An ask that comes too late

The game's step looks for an ask at its beginning (`+0x84F8BF`), and clears the flag at its end (`+0x851050`, called from `+0x84FCB0`), right before it counts the step (`+0x8CC2BE`) [static]. An ask written in
between is lost without a trace, and the velocity of the last one goes on. Our thread looks once a millisecond or so, and that is often too late. It shows in the recordings: in run71 the AC goes on at one speed
for two to eight frames and then drops by a quarter, and one lunge began five frames after its swing; in run97 swing 9 it went 25.7 m in 0.12 s, at full speed all the way, and stopped dead. (That the
lost asks are why is worked out from the two, not measured. The log's `the game took N of M asks in time` measures it from now on.) So the lunge is harder and quicker than its rule. The owner flew it like that
and loves it, so it stays; the soft one cannot live with it, see below.

### When the game does not take it

The step may throw its sum away, our ask with it, and set the velocity itself: byte `+0x3DD` (probably an action's own animation [guess]), the
counter `+0x3E8`, byte `+0x470` [static]. In run66 two pushes on the ground, from standing, came short: 1.4 m of 4.3 (swing 14, half a second after a
landing) and 0 of 2.9 (swing 16), while those from walking and in the air were mostly followed [live]. Whether this is why is not known. The line at
the end of each push now counts such frames, and the magnet tries for 0.3 s before it gives up.

## The soft lunge

While the comfort setting `steady` is on ([COMFORT.md](COMFORT.md#the-swords-lunge); `lunge soft|hard|auto` there), `src/push/SoftLunge.h` takes the place of the shape above. All else is the same: at whom, from how
far, when the swing lands, what ends it.

- **The curve goes by the room, not by the clock:** speed up evenly, go on, brake evenly (`v = sqrt(2 a r)`), and the last 3 m run out like a spring's. It is worked out anew each frame from where the AC is and from
  what the push really did in the last one (the game's velocity less the AC's own. In 660 of 664 probe lines of runs 66 to 70 that is what was added, within 1 m/s, and within 0.1 in the eleven with a push in them [live]). So a missed frame, a lost ask, an attack
  of the game's that holds the AC or an enemy that runs makes no jump. Two frames or more that our thread does not see still do: the game then drops the push.
- **How soft:** the least change of speed that still lands the blow 0.03 s after the hard one's rule would. Never more than 1600 m/s² (2.7 m/s of the pilot's in a frame at 72 a second), braking a quarter more. Short, strong
  lunges reach that limit and take up to 0.09 s longer than the rule.
- **A fall or a strafe is held up at the same pace,** and given back at the same pace.
- **An enemy that moves:** its own speed is measured and added. One that runs at 80 m/s is met; the hard lunge stays 2.4 m short of its stop and misses by 0.4 m (both in the self-test).
- **It reckons again** when the AC's own speed or the enemy's is 15 m/s off, or the world has changed its speed. In slow motion all limits are those of the pilot's eyes.
- **At the end** what is left of the push goes at the same pace (`LetGo`), in 0.05 to 0.15 s. At a wall, in a menu, or when the game moves the AC itself, it ends at once.
- **Each ask has to be in time** (above). So while a soft one runs, the thread looks for the game's step without a pause from 4 ms before it is due until it is there. That keeps one core of the processor busy for about a third
  of the lunge's half second [reckoned, not measured].
- Only `way velocity`. A plain push, with nobody in reach, is softened the same way.

## The words

`rubiconvr_sword_push.txt` next to the game's exe, read again every 250 ms. An empty file is on; no file is off.

| Word | Default | |
|---|---|---|
| `on` / `off` | on | |
| `way velocity\|carry\|boost` | velocity | see above |
| `ground <light> <hard>` | 4 8 | metres; one number for both |
| `air <light> <hard>` | 14 30 | metres |
| `ground_time`, `air_time` | 0.15 0.25, 0.25 0.40 | seconds, light and hard |
| `magnet on\|off` | on | off: only the plain pushes |
| `magnet_ground`, `magnet_air` | 50 70, 70 90 | metres to the hull, light and hard |
| `magnet_speed` | 120 220 | m/s at the start of the way, light and hard |
| `meet on\|off` | on | the swing lands on arrival; off: only the blade's own sweep hits |
| `weapons` | off | once: every weapon of the game with its type and name, into the log |
| `reach <m>` | 90 | an enemy further off is not pushed at |
| `stop_short <m>` | 5.5 | from the AC's middle to the enemy's hull |
| `min_speed`, `full_speed` | 40, 130 | the sword's tip in m/s: the least push and the most |
| `cooldown <s>` | 0.35 | from one push to the next |
| `cone <degrees>` | 35 | from the reticle to an enemy's hull: further off it is not meant |
| `free <0..1>` | 0.5 | this much of the distance with nobody there; 0: none |
| `most <m/s>` | 220 | a push is never faster, it takes longer |
| `quick_room <m>` | 40 | `way boost` only with this much room |
| `sim` | off | says what it would do, moves nothing |
| `probe` | off | once a second, and at each lift-off and landing: place, velocity, ground |
| `log on\|off` | on | a line at the start and the end of each push |

**The numbers.** All are first values, modest on purpose. The AC walks at 5 to 14 m/s, cruises at 29 to 33 and boosts at up to 155 [live]. The hard ground push peaks at 64 m/s:
a step you feel, not a boost. The hard air push peaks at 150 m/s over two thirds of a quick boost's way. A counted swing has 45 m/s at the tip,
and the AC's arm reaches about 160, so 130 is a hard swing. If it feels weak, raise `air` and `ground` first.

**The magnet's ranges.** The first idea was 35 m on the ground and 60 in the air. In run66 the swings were made at an enemy 46, 48, 59,
66 and 70 m off [live]: with those numbers four of these five would still have cut the air. In the self-test the longest way takes
0.98 s; most are half of that.

## The log

`push: the velocity is the AC's: a swing may push`, then for each swing one line at its start (whom, how far, how many degrees beside the
reticle, `PULLED to it` when the magnet has it), one at the end (how far the AC went, why it ended), and one for the hit: which swing, which
enemy, `by the sweep` or `ON ARRIVAL, after X m in Y s`, or `NO hit` and why. A swing without a push says why. In run66 the first
swing of each attack was lost without a word: looking for enemies held the thread for 50 to 90 ms. That look has its own thread now.

## In the code

`src/push/PushMath.h` (which swing, at whom, the push, the proof; pure), `SoftLunge.h` (the soft one's curve; pure), `PushConfig.h` (words), `PushPad.h` (`way boost`), `SwordPush.cpp` (the thread), `src/bridge/MoveObjects.h` (the
game's two modules, the ask). Self-tests: `sword_push_selftest`, with a fake game that plays the four steps above, and `soft_lunge_selftest`, which flies the lunges of run97 with both. The two class tables have signatures in
`bridge/Addresses.h`. For other parts: `Mover::Read` gives the AC's own velocity, the travelled one and the time off the ground.

While the sword is out the thread looks for the game's next frame about every millisecond, one small read. Otherwise it sleeps.

## To test in the headset

`rubiconvr_vrik.txt` with `arms on`, empty `rubiconvr_sword.txt` and `rubiconvr_sword_push.txt`, a pulse blade on the left arm, the AC test. Walk for a
few seconds first: the log must say `the velocity is the AC's`.

1. **Stand still** on the ground, 40 m from the enemy, reticle on it. Draw, swing once. The AC must go all the way, and the enemy must be hit as you
   arrive. This is the open one: read `the AC went X m` and `the game set the velocity itself in N` in that swing's line.
2. The same while walking, and in the air from 60 m.
3. Draw your arm back slowly, wait a moment, then cut. One swing, and the cut must land.
4. Lock one enemy, put the reticle on another, swing. It must go to the one at the reticle.
5. No lock, reticle a little beside an enemy. It must go to that one.
6. Swing at an enemy 100 m off, and with nobody there. A short push, no hit.
7. Swing beside a wall at an enemy behind it. The AC stops, nothing is hit.
8. Open the menu on the way, and put the sword away on the way. The AC must not go on, and nothing lands.
9. Stand right in front of an enemy and cut through it. One hit, `by the sweep`, not two.
10. Once, for the kinds of melee weapons: write `weapons` into `rubiconvr_sword_push.txt` and send the log.

## Not known

- Why a push from standing on the ground came short twice in run66 (above), and whether the ask takes in an assault boost.
- Which of the AC's actions uses `+0x6C0` itself. While it runs, the push ends with a line in the log. If ours is there when it starts, it may skip one height it stores [guess].
- The energy a quick boost costs.
- Whether a way of up to 220 m/s is comfortable. The view does not turn, but it is fast. `steady on` makes it softer, `magnet_speed 80 140` slower.
- How long the game leaves between counting a step and looking for the next ask. If it is next to nothing, soft asks get lost too: the lunge is then a little late, and no harder.
