// The sword's push, its threads (push/SwordPush.h, docs/SWORD-PUSH.md): the file, the swing the hand gives, who is near,
// where the reticle is, the log. What pushes, how far, when it ends and when the swing lands is pure and tested
// (push/PushMath.h, PushConfig.h, PushPad.h), and so are the game's objects (bridge/MoveObjects.h): sword_push_selftest.
//
// While the sword is out, one thread looks for the game's next step every millisecond or two (one small read) and hands it
// one velocity for each; otherwise it sleeps 50 ms, and 250 without the file. When it stops, the game drops the push by
// itself. Who is near is another thread's: one look at everybody in the world takes some 80 ms in the running game (run66),
// and a short swing was over in that time.
//
// A soft lunge (push/SoftLunge.h) needs each of its asks taken. The game's step looks for one early in its frame and clears the flag late (+0x84F8BF, +0x851050),
// so an ask written in between is lost, and the last one's velocity goes on: in run71 up to eight frames at a time. So while a soft one runs, the thread looks for
// the game's step all the time around the moment it is due (World::Await), and the log says how many asks came in time.
#include "push/SwordPush.h"
#include "common/Switches.h"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "aim/ReticleRay.h"
#include "blade/Blade.h"
#include "blade/BladeEnergy.h"
#include "blade/BladeHits.h"
#include "blade/BladeRide.h"
#include "blade/BladeWeapon.h"
#include "blade/KillSlowLive.h"
#include "bridge/WeaponRows.h"
#include "blade/HitEngine.h"
#include "bridge/Bridge.h"
#include "bridge/EnergyObjects.h"
#include "bridge/MoveObjects.h"
#include "body/LockOn.h"
#include "comfort/MotionLive.h"
#include "comfort/SteadyLive.h"
#include "common/Log.h"
#include "input/StickFrame.h"
#include "push/PushConfig.h"
#include "push/PushMath.h"
#include "push/PushPad.h"
#include "push/SoftLunge.h"
#include "render/CamWrite.h"
#include "xr/StereoPose.h"
#include "xr/XrStereo.h"
#include "xr/XrUi.h"

namespace rv::swordpush {
namespace {

using bridge::AskNo;
using bridge::Channel;
using bridge::MoveFrame;
using bridge::Mover;

constexpr uint64_t kPollMs = 250;      // the file, and the AC's modules
constexpr DWORD kAroundMs = 80;        // between two looks for who is near
constexpr double kAroundFor = 1.0;     // seconds: an older look says nothing
constexpr float kReticleUp = 2.2f;     // degrees over straight ahead (docs/SHOULDER-AIM.md), when no picture of ours tells
constexpr double kStillFor = 0.1;      // seconds without a step of the game's: it stands still
constexpr double kBoostFor = 0.12;     // how long `way boost` holds the button
constexpr double kEnergyAfter = 0.4;   // when `way boost` looks at what it cost
constexpr double kAwaitFrom = 0.004, kAwaitTo = 0.004;  // seconds around the game's next step in which a soft lunge looks for it all the time
constexpr float kViewFrom = 8;         // metres: a shorter soft lunge does not close the view beforehand

std::atomic<bool> g_started{false};
std::wstring g_dir;
bool g_canWrite = false;

// ---- The thread's own state --------------------------------------------------------------------------------------------

Config g_cfg;
std::string g_text;
bool g_hadFile = false;

double Now() {
    static const double tick = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return 1.0 / static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * tick;
}

bool ReadText(std::string* out) { return switches::Read(g_dir + kFile, out); }

unsigned Name(uint64_t handle) { return static_cast<unsigned>(handle); }

// ---- Who is near ---------------------------------------------------------------------------------------------------------

struct Around {
    double at = -1;
    float took = 0;       // seconds
    int n = 0;
    bool haveMine = false;
    bridge::Target mine, near1[blade::hits::HitEngine::kMostNear];
};
stereo::SeqBox<Around> g_around;
std::atomic<bool> g_looking{false};
std::atomic<float> g_range{200};
HANDLE g_lookNow = nullptr;

DWORD WINAPI LookThread(void*) {
    static blade::hits::HitEngine engine;
    static Around a;
    for (;;) {
        WaitForSingleObject(g_lookNow, g_looking.load(std::memory_order_relaxed) ? kAroundMs : INFINITE);
        if (!g_looking.load(std::memory_order_relaxed)) continue;
        blade::hits::Config range;
        range.range = g_range.load(std::memory_order_relaxed);
        const double from = Now();
        engine.Refresh(bridge::Mem(), bridge::Table(), range);
        a.at = Now();
        a.took = static_cast<float>(a.at - from);
        a.haveMine = engine.Mine() != nullptr;
        if (a.haveMine) a.mine = *engine.Mine();
        a.n = 0;
        for (const auto& e : engine.Enemies())
            if (a.n < blade::hits::HitEngine::kMostNear) a.near1[a.n++] = e.g;
        g_around.Write(a);
    }
}

// The AC and its movement, looked up again a few times a second.
struct World {
    Mover mover;
    bridge::Player player;
    bridge::Target me;       // the AC as the last look for who is near found it
    lockon::AcPlace place;
    AirWatch air;
    Proof proof;
    MoveFrame frame;
    uint32_t step = 0;
    bool haveFrame = false;
    double frameAt = 0;
    double beat = 0;         // real seconds from one step to the next, evened
    std::string why;

