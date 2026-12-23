# A weapon's own parts, worked by hand

The owner, 2026-12-22: "We can make the reload slam the magazine in and press the expanded part on the top back down for this
gun and then make a system that automatically builds it based off that concept." And: "Reloading also can't be automatic if
we want to push these reloading changes."

Status, 2026-12-22: built, its self-tests pass, **nothing of it has run in the game yet** (🧪). Marked below: *seen* in a
picture or a log of the game, *read* in the exe, or a *guess*. What came before it, the magazine itself, is
[RELOAD.md](RELOAD.md).

## What the player does

Take the rifle of the first arm (10020100). When it runs empty, the game throws its magazine out and a cover on top of the gun
springs up; then the game puts in a new magazine, shuts the cover, and it fires, all by itself in 1.5 s *(seen, run68)*. Here
the last two are the player's:

1. **It runs empty.** The magazine flies out, the cover springs up and clacks against its stop, felt in the gun's hand. From now on
   the trigger only clicks. The game does not reload it.
2. **A magazine goes in**, as in RELOAD.md: from a hip, to the gun, the magnet takes it. It goes in with a clunk, but without
   the bolt: the gun does not sound loaded, because it is not.
3. **The cover is pushed down** with the same hand, which is right there. It goes as far as the hand pushes it, pulling harder
   the further it is; past three quarters it goes home by itself and locks: two blows in both hands, a latch and a bolt.
   Now the gun is loaded.

**Perfect**: the magazine slammed in and the cover struck shut right after it. It ends with a harder double blow and a ring that
climbs, and the extra rounds come with it.

**Quick**: the empty gun brought to a hip with grip and thumbrest, as before: magazine, cover and all in one go, no extra rounds.

**Forgotten.** With the magazine in and the cover up, the trigger answers with a click and a loose rattle, and the gun's hand
feels two ticks every few seconds. After 4 s without a hand on it the cover shuts by itself. No gun is ever left that cannot be
loaded.

Another weapon has another part, or none. A bolt is grabbed with the grip, pulled out and let go; a drum or a lever is swung
shut; a part whose way is too short to feel shuts as the hand touches it. A weapon nobody has learned yet is loaded by its
magazine alone, as before.

## How it fits together

| Piece | What it does | Code, `src/reload/` |
|---|---|---|
| The watch | reads where the weapon's bones are, all through a reload of the game's own | `PartWatch.*` |
| The plan | makes of that: which bone is the magazine, which parts to work, how, in which order | `PartPlan.h`, `PartPlanStore.*` |
| The hold | keeps a part where the player has it | `PartHold.*` |
| The hands | the player's movement, and when the weapon is loaded | `PartWork.h`, `ReloadFlow.h`, `Reload.cpp` |
| Sound and feel | what is heard and felt | `ReloadFeel.h`, `ReloadSynth.h`, `ReloadSound*` |

What they hand each other is `PartTypes.h`: a `WeaponPlan` (what a weapon has) and `PartsWanted` (where the player has it now).

## The watch

While `rubiconvr_reload.txt` is there, the bones of both arm weapons are read in every game frame; nothing is written. The player
does nothing for it, except perhaps to stand still for a second or two at the start of a sortie: that lets it measure how the
weapon sits in the hand.

Each weapon model has a skeleton of its own: 18 bones in one, 7 and 4 in others *(seen)*. The way to it goes from the player over
the AC's own parts to the one in that hand, so two arms with the same model are no problem *(read; not yet seen live)*. Every step
is checked by its class at every look; when one is wrong the same classes are searched for near by, and the log says where.

Each reload is cut out as a track, from a quarter of a second before it until the gun has been still again, and handed to the
plan, also one that broke off.

In the log, all with `parts:` in front: `found WP_R_..., weapon N, N bones`. With `parts trace` also every bone's name, each reload as
it begins, which bones moved by themselves, how far and when, and `its clock less the reload's count`: what drives the animation.

## The plan

Nobody writes a table by hand. The mod watches **one reload of the game's own**, and works the plan out from how the bones moved,
each seen from its parent, so that a bone that only rides along is no part. "Shut" is the gun at rest after the reload.

- The **magazine** leaves the gun (0.9 m or more, or it vanishes) and comes back; the last 0.8 m of its way give the well and the
  way in. A twin goes with it.
