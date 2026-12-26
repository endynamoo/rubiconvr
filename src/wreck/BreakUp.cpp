// The two threads that join the parts (wreck/BreakUp.h, docs/WRECK.md "Joined").
#include "wreck/BreakUp.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "common/Exiting.h"
#include "common/Log.h"
#include "common/Switches.h"
#include "wreck/Break.h"
#include "wreck/EnemyDraws.h"
#include "wreck/EnemyMesh.h"
#include "wreck/GroundTrail.h"
#include "wreck/PieceConfig.h"
#include "wreck/PieceMotion.h"
#include "wreck/ShellPrep.h"

namespace rv::wreck::breakup {
namespace {

constexpr uint64_t kPoseWaitMs = 160;   // for a pose from after the death: some five frames
constexpr uint64_t kPoseOldMs = 600;    // an older one than this is of another place
constexpr uint64_t kStaleMs = 1500;     // a death that waited so long is left alone
constexpr uint64_t kAwayMs = 500;       // not in play for so long: all is let go
constexpr size_t kMostLying = 8;        // as many as EnemyMesh shows
constexpr size_t kMostModels = 24;
constexpr float kGround = 60;           // m around a death whose ground is asked for

World g_world;
std::wstring g_file;
HANDLE g_work = nullptr;  // for the maker: somebody died, or the words changed
std::atomic<bool> g_on{false};
std::atomic<uint32_t> g_died{0}, g_broken{0}, g_left{0}, g_over{0}, g_rose{0}, g_learnt{0};
std::atomic<int> g_lying{0};

struct Lying {
    uint64_t handle = 0;
    uint64_t sinceMs = 0;
    GroundPatch ground;   // `motion` holds its address: a Lying never moves
    PieceMotion motion;
    int pieces = 0;
};
struct Shared {
    std::mutex mutex;                                 // our own two threads, and a moment of the watch's
    std::vector<Death> dead;                          // waiting for the maker
    std::vector<std::pair<uint64_t, uint64_t>> rose;  // handle, when: one that rose while it was being broken
    std::vector<std::unique_ptr<Lying>> lying;
    PieceConfig config;
};
Shared& S() {
    static Shared& s = *new Shared;  // never destroyed: the game may end under the threads
    return s;
}

double Seconds() {
    static const double per = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return 1.0 / static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * per;
}

// What was learnt of a mesh holds for the same draws in the same order.
uint64_t ModelOf(const Body& b) {
    uint64_t h = 14695981039346656037ull;
    auto mix = [&](uint64_t v) {
        for (int i = 0; i < 8; ++i) h = (h ^ ((v >> (8 * i)) & 0xFF)) * 1099511628211ull;
    };
    for (const Part& p : b.parts) mix(p.key), mix(p.bind.size()), mix(p.index.size());
    return h;
}

// ---- The maker --------------------------------------------------------------------------------------------------------------------

class Maker {
public:
    void Run() {
        uint64_t filed = 0, looked = 0;
        std::string text;
        bool first = true;
        while (!exiting::Leaving()) {
            WaitForSingleObject(g_work, 100);
            const uint64_t now = GetTickCount64();
            if (first || now - filed >= 250) {
                filed = now;
                Words(&text, first);
                first = false;
            }
            Death d;
            while (Next(&d)) Break(d);
            if (g_on.load(std::memory_order_relaxed) && now - looked >= 400 && Playing()) {
                looked = now;
                Learn(now);
            }
        }
    }

private:
    static bool Playing() { return !exiting::Quiet() && (!g_world.play || g_world.play()); }

    static void Words(std::string* was, bool first) {
        std::string text;
        const bool there = switches::Read(g_file, &text), on = there && draws::ParseWords(text).breaks;
        if (!there) text.clear();
        if (!first && text == *was) return;
        *was = text;
        const PieceParse p = ParsePieces(text);
        {
            std::lock_guard lock(S().mutex);
            S().config = p.config;
        }
        if (on != g_on.exchange(on) && g_world.want) g_world.want(on);
        if (on) Log("breakup: on: %s%s%s", p.notes.c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str());
        else if (!first) Log("breakup: off: the dead are the game's again");
    }

    static bool Next(Death* d) {
        std::lock_guard lock(S().mutex);
        if (S().dead.empty()) return false;
        *d = S().dead.front();
        S().dead.erase(S().dead.begin());
        return true;
    }