    void Look(bridge::Memory& m, const bridge::AddressTable& t) {
        player = bridge::Player::Find(m, t);
        const uint64_t p = player.Valid() ? player.Address() : 0;
        if (mover.Owned() && mover.player() == p) return;
        const char* no = "";
        mover = Mover::Find(m, t, p, &no);
        place = lockon::AcPlace{};
        air = AirWatch{};
        proof = Proof{};
        haveFrame = false;
        if (why != no) {
            why = no;
            if (!why.empty() && p) Log("push: %s: no push", no);
        }
    }
    // True at each new step of the game's.
    bool Next(double now) {
        uint32_t s = 0;
        MoveFrame f;
        if (!mover.Step(&s) || (haveFrame && s == step) || !mover.Read(&f)) return false;
        if (haveFrame && f.step == step + 1) beat = beat > 0 ? beat + (std::clamp(now - frameAt, beat * 0.5, beat * 2.0) - beat) * 0.125 : std::min(now - frameAt, 0.05);
        step = f.step;
        frame = f;
        haveFrame = true;
        frameAt = now;
        proof.Step(f.step, f.at, f.real, f.dt);
        air.Step({f.airTime, f.real, f.dt});
        return true;
    }
    // Right before the game's next step is due: looks for it until it is there, or is late. False: not so near yet, or not known.
    bool Await() const {
        const double due = frameAt + beat;
        double now = Now();
        if (!haveFrame || !(beat > 0) || now < due - kAwaitFrom || now > due + kAwaitTo) return false;
        for (uint32_t s = 0; now <= due + kAwaitTo; now = Now()) {
            if (!mover.Step(&s) || s != step) return true;
            for (int i = 0; i < 32; ++i) YieldProcessor();
        }
        return true;
    }
    bool Locked(V3* at) {
        float p[3];
        if (!haveFrame || !player.Position(p)) return false;
        lockon::PlaceIn in;
        in.physOk = true;
        in.phys = frame.at;
        in.point = {p[0], p[1], p[2]};
        in.player = player.Address();
        const lockon::PlaceOut o = place.Tick(in);
        *at = o.at;
        return o.ok && o.target;
    }
    bool Alive(bridge::Memory& m, const bridge::AddressTable& t) const {
        if (me.chr && me.chr == mover.player()) return bridge::StillUp(m, me);
        bridge::Target g;
        return bridge::ReadTarget(m, t, mover.player(), &g) == bridge::TargetNo::None && !g.dead && g.loaded;
    }
};

// The line of sight through the reticle: of the picture on the screen now, as the shoulder weapons take it (aim/ShotAim.cpp);
// without one of ours, the newest camera, and the reticle a little over straight ahead.
bool SightNow(V3* eye, V3* dir, const char** how) {
    const stereo::aer::Tag tag = camwrite::TagPresentBack(0);
    if (tag.Usable() && tag.native) {
        shots::DrawnEyes e;
        std::memcpy(e.world.f, tag.world, sizeof(e.world.f));
        e.shift = tag.shift;
        e.left = tag.view;
        ui::HudPlace hud;
        stereo::HeadSnapshot head;
        shots::SightRay ray;
        const bool panel = xrui::HudPlaceNow(&hud) && xrstereo::ReadPose(&head) && head.valid;
        if (panel ? shots::PanelRay(e, head.head.p, hud, shots::kReticleU, shots::kReticleV, &ray)
                  : shots::PictureRay(e, shots::kReticleU, shots::kReticleV, &ray)) {
            *eye = ray.origin;
            *dir = ray.dir;
            *how = panel ? "on its panel" : "in the picture";
            return true;
        }
    }
    camwrite::CameraCandidate c[camwrite::kCandidates];
    const size_t n = camwrite::CameraCandidates(c, camwrite::kCandidates);
    const camwrite::CameraCandidate* best = nullptr;
    for (size_t i = 0; i < n && !best; ++i)
        if (c[i].source == 0) best = &c[i];
    if (!best && n) best = &c[0];
    if (!best) return false;
    const V3 up{best->world[4], best->world[5], best->world[6]}, fwd{best->world[8], best->world[9], best->world[10]};
    *dir = fwd * std::cos(kReticleUp * camwrite::kDegToRad) + up * std::sin(kReticleUp * camwrite::kDegToRad);
    *eye = {best->world[12], best->world[13], best->world[14]};
    *how = "near the middle of the view";
    return Len(*dir) > 0.5f;
}

float EnergyNow(bridge::Memory& m, const bridge::AddressTable& t, uint64_t player) {
    const char* why = "";
    bridge::EnergyState s;
    const bridge::EnergyModule e = bridge::EnergyModule::Find(m, t, player, &why);
    return e.Valid() && e.Read(&s, &why) ? s.Gauge() : -1;
}

// The price of a lunge (`lunge` in the sword's file: `rules contact`, where a swing itself is free). False: there is not so much energy left, and
// nothing is taken: the last drops would only empty the generator. What cannot be read or taken is free, as the blade is.
bool PayLunge(bridge::Memory& m, const bridge::AddressTable& t, uint64_t player) {
    blade::Tuning price;
    if (!blade::LatestTuning(&price) || !(price.lunge > 0)) return true;
    const float left = EnergyNow(m, t, player);
    if (left >= 0 && left < price.lunge) return false;
    const char* why = "";
    blade::ChargeEnergy(price.lunge, &why);
    return true;
}

struct Running {
    Push push;
    Aim aim;
    bridge::Target foe;      // its place is read again each frame
    bool haveFoe = false;
    bool air = false;
    Way way = Way::Velocity;
    bool sim = false;
    bool soft = false;       // begins and ends softly (push/SoftLunge.h)
    soft::Pace pace;         // the enemy's speed, for that
    uint32_t swing = 0;
    float strength = 0;
    float peak = 0;          // m/s the AC went that way
    int frames = 0, given = 0, waited = 0, set = 0;  // set: the game set the velocity itself in that many
    uint8_t setHow = 0;
    double from = 0, looked = 0;
};

// What the pilot's eyes get of one push: the AC's change of speed from frame to frame, in the pilot's own metres; and whether the game took the asks. For the log.
struct Felt {
    bool on = false, soft = false, waits = false;
    uint32_t swing = 0;
    V3 last, asked;
    float way = 0, end = 0;  // at the most, m/s: while it ran, and after it
    int asks = 0, taken = 0, after = 0;
    void Begin(uint32_t number, bool softly, V3 sees) {
        *this = Felt{};
        on = true;
        soft = softly;
        swing = number;
        last = sees;
    }
    void Asked(V3 v) {
        ++asks;
        asked = v;
        waits = true;
    }
    // One step of the game's. False: over.
    bool Step(const MoveFrame& f, float world, bool runs, bool ends) {
        const V3 sees = f.real * (world / soft::kYours);
        float& most = runs ? way : end;
        most = std::max(most, Len(sees - last));
        last = sees;
        if (waits) taken += Len(f.added - asked) < 0.01f;
        waits = false;
        after = runs || ends ? 0 : after + 1;
        return after < 3;
    }
    void Say() {
        on = false;
        if (g_cfg.log)
            Log("push: swing %u: felt: %.1f m/s of yours from one frame to the next at the most, %.1f as it ended (%s); the game took %d of %d asks in time", swing, way, end,
                soft ? "SOFTLY" : "hard", taken, asks);
    }
};

class Pusher {
public:
    void Tick(bridge::Memory& m, const bridge::AddressTable& t, double now, World& w, bool open, const blade::Blade* b) {
        // Its last swing spent, the sword goes in by itself (blade/Sword.h): that swing's push goes on.
        const bool out = open && b && ((b->there && b->on) || b->why == blade::Off::Used) && g_cfg.on;
        const bool fresh = w.Next(now);
        float strength = 0;
        SwingDo act = SwingDo::None;
        if (b) {
            act = trigger_.Step({out, b->swings, b->swingTop, b->swungAt, now}, g_cfg, &strength);
            meet_.Level(b->swings, b->swing);
        }
        if (felt_.on && fresh && !felt_.Step(w.frame, blade::slow::WorldSpeed(), r_.push.Runs(), letGo_.On())) felt_.Say();
        if (!out) {
            if (r_.push.Runs()) Finish(End::Shut, now, w, open);
            meet_.Clear();
        }
        if (r_.push.Runs() && !r_.sim && !w.proof.Proven()) Finish(End::Gone, now, w);  // another AC, or not its velocity after all
        if (act == SwingDo::Skip && g_cfg.on && g_cfg.log)
            Log("push: swing %u at %.0f m/s: no push: %s (%.2f s after it was counted)", trigger_.Number(), trigger_.Peak(), SkippedText(trigger_.Why()),
                b->swungAt > 0 ? now - b->swungAt : -1.0);
        if (act == SwingDo::Raise) Stronger(m, now, w, *b, strength);
        if (act == SwingDo::Start) {
            Begin(m, t, now, w, *b, strength);  // with its first step
        } else if (r_.push.Runs()) {
            if (fresh) Go(m, t, now, w);
            else if (now - w.frameAt > kStillFor) Finish(End::Late, now, w);
        }
        if (letGo_.On()) LettingGo(m, t, now, w, open, fresh);
        if (fresh && meet_.Any()) Meet(m, now, w, b);
        Boost(m, t, now, w, out);
    }
    bool Busy() const { return r_.push.Runs() || letGo_.On() || felt_.on || meet_.Any() || boostUntil_ > 0 || costAt_ > 0; }
    // A soft one runs: every step of the game's counts.
    bool Tight() const { return (r_.soft && r_.push.Runs()) || letGo_.On(); }
    void Drop(double now, World& w) {
        if (r_.push.Runs()) Finish(End::Shut, now, w);
        if (letGo_.On()) Rest(w);
        felt_.on = false;
        meet_.Clear();
        pad::Publish(false, 0, GetTickCount());
        boostUntil_ = costAt_ = 0;
    }

private:
    void Begin(bridge::Memory& m, const bridge::AddressTable& t, double now, World& w, const blade::Blade& b, float strength) {
        if (r_.push.Runs()) Finish(End::Next, now, w, true);  // a soft one lets go, unless this one goes on from it below
        auto no = [&](const char* why) {
            if (g_cfg.log) Log("push: swing %u at %.0f m/s: no push: %s", b.swings, trigger_.Peak(), why);
        };
        Around* const near1 = &around_;
        if (!g_around.Read(near1) || now - near1->at > kAroundFor) *near1 = Around{};
        else if (near1->haveMine) w.me = near1->mine;
        if (!w.haveFrame || now - w.frameAt > kStillFor) return no(w.why.empty() ? "the game stands still" : w.why.c_str());
        if (!w.Alive(m, t)) return no("the AC is not there, or down");
        Running r;
        r.way = g_cfg.way;
        r.sim = g_cfg.sim;
        r.swing = b.swings;
        r.strength = strength;
        r.from = r.looked = now;
        if (r.way != Way::Boost && !r.sim) {
            if (!g_canWrite) return no("the bridge's movement write is OFF (rubiconvr_bridge_status.txt says why)");
            if (!w.proof.Proven()) {
                char s[220];
                const V3 went = w.proof.Went(), said = w.proof.Said();
                std::snprintf(s, sizeof(s),
                              "the velocity is not proven yet: %d of %d looks agree, %d are needed (the last: in ten frames it came (%.2f, %.2f, "
                              "%.2f) m, the velocity said (%.2f, %.2f, %.2f))",
                              w.proof.Good(), w.proof.Seen(), Proof::kEnough, went.x, went.y, went.z, said.x, said.y, said.z);
                return no(s);
            }
        }
        AimIn a = Here(w, {});
        const char* reticle = "";
        if (!SightNow(&a.eye, &a.view, &reticle)) return no("the view is not known");
        a.air = r.air = w.air.Air();
        a.locked = w.Locked(&a.lockPoint);
        Foe foes[blade::hits::HitEngine::kMostNear];
        int n = 0;
        for (int i = 0; i < near1->n; ++i) {
            bridge::Target g = near1->near1[i];
            if (!bridge::StillUp(m, g) || !bridge::ReadPlace(m, g.physics, g.chr, g.pos)) continue;  // the dead are nobody's next
            index_[n] = g;
            foes[n++] = FoeOf(g);
        }
        r.aim = Choose(a, foes, n, g_cfg);
        r.haveFoe = r.aim.foe >= 0;
        if (r.haveFoe) r.foe = index_[r.aim.foe];
        const MoveFrame& f = w.frame;
        const bool pulls = r.way == Way::Velocity && Pulls(g_cfg, r.aim, a.air, strength);
        comfort::Config words;
        r.soft = r.way == Way::Velocity && !r.sim && comfort::LatestConfig(&words) && comfort::SoftLunge(words);
        const Softly softly = Doing(w);
        const Softly* const s = r.soft ? &softly : nullptr;
        const bool runs = pulls ? r.push.Pull(g_cfg, strength, a.air, r.aim, f.own, now, s) : r.push.Start(g_cfg, strength, a.air, r.aim, f.own, now, s);
        if (g_cfg.log) {
            char whom[200];
            if (r.haveFoe)
                std::snprintf(whom, sizeof(whom), " %08X, %.0f m off, %.0f deg beside the reticle (%s)%s", Name(r.foe.handle), r.aim.gap, r.aim.off, reticle,
                              a.locked && r.aim.at != At::Locked ? "; the lock is on another" : "");
            else
                std::snprintf(whom, sizeof(whom), " (%d enemies known, a look for them took %.0f ms; the reticle is %s%s)", n, near1->took * 1000, reticle,
                              r.aim.at == At::Locked ? "; the lock is on none of them" : "");
            Log("push: swing %u at %.0f m/s (strength %.2f), %s (%.2f s off the ground, up %.1f m/s, movement %u), at %s%s: %s%.1f m in %.2f s, on "
                "%.0f m/s of its own that way; way %s%s%s",
                b.swings, trigger_.Peak(), strength, a.air ? "in the AIR" : "on the ground", f.airTime, f.real.y, f.state, AtText(r.aim.at), whom,
                pulls ? runs ? "PULLED to it: " : "in reach already: " : runs ? "" : "NONE, too near: ", runs ? r.push.Distance() : 0.0f,
                runs ? r.push.Seconds() : 0.0f, r.push.Base(), WayText(r.way), r.sim ? ", SIM: not moved" : "", r.soft ? ", SOFTLY" : "");
        }
        // Only the way to an enemy has a price: the step a swing in the empty air gives is part of the swing.
        if (runs && pulls && !r.sim && !PayLunge(m, t, w.mover.player())) return no("too little energy is left for a lunge");
        if (r.way == Way::Boost) {
            const bool fits = runs && r.aim.reaches && r.aim.room >= g_cfg.quickRoom;
            if (!fits) return no("a quick boost needs an enemy, and more room (quick_room)");
            boostYaw_ = std::atan2(r.aim.way.x, r.aim.way.z) * 57.29578f;
            boostUntil_ = now + kBoostFor;
            costAt_ = now + kEnergyAfter;
            energy_ = EnergyNow(m, t, w.mover.player());
            boostSim_ = r.sim;
            boostFrom_ = f.at;
            return;
        }
        r_ = r;
        if (pulls) Owe(now, b);
        if (!runs) return;
        letGo_.Stop();  // it goes on from what the last one still does
        if (felt_.on) felt_.Say();
        if (!r.sim) felt_.Begin(r.swing, r.soft, f.real * (softly.world / soft::kYours));
        if (r.soft && r.push.Distance() >= kViewFrom) comfort::steady::OnLunge();
        Go(m, t, now, w);
    }
    // What a push of ours still does to the AC, and how fast the world runs.
    static Softly Doing(const World& w) { return {w.frame.real - w.frame.own, blade::slow::WorldSpeed()}; }

