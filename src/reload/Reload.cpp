// Manual reloads, the live part of the hands (reload/Reload.h). What is decided is ReloadFlow.h's; this file only reads
// the controllers and the AC, and hands the answer on.
//
// Threads: the arms' thread (body/Vrik.cpp) calls PullGoal and AfterArms and owns everything under "The arms' thread";
// a thread of ours reads the settings file every 250 ms and writes the line a second. Neither is the game's or OpenXR's.
#include "reload/Reload.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>

#include "blade/BladeInput.h"
#include "body/CamRig.h"
#include "body/VrikFrame.h"
#include "bridge/Bridge.h"
#include "bridge/Objects.h"
#include "carry/Carry.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "input/PadMap.h"
#include "input/TriggerHold.h"
#include "platform/CleanExit.h"
#include "reload/HipPlace.h"
#include "reload/PartGlow.h"
#include "reload/ReloadConfig.h"
#include "reload/ReloadFeel.h"
#include "reload/ReloadFlow.h"
#include "reload/ReloadSim.h"
#include "reload/ReloadSound.h"
#include "sound/Player.h"
#include "render/CamWrite.h"
#include "xr/GameEyeSource.h"
#include "xr/StereoPose.h"
#include "xr/XrInput.h"
#include "xr/XrStereo.h"

