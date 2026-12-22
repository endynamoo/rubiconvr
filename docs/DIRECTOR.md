# The director: which situation the game is in, and who has the view

One place says what the game is doing right now, and hands the view over and back: native stereo in play, the theater
screen for a scene or a movie, and native stereo again the moment it is over. Off without its file,
`rubiconvr_director.txt` beside the game's exe, read live. **Not tried in the headset yet.**

Marks: [live] seen in a run's log, [static] read in the exe on disk (1.9.0.0), [guess] neither.
How to test it: [MISSION-TEST.md](MISSION-TEST.md).

## 1. The table

| | The view | Arms, aim, reloads, sword, turning | Holsters |
|---|---|---|---|
| **Play** | native stereo, your head in the AC | on | on |
| **Menu** (the pause menu) | the last picture stays, in stereo | wait | wait |
| **Dead** | your head stays on the wreck for 1.5 s, then the theater screen | let go at once | let go |
| **Scene** | the theater screen, the game's own camera | let go | weapons stay stowed |
| **Movie** (or any full screen of the game's) | the theater screen | let go | weapons stay stowed |
| **Loading** | the theater screen | let go | weapons stay stowed |
| **Briefing** (the garage) | the theater screen | let go | let go |
| **Leaving** (the game closes) | nothing of ours | let go | let go |

It is the same table as `kTable` in `src/director/Director.h`, and nothing else decides. The HUD's own panel goes with the
stereo picture. The columns arms to turning are one question in the code (`camwrite::AcEyesOn()`), so each of those parts
follows without a change of its own; the self-test keeps those columns alike. The head and its camera are
`camwrite::HeadAtEyes()`.

"Let go" means: nothing written any more, what was held is forgotten, the game's own values are back. "Wait" means: nothing
new, and everything goes on where it was.

## 2. Handing the view back

**The sign is the game's chase camera.** In play the game draws through the camera that hangs behind the AC (ChrCam); a
scene, a finisher or a menu screen draws through another one. The mod reads the camera the game just wrote, before our own is put
over it, and compares it with ChrCam's in the same moment. The same within 1.5 m and 8 degrees (plus twice what the chase
camera itself moved in that frame): play.

- It must hold for **150 ms**. Then the view is yours. You need not move: the old rule, 3 m walked and a second more, is
  gone. Then the stereo picture needs three new pairs, so that none from before the scene is shown.
- The AC must also stand in its place (while a sortie loads it is at exactly 0, 0, 0 [live, runs 61 to 65]), the lens or
  camera must not be the garage's, and the camera must be within 100 m of the AC.
- The chase camera's word counts from its first 200 ms of being right. Before that, or with `chase off`, the old rule decides.

In the self-test, from every state, with every sign missing in turn, the view is back 155 ms after play is. In 12,000 returns in random order
with signs up to 0.4 s late and odd ones in between, the slowest took 565 ms.

## 3. The signs

