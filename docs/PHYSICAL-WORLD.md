# A physical world for the hands: research and design (2026-12-21)

The owner, 2026-12-21: "When we do the VRIK, I don't know if the mechs have actual hands and fingers, but if
they do, we need to implement the same finger and hand collisions that we did for Genko for this mod." Then:
"which also means we got to also make the world physical so that we can actually collide with it and rest
the hand or arm in it and the hand doesn't go through. So we also need a physical world, which you can look
at Genko for an example."

Docs only, no code. Rules as in [RE-NOTES.md](RE-NOTES.md) and [VRIK-BODIES.md](VRIK-BODIES.md): our own
read-only static reading of `armoredcore6.exe` 1.9.0.0 (no ASLR; `+X` is the RVA, the address is
`0x140000000 + X`), Python `-I` scans with pefile/capstone run outside the game folder, the game not run.
Method: strings (ASCII and UTF-16), MSVC RTTI (type descriptor → object locator → vtable), RIP-relative
references, `.pdata` function bounds, and plain disassembly of the first `.text` only (the second `.text`,
`+0x53CB000`, is Arxan's and was not read). Tags: **[static]** read from the exe here, **[Genkō]** from Genkō
(`C:\Apps\tsushimavr`, branch `test/beta`, our own MIT code, same author), **[public]** a cited page,
**[guess]** to confirm live. No other mod's code was read.

---

## 0. The short answer

- **Primary: the game's own physics world.** AC6 runs **Havok Physics 2019.1 (hknp)** [static]. A singleton,
  `CSHavokMan`, sits at **`[+0x4E210F8]`**; the game's own ray function **`+0x14ABC50`** takes
  **`[CSHavokMan]+0x78`** as its world, a filter number and two points, as character code calls it at
  `+0x735E2E`, `+0x73DAAA` and `+0x7960C0` [static]. Ask it from the game thread at the same point in the
  frame that M2 and M3 need anyway. This is **calling** game code, which changes no bytes. A read-only probe
  comes first (section 6).
- **Fallback: the depth buffer, plus the ground under the feet.** The per-eye depth we already track
  (`D32_FLOAT_S8X24`, reversed-Z) gives a contact test for anything in view. It needs no game code. The
  ground plane from the legs' contact catches the rest.
- **Genkō's hand carries over almost as it is** (`HandTouch.h`, `FingerPose.h`): spheres, rays from the
  last free place, contact planes, `Resolve`. Every length is scaled by the AC's hand length **L**,
  measured from the bone list (section 2). Its known faults get fixed here from the start: planes with an
  end, more points, a skin, the posed joints, and the invisible-wall filter.
- **One collision layer** (Genkō's 2026-12-14 design) for hands, held weapons and later melee (section 5).

## 1. What tells us where the world is (question 1)

### 1.1 What Genkō did, and what went wrong [Genkō]

| What | How | Lesson |
|---|---|---|
| The world | Called the game's own `Ray(world, start, end, filter, hit, normal, object, part, fraction)` (`GroundRay.cpp`), 1–2 µs a ray | Calling the game's ray works, and it is cheap |
| Which thread | The ray needs its thread's scratch memory (TLS). It only casts on the camera's thread, or on a thread where the game cast first (`RayWatch.h`). Bout 234: 12 minutes of "no rays" because the thread had none | **Only cast on a game thread that the engine has set up** |
| What stops a hand | `CastTouch`: entries with flag `0x2`, not Jin or what he carries. `CastHard`: entries without `0x2`/`0x200` (grass)/`0x4` (water), only hard surface types, up to 3 pass-throughs | The game's own filter flags, plus surface types, decide |
| The hand | Five spheres (wrist r 4 cm, knuckles r 3 at 9 cm, tip r 1.5 at 17 cm, two palm edges r 1.8 at 8.5 cm / ±3.6 cm), one ray each from its last free place, `kAhead` 8 cm; `Resolve` moves the hand without turning it; let go past 60 cm or 12 cm | Works; slides along walls, reaches round posts |
| The sword | Three rays straight down (ends and middle) give a landing plane (`NativeDrop.h`) | A few rays give a steady plane |

**What the owner found wrong** (Genkō `SURFACES-PLAN.md`, `RE-NOTES.md` "What hands do not stop at"):
1. **Stops in empty air** at big rocks and carriages: collision hulls bigger than the drawn mesh, and
   invisible blockers with `0x2` (surface Unspecified). The owner's rule: first keep the rays from hitting
   invisible walls.
2. **Sinking into flat things:** too few points (no thumb or outer fingertips), the target instead of the
   posed hand, contact older than 100 ms dropped, collision under the drawn floor.
3. **Ornaments not stopping the hand:** no collision shape, or too thin to meet a ray.
4. **Endless planes:** a plane from one face held the hand past that face's edge.

### 1.2 Candidates in AC6, ranked by Arxan risk

| | Candidate | Code touched | Arxan risk | Sees | Cost a frame |
|---|---|---|---|---|---|
| c | Own simple shapes (ground plane from the feet, own AC parts, a hangar box) | none | none | only what we model | < 5 µs CPU |
| b | Depth buffer, per eye | system D3D12 only (hooks we have) | none | only what the eye sees, the near side | one tiny compute pass, < 0.05 ms GPU; 1–2 frames late |
| a1 | Read the game's own per-frame results (floor and wall contacts, foot IK) | none, data reads | none | ground and walls touching the body only | < 5 µs |
| a2 | **Call the game's ray** (`+0x14ABC50`) or Havok's `castRay` (`+0x21AC7C0`) | none changed; we run game code | low for bytes; real risks are the thread, the step, and obfuscated code (below) | everything with collision, seen or not | ~36 rays, [guess] 2–5 µs each: 0.1–0.2 ms on the game thread |

**Is calling a game function acceptable?** Arxan's checks guard code bytes; a call changes none [guess,
as NATIVE-STEREO 2]. The risks are elsewhere:
- **The thread.** Havok keeps per-thread state (TLS). `castRay` reads a TLS slot itself (below). A call from
  our own thread may find none: Genkō's bout-234 failure. **Cast only on a game thread**, at the shared
  foothold.
- **The world being stepped.** Queries during the physics step race the solver. The foothold after
  `ChrIns_UpdateDraw_End` comes after `HavokWorldUpdate_Post` and `ChrIns_PostPhysics` in the frame task
  table (`+0x3B8EDD8`, VRIK-BODIES 2.2) [static]: the step is done by then.
- **Obfuscated code.** The game's ray body (`+0x14ABD60` on) is Arxan-transformed: stack shuffles,
  `cmovge`, `jmp [rsp-8]`, jumps into the second `.text` [static]. Running it is fine for bytes. Any hidden
  check in it would run on our call too. Havok's own `castRay` (`+0x21AC7C0`) is plain code [static].
- **No hook in the exe** in any case: `HookTarget.h` stays as it is.

### 1.3 What is in the exe [static]

| Fact | Where |
|---|---|
| Havok 2019.1: source path `…hk2019_1_0_r1\Source\Physics/Physics/Collide/…` | `+0x3E1D780` |
| `hknpWorld` RTTI; **vtable `+0x3E16828`** (also at offsets 0x18 `+0x3E16848`, 0x20 `+0x3E16AC8`) | type descriptor `+0x4DEC9B8` |
| **`hknpWorld::castRay`** (timer label `TtWorldCastRay` `+0x3E1AD80`): reads Havok's TLS slot (index at **`+0x4F5C8B4`**, through `TlsGetValue`), then calls the world's query dispatcher at **`world+0x4A0`**, vtable slot `+0x80` | `+0x21AC7C0`; `castShape` beside it at `+0x21AC850` (`TtWorldCastShape`) |
| Collectors: `hknpClosestHitCollector` `+0x3C759E8`, `hknpAnyHitCollector` `+0x3E18DB8`, `hknpAllHitsCollector` `+0x3E1AC58`, base `hknpCollisionQueryCollector` `+0x3C759B0`; dispatcher `hknpCollisionQueryDispatcher` `+0x3E19CE8` | vtables |
| Filters: `hknpCollisionFilter` `+0x3DF3A80`, `hknpGroupCollisionFilter` `+0x3E193B8` (configs `<5,5,5,16>` and `<6,5,5,16>` named at `+0x3D44C20`, `+0x3D71A30`), `hknpConstraintCollisionFilter` `+0x3E177E0` | vtables, strings |
| Also present: `hknpCharacterProxy` (`+0x3E0BCF0`), `hknpCharacterRigidBody` (`+0x3E18B78`), heightfield, compressed-mesh and particle collider shapes, `hknpBatchRaycastTask` | vtables, strings |
| **`CSHavokMan`**: instance pointer **`+0x4E210F8`** (1 525 reads); made by `+0x1682540` (0x228 bytes, constructor `+0x1465600`, vtable `+0x3AC2FA8`); reflection name set at `+0x1CFF65` and `+0x14655CA` | |
| **The game's ray**: `+0x14ABC50(physWorld, int filter, from, to, …7 more)` builds a closest-hit collector on its stack (constructor `+0x1471DE0`, game vtable `+0x3AC58C8`; destructor `+0x1472030`) and calls the core `+0x14ABD60` (checks `[physWorld+0x10]` first). Callers pass **`rcx = [[+0x4E210F8]+0x78]`** and filter numbers such as **1** (`+0x735E06`) and **0x4A** (`+0x73DAA1`) | 8 direct callers: `+0x735D40`, `+0x73D5B0`, `+0x795EC0`, `+0x86A470`, `+0x92ECD0`, `+0x145FD00`, `+0x14ABBE0`; siblings `+0x14AC120` (5 callers), `+0x14AC9E0` |
| `WorldHitMan` (reflection pointer `+0x4E14688`, name set at `+0xC251FA`); its module (`+0xC301F0`, `+0xC306C0`, `+0xC327B0`, `+0xC38CB0`) builds the same collector | |
| The characters' per-frame steps, profiler names: `ChrProxy`, `FootIK`, `HandIK`, **`Raycast(FootIK)`**, **`UpdateHitWall`**, **`UpdateHitFloor`**, `UpdateSupport` | `+0x3B4E578` on |
| `CSHitWallInfo`, `CSHitFloorInfo`, `CSChrPhysicsMapHitEvent`, `ChrCollisionFilter`/`MapCollisionFilter`/`FloorCollisionFilter`/`RoofCollisionFilter`, `GetMapHitRadius`, `GetChrHitRadius`, `IsHitWallCheckRay` | `+0x38238C0`, `+0x3823700`, `+0x381F8F0`, `+0x3820654` on, `+0x378B638`, `+0x378B780`, `+0x378E458` |
| Map collision ("hit") parts carry **`LoGroupNo, MidGroupNo, HiGroupNo, CollideFilterType`**; also `HitInsNum(Only CollideFilterType:Map)`, `CSWorldGeomHitIns`, `StaticHitIns` | `+0x38D0400` on, `+0x38D3158`, `+0x38CB618`, `+0x38C4268` |
| Materials: `CSHitMtrlMan`, `HitMtrlParam`, `ChrHitMaterialCheckParam`, `Game.Hit.IsEnableCheckHitMaterial` | `+0x386B9E0`, `+0x3B00118`, `+0x3B005D0`, `+0x3B58870` |
| No kill planes as walls: falling death is a step (`CSFallDeadStep::STEP_WarpPlayer`…), the area is `CSWorldMissionAreaAi`/`WorldMissionAreaRes` | `+0x3B8A3A8` on, `+0x37BDDE0`, `+0x38A2880` |
| The follow camera's own wall check: `enableCamHitWallRayCastStartFromChr`, `hitWallHeightBase` | `+0x37CD9E8`, `+0x37CD91E` |

**Not found statically:** the full argument list of `+0x14ABC50` (four outputs among the seven stack
arguments, [guess] hit point, normal, body and fraction as in Genkō's `Ray`); the filter numbers' meanings;
where `CSHitFloorInfo` lives on the player. The probe answers these.

### 1.4 Recommendation

**Primary: a2, the game's world, through the game's ray `+0x14ABC50`,** called on the game thread at the
shared foothold (M2 P3: a debug register or one inline hook at the draw step; VRIK-BODIES 2.4 H). It gives
the game's own filters (map, characters, floors). If the probe shows its obfuscated body misbehaves on our
call, use **Havok's `hknpWorld::castRay` (`+0x21AC7C0`)** with the game's collector built by
`+0x1471DE0`, on the same thread. Both sit behind one interface (section 5), so the switch is one line.

**Fallback: b + c.** Depth for what is in view, the ground plane from the feet for the rest. It needs no
game code and no foothold. It goes in first if P3 fails, and stays as the **invisible-wall check** either way
(section 4).

**Not a1 alone:** the floor and wall contacts of the AC's own body are a good ground check (and the probe's
reference, section 6), but the hands reach metres past the body.

## 2. Scale (question 2)

An AC is about 5–10 m tall [guess]. The AC's hand is not a human hand. So every Genkō length becomes a
fraction of **L**: the AC's hand length from the wrist joint to the end of the middle finger (or of the
manipulator, if it has no fingers), measured once per sortie from the bone list (VRIK V1, step 4b). Genkō's
hand is 17 cm to the fingertip point (`kAlong[2]`), so **s = L / 0.17 m**. An AC hand of L = 1.2 m [guess]
gives s ≈ 7.