    // Nothing of a mech is much larger than the mech: the wall it stands at is no part of it, whatever its bones say. True: there was such a one, and
    // it is not taken any more.
    static bool TooLarge(const Body& b, float radius, float height) {
        const float most = 1.6f * std::max(height, 2 * radius) + 4;
        bool some = false;
        for (const Part& p : b.parts) {
            float far_ = 0;
            for (size_t i = 0; i < p.bind.size(); i += 1 + p.bind.size() / 400) {  // some hundred points of it say enough
                const uint16_t j = p.joint[i][0];
                if (j < p.palette.size()) far_ = std::max(far_, Len(Apply(p.palette[j], p.bind[i])));
            }
            if (far_ <= most) continue;
            some = true;
            // A bone of its own far away: read while the game was writing it. That frame's pose is no good, the mesh is.
            float bone = 0;
            for (size_t i = 0; i < p.bind.size(); i += 1 + p.bind.size() / 400)
                if (const uint16_t j = p.joint[i][0]; j < p.palette.size()) bone = std::max(bone, Len({p.palette[j].m[0][3], p.palette[j].m[1][3], p.palette[j].m[2][3]}));
            if (bone > most) {
                Log("breakup: enemy %08X: a part's bone was read %.0f m away: not that pose", static_cast<unsigned>(b.handle), bone);
                continue;
            }
            NotTheirs(p.key);
            Log("breakup: a mesh that reaches %.0f m from enemy %08X (%.0f m high) is no part of it", far_, static_cast<unsigned>(b.handle), height);
        }
        return some;
    }

    std::shared_ptr<const Prepared> Known(const Body& b, bool* fresh) {
        const uint64_t model = ModelOf(b);
        *fresh = false;
        if (const auto i = models_.find(model); i != models_.end() && i->second->Fits(b)) return i->second;
        auto p = std::make_shared<Prepared>();
        if (!Prepare(b, p.get())) return nullptr;
        *fresh = true;
        if (models_.size() >= kMostModels) models_.clear();
        models_[model] = p;
        g_learnt.fetch_add(1, std::memory_order_relaxed);
        return p;
    }

    // One of the living a turn, and the same one again only after a while: it may have lost a weapon, or come nearer.
    void Learn(uint64_t now) {
        WholeOnes(&whole_);
        for (const uint64_t handle : whole_) {
            uint64_t& at = seen_[handle];
            if (at && now - at < 8000) continue;
            at = now;
            if (seen_.size() > 256) seen_.clear();
            Body b;
            if (!Take(handle, &b)) {
                seen_[handle] = now - 7000;  // not all of it is read yet: again in a second
                return;
            }
            if (float radius = 0, height = 0; SizeOf(handle, &radius, &height) && TooLarge(b, radius, height)) {
                seen_[handle] = now - 7000;  // without it, in a second
                return;
            }
            const double t0 = Seconds();
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            bool fresh = false;
            const auto p = Known(b, &fresh);
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
            if (!p) Log("breakup: enemy %08X has nothing that could break (%zu meshes)", static_cast<unsigned>(handle), b.parts.size());
            else if (fresh) Log("breakup: learnt a mech while it lives: %zu meshes, %zu shells of %u bones, %.1f m, in %.0f ms", b.parts.size(), p->cells.size(), p->bones, p->size, (Seconds() - t0) * 1000);
            return;
        }
    }

