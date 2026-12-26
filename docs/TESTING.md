# Testing Coral Eyes

This is an early test version. **It will crash for some of you. Finding out where is the point.** If it doesn't crash for
you, tell us that too: then we know your PC and headset work.

You need Armored Core VI on Steam, a PC headset with motion controllers, and some patience. You play offline only. The launcher
backs up your saves before every start.

## What to try

Take what you like, in any order. Half an hour of one thing is worth as much as five minutes of each.

1. **Start it.** Press the big button in the launcher with your headset on and connected. Does the picture reach the headset?
2. **The garage.** Look around, open the menus, change something on your AC.
3. **AC test.** Move, boost, fire every weapon, swing the sword, reload by hand.
4. **The first mission,** from the briefing to the result. Then any other.
5. **Another AC.** Other legs (four legs, reverse joints, tank), other weapons in the hands and on the shoulders.
6. **A long session.** An hour without leaving the game. Does it get slower?
7. **Leave and come back.** Alt-tab to another window and return. Take the headset off for a minute and put it on again.
8. **Fail on purpose.** Restart from a checkpoint, give up a mission, die.
9. **Close it** from the game's menu, start it again.

If you feel sick, stop. That is worth a report as well.

## Already known

<!-- Filled in by the maintainers for each test version. -->

**The Alpha (v0.1.2):**

- We finished Grid 135 Cleanup, Destroy the Tester AC, Attack the Dam Complex, and Illegal Entry and the Wall with their bosses, played Destroy Artillery Installations and lost Destroy the Transport Helicopters. The other missions we have not seen in VR.
- We mostly fly one AC, on two legs. Reverse joints, four legs and tank treads play too, with your own arms, but the height of your eyes needs tuning on them.
- A mission or the AC test begins with your AC seen from behind. Walk or boost a few steps, and you are in its head.
- The game used to go silent when its window was minimized. It should keep its sound now, which nobody has heard in the headset yet. If it does go silent: click its button in the taskbar.
- Only Quest Touch controllers are tested, over Virtual Desktop, in both play modes. In Hybrid mode nobody has tried an Xbox pad, flight sticks, or keyboard and mouse yet.
  With keyboard and mouse the game's window must be in front.
- **In Hybrid mode the sword does not slice yet.** Enemies should burst there, by your guns and by the sword; we have flown the new version in Motion mode only.
- **The slicing is experimental.** The cut follows your swing, but how the pieces look, slide and fall still needs work. Tell us what looks wrong, best with a clip.
- **Now and then an enemy still blows up in one piece** instead of coming apart, mostly one that dies the moment you first see it. We have not seen how the Wall's own boss comes apart yet. If it happens often: tell us in which mission.
- The start of a large mission, and its biggest fights, can drop some frames.
- We have only seen FSR 4 itself. FSR 3.1, which cards without FSR 4 get, is untested: tell us how it looks.
- DLSS is not in the download yet: we wait for NVIDIA's approval.
- The help with aiming does not see walls: a shot can go to an enemy behind one.
- A page that lists play's buttons in a menu can show B and X the wrong way round. In play B dodges and X switches the boost.
- After you close the game, it stands still for up to 20 seconds before it is gone. That is no crash; let it finish.

## How to report

1. Open the launcher's **Report** page. Press **Report** if it crashed, froze or stayed black, or **Tell** if it ran. Either
   makes one zip file, shows you what is in it, and opens its folder and the page to fill in. After a crash the launcher
   opens there by itself.
2. Fill in the page. You need a free GitHub account, and **the page is public**.
3. **Drag the zip into the page's last box,** and send it. Nothing is sent until you do.

It crashed, froze or the headset stayed black: [this page](https://github.com/endynamoo/rubiconvr/issues/new?template=crash.yml).
It ran, well or not so well: [this page](https://github.com/endynamoo/rubiconvr/issues/new?template=no-crash.yml).

The most useful thing you can write is **what you did just before.** One report for each problem, please.

**The whole PC froze or restarted?** Start it again, open the launcher and press Report. The launcher keeps notes while you
play, so the last minutes before it are in there. Then please don't try that again until we have answered.

## What is in a report

Text files, nothing else:

- how the last runs ended, and what the mod did last;
- the mod's and the launcher's logs, and your settings for the mod;
- the versions of the mod, the game, Windows, your graphics driver and your headset's program;
- if Windows noted the crash: which program file it happened in.

**Taken out before the zip is made:** your Windows name, your PC's name, your Steam account and its number, network and e-mail
addresses, and the names of your own folders. **Never in it:** your saves, pictures, or the game's memory.

You can open the zip and read every file. If you find something private that we missed, don't send it, and tell us what kind of
thing it was.

## Without the launcher

If the launcher doesn't open, take these two files by hand:

- `rubiconvr.log` in the game's folder. In Steam: right-click the game, *Manage*, *Browse local files*, then `Game`.
- `launcher.log` in `%LOCALAPPDATA%\RubiconVR`. Paste that into the Explorer's address bar.

**These are not cleaned.** Your Windows name can be in them, so read them first.
