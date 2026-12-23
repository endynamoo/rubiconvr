# Installing Rubicon Eyes

1. Download `RubiconVR-v<version>.zip` from [the releases page](https://github.com/endynamoo/rubiconvr/releases) and unpack all of it.
2. Open `RubiconVR.exe` and press **Install**. Windows may warn you first: [what that means](#windows-warns-you).
3. Connect your headset and press **Play**.

Which button does what in the game: [CONTROLS.md](../CONTROLS.md).

You need your own copy of the game on Steam, a PC VR headset and Windows 10 or 11 (64-bit).

- [What the buttons do](#what-the-buttons-do)
- [DLSS](#dlss)
- [Headsets and controllers](#headsets-and-controllers)
- [Windows warns you](#windows-warns-you)
- [By hand](#by-hand)
- [Taking it out again](#taking-it-out-again)
- [When it does not start](#when-it-does-not-start)

## What the buttons do

| Button | What happens |
|---|---|
| **Install** | Puts the mod into a folder of its own, `%LOCALAPPDATA%\Programs\RubiconVR`, and a shortcut "Rubicon Eyes" into the Start menu. It puts nothing into the game's folder and changes no file of the game; only while you play the mod keeps its log there. |
| **Play** | Backs up your saves, sets the game's graphics for VR (the resolution your headset wants, motion blur off and the like), starts the game offline and loads the mod into it. Your own graphics settings come back after you play. |
| **Browse** | Only there when the game was not found: choose the folder that has `armoredcore6.exe` in it. |
| **Update** | Shows what is new in a newer version, and gets it if you say yes. |
| **Repair** | Gets this same version again from GitHub and replaces only what is missing or damaged. |
| **Recheck** | Looks again, after you have mended something. |
| **Report** | On the Report page, for a crash, a freeze or a black headset. Packs the logs into a zip and opens its folder and the form. You send it yourself. |
| **Tell** | Beside it, for a run that did not crash. Does the same, with the form for that. |
| **Uninstall** | On the System page. [Takes it all out again](#taking-it-out-again). |

Opened `RubiconVR.exe` inside the zip, without unpacking? **Install** works then too: it asks first, says how much there is to load, and gets the other files
from GitHub.

Under the big button are the settings most people want: **Upscaling**, **Resolution**, **Scale** and **Controllers**. You need none of them to play. What each does is in
[LAUNCHER-SETTINGS.md](LAUNCHER-SETTINGS.md#the-players-settings).

The launcher finds the game through Steam, on whichever drive it is. Before you press Play, it shows what is ready and what is not, each problem with what
to do about it.

It goes to the internet only to fetch its own files from this project's releases on GitHub, and only when you press a button for it, pick DLSS, or tick the box that looks
for updates.

## DLSS

**Not out yet.** It is built, but NVIDIA's licence asks for their approval before anybody publishes it, and we wait for that. Until then the launcher says so when you pick it, and
what you had before stays on. When it is out, it comes for the version you have; you need not update for it.

🧪 An experiment, for NVIDIA RTX cards: we have no such card, and nobody has seen it run in this mod yet. On any other card it cannot be picked; FSR works on all of them.

**To turn it on**, open **Upscaling** on Home and pick **DLSS**. It is NVIDIA's own software with terms of its own, so it is not in our download. The launcher

1. looks whether there is a DLSS add-on for your version, and shows you NVIDIA's terms and the size, about 60 MB. Once: it remembers that you accepted them;
2. fetches `RubiconVR-v<version>-DLSS.zip` from the same release on GitHub your version is from, and compares it with that release's `SHA256SUMS.txt`;
3. looks whether exactly the right files are in it, and puts them beside `rubiconvr.asi`. If one of them cannot be put in, all is put back as it was. While the game runs, it waits;
4. turns DLSS on. It counts from the next start of the game.

If something goes wrong on the way, one sentence says what, and the upscaler you had before stays on. **Retry** tries again, **Stop** ends a download.

**To turn it off**, pick **Standard** or **FSR**. The files stay, so nothing is fetched a second time.

| File, in the mod's folder | What it is |
|---|---|
| `nvngx_dlss.dll` | NVIDIA's DLSS, unchanged |
| `rubiconvr_dlss.dll` | our small part that loads it |
| `DLSS-README.txt`, `licences\NVIDIA-DLSS-SDK.txt`, `licences\NVIDIA-DLSS-third-party.txt` | what it is, NVIDIA's licence, and the notices of others |
| `DLSS-FILES.txt` | the launcher's own list: the version and each file's checksum |

**Update** takes DLSS along to the new version; if there is none for it yet, it says so before you agree, and the old one goes. **Repair** mends its files too, and **Uninstall** takes them away.

**By hand:** unpack that zip into the folder that has `rubiconvr.asi` in it, with the game closed, and pick DLSS. Files that are there already are used as they are, and nothing is fetched.

## Headsets and controllers

Rubicon Eyes talks to your headset through OpenXR. Your headset's program has to be the PC's **active OpenXR runtime**; you set that once, in that
program's own settings.

| Runtime | State |
|---|---|
| Virtual Desktop (its own runtime, VDXR) | This is what we play on every day, with a Quest 3. |
| SteamVR, Meta Quest Link and others | Should work, but we have hardly tried them. Tell us how it went. |

| Controllers | State |
|---|---|
| Quest Touch controllers | Tested. |
| Valve Index | Set up, but nobody has tried them yet. |
| Steam Frame | Set up, but nobody has tried them yet. |
| Any other | May have only the triggers and the menu button. |

Which ones you hold, your headset's program tells the mod. If the launcher or the game shows you the wrong buttons, pick yours under **Controllers** on Home.

## Windows warns you

**"Windows protected your PC."** Our programs are not signed yet, so Windows does not know who made them. It says this about every new program from
somebody it does not know. It is not a finding that something is wrong, and it is not a proof that all is well either. So compare the checksum first:

1. Download `SHA256SUMS.txt` from the same release, into the same folder as the zip.
2. Open PowerShell in that folder (right-click an empty place in it, *Open in Terminal*) and paste:

   ```powershell
   (Get-FileHash .\RubiconVR-v*.zip).Hash -eq (Get-Content .\SHA256SUMS.txt).Split(' ')[0]
   ```

3. **`True`**: your download is the file we published. In Windows' message choose *More info*, then *Run anyway*.
   **`False`**: delete the zip and download it again. Do not run it.

The first line of `SHA256SUMS.txt` is this zip's. With more than one of our zips in the folder, look by eye: `Get-FileHash .\RubiconVR-v*.zip` shows each zip's checksum, and `SHA256SUMS.txt` has the right one.
Capital or small letters make no difference.

If there is no *Run anyway*, Windows' Smart App Control may be on; unsigned programs cannot run there. Please don't switch it off for us.

**Windows Defender or another scanner calls one of our files a virus.** That can happen, and to `rubiconvr.asi` more than to anything else: the launcher loads it
into another program, and some malware does the same. A name that ends in `!ml` is a guess by machine learning. The scanner can be wrong, and it can be
right about a file that is not ours. So:

1. Leave the file blocked. Don't switch the scanner off, and don't make an exception for us.
2. Compare the checksum as above. `False`: delete the zip, it is not what we published.
3. `True`: [tell us in an issue](https://github.com/endynamoo/rubiconvr/issues), with the scanner's name, the name it gave and the file. We look into it and
   report it to the scanner's maker. Until that is settled, it is your choice to wait. More in [TRUST.md](TRUST.md#windows-or-a-scanner-complains).

## By hand

For people who would rather not press Install.

**Which file goes where in the game's folder: none.** The launcher is what loads the mod into the game, from its own folder. Copying `rubiconvr.asi`
beside the game does nothing, and we have not tried it with another mod's loader.

1. Unpack the whole zip into a folder of its own that you can write to, for example `C:\Games\RubiconVR`. Keep the files together:

   | File | What it is for |
   |---|---|
   | `RubiconVR.exe` | The launcher |
   | `rubiconvr.asi` | The mod. It has to lie beside `RubiconVR.exe`. |
   | `rubiconvr_sounds.pak` | The recorded sounds. Without it those moments are silent. |
   | `amd_fidelityfx_dx12.dll` | AMD's upscaler, unchanged |
   | `FILES.txt` | Every file with its checksum |
   | `TRUST.md`, `LICENSE.txt`, `THIRD_PARTY_NOTICES.md`, `licences\` | What it does, and the licences |

2. Start Steam and sign in. Connect your headset, so that you see your PC in it.
3. Look before you start anything. In PowerShell, in that folder:

   ```powershell
   .\RubiconVR.exe --dry-run | Out-Host
   ```

   It says which game folder it found, which headset it sees, and what it would do. It starts nothing and changes nothing; only the launcher's log gets
   longer. The last line should be `Dry run: ready to start in VR.` Otherwise the last line says what is missing.
   `--check` in place of `--dry-run` lists every check with what to do about it, and changes nothing either.
4. Start the game with the mod, without the launcher's window:

   ```powershell
   .\RubiconVR.exe --start | Out-Host
   ```

**What that does,** and the Play button too:

- It refuses if Easy Anti-Cheat or the game is running already, or if Steam is not.
- It copies your saves (`%APPDATA%\ArmoredCore6`) to `%LOCALAPPDATA%\RubiconVR\save-backups`. The very first copy is kept for good, and the ten newest.
- It copies the game's graphics settings to `%LOCALAPPDATA%\RubiconVR\graphics-backups`, then sets them for VR. Yours come back after you play.
- It starts `armoredcore6.exe` itself instead of Steam's Play, so Easy Anti-Cheat never starts and the game stays offline. Steam's number for the game (1888160)
  is given to that one start only; no `steam_appid.txt` is written.
- It loads `rubiconvr.asi` before the game runs its first line. If that fails, it closes the game again.

**What to check:** the last line says `The game is running with Rubicon Eyes, offline.` Beside `armoredcore6.exe` there is now a `rubiconvr.log`. The mod
writes there while you play, always in files whose names begin with `rubiconvr`.

Two more switches: `--scale 90` sets the game's resolution to 90 % of your headset's (50 to 200, in steps of 10), and `--restore-graphics` puts back the
graphics settings you had before the very first start.

To play online again, use Steam's Play button as always: that starts the game with Easy Anti-Cheat and without the mod.

## Taking it out again

**With the launcher:** open the **System** page and press **Uninstall**. It asks first. It removes the mod, its shortcut and settings and the mod's own `rubiconvr*` files beside the game, and
puts the game's graphics settings back. Your save games are not touched. The backups of your saves stay, unless you say otherwise; logs and recordings go,
unless you tick to keep them. One step is yours, because a running program cannot delete itself: press **Close**, then delete the folder `RubiconVR` that is
shown to you.

**By hand,** with the game closed and in this order:

1. In the mod's folder: `.\RubiconVR.exe --restore-graphics | Out-Host`. Do this first: it needs the backup that step 4 deletes.
2. Beside `armoredcore6.exe`, delete everything whose name begins with `rubiconvr`. In Steam: right-click the game, *Manage*, *Browse local files*, then the
   folder `Game`.
3. Delete the folder you unpacked. If you pressed **Install**, also delete `%LOCALAPPDATA%\Programs\RubiconVR` and the shortcut "Rubicon Eyes" in the Start menu
   (right-click it, *Open file location*).
4. Delete `%LOCALAPPDATA%\RubiconVR`. **The backups of your saves are in it**, in `save-backups`: move that folder somewhere else if you want to keep them.

The mod writes nowhere else.

## When it does not start

| What is wrong | What to do |
|---|---|
| The game was not found | **Browse** to the folder with `armoredcore6.exe` in it, or install the game with Steam. |
| Steam is not running | Start it and sign in. The game needs it, offline too. |
| Steam is at work on the game's files | Let it finish. |
| Easy Anti-Cheat is running | Close the game and wait until it is gone. The mod never runs beside it. |
| `rubiconvr.asi` is missing | A virus scanner may have taken it: [TRUST.md](TRUST.md#windows-or-a-scanner-complains). **Repair** brings it back. |
| No headset program is set, or it does not answer | Open your headset's program on the PC and make it the active OpenXR runtime ([above](#headsets-and-controllers)). |
| The headset is not connected | Connect it first, then start the game. |
| DLSS is on, but you see no difference | The line under **Upscaling** says so if it could not run when you last played, and why. An old NVIDIA driver is the likeliest reason. |
| The game has another version | The mod is made for 1.9.0.0. In any other, much of VR stays switched off. |
| Another mod's file is beside the game (`dxgi.dll`, `dinput8.dll` ...) | We leave it alone. If the game does not start, move it out of the folder and try again. |
| Another program draws over games (an overlay) | If the game closes at the start, close that program first. |

It crashed, froze or stayed black? That is what this version is for: press **Report** on the launcher's Report page, and see
[TESTING.md](TESTING.md#how-to-report). It ran well? Press **Tell**: that helps us too.
