# The launcher: design

`RubiconVR.exe` is the first thing a player opens. Its first page is **one big button with one plain sentence under it**:
*Install*, which becomes *Play* when it is done. Under it stand the few settings most players want; everything else stands quietly at the side.

What each setting does and where it is kept is in LAUNCHER-SETTINGS.md; installing, updating and removing is in INSTALL.md.

## Principles

1. **One look tells you whether you can play.** The big button always says the next thing to do, and the sentence says why.
2. **A problem stands beside the button that mends it.** Never only a text.
3. **One word on a button.** `launcher_shell_selftest` refuses a second one.
4. **Nothing is in the way.** No news, no hours, no sign-in, no pop-up at the start. The settings on Home are four, and the page fits the first window without scrolling.
5. **It says what it does.** Every step of a start goes to `launcher.log`. Nothing is sent, and nothing is fetched without a press.
6. **No window needed.** `--start` does the whole start without one; the test runs depend on it.

## The look: an instrument

Dark, thin-lined and calm, like the panel of a machine. Our own: no emblem, picture or type of the game.

**Amber is the only colour, and it means one of two things: "this is lit" or "do this next".** So there is at most one solid
amber button on a page, a problem is an amber cross, and nothing is red or green. What is fine is white and quiet.

The tokens are in `src/launcher/Look.h` and `Canvas2D.cpp`; no page uses a number of its own.

| Colour | | For |
|---|---|---|
| Night | `#0D0C0B` | the side bar, wells of sliders and text boxes |
| Ground | `#151412` | a page |
| Panel | `#1F1D1A` | cards, a row under the pointer, a question |
| Line | `#3B3732` | rules and frames; `#7C756C` where it can be pressed |
| Text | `#F1EDE7` | what is read first |
| Dim | `#A39C92` | what explains it |
| Faint | `#6E675F` | what is switched off |
| **Amber** | `#FF8A1F` | lit; next |

| Type | Face | Size / line | For |
|---|---|---|---|
| Hero | Bahnschrift semibold, spaced capitals | 26 / 34 | the big button |
| Title | Bahnschrift semibold | 26 / 34 | a page's name |
| Head | Bahnschrift semibold, spaced capitals | 12 / 18 | a group |
| Strong | Segoe UI semibold | 14 / 20 | a setting's name |
| Body | Segoe UI | 14 / 21 | sentences |
| Small | Segoe UI | 12.5 / 17 | hints |
| Button, Number | Bahnschrift, digits equally wide | 14 / 20 | words on buttons, values |
| Value | Bahnschrift semibold, digits equally wide | 18 / 24 | what is chosen, on a tile |
| Mono | Consolas | 12 / 16 | logs, reports |

All three faces come with Windows 10 and 11, so none is shipped. Without Bahnschrift, Segoe UI takes over.

**Space** goes in steps of 4: 8 between what belongs together, 16 between buttons, 28 above a heading, 40 at a page's sides.
**Lines** are 1 (rules, frames), 2 (what is chosen, where the keyboard is) and 3 (the lit page), always on whole pixels.
**Corners** are square. There are no shadows and no gradients.

**The eye** on Home is our icon's, drawn from code (`Art.h`, `tools/make_icon.py`): two circles, one for each of your eyes, and
what they share. It is shut before the mod is installed, opens while it is being installed, and lights amber when you can play.
The side bar's icons are thin lines from code too.

**The release's name** ("Grid 135 Cleanup") stands under the title on Home, with its stage and version: `kReleaseName` and
`kReleaseStage` in `Pages.cpp`.

## The pages

| Page | What is on it | Whose |
|---|---|---|
| Home | the big button, its sentence; Play mode, Controllers, Upscaling, Resolution and Scale; a lamp for each thing the start needs | shell (`HomePage.h`), stages from the installer, settings LAUNCHER-SETTINGS.md |
| Graphics, Headset, Comfort, Combat, Controls | the settings | LAUNCHER-SETTINGS.md |
| System | every check with its button; Repair, Uninstall | INSTALL.md |
| Update | this version, what is new, Update | INSTALL.md |
| Report | what happened in the last run, one file to send | the crash report |
| Help | logs, backups, about, licences, credits | shell (`Pages.cpp`) |