| Sign | Where it is read | Known |
|---|---|---|
| The chase camera is the one drawn | the game's camera value before our write, against ChrCam's | in the AC test [live]; in a mission [guess] |
| A scene plays | the scene manager, `[[+0x4E17A80] + 8] + 0x150`, bit 0: the game asks it in 62 places | [static], never seen live |
| The main movie plays (a cutscene's, the title's, a help page's) | the movies, `[[+0x4F2ECF8] + 0xF0] + 0x168`: the game's own "is it busy", from the request to the end | [static], never seen live |
| The AC is down | its AP at 0 or its dying flag, on two looks, after it was seen alive | a full AP [live]; what a death looks like [guess] |
| No scene is drawn | the game's frames have no 3D picture in them, or its camera is not written for 0.3 s | a pause [live] |
| It was you who stopped it | the Menu button went down within 1.5 s | our own controllers only |
| The garage | its lens, or ChrCam's mode 7 | [live] |
| A load | no AC of the player's, or it is not in its place yet | [live] |
| The game closes | `common/Exiting.h` | [live] |

No hook in the game or in the movie player that ships with it.

**No sign is believed for ever.**
- While the chase camera is drawn in play, the game's word for a scene or a movie waits. It counts once that camera has been gone for
  60 ms: so a "scene" that leaves the camera and the AC alone takes nothing from you.
- If the word stays on after the scene although the chase camera is back, it is overruled after 1 s; after three times it has no vote any more.
- If the chase camera's word flaps (three "scenes" under 2 s within 20 s), it has no vote for the rest of the sortie, and the old rule decides.
- If the game gives no frames, nothing changes. If the director itself stops for a second, everything is let go.

## 4. When in doubt

| Word | ms | Why |
|---|---|---|
| `cut` | 60 | Play's signs gone this long: the view goes. Four frames at 60 a second; one odd look must not throw you out |
| `back` | 150 | Play's signs there this long: the view is yours. Long enough for a camera flying past, too short to wait for |
| `old` | 1000 | The same without the chase camera's word, after 3 m walked |
| `quiet` | 300 | No camera written for this long: the game shows something else |
| `pause` | 500 | Everything stopped and nobody pressed Menu: this long it is held like a pause, then it goes on the theater screen |
| `wreck` | 1500 | Your head stays on the wreck. Everything else let go at once |
| `doubt` | 1000 | A word against what is drawn: overruled |

Going to the theater screen too early costs a blink; staying in the AC's head while the game swings the camera makes you
sick. So letting go is quicker than taking back.

## 5. The file

Empty, or `on`: it decides. Other words, one a line:

- `watch`: it only writes down what it would do. Nothing changes.
- `off`: as without the file.
- the times above, in milliseconds: `wreck 0`, `pause 2000`.
- `chase off`: the chase camera has no vote. `same 1.5 8`: how near is "the same", in metres and degrees.
- `log off`: without the line every 30 s in play.

Without the file every part decides by itself, as before.

## 6. The log

One line for each change, for example:

    director: PLAY -> SCENE after 312.4 s (the game says it plays a scene) | on: nothing; held: holsters | AC at (...), AP 7200 of 9000;
        chase camera no (14.20 m, 71.0 deg off), mode 0, lens 0.7854; scene yes (0x1), movie no; the camera written 2 ms ago, a frame 9 ms ago

and besides:

- `director: the game says: scene yes (0x1), movie no; PLAY, chase camera yes`: the game's own word changed. This is how the two
  [static] signs above are proven or thrown out.
- `director: in play: the camera the game wrote was at most 0.42 m and 1.3 deg off its chase camera (its word counts); AP 7200`,
  every 30 s. Numbers near 1.5 or 8: make `same` larger.
- `director: ... lost its vote ...`: a sign was wrong.

## 7. What it replaces, and what stays

Replaced as judges while it is on, and used as signs: 3 m walked, the camera within 100 m, the wait of 1 s and 0.5 s, the garage's lens
(`DecideAcGate` in `CamWrite.cpp`).

Kept, as nets below it: the HUD panel's own watch for a scene, the check for frames without a picture, the pause of our
second picture while the game loads, the rule for how long an old pair may stay, the closing of the game, and the
expiry of every value we hand the game (150 to 400 ms).

## 8. Not known, not done

- Whether a scene ever uses the chase camera itself. If the scene word is right it still does not count then, and you stay in the AC's head. The log would
  show `scene yes` in PLAY for as long as the scene lasts.
- Whether the game keeps drawing the world under a movie. If it does through the chase camera, you would see the movie over play. The log would show `movie yes` in PLAY.
- Riding on something, a catapult, a scripted flight: whichever camera the game draws decides. The log says which.
- The keyboard's or another pad's pause is not seen as yours: after 0.8 s it goes on the theater screen, and comes back when you go on.
- A loading sign of the game's own was not needed and not looked for further.
- Scenes in stereo. They have cameras and depth of field made for a flat screen; the theater screen first.
