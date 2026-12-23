# The button pictures in the game

The owner, 2026-12-22: "We need to change the button icons to the icons of the OpenXR input". Wherever the game shows a button of an Xbox pad, you
should see the button of your VR controller that does it. [BUTTONS.md](BUTTONS.md) says which one that is and draws it; this page is about getting it
into the game's picture.

**State: off for everybody.** Without `rubiconvr_icons.txt` next to the game nothing of it runs. The table of places (`src/ui/IconTable.h`) is still empty: it
needs one run of the probe, below. Nothing here has been seen in the game yet.

## Where the pictures probably are

What is known, and from where:

- The game's UI is Scaleform (the name stands in the exe, [RE-NOTES.md](RE-NOTES.md)). It draws into a target of its own, which the VR UI already finds ([VR-UI.md](VR-UI.md)).
- Each of its draws is one instance and binds two descriptor tables and two constant buffers of its own (counted in the probe log of our run 6).
- Elden Ring, made with the same studio's engine, keeps its button pictures in sheets: big textures with many small pictures, and a list of rectangles beside
  them. That is public from pages of mods that change them ([1](https://www.nexusmods.com/eldenring/mods/3323), [2](https://www.nexusmods.com/eldenring/mods/75),
  [3](https://www.nexusmods.com/eldenring/mods/2070)); another page names BC7 without mips as the format of UI textures ([4](https://nexusmods.com/eldenring/mods/2743)). We read the
  pages, not the mods.

So the likely answer is a BC7 sheet, and a button in a line of text is a quad of the same sheet. That is a guess until the probe has run. It could also be: letters of a font, a
sheet that Scaleform packs anew while the game runs, or shapes without a texture. The probe shows which.

## How it is replaced

`src/ui/IconSwap.cpp`. The bytes in the graphics card's memory are changed, not the game's draws:

1. A texture is recognised by its size and format as the game makes it, and held.
2. Once the game has written it and left it alone for 8 frames, the places in the table are read back. A place counts only when the number of its bytes (FNV-1a, 64 bits) is
   the one in the table. A changed file, another language's sheet or a texture mod is left alone.
3. A thread of ours draws our pictures and packs them in the texture's own format (`src/ui/BlockCode.h`: BC7, BC3, BC1, or plain).
4. At the next Present they are copied over the places. From then on every draw shows them: flat menus, the curved HUD, both eyes.

B and X trade places in play ([BUTTONS.md](BUTTONS.md)). When play begins or ends, the few places whose picture differs are copied again.
"In play" is one function, `xrinput::ButtonsInPlay()`, asked by the buttons themselves and by their pictures: the two cannot disagree. Back is B in every menu,
the pause menu too. Other controllers in your hands: the same way. `off` copies the game's own bytes back.

When the game frees a texture we let go at the next Present; when it loads it again it starts at 1.

What it costs, measured by `icon_swap_selftest`: 0.1 microseconds a frame while nothing changes, 3 nanoseconds for a barrier of another texture. Without the file: one load.

**Not solved: both meanings on one screen.** A tutorial window may show play's X above a menu line with B. If both come from the same rectangle, one texture cannot be
right for both. Then the picture has to be chosen draw by draw: a second copy of the texture, and its descriptor put in at that draw. Since each draw binds its own tables, that should
be possible. The probe's files answer it: `quads.csv` lists each draw with its rectangle, its place on the screen, its order and its table.

## The switch

`rubiconvr_icons.txt` next to the game's exe. It must be there when the game starts; its words are read again each time it is saved.

| Word | What it does |
|---|---|
| `on` | our pictures stand in the game's textures |
| `off` | the game's own are put back |
| `menu`, `play` | one meaning always, whatever the game is doing |
| `probe` | writes to the log what the UI draws with (only read at the start) |
| `probe dump` | the same, and the textures and screens as files (only read at the start) |
| `folder <path>` | where they go; without it `rubiconvr_icons` next to the game |
| `atlas ...`, `place ...` | places of its own instead of the table's (only read at the start), so a new table needs no build |

It needs native stereo and the VR UI: their hooks tell of the textures and the draws. Both are on without a file since `src/common/ShippedSwitches.h`; `rubiconvr_native.txt.off` or
`rubiconvr_vr_ui.txt.off` next to the game switches them off.

## The probe run

One start of the game, about four minutes. Only on our own PC: the files are pictures of the game and never go into the repository.

1. Put this into `rubiconvr_icons.txt` next to the game's exe:

   ```
   probe dump
   folder D:\RubiconVR-recordings\icons
   ```
2. Start the game and open these, **each held still for 3 seconds**, the most important first:
   1. the **garage's main menu**: its bottom line names the buttons. The whole sheet comes home from this one screen, if there is a sheet;
   2. the settings page with the **controller's buttons**;
   3. a **training**: the first **message that tells you which button to press**, in play or in a window. If a window has a line below it to close it, that is the best screen of all:
      play's buttons and a menu's in one picture;
   4. the same training: **play** for a few seconds, then the **pause menu**.
3. Quit. Delete `rubiconvr_icons.txt` afterwards.

A screen is taken by itself when the UI's draws change and stand still for a moment, at most every 1.5 seconds; in play every 6. Each has its line in the log (`screen N`), so whoever
watches the log can say "got it". For one more at any moment, save the file. A frame may be missed as one is taken; that is the probe, not the pictures.

The log then has these lines:

```
icons: rubiconvr_icons.txt is next to the game: off, probe dump; 0 places in 0 textures are known: nothing is replaced before the probe has been run (docs/BUTTON-ICONS.md)
icons: probe: what the UI draws with goes to D:\RubiconVR-recordings\icons\<date>_<time>
icons: probe: the UI draws with texture 812: 2048x1024 BC7 (98), 1 mips, state 0xC0, 1 writes seen, bytes ...
icons: probe: screen 3: 41 UI draws with 5 textures, not in play
```

`no draw of the UI in the last 30 s` means native stereo or the VR UI is off.

## From the probe to the table

1. `python tools/icon_sheet.py look <the run's folder>`: each texture as a PNG with its shapes numbered, each screen as a PNG, and `quads.csv`.
2. Find the sheet with the buttons, and see in `quads.csv` which rectangles the button layout page and the tutorial window draw.
3. Write `labels.txt`: a line for each button, `LB #41` or `LB 640 128 48 48`.
4. `python tools/icon_sheet.py table <texture>.dds labels.txt` prints the lines. Try them in `rubiconvr_icons.txt` with `on`; when they are right they go into `src/ui/IconTable.h`.

The log then says `icons: a texture of 2048x1024 BC7: 24 of 24 places are the ones expected, 23 get a picture of ours (Touch)`. One gets none when there is nothing on the
controllers for it ([BUTTONS.md](BUTTONS.md)): the game's own picture stays.

## The tests

- `icon_find_selftest`: the words, the numbers, the blocks read back by the formats' own rules.
- `icon_hooks_selftest`: what the list hooks tell, on real command lists.
- `icon_swap_selftest`: a software Direct3D device with its debug layer. Textures brought up in three ways, replaced, put back, written again, freed at every stage; a draw that
  shows our picture; and the probe's files for a made-up menu, from whose bytes the test works out each draw's rectangle.
