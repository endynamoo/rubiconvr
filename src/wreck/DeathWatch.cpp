// The watch's thread (wreck/DeathWatchLive.h): it carries values from the bridge, the sword's hits, the slash and the guns' rays into the
// rule (wreck/DeathWatch.h, death_watch_selftest), and the deaths out of it. In play it looks every 12 ms: about eight small guarded reads
// for each character near. In a menu, a scene, the garage or on a loading screen everything is forgotten.
#include "wreck/DeathWatchLive.h"

#include <windows.h>

#include <atomic>
#include <string>
#include <vector>

#include "aim/HandRay.h"
#include "blade/Blade.h"
#include "blade/BladeHits.h"
#include "blade/KillSlowLive.h"
#include "bridge/Bridge.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "common/Switches.h"
#include "input/PadSnapshot.h"
#include "render/CamWrite.h"
#include "slash/SwordSlash.h"
#include "wreck/DeathWatch.h"
#include "xr/XrInput.h"

namespace rv::wreck::deaths {
namespace {

constexpr DWORD kEachMs = 12;
constexpr float kRange = 400;

std::atomic<bool> g_started{false}, g_want{false};
std::atomic<void (*)(const Death&)> g_died{nullptr};
std::atomic<void (*)(uint64_t)> g_rose{nullptr};
std::wstring g_file;

// The trail as others may read it: copied out of the watch's own a few times a second.
SRWLOCK g_trailLock = SRWLOCK_INIT;
GroundTrail& TheTrail() {  // under g_trailLock; never destroyed
    static GroundTrail& t = *new GroundTrail;
    return t;
}

V3 Of(blade::P3 p) { return {p.x, p.y, p.z}; }
template <class T>  // slash's own vector
V3 From(const T& v) { return {v.x, v.y, v.z}; }

bool HasWord(const std::string& text, const char* word) {
    size_t i = 0;
    while (i < text.size()) {
        const size_t end = std::min(text.find('\n', i), text.size());
        std::string line = text.substr(i, end - i);
        line = line.substr(0, line.find('#'));
        const size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
        if (a != std::string::npos && _stricmp(line.substr(a, b - a + 1).c_str(), word) == 0) return true;
        i = end + 1;
    }
    return false;
}

// The blade of the last moments: the plane it turned in, where it is, how fast it went.
struct Swing {
    uint64_t tickMs = 0;
    V3 dir, normal, at;
    float step = 0, level = 0;
    bool stab = false, any = false;
};

class Watch {
public:
    void Step(uint64_t now, bool say) {
        DeathFrame f;
        f.nowMs = now;
        f.worldSpeed = blade::slow::WorldSpeed();
        for (int h = 0; h < 2; ++h) {
            aim::HandRay r{};
            if (!aim::LatestRay(h, &r) || !r.valid || now > r.tickMs + 1000) continue;
            f.gun[h] = {true, {r.origin[0], r.origin[1], r.origin[2]}, {r.dir[0], r.dir[1], r.dir[2]}};
        }
        Blade(now, &f);
        if (!reader_.Look(bridge::Mem(), bridge::Table(), kRange, &f, &looks_)) {
            rule_.Reset();
            return;
        }
        Slash(now, &f);
        Kills(now);
        out_.clear();
        rule_.Step(f, looks_, &out_);
        if (!out_.empty() || now - shared_ >= 250) {
            shared_ = now;
            AcquireSRWLockExclusive(&g_trailLock);
            TheTrail() = reader_.trail;
            ReleaseSRWLockExclusive(&g_trailLock);
        }
        for (const Death& d : out_) {
            if (say) Say(d, f);
            if (const auto fn = g_died.load(std::memory_order_acquire); fn && d.by != By::Other) fn(d);
        }
        for (const uint64_t handle : rule_.Risen()) {
            Log("deaths: enemy %08X was dead and has AP again", static_cast<unsigned>(handle));
            if (const auto fn = g_rose.load(std::memory_order_acquire)) fn(handle);
        }
    }
    // `forget`: the ground too. A pause keeps it; a load may bring another place.
    void Reset(bool forget) {
        rule_.Reset();
        reader_.Reset();
        swing_ = {};
        if (forget) reader_.trail.Clear();
    }

private:
    // The game's own sword, in Hybrid mode: a melee weapon's trigger on the pad that goes to the game.
    void Slash(uint64_t now, DeathFrame* f) {
        blade::Blade ours;
        if (blade::Latest(&ours)) return void(slashAt_ = shotAt_ = 0);
        padsnapshot::Published pad;
        if (xrinput::NewestPad(pad) && padsnapshot::Live(pad, now, 250) && (pad.flags & padsnapshot::kFocused)) {
            const bool pulled[2] = {pad.pad.leftTrigger > 100, pad.pad.rightTrigger > 100};
            if ((f->melee[0] && pulled[0]) || (f->melee[1] && pulled[1])) slashAt_ = now;
            if ((!f->melee[0] && pulled[0]) || (!f->melee[1] && pulled[1]) || (pad.pad.buttons & (padmap::kLeftShoulder | padmap::kRightShoulder))) shotAt_ = now;
        }
        f->slash = slashAt_ && now - slashAt_ < DeathRule::kSlashMs;
        f->shot = shotAt_ && now - shotAt_ < DeathRule::kShotMs;
    }
    uint64_t slashAt_ = 0, shotAt_ = 0;
    void Blade(uint64_t now, DeathFrame* f) {
        blade::Blade b;
        if (!blade::Latest(&b) || !b.there || !b.on || now > b.tickMs + 250) return;
        const V3 root = Of(b.root), tip = Of(b.tip);
        f->blade = Mix(root, tip, 0.5f);
        blade::Tuning rules;
        f->swinging = b.swing > 0 || (blade::LatestTuning(&rules) && rules.contact);  // then it needs no swing to kill
        if (!(b.swing > 0) || b.tickMs == swing_.tickMs) return;
        Swing s;
        s.tickMs = b.tickMs;
        s.at = f->blade;
        s.level = b.swing;
        s.stab = b.stab;
        s.any = true;
        if (b.stab) {
            s.dir = Unit(tip - root);
        } else {
            if (!PlaneOfTurn(root, tip, Of(b.rootBefore), Of(b.tipBefore), &s.dir, &s.normal)) return;
            s.step = Len((tip - Of(b.tipBefore)) - (root - Of(b.rootBefore)));
        }
        // The widest step of the last moments has the truest plane.
        if (!swing_.any || now > swing_.tickMs + 120 || s.stab != swing_.stab || s.step >= swing_.step) swing_ = s;
    }

