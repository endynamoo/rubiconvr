# Can I trust these files?

Rubicon Eyes is open source. Both our programs are built by GitHub from the public code, never on someone's PC, and
you can check that yours are that build. One file is not: the recorded sounds, which hold no program.

## What the files are

| File | What it does |
|---|---|
| `RubiconVR.exe` | The launcher. It finds the game through Steam, backs up your saves, sets the game's resolution to your headset's (your settings are backed up first), starts the game and loads the mod into it. |
| `rubiconvr.asi` | The mod, a Windows DLL. Inside the game it draws the headset's picture, reads the controllers and plays a few sounds of its own. |
| `rubiconvr_sounds.pak` | Recorded sounds for the reload and the holsters, and nothing else: no program is in it. Made and added by the maintainer, because their licence keeps them out of the public code. The mod checks every number in it before it uses it. Delete it and those moments are silent. |
| `amd_fidelityfx_dx12.dll` | AMD's own upscaler (FSR), unchanged, with AMD's signature. |
| The rest | Licences, this page and `FILES.txt`, the list of every file with its hash. |

**What it writes on your PC:** its own folder `%LOCALAPPDATA%\RubiconVR` (backups, settings, the launcher's log, how the last ten
runs ended in `runs`, the reports you make in `reports`), the
game's graphics settings, and the mod's own `rubiconvr` text files and logs beside the game's program. The game's own files are never changed.
The logs name folders on your PC, so your Windows user name can be in them: look before you post one. The launcher's **Report** button
makes a zip of them with such things taken out ([TESTING.md](https://github.com/endynamoo/rubiconvr/blob/main/docs/TESTING.md)).

**To remove it:** press "Restore my graphics settings" in the launcher, then delete the folder you unzipped, the
`rubiconvr*` files beside the game's program and, if you don't want the backups, `%LOCALAPPDATA%\RubiconVR`.

## What they never do

- **Touch the anti-cheat.** The launcher starts the game's own program directly, which plays offline. If Easy Anti-Cheat is
  running, it refuses to start. Online play is never touched.
- **Send anything anywhere.** Neither of our files contains any network code. No accounts, no statistics, no update check.
  A crash report is made only when you press Report, and sent only if you attach it yourself.
- **Run as administrator,** or start with Windows.
- **Stay behind.** While the game runs, a second `RubiconVR.exe` watches from outside how it ends. It is gone when the game is.
- **Hide.** No packing, no scrambled code or text. The launcher and the mod say what they do in their logs.

## Check your download

1. **From the right place:** only from [the releases page](https://github.com/endynamoo/rubiconvr/releases). A copy from anywhere
   else is not ours to vouch for.
2. **The hash.** In PowerShell, in the download's folder:
   `Get-FileHash RubiconVR-v*.zip` must give the same value as `SHA256SUMS.txt` on the releases page.
3. **The proof that GitHub built it** (needs the [GitHub CLI](https://cli.github.com)):
   `gh attestation verify RubiconVR.exe --repo endynamoo/rubiconvr`, and the same for `rubiconvr.asi`. It names the exact code they were built from.
   It is for these two, not for the zip: the sounds are added to it afterwards. `FILES.txt` has each file's hash.

## Windows or a scanner complains

**"Windows protected your PC"** means Windows has not seen the file often enough yet, or does not know its publisher. It
says that about every new program. `FILES.txt` says whether your download is signed. Check the hash first;
if it matches, you can choose *More info*, then *Run anyway*. If it doesn't match, delete the file.

**Smart App Control** (some Windows 11 PCs) can block unsigned programs completely. Then this download can't run there
until it is signed or better known. We don't advise switching it off.

**A virus scanner names a threat.** The launcher starts a program and loads a DLL into it. Every mod
that loads this way does that, and so does some malware, so a scanner that guesses by likeness can be wrong. It can also be
right about a file that isn't ours. So:

1. Check the hash. If it doesn't match, delete the file.
2. If it matches, don't switch the scanner off. Leave the file blocked and
   [tell us](https://github.com/endynamoo/rubiconvr/issues): the scanner's name, the threat's name and the file's hash.
   We'll report it to the scanner's maker.
3. Don't want to wait? The code is public: [build it yourself](https://github.com/endynamoo/rubiconvr#building).