    void Break(const Death& d) {
        const double t0 = Seconds();
        const uint64_t from = GetTickCount64();
        auto leave = [&](const char* why) {
            g_left.fetch_add(1, std::memory_order_relaxed);
            Log("breakup: enemy %08X is left to the game: %s", static_cast<unsigned>(d.handle), why);
            if (d.by == By::Gun && g_world.blast && from - std::min(from, d.tickMs) <= kStaleMs) g_world.blast(d);
        };
        if (!g_on.load(std::memory_order_relaxed)) return;
        if (from - std::min(from, d.tickMs) > kStaleMs) return leave("it waited too long");
        PieceConfig config;
        {
            std::lock_guard lock(S().mutex);
            config = S().config;
        }
        if (d.height > config.tallest) {  // its end is a scene of its own: no fire of ours either
            g_left.fetch_add(1, std::memory_order_relaxed);
            Log("breakup: enemy %08X is left to the game: it is taller than `tallest` (%.0f m)", static_cast<unsigned>(d.handle), d.height);
            return;
        }
        // Its pose as it dies, not as it stood a moment before.
        while (PoseTime(d.handle) < d.tickMs && GetTickCount64() - from < kPoseWaitMs && !exiting::Leaving()) Sleep(4);
        Body body;
        TakeSay say;
        if (!Take(d.handle, &body, &say, true)) return leave(say.why);
        if (say.poseMs + kPoseOldMs < d.tickMs) {
            char old[96];
            std::snprintf(old, sizeof(old), "its last whole pose is of %llu ms before it died", static_cast<unsigned long long>(d.tickMs - say.poseMs));
            return leave(old);
        }
        if (TooLarge(body, d.radius, d.height)) return leave("something that stands beside it was taken with it");
        const double t1 = Seconds();
        bool fresh = false;
        const auto known = Known(body, &fresh);
        if (!known) return leave("nothing of it could break");
        const double t2 = Seconds();
        Broken broken;
        BreakReport report;
        if (!breaker_.Break(*known, body, d, config, &broken, &report)) return leave(report.why);
        const double t3 = Seconds();
        MakeRoom();
        const char* why = "";
        auto l = std::make_unique<Lying>();
        l->handle = d.handle;
        l->sinceMs = from;
        l->pieces = static_cast<int>(broken.pieces.size());
        if (g_world.ground) g_world.ground(body.origin, kGround, &l->ground.at);
        if (!l->motion.Begin(broken, d, body.origin, config, &GroundPatch::Fn, &l->ground)) return leave("its pieces do not move");
        if (!Show(broken, &why)) return leave(why);
        Move(d.handle, l->motion.Now().data(), l->pieces, 0);
        // (Not at a sword's kill: the fire would lie over the cut, and the game's own comes some seconds later.)
        if (d.by == By::Gun && g_world.blast) g_world.blast(d);
        const size_t known_ground = l->ground.at.size();
        bool rose = false;
        {
            std::lock_guard lock(S().mutex);
            std::erase_if(S().lying, [&](const auto& o) { return o->handle == d.handle; });  // of a life before this one
            for (const auto& r : S().rose) rose |= r.first == d.handle && r.second >= d.tickMs;
            if (!rose) S().lying.push_back(std::move(l)), g_lying.store(static_cast<int>(S().lying.size()), std::memory_order_relaxed);
        }
        if (rose) {
            Drop(d.handle);
            return leave("it has AP again");
        }
        g_broken.fetch_add(1, std::memory_order_relaxed);
        const char* fall = broken.fall == Fall::Cut ? "cut" : broken.fall == Fall::Fold ? "folds" : "burst";
        Log("breakup: enemy %08X %s: %zu pieces in %d bodies, %d joints, %zu glowing faces (%d closed, %d filled, %d open), %d plates; the plane moved %.2f m, the smaller side %.0f %%; its pose is of %+lld ms "
            "from the death, %d meshes (%d from the pose before, %d too small to read), %u triangles; waited %.0f ms, %s %.0f, broke in %.1f, shown after %.0f ms; ground known in %zu places",
            static_cast<unsigned>(d.handle), fall, broken.pieces.size(), report.bodies, report.joints, broken.caps.size(), report.closed, report.filled, report.open, report.plates, report.moved, report.smaller * 100,
            static_cast<long long>(say.poseMs) - static_cast<long long>(d.tickMs), say.meshes, say.filled, say.missing, say.triangles, (t1 - t0) * 1000, fresh ? "learnt it only now in" : "knew it,", (t2 - t1) * 1000,
            (t3 - t2) * 1000, (Seconds() - t0) * 1000, known_ground);
    }

    // The oldest gives way, and stays gone while the game still draws its body.
    static void MakeRoom() {
        uint64_t oldest = 0;
        {
            std::lock_guard lock(S().mutex);
            if (S().lying.size() < kMostLying) return;
            oldest = S().lying.front()->handle;
            S().lying.erase(S().lying.begin());
            g_lying.store(static_cast<int>(S().lying.size()), std::memory_order_relaxed);
        }
        const Showing s = HowShown(oldest);
        Drop(oldest, GetTickCount64() - s.lastMs < 1500);
    }

