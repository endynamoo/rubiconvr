# VRIK bodies for the ACs: research for M3 (2026-12-21)

The owner: "Want to get started on the VRIK bodies … there's only like a few different actual mech body types
and like one that's a tank … similar to getting a mesh like how we did for Genko, and then just getting the
equipment to render over it, and we can make the equipment the actual body pieces that you put on. And the
tank might actually need a different VRIK body." DESIGN 5e / M3: the AC's arms follow the hands by IK, the
eyes sit at the AC's head, the head is hidden from the view only.

Rules as in [RE-NOTES.md](RE-NOTES.md) and [NATIVE-STEREO-RESEARCH.md](NATIVE-STEREO-RESEARCH.md): our own
read-only static reading of `armoredcore6.exe` 1.9.0.0 (no ASLR; `+X` is the RVA, the address is
`0x140000000 + X`), Python `-I` scans with pefile/capstone run outside the game folder, the game not run,
nothing in the archives opened. Tags: **[static]** read from the exe here, **[public]** a cited page,
**[Genkō]** from Genkō's docs (MIT, same author), **[guess]** to confirm live. Arxan is only noted where it
makes a choice risky.

---

## 0. The short answer

- **Four leg types, one upper body.** Bipedal, reverse-joint, tetrapod and tank [public]; the exe names
  them `LegType_2Leg`, `LegType_RiversLeg`, `LegType_4Leg`, `LegType_TankLeg` [static]. Head, core, arms and
  legs are **separate part models on one assembled character** (`CSChrAsmModelIns`), each a
  `CSPartsModelIns` with its own pose [static]. So: one upper-body rig to solve (spine, clavicles, arms,
  neck), and the legs left to the game's animation for all four types; the tank's lower body is driven by its
  own `TankCtrl` [static].
- **The player is reachable by data.** `WorldChrMan`'s instance pointer is at **`+0x4E0F598`** (found from its
  creator, section 2.3); its most-read field `+0xA5A0` is [guess] the player (`PlayerIns`, vtable
  **`+0x38A9858`**). The AC's upper-body bone names are in the exe: `Root`, `Pelvis`, `Spine1`, `Spine_EX`,
  `Spine1_EX`, `Neck`, `L/R_Clavicle`, `L/R_ClavicleLink(_EX)`, `L/R_ArmJoint`, `Foot_Target_Offset`.
- **Recommendation: (a), pose the game's own AC** (its arm bones from the hands, written after the game's
  animation and aim, before the draw step), not (b) meshes drawn over a proxy. The equipped parts and the
  weapons then move by themselves, lit, shadowed and depth-correct, and nothing game-derived ships.
  This is what Genkō ended with (native arms) after its proxy-body era [Genkō].
- **First, a read-only probe** (section 6): the player, its pose buffers, the bone list by name, and the arm,
  neck and head world positions next to the camera, each frame. Then one write: the right forearm turned by a
  fixed angle, to see that it holds, moves the weapon and stays out of the shadow-only path we don't want.

## 1. The frames (question 1)