namespace rv::reload {
namespace {

using namespace hands;

constexpr uint32_t kSimLeft = 0xF0000001u, kSimRight = 0xF0000002u;  // no weapon of the game's
constexpr float kSimWellDown = 8.0f;    // cm: `sim`'s well is this far under the fist that holds the weapon
constexpr float kNearMiss = 20.0f;      // cm: a new touch this far outside a hip's zone was meant for it
constexpr uint64_t kFlowMs = 250;

const char* Side(Arm a) { return a == Arm::Left ? "left" : "right"; }

struct Stamped {
    Flow flow;
    uint64_t tickMs = 0;
};
stereo::SeqBox<Stamped> g_flowBox;  // one writer: the arms' thread
stereo::SeqBox<PartsWanted> g_partsBox;  // the same
struct StampedRacks {
    Racks racks;
    uint64_t tickMs = 0;
};
stereo::SeqBox<StampedRacks> g_racksBox;  // the same

using AmmoPart = bool (*)(Arm, Ammo*);
using WellPart = bool (*)(Arm, const Carrier&, Place*);
using EventPart = void (*)(const Flow&, const Ammo*);
using EjectPart = bool (*)(Arm);
using GunPart = bool (*)(Arm, const Carrier&, Place*);
using PlanPart = bool (*)(Arm, uint32_t, WeaponPlan*);
using FreePart = bool (*)(Arm, uint32_t);

std::atomic<bool> g_started{false};
std::atomic<bool> g_on{false};
std::atomic<bool> g_forget{false};  // the AC was out of play since the last step
std::atomic<AmmoPart> g_ammo{nullptr};
std::atomic<WellPart> g_well{nullptr};
std::atomic<EventPart> g_event{nullptr};
std::atomic<EjectPart> g_ejects{nullptr};
std::atomic<GunPart> g_gun{nullptr};
std::atomic<PlanPart> g_plan{nullptr};
std::atomic<FreePart> g_free{nullptr};
std::atomic<bool> g_learns{false};   // the words, for RunsFree

// The settings, and what the line a second says: ours and the arms' thread's, held for a copy only.
SRWLOCK g_lock = SRWLOCK_INIT;
Config g_cfg;
uint32_t g_cfgGen = 0;

struct Second {
    uint32_t steps = 0, paused = 0;
    float nearHip[kArms] = {1e6f, 1e6f};
    bool tracked[kArms] = {}, rest[kArms] = {};
    float nearWell = 1e6f;
    bool flick = false;
    float roll[kArms] = {};  // degrees, the hardest (`eject flick`)
    Stage stage = Stage::Idle;
    Arm hand = Arm::Left;
    Ammo ammo[kArms];
    bool well[kArms] = {}, withhold[kArms] = {};
    float scale = 0;
    // The weapons' own parts.
    bool plan[kArms] = {}, work[kArms] = {};
    float open[kArms] = {}, nearPart[kArms] = {1e6f, 1e6f};
};
Second g_second;

// ---- The arms' thread --------------------------------------------------------------------------------------------

ReloadFlow g_flow;
BodyFrame g_body;
HipPlace g_hipPlace[kArms];
RackLights g_racks;             // the magazines at the hips
PartLights g_partLights;        // ... and what is to be pressed after them
float g_quickFar[kArms] = {};   // s thumb and grip are held for a quick reload with the gun too far off; -1: the log has it
SimWeapon g_sim[kArms];
KeptWalk g_walk;
PatternPlayer g_felt[kArms];
PartPull g_press[kArms];        // by hand: what it works
PartTeeth g_teeth[kArms];       // ... and when that is a rack
PartReminder g_remind[kArms];   // by weapon
WeaponPlan g_plans[kArms];      // this step's
uint32_t g_planOf[kArms] = {};  // the weapon whose plan was named in the log
bool g_runs[kArms] = {};        // its reload runs by itself, and the log has said so
bool g_gripOurs[kArms] = {};    // a part had this hand's squeeze: till it opens
uint32_t g_usedGen = 0;
double g_last = -1;
bool g_trigger[kArms] = {};
double g_magnetAt = 0, g_missAt = -1e9;
double g_noEjectAt = -1e9;
uint32_t g_seq = 0;
uint32_t g_pairs[kArms] = {};  // carry::ForReload, as last seen
ForGrips g_forGrips;           // ... and what they get back
Config g_words;
uint64_t g_forGripsMs = 0;

vrik::HandGoal g_goal[kArms];  // the player's own, before any pull
struct Pulled {
    bool on = false;
    int side = 0;
    float k = 0;
    V3 grip, thumb, fingers;  // the AC's model
    uint64_t tickMs = 0;
} g_pulled;

// The goal as the arm can follow it (VrikFrame.h eases the last of the reach): the magazine stays in the drawn hand.
V3 Reachable(const vrik::ArmReport& a, V3 grip) {
    const V3 to = grip - a.solved.shoulder;
    const float whole = a.whole;  // with arm_length and arm_stretch
    const float d = vrik::Len(to);
    if (!(d > 1e-3f) || !(whole > 1e-3f)) return grip;
    return a.solved.shoulder + to * (vrik::SoftReach(d, whole, vrik::kSoftShare * whole) / d);
}

// A grip's place: z up out of the fist, y the way the fingers point.
Pose3 Fist(V3 grip, const vrik::HandGoal& g) {
    Place p;
    p.pos = grip;
    p.y = g.fingers;
    p.z = g.thumb;
    return PoseOf(p);
}

// Where the magazines at the hips hang, in the AC's own space: put there as the hands are (body/VrikFrame.h), from the eye
// this frame is drawn from, or they would swim against them. False: not known (no fresh camera write at the AC's eyes).
bool RacksInAc(const Config& c, float scale, Place rack[kArms]) {
    constexpr double kEyeFresh = 0.25;  // s
    camwrite::DrawnEye eye;
    LARGE_INTEGER now, perSecond;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&perSecond);
    if (!g_body.Have() || !camwrite::LastDrawnEye(&eye) ||
        static_cast<double>(now.QuadPart - eye.qpc) > kEyeFresh * static_cast<double>(perSecond.QuadPart))
        return false;
    const float turnC = std::cos(eye.yaw), turnS = std::sin(eye.yaw);
    const auto inAc = [&](V3 cm) {
        const V3 from = camwrite::InStartFrame(eye.ref, stereo::Sub(g_body.Out(cm), eye.head.p)) * scale;
        return vrik::EyeInModel(eye.at, eye.centre + camwrite::YawVec(from, turnC, turnS));
    };
    for (int i = 0; i < kArms; ++i) {
        const RackPose at = RackAt(c.rack, HipDown(c), c.hipBack, i);
        Place p;
        p.pos = inAc(at.mouth);
        p.z = inAc(at.mouth + at.into * 10.0f) - p.pos;
        p.y = inAc(at.mouth + at.along * 10.0f) - p.pos;
        rack[i] = At(p.pos, TurnOf(p));
    }
    return true;
}

// The lights of both for this step, and out to the picture.
void ShowRacks(const Input& in, const Output& out, const Config& c, const Place rack[kArms], bool known, float dt, uint64_t ms) {
    StampedRacks s;
    s.tickMs = ms;
    s.racks.onGun = out.onGun;
    if (in.mode == Mode::Away) {
        g_racks.Reset();
        g_partLights.Reset();
    }
    if (out.tookAt >= 0) g_racks.Taken(out.tookAt);
    float reached[kArms] = {};
    for (int i = 0; i < kArms; ++i) {
        const V3 grip = RackAt(c.rack, HipDown(c), c.hipBack, i).Grip();
        for (int k = 0; k < kArms; ++k) {
            const bool carries = out.flow.stage != Stage::Idle && out.flow.stage != Stage::Parts && static_cast<int>(out.flow.hand) == k;
            if (in.hand[k].tracked && !in.hand[k].behind && !carries) reached[i] = std::max(reached[i], RackNearness(vrik::Len(in.hand[k].body - grip)));
            // A gun that wants one, by its own well.
            if (c.quick > 0 && out.wants[k] && out.quickCm[k] >= 0 && out.quickSide[k] == i)
                reached[i] = std::max(reached[i], RackNearness(out.quickCm[k] - c.quickReach + kRackNear));
        }
    }
    g_racks.Step(out.wants, reached, c.rack.show, in.mode == Mode::Play ? dt : 0.0f, &s.racks);
    for (int i = 0; i < kArms; ++i) {
        s.racks.side[i].at = rack[i];
        if (!known) s.racks.side[i].solid = 0;
    }
    g_partLights.Step(out.partAt, out.parts.weapon, out.partCm, out.partTouched, g_racks.Wave(), in.mode == Mode::Play ? dt : 0.0f, s.racks.part);
    g_racksBox.Write(s);
}

// Said once a try: the hand did its part, the gun is not where the magazine is.
void TellQuickFar(const Output& out, const Config& c, float dt) {
    for (int i = 0; i < kArms; ++i) {
        if (!out.quickFar[i]) g_quickFar[i] = 0;
        else if (g_quickFar[i] >= 0 && (g_quickFar[i] += dt) > 0.6f && out.quickCm[i] < c.quickReach + 40) {
            g_quickFar[i] = -1;
            Log("reload: thumb and grip are held for the quick reload, but the %s gun's magazine well is %.0f cm from the magazine at the %s hip "
                "(within %g takes it: `quick_reach`)", Side(static_cast<Arm>(i)), out.quickCm[i], out.quickSide[i] ? "right" : "left", c.quickReach);
        }
    }
}

// The event's sound and what each hand feels of it (ReloadFeel.h).
void Perform(const Flow& f, const Ammo& a, bool tap, bool rack, const Config& c, double now) {
    const Sensed s = SensedOf(f, a, tap, reloadsound::Recorded(), rack);
    reloadsound::Play(s);
    StartFeel(s, f, c.partsHaptics, now, g_felt);
}

void Buzz(int hand, float strength, float ms, float hz, const Config& c) {
    if (c.haptics > 0 && !exiting::Leaving()) xrinput::Vibrate(hand, std::min(1.0f, strength * c.haptics), ms, hz);
}

void Tell(const Output& out, const Ammo& a, const Config& c, double now, float pitch) {
    const Flow& f = out.flow;
    const char* hand = Side(f.hand);
    const char* weapon = Side(f.eventWeapon);
    const float hip = out.hipCm[static_cast<int>(f.hand)];
    switch (f.event) {
        case Event::Grabbed:
            if (f.own) {
                const int i = static_cast<int>(f.hand);
                char how[96] = "a hand at a hip is enough: `quick_way hold`";
                if (c.quickPush && out.quickCm[i] >= 0)
                    std::snprintf(how, sizeof(how), "its well %.0f cm from the magazine at the %s hip", out.quickCm[i], out.quickSide[i] ? "right" : "left");
                Log("reload: QUICK: the %s arm's weapon itself is at a hip (%.0f cm) with grip and thumb held, %s: loading it (%d of %d in it, %d in "
                    "reserve)", weapon, hip, how, a.inMagazine, a.magazineSize, a.reserve);
                g_magnetAt = now;
                break;
            }
            Log("reload: the %s hand took a magazine %.0f cm from a hip (%s; %.0f from the magazine's place, it moved %.0f cm in the last 0.8 s, the eyes at %.0f deg) for the %s arm's "
                "weapon: %d of %d in it, %d in reserve", hand, hip, out.paired ? c.gripOnly ? "the grip" : "thumb and grip" : out.arrived ? "it came there with it closed" : "a new touch",
                out.grabCm[static_cast<int>(f.hand)], out.movedCm[static_cast<int>(f.hand)], pitch,
                weapon, a.inMagazine, a.magazineSize, a.reserve);
            break;
        case Event::NothingLeft:
            Log("reload: the %s hand at the hip (%.0f cm): nothing left in reserve for the %s arm's weapon", hand, hip, weapon);
            break;
        case Event::OldOut:
            if (f.thrown)
                Log("reload: the %s arm's magazine is THROWN OUT, %d of %d still in it: the gun rolled %.0f deg in a flick", weapon,
                    a.inMagazine, a.magazineSize, out.roll[static_cast<int>(f.eventWeapon)]);
            else Log("reload: the %s arm's old magazine is out (%d left in it)", weapon, a.inMagazine);
            break;
        case Event::MagnetOn:
            g_magnetAt = now;
            Log("reload: the magnet has the %s hand's magazine, %.0f cm from the %s well's line", hand, std::max(out.wellCm, 0.0f), weapon);
            break;
        case Event::MagnetOff:
            if (f.own) {
                Log("reload: the quick reload was let go %.2f s in, before it was home: the magazine is back at the hip", now - g_magnetAt);
                break;
            }
            Log("reload: carried away from the %s well: the magnet let go", weapon);
            break;
        case Event::Seated:
            if (f.partsLeft > 0 && !f.own) {
                Log("reload: SEATED in the %s arm's weapon%s, %.2f s after the magnet took it (%.0f cm/s along the well's line, %.0f in all). NOT loaded "
                    "yet: %d part(s) of it to be shut by hand", weapon, f.perfect ? ", slammed in" : "", now - g_magnetAt, out.pushCm, out.moveCm, f.partsLeft);
            } else if (f.own)
                Log("reload: SEATED in the %s arm's weapon: the quick reload, no bonus; %.2f s from the hip, %s (%.0f cm of push, %g sends it in)",
                    weapon, now - g_magnetAt, !c.quickPush ? "by itself" : out.quickIn ? "PUSHED in" : "it went in by itself", out.quickPushed, c.quickWay);
            else if (f.perfect)
                Log("reload: SEATED in the %s arm's weapon, PERFECT: slammed in at %.0f cm/s along the well's line (%.0f in all), %.2f s after "
                    "the magnet took it: %d round(s) over its %d%s", weapon, out.pushCm, out.moveCm, now - g_magnetAt, f.bonus, a.magazineSize,
                    f.bonus ? ", out of the reserve" : ": the reserve has none to spare, or this weapon takes one at a time");
            else {
                char need[48] = "";
                if (c.slam > 0) std::snprintf(need, sizeof(need), "; %.0f along it is a perfect one", c.slam);
                Log("reload: SEATED in the %s arm's weapon, %.2f s after the magnet took it: the hand pushed at %.0f cm/s at most along the well's "
                    "line, %.0f in all%s", weapon, now - g_magnetAt, out.pushCm, out.moveCm, need);
            }
            break;
        case Event::Dropped: Log("reload: the %s hand's magazine is dropped, nothing lost", hand); break;
        case Event::DryFire:
            Log("reload: the %s trigger on %s%s", weapon, f.part >= 0 ? "a weapon whose part is still open" : "an empty weapon",
                c.withhold ? ": withheld from the game" : "");
            break;
        case Event::PartUp:
            Log("reload: part %d of the %s arm's weapon is open%s", f.part + 1, weapon, f.byHand ? ": the hand has it all the way out" : ": it sprang up");
            break;
        case Event::PartTouched:
            Log("reload: the %s hand is on part %d of the %s arm's weapon, %.0f cm from the place its plan names", hand, f.part + 1, weapon,
                out.partCm[static_cast<int>(f.eventWeapon)]);
            break;
        case Event::PartShut: {
            const PartWork::Last& l = out.lastShut[static_cast<int>(f.eventWeapon)];
            char how[160];
            if (f.byHand)
                std::snprintf(how, sizeof(how), "by the %s hand, %s%s, its way in %.2f s, %.2f s after its turn came%s", hand, l.straight ? "straight in" : "along its way",
                              l.slap ? " with a slap" : "", l.stroke, l.since, l.tries ? ", not in one go" : "");
            else std::snprintf(how, sizeof(how), "by itself (the quick reload, nobody came for %g s, or the weapon was put away)", c.partsWait);
            if (f.partsLeft > 0) Log("reload: part %d of the %s arm's weapon is SHUT %s; %d to go", f.part + 1, weapon, how, f.partsLeft);
            else if (f.perfect)
                Log("reload: part %d of the %s arm's weapon is SHUT %s: LOADED, PERFECT: %d round(s) over its %d", f.part + 1, weapon, how, f.bonus,
                    a.magazineSize);
            else Log("reload: part %d of the %s arm's weapon is SHUT %s: LOADED", f.part + 1, weapon, how);
            break;
        }
        default: break;
    }
}

// Once for each weapon that has one: what the hand is going to meet, in its own centimetres.
void SayPlan(Arm arm, const WeaponPlan& p, float metresACm, const Config& c) {
    std::string s;
    for (int k = 0; k < std::min(p.parts, kMostParts); ++k) {
        const PartStep& t = p.part[k];
        const Way way(t, metresACm, c.partsZone, arm == Arm::Left ? -1.0f : 1.0f);
        char in[48] = "";
        if (way.into) std::snprintf(in, sizeof(in), " or %.1f cm straight into the gun", way.inward);
        const char* kind = way.kind == PartKind::Pull ? "pull it out" : way.kind == PartKind::Turn ? "push it round" : "press it";
        char one[240];
        std::snprintf(one, sizeof(one), "%s%d: bone %d, %s%s, %.1f cm of the hand's%s, met %.2f %.2f %.2f m from the weapon bone, up at %.0f %%",
                      s.empty() ? "" : "; ", k + 1, t.bone, kind, way.tap ? " (a tap)" : "", way.length, in, t.touch.x, t.touch.y, t.touch.z, t.openAt * 100);
        s += one;
    }
    Log("reload: the %s arm's weapon %u has a PLAN, %d part(s) for the hand after the magazine: %s", Side(arm), p.weapon, p.parts, s.c_str());
}

void Count(const Input& in, const Output& out) {
    AcquireSRWLockExclusive(&g_lock);
    Second& s = g_second;
    ++s.steps;
    if (in.mode == Mode::Paused) ++s.paused;
    for (int i = 0; i < kArms; ++i) {
        s.tracked[i] = in.hand[i].tracked;
        s.rest[i] = in.hand[i].rest;
        if (out.hipCm[i] >= 0) s.nearHip[i] = std::min(s.nearHip[i], out.hipCm[i]);
        s.ammo[i] = in.ammo[i];
        s.well[i] = in.well[i].ok;
        s.withhold[i] = out.flow.withhold[i];
        s.roll[i] = std::max(s.roll[i], out.roll[i]);
        s.plan[i] = in.plan[i] != nullptr;
        s.work[i] = out.partWaits[i] || out.partTouched[i];
        if (!s.work[i]) continue;
        s.open[i] = 1 - out.partGone[i];
        if (out.partCm[i] >= 0) s.nearPart[i] = std::min(s.nearPart[i], out.partCm[i]);
    }
    if (out.wellCm >= 0) s.nearWell = std::min(s.nearWell, out.wellCm);
    s.stage = out.flow.stage;
    s.hand = out.flow.hand;
    s.scale = in.scale;
    ReleaseSRWLockExclusive(&g_lock);
}

void Step(double nowSec, const vrik::SolveReport& r) {
    AcquireSRWLockShared(&g_lock);
    const Config c = g_cfg;
    const uint32_t gen = g_cfgGen;
    ReleaseSRWLockShared(&g_lock);
    const uint64_t ms = GetTickCount64();
    if (g_forget.exchange(false, std::memory_order_acq_rel)) {
        g_flow.Reset();
        g_body.Reset();
        for (HipPlace& p : g_hipPlace) p.Reset();
    }
    if (gen != g_usedGen) {
        g_usedGen = gen;
        g_sim[0].Reset(c, kSimLeft);
        g_sim[1].Reset(c, kSimRight);
    }

    Input in;
    in.dt = g_last >= 0 ? static_cast<float>(nowSec - g_last) : 0.0f;
    const float dt = std::clamp(in.dt, 0.0f, kLongStep);
    g_last = nowSec;
    xrinput::HandTouch touch;
    const bool controls = xrinput::NewestTouch(&touch) && touch.focused && ms - touch.tickMs < kFlowMs;
    in.mode = !camwrite::AcEyesOn() ? Mode::Away : (!controls || stereo::gameeyes::SceneStill() ? Mode::Paused : Mode::Play);

    // The AC in the world. Not read: nothing can be placed, so nothing moves on.
    acplace::RigRead rig;
    const auto& t = bridge::Table();
    const bool placed = acplace::ReadRig(bridge::Mem(), t.Get(bridge::Addr::WorldChrMan), t.Get(bridge::Addr::WorldChrManVtable),
                                         t.Get(bridge::Addr::PlayerInsVtable), 0, &rig) == acplace::RigFail::None &&
                        rig.chrIsPlayer && rig.place.hasRot;
    Carrier ac;
    if (placed) {
        const float* q = rig.place.rot;
        ac.pos = rig.place.pos;
        ac.turn = vrik::QNorm({q[0], q[1], q[2], q[3]});
    } else if (in.mode == Mode::Play) {
        in.mode = Mode::Paused;
    }
    const Pose3 carrier{ac.pos, ac.turn};
    in.turn = ac.turn;

    stereo::HeadSnapshot head;
    if (xrstereo::ReadPose(&head) && head.valid) {
        g_body.Step(head.head, dt);
        in.pitch = PitchOf(head.head.q);
    }
    stereo::HandsSnapshot poses;
    const bool havePoses = xrinput::NewestHands(&poses) && ms - poses.tickMs < kFlowMs;
    for (const vrik::ArmReport& a : r.arm)
        if (a.scale > 0.1f) in.scale = a.scale;

    uint32_t pairs[kArms];
    bool behind[kArms];
    carry::ForReload(pairs, behind);  // from a moment ago, in this same camera write
    for (int i = 0; i < kArms; ++i) {
        const vrik::ArmReport& a = r.arm[i];
        HandIn& h = in.hand[i];
        h.pair = pairs[i] != g_pairs[i];
        g_pairs[i] = pairs[i];
        h.behind = behind[i];
        h.lying = controls && touch.rest[i];
        h.rest = c.gripOnly ? controls && touch.grip[i] == xrinput::kGripPressed : h.lying;
        g_trigger[i] = controls && touch.trigger[i] > (g_trigger[i] ? padmap::kReleaseAt : padmap::kPressAt);
        h.trigger = g_trigger[i];
        h.grip = controls && touch.grip[i] == xrinput::kGripPressed;
        h.tracked = havePoses && poses.valid[i] && a.posed && g_body.Have() && placed;
        if (!h.tracked) continue;
        h.body = g_hipPlace[i].Step(g_body.In(poses.grip[i].p), poses.tracked[i] != 0, dt);
        const Pose3 fist = Fist(Reachable(a, g_goal[i].grip), g_goal[i]);
        const Pose3 world = OutOf(carrier, fist);
        h.world = At(world.pos, world.turn);
        // A part is met by the palm as it is drawn: from the bone to it as the arm was just posed. The bone's own place is the
        // goal's before any pull, or a hand drawn onto a part would be taken for one that pushes it.
        const V3 palm = a.palm - a.goal.grip;
        if (vrik::Len(palm) < vrik::kMostPalm) h.palm = vrik::Rot(vrik::QConj(fist.turn), palm);
    }

    // The weapons and their wells.
    carry::Carry held;
    const bool carried = carry::Latest(&held);
    const AmmoPart ammoPart = g_ammo.load(std::memory_order_acquire);
    const WellPart wellPart = g_well.load(std::memory_order_acquire);
    const EjectPart ejectPart = g_ejects.load(std::memory_order_acquire);
    Ammo real[kArms];
    for (int i = 0; i < kArms; ++i) {
        const Arm arm = static_cast<Arm>(i);
        if (!ammoPart || !ammoPart(arm, &real[i])) real[i].ok = false;
        in.ejects[i] = c.sim || (ejectPart && ejectPart(arm));
        if (c.sim) {
            // The energy blade's trigger fires nothing: no made-up magazine runs empty under it, or it would go dead.
            const bool blade = blade::input::Withheld(i, static_cast<uint32_t>(GetTickCount64()));
            if (in.mode == Mode::Play) g_sim[i].Step(g_trigger[i] && !blade, dt, c);
            in.ammo[i] = g_sim[i].Practice(real[i], c);
            if (in.hand[i].tracked) {
                // Under the fist, going up into it, as a pistol's is.
                const Pose3 fist = PoseOf(in.hand[i].world);
                in.well[i] = At(fist.pos - vrik::Rot(fist.turn, V3{0, 0, kSimWellDown * in.scale / 100}), fist.turn);
            }
        } else {
            in.ammo[i] = real[i];
            // Learned from this reload: it is the game's, and the hands have nothing to do with it.
            const bool runs = real[i].ok && real[i].inMagazine == 0 && RunsFree(arm, real[i].weapon);
            if (runs) in.ammo[i].ok = false;
            if (runs && !g_runs[i])
                Log("reload: the %s arm's weapon %u reloads BY ITSELF this once, to learn its parts from it (at most twice for a new weapon; `learn "
                    "off` forbids it)", Side(arm), real[i].weapon);
            if (runs || (real[i].ok && real[i].inMagazine > 0)) g_runs[i] = runs;
            if (!placed || !wellPart || !wellPart(arm, ac, &in.well[i])) in.well[i].ok = false;
        }
        const GunPart gunPart = g_gun.load(std::memory_order_acquire);
        const PlanPart planPart = g_plan.load(std::memory_order_acquire);
        if (!placed || !gunPart || !gunPart(arm, ac, &in.gun[i])) in.gun[i].ok = false;
        if (c.parts && planPart && in.ammo[i].ok && planPart(arm, in.ammo[i].weapon, &g_plans[i])) in.plan[i] = &g_plans[i];
        if (in.plan[i] && g_planOf[i] != in.ammo[i].weapon) {
            g_planOf[i] = in.ammo[i].weapon;
            SayPlan(arm, g_plans[i], in.scale / 100, c);
        }
        const bool ready = !carried || carry::Ready(held, i);
        in.hand[i].full = ready && real[i].ok;
        if (!ready) in.ammo[i].ok = false;  // in its holster (carry/): it takes no magazine
    }
    Place rack[kArms];
    const bool racked = placed && RacksInAc(c, in.scale, rack);
    for (int i = 0; i < kArms && racked; ++i) {
        const Pose3 p = OutOf(carrier, PoseOf(rack[i]));
        in.rack[i] = At(p.pos, p.turn);
    }

    const Output out = g_flow.Step(in, c);
    const Flow& f = out.flow;
    PartsWanted wanted = out.parts;
    wanted.tickMs = ms;
    g_partsBox.Write(wanted);
    ShowRacks(in, out, c, rack, racked, dt, ms);
    TellQuickFar(out, c, dt);
    g_forGrips = g_flow.Grips(c);
    if (in.mode == Mode::Away) g_forGrips.on = false;
    g_words = c;
    g_forGripsMs = ms;

    // The arm's goal for the next solve, in the AC's own space, so the AC's speed is not in it.
    g_pulled.on = f.pull > 0 && f.pullTo.ok;
    if (g_pulled.on) {
        const Pose3 to = Into(carrier, PoseOf(f.pullTo));
        g_pulled.side = static_cast<int>(f.hand);
        g_pulled.k = f.pull;
        g_pulled.grip = to.pos;
        g_pulled.fingers = vrik::Rot(to.turn, {0, 1, 0});
        g_pulled.thumb = vrik::Rot(to.turn, {0, 0, 1});
        g_pulled.tickMs = ms;
    }

    // Out first: whoever hears of an event reads the Flow it belongs to.
    g_flowBox.Write({f, ms});
    if (f.eventSeq != g_seq) {
        g_seq = f.eventSeq;
        if (f.event != Event::None) {
            const Ammo& a = in.ammo[static_cast<int>(f.eventWeapon)];
            // A part's event is its own weapon's: the hand across from it, whatever the stage's hand has meanwhile.
            Output told = out;
            if (OfParts(f.event) && f.byHand) told.flow.hand = Other(f.eventWeapon);
            Tell(told, a, c, nowSec, in.pitch);
            Perform(told.flow, a, out.eventTap, out.eventPulls, c, nowSec);
            if (const EventPart part = g_event.load(std::memory_order_acquire)) part(f, real);
            if (c.sim && Loads(f)) g_sim[static_cast<int>(f.eventWeapon)].Seated(f.bonus);
            if (c.sim && f.thrown) g_sim[static_cast<int>(f.eventWeapon)].Eject();
        }
    }
    for (int i = 0; i < kArms; ++i) {
        if (in.mode != Mode::Play) g_felt[i].Stop();
        Pulse p, pull;
        const int gun = 1 - i;  // the part this hand works is the other arm's
        const bool plays = in.mode == Mode::Play;
        const bool works = plays && out.partTouched[gun], slide = out.partPulls[gun];
        const Weight heavy = WeightOfPart(in.ammo[gun], out.partTap[gun]);
        const float open = slide && out.partAt[gun] >= 0 ? out.parts.open[gun][out.partAt[gun]] : 0.0f;
        bool pulls = g_press[i].Next(works && !slide, out.partGone[gun], heavy, nowSec, &pull);
        pulls = g_teeth[i].Next(works && slide, open, heavy, &pull) || pulls;
        if (g_remind[i].Due(plays && out.partWaits[i], nowSec) && c.hint) g_felt[i].Start(Waits(), Weight::Medium, nowSec, false, c.partsHaptics);
        if (g_felt[i].Next(nowSec, &p)) Buzz(i, p.strength, p.ms, p.hz, c);
        else if (pulls && !g_felt[i].Busy(nowSec)) {
            sound::HoldHand(i, static_cast<uint32_t>(pull.ms));  // a lit blade's hum in that hand waits
            Buzz(i, pull.strength * c.partsHaptics, pull.ms, pull.hz, c);
        }
        else if (out.hint[i] && c.hint) Buzz(i, 0.5f, 25, 0, c);  // Genkō's "near" (src/xr/HeadTracking.cpp), felt in a fight: a grip now has it
    }
    if (out.miss != Miss::None && nowSec - g_missAt > 0.5) {
        const int i = static_cast<int>(out.missHand);
        const float cm = out.hipCm[i];
        if (out.miss != Miss::NotAtHip || (cm >= 0 && cm < c.zone + kNearMiss)) {
            g_missAt = nowSec;
            Log("reload: the %s thumb came down %.0f cm from a hip, %.0f ahead of it (within %.0f and at most %.0f ahead takes): %s",
                Side(out.missHand), cm, in.hand[i].body.z, c.zone, c.front, MissText(out.miss));
            if (out.miss == Miss::NotAtHip || out.miss == Miss::StillIn) Buzz(i, 0.3f, 40, 0, c);  // Genkō's near miss
        }
    }
    if (out.noEject && nowSec - g_noEjectAt > 5) {
        g_noEjectAt = nowSec;
        Log("reload: a gun was flicked, but its magazine stays in: that needs `hold on` (or `sim`)");
    }

    const uint32_t tick = static_cast<uint32_t>(ms);
    triggerhold::Publish(f.withhold[0], f.withhold[1], tick);
    for (int i = 0; i < kArms; ++i) g_gripOurs[i] = in.mode == Mode::Play && (out.partGrip[i] || (g_gripOurs[i] && in.hand[i].grip));
    triggerhold::PublishGrips(g_gripOurs[0], g_gripOurs[1], tick);
    float x = 0, y = 0;
    const bool keep = g_walk.Step(c.keepWalk && in.mode == Mode::Play, f.stage != Stage::Idle && f.stage != Stage::Parts && f.hand == Arm::Left,
                                  controls ? touch.stickX : 0.0f, controls ? touch.stickY : 0.0f, dt, &x, &y);
    triggerhold::PublishWalk(keep, x, y, tick);
    Count(in, out);
}

// ---- Our thread --------------------------------------------------------------------------------------------------------

std::wstring g_dir;
std::string g_text;
bool g_hadFile = false;
bool g_waitingLogged = false;
uint32_t g_saidWithheld = 0;

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    dir.resize(slash == std::wstring::npos ? 0 : slash + 1);
    return dir;
}