Until the mod is installed, the other pages' names are faint. They still open.

**The big button's stages** (`Stage` in `Page.h`):

| Stage | Button | Sentence, for example |
|---|---|---|
| Looking | Play, off | Looking for the game. |
| NoGame | Browse | Armored Core VI was not found. Choose the folder it is in. |
| NotInstalled | Install | Puts Rubicon Eyes on this PC. The game's own files are not changed. |
| Installing | Install, off, with a bar | Checking the files. |
| Ready | Play | Ready. Put your headset on and press Play. |
| UpdateThere | Play, and a small Update | Version 0.1.1 is out. |
| GameRunning | Play, off | The game is running. You can close this window. |
| Wrong | Repair or Recheck | A file of the mod is missing or damaged. |

**The settings on Home** are tiles: a name in small capitals over what is chosen, in a frame, as large as a thumb. Upscaling goes over the whole width, because it does the most; the
other three stand beside each other under it, one under the other in a narrow window. Under each is one line of what comes of it, never what it is called again. They are there at every
stage, so nothing jumps when the button changes; before the install only DLSS has to wait, for it needs the mod's folder.

**A drop-down** (`Kit::Drop`, `DropAt`) opens over the page: each entry has its word, a line on what you get, and the flask when it is not proven. An entry you cannot have is there
all the same, grey, with the reason. While the list is open every key and click is the list's: up and down, Home and End, Enter picks, Escape or a click beside it only shuts it. It opens
upwards near the window's edge, and scrolls if it does not fit.

**DLSS on its way** is shown on the control itself: its name with a line of amber along the foot, the megabytes under it, and Stop. What was chosen before stays on until the new one is there.
If it fails, one sentence says why and what is on, with Retry.

**Small print** (`Question::paper`) stands in a box of its own under a question, and scrolls: NVIDIA's terms.

## How it is built

- `Look.h`: the tokens. `Kit.h`: the drawing kit. `Page.h`: what a page is and what it may ask of the window. None has Windows code.
- A page is **one function**, `Show(Kit&)`, that lists what is on it from top to bottom. The kit runs it once for each event and
  once to draw, places the things, wraps the text, scrolls, and follows the pointer and the keyboard. A page has no
  coordinates, so nothing on it can overlap, at any size of window or text.
- `ShellFrame.h`: the side bar, the page, the line at the bottom, a question. `Shell.cpp`: the window and Windows' messages.
- `Canvas2D.cpp`: Direct2D and DirectWrite draw into a picture in memory; the window shows it with `SetDIBitsToDevice`. The processor draws, so
  the launcher takes nothing from the game's graphics card. (Not `BitBlt`: it is on the list of calls that scanners weigh.)
- `Start.h`, `Launcher.cpp`: the start and the command line.

**Keyboard:** Tab and the arrows go from thing to thing, left and right change a value, Enter and Space press, Page Up and Down
scroll, Escape leaves a question. **Scaling:** 100 % to 400 %, also when the window goes to another screen.

**Not there yet:** a screen reader sees only the window's title, because the kit draws everything itself.

## Looking at it without starting anything

    RubiconVR.exe --shot Home home.png                       a page at 100 %
    RubiconVR.exe --shot Home.NotInstalled new.png           Home at a stage
    RubiconVR.exe --shot Home.Getting dlss.png               Home with made-up values: Nvidia, Other, Fsr, Asking, Getting, Waiting, Failed, Terms, Dlss, Missing
    RubiconVR.exe --shot Home.Other+Upscaling list.png       the same once "Upscaling" was pressed: its list is open
    RubiconVR.exe --shot Controls.Frame frame.png            Controls for other controllers: Touch, Index, Frame, or Hybrid with Gamepad, Sticks, Keyboard
    RubiconVR.exe --shot Comfort.Strong c.png --tall         Comfort with a card lit: Light, Strong, or Mix (a choice of your own over a card)
    RubiconVR.exe --shot Home small.png --size 720x480       in a window of that size
    RubiconVR.exe --shot Graphics g.png --percent 150 --tall all of a long page, at 150 %
    RubiconVR.exe --shot all <folder>                        every page and stage at 100, 150 and 200 %

It shows example values, asks and changes nothing, and names every text that does not fit its place (exit code 1).