    // The same swing got faster. A stronger one reaches further: one that was too weak for the magnet may be strong enough now.
    // And when the wind-up has had its way already, the cut has its own.
    void Stronger(bridge::Memory& m, double now, World& w, const blade::Blade& b, float strength) {
        if (r_.swing != b.swings || !r_.swing) return;
        r_.strength = strength;
        const bool runs = r_.push.Runs();
        if (!runs && !w.haveFrame) return;
        const Softly softly = Doing(w);
        const Softly* const s = r_.soft ? &softly : nullptr;
        if (r_.haveFoe && !(runs && r_.push.Pulling()) && r_.way == Way::Velocity && bridge::StillUp(m, r_.foe) && Reaim(m, w) &&
            Pulls(g_cfg, r_.aim, r_.air, strength) && r_.push.Pull(g_cfg, strength, r_.air, r_.aim, w.frame.own, now, s)) {
            Again(now, runs);
            if (!r_.sim) PayLunge(m, bridge::Table(), w.mover.player());  // it was none until now
            if (g_cfg.log)
                Log("push: swing %u is at %.0f m/s now (strength %.2f): PULLED to %08X: %.1f m in %.2f s", r_.swing, trigger_.Peak(), strength,
                    Name(r_.foe.handle), r_.push.Distance(), r_.push.Seconds());
            Owe(now, b);
        } else if (runs) {
            r_.push.Raise(g_cfg, strength, r_.aim.room, now);
        } else if (r_.way != Way::Boost && r_.push.More(g_cfg, strength, r_.aim.at == At::Ahead ? 1e9f : r_.aim.room, w.frame.own, now, s)) {
            Again(now, false);
            if (g_cfg.log)
                Log("push: swing %u is at %.0f m/s now (strength %.2f): another %.1f m in %.2f s", r_.swing, trigger_.Peak(), strength, r_.push.Distance(),
                    r_.push.Seconds());
        }
    }
    void Again(double now, bool ran) {
        r_.from = r_.looked = now;
        letGo_.Stop();
        if (!ran) r_.frames = r_.given = r_.waited = r_.set = 0, r_.setHow = 0, r_.peak = 0;
    }

