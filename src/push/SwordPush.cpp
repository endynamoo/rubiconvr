// The sword's push, its thread (push/SwordPush.h, docs/SWORD-PUSH.md): the file, the swing the hand gives, who is near, the
// log. What pushes, how far and when it ends is pure and tested (push/PushMath.h, PushConfig.h, PushPad.h), and so are the
// game's objects (bridge/MoveObjects.h): sword_push_selftest.
//
// While the sword is out, the thread looks for the game's next step every millisecond or two (one small read) and hands it one
// velocity for each; otherwise it sleeps 50 ms, and 250 without the file. When it stops, the game drops the push by itself.
#include "push/SwordPush.h"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>

#include "blade/Blade.h"
#include "blade/HitEngine.h"
#include "bridge/Bridge.h"
#include "bridge/EnergyObjects.h"
#include "bridge/MoveObjects.h"
#include "body/LockOn.h"
#include "common/Log.h"
#include "input/StickFrame.h"
#include "push/PushConfig.h"
#include "push/PushMath.h"
#include "push/PushPad.h"
#include "render/CamWrite.h"

namespace rv::swordpush {
namespace {

using bridge::AskNo;
using bridge::Channel;
using bridge::MoveFrame;
using bridge::Mover;

constexpr uint64_t kPollMs = 250;      // the file, and who is near
constexpr double kStillFor = 0.1;      // seconds without a step of the game's: it stands still
constexpr double kBoostFor = 0.12;     // how long `way boost` holds the button
constexpr double kEnergyAfter = 0.4;   // when `way boost` looks at what it cost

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

bool ReadText(std::string* out) {
    HANDLE f = CreateFileW((g_dir + kFile).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char buf[8192];
    DWORD got = 0;
    const BOOL ok = ReadFile(f, buf, sizeof(buf), &got, nullptr);
    CloseHandle(f);
    if (!ok) return false;
    out->assign(buf, got);
    return true;
}

unsigned Name(uint64_t handle) { return static_cast<unsigned>(handle); }

// The AC, its movement and who is near, looked up again a few times a second.
struct World {
    Mover mover;
    bridge::Player player;
    blade::hits::HitEngine engine;
    lockon::AcPlace place;
    AirWatch air;
    Proof proof;
    MoveFrame frame;
    uint32_t step = 0;
    bool haveFrame = false;
    double frameAt = 0;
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
        step = f.step;
        frame = f;
        haveFrame = true;
        frameAt = now;
        proof.Step(f.step, f.at, f.real, f.dt);
        air.Step({f.airTime, f.real, f.dt});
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
        bridge::Target me;
        return bridge::ReadTarget(m, t, mover.player(), &me) == bridge::TargetNo::None && !me.dead && me.loaded;
    }
};

// The view as it is drawn: the newest camera that is ours, else the game's.
bool ViewNow(V3* eye, V3* fwd) {
    camwrite::CameraCandidate c[camwrite::kCandidates];
    const size_t n = camwrite::CameraCandidates(c, camwrite::kCandidates);
    const camwrite::CameraCandidate* best = nullptr;
    for (size_t i = 0; i < n && !best; ++i)
        if (c[i].source == 0) best = &c[i];
    if (!best && n) best = &c[0];
    if (!best) return false;
    *fwd = {best->world[8], best->world[9], best->world[10]};
    *eye = {best->world[12], best->world[13], best->world[14]};
    return Len(*fwd) > 0.5f;
}

float EnergyNow(bridge::Memory& m, const bridge::AddressTable& t, uint64_t player) {
    const char* why = "";
    bridge::EnergyState s;
    const bridge::EnergyModule e = bridge::EnergyModule::Find(m, t, player, &why);
    return e.Valid() && e.Read(&s, &why) ? s.Gauge() : -1;
}

struct Running {
    Push push;
    Aim aim;
    bridge::Target foe;      // its place is read again each frame
    bool haveFoe = false;
    Way way = Way::Velocity;
    bool sim = false;
    uint32_t swing = 0;
    float peak = 0;          // m/s the AC went that way
    int frames = 0, given = 0, waited = 0;
    double from = 0, looked = 0;
};

class Pusher {
public:
    void Tick(bridge::Memory& m, const bridge::AddressTable& t, double now, World& w, bool open, const blade::Blade* b) {
        const bool out = open && b && b->there && b->on && g_cfg.on;
        // Its last swing spent, the sword goes in by itself (blade/Sword.h): that swing's push goes on.
        const bool spent = open && b && b->why == blade::Off::Used && g_cfg.on;
        const bool fresh = w.Next(now);
        SwingIn in;
        in.on = out;
        in.now = now;
        if (b) in.arm = b->arm, in.swings = b->swings, in.tipSpeed = b->tipSpeed;
        float strength = 0;
        const SwingDo act = trigger_.Step(in, g_cfg, &strength);
        if (r_.push.Runs() && !out && !spent) Finish(End::Shut, now, w);
        if (r_.push.Runs() && !r_.sim && !w.proof.Proven()) Finish(End::Gone, now, w);  // another AC, or not its velocity after all
        if (act == SwingDo::Raise && r_.push.Runs()) r_.push.Raise(g_cfg, strength, r_.aim.room);
        if (act == SwingDo::Start) {
            Begin(m, t, now, w, *b, strength);  // with its first step
        } else if (r_.push.Runs()) {
            if (fresh) Go(m, t, now, w);
            else if (now - w.frameAt > kStillFor) Finish(End::Late, now, w);
        }
        Boost(m, t, now, w, out || spent);
    }
    bool Busy() const { return r_.push.Runs() || boostUntil_ > 0 || costAt_ > 0; }
    void Drop(double now, World& w) {
        if (r_.push.Runs()) Finish(End::Shut, now, w);
        pad::Publish(false, 0, GetTickCount());
        boostUntil_ = costAt_ = 0;
        trigger_ = SwingTrigger{};
    }

private:
    void Begin(bridge::Memory& m, const bridge::AddressTable& t, double now, World& w, const blade::Blade& b, float strength) {
        if (r_.push.Runs()) Finish(End::Next, now, w);
        auto no = [&](const char* why) {
            if (g_cfg.log) Log("push: swing %u at %.0f m/s: no push: %s", b.swings, trigger_.Peak(), why);
        };
        if (!w.haveFrame || now - w.frameAt > kStillFor) return no(w.why.empty() ? "the game stands still" : w.why.c_str());
        if (!w.Alive(m, t)) return no("the AC is not there, or down");
        Running r;
        r.way = g_cfg.way;
        r.sim = g_cfg.sim;
        r.swing = b.swings;
        r.from = now;
        if (r.way != Way::Boost && !r.sim) {
            if (!g_canWrite) return no("the bridge's movement write is OFF (rubiconvr_bridge_status.txt says why)");
            if (!w.proof.Proven()) {
                char s[220];
                const V3 went = w.proof.Went(), said = w.proof.Said();
                std::snprintf(s, sizeof(s),
                              "the velocity is not proven yet: %d of %d frames on the move agree, %d are needed (the last: it came (%.2f, %.2f, "
                              "%.2f) m, the velocity said (%.2f, %.2f, %.2f))",
                              w.proof.Good(), w.proof.Seen(), Proof::kEnough, went.x, went.y, went.z, said.x, said.y, said.z);
                return no(s);
            }
        }
        AimIn a;
        if (!AimNow(w, &a)) return no("the view is not known");
        const auto& around = w.engine.Enemies();
        Foe foes[blade::hits::HitEngine::kMostNear];
        int n = 0;
        for (const auto& e : around) {
            bridge::Target g = e.g;
            if (n >= blade::hits::HitEngine::kMostNear || g.dead || !bridge::ReadPlace(m, g.physics, g.chr, g.pos)) continue;
            index_[n] = g;
            foes[n++] = FoeOf(g);
        }
        r.aim = Choose(a, foes, n, g_cfg);
        r.haveFoe = r.aim.foe >= 0;
        if (r.haveFoe) r.foe = index_[r.aim.foe];
        r.looked = now;
        const MoveFrame& f = w.frame;
        const bool pushes = r.push.Start(g_cfg, strength, a.air, r.aim, f.own, now);
        if (g_cfg.log) {
            char whom[96] = "";
            if (r.haveFoe || r.aim.at == At::Locked)
                std::snprintf(whom, sizeof(whom), " %08X, %.0f m off%s", r.haveFoe ? Name(r.foe.handle) : 0u, r.aim.away, r.aim.reaches ? "" : ", out of reach");
            Log("push: swing %u at %.0f m/s (strength %.2f), %s (%.2f s off the ground, up %.1f m/s, stands %d, touches %d, no fall %d, movement %u), at "
                "%s%s: %s%.1f m in %.2f s, on %.0f m/s of its own that way; way %s%s",
                b.swings, trigger_.Peak(), strength, a.air ? "in the AIR" : "on the ground", f.airTime, f.real.y, f.stands, f.touches, f.noFall, f.state,
                AtText(r.aim.at), whom, pushes ? "" : "NONE, too near: ", r.push.Distance(), r.push.Seconds(), r.push.Base(), WayText(r.way),
                r.sim ? ", SIM: not moved" : "");
        }
        if (!pushes) return;
        if (r.way == Way::Boost) {
            const bool fits = r.aim.reaches && r.aim.room >= g_cfg.quickRoom;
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
        Go(m, t, now, w);
    }

    bool AimNow(World& w, AimIn* a) {
        if (!ViewNow(&a->eye, &a->view)) return false;
        a->ac = w.frame.at;
        const bridge::Target* me = w.engine.Mine();
        if (me && me->height > 0) a->acHeight = me->height;
        a->air = w.air.Air();
        a->locked = w.Locked(&a->lockPoint);
        return true;
    }
    static Foe FoeOf(const bridge::Target& g) {
        Foe f;
        f.at = {g.pos[0], g.pos[1], g.pos[2]};
        f.radius = g.radius;
        f.height = g.height;
        f.handle = g.handle;
        return f;
    }

    // One step of the game's: where the enemy is now, and the velocity for the next one.
    void Go(bridge::Memory& m, const bridge::AddressTable& t, double now, World& w) {
        const MoveFrame& f = w.frame;
        const bool look = now - r_.looked > 0.05;  // the AC and the enemy: alive, and still the same ones
        if (look) {
            r_.looked = now;
            if (!w.Alive(m, t)) return Finish(End::Gone, now, w);
        }
        if (r_.aim.at != At::Ahead) {
            AimIn a;
            a.view = r_.aim.way;
            a.ac = f.at;
            const bridge::Target* me = w.engine.Mine();
            if (me && me->height > 0) a.acHeight = me->height;
            a.air = r_.push.Air();  // as it began: a push that lands goes on level all the same (the floor stops the rest)
            Foe foe;
            if (r_.haveFoe) {
                bridge::Target g;
                if (look && (bridge::ReadTarget(m, t, r_.foe.chr, &g) != bridge::TargetNo::None || g.handle != r_.foe.handle || !g.loaded || g.dead))
                    return Finish(End::Gone, now, w);
                if (!bridge::ReadPlace(m, r_.foe.physics, r_.foe.chr, r_.foe.pos)) return Finish(End::Gone, now, w);
                foe = FoeOf(r_.foe);
            } else {
                V3 at;
                if (!w.Locked(&at)) return Finish(End::Gone, now, w);
                foe.at = at;
                foe.radius = kLockRadius;
            }
            WayTo(a, foe, g_cfg, &r_.aim);
        }
        ++r_.frames;
        r_.peak = std::max(r_.peak, Dot(f.real, r_.aim.way));
        PushIn in;
        in.now = now;
        in.dt = f.dt;
        in.own = f.own;
        in.real = f.real;
        in.way = r_.aim.way;
        in.room = r_.aim.room;
        float add = 0, total = 0;
        const End e = r_.push.Step(in, &add, &total);
        if (e != End::None) return Finish(e, now, w);
        const float give = r_.way == Way::Carry ? total : add;
        if (r_.sim || give <= 0.05f) return;
        const AskNo no = w.mover.Ask(r_.way == Way::Carry ? Channel::Carry : Channel::Add, r_.aim.way * give);
        if (no == AskNo::None) ++r_.given;
        else if (no == AskNo::NotTaken) ++r_.waited;
        else if (no == AskNo::Others) Finish(End::Taken, now, w);
        else {
            Log("push: the ask was refused: %s", bridge::AskNoText(no));
            Finish(End::Gone, now, w);
        }
    }

    void Finish(End e, double now, World& w) {
        r_.push.Stop();
        if (!r_.sim && r_.given && e != End::Next) {
            // What still waits is taken back, and the last one is not said twice (the game keeps it for one frame more).
            w.mover.Withdraw();
            if (r_.way == Way::Velocity && e != End::Taken) w.mover.Rest();
        }
        if (g_cfg.log)
            Log("push: swing %u: %s: %.1f of %.1f m given in %.2f s and %d frames (%d asked, %d waited); the AC went %.1f m that way, at most %.0f m/s; "
                "%.1f m to the enemy's hull%s",
                r_.swing, EndText(e), r_.push.Given(), r_.push.Distance(), now - r_.from, r_.frames, r_.given, r_.waited, r_.push.Gone(), r_.peak,
                r_.aim.at == At::Ahead ? -1.0f : r_.aim.away, r_.sim ? " (SIM)" : "");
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
        "stands %d, touches %d, no fall %d, movement %u; frame %.4f s; the velocity: %d of %d frames agree%s",
        turned ? (air ? ": OFF THE GROUND" : ": ON THE GROUND") : "", f.at.x, f.at.y, f.at.z, f.real.x, f.real.y, f.real.z, f.own.x, f.own.y, f.own.z,
        f.added.x, f.added.y, f.added.z, f.airTime, f.stands, f.touches, f.noFall, f.state, f.dt, w.proof.Good(), w.proof.Seen(),
        w.proof.Proven() ? ", proven" : "");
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
        if (ms - lastPoll >= kPollMs) {
            lastPoll = ms;
            PollFile(p, w, now);
        }
        if (!g_cfg.Any()) {
            Sleep(250);
            continue;
        }
        const bool open = camwrite::AcEyesOn();  // in play: no menu, garage, scene or loading
        blade::Blade b;
        const bool have = blade::Latest(&b);
        const bool lit = have && b.on;
        if (open || p.Busy()) {
            bridge::Memory& m = bridge::Mem();
            const bridge::AddressTable& t = bridge::Table();
            if (ms - lastLook >= kPollMs || (lit && !wasOn)) {
                lastLook = ms;
                w.Look(m, t);
                if (lit && !p.Busy()) {
                    blade::hits::Config range;
                    range.range = g_cfg.reach + 40;  // to the hull of a large one
                    w.engine.Refresh(m, t, range);
                }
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
    if (HANDLE th = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(th);
    Log("push: watching for %ls (each sword swing moves the AC at the enemy; off without it)", kFile);
}

}  // namespace rv::swordpush
