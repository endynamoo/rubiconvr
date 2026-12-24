// The shots' thread (aim/ShotAim.h, docs/SHOT-AIM.md): the switch file, the shots, the writer's ticks and the log.
// The decisions are pure and tested (shot_aim_selftest): the switch file (AimConfig.h), the maths (AimMath.h), the
// writer (AimSlots.h), the judging (AimProbe.h) and the game's objects (bridge/AimObjects.h).
//
// The thread wakes every 2 ms while a word is on, every 250 ms otherwise. A wake is some twenty small guarded
// reads; the bullet manager's pool is looked through only at a shot. Below normal priority while it only looks,
// normal while it writes (a late write is a shot along an old ray).
#include "aim/ShotAim.h"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

#include "aim/AimConfig.h"
#include "aim/AimMath.h"
#include "aim/AimProbe.h"
#include "aim/AimSlots.h"
#include "aim/AimTargets.h"
#include "aim/BulletSteer.h"
#include "aim/ShoulderAssist.h"
#include "aim/HandRay.h"
#include "aim/ReticleRay.h"
#include "blade/BladeWeapon.h"
#include "body/AcLayout.h"
#include "body/BodyFind.h"
#include "body/CamRig.h"
#include "body/Vrik.h"
#include "bridge/AimObjects.h"
#include "bridge/Bridge.h"
#include "bridge/LifeObjects.h"
#include "bridge/ModelPoints.h"
#include "bridge/Objects.h"
#include "bridge/ShoulderWeapon.h"
#include "carry/Carry.h"
#include "common/Log.h"
#include "common/Switches.h"
#include "input/PadSnapshot.h"
#include "render/CamWrite.h"
#include "xr/XrInput.h"
#include "xr/XrStereo.h"
#include "xr/XrUi.h"