bool ReadText(std::string* out) {
    HANDLE f = CreateFileW((g_dir + kFile).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char buf[4096];
    DWORD got = 0;
    const BOOL ok = ReadFile(f, buf, sizeof(buf), &got, nullptr);
    CloseHandle(f);
    if (!ok) return false;
    out->assign(buf, got);
    return true;
}

void PollFile() {
    std::string text;
    const bool has = ReadText(&text);
    if (has == g_hadFile && text == g_text) return;
    g_hadFile = has;
    g_text = text;
    ConfigParse p;
    if (has) p = ParseConfig(text);
    AcquireSRWLockExclusive(&g_lock);
    g_cfg = p.config;
    ++g_cfgGen;
    ReleaseSRWLockExclusive(&g_lock);
    g_learns.store(p.config.on && p.config.parts && p.config.learn, std::memory_order_release);
    g_on.store(p.config.on, std::memory_order_release);
    g_waitingLogged = false;
    if (!p.config.on) g_forget.store(true, std::memory_order_release);
    if (!has) {
        Log("reload: %ls is gone: off, every trigger is the player's", kFile);
        return;
    }
    Log("reload: %ls: %s%s%s%s%s", kFile, p.notes.c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str(),
        p.others.empty() ? "" : "; not the hands' words: ", p.others.c_str());
    const bool ammo = g_ammo.load(std::memory_order_acquire), well = g_well.load(std::memory_order_acquire);
    if (p.config.on && !p.config.sim && (!ammo || !well))
        Log("reload: this build does not read the game's %s: no magazine is given; write `sim` to feel the hands",
            ammo ? "magazine wells" : (well ? "ammunition" : "ammunition and magazine wells"));
}

const char* StageText(Stage s) {
    switch (s) {
        case Stage::InHand: return "a magazine in the hand, ";
        case Stage::Magnet: return "the magnet has it, ";
        case Stage::Seating: return "going in, ";
        case Stage::Parts: return "a part to be shut by the hand, ";
        default: return "no magazine";
    }
}

void OnceASecond() {
    AcquireSRWLockExclusive(&g_lock);
    Second s = g_second;
    g_second = Second{};
    const bool log = g_cfg.log;
    s.flick = g_cfg.flick > 0;
    ReleaseSRWLockExclusive(&g_lock);
    if (!s.steps) {
        if (!g_waitingLogged && camwrite::AcEyesOn()) {
            g_waitingLogged = true;
            Log("reload: waiting for the arms: rubiconvr_vrik.txt needs `arms on` (the magazine is in the AC's hand)");
        }
        return;
    }
    g_waitingLogged = false;
    if (!log) return;
    char hand[kArms][64], gun[kArms][64];
    for (int i = 0; i < kArms; ++i) {
        if (!s.tracked[i]) std::snprintf(hand[i], sizeof(hand[i]), "not tracked");
        else std::snprintf(hand[i], sizeof(hand[i]), "%.0f cm%s", s.nearHip[i] < 1e5f ? s.nearHip[i] : -1.0f, s.rest[i] ? " (thumb down)" : "");
        const Ammo& a = s.ammo[i];
        if (!a.ok) std::snprintf(gun[i], sizeof(gun[i]), "not read");
        else std::snprintf(gun[i], sizeof(gun[i]), "%d/%d +%d%s%s", a.inMagazine, a.magazineSize, a.reserve, s.well[i] ? "" : ", no well",
                           s.withhold[i] ? ", trigger withheld" : "");
    }
    char roll[64] = "";
    if (s.flick) std::snprintf(roll, sizeof(roll), ", hardest roll L %.0f, R %.0f deg", s.roll[0], s.roll[1]);
    char well[48] = "";
    if (s.nearWell < 1e5f) std::snprintf(well, sizeof(well), ", nearest %.0f cm from the well's line", s.nearWell);
    char part[2][72] = {};
    for (int i = 0; i < kArms; ++i)
        if (s.work[i])
            std::snprintf(part[i], sizeof(part[i]), ", its part %.0f %% open, a hand %.0f cm from it", s.open[i] * 100,
                          s.nearPart[i] < 1e5f ? s.nearPart[i] : -1.0f);
        else if (s.plan[i]) std::snprintf(part[i], sizeof(part[i]), ", a plan");
    const uint32_t withheld = triggerhold::Withheld();
    Log("reload: %s%s%s; nearest to a hip L %s, R %s; weapons L %s%s, R %s%s; %u steps%s, scale %.2f, %u dry reads withheld%s",
        StageText(s.stage), s.stage == Stage::Idle ? "" : Side(s.hand), well, hand[0], hand[1], gun[0], part[0], gun[1], part[1], s.steps,
        s.paused ? " (some paused)" : "", s.scale, withheld - g_saidWithheld, roll);
    g_saidWithheld = withheld;
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("reload");
    uint64_t lastSecond = 0;
    while (!exiting::Leaving()) {
        PollFile();
        if (g_on.load(std::memory_order_acquire)) {
            // Out of play (the garage, no AC): a magazine in the hand is forgotten.
            if (!camwrite::AcEyesOn()) g_forget.store(true, std::memory_order_release);
            const uint64_t now = GetTickCount64();
            if (now - lastSecond >= 1000) {
                lastSecond = now;
                OnceASecond();
            }
        }
        cleanexit::Pause(250);
    }
    return 0;
}

}  // namespace

