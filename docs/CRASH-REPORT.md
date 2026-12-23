# The crash report

A crash, a hang or a black headset leaves a report which the tester can send with one click. For players: [TESTING.md](TESTING.md).

| Part | Where | Runs in |
|---|---|---|
| The breadcrumb | `src/common/Crumb.h`, `src/platform/CrumbLive.*` | the mod |
| The watcher | `src/launcher/RunWatch.*` | a second `RubiconVR.exe --watch` |
| How a run ended | `src/launcher/RunRecord.h` | the watcher |
| The zip and the cleaner | `src/launcher/ReportMake.cpp`, `Scrub.h`, `ZipWrite.h` | the launcher |
| Reading one | `tools/read_report.py` | our PC |

## No handler inside the game

The game's exe has an anti-tamper layer that may use exceptions for its own work. A handler of ours in that process could
swallow, change or slow one of them, and nobody can show that it never would. So there is none, and no debugger either: what a crash
is, the watcher learns from outside, from the exit code, the breadcrumb and Windows' own crash entry (module and offset).

**No minidump.** Its stacks hold pieces of the game's and the player's texts that no cleaner can find in a binary file.

## The breadcrumb

About 38 KB of shared memory, made by the launcher and opened by the mod by name (`Local\RubiconVR_crumb_<pid>`). It outlives the game,
because the watcher holds it too. The mod notes with plain stores, no lock and no file: which part of a frame runs, when the
last frame was and how long it took, each of the last 64 seconds (frames, longest), the headset's state, how many frames it got and how
many of them had a picture, the right eye's thread, what the player is in (the director), a request to close, ExitProcess, a lost
graphics card, and the log's last 32 KB. Without a watcher the notes go to memory of the mod's own and nothing changes.

Every 500 ms a thread of the mod looks at it. No frame for 2 s: one line in the log, `crumb: NO FRAME from the game for ... ms: it stands in ...`.

## The watcher

Started by the launcher between making the game's process and loading the mod, for the window and for `--start`. It inherits no
handle, works from System32, asks for the right to wait for the game and read its exit code and nothing more, and ends with the game.
If it cannot start, the game starts all the same and the launcher's log says so.

It writes `%LOCALAPPDATA%\RubiconVR\runs\<date>-<time>.txt`, every 15 s while the game runs, so a PC that goes down leaves one that
says "running" with nobody watching (`lost`). The newest ten are kept. After a bad end of a game started from the window, it opens
the launcher on its Report page; after `--start` it opens nothing.

| Verdict | When | Asks for a report |
|---|---|---|
| `closed` | asked to close, or left in order from the menus | no |
| `closed-itself` | left in order in the middle of play, unasked | yes |
| `crashed`, `crashed-closing` | the exit code is an error's; before or after it began to close | yes |
| `froze` | no frame for 10 s, nobody asked it to close, then ended | yes |
| `stopped`, `stopped-closing` | gone without ExitProcess and without an error's code | yes, no |
| `no-picture`, `no-mod` | gone before its first frame, or before the mod wrote anything | yes |
| `lost` | the record breaks off | yes |

**Closing looks like a hang.** From the request to close until the process is gone the game takes 6 to 19 s and shows no new picture
(runs 62 to 78 of 2026-12-22). So a request to close is looked at first.

## The zip

`%LOCALAPPDATA%\RubiconVR\reports\rubicon-report-<date>-<time>.zip`: `report.txt` (the summary), `run.txt` and earlier runs, the
mod's last two logs and the one of the last bad run, `launcher.log`, `launcher.ini`, `switches/`. A log is cut in its middle: the
last run's keeps 1 MB from its start and 20 MB from its end. GitHub takes 25 MB in one file.

Everything passes `Scrub.h` on its way in (`Pack::Add` is the only way). It takes too much where it cannot tell. What it cannot know: a
private word a player typed into a switch file by hand, or a friend's name in a line of the game's. That is why the page shows the files
before the player sends them.

**Nothing is sent by itself.** The report's code reaches no network (the launcher's only network code reads our releases, when the player
asks); the button opens a page in the browser, whose address carries nothing about the player.

## Reading one

```
python -I tools/read_report.py <report.zip> [new folder]
```

It unpacks into a new folder and prints the story: versions, how it ended, the last thing that happened, the slowest second, every
warning. A stranger's zip is not trusted: only names the launcher gives are taken, with limits on number, size and how far a file may
swell, and control characters are taken out of what is printed.

## Tests

`crumb_selftest` (the breadcrumb and every verdict), `scrub_selftest` (planted private values, and what must stay), `zip_write_selftest`,
`run_watch_selftest` (a child of its own that closes, quits, crashes, hangs and is ended, then a whole report with planted values),
`tools/test_read_report.py` (good and hostile zips).