| Genkō constant | Genkō value | As a fraction of L | At L = 1.2 m |
|---|---|---|---|
| `HandTouch::kRadius` wrist / knuckles / tip / palm edges | 4 / 3 / 1.5 / 1.8 cm | 0.235 / 0.176 / 0.088 / 0.106 L | 28 / 21 / 11 / 13 cm |
| `kAlong` knuckles / tip / palm edges | 9 / 17 / 8.5 cm | 0.53 / 1.0 / 0.5 L | 64 / 120 / 60 cm |
| `kAcross` palm edges | ±3.6 cm | ±0.212 L | ±25 cm |
| `kAhead` (a ray goes past its point) | 8 cm | 0.47 L | 56 cm |
| `kMost` (let go: offset from the player's hand) | 60 cm | 3.5 L | 4.2 m |
| `kRound` (let go when the shoulder-to-hand path is clear) | 12 cm | 0.71 L | 85 cm |
| `kJump` (a teleport) | 100 cm | 5.9 L, **and** at least 2 × the body's own move in one update | 7 m |
| `FingerPose::kTip` (last joint to fingertip) | 2 cm | measured: the last finger segment's length × 0.5 if the mesh's tip is not a bone, else 0.118 L | 14 cm |
| `FingerPose::kRadius` (a finger's thickness) | 0.8 cm | 0.4 × kTip | 6 cm |
| `kReady`, `kReadyTip` (fingers get ready) | 20 cm | 1.18 L | 1.4 m |
| `kSoon` (fingers react) | 2 cm | 0.118 L | 14 cm |
| `kPatch` (a surface is a patch, not an endless wall) | 3 cm | 0.18 L | 21 cm |
| Times: `kFade` 0.12 s, contact older than 100 ms, finger `kTime` 0.15 s | | **unchanged** (seconds) | |

Rules:
- **Lengths scale, times don't.** The player's hand moves at the player's speed; whatever scale M3 picks for
  the world, the AC's arm is the AC's size, so contact must be measured in the AC's units.
- **Free places in the AC's own frame.** An AC boosts at tens of m/s [guess]: up to half a metre a frame at
  90 Hz. Genkō kept the last free place in the world. Here it is kept relative to the AC's body and moved
  with it each frame, then cast from. A boost then never sweeps the hand through what the body already
  passed, and `kJump` checks the hand **relative to the body**.
- **Joint limits and finger counts** come from the probe (which way each joint closes, how many segments),
  never from Genkō's human tables (`kMostBend`, `kMostBack`) unless the AC's joints match.

## 3. Resting a hand or arm (question 3)

### 3.1 The shapes
- **The hand:** Genkō's five spheres **plus three** (thumb tip, index tip, little tip), as SURFACES-PLAN
  fix 2.3 asked. Points come from the **posed joints after the IK solve**, not the target (fix 3.2). With no
  finger bones: the five spheres on the manipulator's plates, placed from its bones.
- **The forearm:** a capsule from elbow to wrist, as three spheres (radius from the arm part's thickness,
  measured once from the probe as the nearest-surface distance; until then 0.3 L [guess]). The upper arm
  gets one sphere at the elbow; the shoulder is inside the core.
- **A skin:** every radius + a few cm (Genkō's `hand_touch.txt` "skin"), tuned live, so collision under the
  drawn surface does not show a sink.

### 3.2 The solve (per update, on the game thread)
1. Each point casts **one ray from its last free place** (in the AC's frame, section 2) to its new place,
   longer by its radius + `kAhead`. A hit gives a plane: point, normal, body, material, age.
2. **Planes have an end:** a plane holds only within `kPatch` of where it was found; past its edge the hand
   is free (SURFACES-PLAN fix 1c). Up to 15 planes.
3. `Resolve` (Genkō, unchanged): move the whole hand, without turning it, until every point is its radius
   from its planes; 3 rounds.
4. **The forearm** is resolved the same way, and its push is applied to the **elbow's pole** first; only
   if the elbow can't take it does it move the hand target. So resting the forearm on a ledge bends the
   elbow round it instead of shoving the hand away.
5. The corrected hand target goes to the arm IK (VRIK V4), which poses the arm. The posed joints are checked
   once more against the planes (no sink: SURFACES-PLAN 3.2).

### 3.3 No sinking, no jitter
- **Hold the last contact** when no new plane comes for a while (Genkō dropped it after 100 ms; here the
  offset is kept until a let-go rule fires).
- **Hysteresis:** a plane is made at contact (gap ≤ 0) and kept until the gap grows past 0.05 L; small ray
  misses on a flat surface don't free the hand for one frame.
- **Smooth corrections:** the offset changes at most 0.5 L per 100 ms when moving away from a surface;
  pushes into a surface apply at once (no sink).
- One cast set per game frame; the pose thread (if any) applies the same planes (`Apply`), as Genkō.

### 3.4 The player's real hand, and letting go
- **Genkō's choice:** no ghost; the drawn hand stays on the surface, the real hand goes on, and the
  controller buzzes on contact (`STATUS.md`). Keep that.
- **New for the AC:** the gap can be metres. If the offset passes 1.5 L for more than 0.3 s, show a faint
  outline (a ring of the hand's spheres) where the real hand is [guess, to try in play]. Off by default.
- **Let go when:** the real hand moves back out of the plane (gap > 0 along the normal); or the offset passes
  `kMost` (3.5 L); or past `kRound` (0.71 L) when the shoulder-to-hand path is clear; or a teleport. The
  drawn hand glides back over `kFade` (0.12 s).
- **Gameplay:** render-only at first (VRIK D2). The AC's own movement is never pushed by a resting hand.

## 4. Which surfaces stop the hand (question 4)

| Thing | Stops the hand? | How it is told apart |
|---|---|---|
| Map: ground, walls, rocks, buildings, edges | **yes** | filter numbers the game uses for its own map checks (e.g. the floor/wall steps); `CollideFilterType` of the map's hit part [static] |
| Destructible objects (crates, pipes) | yes, for now | as map; later melee may break them |
| **Other ACs**, MTs, big enemies | **yes** | characters' bodies, by filter; owner from the body (probe) |
| The player's own AC | **no** | collect all hits; drop bodies whose owner is the player (body ids learned once per sortie by the probe) |
| Enemies' weapons, held | no, at first | later a layer of its own (section 5, `EnemyHeld`) |
| Projectiles, missiles, lasers | no | not bodies, or fast; skipped by filter |
| Particles, smoke, coral, fire | no | `hknpParticlesCollider` and effects have no world body, or a particle filter |
| Water, kill heights | no | water by material; falling death is a step, not a wall [static] |
| **Invisible walls** | **no** | see below |

**The invisible-wall filter** (Genkō's first problem). Three checks, cheapest first:
1. **By filter and owner:** a hit part whose `CollideFilterType` or group is the one the probe finds only on
   blockers with no drawn model (`m_collisionFilter_forRuntime`, `+0x38BE6A0`, suggests a per-part runtime
   filter) [guess].
2. **By the depth buffer, in view:** a ray's hit that projects into an eye's view must lie within a few
   multiples of the skin of the depth at that pixel. If the depth says the surface is further away, nothing
   is drawn there: **an invisible wall, ignored**. Genkō had no such check; here the depth is free.
3. **Out of view:** trust the filter from 1. The mission area in AC6 is an area with a warning, not a
   wall [guess]: rays meet nothing there.

Also from Genkō: **hulls bigger than the drawn mesh** are caught by check 2 too (the depth is the drawn
surface). **Thin parts with no collision** (Genkō's ornaments) are a known limit of rays; the depth route
can catch them when in view.

## 5. The collision layer (question 5)

Genkō's 2026-12-14 design (`COLLISION-LAYER-AUDIT.md` 3): one collider per thing, built once from its def,
read by every layer; a registry of what is held or lying. Here the hands are first-class members, not an
add-on. Pure headers with self-tests, as Genkō; game code only in the query implementations.

```cpp
namespace rv::physical {

enum Layer : uint32_t { kWorld = 1, kOwnBody = 2, kPair = 4, kHits = 8, kGuard = 16, kEnemyHeld = 32, kAll = 63 };
enum class Material : uint8_t { Steel, Armour, Energy /* a pulse blade */, Unknown };

struct Piece {             // a capsule; a sphere when from == to
    float from[3], to[3];  // in the owner's frame, metres
    float radius;
    Material material = Material::Steel;
    bool edge = false;     // cuts (melee blades)
};

struct Collider {          // THE shape every layer reads
    Piece pieces[12]; int count = 0;
    uint32_t layers = kAll;
    float most = 0.0f;     // let go past this offset (kMost)
};

struct Hit { float at[3], normal[3], fraction; uint64_t body; int material; uint32_t filter; };

class WorldQuery {         // one interface, three answers
public:
    virtual bool CastRay(const float from[3], const float to[3], Hit* out) = 0;
    virtual ~WorldQuery() = default;
};
class GameRayQuery;        // +0x14ABC50 (or hknpWorld::castRay), on the game thread only
class DepthQuery;          // per-eye depth, last frame's readback
class ShapeQuery;          // own planes and boxes (ground from the feet, own AC parts)
class FilteredQuery;       // wraps one: drops own-AC bodies, particles, invisible walls (section 4)

Collider HandCollider(const ArmBones& arm, float skin);   // 8 spheres + forearm capsule, from L
Collider WeaponCollider(const HeldWeapon& w);             // M4: the held arm unit's barrel/blade, from its dummy points

class Contact {            // Genkō's HandTouch::Hand, scaled: planes with an end, hysteresis, Resolve
public:
    void Update(const Collider& c, const float frame[16], const float bodyFrame[16], float dt, WorldQuery& q);
    const float* offset() const;
};

struct Registry {          // filled once a frame, before any stop
    struct Entry { const Collider* collider; float frame[16]; int side; /* -1: lying */ };
    Entry held[4]; int heldCount = 0;   // two hands, two held weapons
};

}  // namespace rv::physical
```

- **Hands** register as two entries every frame. **Held weapons** (M4 holsters) add theirs; the pair layer
  stops two held things going through each other. **Melee** (M5c) reads the same pieces for its hits
  (`kHits`), and the game's melee action does the damage.
- The **fingers** (if the AC has them) are not colliders of their own: `FingerPose`'s solve reads the
  hand's planes, as in Genkō.

## 6. The probe plan (question 6)

Each step: a switch file, a log line per check, a go/no-go. Shares the VRIK V1 probe build.

### W0: read-only (`world_probe.txt`), at our Present hook, once a second in a mission
1. `hm = [0x144E210F8]`; log it and `[hm]` (go if `0x143AC2FA8`, CSHavokMan's vtable).
2. `pw = [hm+0x78]`; log `pw`, `[pw]`, and the pointers in `pw+0..0x200` whose vtable is `hknpWorld`
   (`0x143E16828`); expect one at `pw+0x10` [guess]. Then `[world+0x4A0]`'s vtable (go if it is the
   dispatcher `0x143E19CE8` or a subclass in `.rdata`).
3. Havok's TLS index `[0x144F5C8B4]`; on the Present thread, `TlsGetValue(index)`: null or not. This says
   whether that thread is a Havok thread (expect null: then only the foothold may cast).
4. The player (VRIK V1.1) and, in `p+0..0x2000`, objects holding a float height within 5 cm of the feet'
   bones' lowest point: [guess] `CSHitFloorInfo`. Log offset path and value: the **reference height**.
5. Nothing is called.

Go: `hm`, `pw` and the `hknpWorld` found in every mission; reference height steady while
standing. No-go on 1–2: find the world by scanning `.data` pointers for an object whose vtable is
`hknpWorld`.

### W1: the first call (needs the M2 P3 foothold)
At the foothold, once a second: **one ray straight down** from the AC's pelvis, 30 m, through `+0x14ABC50`
with filter 1 (the character callers' number). Log the hit, the normal, the body, the time it took, the
thread id, and W0.4's reference height.
**Go:** hit height within 5 cm of the reference on flat ground, normal within 5° of up; under 20 µs; 10
minutes of missions, menus and loading without a crash or a stutter. **No-go:** crash or a garbage hit →
`hknpWorld::castRay` (`+0x21AC7C0`) with the game's collector (`+0x1471DE0`/`+0x1472030`) on the same
thread; still no-go → the fallback (b + c).

### W2: filters and invisible walls
- Horizontal rays from the right hand's place, 10 m, at walls, rocks, buildings, another AC and open edges;
  each filter number seen in the exe's callers (1, 0x4A, and the variables at `+0x7960B9`); log body owner,
  filter info, material, and the **depth at the hit's pixel** in each eye.
- An "all hits" census along the same ray (collector `+0x3E1AC58`): every body met.
- **Go:** a filter that meets every drawn surface and not the player's AC; depth and ray agree within 0.2 L
  on drawn surfaces. Each disagreement is logged with its filter: that is the invisible-wall signature.

### W3 on
| Step | What | Go |
|---|---|---|
| H1 | Right hand only: 8 spheres, planes with an end, `Resolve`, render-only | palm rests on a wall and a rock: no sink, no jitter, 10 minutes |
| H2 | Both hands + forearms; buzz on contact | forearm on a ledge bends the elbow round it |
| H3 | Fingers (if V1 4b found them): `FingerPose` with the scaled constants | fingers bend round an edge and stop at it |
| H4 | Depth check against invisible walls on | no stops in empty air in a recorded bout |
| H5 | Fallback build (b + c) behind the same interface | the hand rests on the ground and walls in view |

## 7. Where it sits (question 7)

| Milestone | Physical-world work | Needs |
|---|---|---|
| M2 | W0 in the probe build; the depth per eye | the camera and depth per eye (NATIVE-STEREO P1, P7); **the P3 foothold** |
| M3 | VRIK V1 (bone list, L, fingers) → V4 arms → **H1–H4 hand contact** | V4's IK target, posed joints after the solve; the foothold for W1 |
| M4 | Held weapons register in the layer (pair layer: two held guns don't cross) | the holsters' held-weapon defs and dummy points |
| M5c | Physical melee reads the same colliders (`kHits`) | the game's melee action, triggered |

From stereo: per-eye depth and matrices (for H4 and the fallback), and the game-thread foothold. From VRIK:
the bone list and L, the hand's IK target as the place where contact corrects it, the posed joints.

## 8. Risks and open questions

- **The foothold decides the primary.** If P3 fails, the hands get the fallback (b + c): fine for resting
  on what is seen, blind behind the hand.
- **The depth's own hand:** the AC's hand is in the depth buffer itself. Sample just outside the hand's
  projected spheres, along the push direction [guess]; the probe measures how well that holds.
- **`+0x14ABC50`'s arguments** and the filter numbers are [guess] until W1/W2.
- **Thread and TLS:** never cast from our own threads; W0.3 checks.
- **Performance:** a cap on rays per frame (40); the hands are never allowed to drop the headset rate.
- **Updates:** every address above becomes a signature before code depends on it.

Sources: our own read of `armoredcore6.exe` 1.9.0.0 (method above). Genkō (MIT, same author, `test/beta`):
`docs/SURFACES-PLAN.md`, `docs/COLLISION-LAYER-AUDIT.md`, `docs/RE-NOTES.md` ("What hands do not stop at",
the ray filters), `docs/STATUS.md`, `src/game/HandTouch.h`, `FingerPose.h`, `HandDepth.h`, `BladeTouch.h`,
`WeaponCollide.h`, `GroundRay.h`/`.cpp`, `RayWatch.h`, `NativeDrop.h`. Rubicon: [DESIGN.md](DESIGN.md) 5e
and 6, [VRIK-BODIES.md](VRIK-BODIES.md) 2, 6, 6b, [NATIVE-STEREO-RESEARCH.md](NATIVE-STEREO-RESEARCH.md)
1, 2, P3, `src/render/HookTarget.h`.