void Use(const Parts& parts) {
    g_ammo.store(parts.ammo, std::memory_order_release);
    g_well.store(parts.well, std::memory_order_release);
    g_event.store(parts.event, std::memory_order_release);
    g_ejects.store(parts.ejects, std::memory_order_release);
}

void Use(const PartSources& parts) {
    g_gun.store(parts.gun, std::memory_order_release);
    g_plan.store(parts.plan, std::memory_order_release);
    g_free.store(parts.free, std::memory_order_release);
}

bool RunsFree(Arm arm, uint32_t weapon) {
    const FreePart part = g_free.load(std::memory_order_acquire);
    return part && g_learns.load(std::memory_order_acquire) && part(arm, weapon);
}

bool LatestParts(PartsWanted* out) {
    PartsWanted w;
    if (!g_on.load(std::memory_order_acquire) || !g_partsBox.Read(&w) || GetTickCount64() - w.tickMs > kFlowMs) return false;
    *out = w;
    return true;
}

bool LatestRacks(Racks* out) {
    StampedRacks s;
    if (!g_on.load(std::memory_order_acquire) || !g_racksBox.Read(&s) || GetTickCount64() - s.tickMs > kFlowMs) return false;
    *out = s.racks;
    return true;
}

bool LatestFlow(Flow* out) {
    Stamped s;
    if (!g_on.load(std::memory_order_acquire) || !g_flowBox.Read(&s) || GetTickCount64() - s.tickMs > kFlowMs) return false;
    *out = s.flow;
    return true;
}