    // The AC as the last frame left it, for a way to somebody.
    AimIn Here(const World& w, V3 view) const {
        AimIn a;
        a.ac = w.frame.at;
        if (w.me.height > 0) a.acHeight = w.me.height;
        a.view = view;
        return a;
    }
    static Foe FoeOf(const bridge::Target& g) {
        Foe f;
        f.at = {g.pos[0], g.pos[1], g.pos[2]};
        f.radius = g.radius > 0 ? g.radius : 3.5f;
        f.height = g.height > 0 ? g.height : 10;
        f.handle = g.handle;
        return f;
    }
    // Where the enemy is now. False: gone.
    bool Reaim(bridge::Memory& m, World& w) {
        AimIn a = Here(w, r_.aim.way);
        a.air = r_.air;  // as it began: a push that lands goes on level all the same (the floor stops the rest)
        Foe foe;
        if (r_.haveFoe) {
            if (!bridge::ReadPlace(m, r_.foe.physics, r_.foe.chr, r_.foe.pos)) return false;
            foe = FoeOf(r_.foe);
        } else {
            V3 at;
            if (!w.Locked(&at)) return false;
            foe.at = at;
            foe.radius = kLockRadius;
        }
        WayTo(a, foe, g_cfg, &r_.aim);
        return true;
    }

