# The first mission in the headset

One page. The first three parts are for you in the headset, the rest is for whoever watches the log. What decides the view is the director
([DIRECTOR.md](DIRECTOR.md)). **First with `watch` in `rubiconvr_director.txt`**: it only writes down what it would do, and the view changes by the
old rules. `on` comes after a run whose log was right from start to end; what you should see below is written for `on`.

**In short: when you have control you are in the cockpit, in stereo. When the game shows you something, it is on the big
screen. When you have control again, the cockpit is back at once, without a step.**

## Before the mission: one minute in the AC test

1. Start the AC test. **The cockpit must be there within a second, before you touch a stick.**
2. Press Menu, wait five seconds, go on. The picture stands still, then goes on where it was.
3. Leave the AC test. The garage is on the big screen.

If 1 fails, do not start the mission yet: see "If something is wrong".

## The mission, step by step

| | What happens | What you should see | Say it if |
|---|---|---|---|
| 1 | Opening movie | Flat, on the big screen, steady | it is stuck to your face, or black |
| 2 | Loading | The big screen | you see your own AC's inside, or a frozen cockpit |
| 3 | Your AC arrives (a scene) | The big screen, the game's own camera | the scene moves with your head, or you are in the AC while it is thrown about |
| 4 | **You have control** | **The cockpit, at once. Do not move at first: count "one"** | it needs a step, or more than one second |
| 5 | First messages on how to play | Readable, in front of you. If the game stops for one, the picture stands still behind it, like in a pause | you cannot read or close one |
| 6 | First enemies | Arms, aim, sword, reloads, holsters as in the AC test | an arm or a weapon is not where it should be |
| 7 | Radio while you fly | Nothing changes | the view jumps |
| 8 | Pause once in the fight | As in the AC test | a weapon is gone afterwards |
| 9 | **Let yourself be shot down once** | The head stays on the wreck a moment, arms gone, then the big screen | the arms go on moving, or the view is thrown about |
| 10 | **Start again from the checkpoint** | **The cockpit, at once, without a step.** Weapons in hand | as 4 |
| 11 | The big enemy comes (a scene) | The big screen, then the cockpit | as 3 and 4 |
| 12 | Its end (a scene) | The big screen | as 3 |
| 13 | Mission complete, results, garage | The big screen, and it stays | the cockpit flashes up |

Skip one scene with Menu too: the cockpit must be back just the same.
If you feel sick, close your eyes and say "stop". Then say what you saw last.

## What to watch in the log (`rubiconvr.log`)

Look for `director:`. One line for each change, so the mission is a list to read from top to bottom:
`LOADING -> SCENE -> PLAY -> MENU -> PLAY -> DEAD -> LOADING -> PLAY -> SCENE -> PLAY -> SCENE -> MOVIE -> LOADING -> BRIEFING`, more or less.

| When | Good | Bad, and what to do |
|---|---|---|
| The AC test starts | `LOADING -> PLAY ... (the chase camera is drawn)` | `... (the AC moved and the camera is near (the old rule))`: its camera is not recognised. Read "m, deg off" in the lines, set `same` above it |
| In play, every 30 s | `at most 0.4 m and 1.2 deg off ... (its word counts)` | near 1.5 m or 8 deg: `same 3 15` |
| A scene | `PLAY -> SCENE`, and a line `the game says: scene yes` close to it | `scene yes` in PLAY and no change: the scene uses the chase camera. Note the time |
| | | no `scene yes` at all in a scene: that sign is wrong there, and you stay in the head. Note the time |
| A movie | `-> MOVIE`, `movie yes` | `MENU` while a movie plays: its word is missing. Note the time |
| A pause, a message that stops the game | `PLAY -> MENU`, then `MENU -> PLAY` at once when it goes on | anything else in between |
| In play, any time | nothing but the 30 s line, with `ours over it` | **`PLAY -> SCENE` without a scene: the fault of run 68.** Keep the log, leave it on `watch` |
| Shot down | `PLAY -> DEAD (the AC is down)`, `AP 0` | no DEAD: AP is not read as we think. The load still lets go |
| After it | `LOADING -> PLAY` within a second of the player's "now" | seconds between them: the line says what was missing |
| Any time | | the same two states to and fro: `chase off`, and keep the log |

Write down the clock time of: control the first time, the big enemy's scene, shot down, control again, the end.

## If something is wrong

Every file is read again while the game runs. No restart. The files lie beside the game's exe. "Away" means renamed, for example to `.off`.

| What is wrong | Do this | What it does |
|---|---|---|
| The view changes at the wrong moments | `watch` in `rubiconvr_director.txt` | the director only writes; everything as before |
| Still in the head camera in a scene, and it makes you sick | `rubiconvr_cam_head.txt` and `rubiconvr_native.txt` away | the game's own camera, flat on the big screen; arms and aim off too |
| Arms wrong | `rubiconvr_vrik.txt` away | the game's own arms |
| Aim wrong | `rubiconvr_aim.txt` away | the game's own aim |
| The AC turns by itself | `rubiconvr_body_lock.txt` away | you turn with the stick |
| The boost climbs or dives by itself | `rubiconvr_boost_steer.txt` away | level boost |
| The sword throws you about | `rubiconvr_sword_push.txt` away | no push |
| The sword itself | `rubiconvr_sword.txt` away | the game's own attack |
| Weapons vanish or will not come back | `rubiconvr_holsters.txt` away | both weapons in hand |
| A weapon does not reload | `rubiconvr_reload.txt` away | the game's own reload |
| Double pictures, wrong depth | `rubiconvr_native.txt` away | a flat picture on the big screen |
| The HUD | `rubiconvr_vr_ui.txt` away | the HUD inside the picture |

**What is known to be open:** no mission was ever recorded, so whether scenes, movies and a death look to the mod as we think is what this run
finds out. The director itself only reads the game.
