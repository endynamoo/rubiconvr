# CLAUDE.md

Read [AGENTS.md](AGENTS.md) first: the project's rules. The plan is [docs/DESIGN.md](docs/DESIGN.md).

## The reference project

Genkō: Fallen Tsushima is the same maintainer's earlier VR mod, on this machine at `C:\Apps\tsushimavr`
(GitHub `endynamoo/tsushimavr`, branch `test/beta` for the latest). When a piece is carried over, read it
there and copy it here with a header naming its source file and commit. Start with:

- `AGENTS.md` and `docs/AI-RESEARCH.md`: how the work was run and what was learned.
- `docs/NATIVE-STEREO.md`, `docs/EYE-ANCHOR.md`, `docs/CAMERA-ANCHOR.md`: stereo and the head camera.
- `docs/VR-UI-SINGLE-QUAD.md`, `docs/XR-ENDFRAME-STALL.md`: the HUD and frame pacing.
- `docs/BODY-CULL-PLAN.md`, `docs/HEAD-SHADOW-PLAN.md`: hiding the player's own model from the view only.
- `docs/STARTUP-HANG.md`: the hook freeze patch (`externals/safetyhook`).
- `docs/SIGNATURES.md`, `docs/RE-NOTES.md`: how the game's code was found and documented.
- `tools/dev_release.ps1`, `.github/workflows/`: releases built on GitHub.

## GitHub

All GitHub writes go through Sentinel: `python C:/Apps/sentinel/tools/sentinel_gh.py <op>` (push, pr.create,
review.record, pr.merge...). Never `gh`, a plain `git push`, or `main` directly.
