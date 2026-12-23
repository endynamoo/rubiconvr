# Trusted files: signing, and what makes a scanner suspicious

For the maintainer. Players read [TRUST.md](TRUST.md). Researched 2026-12-22 from the makers' own pages (links below).
**State: nothing is signed yet; the release workflow is ready for it (one switch, at most one secret).** Builds on Genkō's plan
(`docs/SIGNING.md` on its branch `docs/signing-plan`, 2026-12-21).

## The choice

| | Cost a year | The publisher people see | Who can have it, checks | Time | Key; GitHub Actions |
|---|---|---|---|---|---|
| **SignPath Foundation** | free | **SignPath Foundation** (your name nowhere in the signature) | open source with a release out, "a certain verifiable reputation", two-factor login, a policy page; they decide, no appeal | not stated | theirs, cloud; yes, you approve each release by hand |
| Azure Artifact Signing (was Trusted Signing) | about $120 ($9.99 a month, 5,000 signatures) | **your legal name, with city, state and country in the certificate** | individuals only in the USA and Canada; government ID and a face check; a paid Azure subscription | Microsoft says a few business days; up to 30 for organisations | cloud; yes, without any secret |
| Certum Open Source, cloud | €49 | **"Open Source Developer" and your legal name** | individuals; ID, a utility bill, the project's address | not stated | cloud, with a code from a phone app; GitHub only through unofficial tools |
| SSL.com individual + eSigner | about $309 ($129 + $180 for 240 signatures) | **your legal name** | individuals; ID | not stated | cloud; yes |
| OV certificate, other makers | $150 to $300 | the organisation's legal name | needs a registered organisation | several business days | token or cloud HSM |
| EV certificate | $400 and more | the organisation's legal name | the same, stricter | longer | the same; **no advantage in SmartScreen since 2024** |
| None (today) | free | "Unknown publisher" | | | |

**The warning does not vanish with any of them.** Microsoft: OV, EV and Artifact Signing all start with a warning
"until reputation accumulates", which "can take several weeks and hundreds of clean installs"; the publisher's name is
shown instead of "unknown". What a signature buys: later releases inherit the reputation, while
every unsigned release starts from zero; Smart App Control lets signed files run; and nobody can change the file unseen.

**Recommendation: SignPath Foundation.** It is free and the only one that doesn't show the maintainer's legal name. Apply after the
first public release, because they ask for one. Until then we ship unsigned, with hashes and GitHub's provenance.
If they say no, and showing your legal name is acceptable to you: Azure Artifact Signing (USA or Canada).
A registered company would show its own name instead; not looked into.