- A part to **press** stands open before the new magazine is in and is shut after it; one that swings 25 degrees or more is to
  **turn**. A part the game takes out only once the magazine is in is to **pull**. A way under 0.33 m, 4 cm for the player, is a
  **tap**.
- They are worked in the order in which the game shuts them, three at most, the biggest and nearest.
- Left out: what spins or shakes, what is home before the magazine is, vents, and rows of small flaps.

**No reload runs by itself for this.** The first one is the player's as well, with the plain rack ("Every gun" below), and it is
the one that is learned from: the time in which the count was held is taken out of what was watched. That works because the
animation goes by the reload's count: in run 72 the same rifle, held for 3.8 s and then not at all, had its bones at the same
places at the same count, to the millimetre up to 1.35 of 1.5 s; both give the same plan *(proven on that recording)*. So that the
end is seen too, what is left of the count, up to a second, runs once such a weapon is loaded by hand.

**In doubt there is no plan**: a gap in what was watched, two possible magazines, a gun that ends in another shape. The log says
why, and the weapon keeps the plain rack; after three such reloads it is not tried again until the game is started anew. An energy
weapon cools by itself and never has one.

**Where it is kept**: `rubiconvr_reload_plans.txt`, next to the game's exe, on the player's own PC. **No game data is in this
repository.** One block a weapon and arm, one word a line; a corrected number counts within a second. A plan is used only when the
weapon in the hand has the very skeleton, model and magazine size it was learned from; otherwise it is learned again. To throw one
away, delete its block, or the file, or use `parts learn` below.

In the log, after `parts: plan:`: `NEW PLAN, R arm 10020100: magazine out under the barrel, then press the part on top down 0.42 m`
(a made-up example), then a line for the magazine and one for each part; or `... no plan yet, it is reloaded with its magazine
and a plain rack: <why>`.

