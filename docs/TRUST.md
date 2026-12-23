# Can I trust these files?

Rubicon Eyes is open source. Both our programs are built by GitHub from the public code, never on someone's PC, and
you can check that yours are that build. One file is not: the recorded sounds, which hold no program.

## What the files are

| File | What it does |
|---|---|
| `RubiconVR.exe` | The launcher. Install copies these files into a folder of their own. For each start it finds the game through Steam, backs up your saves, sets the game's graphics for VR (yours come back after you play), starts the game and loads the mod into it. When you ask for it, it gets a newer version, or damaged files again, from our releases on GitHub. |
| `rubiconvr.asi` | The mod, a Windows DLL. Inside the game it draws the headset's picture, reads the controllers and plays a few sounds of its own. |
| `rubiconvr_sounds.pak` | Recorded sounds for the reload and the holsters, and nothing else: no program is in it. Made and added by the maintainer, because their licence keeps them out of the public code. The mod checks every number in it before it uses it. Delete it and those moments are silent. |
| `amd_fidelityfx_dx12.dll` | AMD's own upscaler (FSR), unchanged, with AMD's signature. |
| `rubiconvr_dlss.dll`, `nvngx_dlss.dll` | Not in the download: the DLSS add-on, which the launcher fetches if you choose DLSS and accept its terms. The first is ours, built by GitHub with NVIDIA's library in it; the second is NVIDIA's own, unchanged, with NVIDIA's signature. The mod loads them only on an NVIDIA card, and only if they are the ones that belong to it. What NVIDIA's software does inside is NVIDIA's; it is not open source. |
| The rest | Licences, this page and `FILES.txt`, the list of every file with its hash. |

**Only if you pick DLSS**, two more programs come into the same folder: `nvngx_dlss.dll`, NVIDIA's own, unchanged and with NVIDIA's signature, and `rubiconvr_dlss.dll`, our small part that
loads it. They are not in the download, because NVIDIA's terms are not ours; you see them before anything is fetched. `DLSS-FILES.txt` has their hashes.

**What it writes on your PC:** the mod itself in `%LOCALAPPDATA%\Programs\RubiconVR` and a shortcut in the Start menu, both
when you press Install; `%LOCALAPPDATA%\RubiconVR` (backups, settings, the launcher's log, how the last ten runs ended, the reports you make), the game's graphics settings, and the mod's own `rubiconvr` text files and logs beside the game's program. The game's own files are never changed.
The logs name folders on your PC, so your Windows user name can be in them: look before you post one. The launcher's **Report** button
makes a zip of them with such things taken out ([TESTING.md](https://github.com/endynamoo/rubiconvr/blob/main/docs/TESTING.md)).

**To remove it:** press Uninstall on the launcher's System page. It takes all of that away again and gives the game its own
graphics settings back. One thing is yours to delete, because a running program cannot delete itself: `RubiconVR.exe`, in the folder it shows you at the end.
Your saves are not touched; their backups stay, unless you say otherwise. The way by hand is in
[INSTALL.md](https://github.com/endynamoo/rubiconvr/blob/main/docs/INSTALL.md#taking-it-out-again).

## What they never do

- **Touch the anti-cheat.** The launcher starts the game's own program directly, which plays offline. If Easy Anti-Cheat is
  running, it refuses to start. Online play is never touched.
- **Send anything about you or your PC.** No accounts, no statistics. The mod has no network code at all. The launcher reads our releases
  on GitHub (`api.github.com`, `github.com` and GitHub's download servers, nothing else), and only when you ask: when you press Check, Update,
  Repair, or Install without the rest of the download beside it; when you pick DLSS; and when its window opens, if you switch "Look by itself" on. It says how big a download is and waits for
  your yes (for DLSS the first time, with NVIDIA's terms), then checks it against the release's `SHA256SUMS.txt` before it replaces a file. As with any website, GitHub sees your internet address.
  A crash report is made only when you press Report, stays on your PC, and is sent only if you attach it to a page yourself.
- **Run as administrator,** or start with Windows.
- **Stay behind.** While the game runs, a second `RubiconVR.exe` watches from outside how it ends. It is gone a few seconds after the game.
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