namespace hands {

bool Grips(ForGrips* out, Config* words) {
    if (!g_on.load(std::memory_order_acquire) || !g_forGrips.on || GetTickCount64() - g_forGripsMs > kFlowMs) return false;
    *out = g_forGrips;
    *words = g_words;
    return true;
}

void PullGoal(int side, vrik::HandGoal* goal) {
    if (!g_on.load(std::memory_order_acquire) || side < 0 || side >= kArms) return;
    g_goal[side] = *goal;
    const Pulled& p = g_pulled;
    if (!p.on || p.side != side || GetTickCount64() - p.tickMs > kFlowMs) return;
    goal->grip = vrik::Lerp(goal->grip, p.grip, p.k);
    goal->fingers = vrik::UnitOr(vrik::Lerp(goal->fingers, p.fingers, p.k), p.fingers);
    goal->thumb = vrik::UnitOr(vrik::Lerp(goal->thumb, p.thumb, p.k), p.thumb);
}

void AfterArms(double nowSec, const vrik::SolveReport& r) {
    if (!g_on.load(std::memory_order_acquire)) {
        g_pulled.on = false;
        return;
    }
    Step(nowSec, r);
}

}  // namespace hands

void Start() {
    if (g_started.exchange(true)) return;
    g_dir = ExeDir();
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
    Log("reload: watching for %ls (reloads by hand; off without it)", kFile);
}

}  // namespace rv::reload