    // One step of the game's: where the enemy is now, and the velocity for the next one.
    void Go(bridge::Memory& m, const bridge::AddressTable& t, double now, World& w) {
        const MoveFrame& f = w.frame;
        if (now - r_.looked > 0.03) {  // the AC and the enemy: alive, and still the same ones
            r_.looked = now;
            const bool alive = w.Alive(m, t);
            if (!alive || (r_.haveFoe && !bridge::StillUp(m, r_.foe))) return Finish(End::Gone, now, w, alive);
        }
        if (r_.aim.at != At::Ahead && !Reaim(m, w)) return Finish(End::Gone, now, w, true);
        ++r_.frames;
        r_.set += f.set != 0;
        r_.setHow |= f.set;
        r_.peak = std::max(r_.peak, Dot(f.real, r_.aim.way));
        PushIn in;
        in.now = now;
        in.dt = f.dt;
        in.own = f.own;
        in.real = f.real;
        in.way = r_.aim.way;
        in.room = r_.aim.room;
        if (r_.soft) {
            if (r_.haveFoe) in.foe = r_.pace.Step(FoeOf(r_.foe).at, f.step, f.dt);
            in.world = blade::slow::WorldSpeed();
            if (Meetings::One* one = meet_.Find(r_.swing)) one->until = std::max(one->until, now + 0.5);  // in slow motion it takes longer
        }
        PushOut o;
        const End e = r_.push.Step(in, &o);
        if (e != End::None) return Finish(e, now, w, e != End::Stuck);
        // For the hands: how far along to the enemy (blade/BladeRide.h). A plain push has nobody at its end.
        if (r_.push.Pulling() && !r_.sim) blade::ride::Pull(r_.push.Gone() / std::max(r_.push.Gone() + r_.aim.room, 1.0f), static_cast<uint32_t>(GetTickCount64()));
        const V3 ask = r_.way == Way::Carry ? r_.aim.way * o.total : o.ask;
        if (r_.sim || Len(ask) <= 0.05f) return;
        const AskNo no = w.mover.Ask(r_.way == Way::Carry ? Channel::Carry : Channel::Add, ask);
        if (no == AskNo::None) ++r_.given, felt_.Asked(ask);
        else if (no == AskNo::NotTaken) ++r_.waited;
        else if (no == AskNo::Others) Finish(End::Taken, now, w);
        else {
            Log("push: the ask was refused: %s", bridge::AskNoText(no));
            Finish(End::Gone, now, w);
        }
    }

