# The AC's place from Havok's world (swarm route, 2026-12-21)

One of three parallel routes to the head camera's anchor (the others: the AC-eyes motion search,
`feat/ac-eyes`; the chase camera's own target, `feat/place-camrig`). Read only, through `bridge::Mem()`;
nothing in the exe is touched. Code: `src/body/HavokWorld.h` (pure: offsets, views, classifier, turn
candidates), `src/body/HavokPlace.h/.cpp` (the thread and the log). Self-test: `havok_place_selftest`.

## 1. The path [static, our own read of 1.9.0.0]

```
[+0x4E210F8] CSHavokMan (vt +0x3AC2FA8)
  +0x78  the game's world wrapper (vt +0x3ACDDA8; its constructor +0x14A8E70)
    +0x10  hknpWorld (vt +0x3E16828; constructed at +0x14A8ED8 into 0xBB0 bytes)
      +0x38 / +0x40   the bodies: hknpBody[size], 0xA0 each; index = id & 0xFFFFFF; unused id = 0x00FFFFFF
      +0x168 / +0x170 the motions: hknpMotion[size], 0x80 each; a body's motion = motions[body +0x40]
```

How: hknpWorld's constructor (+0x2102E90) builds the body manager at +0x28 (+0x2129900) and the motion
manager at +0x158 (+0x214B530); each keeps an hkArray at its +0x10. +0x212C380 sizes the body array and
writes 0x00FFFFFF into each unused body's id; readers such as +0x2197C30 and +0x2106490 index
`[world+0x38] + (id & 0xFFFFFF) * 0xA0` and `[world+0x168] + (body+0x40) << 7`.

The field layouts are the exe's own Havok reflection (hkReflect field records in .rdata: {flags, field
type, name, offset, declaring type}):

| Type (.data) | Fields |
|---|---|
| hknpBody `+0x4D59090` (0xA0) | transform +0x00 (hkTransform: x, y, z axes, translation), motionId +0x40, flags +0x44, collisionFilterInfo +0x6C, id +0x70, userData +0x90 |
| hknpMotion `+0x4D56120` (0x80) | centerOfMass +0x00, orientation +0x10, firstAttachedBodyId +0x28, linearVelocityAndSpeedLimit +0x40 |
| hknpCharacterProxy `+0x4D52F70` | userData +0x30, bodyId +0x38, transform +0x50, velocity +0xB0 |

## 2. Recognising the player's body (in order)

1. **Truth (run27):** the AC-eyes search found the AC's world position at **PlayerIns +0x5F0**. Each
   second, every world CSHavokMan reaches (+0x78 and any other pointer in its first 0x228 bytes) is
   searched for the body in use nearest to it; within 3 m it is the player's body (`truth:` lines). Its
   rotation is the AC's facing, its motion's velocity the AC's.
2. **Owner:** a moving body or character proxy that the player's objects point at (a 5-step walk from
   PlayerIns), or whose userData points back at the player.
3. **Chase:** a moving body that stays 5-40 m ahead of the chase camera (within 8 m up, 10 m aside, 2 m
   wander) while it travels 15 m or more (`ChaseTrack`).

Published through `rv::acplace::Havok::Latest(Place*)` / `Latest(&pos, &yaw)` / `ReadNow` (a fresh read
of the chosen body). CamWrite is not touched.

## 3. The turn

`turn:` lines, each second: +0x5F0's position, the heading it moved in over the last second (more than
3 m), the player's body's +Z yaw and how far off the heading it is, and every candidate in PlayerIns
+0x500..+0x700 (unit yaw quaternions and rotation rows, e.g. rows at +0x5C0 ending at the position) with
its yaw and its difference from the heading. The one whose difference stays near 0 (or a constant) while
the AC boosts and turns is the AC's facing.

## 4. The live test

`rubiconvr_place_havok.txt` (empty) next to `armoredcore6.exe`; log `rubiconvr_place_havok.log`. Stand in
the AC test, boost straight 30 m, turn, boost again.

| Log | Meaning |
|---|---|
| `world: ---- hknpWorld ... ----` | the path in section 1 holds |
| `truth: world ...: nearest #N ... 0.xx m off` | the player's body; its yaw, filter, userData's class |
| `turn: ... body #N +Z Y (off D)` | D near 0 while boosting: the body's rotation is the AC's facing |
| `turn: ... +0x5C0 rows Y (off D)` | the same for PlayerIns's own candidates |
| `player: TRUTH (+0x5F0) body #N ...` | what `Havok::Latest` publishes |
| `body #N ... OWNER` / `QUALIFIES` / `<== THE PLAYER` | the other two tests, for comparison |

Before shipping: CSHavokMan, the wrapper's and hknpWorld's vtables become signatures in the bridge's
registry (now gated on the known build).

Integrated (feat/int-probes): the file is checked twice a second, so the probe switches on and off live; its
yaw is compared with the camera rig's and the AC eyes' in one `facing:` line a second in rubiconvr.log
(AC-PLACE-CAMRIG.md section 4).