    Breaker breaker_;
    std::map<uint64_t, std::shared_ptr<const Prepared>> models_;
    std::map<uint64_t, uint64_t> seen_;
    std::vector<uint64_t> whole_;
};

// ---- The mover --------------------------------------------------------------------------------------------------------------------

void MoveAll() {
    double last = Seconds();
    uint64_t played = 0;
    struct Moved {
        uint64_t handle;
        std::vector<Rigid> at;
        float age;
        bool over;
    };
    std::vector<Moved> now;
    uint64_t asked = 0;
    HANDLE beat = FrameBeat();
    while (!exiting::Leaving()) {
        const bool some = g_lying.load(std::memory_order_relaxed) > 0;
        if (beat) WaitForSingleObject(beat, some ? 50 : 200);
        else Sleep(some ? 10 : 200);
        const double t = Seconds();
        const float dt = static_cast<float>(std::clamp(t - last, 0.0, 0.1));
        last = t;
        const uint64_t ms = GetTickCount64();
        const bool play = !exiting::Quiet() && (!g_world.play || g_world.play());
        if (play) played = ms;
        if (!some) continue;
        const bool still = g_world.still && g_world.still();
        const float speed = !play || still ? 0.0f : g_world.speed ? std::clamp(g_world.speed(), 0.0f, 2.0f) : 1.0f;
        const bool away = !play && ms - played > kAwayMs, off = !g_on.load(std::memory_order_relaxed);
        now.clear();
        {
            std::lock_guard lock(S().mutex);
            for (const auto& l : S().lying) {
                l->motion.Step(dt * speed);
                now.push_back({l->handle, l->motion.Now(), static_cast<float>(l->motion.Age()), away || off || l->motion.Over()});
            }
            std::erase_if(S().lying, [&](const auto& l) { return away || off || l->motion.Over(); });
            g_lying.store(static_cast<int>(S().lying.size()), std::memory_order_relaxed);
        }
        // Whom the game has again (it lives, or left the world): nothing to move any more.
        if (ms - asked >= 200) {
            asked = ms;
            for (const Moved& m : now) {
                if (m.over || HowShown(m.handle).there) continue;
                std::lock_guard lock(S().mutex);
                if (std::erase_if(S().lying, [&](const auto& l) { return l->handle == m.handle && ms - l->sinceMs > 1000; }))
                    Log("breakup: enemy %08X's pieces are let go of: the game draws it again", static_cast<unsigned>(m.handle));
                g_lying.store(static_cast<int>(S().lying.size()), std::memory_order_relaxed);
            }
        }
        for (const Moved& m : now) {
            if (!m.over) {
                Move(m.handle, m.at.data(), static_cast<int>(m.at.size()), m.age);
                continue;
            }
            const Showing s = HowShown(m.handle);
            const bool drawn = s.lastMs && ms - s.lastMs < 1500;  // the game would show the body whole again: it stays hidden
            Drop(m.handle, drawn && !away && !off);
            g_over.fetch_add(1, std::memory_order_relaxed);
            Log("breakup: enemy %08X's pieces are gone after %.1f s of the world (%s); the game drew them for us in %u frames, %s", static_cast<unsigned>(m.handle), m.age,
                away ? "not in play any more" : off ? "switched off" : "sunk away", s.frames, drawn ? "and still does: the body stays hidden" : "and does not any more");
        }
    }
}

DWORD WINAPI MakerThread(void*) {
    const exiting::ThreadScope scope("breakup: the maker");
    (*new Maker).Run();  // never destroyed
    return 0;
}
DWORD WINAPI MoverThread(void*) {
    const exiting::ThreadScope scope("breakup: the mover");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);  // a tenth of a millisecond, in step with the frame
    MoveAll();
    return 0;
}

}  // namespace

void Start(const wchar_t* file, const World& world) {
    if (g_work || !Armed()) return;  // the draws are listened to from the start on, or never
    g_file = file;
    g_world = world;
    g_work = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_work) return;
    for (LPTHREAD_START_ROUTINE f : {&MakerThread, &MoverThread})
        if (HANDLE t = CreateThread(nullptr, 0, f, nullptr, 0, nullptr)) CloseHandle(t);
}

void Died(const Death& d) {
    if (!g_work || !g_on.load(std::memory_order_relaxed) || d.by == By::Other) return;
    g_died.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard lock(S().mutex);
        if (S().dead.size() >= 16) return;
        std::erase_if(S().rose, [&](const auto& r) { return r.first == d.handle; });
        S().dead.push_back(d);
    }
    SetEvent(g_work);
}

void Rose(uint64_t handle) {
    if (!g_work) return;
    bool lay = false;
    {
        std::lock_guard lock(S().mutex);
        std::erase_if(S().dead, [&](const Death& d) { return d.handle == handle; });
        lay = std::erase_if(S().lying, [&](const auto& l) { return l->handle == handle; }) > 0;
        g_lying.store(static_cast<int>(S().lying.size()), std::memory_order_relaxed);
        if (S().rose.size() > 32) S().rose.erase(S().rose.begin());
        S().rose.emplace_back(handle, GetTickCount64());
    }
    Drop(handle);  // also one that was kept hidden
    if (!lay) return;
    g_rose.fetch_add(1, std::memory_order_relaxed);
    Log("breakup: enemy %08X has AP again: the game draws it", static_cast<unsigned>(handle));
}

Tally SoFar() {
    Tally t;
    t.died = g_died.load(), t.broken = g_broken.load(), t.left = g_left.load(), t.over = g_over.load(), t.rose = g_rose.load(), t.learnt = g_learnt.load();
    t.lying = g_lying.load();
    return t;
}

}  // namespace rv::wreck::breakup