    // `softly`: a soft one may let go of the AC bit by bit. Not at a wall, in a menu, or with another AC: there it ends at once, as the others do.
    void Finish(End e, double now, World& w, bool softly = false) {
        r_.push.Stop();
        if (softly && r_.soft && r_.given) {
            letGo_.Begin(r_.push.Easing(), r_.aim.way, now);
            looked_ = now;
        } else if (!r_.sim && r_.given && e != End::Next) {
            // What still waits is taken back, and the last one is not said twice (the game keeps it for one frame more).
            w.mover.Withdraw();
            if (r_.way == Way::Velocity && e != End::Taken) w.mover.Rest();
        }
        // A pull that ends anywhere else than at the enemy: what is owed to it is due now or never.
        if (e != End::Close && e != End::Next)
            if (Meetings::One* o = meet_.Find(r_.swing)) o->until = now;
        if (g_cfg.log)
            Log("push: swing %u: %s: %.1f of %.1f m given in %.2f s and %d frames (%d asked, %d waited, the game set the velocity itself in %d (%u)); the AC went %.1f m that way, at most %.0f m/s; "
                "%.1f m to the enemy's hull%s",
                r_.swing, EndText(e), r_.push.Given(), r_.push.Distance(), now - r_.from, r_.frames, r_.given, r_.waited, r_.set, r_.setHow, r_.push.Gone(), r_.peak,
                r_.aim.at == At::Ahead ? -1.0f : r_.aim.gap, r_.sim ? " (SIM)" : "");
    }

    // What is left of a soft push, a frame at a time (soft::LetGo), and then nothing.
    void LettingGo(bridge::Memory& m, const bridge::AddressTable& t, double now, World& w, bool open, bool fresh) {
        if (!open || !w.proof.Proven() || now - w.frameAt > kStillFor) return Rest(w);
        if (!fresh || r_.push.Runs()) return;
        if (now - looked_ > 0.03) {
            looked_ = now;
            if (!w.Alive(m, t)) return Rest(w);
        }
        V3 ask;
        if (!letGo_.Step(w.frame.real - w.frame.own, w.frame.dt, blade::slow::WorldSpeed(), now, &ask)) return Rest(w);
        const AskNo no = w.mover.Ask(Channel::Add, ask);
        if (no == AskNo::None) felt_.Asked(ask);
        else if (no != AskNo::NotTaken) letGo_.Stop();  // the game moves the AC itself now
    }
    void Rest(World& w) {
        letGo_.Stop();
        w.mover.Withdraw();
        w.mover.Rest();
    }

    // ---- The swing lands

