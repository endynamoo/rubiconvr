# Release day: the recorded sounds

GitHub builds a release from this repository, and the recorded sounds may not be in it ([RELOAD.md](RELOAD.md#the-recorded-sounds)). So its zip has
none: the mod works, and is silent where they belong. The maintainer adds them on the PC that has them, before publishing the draft:

1. Run "Release (draft)" with the tag, as always. Download `RubiconVR-v<version>.zip` and `SHA256SUMS.txt` from the draft and compare the hash.
2. In a clean checkout of the commit named in the draft's notes, with no `build\package` in it yet (the tag comes with publishing: never make it by
   hand): `Expand-Archive RubiconVR-v<version>.zip build\package\files`, and copy
   `rubiconvr_sounds.pak` into that folder.
3. `tools\check_release_files.ps1 -Dir build\package\files -Package -Version <version> -Signature Unsigned` (`Signed`, once we sign). It must say
   `exactly the recorded sounds written down here`, and pass.
4. `tools\make_package.ps1 -Zip -Version <version>`: the new zip and its `SHA256SUMS.txt` are in `build\package`.
5. Replace both files in the draft with them, try that very zip in the headset, publish.

GitHub's proof (`gh attestation verify`) is then for `RubiconVR.exe` and `rubiconvr.asi`, which are unchanged, not for the zip: TRUST.md says so.

**A new pack** (`python -I tools/make_sound_pack.py <wavs> <folder>/rubiconvr_sounds.pak`) prints its SHA-256: it goes into `$sounds` in
`tools/check_release_files.ps1` and into `kSoundsSha256` in `src/launcher/InstallFiles.h`, in the commit the release is made from.

**A release candidate** has a tag like `v0.1.0-rc1`: the draft is then marked as a pre-release. The launcher's Update finds candidates too, in the order
rc1, rc2, ..., then `v0.1.0` itself. It takes a release only when it is published, its zip is named `RubiconVR-v<version>.zip`, and `SHA256SUMS.txt` beside it has that
zip's hash: so always replace both files together (step 5).