namespace rv::shots {
namespace {

namespace layout = bridge::layout;
using aim::LatestRay;
using bridge::Memory;

std::atomic<bool> g_started{false};
std::wstring g_dir;

// ---- The thread's own state ----------------------------------------------------------------------------------

Config g_cfg;
std::string g_text;
bool g_hadFile = false;

SlotWriter g_writer;
SlotStats g_slots;
const char* g_why[bridge::kSlots] = {"", "", "", ""};  // why a slot's matrix is not held

uint64_t g_module = 0;            // the shoot module the counters below belong to
int32_t g_counts[bridge::kSlots] = {};
uint32_t g_fired[bridge::kSlots] = {};  // this second

// The AC as of this wake.
struct Look {
    uint64_t player = 0;
    bool gate = false;
    bool havePos = false;
    V3 pos{};                 // the AC's place: the physics module's (PlayerIns' own +0x5F0 is the target's when locked)
    bool havePlace = false;   // and its rotation: together they carry the model
    V3 acPos{};
    stereo::Quat acRot{};
    bool haveBone[2] = {};
    body::Xf bone[2];         // the weapon bones as they stand in the pose now, world space
    bool haveCam = false, haveView = false;
    V3 camPos{}, camFwd{}, viewFwd{};
};
Look g_look;

body::Layout g_layout;
uint32_t g_layoutGen = 0;
int g_weaponBone[2] = {-1, -1};

// The muzzle in each weapon bone's frame, from the last shots.
std::deque<V3> g_muzzles[2];
// The shoulders' muzzles in the AC's frame, from the last shot the game aimed itself (no bone of theirs is known).
struct ShoulderMuzzle {
    bool known = false;
    V3 at{};
    uint64_t row = 0;  // the weapon it is of
    bool up = false;   // that shot left steeply: a launcher that fires upward
};
ShoulderMuzzle g_shoulder[2];
bridge::ShoulderWeapon g_weapon[2];  // the shoulders' weapons as of this wake; no row: none, or not read
bridge::ShoulderWeapon g_weaponSaid[2];  // as last logged

// The player's line of sight through the reticle, as of this wake (`shoulder reticle`).
struct Sight {
    bool have = false, panel = false;
    SightRay ray;
    const char* why = "";
};
Sight g_sight;
ReticleAim g_reticle[2];  // where each shoulder was last sent

// `assist` for a shoulder (aim/ShoulderAssist.h).
struct ShoulderHelp {
    ShoulderHand hand;
    ShoulderOut out;          // of what was written last
    // This second: shots at the enemy at the reticle, at the lock's target, at the reticle; the rest were the game's.
    uint32_t enemy = 0, lock = 0, reticle = 0;
    float bentDeg = 0, mostDeg = 0;
    uint64_t apOf = 0;
    int ap = -1;
};
ShoulderHelp g_shoulderHelp[2];
SteadyRow g_row[2];       // the weapon of each shoulder
ShellBook g_shells[2];    // how fast its shells fly

// `assist` (aim/AimAssist.h): the enemies, and what each arm's gun is helped with as of this wake.
struct ArmHelp {
    bool gun = false;         // a gun, or a weapon that was never read; a melee weapon and a shield get no help
    AssistHand hand;
    SpeedBook speed;
    Bend bend;                // of what was written last
    ShoulderHand look;        // `arms reticle`: the help by the line of sight, as a shoulder's
    bool muzzle = true;       // the help is given at the muzzle; else on the bullet's way, or not at all (`bend`)
    uint64_t lock = 0;
    // This second.
    uint32_t bent = 0;
    float bentDeg = 0, mostDeg = 0;
    uint64_t apOf = 0;
    int ap = -1;
};
bool g_helping = false;
EnemyBook g_book;
const std::vector<AssistEnemy>* g_enemies = nullptr;  // g_book's
ArmHelp g_help[2];
// `bend flight` (aim/BulletSteer.h): the arms' bullets on their way. This second's numbers.
BulletSteer g_steer;
FlightStats g_flown;
const char* g_steerSaid[2] = {"", ""};  // why a hand's shots are bent at the muzzle after all, as last logged

blade::WeaponReader g_armReader;
uint64_t g_armsRead = 0;

// One shot being followed.
struct Pending {
    uint32_t number = 0;
    uint64_t at = 0;
    Shot shot;
    Look look;
    HandRay ray{};
    bool haveRay = false;
    Sight sight;
    uint64_t weaponRow = 0, shellRow = 0;  // a shoulder's: its weapon's, and the one this shot left with
    int weaponId = 0;        // an arm's, for its bullets' speed
    uint8_t lt = 0, rt = 0;
    uint16_t buttons = 0;
    uint64_t lock = 0;
    bool lockSide = false;
    int32_t launch = -2;          // the slot's launch type; -1: the weapon's own; -2: not read
    uint8_t aimFlags = 0;
    float written[12] = {};
    bool haveWritten = false;
    bool haveSolved = false;
    body::Xf solved, games;       // the weapon bone in our answer and in the game's own pose
    bool haveEmitter = false;
    bridge::Bullets::Emitter emitter;
    bool ownerKnown = false;
    uint64_t bullet = 0, bulletHandle = 0, bulletAt = 0;
    V3 bulletFrom{}, bulletNow{};
    uint64_t bulletSeen = 0;
    std::vector<uint8_t> bulletBytes;
};
std::vector<Pending> g_pending;
uint32_t g_shots = 0, g_shotLines = 0, g_shotLinesCut = 0;
SlotTally g_tally[bridge::kSlots];
FlightScan g_flight(layout::kBulletSize);
vrik::Solution g_solution;  // 63 KB: the thread's, not its stack's

// The emitters as last looked at: a shot's is the one that is new, or was filled again.
struct SeenEmitter {
    uint32_t id = 0;
    uint32_t made = 0;
    float dir[3] = {};
};
std::vector<SeenEmitter> g_seen;

struct Block {
    std::string name;
    uint64_t address = 0;
    size_t bytes = 0;
};
std::vector<Block> g_blocks;
uint64_t g_blocksFor = 0;
std::vector<float> g_floats;
std::vector<uint8_t> g_blockBytes;
RayScan g_rays;

// ---- Small things ---------------------------------------------------------------------------------------------

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    dir.resize(slash == std::wstring::npos ? 0 : slash + 1);
    return dir;
}

bool ReadText(std::string* out) { return switches::Read(g_dir + kFile, out); }

std::string Degrees(float v) {
    if (v < 0) return "-";
    char s[24];
    std::snprintf(s, sizeof(s), "%.1f", v);
    return s;
}

void ResetProbe() {
    g_pending.clear();
    g_seen.clear();
    for (SlotTally& t : g_tally) t = SlotTally{};
    g_flight = FlightScan(layout::kBulletSize);
    g_muzzles[0].clear();
    g_muzzles[1].clear();
    g_shoulder[0] = g_shoulder[1] = ShoulderMuzzle{};
    g_blocks.clear();
    g_blocksFor = 0;
    g_rays.Resize(0);
    g_shots = 0;
}

void PollFile() {
    std::string text;
    const bool has = ReadText(&text);
    if (has == g_hadFile && text == g_text) return;
    const bool was = g_cfg.Any(), probed = g_cfg.probe;
    g_hadFile = has;
    g_text = text;
    const ConfigParse p = has ? ParseConfig(text) : ConfigParse{};
    g_cfg = p.config;
    if (!has) {
        if (was) Log("aim: %ls is gone: off (what was written is put back)", kFile);
    } else {
        Log("aim: %ls: %s%s%s", kFile, p.notes.c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str());
    }
    if (g_cfg.probe && !probed) {
        ResetProbe();
        if (!bridge::Has(bridge::Feature::ShotRead))
            Log("aim: the bridge's shot read is OFF (rubiconvr_bridge_status.txt says why): shots are counted, not followed");
        Log("aim: PROBE on (read-only): stand still, look one way, point each gun another way, fire R five times, then L "
            "five times, then each shoulder; one 'aim: shot' line per shot, 'aim: so far' every 5 s");
    }
    if (g_cfg.Shoulders() && !g_cfg.probe && !bridge::Has(bridge::Feature::ShotRead))
        Log("aim: the bridge's shot read is OFF (rubiconvr_bridge_status.txt says why): the shoulders' muzzles stay unknown and the game aims them");
    if (g_cfg.Slots() && !bridge::Has(bridge::Feature::AimWrite))
        Log("aim: the bridge's aim write is OFF (rubiconvr_bridge_status.txt says why): nothing is written");
    SetThreadPriority(GetCurrentThread(), g_cfg.Slots() ? THREAD_PRIORITY_NORMAL : THREAD_PRIORITY_BELOW_NORMAL);
}

// ---- The AC now -------------------------------------------------------------------------------------------------

void RefreshLayout() {
    if (acEyes::LayoutGeneration() == g_layoutGen) return;
    g_layoutGen = acEyes::CopyLayout(&g_layout);
    g_weaponBone[0] = g_layout.skeleton.Find("L_Weapon_00");
    g_weaponBone[1] = g_layout.skeleton.Find("R_Weapon_00");
}

// The weapon bones out of the pose's model array, as the vrik module reads it.
void ReadBones(Memory& m, Look* k) {
    const body::Layout& L = g_layout;
    if (!k->havePlace || !L.ok || !L.hasPose || L.player != k->player || L.rep != body::BoneRep::Qs || L.countIsEnd ||
        L.space == body::PoseSpace::Unknown)
        return;
    uint64_t owner = 0;
    if (!body::FollowPath(m, L.player, L.poseOwner, &owner)) return;
    body::HkArray a;
    const uint32_t off = L.space == body::PoseSpace::Hierarchical ? L.arrayOff : L.arrayOff + 0x10;
    if (!m.Read(static_cast<uintptr_t>(owner + off), &a) || !bridge::PlausiblePointer(a.data) || a.size != L.skeleton.Count()) return;
    for (int side = 0; side < 2; ++side) {
        const int b = g_weaponBone[side];
        if (b < 0 || b >= a.size) continue;
        uint8_t bytes[body::kQsSize];
        if (!m.ReadBytes(static_cast<uintptr_t>(a.data + static_cast<uint64_t>(b) * body::kQsSize), bytes, sizeof(bytes))) continue;
        const body::Qs q = body::LoadQs(bytes);
        if (!body::PlausibleQs(q)) continue;
        k->bone[side] = BoneInWorld(q, k->acRot, k->acPos);
        k->haveBone[side] = true;
    }
}

bool CameraPose(const float w[16], V3* pos, V3* fwd) {
    const V3 f{w[8], w[9], w[10]}, p{w[12], w[13], w[14]};
    if (!Finite(p) || std::fabs(Len(f) - 1) > 0.02f) return false;
    *pos = p;
    *fwd = f;
    return true;
}

// `full`: with the bones and the cameras (the probe, the test ray).
void TakeLook(Memory& m, const bridge::AddressTable& t, bool full) {
    Look k;
    k.gate = camwrite::AcEyesOn();
    const bridge::Player player = bridge::Player::Find(m, t);
    if (player.Valid()) {
        k.player = player.Address();
        acplace::RigRead rig;
        if (acplace::ReadRig(m, t.Get(bridge::Addr::WorldChrMan), t.Get(bridge::Addr::WorldChrManVtable),
                             t.Get(bridge::Addr::PlayerInsVtable), 0, &rig) == acplace::RigFail::None &&
            rig.chrIsPlayer) {
            k.havePos = true;
            k.pos = k.acPos = {rig.place.pos.x, rig.place.pos.y, rig.place.pos.z};
            k.havePlace = rig.place.hasRot;
            if (k.havePlace) k.acRot = {rig.place.rot[0], rig.place.rot[1], rig.place.rot[2], rig.place.rot[3]};
        }
    }
    if (full && k.player) {
        RefreshLayout();
        ReadBones(m, &k);
        float w[16];
        V3 unused;
        const bridge::ChrCam cam = bridge::ChrCam::Find(m, t);
        k.haveCam = cam.World(w) && CameraPose(w, &k.camPos, &k.camFwd);
        const bridge::Camera view = bridge::CameraManager::Find(m, t).At(0);
        k.haveView = view.World(w) && CameraPose(w, &unused, &k.viewFwd);
    }
    g_look = k;
}

// ---- The help -----------------------------------------------------------------------------------------------------

double Seconds() {
    static const double each = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return 1.0 / static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER n;
    QueryPerformanceCounter(&n);
    return static_cast<double>(n.QuadPart) * each;
}

void LookForEnemies(Memory& m, const bridge::AddressTable& t, uint64_t now) {
    const bool on = g_cfg.Assists() && g_look.gate && g_look.player && g_look.havePos && bridge::Has(bridge::Feature::TargetRead);
    if (!on) {
        if (g_helping) {
            g_book.Reset();
            for (ArmHelp& h : g_help) h = ArmHelp{};
            for (ShoulderHelp& h : g_shoulderHelp) h = ShoulderHelp{};
            g_armReader.Reset();
        }
        g_helping = false;
        g_enemies = nullptr;
        return;
    }
    if (!g_helping || now - g_armsRead >= 250) {
        g_armsRead = now;
        blade::ArmWeapon w[blade::kArms];
        g_armReader.Read(m, t, g_look.player, w);
        for (int side = 0; side < 2; ++side) {
            const blade::ArmWeapon& a = w[side];
            ArmHelp& h = g_help[side];
            if (a.read) {
                h.gun = !a.empty && !a.melee && a.type != blade::kShieldType && a.type != blade::kShieldType2;
                h.speed.Weapon(h.gun ? a.id : 0);
            } else if (!g_helping) {
                h.gun = true;  // (later on, a look that failed leaves what is known)
            }
        }
    }
    uint64_t lock[2] = {}, common = 0;
    for (int side = 0; side < 2; ++side) {
        bool own = false;
        if (!bridge::LockTarget(m, g_look.player, side, &lock[side], &own)) lock[side] = 0;
        else if (!own) common = lock[side];
        g_help[side].lock = lock[side];
    }
    g_helping = true;
    g_enemies = &g_book.Look(m, t, g_look.player, g_look.pos, lock, g_cfg.assist.rangeM, now, Seconds(), common);
    if (const bridge::Target* g = g_book.Learned())
        for (const AssistEnemy& e : *g_enemies)
            if (e.handle == g->handle)
                Log("aim: assist: the lock aims %.1f m over the place of enemies like %08X (class +0x%X, AP %d, body %.1f m round, %.1f high): so do we", e.body.up,
                    static_cast<unsigned>(g->handle), g->classRva, g->apMost, g->radius, g->height);
}

bool FlightWanted() { return g_cfg.bend == BendBy::Flight && bridge::Has(bridge::Feature::ShotRead) && bridge::Has(bridge::Feature::ShotWrite); }

// The shot of an arm's gun, bent onto an enemy close to the hand's ray; with `bend flight` it leaves along the barrel, and the help waits for the bullet.
void Help(int side, SlotAim* a) {
    ArmHelp& h = g_help[side];
    if (!g_helping || !g_enemies || !h.gun || !g_cfg.slot[side]) {
        h.hand.Reset();
        return;
    }
    h.bend = h.hand.Step(a->origin, a->at, g_enemies->data(), static_cast<int>(g_enemies->size()), h.lock, h.speed.Speed(), g_cfg.assist);
    h.muzzle = g_cfg.bend == BendBy::Muzzle || (g_cfg.bend == BendBy::Flight && !(FlightWanted() && g_steer.Can(side)));
    if (h.bend.help && h.muzzle) a->at = h.bend.dir;
}

// What an arm's slot was given: remembered for the bullets that come of it.
void Remember(int side, const float matrix[12], uint64_t now) {
    const ArmHelp& h = g_help[side];
    FlightGoal goal;
    if (g_helping && g_enemies && h.gun)
        for (const AssistEnemy& e : *g_enemies)
            if (e.handle == h.hand.Held()) goal = GoalOf(ShotOrigin(matrix), ShotDir(matrix), e, h.speed.Speed(), g_cfg.assist);
    g_steer.Weapon(side, h.speed.Id());
    g_steer.Aimed(side, ShotOrigin(matrix), ShotDir(matrix), goal, now);
}

// The arms' bullets that are on their way: one turn each for every frame they flew.
void SteerBullets(Memory& m, const bridge::AddressTable& t, uint64_t now) {
    uint64_t me = 0;
    if (!g_cfg.Follows() || !g_helping || !g_enemies || !bridge::Has(bridge::Feature::ShotRead) ||
        !m.Read(static_cast<uintptr_t>(g_look.player + layout::kInsHandle), &me) || (g_steer.Following() && bridge::ReadLife(m, g_look.player).Down())) {
        g_steer.Reset();
        return;
    }
    g_steer.Tick(bridge::LiveBullets::Find(m, t), me, g_enemies->data(), static_cast<int>(g_enemies->size()), now, FlightWanted(), &g_flown);
}

// A gun whose bullets' speed is not known yet: its next shot is followed, `probe` or not.
bool WantsSpeed(int slot) {
    if (!g_helping || !g_cfg.Assists(slot) || !bridge::Has(bridge::Feature::ShotRead)) return false;
    return bridge::IsArmSlot(slot) ? g_help[slot].gun && g_help[slot].speed.Wants() : g_shells[slot & 1].Wants(g_weapon[slot & 1].row);
}

// ---- The writer ---------------------------------------------------------------------------------------------------

constexpr float kUpDeg = 40;  // no lock turns a barrel this far up (run63's limits: 20 deg)

// The muzzle in the weapon bone's frame, the middle of the last shots', per axis.
bool KnownMuzzle(int side, V3* out) {
    const std::deque<V3>& d = g_muzzles[side];
    if (d.empty()) return false;
    std::vector<float> v[3];
    for (V3 p : d) {
        v[0].push_back(p.x);
        v[1].push_back(p.y);
        v[2].push_back(p.z);
    }
    for (auto& a : v) std::nth_element(a.begin(), a.begin() + a.size() / 2, a.end());
    const size_t mid = d.size() / 2;
    *out = {v[0][mid], v[1][mid], v[2][mid]};
    return true;
}

// `test N`: from the weapon's muzzle, N degrees up, ahead of the view. An arm whose muzzle is not known yet fires
// from its weapon bone; a shoulder has none, so it waits for one shot of the game's own.
bool TestAim(int slot, uint64_t now, SlotAim* a, const char** why) {
    const Look& k = g_look;
    const int side = slot & 1;
    *why = "the weapon bone or the camera is not read";
    if (!(k.haveCam || k.haveView)) return false;
    if (bridge::IsArmSlot(slot)) {
        if (!k.haveBone[side]) return false;
        V3 muzzle{};
        KnownMuzzle(side, &muzzle);
        a->origin = body::Apply(k.bone[side], muzzle);
    } else {
        *why = "its muzzle is not known yet: its next shot is the game's, and shows it";
        if (!k.havePlace || !g_shoulder[side].known) return false;
        a->origin = k.acPos + camwrite::RotateV(k.acRot, g_shoulder[side].at);
    }
    a->valid = true;
    a->point = false;
    a->at = Raised(k.haveCam ? k.camFwd : k.viewFwd, g_cfg.testDeg);
    a->tickMs = now;
    return true;
}

// The line of sight through the reticle of the image on the screen now, from the camera that drew it.
void TakeSight() {
    g_sight = Sight{};
    const stereo::aer::Tag tag = camwrite::TagPresentBack(0);
    if (!tag.Usable() || !tag.native) {
        g_sight.why = "no picture of ours to find the reticle in (native stereo's `eyes`)";
        return;
    }
    DrawnEyes e;
    std::memcpy(e.world.f, tag.world, sizeof(e.world.f));
    e.shift = tag.shift;
    e.left = tag.view;
    ui::HudPlace hud;
    stereo::HeadSnapshot head;
    g_sight.panel = xrui::HudPlaceNow(&hud) && xrstereo::ReadPose(&head) && head.valid;
    g_sight.have = g_sight.panel ? PanelRay(e, head.head.p, hud, kReticleU, kReticleV, &g_sight.ray)
                                 : PictureRay(e, kReticleU, kReticleV, &g_sight.ray);
    if (!g_sight.have) g_sight.why = "no line of sight through the reticle";
}

// The model looks along -Z (body/VrikFrame.h).
V3 AcFront(const Look& k) { return camwrite::RotateV(k.acRot, {0, 0, -1}); }

bool MuzzleKnown(int side) { return g_shoulder[side].known && g_weapon[side].row && g_shoulder[side].row == g_row[side].Row(); }
// Known, or good enough to shoot from: only for a weapon that is known to launch along its barrel.
V3 MuzzleOf(int side) { return MuzzleKnown(side) ? g_shoulder[side].at : GuessedMuzzle(side); }

// `assist` for a shoulder: true when it decides, `ours` then says whether the slot is ours.
bool HelpShoulder(int side, uint64_t lock, uint64_t now, SlotAim* a, const char** why, bool* ours) {
    ShoulderHelp& h = g_shoulderHelp[side];
    const Look& k = g_look;
    if (!g_helping || !g_enemies || !g_cfg.Assists(2 + side) || !g_sight.have || !k.havePlace || (!MuzzleKnown(side) && g_weapon[side].assumed)) {
        h.hand.Reset();
        return false;
    }
    ShoulderIn in;
    in.sight = g_sight.ray;
    in.muzzle = k.acPos + camwrite::RotateV(k.acRot, MuzzleOf(side));
    in.front = AcFront(k);
    in.enemies = g_enemies->data();
    in.count = static_cast<int>(g_enemies->size());
    in.lock = lock;
    in.speed = g_shells[side].Speed(g_weapon[side].row);
    if (!(in.speed > 0)) in.speed = g_shells[side].Speed(g_row[side].Row());
    in.learning = WantsSpeed(2 + side);
    if (g_cfg.armsLook) in.lock = LockWhenLooking(lock, in.speed, in.learning);   // without motion controls
    if (in.lock && in.learning) bridge::TurnLimits(bridge::Mem(), bridge::Table(), k.player, 2 + side, &in.gameYaw, &in.gamePitch);
    h.out = h.hand.Step(in, g_cfg.assist, g_cfg.shoulderLead, g_cfg.reticle);
    *why = h.out.why;
    *ours = h.out.to != ShoulderTo::Game;
    if (*ours) {
        g_reticle[side] = h.out.aim;
        *a = {true, true, in.muzzle, h.out.aim.point, now};
    }
    return true;
}

// A shoulder's shot to where the reticle is seen; the game keeps what it does better, or what we do not know.
bool ShoulderAim(int slot, uint64_t now, SlotAim* a, const char** why) {
    const int side = slot & 1;
    const Look& k = g_look;
    uint64_t lock = 0;
    bool own = false;
    *why = "no weapon there, or it is not read";
    if (!g_weapon[side].row) return false;
    const bool locked = bridge::LockTarget(bridge::Mem(), k.player, slot, &lock, &own);
    *why = "it launches straight up: the game's";
    if (g_weapon[side].launch == bridge::kLaunchUp) return false;
    // The one mistake an assumed launch could make: the game's own shot, which showed the muzzle, showed that too.
    *why = "its last shot went up, and how it launches is not read: the game's";
    if (g_weapon[side].assumed && MuzzleKnown(side) && g_shoulder[side].up) return false;
    *why = "it launches in a way of its own: the game's";
    if (g_weapon[side].launch != bridge::kLaunchBarrelTurned && g_weapon[side].launch != bridge::kLaunchLook) return false;
    if (bool ours = false; HelpShoulder(side, locked ? lock : 0, now, a, why, &ours)) return ours;
    *why = "a target is locked: the game aims at it";
    if (locked && !g_cfg.armsLook) return false;
    *why = "its muzzle is not known yet: its next shot is the game's, and shows it";
    if (!k.havePlace || !MuzzleKnown(side)) return false;
    *why = g_sight.why;
    if (!g_sight.have) return false;
    // Nobody measures how far the line of sight reaches yet: 0, the file's distance.
    const V3 muzzle = k.acPos + camwrite::RotateV(k.acRot, g_shoulder[side].at);
    *why = "the reticle is straight behind the AC";
    if (!AimAtReticle(g_sight.ray, muzzle, AcFront(k), 0, g_cfg.reticle, &g_reticle[side])) return false;
    *a = {true, true, muzzle, g_reticle[side].point, now};
    return true;
}

// `arms reticle`: an arm's shot to where the player looks, with a shoulder's help (aim/ShoulderAssist.h). The game moves the arm; the shot starts at
// the muzzle of the gun as it stands there.
constexpr float kMuzzleAhead = 3.6f;  // m along the barrel from the weapon bone, until a shot of the game's has shown it (body/VrikPlan.h `muzzle`)
bool ArmByLook(int side, uint64_t now, SlotAim* a, const char** why) {
    const Look& k = g_look;
    ArmHelp& arm = g_help[side];
    *why = "no gun in that hand (a sword, a shield, nothing): the game's";
    if (g_helping && !arm.gun) return arm.look.Reset(), false;
    *why = "the weapon bone or the AC's place is not read: the game's";
    if (!k.haveBone[side] || !k.havePlace) return arm.look.Reset(), false;
    *why = g_sight.why;
    if (!g_sight.have) return arm.look.Reset(), false;
    V3 at{};
    const V3 muzzle = KnownMuzzle(side, &at) ? body::Apply(k.bone[side], at) : k.bone[side].t + AxisInWorld(k.bone[side], aim::BarrelAxisOf(side)) * kMuzzleAhead;
    uint64_t lock = 0;
    bool own = false;
    const bool locked = bridge::LockTarget(bridge::Mem(), k.player, side, &lock, &own);
    if (g_helping && g_enemies && g_cfg.Assists(side)) {
        ShoulderIn in;
        in.sight = g_sight.ray;
        in.muzzle = muzzle;
        in.front = AcFront(k);
        in.enemies = g_enemies->data();
        in.count = static_cast<int>(g_enemies->size());
        in.speed = arm.speed.Speed();
        in.learning = WantsSpeed(side);
        in.lock = LockWhenLooking(locked ? lock : 0, in.speed, in.learning);
        if (in.lock && in.learning) bridge::TurnLimits(bridge::Mem(), bridge::Table(), k.player, side, &in.gameYaw, &in.gamePitch);
        const ShoulderOut o = arm.look.Step(in, g_cfg.assist, true, g_cfg.reticle);  // led: nobody leads with the head
        *why = o.why;
        if (o.to == ShoulderTo::Game) return false;
        *a = {true, true, muzzle, o.aim.point, now};
        return true;
    }
    arm.look.Reset();
    *why = "the reticle is straight behind the AC";
    ReticleAim r;
    if (!AimAtReticle(g_sight.ray, muzzle, AcFront(k), 0, g_cfg.reticle, &r)) return false;
    *a = {true, true, muzzle, r.point, now};
    return true;
}

// Where a slot's shots are to go now. An arm's: the hand's ray, or with `arms reticle` as a shoulder's. A shoulder's: the reticle.
bool AimFor(int slot, uint64_t now, SlotAim* a, const char** why) {
    carry::Carry held;
    *why = "its weapon is in its holster";
    if (bridge::IsArmSlot(slot) && carry::Latest(&held) && !carry::Ready(held, slot & 1)) return false;
    if (g_cfg.testDeg > 0) return TestAim(slot, now, a, why);
    if (!bridge::IsArmSlot(slot)) return ShoulderAim(slot, now, a, why);
    if (g_cfg.armsLook) return ArmByLook(slot & 1, now, a, why);
    HandRay r{};
    *why = "no ray from the hand";
    if (!LatestRay(slot & 1, &r) || !r.valid) return false;
    *a = FromRay(r);
    Help(slot, a);
    return true;
}

void WriteSlots(const bridge::ShootModule& module, uint64_t now) {
    SlotWant want[bridge::kSlots];
    const bool may = bridge::Has(bridge::Feature::AimWrite);
    for (ArmHelp& h : g_help) h.bend = Bend{};
    for (ShoulderHelp& h : g_shoulderHelp) h.out = ShoulderOut{};
    for (int s = 0; s < bridge::kSlots; ++s) {
        SlotAim a;
        if (!g_cfg.slot[s]) g_why[s] = "not asked for";
        else if (!may) g_why[s] = "the bridge's aim write is off";
        else if (!g_look.gate) g_why[s] = "the head camera is not at the AC's eyes (garage, menu, scene, loading)";
        else if (!module.Address() || !g_look.havePos) g_why[s] = "no player, no place or no shoot module";
        else if (AimFor(s, now, &a, &g_why[s])) want[s].on = AimMatrix(a, now, g_look.pos, want[s].matrix, &g_why[s]);
        if (want[s].on && bridge::IsArmSlot(s) && g_cfg.Follows()) Remember(s, want[s].matrix, now);
    }
    g_writer.Tick(module, want, &g_slots);
}

// ---- Shots ----------------------------------------------------------------------------------------------------------

// Looks through the emitters; when `p` is given, picks the one its shot made: the player's, of its slot, new or
// filled again since the last look.
void LookAtEmitters(const bridge::Bullets& bullets, Pending* p) {
    const bool primed = !g_seen.empty();
    if (!primed) g_seen.resize(layout::kPoolCount);
    uint64_t handle = 0;
    const bool haveHandle = bridge::Mem().Read(static_cast<uintptr_t>(g_look.player + layout::kInsHandle), &handle);
    int best = 0;
    for (uint32_t i = 0; i < layout::kPoolCount; ++i) {
        SeenEmitter& s = g_seen[i];
        uint32_t id = 0;
        if (!bullets.EmitterId(i, &id)) {
            s = SeenEmitter{};
            continue;
        }
        bridge::Bullets::Emitter e;
        if (!bullets.ReadEmitter(i, &e)) continue;
        const V3 d = ShotDir(e.matrix);
        const float dir[3] = {d.x, d.y, d.z};
        const bool isNew = s.id != e.id, again = !isNew && (s.made != e.made || std::memcmp(s.dir, dir, sizeof(dir)) != 0);
        s.id = e.id;
        s.made = e.made;
        std::memcpy(s.dir, dir, sizeof(dir));
        if (!p || !primed || !(isNew || again) || e.slot != p->shot.slot) continue;
        const bool ours = haveHandle && e.owner == handle;
        const V3 gun = p->look.haveBone[p->shot.slot & 1] ? p->look.bone[p->shot.slot & 1].t : p->look.pos;
        if (!ours && Len(ShotOrigin(e.matrix) - gun) > 12.0f) continue;
        const int score = (ours ? 4 : 0) + (isNew ? 2 : 1);
        if (score <= best) continue;
        best = score;
        p->emitter = e;
        p->haveEmitter = true;
        p->ownerKnown = ours;
    }
}

void OnShot(Memory& m, const bridge::AddressTable& t, const bridge::ShootModule& module, int slot, uint64_t now) {
    if (g_pending.size() >= 24) return;
    Pending p;
    p.number = ++g_shots;
    p.at = now;
    p.look = g_look;
    p.shot.slot = slot;
    const int side = slot & 1;
    bridge::ShootEntry e;
    if (module.Entry(slot, &e)) p.shot.matrixSet = e.Valid();
    if (!module.LaunchType(slot, &p.launch)) p.launch = -2;
    if (!m.Read(static_cast<uintptr_t>(g_look.player + layout::kPlayerAimFlags), &p.aimFlags)) p.aimFlags = 0;
    p.haveWritten = g_writer.Ours(slot, p.written);
    if (bridge::IsArmSlot(slot)) p.haveRay = LatestRay(side, &p.ray) && p.ray.valid, p.weaponId = g_help[side].speed.Id();
    else p.weaponRow = g_row[side].Row(), p.shellRow = g_weapon[side].row;
    p.sight = g_sight;
    padsnapshot::Published pad;
    if (xrinput::NewestPad(pad)) {
        p.lt = pad.pad.leftTrigger;
        p.rt = pad.pad.rightTrigger;
        p.buttons = pad.pad.buttons;
    }
    p.shot.locked = bridge::LockTarget(m, g_look.player, slot, &p.lock, &p.lockSide);
    p.shot.haveLimits = bridge::TurnLimits(m, t, g_look.player, slot, &p.shot.limitYaw, &p.shot.limitPitch);
    const int bone = g_weaponBone[side];
    if (g_look.havePlace && bone >= 0 && bone < vrik::kMostBones && vrik::LatestSolution(&g_solution) && bone < g_solution.bones) {
        p.haveSolved = g_solution.fade[side] > 0.99f;
        p.solved = BoneInWorld(g_solution.solved[bone], g_look.acRot, g_look.acPos);
        p.games = BoneInWorld(g_solution.game[bone], g_look.acRot, g_look.acPos);
    }
    g_pending.push_back(std::move(p));
}

void Finish(Pending& p, uint64_t now) {
    Shot& s = p.shot;
    const int side = s.slot & 1;
    const bool arm = bridge::IsArmSlot(s.slot);
    V3 dir{}, muzzle{}, local{};
    float fromOurs = NAN, fromGames = NAN;
    const char* from = "";
    if (p.haveEmitter && IsShotMatrix(p.emitter.matrix)) {
        s.haveDir = true;
        dir = ShotDir(p.emitter.matrix);
        muzzle = ShotOrigin(p.emitter.matrix);
        from = "its matrix";
    } else if (p.bullet && Len(p.bulletNow - p.bulletFrom) > 1.0f) {
        s.haveDir = Unit(p.bulletNow - p.bulletFrom, &dir);
        muzzle = p.bulletFrom;
        from = "its flight";
    }
    if (s.haveDir) {
        if (p.haveWritten && s.matrixSet) {
            // The writer may have moved on by a wake or two since the shot: the same ray to half a degree and 1 m.
            s.matrixOurs = AngleDeg(dir, ShotDir(p.written)) < 0.5f && Len(muzzle - ShotOrigin(p.written)) < 1.0f;
        }
        if (arm && p.look.haveBone[side]) {
            const body::Xf* bone = &p.look.bone[side];
            local = ToBone(*bone, muzzle);
            V3 known = local;
            const bool had = KnownMuzzle(side, &known);
            if (p.haveSolved) {
                fromOurs = Len(body::Apply(p.solved, known) - muzzle);
                fromGames = Len(body::Apply(p.games, known) - muzzle);
                s.arm = ArmAtShot(fromOurs, fromGames);
                // The pose may have changed hands between the shot and our look: the bone the muzzle came out of.
                if (s.arm == ArmPose::Ours) bone = &p.solved;
                else if (s.arm == ArmPose::Games) bone = &p.games;
                if (had) local = ToBone(*bone, muzzle);
            } else {
                s.arm = ArmPose::NoArms;
            }
            if (!s.matrixSet) {
                g_muzzles[side].push_back(local);
                if (g_muzzles[side].size() > 9) g_muzzles[side].pop_front();
            }
            s.barrel = AngleDeg(dir, AxisInWorld(*bone, aim::BarrelAxisOf(side)));
        }
        if (!arm && p.look.havePlace) {
            const stereo::Quat q = p.look.acRot;
            local = camwrite::RotateV({-q.x, -q.y, -q.z, q.w}, muzzle - p.look.acPos);
            if (!s.matrixSet) {
                if (!g_shoulder[side].known || g_shoulder[side].row != p.weaponRow)
                    Log("aim: the %s's muzzle is known: (%.2f, %.2f, %.2f) in the AC's frame, from a shot of the game's", bridge::SlotText(s.slot),
                        local.x, local.y, local.z);
                g_shoulder[side] = {true, local, p.weaponRow, PitchDeg(dir) > kUpDeg};
            }
        }
        if (p.haveRay) s.hand = AngleDeg(dir, {p.ray.dir[0], p.ray.dir[1], p.ray.dir[2]});
        if (p.look.haveCam) s.camera = AngleDeg(dir, p.look.camFwd);
        if (p.look.haveView) s.view = AngleDeg(dir, p.look.viewFwd);
    }
    if (arm && p.weaponId) {
        SpeedBook& b = g_help[side].speed;
        const float was = b.Speed();
        V3 way{};
        if (!p.bulletBytes.empty()) std::memcpy(&way, p.bulletBytes.data() + kBulletWay, sizeof(way));
        b.Add(p.weaponId, BulletSpeed(way, p.bulletNow - p.bulletFrom));
        if (b.Speed() != was) Log("aim: assist: the %s's bullets (weapon %d) fly %.0f m/s", bridge::SlotText(s.slot), p.weaponId, b.Speed());
        else if (!b.Speed() && !b.Wants()) Log("aim: assist: the %s's weapon %d has no bullets we can follow: no lead for it", bridge::SlotText(s.slot), p.weaponId);
    }
    if (!arm && p.shellRow && g_shells[side].Wants(p.shellRow)) {
        V3 way{};
        if (!p.bulletBytes.empty()) std::memcpy(&way, p.bulletBytes.data() + kBulletWay, sizeof(way));
        const float was = g_shells[side].Speed(p.shellRow), one = BulletSpeed(way, p.bulletNow - p.bulletFrom);
        g_shells[side].Add(p.shellRow, one);
        const float speed = g_shells[side].Speed(p.shellRow);
        if (speed != was)
            Log("aim: assist: the %s's shells (row 0x%llX) fly %.0f m/s%s", bridge::SlotText(s.slot), static_cast<unsigned long long>(p.shellRow), speed,
                speed < kSlowShell ? ": slowly, so while something is locked they stay the game's" : "");
        else if (!speed && !g_shells[side].Wants(p.shellRow)) Log("aim: assist: the %s has no shells we can follow: no lead for it", bridge::SlotText(s.slot));
    }
    if (!g_cfg.probe) return;  // followed for its muzzle or its speed only
    g_tally[s.slot].Add(s);

    float flown = 0, flightOff = -1;
    if (p.bullet) {
        const V3 f = p.bulletNow - p.bulletFrom;
        flown = Len(f);
        if (flown > 1.0f) {
            if (s.haveDir) flightOff = AngleDeg(f, dir);
            if (!p.bulletBytes.empty()) g_flight.Add(p.bulletBytes.data(), f);
        }
    }
    if (g_shotLines >= 12) {
        ++g_shotLinesCut;
        return;
    }
    ++g_shotLines;
    char lock[64] = "no lock", limits[48] = "limits not read", known[144] = "", flight[96] = "no bullet seen";
    if (s.locked) std::snprintf(lock, sizeof(lock), "LOCKED (%s, 0x%llX)", p.lockSide ? "this side's own" : "common",
                                static_cast<unsigned long long>(p.lock));
    if (s.haveLimits) std::snprintf(limits, sizeof(limits), "may turn %d/%d deg", s.limitYaw, s.limitPitch);
    if (arm && s.haveDir && p.look.haveBone[side]) {
        std::snprintf(known, sizeof(known), "; it started at (%.2f, %.2f, %.2f) in the weapon bone, barrel %s", local.x, local.y, local.z,
                      AxisText(aim::BarrelAxisOf(side)));
    }
    if (!arm && s.haveDir && p.look.havePlace) {
        ReticleAim r;
        const bool seen = p.sight.have && AimAtReticle(p.sight.ray, muzzle, p.sight.ray.dir, 0, g_cfg.reticle, &r);
        std::snprintf(known, sizeof(known), "; muzzle in the AC's frame (%.2f, %.2f, %.2f), %s deg off the reticle", local.x, local.y, local.z,
                      Degrees(seen ? AngleDeg(dir, r.point - muzzle) : -1.0f).c_str());
    }
    if (p.bullet) std::snprintf(flight, sizeof(flight), "bullet flew %.1f m in %llu ms, %s deg off", flown,
                                static_cast<unsigned long long>(p.bulletSeen - p.bulletAt), Degrees(flightOff).c_str());
    char pose[96];
    if (std::isfinite(fromOurs)) std::snprintf(pose, sizeof(pose), "%s (muzzle %.2f m from ours, %.2f from the game's)", ArmPoseText(s.arm),
                                               fromOurs, fromGames);
    else std::snprintf(pose, sizeof(pose), "%s", arm ? ArmPoseText(s.arm) : "shoulder");
    if (!s.haveDir) {
        Log("aim: shot %u %s: its bullet was NOT found (after %llu ms); slot matrix %s; %s; %s; pad LT %u RT %u buttons 0x%04X", p.number,
            bridge::SlotText(s.slot), static_cast<unsigned long long>(now - p.at), s.matrixSet ? "SET" : "not set", lock, limits, p.lt, p.rt,
            p.buttons);
        return;
    }
    Log("aim: shot %u %s: followed %s | off: barrel %s, hand ray %s, game camera %s, view %s deg | %s, %s, launch type %d, aim flags 0x%02X, slot matrix %s | %s | yaw %.1f "
        "pitch %.1f (%s%s)%s | %s | pad LT %u RT %u buttons 0x%04X",
        p.number, bridge::SlotText(s.slot), FollowsText(Judge(s)), Degrees(s.barrel).c_str(), Degrees(s.hand).c_str(),
        Degrees(s.camera).c_str(), Degrees(s.view).c_str(), lock, limits, p.launch, p.aimFlags,
        s.matrixOurs ? "OURS" : s.matrixSet ? "set, not ours" : "not set", pose, YawDeg(dir), PitchDeg(dir), from,
        p.haveEmitter && !p.ownerKnown ? ", owner differs" : "", known, flight, p.lt, p.rt, p.buttons);
}

void FollowShots(const bridge::Bullets& bullets, uint64_t now) {
    for (Pending& p : g_pending) {
        if (!p.haveEmitter && bullets.ok() && now - p.at < 50) LookAtEmitters(bullets, &p);
        if (p.haveEmitter && !p.bullet) {
            p.bullet = bullets.NewestBullet(p.emitter, &p.bulletHandle);
            float at[3];
            if (p.bullet && bullets.BulletPos(p.bullet, p.bulletHandle, at)) {
                p.bulletFrom = p.bulletNow = {at[0], at[1], at[2]};
                p.bulletAt = p.bulletSeen = now;
            } else {
                p.bullet = 0;
            }
        } else if (p.bullet) {
            float at[3];
            if (bullets.BulletPos(p.bullet, p.bulletHandle, at) && Finite({at[0], at[1], at[2]})) {
                p.bulletNow = {at[0], at[1], at[2]};
                p.bulletSeen = now;
                if (p.bulletBytes.empty() && Len(p.bulletNow - p.bulletFrom) > 1.0f) {
                    p.bulletBytes.resize(layout::kBulletSize);
                    if (!bullets.BulletBytes(p.bullet, p.bulletHandle, p.bulletBytes.data())) p.bulletBytes.clear();
                }
            }
        }
    }
    for (size_t i = 0; i < g_pending.size();) {
        Pending& p = g_pending[i];
        const uint64_t age = now - p.at;
        const bool flown = p.bullet && (now - p.bulletAt >= 80 || now - p.bulletSeen >= 20);
        if (flown || age >= (p.haveEmitter ? 150u : 60u)) {
            Finish(p, now);
            g_pending.erase(g_pending.begin() + static_cast<ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
}

// A shoulder's weapon as read, raw, once per change.
void SayWeapon(int side) {
    const bridge::ShoulderWeapon& k = g_weapon[side];
    if (k == g_weaponSaid[side]) return;
    g_weaponSaid[side] = k;
    const char* name = bridge::SlotText(2 + side);
    if (!k.row) {
        Log("aim: %s: no weapon read: %s", name, k.why);
        return;
    }
    Log("aim: %s: weapon row 0x%llX, launches %s (%d)%s%s | raw: asked %d, mode %d, in use %d, launch row 0x%llX, its kind %d", name,
        static_cast<unsigned long long>(k.row), bridge::LaunchText(k.launch), k.launch, k.assumed ? ", ASSUMED, not read: " : "", k.why, k.asked,
        k.mode, k.used, static_cast<unsigned long long>(k.launchRow), k.kind);
}

// A shoulder we are to aim whose muzzle no shot has shown yet: its next shot is followed, `probe` or not.
bool NeedMuzzle() {
    for (int side = 0; side < 2; ++side)
        if (g_cfg.slot[2 + side] && g_weapon[side].row && !MuzzleKnown(side) && !g_writer.Holding(2 + side)) return true;
    return false;
}

// The module's shot counters moved: which slots fired.
void CountShots(Memory& m, const bridge::AddressTable& t, const bridge::ShootModule& module, uint64_t now) {
    int32_t c[bridge::kSlots] = {}, total = 0;
    if (!module.Address() || !module.Counts(c, &total)) {
        g_module = 0;
        return;
    }
    if (g_module != module.Address()) {
        g_module = module.Address();
        std::memcpy(g_counts, c, sizeof(c));
        return;
    }
    for (int s = 0; s < bridge::kSlots; ++s) {
        const int32_t d = c[s] - g_counts[s];
        g_counts[s] = c[s];
        if (d <= 0 || d > 100) continue;
        g_fired[s] += static_cast<uint32_t>(d);
        if (bridge::IsArmSlot(s) && g_cfg.Follows()) g_steer.Fired(s, d, now);
        if (bridge::IsArmSlot(s) && g_help[s].bend.help && g_help[s].muzzle) {
            ArmHelp& h = g_help[s];
            h.bent += static_cast<uint32_t>(d);
            h.bentDeg += h.bend.byDeg * static_cast<float>(d);
            h.mostDeg = (std::max)(h.mostDeg, h.bend.byDeg);
        }
        if (!bridge::IsArmSlot(s)) {
            ShoulderHelp& h = g_shoulderHelp[s & 1];
            const uint32_t n = g_writer.Holding(s) ? static_cast<uint32_t>(d) : 0;
            if (h.out.to == ShoulderTo::Enemy) h.enemy += n;
            else if (h.out.to == ShoulderTo::Lock) h.lock += n;
            else if (h.out.to == ShoulderTo::Reticle) h.reticle += n;
            if (n && h.out.who && h.out.to != ShoulderTo::Game) {
                h.bentDeg += h.out.byDeg * static_cast<float>(d);
                h.mostDeg = (std::max)(h.mostDeg, h.out.byDeg);
            }
        }
        if (g_cfg.probe || (NeedMuzzle() && !bridge::IsArmSlot(s)) || WantsSpeed(s)) OnShot(m, t, module, s, now);
    }
}

// ---- The vectors that follow the camera's ray -------------------------------------------------------------------------

void FindBlocks(Memory& m) {
    g_blocksFor = g_look.player;
    g_blocks.clear();
    g_blocks.push_back({"chr", g_look.player, 0x4B00});
    uint64_t table = 0;
    if (m.Read(static_cast<uintptr_t>(g_look.player + layout::kPlayerModules), &table) && bridge::PlausiblePointer(table)) {
        for (uint32_t off = 0; off < layout::kModuleTableBytes; off += 8) {
            uint64_t p = 0, owner = 0;
            if (!m.Read(static_cast<uintptr_t>(table + off), &p) || !bridge::PlausiblePointer(p) ||
                !m.Read(static_cast<uintptr_t>(p + layout::kModuleOwner), &owner) || owner != g_look.player)
                continue;
            char name[24];
            std::snprintf(name, sizeof(name), off == layout::kModuleShoot ? "shoot" : off == layout::kModuleWeapon ? "weapon" : "module%X", off);
            const size_t n = off == layout::kModuleShoot ? layout::kShootSize
                             : off == layout::kModuleWeapon ? layout::kWeaponSlot + bridge::kSlots * layout::kWeaponSlotSize
                                                            : 0x800;
            g_blocks.push_back({name, p, n});
        }
    }
    size_t floats = 0;
    for (const Block& b : g_blocks) floats += b.bytes / 4;
    g_rays.Resize(floats);
    Log("aim: probe: %zu blocks (the player and %zu of its modules), %zu floats watched for the game camera's ray", g_blocks.size(),
        g_blocks.size() - 1, floats);
}

void SampleRays(Memory& m) {
    if (!g_look.player || !g_look.haveCam || !g_look.gate) return;
    if (g_blocksFor != g_look.player) FindBlocks(m);
    g_floats.resize(g_rays.Size());
    size_t at = 0;
    for (const Block& b : g_blocks) {
        const size_t n = b.bytes / 4;
        g_blockBytes.resize(b.bytes);
        if (m.ReadBytes(static_cast<uintptr_t>(b.address), g_blockBytes.data(), b.bytes)) std::memcpy(g_floats.data() + at, g_blockBytes.data(), n * 4);
        else
            for (size_t i = 0; i < n; ++i) g_floats[at + i] = NAN;
        at += n;
    }
    g_rays.Sample(g_floats.data(), g_look.camPos, g_look.camFwd);
}

std::string FieldName(size_t index) {
    for (const Block& b : g_blocks) {
        const size_t n = b.bytes / 4;
        if (index < n) {
            char s[48];
            std::snprintf(s, sizeof(s), "%s+0x%zX", b.name.c_str(), index * 4);
            return s;
        }
        index -= n;
    }
    return "?";
}

// ---- The log -------------------------------------------------------------------------------------------------------------

void SayHelp() {
    if (!g_helping) {
        if (g_look.gate) Log("aim: assist: off now: %s", bridge::Has(bridge::Feature::TargetRead) ? "no player or no place" : "the bridge's target read is OFF (rubiconvr_bridge_status.txt says why)");
        return;
    }
    std::string s;
    for (int side = 0; side < 2; ++side) {
        ArmHelp& h = g_help[side];
        char one[320];
        const Bend& b = h.bend;
        const uint64_t who = b.share > 0 ? h.hand.Held() : 0;
        int n = std::snprintf(one, sizeof(one), "%s%s: ", side ? " | " : "", bridge::SlotText(side));
        const auto add = [&](const char* form, auto... v) {
            if (n > 0 && n < static_cast<int>(sizeof(one))) n += std::snprintf(one + n, sizeof(one) - static_cast<size_t>(n), form, v...);
        };
        if (!h.gun) add("%s", "no gun");
        else if (!who) add("nobody within %.0f deg", g_cfg.assist.noneDeg);
        else
            add("%08X%s %.0f m off, the hand %.1f deg beside it, share %.2f, the shot %s %.1f deg, lead %.1f m (%s), aimed at %s", static_cast<unsigned>(who),
                who == h.lock ? " (locked)" : "", b.metres, b.offDeg, b.share, h.muzzle ? "turned" : g_cfg.bend == BendBy::Off ? "NOT turned (bend off):" : "straight, its bullet's way there off by", b.byDeg, b.leadM,
                g_cfg.assist.lead ? "given" : "the hand's own", b.known ? "the lock's height" : "ITS MIDDLE (its kind was never locked)");
        if (h.gun && g_fired[side] && h.muzzle)
            add("; %u of %u shot(s) bent, by %.1f deg on average, %.1f at most", h.bent, g_fired[side], h.bent ? h.bentDeg / static_cast<float>(h.bent) : 0.0f, h.mostDeg);
        const int ap = who ? g_book.Ap(who) : -1;
        if (ap >= 0 && h.apOf == who && h.ap > ap) add("; its AP %d -> %d", h.ap, ap);
        h.apOf = who;
        h.ap = ap;
        h.bent = 0;
        h.bentDeg = h.mostDeg = 0;
        s += one;
    }
    Log("aim: assist: %zu enemies of %d characters%s | %s", g_enemies ? g_enemies->size() : 0, g_book.Listed(), g_book.Sides() ? "" : " (sides NOT read: only what is locked)", s.c_str());
}

// `bend flight`, `bend probe`: what became of the arms' bullets this second.
void SayFlight() {
    if (!g_cfg.Follows() || !g_helping) return;
    if (!bridge::Has(bridge::Feature::ShotRead) || (g_cfg.bend == BendBy::Flight && !bridge::Has(bridge::Feature::ShotWrite))) {
        Log("aim: flight: the bridge's shot read or write is OFF (rubiconvr_bridge_status.txt says why): the arms' shots are bent at the muzzle");
        return;
    }
    if (g_cfg.bend == BendBy::Flight)
        for (int side = 0; side < 2; ++side) {
            const char* why = "";
            g_steer.Can(side, &why);
            if (std::strcmp(why, g_steerSaid[side]) != 0) {
                if (*why) Log("aim: flight: the %s's shots are bent at the muzzle after all: %s", bridge::SlotText(side), why);
                else Log("aim: flight: the %s's shots leave along the barrel and are helped on their way", bridge::SlotText(side));
                g_steerSaid[side] = why;
            }
        }
    const FlightStats& f = g_flown;
    if (!f.followed[0] && !f.followed[1] && !f.others && !f.turned[0] && !f.turned[1] && !g_fired[0] && !g_fired[1]) return;
    std::string s;
    for (int side = 0; side < 2; ++side) {
        char one[200];
        std::snprintf(one, sizeof(one), "%s%s: %u shot(s), %u bullet(s) followed, %u turned on their way, by %.1f deg in all on average, %.1f at most", side ? " | " : "", bridge::SlotText(side), g_fired[side],
                      f.followed[side], f.turned[side], f.turned[side] ? f.turnDeg[side] / static_cast<float>(f.turned[side]) : 0.0f, f.mostDeg[side]);
        s += one;
    }
    Log("aim: flight%s: %s | %.3f deg a metre at the sharpest | turns written %u, the game was at it %u, refused %u; taken %u, NOT taken %u; not along their own speed %u; ours but not from our matrix %u | %d bullets in the world%s",
        FlightWanted() ? "" : " (read-only)", s.c_str(), f.sharpest, f.writes, f.moved, f.refused, f.obeyed, f.ignored, f.odd, f.others, g_steer.Live(), g_steer.Live() < 0 ? ": THE LIST IS NOT AS READ FROM THE EXE" : "");
}

// The first three bullets of a weapon, laid beside what was only read from the exe.
void SayFact() {
    const BulletSteer::Fact f = g_steer.TakeFact();
    if (!f.have) return;
    const bridge::FlyingBullet& b = f.b;
    Log("aim: flight: a bullet of the %s's weapon %d: started %.2f m and %.2f deg off our matrix; %.0f m/s; the weapon's own (%.1f, %.1f, %.1f), taken along (%.1f, %.1f, %.1f), now (%.1f, %.1f, %.1f); after %.4f s it is %.2f m "
        "from its start, by its speed %.2f; homes by itself %d deg/s%s",
        bridge::SlotText(f.side), f.weapon, f.startOff, f.wayOff, Len({b.speed[0], b.speed[1], b.speed[2]}), b.own[0], b.own[1], b.own[2], b.carried[0], b.carried[1], b.carried[2], b.speed[0], b.speed[1],
        b.speed[2], b.age, f.flown, f.says, f.homing, f.homing < 0 ? " (not read)" : "");
}

void SayShoulderHelp() {
    if (!g_helping || !(g_cfg.Assists(2) || g_cfg.Assists(3))) return;
    std::string s;
    for (int side = 0; side < 2; ++side) {
        ShoulderHelp& h = g_shoulderHelp[side];
        const ShoulderOut& o = h.out;
        char one[420];
        int n = std::snprintf(one, sizeof(one), "%s%s: ", side ? " | " : "", bridge::SlotText(2 + side));
        const auto add = [&](const char* form, auto... v) {
            if (n > 0 && n < static_cast<int>(sizeof(one))) n += std::snprintf(one + n, sizeof(one) - static_cast<size_t>(n), form, v...);
        };
        if (o.who && o.to != ShoulderTo::Game)
            add("to %s %08X, %.0f m off, %.1f deg beside the reticle, share %.2f, the shot turned %.1f deg, led %.1f m%s, aimed at %s%s", ShoulderToText(o.to), static_cast<unsigned>(o.who),
                o.bend.metres, o.bend.offDeg, o.bend.share, o.byDeg, o.bend.leadM, g_shells[side].Speed(g_row[side].Row()) > 0 ? "" : " (its shells' speed is not known)",
                o.bend.known ? "the lock's height" : "ITS MIDDLE (its kind was never locked)", o.aim.limited ? ", as far round as the limit" : "");
        else if (o.to == ShoulderTo::Reticle) add("to the reticle: nobody within %.0f deg%s", g_cfg.assist.noneDeg, o.lockTooFar ? ", the lock's target is too far round" : "");
        else add("the game's: %s", g_why[2 + side]);
        if (o.to != ShoulderTo::Game && !MuzzleKnown(side)) add("%s", "; from a GUESSED muzzle");
        if (const uint32_t all = g_fired[2 + side]) {
            const uint32_t ours = h.enemy + h.lock;
            add("; %u shot(s): %u onto the enemy at the reticle, %u onto the lock's target, by %.1f deg on average, %.1f at most, %u to the reticle, %u the game's", all, h.enemy, h.lock,
                ours ? h.bentDeg / static_cast<float>(ours) : 0.0f, h.mostDeg, h.reticle, all - (std::min)(all, ours + h.reticle));
        }
        const int ap = o.who ? g_book.Ap(o.who) : -1;
        if (ap >= 0 && h.apOf == o.who && h.ap > ap) add("; its AP %d -> %d", h.ap, ap);
        h.apOf = o.who;
        h.ap = ap;
        h.enemy = h.lock = h.reticle = 0;
        h.bentDeg = h.mostDeg = 0;
        s += one;
    }
    Log("aim: assist: %s", s.c_str());
}

void LogSecond(const bridge::ShootModule& module, uint64_t now) {
    uint8_t any = 0;
    uint32_t wanted = 0;
    const bool pre = module.Address() && module.Precompute(&any, &wanted);
    if (g_cfg.Slots()) {
        const SlotStats& s = g_slots;
        std::string held;
        for (int i = 0; i < bridge::kSlots; ++i) {
            held += std::string(i ? ", " : "") + bridge::SlotText(i);
            if (!g_cfg.slot[i]) held += " the game's";
            else if (g_writer.Holding(i)) held += " held";
            else held += std::string(" NOT held: ") + g_why[i];
        }
        Log("aim: slots%s: %s | wrote %u; the game cleared ours %u, wrote its own %u; refused %u; put back %u | fired L %u R %u, shoulders L %u "
            "R %u",
            g_cfg.testDeg > 0 ? " TEST" : "", held.c_str(), s.writes, s.cleared, s.games, s.refused, s.restored, g_fired[0], g_fired[1],
            g_fired[2], g_fired[3]);
    }
    if (g_cfg.Assists()) SayHelp(), SayFlight(), SayShoulderHelp();
    g_flown = FlightStats{};
    g_steer.Told();
    if (g_cfg.Shoulders()) {
        std::string s;
        for (int side = 0; side < 2; ++side) {
            char one[200] = "";
            if (!g_weapon[side].row) std::snprintf(one, sizeof(one), " | %s: no weapon read", bridge::SlotText(2 + side));
            else
                std::snprintf(one, sizeof(one), " | %s: launches %s (%d%s), muzzle %s%s", bridge::SlotText(2 + side),
                              bridge::LaunchText(g_weapon[side].launch), g_weapon[side].launch, g_weapon[side].assumed ? ", assumed" : "", MuzzleKnown(side) ? "known" : g_writer.Holding(2 + side) ? "guessed" : "NOT known",
                              g_writer.Holding(2 + side) && g_reticle[side].limited ? ", turned as far as the limit" : "");
            s += one;
        }
        if (g_sight.have)
            Log("aim: shoulders: the reticle is seen at yaw %.1f pitch %.1f, %.1f deg off the AC's front, %s%s", YawDeg(g_sight.ray.dir),
                PitchDeg(g_sight.ray.dir), AngleDeg(g_sight.ray.dir, AcFront(g_look)), g_sight.panel ? "on the HUD's own layer" : "in the picture",
                s.c_str());
        else Log("aim: shoulders: %s%s", g_look.gate ? g_sight.why : "not in play", s.c_str());
    }
    if (g_cfg.probe) {
        std::string rays;
        for (int side = 0; side < 2; ++side) {
            HandRay r{};
            char s[64];
            if (LatestRay(side, &r) && r.valid) {
                const V3 d{r.dir[0], r.dir[1], r.dir[2]};
                std::snprintf(s, sizeof(s), "%s yaw %.1f pitch %.1f (%llu ms old)", side ? ", R" : "L", YawDeg(d), PitchDeg(d),
                              static_cast<unsigned long long>(now > r.tickMs ? now - r.tickMs : 0));
            } else {
                std::snprintf(s, sizeof(s), "%s none", side ? ", R" : "L");
            }
            rays += s;
        }
        Log("aim: probe: gate %s, shoot module %s, weapon bones L %s R %s | game camera yaw %.1f pitch %.1f, view yaw %.1f pitch %.1f | hand rays "
            "%s | fired L %u R %u, shoulders L %u R %u | the game precomputes: %s (asked 0x%X)%s",
            g_look.gate ? "ON" : "OFF", module.Address() ? "found" : "NOT found", g_look.haveBone[0] ? "read" : "NOT read",
            g_look.haveBone[1] ? "read" : "NOT read", YawDeg(g_look.camFwd), PitchDeg(g_look.camFwd), YawDeg(g_look.viewFwd),
            PitchDeg(g_look.viewFwd), rays.c_str(), g_fired[0], g_fired[1], g_fired[2], g_fired[3], pre && any ? "YES" : "no", wanted,
            g_shotLinesCut ? " (some shot lines left out)" : "");
    }
    g_slots = SlotStats{};
    for (int s = 0; s < bridge::kSlots; ++s) g_fired[s] = 0;
    g_shotLines = g_shotLinesCut = 0;
}

void LogSoFar() {
    for (int s = 0; s < bridge::kSlots; ++s) {
        const SlotTally& t = g_tally[s];
        if (!t.shots) continue;
        const int most = t.follows[static_cast<int>(t.Most())];
        Log("aim: so far: %s: %d shot(s), %d of them followed %s | mean off: barrel %s, hand ray %s, game camera %s, view %s deg | the arm in the "
            "pose when it left: ours %d, the game's %d | direction read %d",
            bridge::SlotText(s), t.shots, most, FollowsText(t.Most()), Degrees(t.Mean(0)).c_str(), Degrees(t.Mean(1)).c_str(),
            Degrees(t.Mean(2)).c_str(), Degrees(t.Mean(3)).c_str(), t.ours, t.games, t.seen);
    }
    std::string rays;
    for (const RayScan::Hit& h : g_rays.Best(10)) {
        char s[96];
        std::snprintf(s, sizeof(s), "%s%s %s %d/%d", rays.empty() ? "" : ", ", FieldName(h.index).c_str(), h.point ? "point" : "direction", h.hits,
                      h.looks);
        rays += s;
    }
    Log("aim: so far: vectors along the game camera's ray (%d looks since it turned): %s", g_rays.Looks(), rays.empty() ? "none" : rays.c_str());
    if (g_flight.Bullets()) {
        std::string f;
        for (const FlightScan::Hit& h : g_flight.Best(10)) {
            char s[64];
            std::snprintf(s, sizeof(s), "%s+0x%X (length %.2f) %d", f.empty() ? "" : ", ", h.off, h.length, h.hits);
            f += s;
        }
        Log("aim: so far: a bullet's fields along its flight (%d bullets): %s", g_flight.Bullets(), f.empty() ? "none" : f.c_str());
    }
}

// The probe: the dummy points of the AC's models, once for each set of weapons, to find which one is a gun's muzzle
// (bridge/ModelPoints.h). The body's own parts have hundreds; a line for each piece, its first points and the likely muzzle.
void LogModelPoints(Memory& m, const bridge::AddressTable& t, uint64_t player, uint64_t now) {
    static uint64_t lastLook = 0, since = 0, said[bridge::kSlots] = {};
    static bool told = false;
    if (now - lastLook < 1000) return;
    lastLook = now;
    uint64_t rows[bridge::kSlots] = {};
    for (int s = 0; s < bridge::kSlots; ++s) {
        bridge::WeaponSlot w;
        if (bridge::FindWeaponSlot(m, t, player, s, &w)) rows[s] = w.row;
    }
    if (!rows[0] && !rows[1]) return;
    if (std::memcmp(rows, said, sizeof(rows)) != 0) {
        std::memcpy(said, rows, sizeof(rows));
        since = now;
        told = false;
    }
    if (told || now - since < 3000) return;  // the models come in after the weapons
    told = true;
    const std::vector<bridge::ModelPiece> all = bridge::ReadModelPoints(m, t, player);
    Log("aim: probe: points of the AC's models: %zu piece(s) read%s", all.size(),
        all.empty() ? ": the way there is not as read from the exe" : " (part/piece, then number at x, y, z in the model's first bone, * its Z along the barrel; a gun's barrel is -Z)");
    for (const bridge::ModelPiece& p : all) {
        std::string s;
        for (size_t i = 0; i < p.points.size() && i < 16; ++i) {
            const bridge::ModelPoint& q = p.points[i];
            char one[96];
            std::snprintf(one, sizeof(one), "%s%d (%.2f, %.2f, %.2f)%s", i ? ", " : "", q.id, q.at[0], q.at[1], q.at[2], q.along[2] < -0.985f ? "*" : "");
            s += one;
        }
        char likely[96] = "none";
        if (const bridge::ModelPoint* q = bridge::LikelyMuzzle(p))
            std::snprintf(likely, sizeof(likely), "%d at (%.2f, %.2f, %.2f)", q->id, q->at[0], q->at[1], q->at[2]);
        Log("aim: probe: points: part %d/%d, %d bone(s), %zu point(s), likely muzzle %s: %s%s", p.part, p.piece, p.bones, p.points.size(), likely,
            s.c_str(), p.points.size() > 16 ? ", ..." : "");
    }
}

// ---- The thread --------------------------------------------------------------------------------------------------------------

DWORD WINAPI Thread(void*) {
    // Windows 10 1803 and later; without it, Sleep(1) at whatever the process' timer runs at.
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*CREATE_WAITABLE_TIMER_HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
    uint64_t lastPoll = 0, lastSecond = 0, lastFive = 0, lastRays = 0, lastPool = 0;
    bool wasOn = false;
    for (;;) {
        const uint64_t now = GetTickCount64();
        if (now - lastPoll >= 250) {
            lastPoll = now;
            PollFile();
        }
        if (!g_cfg.Any()) {
            if (wasOn) g_writer.Release(&g_slots), g_steer.Reset();
            wasOn = false;
            g_module = 0;
            Sleep(250);
            continue;
        }
        if (!wasOn) {
            wasOn = true;
            lastSecond = lastFive = now;
        }
        Memory& m = bridge::Mem();
        const bridge::AddressTable& t = bridge::Table();
        TakeLook(m, t, g_cfg.probe || g_cfg.testDeg > 0 || g_cfg.ArmsLook());
        const bridge::ShootModule module = bridge::ShootModule::Find(m, t, g_look.player);
        for (int side = 0; side < 2; ++side) {
            g_weapon[side] = bridge::ShoulderWeapon{};
            if (!g_cfg.slot[2 + side] && !g_cfg.probe) continue;
            bridge::ReadShoulderWeapon(m, t, module, 2 + side, &g_weapon[side]);
            g_row[side].See(g_weapon[side].row, now);
            if (g_look.gate) SayWeapon(side);
        }
        if (g_look.gate && (g_cfg.Shoulders() || g_cfg.ArmsLook() || g_cfg.probe)) TakeSight();
        else g_sight = Sight{};
        // The shots first: what was held when they left is what the writer wrote last.
        CountShots(m, t, module, now);
        LookForEnemies(m, t, now);
        WriteSlots(module, now);
        SteerBullets(m, t, now);
        SayFact();
        if (g_cfg.probe || NeedMuzzle() || !g_pending.empty()) {
            const bridge::Bullets bullets =
                bridge::Has(bridge::Feature::ShotRead) ? bridge::Bullets::Find(m, t) : bridge::Bullets{};
            if (!g_pending.empty()) {
                FollowShots(bullets, now);
            } else if (bullets.ok() && now - lastPool >= 100) {
                lastPool = now;
                LookAtEmitters(bullets, nullptr);  // what is there before the next shot
            }
            if (g_cfg.probe && now - lastRays >= 100) {
                lastRays = now;
                SampleRays(m);
            }
        }
        if (now - lastSecond >= 1000) {
            lastSecond = now;
            LogSecond(module, now);
        }
        if (g_cfg.probe && now - lastFive >= 5000) {
            lastFive = now;
            LogSoFar();
        }
        if (g_cfg.probe && g_look.gate && g_look.player) LogModelPoints(m, t, g_look.player, now);
        LARGE_INTEGER due;
        due.QuadPart = -20000;  // 2 ms
        if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 50);
        else Sleep(1);
    }
}

}  // namespace

void Start() {
    if (g_started.exchange(true)) return;
    if (!bridge::Has(bridge::Feature::AimRead)) {
        Log("aim: the bridge's aim read is OFF (rubiconvr_bridge_status.txt says why): the shots are the game's this run");
        return;
    }
    g_dir = ExeDir();
    if (HANDLE th = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(th);
    Log("aim: watching for %ls (probe | aim slots; off without it)", kFile);
}

}  // namespace rv::shots