    void Owe(double now, const blade::Blade& b) {
        if (!g_cfg.meet || r_.sim) return;
        const double until = now + (r_.push.Runs() ? r_.push.Seconds() + Push::kPullOver : 0.0) + 0.5;
        if (Meetings::One* o = meet_.Find(b.swings)) {  // the same swing again: what it gave stays given
            o->until = std::max(o->until, until);
            return;
        }
        bool full = true;
        for (const Meetings::One& o : meet_.All()) full &= o.swing != 0;
        if (full && g_cfg.log) Log("push: swing %u: two older ones are on their way still: the older of them is dropped, NO hit", b.swings);
        // One that is on its way to the same enemy still comes with this one's pull; to another, it does not get there.
        for (Meetings::One& o : meet_.All())
            if (o.swing) o.until = o.handle == r_.foe.handle ? std::max(o.until, until) : now;
        owed_[meet_.Owe(b.swings, b.arm, r_.foe.handle, b.swing, r_.aim.gap, now, until)] = r_.foe;
    }
    void Meet(bridge::Memory& m, double now, World& w, const blade::Blade* b) {
        for (int i = 0; i < Meetings::kMost; ++i) {
            Meetings::One& o = meet_.All()[i];
            if (!o.swing) continue;
            bridge::Target& g = owed_[i];
            if (!bridge::StillUp(m, g) || !bridge::ReadPlace(m, g.physics, g.chr, g.pos)) {
                if (o.given < 0 && g_cfg.log) Log("push: swing %u: NO hit: %08X is dead or gone", o.swing, Name(o.handle));
                o = Meetings::One{};
                continue;
            }
            const Foe foe = FoeOf(g);
            Aim a;
            const AimIn here = Here(w, {0, 0, 1});
            WayTo(here, foe, g_cfg, &a);
            const bool still = !b || !b->on || b->swings != o.swing || b->swing < 0.02f;
            if (Meetings::Due(o, a.gap, still, now, g_cfg)) {
                blade::hits::Arrival r;
                r.arm = o.arm;
                r.swing = o.swing;
                r.level = o.level;
                r.handle = o.handle;
                const V3 on = Axis(foe, here.ac.y + here.acHeight * 0.5f), me = here.ac + V3{0, here.acHeight * 0.5f, 0};
                const V3 at = on + Unit(me - on, {0, 1, 0}) * foe.radius;
                r.at = {at.x, at.y, at.z};
                r.way = std::max(0.0f, o.way - a.gap);
                r.seconds = static_cast<float>(now - o.from);
                r.tickMs = GetTickCount64();
                if (!blade::hits::Land(r) && o.given < 0 && g_cfg.log)
                    Log("push: swing %u: arrived at %08X, but NO hit: the blade's hits are off", o.swing, Name(o.handle));
                o.given = o.level;
            }
            if (o.given >= 0 ? now - o.from > SwingTrigger::kGrows + 0.2 : now > o.until) {
                if (o.given < 0 && g_cfg.log)
                    Log("push: swing %u: NO hit: %.1f m from %08X's hull after %.2f s, and %.1f m are needed", o.swing, a.gap, Name(o.handle), now - o.from,
                        g_cfg.stopShort + kMeet);
                o = Meetings::One{};
            }
        }
    }

    // `way boost`: the button and the stick for a moment, then what it cost.
    void Boost(bridge::Memory& m, const bridge::AddressTable& t, double now, World& w, bool out) {
        if (boostUntil_ > 0) {
            float pitch = 0, yaw = 0;
            const uint32_t ms = GetTickCount();
            const bool there = out && now < boostUntil_ && bridge::ChrCam::Find(m, t).Follow().CamRot(&pitch, &yaw);
            if (!boostSim_) pad::Publish(there, pad::StickFor(boostYaw_, yaw * 57.29578f, stickframe::MoveDeg(ms)), ms);
            if (!there) boostUntil_ = 0;
        }
        if (costAt_ > 0 && now >= costAt_) {
            costAt_ = 0;
            const float e = EnergyNow(m, t, w.mover.player());
            if (g_cfg.log)
                Log("push: swing: a quick boost: %.1f m in %.1f s, energy %.0f -> %.0f; %u of the game's reads had it%s", Len(w.frame.at - boostFrom_),
                    kEnergyAfter, energy_, e, pad::Served(), boostSim_ ? " (SIM: not pressed)" : "");
        }
    }

