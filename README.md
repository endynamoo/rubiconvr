# Rubicon Eyes

**A VR mod for Armored Core VI: Fires of Rubicon on PC.** See the planet through your AC's own eyes: a
first-person head camera with 6DOF head tracking and room scale, the HUD and menus in front of you, and
motion controls to fly and fight with your hands.

**Status: design.** Nothing to download yet. The plan is in [docs/DESIGN.md](docs/DESIGN.md).

## What it will be

- The whole game in a PC VR headset (OpenXR): missions, the garage, menus, briefings and cutscenes.
- A head camera from the AC's head, with your own head tracking and room scale on top.
- The AC's own head hidden from your view, so nothing blocks it.
- The HUD on one flat panel, menus on a large screen, and comfort options for the game's speed.
- **Motion controls**, a priority for the first release: your hands drive the AC. A gamepad still works.
- No cockpit: the game has no cockpit model, and building one is a project of its own. If your team wants
  to take that on, fork this repo; we'd be glad to link to it.

## Offline only

Rubicon Eyes runs **only when the game is started without Easy Anti-Cheat**, for offline play. It never
patches, disables or works around the anti-cheat, and it refuses to load when the anti-cheat is running.
Online play and PvP are never touched. Back up your saves; the launcher will do this for you before the first
VR start.

## Built on

What we learned making [Genkō: Fallen Tsushima](https://github.com/endynamoo/tsushimavr), a VR total
conversion for another PC game: its OpenXR and DirectX 12 plumbing, launcher, CI and self-tests carry over
(MIT, credited in each file they come from).

## Licence

[MIT](LICENSE). This is a fan project, not affiliated with or endorsed by the game's developer or
publisher. You need your own copy of the game.
