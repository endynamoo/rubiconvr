# Release day: the recorded sounds

GitHub builds a release from this repository, and the recorded sounds may not be in it ([RELOAD.md](RELOAD.md#the-recorded-sounds)). So its zip has
none: the mod works, and is silent where they belong. The maintainer adds them on the PC that has them, before publishing the draft:

1. Run "Release (draft)" with the tag, as always; leave its box "dlss" empty (below). Download `RubiconVR-v<version>.zip` and `SHA256SUMS.txt` from the draft and compare the hash.
2. In a clean checkout of the commit named in the draft's notes, with no `build\package` in it yet (the tag comes with publishing: never make it by
   hand): `Expand-Archive RubiconVR-v<version>.zip build\package\files`, and copy
   `rubiconvr_sounds.pak` into that folder. With the DLSS add-on in the draft: copy `RubiconVR-v<version>-DLSS.zip` from it into `build\package` itself, beside `files`.
3. `tools\check_release_files.ps1 -Dir build\package\files -Package -Version <version> -Signature Unsigned` (`Signed`, once we sign). It must say
   `exactly the recorded sounds written down here`, and pass.
4. `tools\make_package.ps1 -Zip -Version <version>`: the new zip and its `SHA256SUMS.txt` are in `build\package`. The list has one line, and says `NOTE` that it is without the DLSS
   add-on. With the add-on it must have two lines, the mod's zip first.
5. Replace both files in the draft with them (a DLSS zip in the draft stays as it is), try that very zip in the headset, publish.

## The DLSS add-on

It is not out yet. NVIDIA's licence asks for their written approval first ([DLSS.md](DLSS.md#nvidias-licence), "What a human has to decide"), so the box "dlss" of the workflow is
off: then nothing of NVIDIA's is built, uploaded or drafted, and the launcher tells those who pick DLSS that it is not out yet.

**With a new release**, once there is approval: put the words of supplement 7.1 b back into the launcher's About ([DLSS.md](DLSS.md#nvidias-licence)), then tick the box. The
draft then has `RubiconVR-v<version>-DLSS.zip` as well, and a second line in `SHA256SUMS.txt`.

**Added to a release that is out already**, without a new version. The mod takes any add-on of its own version, so it would work for every release from the first one with DLSS in the
launcher on. But only do it for one whose About has those words. **v0.1.0-rc2's does not**: its players get DLSS with the next version.

1. In a clean checkout of the release's tag: build the add-on with that very version and pack it.

   ```powershell
   powershell -ExecutionPolicy Bypass -File tools\fetch_dlss_sdk.ps1 -Out D:\sdk\nvidia-dlss-310.9.16
   cmake -S . -B build\nvidia -DRUBICONVR_VERSION=<version> -DRUBICONVR_DLSS=ON -DRUBICONVR_DLSS_SDK=D:/sdk/nvidia-dlss-310.9.16
   cmake --build build\nvidia --config Release --target rubiconvr_dlss
   powershell -ExecutionPolicy Bypass -File tools\make_dlss_package.ps1 -Sdk D:\sdk\nvidia-dlss-310.9.16 -Out D:\dlss-addon -Version <version>
   ```

2. Try it with that release on an NVIDIA card: unpack the zip beside `rubiconvr.asi` and choose DLSS.
3. Download the release's `SHA256SUMS.txt`, and put the line that the last command printed under the one that is there. That line must not change.
4. On the release's page: add the zip first, then replace `SHA256SUMS.txt`. The launcher reads both anew each time somebody picks DLSS. (GitHub lets files of a published release be
   replaced unless the repository has "immutable releases" switched on; then it takes a new version.)

To take it back: delete the zip from the release and its line from `SHA256SUMS.txt`. Players who have it keep it.

## After publishing

GitHub's proof (`gh attestation verify`) is then for `RubiconVR.exe` and `rubiconvr.asi`, which are unchanged, not for the zip: TRUST.md says so.

**A new pack** (`python -I tools/make_sound_pack.py <wavs> <folder>/rubiconvr_sounds.pak`) prints its SHA-256: it goes into `$sounds` in
`tools/check_release_files.ps1` and into `kSoundsSha256` in `src/launcher/InstallFiles.h`, in the commit the release is made from.

**A release candidate** has a tag like `v0.1.0-rc1`: the draft is then marked as a pre-release. The launcher's Update finds candidates too, in the order
rc1, rc2, ..., then `v0.1.0` itself. It takes a release only when it is published, its zip is named `RubiconVR-v<version>.zip`, and `SHA256SUMS.txt` beside it has that
zip's hash: so always replace both files together (step 5).