    SwingTrigger trigger_;
    Running r_;
    soft::LetGo letGo_;
    Felt felt_;
    double looked_ = 0;      // while it lets go: when the AC was last seen alive
    Meetings meet_;
    bridge::Target owed_[Meetings::kMost];  // the enemies of meet_'s
    Around around_;
    bridge::Target index_[blade::hits::HitEngine::kMostNear];
    double boostUntil_ = 0, costAt_ = 0;
    float boostYaw_ = 0, energy_ = -1;
    bool boostSim_ = false;
    V3 boostFrom_;
};

void PollFile(Pusher& p, World& w, double now) {
    std::string text;
    const bool has = ReadText(&text);
    if (has == g_hadFile && text == g_text) return;
    const bool was = g_cfg.Any();
    p.Drop(now, w);
    g_hadFile = has;
    g_text = text;
    const ConfigParse c = has ? ParseConfig(text) : ConfigParse{};
    g_cfg = c.config;
    if (!has) {
        if (was) Log("push: %ls is gone: off", kFile);
        return;
    }
    Log("push: %s%s%s", c.notes.c_str(), c.errors.empty() ? "" : "; IGNORED: ", c.errors.c_str());
}

// `probe`: once a second, and at each change of ground and air, what the game says beside what the AC does.
void Probe(const World& w, double now, bool newFrame) {
    static double last = 0;
    static int said = 0;
    static bool was = false;
    if (!newFrame) return;
    const MoveFrame& f = w.frame;
    const bool air = f.airTime > AirWatch::kOff;
    const bool turned = air != was && said < 8;
    was = air;
    if (!turned && now - last < 1) return;
    if (now - last >= 1) last = now, said = 0;
    ++said;
    Log("push: probe%s: at (%.2f, %.2f, %.2f), velocity (%.1f, %.1f, %.1f), its own (%.1f, %.1f, %.1f), added (%.1f, %.1f, %.1f); off the ground %.2f s, "
        "stands %d, touches %d, no fall %d, movement %u; frame %.4f s; the velocity: %d of %d looks agree%s",
        turned ? (air ? ": OFF THE GROUND" : ": ON THE GROUND") : "", f.at.x, f.at.y, f.at.z, f.real.x, f.real.y, f.real.z, f.own.x, f.own.y, f.own.z,
        f.added.x, f.added.y, f.added.z, f.airTime, f.stands, f.touches, f.noFall, f.state, f.dt, w.proof.Good(), w.proof.Seen(),
        w.proof.Proven() ? ", proven" : "");
}

// `weapons`: every weapon of the game's, once: how many of each type, and each melee one with its name.
bool g_weaponsSaid = false;
void TellWeapons() {
    const char* why = "";
    bridge::Memory& m = bridge::Mem();
    const auto all = bridge::rows::List(m, bridge::Table(), &why);
    if (all.empty()) {
        Log("push: weapons: no list: %s", why);
        return;
    }
    int types[256] = {}, first[256] = {};
    for (const auto& w : all)
        if (!types[w.row.type & 255]++) first[w.row.type & 255] = w.id;
    std::string line;
    for (int i = 0; i < 256; ++i) {
        char s[64];
        std::snprintf(s, sizeof(s), " | 0x%02X: %d, from %d", i, types[i], first[i]);
        if (types[i]) line += s;
    }
    Log("push: weapons: %zu rows, by type%s", all.size(), line.c_str());
    int said = 0;
    for (const auto& w : all) {
        const bool melee = blade::IsMelee(w.id, w.row.type), shield = w.row.type == blade::kShieldType || w.row.type == blade::kShieldType2;
        if ((!melee && !shield) || said >= 150) continue;
        ++said;
        Log("push: weapons: %d, type 0x%02X, %s '%s' (magazine %d, cooling %.0f)", w.id, w.row.type, melee ? "melee" : "perhaps a shield",
            bridge::rows::NameOf(m, bridge::Table(), w.id).c_str(), w.row.magazine, w.row.cooling);
    }
}

DWORD WINAPI Thread(void*) {
    static World w;
    static Pusher p;
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*CREATE_WAITABLE_TIMER_HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
    uint64_t lastPoll = 0, lastLook = 0;
    bool wasProven = false, wasOn = false;
    for (;;) {
        const uint64_t ms = GetTickCount64();
        double now = Now();
        if (ms - lastPoll >= kPollMs && !p.Tight()) {  // not in the middle of a soft lunge: half a second at the most
            lastPoll = ms;
            PollFile(p, w, now);
        }
        if (!g_cfg.Any()) {
            Sleep(250);
            continue;
        }
        if (g_cfg.weapons && !g_weaponsSaid) TellWeapons();
        g_weaponsSaid = g_cfg.weapons;
        const bool open = camwrite::AcEyesOn();  // in play: no menu, garage, scene or loading
        blade::Blade b;
        const bool have = blade::Latest(&b);
        const bool lit = have && b.on, look = open && (lit || p.Busy());
        if (look != g_looking.load(std::memory_order_relaxed)) {
            g_range.store(std::max({g_cfg.reach, g_cfg.magnetAir.most, g_cfg.magnetGround.most}) + 40, std::memory_order_relaxed);  // to the hull of a large one
            g_looking.store(look, std::memory_order_relaxed);
            SetEvent(g_lookNow);
        }
        if (open || p.Busy()) {
            bridge::Memory& m = bridge::Mem();
            const bridge::AddressTable& t = bridge::Table();
            if (ms - lastLook >= kPollMs || (lit && !wasOn)) {
                lastLook = ms;
                w.Look(m, t);
            }
            const uint32_t step = w.step;
            p.Tick(m, t, now, w, open, have ? &b : nullptr);
            if (w.proof.Proven() != wasProven) {
                wasProven = w.proof.Proven();
                Log("push: the velocity is %s", wasProven ? "the AC's: a swing may push" : "NOT the AC's (any more): no push");
            }
            if (g_cfg.probe) Probe(w, now, w.step != step);
        }
        wasOn = lit;
        if (p.Tight() && w.Await()) continue;
        const bool fast = p.Busy() || (open && (lit || g_cfg.probe || !w.proof.Proven()));
        if (fast && timer) {
            LARGE_INTEGER due;
            due.QuadPart = -10000;  // 1 ms
            if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
                WaitForSingleObject(timer, 20);
                continue;
            }
        }
        Sleep(fast ? 1 : 50);
    }
}

}  // namespace

void Start() {
    if (g_started.exchange(true)) return;
    if (!bridge::Has(bridge::Feature::MoveRead) || !bridge::Has(bridge::Feature::TargetRead)) {
        Log("push: the bridge's movement read or target read is OFF (rubiconvr_bridge_status.txt says why): a swing moves nothing this run");
        return;
    }
    g_canWrite = bridge::Has(bridge::Feature::MoveWrite);
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_dir = path;
    const size_t slash = g_dir.find_last_of(L"\\/");
    g_dir.resize(slash == std::wstring::npos ? 0 : slash + 1);
    g_lookNow = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_lookNow) return;
    if (HANDLE th = CreateThread(nullptr, 0, LookThread, nullptr, 0, nullptr)) CloseHandle(th);
    if (HANDLE th = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(th);
    Log("push: watching for %ls (each sword swing moves the AC at the enemy; off without it)", kFile);
}

}  // namespace rv::swordpush
