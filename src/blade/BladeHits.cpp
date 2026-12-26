// The blade's hits' thread (blade/BladeHits.h, docs/BLADE.md): the switch file, the blades the hand gives, the log. What is
// hit and for how much is pure and tested (blade_sweep_selftest): blade/BladeSweep.h, HitsConfig.h, HitEngine.h, and the
// game's objects, bridge/TargetObjects.h and TargetWrite.h.
//
// The thread sleeps until a blade comes in (50 ms at most while it is on, 250 ms while it is off). A lit blade costs a few
// small guarded reads for each enemy near; who is near is looked up five times a second, and only while a blade is lit
// or the probe is on.
#include "blade/BladeHits.h"

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <string>
#include <unordered_map>

#include "blade/BladeFile.h"
#include "blade/HitEngine.h"
#include "blade/HitsConfig.h"
#include "blade/KillSlowLive.h"
#include "body/CamRig.h"
#include "bridge/Bridge.h"
#include "common/Log.h"
#include "render/CamWrite.h"
#include "xr/StereoPose.h"

namespace rv::blade::hits {
namespace {

namespace layout = bridge::layout;
static_assert(layout::kModulePhysics == acplace::rig::kPhysicsModule && layout::kPhysicsPos == acplace::rig::kPhysPos &&
              layout::kPhysicsState == acplace::rig::kPhysState && layout::kPhysicsStateMatch == acplace::rig::kPhysStateMatch &&
              layout::kPhysicsLift == acplace::rig::kPhysYOffset && layout::kChrModules == acplace::rig::kModules);

constexpr uint64_t kLookMs = 200;      // between two looks for who is near
constexpr uint64_t kLitForMs = 1000;   // a blade lit within this keeps them going
constexpr int kMostEvents = 32;
constexpr int kMostLines = 12;         // enemies named each second

std::atomic<bool> g_started{false};
std::atomic<bool> g_on{false};         // the file asks for something: Give() has a use
std::atomic<uint32_t> g_hits{0};       // both arms' cuts so far
HANDLE g_wake = nullptr;
std::wstring g_dir;
stereo::SeqBox<Blade> g_blades[kArms];
stereo::SeqBox<Seen> g_seen[kArms];
struct KilledList {
    int count = 0;
    Killed last[kMostKilled];
};
stereo::SeqBox<KilledList> g_killed;
stereo::SeqBox<Touch> g_touch[kArms];
constexpr uint64_t kBurnsForMs = 100;  // so long after the last look it is over: a blade is looked at once a frame
std::atomic<uint64_t> g_burns[kArms];  // the last look at which it burnt; 0: never

// Swings that arrived: one writer (Land), one reader (our thread).
constexpr uint32_t kMostArrivals = 8;
constexpr uint64_t kArrivalMs = 300;   // an older one is none
Arrival g_arrivals[kMostArrivals];
std::atomic<uint32_t> g_arrived{0}, g_landed{0};

// ---- The thread's own state --------------------------------------------------------------------------------------------

Config g_cfg;
std::string g_text;
bool g_hadFile = false;
HitEngine g_engine;
Seen g_last[kArms];

struct Second {
    int cuts = 0, deeper = 0, burns = 0, kills = 0, refused = 0;
    long long ap = 0, burnt = 0;
    bridge::HurtNo why = bridge::HurtNo::None;
    bool Any() const { return cuts || deeper || burns || refused; }
};
Second g_second[kArms];
std::unordered_map<uint64_t, int> g_apSeen;  // the probe's: by handle
Census g_census;
std::string g_censusSaid;

const char* ArmText(int arm) { return arm == 0 ? "L" : "R"; }
const char* TeamText(uint8_t team) {
    static const char* const names[] = {"none", "host", "guest", "support 1", "support 2", "enemy 1", "enemy 2", "third power", "berserker"};
    return team < sizeof(names) / sizeof(names[0]) ? names[team] : "other";
}
// The low half of a handle names a character well enough for a log.
unsigned Name(uint64_t handle) { return static_cast<unsigned>(handle); }

void PollFile() {
    std::string text;
    const bool has = ReadBladeText(g_dir, &text);
    if (has == g_hadFile && text == g_text) return;
    const bool was = g_cfg.Any();
    g_hadFile = has;
    g_text = text;
    const ConfigParse p = has ? ParseConfig(text) : ConfigParse{};
    g_cfg = p.config;
    g_engine.Reset();
    g_apSeen.clear();
    g_censusSaid.clear();
    slow::Words(has ? text : "");
    if (!has) {
        if (was) Log("blade: hits: neither %ls nor %ls: off", sword::kFile, kBladeFile);
    } else {
        Log("blade: hits: %ls: %s%s%s", BladeFileName(text), p.notes.c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str());
    }
    if (g_cfg.Writes() && !bridge::Has(bridge::Feature::TargetWrite)) {
        Log("blade: hits: the bridge's target write is OFF (rubiconvr_bridge_status.txt says why): log only");
        g_cfg.mode = Mode::Log;
    }
    g_on.store(g_cfg.Any(), std::memory_order_relaxed);
}

void SayCensus() {
    const Census& c = g_census;
    char s[400];
    int n = std::snprintf(s, sizeof(s), "%d characters listed%s, the player's own %s, %d whole, %d of them the player's enemies in range; sides %s", c.listed,
                          c.cut ? " (more than fit)" : "", c.playerListed ? "among them" : "NOT among them", c.whole, c.enemies,
                          c.teams ? "read" : "NOT as known: nobody is an enemy");
    for (int i = 0; i < 16 && n > 0 && n < static_cast<int>(sizeof(s)) - 48; ++i)
        if (c.refused[i]) n += std::snprintf(s + n, sizeof(s) - n, "; %d: %s", c.refused[i], bridge::TargetNoText(static_cast<bridge::TargetNo>(i)));
    if (!c.player) std::snprintf(s, sizeof(s), "the player's AC is not read: nobody is looked for");
    if (g_censusSaid == s) return;
    g_censusSaid = s;
    Log("blade: enemies: %s", s);
}

// The probe: AP at each change, looked at with each look for enemies.
void WatchAp() {
    auto look = [](const bridge::Target& g, const char* who) {
        const auto it = g_apSeen.find(g.handle);
        if (it != g_apSeen.end() && it->second != g.ap)
            Log("blade: AP of %s %08X: %d -> %d (%+d) of %d", who, Name(g.handle), it->second, g.ap, g.ap - it->second, g.apMost);
        g_apSeen[g.handle] = g.ap;
    };
    if (g_apSeen.size() > 512) g_apSeen.clear();
    if (const bridge::Target* mine = g_engine.Mine()) look(*mine, "the PLAYER");
    for (const HitEngine::Near& n : g_engine.Enemies()) look(n.g, "enemy");
}

void SayEnemies() {
    if (const bridge::Target* g = g_engine.Mine())
        Log("blade: the player: AP %d of %d (the HUD must say the same), stagger %.0f of %.0f, side %u (%s), at (%.1f, %.1f, %.1f)", g->ap,
            g->apMost, g->staggerNow, g->staggerMost, g->team, TeamText(g->team), g->pos[0], g->pos[1], g->pos[2]);
    int said = 0;
    for (const HitEngine::Near& n : g_engine.Enemies()) {
        const bridge::Target& g = n.g;
        if (++said > kMostLines) break;
        Log("blade: enemy %08X (class +0x%X, side %u %s) AP %d of %d%s%s, stagger %.0f of %.0f, %.0f m off at (%.1f, %.1f, %.1f)", Name(g.handle),
            g.classRva, g.team, TeamText(g.team), g.ap, g.apMost, g.noDamage ? ", CANNOT BE HURT now" : "", g.noDeath ? ", cannot die" : "",
            g.staggerNow, g.staggerMost, n.away, g.pos[0], g.pos[1], g.pos[2]);
    }
}

// `rules contact`: the blade is out of an enemy.
void OnLeft(const HitEvent& e) {
    const Leaving& g = e.left;
    if (!g.open && g.seconds < 0.1f) return;  // brushed past
    if (g.open) Log("blade: %s: OUT of enemy %08X after %.2f s: the burn took %d AP%s", ArmText(e.arm), Name(e.handle), g.seconds, g.burnt, g_cfg.Writes() ? "" : " (it would have)");
    else if (g.most < 0) Log("blade: %s: it lay on enemy %08X for %.2f s, nothing taken: how fast it went in is NOT KNOWN (the arm was not the pilot's, or it was drawn in there)", ArmText(e.arm),
                             Name(e.handle), g.seconds);
    else Log("blade: %s: it lay on enemy %08X for %.2f s, at the most %.0f m/s into it: %.0f are needed, nothing taken", ArmText(e.arm), Name(e.handle),
                                    g.seconds, g.most, g_cfg.from);
}

void OnEvent(const HitEvent& e, uint64_t now, const Arrival* came = nullptr) {
    if (e.left.any) return OnLeft(e);
    Second& s = g_second[e.arm];
    const bool burnt = g_cfg.contact && e.pay.kind == HitKind::Burn;
    const bool good = e.done.no == bridge::HurtNo::None;
    if (!good) {
        ++s.refused;
        s.why = e.done.no;
    } else {
        s.ap += e.done.before - e.done.after;
        if (burnt) s.burnt += e.done.before - e.done.after;
        if (e.done.killed) ++s.kills;
    }
    if (e.pay.kind == HitKind::Deeper) ++s.deeper;
    if (e.pay.kind == HitKind::Burn) ++s.burns;
    Seen& l = g_last[e.arm];
    if (e.pay.kind == HitKind::Cut) {
        ++s.cuts;
        ++l.count;
        g_hits.fetch_add(1, std::memory_order_relaxed);
        l.share = e.pay.share;
        l.killed = false;
    }
    if (burnt && e.done.killed) {  // the blow that ends it is seen, heard and felt like one
        ++l.count;
        g_hits.fetch_add(1, std::memory_order_relaxed);
        l.share = e.pay.share;
    }
    if (g_cfg.contact) {
        l.contact = e.pay.contact || burnt;
        l.level = e.swing;
        l.way = e.force.way;
        l.stab = Pierces(e.force.way, e.along);
    } else {
        l.contact = false;
    }
    if (e.pay.kind != HitKind::Burn || e.done.killed) {
        l.tickMs = now;
        l.at = e.contact.at;
        l.in = e.contact.in;
        l.share = e.pay.share > l.share ? e.pay.share : l.share;
        l.killed = l.killed || (e.written && e.done.killed);
        l.taken = e.written;
        g_seen[e.arm].Write(l);
    }
    if (e.written && e.done.killed) {
        static KilledList k;  // this thread's own
        for (int i = kMostKilled - 1; i > 0; --i) k.last[i] = k.last[i - 1];
        k.last[0] = {now, e.handle, e.contact.at, e.swing, e.arm};
        if (g_cfg.contact) {
            k.last[0].contact = e.pay.contact || burnt;
            k.last[0].way = e.force.way;
            k.last[0].along = e.along;
        }
        if (k.count < kMostKilled) ++k.count;
        g_killed.Write(k);
        slow::Kill();  // slow motion (KillSlow.h)
    }
    if (e.pay.kind != HitKind::Cut && !e.done.killed && !(came && g_cfg.contact)) return;  // in the second's line
    const char* what = e.written ? (e.done.killed ? "KILLED" : "HIT") : good ? (e.done.killed ? "would have KILLED" : "would have hit") : "hit NOTHING of";
    char how[80] = "by the sweep";
    if (came) std::snprintf(how, sizeof(how), "ON ARRIVAL, after %.1f m in %.2f s", came->way, came->seconds);
    else if (burnt) std::snprintf(how, sizeof(how), "by the BURN, %.2f s in there, %d AP of it", e.pay.seconds, e.pay.burnt);
    else if (e.pay.contact) std::snprintf(how, sizeof(how), "by CONTACT, %.0f m/s into it%s", e.force.into, Pierces(e.force.way, e.along) ? ", the point first" : "");
    char swing[24] = "";  // whose blow it is, unless no swing made it
    if (!burnt && !e.pay.contact) std::snprintf(swing, sizeof(swing), "swing %u ", e.number);
    Log("blade: %s: %s%s: %s enemy %08X (class +0x%X): AP %d -> %d (-%d)%s; %s, %.0f %% of a full hit, swing %.2f, depth %.2f%s%s",
        ArmText(e.arm), swing, how, what, Name(e.handle), e.classRva, e.done.before, e.done.after, e.done.before - e.done.after,
        e.done.held ? ", left at 1" : "", KindText(e.pay.kind), e.pay.share * 100, e.swing, e.contact.depth, good ? "" : ": ",
        good ? "" : bridge::HurtNoText(e.done.no));
}

// The swings that carried the AC to an enemy: after the blades of this wake, so that a sweep that got there first is known.
void Arrivals(bool open, uint64_t now) {
    for (uint32_t i = g_landed.load(std::memory_order_relaxed); i != g_arrived.load(std::memory_order_acquire); ++i) {
        const Arrival a = g_arrivals[i % kMostArrivals];
        g_landed.store(i + 1, std::memory_order_release);
        const char* why = g_cfg.mode == Mode::Off ? "NO hit: `hits off`" : "NO hit: not in play any more";
        if (open && g_cfg.mode != Mode::Off && !(now > a.tickMs && now - a.tickMs > kArrivalMs)) {
            HitEvent e;
            switch (g_engine.Land(bridge::Mem(), bridge::Table(), g_cfg, a.arm, a.swing, a.level, a.handle, a.at, now, &e)) {
                case LandDone::Hit: OnEvent(e, now, &a); continue;
                case LandDone::NoMore: continue;
                case LandDone::Swept: why = "by the sweep already"; break;
                case LandDone::NotKnown: why = "NO hit: that enemy is dead, or not among those near"; break;
            }
        }
        Log("blade: %s: swing %u at enemy %08X, after %.1f m in %.2f s: %s", ArmText(a.arm), a.swing, Name(a.handle), a.way, a.seconds, why);
    }
}

void SaySecond() {
    for (int a = 0; a < kArms; ++a) {
        Second& s = g_second[a];
        if (s.Any())
            Log("blade: %s: this second: %d cuts, %d deeper, %d burns%s, %lld AP %s, %d killed, %d refused%s%s", ArmText(a), s.cuts, s.deeper, s.burns,
                g_cfg.contact && s.burnt ? (" (" + std::to_string(s.burnt) + " AP)").c_str() : "", s.ap, g_cfg.Writes() ? "taken" : "it would have taken", s.kills, s.refused, s.refused ? ", the last: " : "",
                s.refused ? bridge::HurtNoText(s.why) : "");
        s = Second{};
    }
}

DWORD WINAPI Thread(void*) {
    uint64_t lastPoll = 0, lastLook = 0, lastSecond = 0, litAt = 0;
    uint32_t taken[kArms] = {};
    bool wasOpen = false;
    HitEvent events[kMostEvents];
    for (;;) {
        uint64_t now = GetTickCount64();
        if (now - lastPoll >= 250) {
            lastPoll = now;
            PollFile();
        }
        if (!g_cfg.Any()) {
            wasOpen = false;
            g_landed.store(g_arrived.load(std::memory_order_acquire), std::memory_order_release);
            Sleep(250);
            continue;
        }
        WaitForSingleObject(g_wake, 50);
        now = GetTickCount64();
        bridge::Memory& m = bridge::Mem();
        const bridge::AddressTable& t = bridge::Table();
        // The blade cuts only while the head camera is at the AC's eyes, in play: no menu, garage, scene or loading.
        const bool open = g_cfg.mode != Mode::Off && camwrite::AcEyesOn();
        if (wasOpen && !open) g_engine.Reset();
        wasOpen = open;
        for (int a = 0; a < kArms; ++a) {
            const uint32_t writes = g_blades[a].Writes();
            Blade b;
            if (writes == taken[a] || !g_blades[a].Read(&b)) continue;
            taken[a] = writes;
            if (!open || (now > b.tickMs && now - b.tickMs > kMostGapMs)) continue;
            if (b.there && b.on) {
                // Lit after a while: who is near must be known before the first cut.
                if (now - litAt > kLitForMs) lastLook = 0;
                litAt = now;
            }
            if (now - lastLook >= kLookMs && now - litAt <= kLitForMs) {
                lastLook = now;
                g_census = g_engine.Refresh(m, t, g_cfg);
                SayCensus();
                if (g_cfg.enemies) WatchAp();
            }
            const int n = g_engine.Step(m, t, g_cfg, a, b, now, events, kMostEvents, slow::WorldSpeed());
            for (int i = 0; i < n; ++i) OnEvent(events[i], now);
            if (g_engine.Burns(a)) g_burns[a].store(now, std::memory_order_release);
            if (const Contact& c = g_engine.TouchOf(a); c.hit) g_touch[a].Write({now, c.at, c.in, c.depth});
        }
        Arrivals(open, now);
        if (g_cfg.enemies && now - lastLook >= kLookMs) {
            lastLook = now;
            g_census = g_engine.Refresh(m, t, g_cfg);
            SayCensus();
            WatchAp();
        }
        if (now - lastSecond >= 1000) {
            lastSecond = now;
            SaySecond();
            if (g_cfg.enemies) SayEnemies();
        }
    }
}

}  // namespace

void Start() {
    if (g_started.exchange(true)) return;
    if (!bridge::Has(bridge::Feature::TargetRead)) {
        Log("blade: hits: the bridge's target read is OFF (rubiconvr_bridge_status.txt says why): the blade hits nothing this run");
        return;
    }
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_dir = path;
    const size_t slash = g_dir.find_last_of(L"\\/");
    g_dir.resize(slash == std::wstring::npos ? 0 : slash + 1);
    g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_wake) return;
    slow::Start();
    if (HANDLE th = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(th);
    Log("blade: hits: watching for %ls, else %ls (hits log | on | kill, enemies; off without them)", sword::kFile, kBladeFile);
}

uint32_t Give(int arm, const Blade& b) {
    if (arm >= 0 && arm < kArms && g_on.load(std::memory_order_relaxed)) {
        g_blades[arm].Write(b);
        SetEvent(g_wake);
    }
    return g_hits.load(std::memory_order_relaxed);
}

bool Land(const Arrival& a) {
    const uint32_t put = g_arrived.load(std::memory_order_relaxed);
    if (!g_on.load(std::memory_order_relaxed) || put - g_landed.load(std::memory_order_acquire) >= kMostArrivals) return false;
    g_arrivals[put % kMostArrivals] = a;
    g_arrived.store(put + 1, std::memory_order_release);
    SetEvent(g_wake);
    return true;
}

int LastKilled(Killed out[kMostKilled]) {
    KilledList k;
    if (!g_killed.Read(&k)) return 0;
    for (int i = 0; i < k.count; ++i) out[i] = k.last[i];
    return k.count;
}

bool Burning(int arm) {
    if (arm < 0 || arm >= kArms) return false;
    const uint64_t at = g_burns[arm].load(std::memory_order_acquire), now = GetTickCount64();
    return at && (now <= at || now - at <= kBurnsForMs);
}
bool Touching(int arm, Touch* out) { return arm >= 0 && arm < kArms && out && g_touch[arm].Read(out); }
bool Latest(int arm, Seen* out) { return arm >= 0 && arm < kArms && out && g_seen[arm].Read(out); }

}  // namespace rv::blade::hits
