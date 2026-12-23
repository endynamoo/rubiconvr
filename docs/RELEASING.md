# Release day: the recorded sounds

GitHub builds a release from this repository, and the recorded sounds may not be in it ([RELOAD.md](RELOAD.md#the-recorded-sounds)). So its zip has
none: the mod works, and is silent where they belong. The maintainer adds them on the PC that has them, before publishing the draft:

1. Run "Release (draft)" with the tag, as always. Download all three files from the draft, `RubiconVR-v<version>.zip`, `RubiconVR-v<version>-DLSS.zip` and
   `SHA256SUMS.txt`, and compare both hashes.
2. In a clean checkout of the commit named in the draft's notes, with no `build\package` in it yet (the tag comes with publishing: never make it by
   hand): `Expand-Archive RubiconVR-v<version>.zip build\package\files`, and copy
   `rubiconvr_sounds.pak` into that folder. Copy `RubiconVR-v<version>-DLSS.zip` into `build\package` itself, beside `files`: it is not packed again, but its line
   has to be in the new `SHA256SUMS.txt`, or no player's launcher can fetch DLSS.
3. `tools\check_release_files.ps1 -Dir build\package\files -Package -Version <version> -Signature Unsigned` (`Signed`, once we sign). It must say
   `exactly the recorded sounds written down here`, and pass.
4. `tools\make_package.ps1 -Zip -Version <version>`: the new zip and its `SHA256SUMS.txt` are in `build\package`. The list must have two lines, the mod's zip
   and the DLSS zip. (It says `NOTE` when the second is missing.)
5. Replace the mod's zip and `SHA256SUMS.txt` in the draft with them; the DLSS zip in the draft stays as it is. Try those very files in the headset, publish.

**The DLSS add-on** is built by the same run, before the mod, which is told its hash and takes no other. So never mix the add-on of one run with the mod of
another, even of the same version. Before the first public release with it, the points under "What a human has to decide" in
[DLSS.md](DLSS.md#nvidias-licence) must be settled. To leave it out of a release, delete its zip from the draft and its line from `SHA256SUMS.txt`: the launcher then
says that there is none for this version.

GitHub's proof (`gh attestation verify`) is then for `RubiconVR.exe` and `rubiconvr.asi`, which are unchanged, not for the zip: TRUST.md says so.

**A new pack** (`python -I tools/make_sound_pack.py <wavs> <folder>/rubiconvr_sounds.pak`) prints its SHA-256: it goes into `$sounds` in
`tools/check_release_files.ps1` and into `kSoundsSha256` in `src/launcher/InstallFiles.h`, in the commit the release is made from.

**A release candidate** has a tag like `v0.1.0-rc1`: the draft is then marked as a pre-release. The launcher's Update finds candidates too, in the order
rc1, rc2, ..., then `v0.1.0` itself. It takes a release only when it is published, its zip is named `RubiconVR-v<version>.zip`, and `SHA256SUMS.txt` beside it has that
zip's hash: so always replace both files together (step 5).
