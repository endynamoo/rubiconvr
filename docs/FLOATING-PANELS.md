# Floating panels: the lazy follow (2026-12-21)

The owner, after finding the stereo test wall behind them: "Can we make it so if we have a quad or
something out in space that if we're not facing the direction of it, that it auto-rotates smoothly to
us, so that if it's supposed to be in front of me, it just goes in front of me? And we could tie that
into the code for the moving menu screens or cutscenes or anything like that. Any sort of menu that's
floating out in front of us."

Code: `src/xr/PanelFollow.h` (pure; `PanelFollow`, `FloatingPanel`, `LogGate`), tested by
`build\bin\panel_follow_selftest.exe`. Used by M1's screen (`src/xr/XrScreen.cpp UpdateScreenPanel`)
and the stereo test wall (`src/xr/StereoTestSource.cpp FollowWall`). The theater screen, menus and
cutscene screens (DESIGN.md 2) use the same `FloatingPanel`.

## The rule

| | |
|---|---|
| Placed | Straight in front of the head (its yaw only: level, upright whatever the head's pitch or roll), at the panel's distance, at the eyes' height. A snap, no glide: the first time it is shown, and on recentre |
| Comfort zone | While the head faces within **30 deg** of the panel's middle, nothing moves. Looking at a corner of the screen is turning the head, as at a real screen |
| Follow | Past 30 deg (or walked **0.75 m** from where it was placed) for **0.5 s**: it glides round to straight ahead, the shorter way |
| The glide | Critically damped (stiffness 8 /s), top speed **120 deg/s**: about 10 deg/s in its first frame, so it starts gently; it never overshoots and eases out; it ends within **3 deg** of straight ahead once slower than 6 deg/s (in practice under 1 deg). 60 deg takes 0.92 s, 170 deg about 1.9 s. The point it turns about follows the head during the glide, so it keeps its distance |
| Height | More than **15 cm** off the head's height for 0.5 s: it eases there slowly (1 s time constant, at most 25 cm/s), apart from the yaw |
| Pinned | Placed (and placed again on recentre), never follows |

Switch: `rubiconvr_screen_fixed.txt` next to the game's exe pins M1's screen and the test wall
(for players who prefer a fixed screen). The log says which at start.

Log: `xr: the screen is placed ...`, `xr: the head turned N deg away from the screen: it glides round in
front`, `xr: the screen is in front again: N deg in T s, D deg off (glide K; ...)` (the wall's lines
start `xr stereo: test pattern:`). At most 6 lines at once, then one every 5 s; the held lines are
counted on the next.

## Where the numbers come from

Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author) at 088f0ed6b:

- `docs/FLOATING-UI.md`, `src/xr/FloatingUi.h Screen::Update`: the menu screen is fixed in the room while
  open (the cinema feel; a flat image glued to the head is what makes players sick), yaw only, glides back
  when turned well away for a while or walked 0.75 m away, and the turning point follows the head during
  the glide. Genkō's screen waited 60 deg / 2 s and glided as a plain exponential (0.45 s).
- `docs/VR-UI-SINGLE-QUAD.md` "Follow (keep it)" and FLOATING-UI's HUD anchor: the HUD came round past
  30-45 deg; 500+ glides in the 2026-12-15 logs, no comfort complaint.

Here the owner asked for the panel to come round sooner (30 deg, 0.5 s), so the glide is a critically
damped spring with a speed cap (the SmoothDamp way: the error it sees is held to 2 x top speed /
stiffness) instead of an exponential: an exponential starts at its fastest, which over 60 to 180 deg
would be a lurch.

## Not yet seen in the headset

All of it is untested in the headset. To check: turn away from the screen (or the test wall) about
90 deg: it waits half a second, then glides round in front, smoothly, and stops without bouncing back.
Look around within 30 deg: it stays put. Recentre: it is in front at once.