    void Kills(uint64_t now) {
        blade::hits::Killed last[blade::hits::kMostKilled];
        const int n = blade::hits::LastKilled(last);
        for (int i = 0; i < n; ++i) {
            const blade::hits::Killed& h = last[i];
            if (now > h.tickMs + 200) continue;
            SwordKill k;
            k.tickMs = h.tickMs;
            k.handle = h.handle;
            k.at = Of(h.at);
            k.level = h.level;
            if (h.contact) {  // no swing made it, and none before it says anything of it
                k.stab = blade::hits::Pierces(h.way, h.along);
                k.planed = PlaneOfWay(Of(h.way), Of(h.along), k.stab, &k.dir, &k.normal);
                rule_.Sword(k);
                continue;
            }
            k.level = std::max(h.level, swing_.any ? swing_.level : 0.0f);
            // The slash of that very touch, once the arms' thread has it: not the one of the swing before, which still hangs there.
            const float since = static_cast<float>(now - std::min(now, h.tickMs)) * 0.001f;
            slash::Place p[slash::kMostSlashes];
            const int slashes = slash::PlacesNow(0, p);
            for (int s = 0; s < slashes && !k.planed; ++s) {
                if (!p[s].touched || p[s].age > since + 0.25f || Len(From(p[s].centre) - k.at) > 8) continue;
                k.stab = p[s].stab;
                k.dir = From(p[s].axes.line);
                k.normal = k.stab ? V3{} : From(p[s].axes.normal);
                k.planed = true;
            }
            if (!k.planed && swing_.any && now < swing_.tickMs + 300) {
                k.stab = swing_.stab;
                k.dir = swing_.dir;
                k.normal = swing_.normal;
            }
            rule_.Sword(k);
        }
    }

    static void Say(const Death& d, const DeathFrame& f) {
        Log("deaths: enemy %08X by %s%s, told %llu ms after it was seen: at (%.1f, %.1f, %.1f), %.1f m up of %.1f; the blow went (%.2f, %.2f, %.2f)%s; strength %.2f; it went at %.0f m/s%s",
            static_cast<unsigned>(d.handle), d.by == By::Sword ? "the sword" : d.by == By::Gun ? "a gun of the player's" : "others", d.stab ? ", a stab" : "",
            static_cast<unsigned long long>(f.nowMs - d.tickMs), d.at.x, d.at.y, d.at.z, d.at.y - d.place.y, d.height, d.dir.x, d.dir.y, d.dir.z,
            d.by == By::Sword && !d.stab ? Len2(d.normal) > 0.5f ? ", its plane known" : ", its plane NOT known" : "", d.strength, Len(d.speed), d.flying ? ", in the air" : "");
    }

    DeathRule rule_;
    DeathReader reader_;
    std::vector<DeathLook> looks_;
    std::vector<Death> out_;
    Swing swing_;
    uint64_t shared_ = 0;
};

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("deaths");
    Watch& watch = *new Watch;  // never destroyed: the game may end under us
    std::string text;
    bool word = false, was = false, playing = false;
    uint64_t filed = 0, closed = 0;
    while (!exiting::Leaving()) {
        const uint64_t now = GetTickCount64();
        if (now - filed >= 250) {
            filed = now;
            text.clear();
            word = switches::Read(g_file, &text) && HasWord(text, "deaths") && !HasWord(text, "off");
            const bool on = word || g_want.load(std::memory_order_relaxed);
            if (on != was) Log("deaths: %s", on ? word ? "each death is named here" : "watched for the breaking bodies" : "off");
            was = on;
        }
        const bool open = was && !exiting::Quiet() && camwrite::AcEyesOn();
        if (!open) {
            if (playing) {
                watch.Reset(false);
                closed = now;
            }
            playing = false;
            Sleep(was ? 50 : 250);
            continue;
        }
        if (!playing && now - closed > 15000) watch.Reset(true);
        playing = true;
        watch.Step(now, word);
        Sleep(kEachMs);
    }
    return 0;
}

}  // namespace

void Start(const wchar_t* file) {
    if (g_started.exchange(true)) return;
    if (!bridge::Has(bridge::Feature::TargetRead)) {
        Log("deaths: the bridge's target read is OFF (rubiconvr_bridge_status.txt says why): nobody's death is seen this run");
        return;
    }
    g_file = file;
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
}

void Want(bool on) { g_want.store(on, std::memory_order_relaxed); }

void Listen(const Listener& l) {
    g_died.store(l.died, std::memory_order_release);
    g_rose.store(l.rose, std::memory_order_release);
}

void GroundNear(V3 about, float range, std::vector<V3>* out) {
    AcquireSRWLockShared(&g_trailLock);
    TheTrail().Near(about, range, out);
    ReleaseSRWLockShared(&g_trailLock);
}

float WorldSpeed() { return blade::slow::WorldSpeed(); }

}  // namespace rv::wreck::deaths