### Public facts [public]
- Four leg types: **Bipedal, Reverse Joint, Tetrapod, Tank (treads)**
  ([Samurai Gamers legs list](https://samurai-gamers.com/armored-core-6-fires-of-rubicon/legs-list/),
  [Destructoid](https://www.destructoid.com/all-leg-types-in-armored-core-6-ac6/)).
- Tank legs bring their own booster that cannot be swapped; tetrapods hover by double-tapping boost
  ([Destructoid](https://www.destructoid.com/all-leg-types-in-armored-core-6-ac6/),
  [Sportskeeda](https://sportskeeda.com/esports/armored-core-6-mobility-guide-all-leg-types-explained-embargo-august-23-2023-8-30pm)).
- The frame is head, core, arms and legs; inner parts (booster, FCS, generator) and an expansion; weapons on
  each arm and each shoulder (back).

### In the exe [static]
| Fact | Where |
|---|---|
| Leg type names `LegType_2Leg`, `LegType_4Leg`, `LegType_RiversLeg`, `LegType_TankLeg`, `LegType_TargetName` (UTF-16; [guess] "Rivers" is reverse-joint) | `+0x3A237E8` on, repeated at `+0x3A2E600`, `+0x3A32620` |
| Part prefixes `AP_HD_`, `AP_BD_`, `AP_AM_`, `AP_LG_` (head, body/core, arms, legs) | `+0x39FBCF8` |
| **The model slots of the assembled character**, a .data table of names: `Face`, `Helmet`, `Armor`, `Gauntlet`, `Leggings` (the FD4 slot names reused: head, core, arms, legs), `CameraDummy`, `LeftHand0-3`, `RightHand0-3`, `LeftAttach`, `RightAttach`, `LeftBlade`, `LeftShield`, `Extension`, `AssaultDrive`, `LeftBack`, `RightBack`, `Booster`, `Generator`, `FCS`, `VOB`, `Gimmick*`, `Accessories`, `Decal` | `+0x4CB8D50` (a second list with `Left0-3`, `ArrowCase`, `BoltPouch` at `+0x4CB8AF0`) |
| `CSChrAsmModelIns.m_partsMdlDmypolyProxyMap[%d]`, `CSChrAsmModelIns.CreateGetDmypolyIdModifier`, `CSChrEquipModelIns…` (the assembled model and its parts' dummy points) | `+0x39F7CB0`, `+0x39F7D20`; code `+0x10DCC1F`, `+0x10DE945` |
| `CSPartsModelIns(%s).locateAnimPose` (each part model has its own located pose) | `+0x39FA550`; code `+0x10FD5DA` |
| `CSFD4LocationAnimSkeletonToMdlObjIdxModifier`, `…ChrAsmMdlObjDmyPolyMapperModifier`, `…DmypolyToDmypolyAttachModifier_forParts` (the animation skeleton mapped onto each part model; parts attached by dummy points) | `+0x3A790E8`, `+0x3A79FF0`, `+0x3A7AE80` |
| `Game.Player.Asm.NewSkeleton` (a config switch for the player assembly's skeleton) | `+0x3B59B88` |
| Tank: `TankCtrl` debug (`Disable`, `ApplySkeleton`, `TankArmorAngle`), params `TankBaseParam`, `TankWheelParam`, `TankArmourParam`, `TankWheelModelParam` | `+0x38023F8`, `+0x3AFE560` |

**Rigs this implies [guess]:** one animation skeleton drives all parts (the parts map onto it by index or
name), with one animation set per leg type (`ReTargetAnimSetParam` `+0x3B004F8` suggests retargeted sets).
The upper body's bones (section 2.1) are named without a leg type, so **one upper-body IK** fits all four;
the legs' bones differ per type and stay the game's. Each part model (an arm unit's mesh and its own bones)
follows the skeleton, so moving the skeleton's arm moves whichever arm part is equipped.

## 2. The skeleton in the exe (question 2)

### 2.1 Bone names the game looks up itself [static]
A function at `+0x701200..+0x7019F0` (beside the `ChrCtrl` and `FootIK` code) finds bones by name:
`Neck` (`+0x37D8514`), `L_ArmJoint`/`R_ArmJoint` (`+0x37D8BB0`/`BC0`), `Root_Rot_XYZ`, `Spine1`,
`L_ClavicleLink`/`L_Clavicle`, `R_ClavicleLink`/`R_Clavicle`, `Pelvis`, `Foot_Target_Offset`, `Root`. A
second list at `+0x701AD4..+0x701BFE` names `BD_Root`, `FreeAnim`, `Offset_ClavicleLink`,
`L/R_ClavicleLink_EX`, `L/R_ArmJoint`, `Spine1_EX`, `Spine_EX`, `Neck` ([guess] the bones a blend or aim
layer writes). `R_ArmJoint`/`L_ArmJoint` appear again as UTF-16 beside `AP_HD_…` (`+0x39FBCC8`, used at
`+0x10F97C3`). **These are the IK chain's anchors:** clavicle → ArmJoint (shoulder) → the arm part's own
elbow/hand bones (names not in the exe [guess]: from the probe's bone list).

### 2.2 Classes, poses and the frame order [static]
| What | Where | Note |
|---|---|---|
| `ChrIns`, `PlayerIns`, `ChrCtrl`, `ChrBehavior`, `WorldChrMan` | `+0x37E5FA8`, `+0x38A8E28`, `+0x37D9788`, `+0x3832FB8`, `+0x383C4F8` | reflection names |
| ~60 `CSChr…Module`s, among them `CSChrBoneMoveModule`, `CSChrLookAtConstraintModule`, `CSChrPartsLookAtModule`, `CSChrModelParamModifierModule`, `CSAddWeaponHoldAnimModule`, `CSChrWeaponModule` | `+0x37EE560` etc. | the look-at modules have a debug view of `Bone Index`, `Bone Rate H/V`, `Min/Max Rot Deg H/V` (`+0x3AC1C00`): [guess] **the game turns bones toward the target after animation** (the arms' aim); our write must come after it |
| Pose buffers: `AnimCtrl(%s).m_animPose` (AnimCtrl `+0x28`), `ChrCtrl(%s).m_locatePose`, `CSModelIns(%s).m_locatePose`, `ChrIns(%s).m_animToMdlModifier` | `+0x371BE40` (code `+0x39D3AE`), `+0x37D90A0` (`+0x703761`), `+0x39F9D80` (`+0x10F6AA1`), `+0x37E3260` (`+0x733019`) | animation pose → located (model) pose |
| **`CSFD4ModelItem`: `m_drawPose` at `+0x640`, `m_mdlDmypolyPose` at `+0x650`, `m_drawExporter` at `+0x658`**; also `m_drawPose_attachRigid/attachAnim/attachAnimWithRigid`, `m_noScalePose` | labels `+0x3A878D8` on, set at `+0x133D3BC..+0x133D3F4` | **the render-side pose of each model item**: the place for a render-only write (Genkō's Writer A) |
| Pose objects carry a formatted debug name at `+0x48` (`+0x26B420` formats it, e.g. "CSPartsModelIns(%s).locateAnimPose") | every site above | [guess] readable live: the probe can tell pose buffers apart by name |
| Havok 2019 animation: `hkaSkeleton` vtable `+0x3DD5F00`, `hkaAnimatedSkeleton` `+0x3CA7F80`, `hkaDefaultAnimationControl` `+0x3CA8110`, `hkaBoneAttachment` `+0x3CAB110` (from RTTI) | `.rdata` | the probe finds skeleton objects by vtable |
| Havok Behavior: `hkbHandIkModifier`(+`Hand`), `hkbFootIkModifier`, `hkbLookAtModifier`, `hkbKeyframeBonesModifier`; behavior variables **`IsEnableRightHandIK`, `RightHandIKTargetPos`, `RightHandIKTargetAngle`** and the left ones (`+0x37FE308` on), and the script calls `SetBehaviorVariableF32/Int32` (`+0x378A9B8`) | strings | [guess] if the AC's graph has a hand-IK node bound to these, **the game's own IK could place the hands from data** (section 4) |
| Frame task order (a table at `+0x3B8EDD8`, name + id): … `ChrIns_PreBehavior`, `ChrBehavior`, `ChrIns_BehaviorSafe`, `ChrIns_PrePhysics`, `ChrIns_RagdollAnimPose`, `ChrIns_PartsRigit`, … `HavokWorldUpdate_Post`, `ChrIns_PostPhysics`, `WorldChrMan_PostPhysics`, **`ChrIns_UpdateDraw_Begin` (0x71), `ChrIns_UpdateDraw` (0x72), `ChrIns_UpdateDraw_End`**, … `MenuMan`, **`CameraStep`**, `DrawParamUpdate`, … | `+0x3B8F4D8` | the chr's draw pose is made **before** `CameraStep`, and both before the draw step (NATIVE-STEREO 1) |

### 2.3 Where the player AC lives [static unless tagged]
- **`WorldChrMan` instance pointer: `+0x4E0F598`** (2 703 code reads). Its creator allocates **0xAF00** bytes
  (`+0x126461B`), calls the constructor **`+0x9793D0`** (vtable `+0x383DAE8`), and stores the result at
  `+0xCCC30A`; the teardown at `+0x1264286` clears it. The reflection descriptor is `+0x4E0F5A8`.
- Its most-read field is **`+0xA5A0`** (246 of the reads we could pair; next `+0x6390`, `+0xA790`):
  [guess] the main player, as in the engine's other games. Check: `[[0x144E0F598]+0xA5A0]`'s vtable equals
  **`PlayerIns`' vtable `+0x38A9858`** (constructor near `+0xB62041`, descriptor `+0x4E13F18`).
- From the player to its model and skeleton: not fixed statically. The probe walks it (section 6) by
  vtables (`hkaSkeleton`, `hkaAnimatedSkeleton`) and by pose names at `+0x48`.

### 2.4 Where a pose can be set: the data route and the hook route
| Route | What | Exe bytes changed? | Risk |
|---|---|---|---|
| **D1 behavior variables** | write `IsEnable*HandIK`/`*HandIKTargetPos/Angle` on the player's behavior; the game solves | no | only if the AC's graph uses them [guess]; Havok's IK limits |
| **D2 the draw pose** | after `ChrIns_UpdateDraw`, before the draw step, overwrite the arm chain in each part's `m_drawPose` (render-only, Genkō Writer A) | no, **if** a timing point exists without a hook | the timing: a write from our own thread races the game thread (flicker); and attachments (weapons) may be resolved from the pose before our write |
| **D3 the located pose** | the same into `m_locatePose`/`m_animPose` after animation and aim (gameplay-visible: muzzles, hit boxes follow, Genkō Writer B) | no, same timing question | the next frame's blend may read it back (drift) |
| **H the timing point** | one foothold on the game thread between `ChrIns_UpdateDraw_End` and the draw step. **Share M2's** (NATIVE-STEREO P3: a debug-register break or one inline hook at the draw step) | the hook variant yes | Arxan stubs sit between game functions [static, NATIVE-STEREO 2]; a debug register changes no bytes |
| T an FD4 task of our own | register a task in the game's task queue after `ChrIns_UpdateDraw` by calling the game's own registration function | no (a call, not a patch) | [guess] the registration function is not found yet |

The write itself is always data (bone matrices or quaternions); only the moment needs a foothold. **Use the
same foothold as M2's camera write**, so the arms and the eyes come from the same game moment.

## 3. The head and the camera (question 3)

- The follow camera `ChrFollowCamACV` (`+0x37D2E78`, registered at `+0x1BD0C5`, used at `+0x6E069A`) can
  follow **a dummy point**: `camFollowDmypolyId`, `camFollowDmypolyCamDist`, `camFollowDmypolyCamOffsetX/Y`
  (`+0x37CECA8` on), and has `enableModelDistanceCull`, `enableObstacleFade`, `chrProxyPos` [static]. A model
  slot is named **`CameraDummy`** [static]. [guess] the head part (or `CameraDummy`) carries the dummy points
  the camera already uses: the eyes go to a head dummy point read from `CSFD4ModelItem.m_mdlDmypolyPose`
  (`+0x650`), or, failing that, the `Neck` bone plus a per-head offset measured live. The game can also compute
  a dummy point's world position itself (`ChrIns::CalcGetDmyPosSimd`, `+0x37E5E40`): callable from our code,
  no patch.
- **Fading near the camera:** `CamFadePlayerModelTargetAlpha`, `CamFadePlayerFadeDist` (the follow cam's
  debug, `+0x37CF54E`), `CameraFadeParam` (`+0x3B01158`), `CameraDitherFadeID`, and **separate**
  `DitherFade` / `ShadowDitherFade` constants (`+0x3E4F198`, `+0x3E4F1B0`) [static]: [guess] the camera fade
  is applied in the view and the shadow separately, which is the view-only hide we want, *if* it can act on
  the head part alone. `g_GX_DisableCameraFade` is a debug variable record at `.data +0x4D6EDF0` (name, type
  0x19, label "Disable CameraFade" `+0x3E41120`); its value's address is not in the file (0 there) [guess:
  filled at start].
- **Hiding the head in the view only:** the head is its own model (`Helmet` slot), so it can be hidden as a
  whole. Options, in order: (1) the camera fade with the camera inside the head, checked for which parts it
  fades (whole AC or per part); (2) a per-model display mask (`primDispMask_00..31` `+0x3A2CD48`,
  `DivisionDrawMask%d`, `LessDispMask&Depth`) set on the head's model so the main view skips it and shadows
  keep it [guess]; (3) Genkō's way: skip the head model's draws in the main view only, on the engine's CPU
  side (HEAD-SHADOW-PLAN 6) [Genkō]. **Never** collapse the head's bones: one pose feeds every pass, so the
  shadow loses it (Genkō HEAD-SHADOW-PLAN 2) [Genkō].

## 4. Equipment as the body (question 4)

The owner's idea, "the equipment the actual body pieces", is what the game already does: the equipped head,
core, arms and legs **are** the body, as part models on one skeleton.

| | (a) Pose the game's own AC | (b) Draw the parts over a proxy |
|---|---|---|
| Equipped parts | move by themselves (they follow the skeleton) | we read each part's mesh from the game's GPU buffers at run time and skin it ourselves |
| Weapons on the hands | follow if attachments are resolved after our write (D3), or are posed with it | must be drawn too |
| Lighting, shadows, depth, TAA/FSR | the game's | ours: no game depth, rough light (Genkō GADGET-RENDER-PLAN 0) |
| Native stereo | free: both eyes draw the same posed model | a second renderer per eye |
| Ships game files? | no | no (run-time only), but fragile |
| Genkō's verdict | shipped ("native arms", `NativeArms.h`) | retired (PROXY-BODY-PLAN: "not the path taken") |

**Recommendation: (a).** Order of tries: **D1** (the game's own hand IK by behavior variables, if the probe
finds them on the AC) → **D2** (render-only arm write into the parts' draw pose at the shared foothold) →
**D3** (the located pose, so muzzles and melee follow the hands) once D2 holds. (b) stays a fall-back only
if no write point survives Arxan, as DESIGN 7 already says.

Risks: **Arxan** (only the timing foothold touches code; the writes are data); **the animation overwriting
the pose** (write after `ChrIns_UpdateDraw`, check it held at the draw step, Genkō's "a value the mod writes
can be undone"); **the game's own aim** (look-at modules turn the arms toward the target; our write replaces
it in the view, while shots still leave from the game's aim until D3, which aim-cone targeting (M5b) keeps
close); **weapons attached by dummy points** (`…DmypolyToDmypolyAttachModifier_forParts`,
`m_drawPose_attachAnim`): if they resolve before our write they lag the hand by a frame or stay put; the
probe's first write checks this; **double buffers** (key by pose pointer and frame id, Genkō IK-BODY 8.7).

Genkō's lessons that carry over [Genkō]: pose the **finished world-space skeleton**, moving upper arm,
forearm and hand as rigid pieces with everything below them (`NativeArms.h`); calibrate the shoulder and
grip-to-wrist instead of assuming them (REVIEW-VRIK 2, 6); one transform for IK and render (REVIEW-VRIK-2);
weight 0 must be bit-identical to the game's pose; make it measurable (a numeric log, a world-space bone
overlay) before making it pretty.

## 5. The tank and the other legs (question 5)

- **Upper body: the same for all four.** Spine, clavicles, ArmJoints and neck are named without a leg type;
  the arm part decides the arm's bones and lengths, so **chain lengths are measured live per sortie** (from
  the pose), never constants.
- **What changes per leg type:** the hip and shoulder height (reverse-joint and tetrapod stand differently,
  tetrapods hover), so the eye height and the stage registration come from the live `Neck`/head point each
  frame; the lean budget (spine bend) may differ; legs stay the game's animation for all four (room scale
  moves the view within limits, as in Genkō, not the legs).
- **The tank:** a `TankCtrl` applies wheel and armour angles to the skeleton (`ApplySkeleton`,
  `TankArmorAngle`, `TankBaseParam`/`TankWheelParam`/`TankArmourParam`) [static]. VRIK leaves the lower body
  to it; the upper body is the same solve. A "different VRIK body" is only needed if the tank's torso
  pivots differently (e.g. a turret-like yaw): the probe compares `Pelvis`/`Spine1` motion between a biped
  and a tank turning on the spot before deciding.

## 6. The step plan for M3's VRIK part

Each step has a switch file, a log line per check, and a go/no-go. The coordinator runs the live tests.

### V1: read-only probe (`vrik_probe.txt`)
Built as `rubiconvr_body_probe.txt` with the eye anchor (steps 1-4b and 6): see [AC-EYES.md](AC-EYES.md).

At our Present hook (no exe code touched), once a second in a mission, and in a 3-frame burst on a key:
1. **Player:** `wcm = [0x144E0F598]`; `p = [wcm+0xA5A0]`; log both and `[p]` (vtable); go if it is
   `0x1438A9858`. If not, scan `wcm+0x0..0xAF00` for a pointer whose vtable is that and log the offset.
2. **Walk the player** (once per sortie): pointers in `p+0..0x2000` (two levels), logging each object's
   offset path, vtable RVA, and, where printable, its UTF-16 name at `+0x48`. Mark objects whose vtable is
   `hkaSkeleton` (`+0x3DD5F00`) or `hkaAnimatedSkeleton` (`+0x3CA7F80`), and pose objects named
   `…m_animPose`, `…m_locatePose`, `…locateAnimPose`, `…m_drawPose`.
3. **Bone list:** in each skeleton found, find the array of pointers to ASCII bone names (match the exe's
   names: `Neck`, `L_ArmJoint`, `Pelvis`); log count and all names once per sortie and leg type.
4. **Per frame:** the world (or model) positions of `Pelvis`, `Spine1`, `Neck`, both `Clavicle`s,
   `ArmJoint`s and the next two bones down each arm (elbow, hand [guess]), from the draw pose and from the
   located pose, next to camera 1's position (`[0x144E09E80]`, NATIVE-STEREO 2); the measured chain
   lengths; whether the two poses differ (who wrote last).
4b. **Hands and fingers:** below each arm chain's hand bone, log every child bone with its name, parent
   and rest length, so we know whether the AC's manipulators have finger joints (how many, how many
   segments each, and which way each joint closes). A weapon held in the hand shows where the grip is.
5. **Behavior variables:** whether the player's behavior holds `IsEnableRightHandIK`/`RightHandIKTargetPos`
   (search the behavior's variable-name list for the exe's strings) and their values.
6. **Head:** the `Helmet` slot's model and its dummy points from `m_mdlDmypolyPose` (`+0x650`), with ids,
   nearest to `Neck`.
7. **Per leg type:** the same in one sortie each with a biped, reverse-joint, tetrapod and tank AC.

Go: player found by vtable; the bone list with both arm chains; elbow/hand positions that move with the
game's aim; chain lengths steady to 1 mm over a minute; the head dummy point found. No-go on 1 → find the
player through the follow camera's target. No-go on 3 → identify the bones by geometry (Genkō BONE-MAP's
matcher).

### V2: the first write
Built with V4's arms as `rubiconvr_vrik.txt` (`probe`, `test raise`, `arms on`): see [VRIK-V1-BUILD.md](VRIK-V1-BUILD.md).

One test: the right forearm turned 30° about its hinge, written into the draw pose after
`ChrIns_UpdateDraw_End` at the shared M2 foothold (or, before that foothold exists, from our thread at
Present as a known-racy check). Log the written value and the value at the next draw step.
Go: the forearm and its **weapon** turn in the image every frame, no flicker, shadow matches, 10 minutes
without a crash. No-go: the weapon stays put (attachments resolve earlier: write the located pose, D3) or
flicker (the timing: needs the foothold or the other buffer).

### V3 and on
| Step | What | Go |
|---|---|---|
| V3 | D1 test if V1.5 found the variables: right hand IK on, target 50 cm ahead of the shoulder | hand reaches it; off restores |
| V4 | Both arms from the controllers (two-bone IK on clavicle-ArmJoint-elbow-hand, Genkō's `NativeArms` math with a hinge measured per arm part), weight fade in/out | 10 cm controller move = 10 cm hand move; weight 0 bit-identical |
| V5 | Eyes at the head dummy point + head tracking (M3 camera), head hidden in the view only (section 3) | no head in view, head in the shadow; eyes steady in boosts |
| V6 | Torso lean from the headset (spine yaw/bend, clamped), per leg type; tank checked last | no seams, legs untouched |
| V7 | D3 (gameplay-visible) so shots and melee leave from the posed arm | muzzle dummy point at the drawn muzzle |

Logic in pure headers with self-tests (the IK, the bone-name matcher, the chain-length check); the probe off
once its research is done.

## 6b. Hands and fingers: Genkō's hand contact, if the AC has fingers (the owner, 2026-12-21)

The owner: "I don't know if the mechs have actual hands and fingers, but if they do, we need to implement
the same finger and hand collisions that we did for Genko for this mod." V1's step 4b answers whether
they do. If the AC's hands carry finger joints, port Genkō's hand contact, our own MIT code (Genkō
`test/beta`, see `C:\Apps\tsushimavr`):
- `src/game/FingerPose.h`: each finger bends round what it touches, joint by joint, within the joint's
  limits; it gets ready from 20 cm away, stops at contact (a finger's thickness from the surface), and
  bends back past straight when the hand presses on something, as a real hand does; checked at 5
  points along each finger (`finger_pose_selftest`).
- `src/game/HandDepth.h`: the held weapon and the fingers drawn in the right depth order (a grip inside
  the fist, not over the fingers).
- The surfaces come from the same rays the body uses (ground, walls, other ACs). Scaled to an AC (metres,
  not centimetres): kTip, kRadius and kReady go up by the AC's hand size, measured from the bone list.
- Held weapons: the fingers close round the weapon's grip (the hold pose), and open when it's let go
  (M4's holsters).

If the hands have no finger joints (one rigid manipulator), the hand still gets contact: it stops at
surfaces instead of going through them (the same rays), and the weapon stays on it.

## 7. Open questions and risks

- `+0xA5A0` as the player, the pose names at `+0x48`, and the D1 variables are [guess] until V1.
- The timing foothold is shared with M2's second render: one Arxan test (NATIVE-STEREO P3) answers both.
- Cutscenes, the garage and menus: VRIK off (weight 0); the garage preview (`CSMenuPartsModelRend`) is not
  the player's chr [guess].
- Updates: every address above becomes a signature before code depends on it.

Sources: [Samurai Gamers, AC6 legs list](https://samurai-gamers.com/armored-core-6-fires-of-rubicon/legs-list/),
[Destructoid, all leg types](https://www.destructoid.com/all-leg-types-in-armored-core-6-ac6/),
[Sportskeeda, leg types](https://sportskeeda.com/esports/armored-core-6-mobility-guide-all-leg-types-explained-embargo-august-23-2023-8-30pm);
Genkō (MIT, same author): `docs/IK-BODY-DESIGN.md` 8, `BONE-MAP.md`, `PROXY-BODY-PLAN.md`,
`HEAD-SHADOW-PLAN.md` 2 and 6, `BODY-CULL-PLAN.md`, `REVIEW-VRIK.md`, `REVIEW-VRIK-2.md`,
`GADGET-RENDER-PLAN.md`, `src/game/NativeArms.h`.