**What could make SignPath say no** (say it openly in the application, don't wait for them to find it):
- Their terms forbid features that "circumvent security measures of their execution environment". We never touch the anti-cheat,
  but the game does run without it. A reviewer may read that either way.
- For programs they want a project people know. This one is two days old. Genkō has releases since 2026-12-04, so it is the better first
  application.
- "No proprietary component": AMD's DLL is MIT and stays outside what they sign.

Sources: [SignPath's terms](https://signpath.org/terms) ·
[Microsoft: signing options](https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/code-signing-options) ·
[Microsoft: SmartScreen reputation](https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/smartscreen-reputation) ·
[Artifact Signing: set-up](https://learn.microsoft.com/en-us/azure/artifact-signing/quickstart), [FAQ](https://learn.microsoft.com/en-us/azure/artifact-signing/faq) ·
[Certum](https://shop.certum.eu/open-source-code-signing-on-simplysign.html), [its documents](https://support.certum.eu/en/code-signing-required-documents/) ·
[SSL.com](https://ssl.com/products/software-integrity/signing-service/), [eSigner's prices](https://www.ssl.com/guide/esigner-pricing-for-code-signing/)

## What the maintainer does in person

Claude makes no accounts, fills in no forms and never sees a key.

1. GitHub: turn on two-factor login. Make the repository public if it isn't (the provenance needs it).
2. Run "Release (draft)" with the first tag, add the recorded sounds ([RELEASING.md](RELEASING.md)), test it in the headset, publish it. It is unsigned and says so.
3. Put the "Code signing policy" below into the README.
4. Apply at [signpath.org/apply](https://signpath.org/apply). About the mod, in plain words: *"A VR mod for a single-player
   game the player owns. The launcher starts the game's own program offline and loads our DLL into it; the DLL hooks Direct3D and
   input functions in Windows' and Steam's DLLs to draw for a headset. It never changes the game's files or its anti-cheat,
   refuses to start while the anti-cheat runs. The DLL has no network code; the launcher only reads this project's releases on GitHub, when the player asks."* Ask there whether one person may hold all the roles.
5. When they accept: on SignPath.io make the project `rubiconvr` with the signing policy `release-signing` (you approve),
   paste `.signpath/artifact-configuration.xml`, add GitHub as the trusted build system, and make an API token.
6. On GitHub, Settings: an environment `signing` with yourself as required reviewer and the secret `SIGNPATH_API_TOKEN` in it;
   then the repository variables `SIGNPATH_ORGANIZATION_ID`, `SIGN_PUBLISHER` = `SignPath Foundation` and, last, **`SIGN_WITH` = `signpath`: the switch.**
7. Each release after that: start "Release (draft)", approve it on SignPath, test the draft, publish.

For Azure instead of 4 to 6: a paid subscription whose billing account is of the type Individual, an Artifact Signing account
(Basic), the identity check, a Public Trust certificate profile; an app registration with a federated credential for this
repository's environment `signing` and the role "Artifact Signing Certificate Profile Signer"; then the variables `AZURE_CLIENT_ID`,
`AZURE_TENANT_ID`, `AZURE_SUBSCRIPTION_ID`, `AZURE_SIGN_ENDPOINT`, `AZURE_SIGN_ACCOUNT`, `AZURE_SIGN_PROFILE` and `SIGN_WITH` = `azure`. No secret.

> **Code signing policy.** Free code signing provided by [SignPath.io](https://signpath.io), certificate by
> [SignPath Foundation](https://signpath.org). Committers, reviewers and approvers:
> [endynamoo](https://github.com/endynamoo). This program will not transfer any information to other networked systems unless
> specifically requested by the user or the person installing or operating it.

## How the workflow signs

`.github/workflows/release.yml`: build and test, check, sign (or not), check again, zip, provenance, draft.
- Signed: `RubiconVR.exe` and `rubiconvr.asi`, SHA-256, with an RFC 3161 time stamp (the signature outlives the certificate).
- Not signed by us: `amd_fidelityfx_dx12.dll`, the only file of others that we ship. It keeps AMD's own signature (valid, time-stamped);
  its hash is pinned. Khronos' OpenXR loader and safetyhook are built into our files, so they need none.
- `SIGN_WITH` set but signing fails: no release. Not set: the summary, `FILES.txt` and the draft's notes say UNSIGNED.

## What scanners can hold against us

From our own code. `tools/check_release_files.ps1` keeps the list: a new sensitive call fails CI until it is written down there.

| What | Where | Can it be plainer? |
|---|---|---|
| Starts the game suspended, writes a path into it, `CreateRemoteThread` on `LoadLibraryW` | launcher | **The heaviest one, and it stays.** It uses documented Windows calls, by name, only in the process the launcher started itself. The other ways are worse: a DLL planted in the game's folder also loads when the game starts with the anti-cheat; queued calls and import-table rewriting look more like malware. |
| Closes the game if the mod did not load | launcher | Stays: only its own child. |
| Lists running programs | launcher | Stays: that is how it refuses beside the anti-cheat. |
| Hooks: `VirtualProtect`, suspending threads, reading their state, writable and executable memory | mod (safetyhook) | Memory could be made executable only after writing. But trampolines share pages with ones in use, so a page would stop being executable under running threads. Not worth a crash. |
| `NtGetNextThread`, an undocumented Windows call | mod (safetyhook) | A documented one exists (a thread snapshot), but is slower and misses new threads: our start-up hang. Stays. |
| Answers window focus, cursor and key-state calls in `user32.dll` for the game | mod | Stays: so the game keeps running while you type elsewhere. It keeps no record of keys. |
| Imports `IsDebuggerPresent` | both | Microsoft's C runtime, for its crash handler; our code never asks. Goes with every program built this way. |
| New, rare, unsigned | both | Signing, and time. |

| Reads this project's releases on GitHub and downloads their zip | launcher | Only after a press or a tick, with the size said first; the hash is checked before a file is replaced, and nothing downloaded is run without the player's yes. |
| Its own file goes into the Recycle Bin at Uninstall | launcher | Stays: Windows' own call, in the open, after the player's yes. No helper program, no script. |

Not there: registry writes, services, autostart, PowerShell or cmd, hidden windows, packing, system-wide keyboard hooks.
**We never hide anything from a scanner:** no obfuscation, no delays, no checks for scanners.

## How the files are built

`cmake/TrustedFiles.cmake` says what each switch is for. Left out, and why: the hardware shadow stack in the mod (safetyhook's
mid-function stubs return to addresses they place themselves; the launcher has it), `SetDefaultDllDirectories` and `SetDllDirectory`
(they would change how the game or the headset's runtime find their own DLLs).

Tested 2026-12-22, without the game:
- The real `rubiconvr.asi` in a guarded process (`guarded_host_selftest`): 56 hooks in, none failed, 90 frames, an orderly end;
  and a wrong call is really stopped there. Not covered: Steam Input's hooks and the headset's runtime, which that test hasn't got.
- In the game itself Control Flow Guard sleeps: the program decides for its process, and `armoredcore6.exe` was built without it. So it
  can't get in our hooks' way there, and doesn't protect there either. In the launcher it works.
- The launcher with every guard, `--dry-run`, read a headset through Virtual Desktop's runtime. Other runtimes: not tried.
- The same commit built in two folders gives the same two files, byte for byte (same compiler, version and commit given).

## When a scanner flags a release

1. Compare the hash with `SHA256SUMS.txt`: is it our file?
2. Report it to that maker's false-positive page, with the hash and a link to the release; Microsoft's is
   [here](https://www.microsoft.com/wdsi/filesubmission). The maintainer does this: it needs an account and sends the file.
3. Note the engine, the name and the version here. One engine out of about 70 guessing by likeness (`!ml`, "Wacatac.B!ml", as SecureAge did
   with Genkō's v0.4.0) is a false alarm; several at once are a reason to stop and look at the build.
