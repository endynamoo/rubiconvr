# AGENTS.md

Rules for AI coding agents (and humans) working on Rubicon Eyes (repo `rubiconvr`). They come from how
Genkō: Fallen Tsushima (`endynamoo/tsushimavr`) was run; follow them unless the maintainer says otherwise.
The design is [docs/DESIGN.md](docs/DESIGN.md).

## Scope

- Single-player, offline. The mod runs only when the game is started without Easy Anti-Cheat. Never patch,
  disable or work around the anti-cheat; never touch online play, PvP or networking.
- Not a one-to-one conversion: features are tweaked or reinvented where that feels better in VR. The player performs the
  motion instead of pressing a button, unless it really needs one. Keep each feature simple; new game systems need the
  maintainer's yes first.
- No game assets in the repository: no extracted meshes, textures, audio, archives or saves. Features must
  work without game-derived files.
- Anything that writes game memory sits behind a switch or a validated state, with a fail-safe.

## Clean room and licences

- Research on other games and mods uses public sources only (docs, wikis, patch notes, videos, papers):
  facts and ideas, cited with links. Never decompile, copy or paraphrase other projects' code or assets.
- MIT/BSD/Apache/BSL code may be adapted with credit in the README and THIRD_PARTY_NOTICES.md. Check the
  actual LICENSE file first; no licence file means no use. GPL and unlicensed projects are reference only.
- Code carried over from Genkō (MIT, same author) is copied, not linked, with a header naming its source.

## Git and GitHub

- Never push to `main`. Work on `feat/...`, `fix/...` or `docs/...` branches and open a pull request.
- GitHub writes go through Sentinel (the maintainer's approval gate); the maintainer confirms every merge
  and release, after a passing security review of the head commit. Keep public notes about security vague.
- Never commit secrets, signature dumps, recordings, saves or private data.
- Releases are built on GitHub Actions from the repo and published by the maintainer after a headset test.

## Worktrees and files

- One git worktree per task. Never remove a worktree without checking its untracked and ignored files.
- Recordings, clips and save backups live outside git.
- Back up the game's saves before testing anything that could change them.

## Building and testing

- Logic goes in headers with no game or Windows code, so self-tests can cover it. Every change ships with
  self-tests, and every log line's format must match its arguments.
- Per iteration, build only the DLL or launcher and the self-tests you touched; build and test everything
  before a merge or release.
- Start the game from the launcher and record every test session.

## Design rules

- **Research first.** For anything more than a small fix, write findings in `docs/` (RE-NOTES.md for the
  game's internals, with how each fact was found) before writing code.
- **Signatures, not offsets.** Every address is found by a byte signature, so game patches don't break it
  silently.
- **The mod owns its settings.** Settings are text files the mod writes once with its defaults; the
  launcher never writes them.
- **Evidence.** Diagnose from the log and recordings before changing code. Never claim something works until
  it has been seen in the headset; say "untested" otherwise.
- **Never lower or cap the headset's frame rate.** Fix crashes and hangs at the root; never switch a
  feature off to hide one.
- Logging never blocks the game or XR threads; probes are turned off once their research is done.

## Known traps (from Genkō)

- Hook installs must not race: use the vendored safetyhook **with the 2026-12-21 freeze patch** (one freeze
  at a time, each freeze resumes only its own threads), or start-ups hang.
- In Windows PowerShell, `Start-Process -Wait` waits for every leftover child process and polls about once a
  second: wait for the program itself (`WaitForExit`).
- One flat HUD quad, not curved part-quads; fewer OpenXR layers keep `xrEndFrame` fast.
- Alternate eye rendering first, true native stereo later.
- A value the mod writes into the game can be undone by the game a moment later: check it held.

## Working with the maintainer

- Keep replies short during test sessions; detail goes in docs and commit messages.
- Each build gets a short numbered "test this" sheet; verified items are listed as such.
- At most 5 sub-agents at once, each with a narrow brief, the log evidence and the files to avoid; every
  hand-back is checked line by line before it merges.
