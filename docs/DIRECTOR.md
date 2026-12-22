# The director: which situation the game is in, and who has the view

One place says what the game is doing right now, and hands the view over and back: native stereo in play, the theater
screen for a scene or a movie, and native stereo again the moment it is over. Off without its file,
`rubiconvr_director.txt` beside the game's exe, read live. **Use it with `watch` in it only**: it writes down what it would do and
changes nothing. It stays so until the log of one whole run is right from start to end (run 68's was not, see section 9).

Marks: [live] seen in a run's log, [static] read in the exe on disk (1.9.0.0), [guess] neither.
How to test it: [MISSION-TEST.md](MISSION-TEST.md).

## 1. The table

| | The view | Arms, aim, reloads, sword, turning | Holsters |
|---|---|---|---|
| **Play** | native stereo, your head in the AC | on | on |
| **Menu** (the pause menu, or anything else that stops the game's world) | the last picture stays, in stereo | wait | wait |
| **Dead** | your head stays on the wreck for 1.5 s, then the theater screen | let go at once | let go |
| **Scene** | the theater screen, the game's own camera | let go | weapons stay stowed |
| **Movie** | the theater screen | let go | weapons stay stowed |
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
scene draws through another one. The same within 1.5 m and 8 degrees (plus twice what the chase camera itself moved in that
frame): play.

**Where it is read matters, because the game copies our camera on.** It has four camera slots, and hands them on within 0.1 ms [live, runs 53 and 68]:

| Slot | What the game writes into it |
|---|---|
| 3 | the chase camera, once a frame, while its world runs. In a pause: nothing |
| 2 | a scene's own camera, only while there is one |
| 1 | a copy of slot 3; in a scene, of slot 2 |
| 0 | a copy of slot 1: this one is drawn |

Ours is written over each of them a microsecond later. So from the moment the head camera is ours, what the game writes into slot 1 is a copy
of *ours*, and it is never "the chase camera" again. The rule (`src/director/CameraWord.h`):

- Slot 2 written since slot 1 last was: a scene's camera is drawn, and slot 2 holds the game's own value. That one is compared.
- Otherwise slot 1 is compared with ChrCam, with the game's value in slot 3, and with ours in slot 3. Any of them: the chase camera.
- Slot 3 not written for 150 ms: the game's world stands still. This can only be seen while the head camera is ours.

Then:

- It must hold for **150 ms**. Then the view is yours. You need not move: the old rule, 3 m walked and a second more, is
  gone. Then the stereo picture needs three new pairs, so that none from before the scene is shown.
- The AC must also stand in its place (while a sortie loads it is at exactly 0, 0, 0 [live, runs 61 to 65]), the lens or
  camera must not be the garage's, and the camera must be within 100 m of the AC.
- The chase camera's word counts from its first 200 ms of being right. Before that, or with `chase off`, the old rule decides.
- **The game's own words are the judges.** Another camera alone is no scene while the game says there is none: a wrong SCENE in play is
  worse than a late one. Only if the scene word cannot be read does the camera decide alone.
- If the game says the scene is over and the chase camera is still not recognised, the view is yours after 1 s.

In the self-tests: from every state, with every sign missing in turn, the view is back 155 ms after play is; in 12,000 returns in random order with
signs up to 0.4 s late and odd ones in between, the slowest took 565 ms. With run 68's signs played again it is back 142 ms after the intro, and nothing but its
four pauses interrupts play.

## 3. The signs

| Sign | Where it is read | Known |
|---|---|---|
| The chase camera is the one drawn | section 2 | the slots in the AC test [live]; the rule itself only against the logs of runs 53 and 68; in a mission [guess] |
| A scene plays | the scene manager, `[[+0x4E17A80] + 8] + 0x150`, bit 0: the game asks it in 62 places | [live] in the AC test's intro (run 68: 0x8041, off as control came); in a mission [guess] |
| The main movie plays (a cutscene's, the title's, a help page's) | the movies, `[[+0x4F2ECF8] + 0xF0] + 0x168`: the game's own "is it busy", from the request to the end | [live] in the same intro; in a mission [guess] |
| The AC is down | its AP at 0 or its dying flag, on two looks, after it was seen alive | a full AP [live]; what a death looks like [guess] |
| The game's world stands still | slot 3 is not written for 150 ms, or its frames have no 3D picture in them | four pauses in run 68, one in run 53 [live] |
| It was you who stopped it | the Menu button went down within 1.5 s | our own controllers only; it changes the log's text, not the state |
| The garage | its lens, or ChrCam's mode 7 | [live] |
| A load | no AC of the player's, or it is not in its place yet | [live] |
| The game closes | `common/Exiting.h` | [live] |

No hook in the game or in the movie player that ships with it.

**No sign is believed for ever.**
- While the chase camera is drawn in play, the game's word for a scene or a movie waits. It counts once that camera has been gone for
  60 ms: so a "scene" that leaves the camera and the AC alone takes nothing from you.
- If the word stays on after the scene although the chase camera is back, it is overruled after 2 s. If it is still on 10 s later that is a
  strike; after three it has no vote for the rest of the sortie.
- If the chase camera's word flaps (three "scenes" under 2 s within 20 s), it has no vote for the rest of the sortie, and the old rule decides.
- If the game gives no frames, nothing changes. If the director itself stops for a second, everything is let go.

## 4. When in doubt

| Word | ms | Why |
|---|---|---|
| `cut` | 60 | Play's signs gone this long: the view goes. Four frames at 60 a second; one odd look must not throw you out |
| `back` | 150 | Play's signs there this long: the view is yours. Long enough for a camera flying past, too short to wait for |
| `old` | 1000 | The same without the chase camera's word: the game says there is no scene, or 3 m walked |
| `away` | 500 | The camera over 100 m from the AC in play, and the game says no scene: this long, then the view goes |
| `quiet` | 150 | The chase camera not written for this long: the game stands still, the picture is held |
| `wreck` | 1500 | Your head stays on the wreck. Everything else let go at once |
| `doubt` | 2000 | A word against what is drawn: overruled |

A stop is held for as long as it lasts, whatever stopped it: nothing is thrown away and play goes on at once. Only a word of the
game's, a load or an end takes the view from there.

Once the game says "scene", letting go is quick (60 ms); staying in the AC's head while the game swings the camera makes you sick.
Without that word nothing in play takes the view, except a camera more than 100 m away.

## 5. The file

Empty, or `on`: it decides. Other words, one a line:

- `watch`: it only writes down what it would do. Nothing changes.
- `off`: as without the file.
- the times above, in milliseconds: `wreck 0`, `doubt 3000`.
- `chase off`: the chase camera has no vote. `same 1.5 8`: how near is "the same", in metres and degrees.
- `log off`: without the line every 30 s in play.

Without the file every part decides by itself, as before.

## 6. The log

One line for each change, for example:

    director: PLAY -> SCENE after 312.4 s (the game says it plays a scene) | on: nothing; held: holsters | AC at (...), AP 7200 of 9000;
        chase camera no (a scene's camera, 14.20 m, 71.0 deg off), mode 0, lens 0.7854; scene yes (0x1), movie no;
        the chase camera not written for 2 ms, a frame 9 ms ago

and besides:

- `director: the game says: scene yes (0x1), movie no; PLAY, chase camera yes`: the game's own word changed.
- `director: in play: the camera the game drew was at most 0.42 m and 1.3 deg off its chase camera (its word counts; now: yes, the
  chase camera, ours over it); AP 7200`, every 30 s. Numbers near 1.5 or 8: make `same` larger. `ours over it` is right while the head
  camera is ours.
- `director: ... is overruled ...`: a word stayed on against what was drawn.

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
- Whether every scene in a mission uses slot 2, and whether nothing in play does. Only the AC test's intro was looked at. The scene word decides in both cases;
  slot 2 only says how soon the view comes back.
- Riding on something, a catapult, a finisher with a camera of its own: without the scene word you stay in the AC's head. The log's
  30 s line says how far off that camera was.
- A scene that ends straight into a page that stops the world: PLAY and not MENU, because the stop cannot be seen before our camera is in the
  game's slots. The view does not go to and fro.
- A movie without the movie word would be held like a pause, on the last picture. In run 68 the word was there from start to end.
- A loading sign of the game's own was not needed and not looked for further.
- Scenes in stereo. They have cameras and depth of field made for a flat screen; the theater screen first.

## 9. What run 68 showed

The first run with `watch`, 2026-12-22, in the AC test.

- Right: `LOADING -> SCENE -> MOVIE -> SCENE -> PLAY` in the intro. Both words went on with it and off again as control came.
- Wrong: SCENE 1.4 s into play, and never back. The camera compared was slot 1's, from then on a copy of ours: 26 to 27 m and up to 55 degrees off
  the chase camera, with our own lens.
- Wrong: a pause called "nobody pressed Menu" though Menu was pressed. The state was already SCENE, where that question is not asked. The frames
  without a 3D picture alone flicker, too: slot 3's silence does not.

Run 69, with the same code, showed the same: the intro right, SCENE as soon as the head camera was ours, four stops of which none was MENU.

The new rule over run 53's recorded camera writes (12 s of play and one pause): the chase camera in 1,426 of 1,427 looks, where the old comparison
said no 1,410 times, and the one stop of 4.7 s found.

`tests/director_replay_selftest.cpp` plays those signs again in a world whose slots copy our camera on as the game's do. It fails with the code
run 68 ran.