**How sure**: tried on made-up guns only (a top cover with run68's times, slide, bolt, drum, break-open, twin magazines). The place
where a hand meets a part is worked out from the bone and its way, not from the mesh: a good guess for a bone out on the part, a
poor one for a lid whose bone is its hinge; `parts_zone` is wider there.

## The hold

The held parts are written into the weapon model's own pose, by the way the AC's arms are written into the AC's; no code of the
game is changed. A part stands between shut and open by its share, along a line or round its hinge, and rides with the gun as
the game moves it. The gun's own magazine is shrunk to 2 % where it sits until one is put in: not to nothing, which no renderer
can turn back, and not far away, which would blow up the gun's bounds and its shadow.

The game writes its pose again every frame while it animates. A thread of ours looks some 250 times a second in play, without a
pause while something is held, and puts ours in again whenever it finds the game's.

**Before every write** it checks: in play with the camera at the AC's eyes, the same player, the same weapon object all the way
down to these bones, their count and addresses. One of them wrong, and not a byte is written.

**Letting go**: when the hands have said nothing for a quarter of a second, or speak of another weapon; `parts off`; no plan; out of
play. The parts ease home in a tenth of a second, the game's own values are put back once, and then nothing is written any
more. The last step is needed because a gun that nothing animates might keep our pose for good (a *guess*). With the player or
the weapon gone, or the game closing, nothing is put back either.

In the log: `parts: R: HELD, ...` once a second while it holds, with how often the game wrote over it and how many writes were
refused; `parts: R: the parts are the game's again`; for the trial, `parts: test: ... is HELD UP now for 3 s ... LOOK AT THE GUN`.

**How sure**: a write at this place in the AC's own pose shows in the picture *(seen)*. That a weapon's picture is drawn from its
pose, and that the 2 % reaches it, has not been seen: `parts test` is there to show it. If the picture does not follow, the
same places can go into the draw data instead (`parthold::LatestHeld`); nothing does that yet.

## The hands

A part is met from its front, or from the side by a hand already moving along it: a hand that comes up from under the gun, where
it just left the magazine, goes past and moves nothing. Pushed less than half its way and let go, it springs up again; past half
it stays; in its last quarter it goes home by itself. Beside its way there is room for a palm (`parts_zone`), because nobody
feels where the AC's gun ends. The AC's arm is some eight times the player's, so a cover's 0.4 m is 5 cm of the hand's.

A hand at a part is not busy: with both guns empty, the other one's magazine can go its way meanwhile. All these numbers are
*guesses*, to be tuned in the headset.

What meets a part is the palm of the AC's hand as it is drawn, not the controller and not the wrist. Any hand but the one that
holds the gun will do: open or closed, with its own gun in it, firing or not. While it is near, the AC's hand is drawn most of
the way over the part, and lies on it while it pushes; how far it is pushed is the player's own movement alone.

- **A press**: the numbers above. From below or across it nothing moves; at any speed, also straight through in one frame, it shuts.
- **A pull**: the hand at the bolt, *then* the grip: it is taken. That squeeze does not fire the shoulder weapon, and one that
  was closed before it got there does not count. Out to its end and let go: it springs home. Let go before: home too, and it waits.
- **A turn**: as a press, along the arc.
- **A tap**, for a way too short to feel: shut as the hand arrives.
- **Several parts** go in the plan's order, one at a time; only the last one loads.

**Perfect** is all or nothing: the magazine slammed in, then every part shut in one quick go, without a second try, within 1.2 s.
The magazine's own click tells of the slam at once; the rounds come with the last part. A slam and a slow press: loaded, no extra
rounds. `perfect_parts off`: the slam alone earns them.

**It never blocks.** 4 s without a hand on the part, or 12 s whatever a hand does with it, and it shuts by itself, loaded. The gun
to a hip with grip and thumb shuts what is still open. Put away with a part open: shut and loaded as it is drawn again. Another
weapon in that arm, the AC shot down, the game loading it by itself: forgotten. A menu: everything stands still. `parts off` or
`hold off` while one is open: loaded at once.

**Which one**: with the magazine in, the part whose turn it is has an orange outline and a glow until it is shut
([RELOAD.md](RELOAD.md#the-part-to-press)).

In the log: `has a PLAN` with each part's kind and way in centimetres, a line for a part that springs up, is touched, is shut (by
hand or by itself, in how many seconds, and what a perfect one missed), and in the line a second how far it is open and how far
the hand is from it.

## Sound and feel

All made by arithmetic in the mod, nothing of the game's; the list with seconds and levels is in
[RELOAD.md](RELOAD.md#sound-and-feel). To listen: `docs/reload-sounds/index.html`, "With a part of the gun to shut".
The first set, heard in run71, went "boom, boom, boom"; this is the second, struck steel only. **Nobody has heard it in the headset
yet**: it was judged by its spectra, levels and lengths.

The rule they follow: **only what loads the gun has the bolt and the ring.** Everything before it is weaker and leaves the
sentence open, so the ear knows whether to shoot.

| Moment | Heard | Felt |
|---|---|---|
| the part springs up | a catch, a scrape, a metal stop | the gun's hand |
| the magazine is in, a part still up | a clunk and two clicks; slammed: a clank | both hands, less than a finished reload |
| the hand meets the part | next to nothing | a tick |
| it is pushed | | a pull that grows with the way it has gone; a hand that rests feels a third of it |
| the last part locks | cover, latch, bolt | a double blow in both hands |
| the rack is pulled | | six ticks, each harder; held still, nothing |
| ... all the way back | its last teeth and a stop | a hard tick in the hand that has it, a softer one in the gun's |
| ... let go, it is home | a spring, a double clack of steel, a rattle: only the slam is louder | two hard kicks in both hands; gone home by itself, in the gun's alone |
| ... after a slam | harder and brighter, with a ring that climbs an octave | the same, more than twice as much of it |
| the trigger, no magazine | one dry click | one short, sharp pulse |
| the trigger, a part still up | the same click, and the loose part rattling | three taps, and a tap in the hand that has to shut it |
| nobody comes to the part | | two ticks in the gun's hand after 1.2 s, then every 2.5 s |

**The dry click** matters more than it did: with the game's own reload held back it is the only sign that a gun is empty. It
comes once a pull, not while the trigger is held *(seen: 66 of them in the logs of run64 to run69, the two closest 0.26 s apart)*.
Between 1.5 and 10 kHz, where a click lives, it is 10 dB louder than the first one, and by that measure some 5 to 10 dB over the
loudest hundredth of the fights recorded in run68 and run69.

## Every gun

Whatever weapon is in a hand, it can be loaded and fired. The game's own numbers say which kind it is (RELOAD.md, "What a weapon
takes"):

| | For the player | |
|---|---|---|
| A magazine, its parts learned | the magazine from the hip, then its own part on top as a rack | `NEW PLAN` in the log |
| A magazine, nothing learned (yet, or ever: nothing on it moves, two magazines, a belt, a drum that turns, bones not found) | the magazine, then the **plain rack**: taken on top of the gun with the grip, pulled back, let go | `the PLAIN reload` |
| One shot at a time; heat; recharges; a blade; a shield; an empty arm; not read yet | nothing: the game's from first to last, its reload never held, its trigger never kept | `feed` |

- **The plain rack** (`reload/PartPlain.h`) has no bone. It is a plate that glows and goes with the hand, 0.05 m ahead of the weapon
  bone and as high as the model's highest bone there (0.35 to 0.9 m; not known: 0.55 m, the rifle's). *(A guess for every other gun.)*
  Nothing is written into the weapon: its own animation stands where the count is held, and closes, with its sound, in the last
  0.35 s of the count.
- **Nobody comes**: a rack that nobody pulls racks itself after 1.5 s (`parts_wait`). A weapon that nobody loads at all is loaded by the
  game after 15 s (`loads_itself`, RELOAD.md); the time runs at half the pace while a hand is at it, but never stops.
- **Known from the start** (`reload/PartKnown.h`): plans of common weapons that our own watch measured, so their own rack is there from
  the first reload on. Only while skeleton, magazine and reload time are the ones it was measured with; what this PC has learned
  itself goes before it. One row so far, the first rifle in the right arm.

## The words

In `rubiconvr_reload.txt`, next to the game's exe, read again while the game runs. The numbers are the player's centimetres and
seconds.

| Word | Default | |
|---|---|---|
| `parts on`, `parts off` | on | off: every weapon is loaded with its magazine, and its parts are the game's |
| `parts free` | off | a weapon whose parts did not show in the player's own reload gets one that runs by itself, twice at most (`learn off` still forbids it) |
| `parts_zone N` | 11 | how far beside a part's way a hand is still on it (3 to 40) |
| `parts_wait N` | 1.5 | a part nobody comes to shuts by itself after this (1 to 60) |
| `perfect_parts N` | 1.2 | within this after the slam the parts have to be struck shut for the extra rounds (0.3 to 5); `off`: the slam alone brings them |
| `parts_haptics N` | 1 | how strong the parts are felt, on top of `haptics` (0 to 2; 0: not at all) |
| `sound N`, `sound_part off`, `haptics N`, `hint off` | 0.5, on, 1, on | the recorded sounds' volume, a part's own clunk, the vibration, and the reminders |
| `parts test`, `parts test now`, `parts test off` | off | a trial without hands, right arm: the game's first whole reload is watched, then the bone it lifted most is held up for 3 s, each time the magazine runs empty (`now`: over and over) |
| `parts test bone N UP`, `parts test now bone N UP` | | ... bone N (0 to 63), UP metres up (0.02 to 3, or negative): nothing to watch first |
| `parts hide scale`, `parts hide inside` | scale | the gun's own magazine shrunk, or pushed 0.5 m into the gun at its size |
| `parts write off` | on | everything worked out, nothing written into the weapon |
| `parts trace` | off | logs the weapons' bones and writes every reload into `rubiconvr_reload_parts.csv`, 64 MB at most; the run before is kept as `rubiconvr_reload_parts_before.csv` |
| `parts learn`, `parts learn 10020100` | | forgets every plan, or that weapon's. Once, when the line appears, **and again at each start**: take it out afterwards |

The file with `on` in it is enough: `hold on` and `perfect on` are in force without being written, so no arm weapon reloads by
itself. With `hold off` the game reloads by itself again and its parts are its own.

## Not known

- Whether a weapon's bones can be read and written where the arms' are, and whether the picture follows. The next run says.
- Whether every weapon's reload animation goes by the count, as the first rifle's does. One with a clock of its own is learned too
  (made-up guns only).
- Where the plain rack is on a gun whose bones say little, and how it looks there.
- Whether a magazine is a bone at all, or only a mesh that is switched off.
- What the weapon's bones are called: no log has a name yet.
- How the parts of any weapon but the first rifle look: that one is known from one enlarged picture.
- How sure a plan is of the place where a hand meets a part. Unsure of it, the room beside the way is up to 1.4 times as wide.
- How all of it sounds and feels: every sound, every strength and every distance here is a first guess.
