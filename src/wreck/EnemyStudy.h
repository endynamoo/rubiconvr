#pragma once

// Whose each draw is, told on our own thread (docs/WRECK.md): the kinds of enemies and their meshes, the poses kept for Take, and the probe's
// stories for the log. A part of wreck/EnemyMesh.cpp, and included there alone.

#include <windows.h>
#include <d3d12.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "common/Log.h"
#include "wreck/PiecesKept.h"

namespace rv::wreck {
namespace {

// ---- Our thread: whose, and the stories -----------------------------------------------------------------------------------------

std::string HexOf(uint64_t v) {
    char t[24];
    std::snprintf(t, sizeof(t), "%llX", static_cast<unsigned long long>(v));
    return t;
}
std::string PlaceText(uint16_t p) {
    char t[48];
    if (IsTable(p)) std::snprintf(t, sizeof(t), "root table %d, descriptor %d", RootOf(p), DescOf(p));
    else std::snprintf(t, sizeof(t), "root buffer %d", RootOf(p));
    return t;
}

struct PassSeen {
    Pass pass = Pass::Unknown;
    uint8_t targets = 0;
    uint32_t rtv = 0;
    uint16_t width = 0, height = 0;
    uint64_t pso = 0, sig = 0;
    uint32_t draws = 0;
    bool Same(const Bound& b) const { return pass == b.pass && targets == b.targets && rtv == b.rtv && width == b.width && height == b.height && pso == b.pso; }
};
struct Spot {
    uint16_t place = 0;
    uint32_t bytes = 0, looks = 0;
    Form form = Form::T34;
    int entries = 0;
    float nearest = 0, middle = 0;
    uint32_t before = 0, notBefore = 0;  // it held what the bones' own place held in the frame before
    int lately = 0;                      // the same, one up and one down: a frame noted in part says nothing for long
};
enum class Copied : uint8_t { No, Asked, Yes, Failed };
struct MeshStory {
    uint64_t key = 0;
    DrawId id;
    Bound b;                      // of the pass with the most targets
    uint32_t instances = 0, looks = 0;
    std::vector<PassSeen> passes;
    std::vector<Spot> spots;      // the bones' own first
    uint32_t same = 0, other = 0, moved = 0;  // as it was recorded the bones were there already, were something else, were bound somewhere else
    float with = 0;               // metres its enemy went while it was seen by it
    int went = 0, stayed = 0;     // ... and whether it went along, asked every metre: a crate that an enemy passes does not
    int lives = 0, frozen = 0;    // looks at which its bones had changed, by a bit at least; and at which they were the very same a quarter of a second later
    std::vector<M34> palette;     // the newest whole one
    V3 feet;                      // ... and where its enemy stood
    Copied copied = Copied::No;
    uint32_t askedAt = 0, seenAt = 0;  // frames
    int tries = 0;
};
struct KindStory {
    Char kind;
    std::vector<MeshStory> mesh;
    uint32_t enemyFrames = 0, drawn = 0;
    uint64_t firstMs = 0;
    size_t said = 0;              // meshes named in the log so far
    int times = 0;
    std::vector<uint64_t> enemies;
    std::unordered_map<uint64_t, uint32_t> at;  // of `mesh`, by key
    std::unordered_set<uint64_t> body;          // the index buffers of meshes that move with it (Kin)
    uint32_t tidied = 0;                        // the frame

    MeshStory* Of(uint64_t key) {
        const auto i = at.find(key);
        return i == at.end() ? nullptr : &mesh[i->second];
    }
    template <class F>
    void Drop(const F& which) {
        std::erase_if(mesh, which);
        at.clear();
        for (size_t i = 0; i < mesh.size(); ++i) at[mesh[i].key] = static_cast<uint32_t>(i);
        said = std::min(said, mesh.size());
    }
};
// One mesh of one enemy, from frame to frame: the first rows it was drawn with (an enemy may hold the same gun in both hands).
struct Track {
    // The bones of each draw in a frame, as numbers: the first one, and all that stand near. A mech is never still: it breathes, sways, aims. What is
    // built into the map is, to the bit.
    struct Prints {
        uint32_t frame = 0;
        uint64_t ms = 0;
        int n = 0;
        uint64_t of[8] = {}, all[8] = {};
        bool Has(uint64_t p) const { return std::find(of, of + n, p) != of + n; }
        bool HasAll(uint64_t p) const { return std::find(all, all + n, p) != all + n; }
    };
    Prints prints, printsThen;
    struct Firsts {
        uint32_t frame = 0;
        int n = 0;
        float row[4][12] = {};
        bool Has(const float* r) const {
            for (int i = 0; i < n; ++i)
                if (std::memcmp(row[i], r, sizeof(row[i])) == 0) return true;
            return false;
        }
    };
    V3 from;
    bool begun = false;
    Firsts now, before, mark;
    V3 feet, markFeet;  // its enemy's, at `now` and at `mark`
    uint64_t markMs = 0;
};
struct Life {
    uint64_t key = 0;
    int mesh = -1;                // its number in the kind; -1: new at the place
    DrawId id;
    uint64_t firstMs = 0, lastMs = 0, otherPsoMs = 0;
    uint32_t born = 0, draws = 0, frames = 0, lastFrame = 0;
    uint32_t passes = 0;          // bit by Pass
    int entries = 0;
    V3 at0, at;
    float turned = 0;             // degrees, the most
    M34 m0;
    uint32_t stride = 0;
};
struct DeathStory {
    Person who;
    size_t kind = 0;
    V3 at0;
    float drawsBefore = 0;
    uint32_t bornAfter = 0;       // draws first made after this frame are new
    uint64_t goneMs = 0, lastMs = 0;
    std::vector<Life> lives;
};

// Said by whoever has seen a mesh whole (BreakUp.cpp), for the study's own thread.
std::mutex g_bannedMutex;
std::vector<uint64_t> g_banned;

class Study {
public:
    Words words;

    void Forget() {
        posing_.clear();
        counts_.clear();
        people_.clear();
        kinds_.clear();
        deaths_.clear();
        tracks_.clear();
        frames_.clear();
    }
    bool Dying() const { return !deaths_.empty(); }
    int Watched() const { return watched_; }
    int Kinds() const { return static_cast<int>(kinds_.size()); }
    uint64_t looked = 0, withBytes = 0, theirs = 0;  // draws looked at, those with constants that could be read, those of a watched enemy

    void People(const std::vector<Person>& now, uint64_t nowMs) {
        // Who died since the last look, and who is worth writing down: the nearest few.
        for (const Person& p : now) {
            if (!p.deadMs || std::any_of(deaths_.begin(), deaths_.end(), [&](const DeathStory& d) { return d.who.c.handle == p.c.handle && d.who.deadMs == p.deadMs; })) continue;
            if (std::find(told_.begin(), told_.end(), p.c.handle) != told_.end() || p.away > words.range || Since(nowMs, p.deadMs) > 3000) continue;
            Died(p);
        }
        for (DeathStory& d : deaths_)
            for (const Person& p : now)
                if (p.c.handle == d.who.c.handle) {
                    if (!d.goneMs) d.goneMs = p.goneMs;
                    if (!p.goneMs) d.who.c.at = p.c.at;
                }
        if (now.empty()) {  // another sortie may use the same handles again, and the same memory for other meshes
            told_.clear();
            if (words.pieces && !people_.empty()) {
                ForgetKept();
                kinds_.clear();
                counts_.clear();
                scenery_.clear();
                banned_.clear();
            }
        }
        people_ = now;
        std::vector<std::pair<float, uint64_t>> near_;
        for (const Person& p : people_)
            if (!p.c.mine && !p.deadMs && !p.goneMs && p.away <= words.range) near_.push_back({p.away, p.c.handle});
        std::sort(near_.begin(), near_.end());
        if (near_.size() > kMostWatched) near_.resize(kMostWatched);
        live_.clear();
        for (const auto& n : near_) live_.push_back(n.second);
        watched_ = static_cast<int>(near_.size());
        chars_.clear();
        for (const Person& p : people_) chars_.push_back(p.c);
        for (const DeathStory& d : deaths_) {  // it left the world, its draws may go on
            bool in = false;
            for (Char& c : chars_)
                if (c.handle == d.who.c.handle) c = d.who.c, in = true;
            if (!in) chars_.push_back(d.who.c);
        }
        if (words.pieces) {  // for the threads that record: the nearest, the dead first
            Chars all;
            auto put = [&](const Char& c) {
                if (all.n < static_cast<int>(std::size(all.c))) all.c[all.n++] = c;
            };
            for (const Char& c : chars_)
                if (c.mine || c.dead) put(c);
            for (const auto& n : near_)
                for (const Char& c : chars_)
                    if (c.handle == n.second) put(c);
            for (const Char& c : chars_)
                if (!c.mine && !c.dead && std::none_of(near_.begin(), near_.end(), [&](const auto& n) { return n.second == c.handle; })) put(c);
            g_chars.Write(all);
        }
    }

    void Job(const Haul& t, uint64_t nowMs) {
        for (int i = 0; i < t.seen; ++i) One(t, t.s[i], nowMs);
        if (words.pieces) KeepPoses(nowMs);
        if (tracks_.size() > 4096) tracks_.clear();
        std::lock_guard lock(g_bannedMutex);
        for (const uint64_t key : g_banned) banned_.insert(key);
        g_banned.clear();
    }

    // The log, and what is over.
    void Tell(uint64_t nowMs) {
        for (size_t i = 0; i < kinds_.size(); ++i) {
            KindStory& k = kinds_[i];
            if (words.probe && k.times < 4 && k.mesh.size() > k.said && Since(nowMs, k.firstMs) > 3000 && k.enemyFrames >= 24 && nowMs - saidMs_ > 500) SayKind(i, nowMs);
        }
        if (words.pieces && !deaths_.empty()) {  // drawn in pieces: its draws are ours and are not noted, but the game goes on with them
            Kept& k = Keep();
            std::lock_guard lock(k.mutex);
            for (const auto& l : k.live)
                for (DeathStory& d : deaths_)
                    if (l->handle == d.who.c.handle) d.lastMs = std::max(d.lastMs, l->drawnMs.load(std::memory_order_relaxed));
        }
        for (size_t i = 0; i < deaths_.size();) {
            const DeathStory& d = deaths_[i];
            const uint64_t age = Since(nowMs, d.who.deadMs);
            if (age > 20000 || (age > 7000 && Since(nowMs, d.lastMs) > 3000)) {
                if (words.probe) SayDeath(d);
                deaths_.erase(deaths_.begin() + static_cast<ptrdiff_t>(i));
            } else {
                ++i;
            }
        }
    }

    // The next mesh to copy: with `copy` of a kind already named, with `pieces` as soon as it is known, a dead one's kind first. nullptr: none.
    MeshStory* NextToCopy(uint32_t frame, int* kind, int* number) {
        KnownAlready();
        std::vector<size_t> order;
        for (const DeathStory& d : deaths_) order.push_back(d.kind);
        for (const uint64_t h : live_)
            for (const Person& p : people_)
                if (p.c.handle == h) order.push_back(KindIndex(p, 0));
        for (size_t i = 0; i < kinds_.size(); ++i) order.push_back(i);
        for (const size_t i : order)
            for (size_t m = 0; i < kinds_.size() && m < (words.pieces ? kinds_[i].mesh.size() : kinds_[i].said) && m < kinds_[i].mesh.size(); ++m) {
                MeshStory& s = kinds_[i].mesh[m];
                if (!Belongs(kinds_[i], s) || s.copied != Copied::No || (s.palette.empty() && !words.pieces) || s.spots.empty() || !s.b.targets || s.tries >= 8 || (s.askedAt && frame - s.askedAt < 90)) continue;
                if (words.pieces && frame - s.seenAt > 60) continue;  // the copy goes in front of its own draw: not while nobody sees it
                *kind = static_cast<int>(i) + 1;
                *number = static_cast<int>(m) + 1;
                return &s;
            }
        return nullptr;
    }
    // Kinds share their meshes (one mech with two guns is two kinds): what was read for one is there for all.
    void KnownAlready() {
        if (!words.pieces || words.copy) return;
        Kept& k = Keep();
        std::lock_guard lock(k.mutex);
        for (KindStory& kind : kinds_)
            for (MeshStory& m : kind.mesh)
                if (m.copied == Copied::No && k.mesh.contains(m.key)) m.copied = Copied::Yes;
    }
    // Another one out of the same copy (`inIt`), of those that were not `done`.
    template <class F>
    MeshStory* NextIn(const std::vector<uint64_t>& done, const F& inIt, int* kind, int* number) {
        if (!words.pieces) return nullptr;
        KnownAlready();
        for (size_t i = 0; i < kinds_.size(); ++i)
            for (size_t m = 0; m < kinds_[i].mesh.size(); ++m) {
                MeshStory& s = kinds_[i].mesh[m];
                if (s.copied != Copied::No || s.spots.empty() || !s.b.targets || std::find(done.begin(), done.end(), s.key) != done.end() || !Belongs(kinds_[i], s) || !inIt(s)) continue;
                *kind = static_cast<int>(i) + 1;
                *number = static_cast<int>(m) + 1;
                return &s;
            }
        return nullptr;
    }
    void CopyAgain() {
        for (KindStory& k : kinds_)
            for (MeshStory& m : k.mesh)
                if (m.copied == Copied::Yes) m.copied = Copied::No, m.tries = 0;
    }
    MeshStory* Find(uint64_t key, int* kind, int* number) {
        for (size_t i = 0; i < kinds_.size(); ++i)
            for (size_t m = 0; m < kinds_[i].mesh.size(); ++m)
                if (kinds_[i].mesh[m].key == key && kinds_[i].mesh[m].copied == Copied::Asked) {
                    *kind = static_cast<int>(i) + 1;
                    *number = static_cast<int>(m) + 1;
                    return &kinds_[i].mesh[m];
                }
        return nullptr;
    }
    // Whether the bones stand there as a draw is recorded: 1 yes, 2 not always, 0 not known yet.
    int AtSubmit() const {
        uint64_t same = 0, other = 0;
        for (const KindStory& k : kinds_)
            for (const MeshStory& m : k.mesh) same += m.same, other += m.other + m.moved;
        return same + other < 60 ? 0 : other * 200 > same ? 2 : 1;
    }
    const Char* KindOf(int kind) const { return &kinds_[static_cast<size_t>(kind) - 1].kind; }

private:
    struct Hit {
        const Blob* blob = nullptr;
        MatrixRun run;
        Whose w;
        M34 first;
        size_t count = 0;
    };

    size_t KindIndex(const Person& p, uint64_t nowMs) {
        for (size_t i = 0; i < kinds_.size(); ++i) {
            const Char& c = kinds_[i].kind;
            if (c.classRva == p.c.classRva && c.apMost == p.c.apMost && c.radius == p.c.radius && c.height == p.c.height) return i;
        }
        if (kinds_.size() >= 48) return ~size_t{0};
        KindStory k;
        k.kind = p.c;
        k.firstMs = nowMs;
        kinds_.push_back(std::move(k));
        return kinds_.size() - 1;
    }

    void One(const Haul& t, const Seen& s, uint64_t nowMs) {
        Site& site = g_store->site[s.site];
        if (const auto still = scenery_.find(s.key); still != scenery_.end()) {  // a part of the map: not looked at again for a while
            if (nowMs < still->second) {
                site.hotUntil.store(0, std::memory_order_relaxed);
                site.due.store(s.frame + 600 + (static_cast<uint32_t>(s.site) & 127), std::memory_order_relaxed);
                return;
            }
            scenery_.erase(still);
        }
        Hit hit[6];
        int hits = 0;
        bool read = false;
        for (int i = 0; i < s.blobs && hits < 6; ++i) {
            const Blob& b = t.b[s.first + i];
            if (b.got < 48) continue;
            read = true;
            const float* f = reinterpret_cast<const float*>(t.data + b.at);
            const size_t n = b.got / 4;
            for (size_t at = 0; at + 12 <= std::min<size_t>(n, kFirstBytes / 4); at += 4) {
                const MatrixRun run = RunAt(f, n, at);
                if (!run.count) continue;
                LoadRun(f, n, run, &matrices_);
                const Whose w = WhoseAre(matrices_.data(), static_cast<int>(matrices_.size()), chars_.data(), static_cast<int>(chars_.size()));
                if (w.who >= 0) {
                    // As many of them as stand near it: behind a single place in the world other numbers follow, which can look like bones.
                    const Char& whom = chars_[static_cast<size_t>(w.who)];
                    size_t good = 0;
                    while (good < matrices_.size() && VLen(VSub(VPlace(matrices_[good]), whom.at)) <= 2 * ReachOf(whom)) ++good;
                    hit[hits++] = {&b, run, w, matrices_[0], std::max<size_t>(good, 1)};
                    break;
                }
                at += static_cast<size_t>(run.count) * static_cast<size_t>(StrideOf(run.form)) - 4;
            }
        }
        // Once it is known where a mesh reads its bones, only those say whose the draw is. The same part hangs on the player's AC and on others, and
        // what else is bound there (the bones of the frame before, a place in the world) can be near somebody it is no part of: an enemy got the
        // player's gun for its own, and its pose stayed as it was from then on.
        const uint16_t own = static_cast<uint16_t>(site.places.load(std::memory_order_relaxed));
        // One root signature has the bones in one place, for a mech's body and for its gun with a single bone. For that one, other numbers beside it (a
        // place in the world, and the one before) look like more bones than the one it has: such a mesh is told by those with many.
        const uint16_t bones = PaletteAt(s.b.rootSig);
        if (own && bones && own != bones && std::any_of(hit, hit + hits, [&](const Hit& h) { return h.blob->place == bones; })) {
            site.places.store(0, std::memory_order_relaxed);  // learnt before that was known: the next look has the right one
            return;
        }
        if (own) {
            const Hit* const its = std::find_if(hit, hit + hits, [&](const Hit& h) { return h.blob->place == own; });
            if (its == hit + hits) hits = 0;
            else std::swap(hit[0], hit[its - hit]);
        }
        ++looked;
        if (read) ++withBytes;
        if (!hits) {
            if (read && s.hot) {
                if (elsewhere_.size() > 4096) elsewhere_.clear();
                elsewhere_.insert(s.key);
            }
            const bool known = site.places.load(std::memory_order_relaxed) != 0;
            if (known && read && s.hot && ++misses_[s.site] >= 8) {  // its bones are not there any more: looked for anew
                site.places.store(0, std::memory_order_relaxed);
                site.hotUntil.store(0, std::memory_order_relaxed);
                misses_.erase(s.site);
            }
            if (!s.hot) site.due.store(s.frame + (deaths_.empty() ? 90 : 45) + (static_cast<uint32_t>(s.site) & 31), std::memory_order_relaxed);
            return;
        }
        // Too few bones there for what the mesh is known to have: it is the wrong place, taken for the bones' when the mesh was new. (A few that are
        // none are a mech's own unused ones.)
        if (own && s.whole && hit[0].run.form == Form::T34 && !hit[0].run.off) {
            const uint32_t need = RowsOf(s.key);
            uint32_t good = 0;
            for (uint32_t r = 0; r < need; ++r) good += RowAt(t, *hit[0].blob, r, chars_[static_cast<size_t>(hit[0].w.who)], nullptr);
            if (good * 4 < need * 3) {
                if (++misses_[s.site] >= 3) {
                    site.places.store(0, std::memory_order_relaxed);
                    misses_.erase(s.site);
                }
                return;
            }
        }
        if (s.hot) misses_.erase(s.site);
        // The eye's own matrices are in the scene's constants, near the player: they are no draw's, when something else is.
        if (!own && std::any_of(hit, hit + hits, [&](const Hit& h) { return !chars_[static_cast<size_t>(h.w.who)].mine; }))
            hits = static_cast<int>(std::remove_if(hit, hit + hits, [&](const Hit& h) { return chars_[static_cast<size_t>(h.w.who)].mine && h.count < 3; }) - hit);
        // The bones' own place: where it was, else the longest run, of equals the first.
        int best = 0;
        for (int i = 1; i < hits && !own; ++i)
            if (hit[i].blob->got > 0 && hit[best].blob->place != bones && (hit[i].blob->place == bones || Longer(hit[i], hit[best]))) best = i;
        std::swap(hit[0], hit[best]);
        if (hit[0].count >= 6 && hit[0].run.form == Form::T34 && !hit[0].run.off) palettes_[s.b.rootSig] = hit[0].blob->place;
        const Char& c = chars_[static_cast<size_t>(hit[0].w.who)];
        const bool living = std::find(live_.begin(), live_.end(), c.handle) != live_.end();
        DeathStory* death = nullptr;
        for (DeathStory& d : deaths_)
            if (d.who.c.handle == c.handle) death = &d;
        if (c.mine || (!living && !death)) {
            site.due.store(s.frame + 60 + (static_cast<uint32_t>(s.site) & 31), std::memory_order_relaxed);
            if (!s.hot) return;
        } else {
            uint64_t places = 0;
            for (int i = 0; i < hits && i < 3; ++i) places |= static_cast<uint64_t>(hit[i].blob->place) << i * 16;
            if (!own) site.places.store(places, std::memory_order_relaxed);
            site.hotUntil.store(s.frame + kHotFrames, std::memory_order_relaxed);
            MakeKeyHot(s.key, s.frame);
        }
        if (living || death) ++theirs;
        if (living) Living(t, s, hit, hits, c, nowMs);
        else if (death) Dead(t, s, hit, *death, nowMs);
    }
    static bool Longer(const Hit& a, const Hit& b) {
        const uint32_t x = std::max(a.blob->bytes, 1u), y = std::max(b.blob->bytes, 1u);
        return a.count != b.count ? a.count > b.count : x > y;
    }

    MeshStory* MeshOf(KindStory& k, const Seen& s) {
        if (MeshStory* m = k.Of(s.key)) return m;
        if (k.mesh.size() >= kMostMeshes) return nullptr;
        MeshStory m;
        m.key = s.key;
        m.id = s.id;
        m.b = s.b;
        k.at[s.key] = static_cast<uint32_t>(k.mesh.size());
        k.mesh.push_back(std::move(m));
        return &k.mesh.back();
    }
    // Once a second: which buffers are a mech's; and what it only flew past is let go of. (The lists of a mission filled up with its houses, and nothing
    // of a mech seen for the first time later on had room in them: fourteen of the common ones in a row blew up whole, run104.)
    void Tidy(KindStory& k, uint32_t frame) {
        if (frame - k.tidied < 60) return;
        k.tidied = frame;
        k.body.clear();
        for (const MeshStory& m : k.mesh)
            if (Moved(m) && !banned_.contains(m.key)) k.body.insert(m.id.ib);
        if (words.pieces && k.mesh.size() >= 64) k.Drop([&](const MeshStory& m) { return m.copied != Copied::Asked && frame - m.seenAt > 90 && !Belongs(k, m); });
    }

    void Living(const Haul& t, const Seen& s, const Hit* hit, int hits, const Char& c, uint64_t nowMs) {
        const Person* who = nullptr;
        for (const Person& p : people_)
            if (p.c.handle == c.handle) who = &p;
        const size_t ki = who ? KindIndex(*who, nowMs) : ~size_t{0};
        if (ki == ~size_t{0}) return;
        KindStory& k = kinds_[ki];
        Tidy(k, s.frame);
        MeshStory* m = MeshOf(k, s);
        if (!m) return;
        ++m->looks;
        m->seenAt = s.frame;
        m->instances = std::max(m->instances, s.instances);
        if (s.hot && Since(nowMs, k.firstMs) > 1000) {  // (a frame in which all of them are noted, their other passes too by then)
            uint32_t& last = frames_[c.handle];
            if (last != s.frame) last = s.frame, ++k.enemyFrames;
            ++k.drawn;
        }
        if (std::find(k.enemies.begin(), k.enemies.end(), c.handle) == k.enemies.end() && k.enemies.size() < 256) k.enemies.push_back(c.handle);
        PassSeen* ps = nullptr;
        for (PassSeen& p : m->passes)
            if (p.Same(s.b)) ps = &p;
        if (!ps && m->passes.size() < 16) {
            m->passes.push_back({s.b.pass, s.b.targets, s.b.rtv, s.b.width, s.b.height, s.b.pso, s.b.rootSig, 0});
            ps = &m->passes.back();
        }
        if (ps && s.hot) ++ps->draws;
        if (s.b.targets > m->b.targets) m->b = s.b;
        g_store->site[s.site].main.store(s.b.targets && s.b.targets == m->b.targets && s.b.rtv == m->b.rtv, std::memory_order_relaxed);
        Track& track = tracks_[c.handle ^ Mix(s.key)];
        float first[12];
        std::memcpy(first, t.data + hit[0].blob->at + hit[0].run.off, sizeof(first));
        if (!track.begun) track.from = c.at, track.begun = true;
        if (track.now.frame != s.frame) {
            if (track.now.n) GoesAlong(track, *m, nowMs);
            track.feet = c.at;
            track.before = track.now;
            track.now.frame = s.frame;
            track.now.n = 0;
        }
        if (track.now.n < 4 && !track.now.Has(first)) std::memcpy(track.now.row[track.now.n++], first, sizeof(first));
        if (s.whole) {
            Track::Prints& p = track.prints;
            if (p.frame != s.frame) {
                Moves(track, *m, nowMs, RowsOf(s.key) || hit[0].blob->place == PaletteAt(s.b.rootSig));
                p = {s.frame, nowMs, 0, {}};
            }
            // Not more than the mesh has: behind them lies what others left there, and that changes for a wall too.
            const uint32_t has = RowsOf(s.key);
            uint64_t h = 1469598103934665603ull, one = 0;
            const uint8_t* bones = t.data + hit[0].blob->at + hit[0].run.off;
            const size_t stride = static_cast<size_t>(StrideOf(hit[0].run.form)) / 2, rows = std::min<size_t>(has ? has : hit[0].count, (hit[0].blob->got - hit[0].run.off) / 8 / stride);
            for (size_t i = 0; i < std::max<size_t>(rows, 1) * stride; ++i) {
                uint64_t v;
                std::memcpy(&v, bones + i * 8, 8);
                h = (h ^ v) * 1099511628211ull;
                h ^= h >> 29;
                if (i + 1 == stride) one = h;
            }
            if (p.n < 8 && !(p.Has(one) && p.HasAll(h))) p.of[p.n] = one, p.all[p.n++] = h;
            if (Moved(*m) && !banned_.contains(m->key)) k.body.insert(m->id.ib);
            if (((m->frozen >= 3 && !m->lives) || m->stayed >= 3) && !m->went && !Kin(k, *m)) {  // built into the map: its place is somebody else's
                scenery_[s.key] = nowMs + 20000;
                if (scenery_.size() > 20000) scenery_.clear();
                if (m->copied != Copied::Asked) k.Drop([&](const MeshStory& o) { return o.key == s.key; });
                return;
            }
        }
        m->with = std::max(m->with, VLen(VSub(c.at, track.from)));
        for (int i = 0; i < hits; ++i) {
            Spot* spot = nullptr;
            for (Spot& x : m->spots)
                if (x.place == hit[i].blob->place) spot = &x;
            if (!spot) {
                if (m->spots.size() >= 6) continue;
                m->spots.push_back({hit[i].blob->place, hit[i].blob->bytes, 0, hit[i].run.form, 0, hit[i].w.nearest, hit[i].w.middle, 0, 0});
                spot = &m->spots.back();
            }
            ++spot->looks;
            if (static_cast<int>(hit[i].count) >= spot->entries) {
                spot->entries = static_cast<int>(hit[i].count);
                spot->form = hit[i].run.form;
                spot->nearest = hit[i].w.nearest;
                spot->middle = hit[i].w.middle;
            }
            if (i > 0 && track.before.n && track.before.frame + 1 == s.frame && !track.before.Has(first)) {  // (it moved)
                float row[12];
                std::memcpy(row, t.data + hit[i].blob->at + hit[i].run.off, sizeof(row));
                const bool was = track.before.Has(row);
                ++(was ? spot->before : spot->notBefore);
                spot->lately = std::clamp(spot->lately + (was ? 1 : -1), -12, 12);
            }
        }
        // Which of this pass's places have the last frame's bones: said by the mesh's own places, which are looked at more often.
        const uint64_t places = g_store->site[s.site].places.load(std::memory_order_relaxed);
        uint8_t old = 0;
        for (int i = 1; i < 3; ++i)
            for (const Spot& x : m->spots)
                if (x.place && x.place == static_cast<uint16_t>(places >> i * 16) && x.lately >= 3) old |= static_cast<uint8_t>(1u << i);
        g_store->site[s.site].notNow.store(old, std::memory_order_relaxed);
        if (s.earlyVa) {
            if (s.earlyVa != hit[0].blob->va) ++m->moved;
            else ++(std::memcmp(s.early, t.data + hit[0].blob->at, sizeof(s.early)) == 0 ? m->same : m->other);
        }
        // A whole palette: what the copied mesh is held against.
        if (hit[0].blob->got > kFirstBytes || (hit[0].blob->bytes && hit[0].blob->got >= std::min(hit[0].blob->bytes, kWholeBytes))) {
            LoadRun(reinterpret_cast<const float*>(t.data + hit[0].blob->at), hit[0].blob->got / 4, hit[0].run, &m->palette);
            m->feet = c.at;
        }
        if (s.whole && Belongs(k, *m)) Posing(t, s, hit[0], c);
    }

    // The enemy went a metre or more since the last time this was asked: did the mesh?
    static void GoesAlong(Track& t, MeshStory& m, uint64_t nowMs) {
        const V3 way = VSub(t.feet, t.markFeet);
        const float far_ = VLen(way);
        if (t.mark.n && (far_ < 1 || nowMs - t.markMs < 100)) return;
        if (t.mark.n && far_ < 60) {
            int went = 0, stayed = 0;
            for (int i = 0; i < t.now.n; ++i)
                for (int k = 0; k < t.mark.n; ++k) {
                    const V3 d{t.now.row[i][3] - t.mark.row[k][3], t.now.row[i][7] - t.mark.row[k][7], t.now.row[i][11] - t.mark.row[k][11]};
                    went += VLen(VSub(d, way)) < 0.4f * far_ + 0.3f;
                    stayed += VLen(d) < 0.05f;
                }
            if (stayed) ++m.stayed;
            else if (went) ++m.went;
        }
        t.mark = t.now;
        t.markFeet = t.feet;
        t.markMs = nowMs;
    }
    // Its bones since the last look: changed, or the very same? (Of several draws with one mesh, a row of fences: one that is where it was says it.)
    // In the pause menu nobody breathes: that something stood still counts only while somebody else is seen to move.
    // `sure`: all that was read are bones.
    void Moves(Track& t, MeshStory& m, uint64_t nowMs, bool sure) {
        const Track::Prints& p = t.prints;
        if (!p.n) return;
        if (!t.printsThen.n) return void(t.printsThen = p);
        const bool same = std::any_of(p.of, p.of + p.n, [&](uint64_t x) { return t.printsThen.Has(x); });
        // Its first bone is still, others are not: a mech's, or no bones at all.
        const bool others = same && std::none_of(p.all, p.all + p.n, [&](uint64_t x) { return t.printsThen.HasAll(x); });
        if (others) {
            if (sure) ++m.lives, livedMs_ = nowMs;
            t.printsThen = p;
            return;
        }
        if (same && p.ms - t.printsThen.ms < 250) return;  // a frame or two may well be alike, or the game stands still for a moment
        if (same && nowMs - p.ms > 2000) return void(t.printsThen = p);
        if (same && nowMs - livedMs_ > 500) return;
        if (same) ++m.frozen;
        else ++m.lives, livedMs_ = nowMs;
        t.printsThen = p;
    }
    static bool Moved(const MeshStory& m) { return m.went || m.stayed ? m.went > 2 * m.stayed : m.lives >= 2 && m.lives > 4 * m.frozen; }
    // The meshes of one model lie in one index buffer: the hull of a tank that has not moved yet is of the turret that aims.
    bool Kin(const KindStory& k, const MeshStory& m) const {
        return k.body.contains(m.id.ib);
    }
    // Whether a mesh seen by enemies of this kind is a part of them. It went along when one of them moved: yes; it stayed: no. While nobody has moved
    // a metre with it yet, its bones say it: a mech's are never the same for long, those of a wall always. (On the Wall, run102, sixty of the
    // sixty-four meshes known of the small mechs were houses, and only one in five of them came apart.)
    bool Belongs(const KindStory& k, const MeshStory& m) const {
        if (banned_.contains(m.key)) return false;
        return Moved(m) || (!m.stayed && Kin(k, m));
    }

    uint16_t PaletteAt(uint64_t rootSig) const {
        const auto i = palettes_.find(rootSig);
        return i == palettes_.end() ? 0 : i->second;
    }
    // A bone out of what was read of a palette. False: it is none, or nowhere near.
    static bool RowAt(const Haul& t, const Blob& b, uint32_t row, const Char& whom, M34* out) {
        M34 m;
        if ((row + 1) * 48 > b.got || !LoadMatrix(reinterpret_cast<const float*>(t.data + b.at) + row * 12, Form::T34, &m) || VLen(VSub(VPlace(m), whom.at)) > 2 * ReachOf(whom)) return false;
        if (out) *out = m;
        return true;
    }
    // One mesh of an enemy's pose in this frame.
    void Posing(const Haul& t, const Seen& s, const Hit& hit, const Char& c) {
        if (!words.pieces || hit.run.form != Form::T34 || hit.run.off) return;
        Pose& p = posing_[c.handle];
        p.frame = s.frame;
        p.feet = c.at;
        PoseItem i;
        i.key = s.key;
        i.triangles = s.id.count / 3;
        i.va = hit.blob->va;
        i.room = hit.blob->bytes / 48;
        LoadRun(reinterpret_cast<const float*>(t.data + hit.blob->at), hit.blob->got / 4, hit.run, &i.rows);
        // As many as the mesh has, one that is no bone where the one before it is: nothing hangs on it, or next to nothing.
        if (const uint32_t need = RowsOf(s.key); need && !i.rows.empty()) {
            const size_t had = std::min<size_t>(i.rows.size(), need);
            i.rows.resize(need, i.rows[0]);
            for (size_t r = 1; r < need; ++r)
                if (!RowAt(t, *hit.blob, static_cast<uint32_t>(r), c, &i.rows[r]) && r >= had) i.rows[r] = i.rows[r - 1];
        }
        p.item.push_back(std::move(i));
    }
    struct Counts {
        std::vector<std::vector<uint64_t>> lately;  // the meshes of its last frames, sorted
        uint64_t sinceMs = 0;                       // the first one
    };
    // The poses that are whole: every part the enemy had in most of its last frames, each with all its bones.
    //
    // A fight never gives a calm frame: shots flash over the hull (its meshes drawn once more), boosters burn, and at a sword's length half of the mech is
    // out of the picture. Asking for as many draws as in the frames before left five of six kills in the first live flight without a pose
    // ("not in sight when it died", run100). So what is there twice counts once, what is there now and then is left out, and a part missing in this
    // frame is where the one that shares its bones is, or else as it was in the last pose, brought along with the enemy.
    void KeepPoses(uint64_t nowMs) {
        Kept& k = Keep();
        for (auto& [handle, p] : posing_) {
            Counts& c = counts_[handle];
            if (!c.sinceMs) c.sinceMs = nowMs;
            for (size_t i = 0; i < p.item.size(); ++i)
                std::erase_if(p.item, [&, n = size_t{0}](const PoseItem& o) mutable {
                    const size_t at = n++;
                    const PoseItem& one = p.item[i];
                    return at > i && o.key == one.key && (o.va == one.va || (!o.rows.empty() && !one.rows.empty() && std::memcmp(&o.rows[0], &one.rows[0], sizeof(M34)) == 0));
                });
            std::vector<uint64_t> keys;
            for (const PoseItem& i : p.item) keys.push_back(i.key);
            std::sort(keys.begin(), keys.end());
            c.lately.push_back(std::move(keys));
            if (c.lately.size() > 8) c.lately.erase(c.lately.begin());
            // An enemy that has just come: not all of its meshes are known to be its own yet.
            if (nowMs - c.sinceMs < 500 || c.lately.size() < 4) continue;
            std::lock_guard lock(k.mutex);
            const auto had = k.pose.find(handle);
            const Pose* last = had == k.pose.end() ? nullptr : had->second.get();
            Pose q;
            if (!Compose(c, p, last, k, &q)) continue;
            bool whole = true;
            for (PoseItem& i : q.item) {
                const auto mesh = k.mesh.find(i.key);
                if (mesh == k.mesh.end()) continue;  // not read yet, or it cannot be: Take says so
                const size_t rows = static_cast<size_t>(std::max(mesh->second->facts.mostJoint, 0)) + 1;
                whole &= i.rows.size() >= rows;
                if (i.rows.size() > rows) i.rows.resize(rows);  // what lies behind them is nobody's
                if (!i.room) i.room = static_cast<uint32_t>(rows);
            }
            if (!whole) continue;
            q.ms = nowMs;
            k.pose[handle] = std::make_shared<const Pose>(std::move(q));
        }
        posing_.clear();
        if (counts_.size() > 256) counts_.clear();
    }
    // The parts it had in more than half of its last frames, in the order of the pose before (what was learnt of a mech holds for one order). False:
    // too much of it is missing.
    static bool Compose(const Counts& c, Pose& p, const Pose* last, const Kept& k, Pose* q) {
        std::vector<uint64_t> want, all;
        for (const auto& f : c.lately) all.insert(all.end(), f.begin(), f.end());
        std::sort(all.begin(), all.end());
        all.erase(std::unique(all.begin(), all.end()), all.end());
        for (const uint64_t key : all) {
            std::vector<ptrdiff_t> n;
            for (const auto& f : c.lately) n.push_back(std::count(f.begin(), f.end(), key));
            std::sort(n.begin(), n.end());
            want.insert(want.end(), static_cast<size_t>(n[(n.size() - 1) / 2]), key);
        }
        if (want.empty()) return false;
        q->frame = p.frame;
        q->feet = p.feet;
        const V3 way = last ? VSub(p.feet, last->feet) : V3{};
        auto weight = [&](uint64_t key) {
            const auto m = k.mesh.find(key);
            return m == k.mesh.end() ? 1.0f : 1.0f + static_cast<float>(m->second->facts.triangles);
        };
        std::vector<bool> used(p.item.size());
        auto take = [&](uint64_t key, const PoseItem* was) {  // of two with one mesh (a gun in each hand) the one that is where it was
            int best = -1;
            float off = 1e30f;
            for (size_t i = 0; i < p.item.size(); ++i) {
                if (used[i] || p.item[i].key != key || p.item[i].rows.empty()) continue;
                const float d = was && !was->rows.empty() ? VLen(VSub(VSub(VPlace(p.item[i].rows[0]), way), VPlace(was->rows[0]))) : static_cast<float>(i);
                if (d < off) off = d, best = static_cast<int>(i);
            }
            if (best >= 0) used[static_cast<size_t>(best)] = true;
            return best;
        };
        struct Slot {
            uint64_t key;
            const PoseItem* was;
            int now;
        };
        std::vector<Slot> slot;
        std::vector<uint64_t> left = want;
        for (size_t i = 0; last && i < last->item.size(); ++i)
            if (const auto w = std::find(left.begin(), left.end(), last->item[i].key); w != left.end()) slot.push_back({*w, &last->item[i], -1}), left.erase(w);
        for (const uint64_t key : left) slot.push_back({key, nullptr, -1});
        float there = 0, missing = 0;
        for (Slot& s : slot) {
            s.now = take(s.key, s.was);
            (s.now >= 0 ? there : missing) += weight(s.key);
        }
        if (missing > there) return false;
        for (const Slot& s : slot) {
            if (s.now >= 0) {
                q->item.push_back(p.item[static_cast<size_t>(s.now)]);
                continue;
            }
            if (!s.was) continue;  // never seen in a pose yet: it is not there
            PoseItem i = *s.was;
            const Slot* kin = nullptr;  // one that read the same bones, and is here
            for (const Slot& o : slot)
                if (o.now >= 0 && o.was && o.was->va == s.was->va) kin = &o;
            if (kin) {
                const PoseItem& n = p.item[static_cast<size_t>(kin->now)];
                i.va = n.va, i.room = n.room, i.rows = n.rows;
            } else {
                i.va = s.was->va | kNoAddress;  // no draw of this frame: only those that shared it then share it now
                for (M34& m : i.rows) m.m[0][3] += way.x, m.m[1][3] += way.y, m.m[2][3] += way.z;
            }
            q->item.push_back(std::move(i));
            ++q->filled;
        }
        return !q->item.empty();
    }

    void Died(const Person& p) {
        const size_t ki = KindIndex(p, p.deadMs);
        if (ki == ~size_t{0} || deaths_.size() >= 6) return;
        told_.push_back(p.c.handle);
        if (told_.size() > 64) told_.erase(told_.begin());
        KindStory& k = kinds_[ki];
        DeathStory d;
        d.who = p;
        d.kind = ki;
        d.at0 = p.c.at;
        d.bornAfter = g_frame.load(std::memory_order_relaxed);
        d.lastMs = p.deadMs;
        d.drawsBefore = k.enemyFrames ? static_cast<float>(k.drawn) / static_cast<float>(k.enemyFrames) : 0;
        deaths_.push_back(std::move(d));
        if (words.probe) Log("wreck: DEATH of %08X (kind %zu, class +0x%X, %zu meshes known, %.0f draws a frame), %.0f m off at (%.1f, %.1f, %.1f): its draws are watched", static_cast<unsigned>(p.c.handle),
            ki + 1, p.c.classRva, k.mesh.size(), deaths_.back().drawsBefore, p.away, p.c.at.x, p.c.at.y, p.c.at.z);
    }

    void Dead(const Haul& t, const Seen& s, const Hit* hit, DeathStory& d, uint64_t nowMs) {
        KindStory& k = kinds_[d.kind];
        const auto its = k.at.find(s.key);
        const int mesh = its == k.at.end() ? -1 : static_cast<int>(its->second);
        if (mesh >= 0 && !Belongs(k, k.mesh[static_cast<size_t>(mesh)])) return;
        if (s.whole && mesh >= 0) Posing(t, s, hit[0], d.who.c);
        const uint32_t born = g_store->site[s.site].born.load(std::memory_order_relaxed);
        if (mesh < 0 && born <= d.bornAfter) return;  // it was drawn before the death already: something that stands there
        Life* l = nullptr;
        for (Life& x : d.lives)
            if (x.key == s.key) l = &x;
        const M34& m = hit[0].first;
        if (!l) {
            if (d.lives.size() >= 96) return;
            Life n;
            n.key = s.key;
            n.mesh = mesh;
            n.id = s.id;
            n.firstMs = nowMs;
            n.born = born;
            n.at0 = VPlace(m);
            n.m0 = m;
            n.stride = s.b.vb[0].StrideInBytes;
            d.lives.push_back(n);
            l = &d.lives.back();
        }
        l->lastMs = d.lastMs = nowMs;
        ++l->draws;
        if (l->lastFrame != s.frame) l->lastFrame = s.frame, ++l->frames;
        l->passes |= 1u << static_cast<int>(s.b.pass);
        l->entries = std::max(l->entries, static_cast<int>(hit[0].count));
        l->at = VPlace(m);
        float trace = 0, a = 0, b = 0;
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) trace += m.m[r][c] * l->m0.m[r][c], a += m.m[r][c] * m.m[r][c], b += l->m0.m[r][c] * l->m0.m[r][c];
        if (a > 0 && b > 0) l->turned = std::max(l->turned, std::acos(std::clamp((trace * 3 / std::sqrt(a * b) - 1) / 2, -1.0f, 1.0f)) * 57.29578f);
        if (mesh >= 0 && !l->otherPsoMs) {
            bool knownPso = k.mesh[static_cast<size_t>(mesh)].passes.size() >= 16;
            for (const PassSeen& p : k.mesh[static_cast<size_t>(mesh)].passes) knownPso |= p.pso == s.b.pso;
            if (!knownPso) l->otherPsoMs = nowMs;
        }
        if (d.goneMs && mesh >= 0) d.who.c.at = VPlace(m);  // nobody else says where it is now
    }

    // ---- The log ----

    static std::string LayoutText(uint64_t pso, bool* readable) {
        book::Page page;
        VertexForm form;
        *readable = false;
        if (!book::Find(pso, &page)) return "its pipeline was not seen being made";
        std::string text;
        InputElement e[16];
        const int n = Elements(page, e);
        *readable = FormOf(e, n, &form);
        for (int i = 0; i < n; ++i) {
            char t[64];
            const FormatInfo f = InfoOf(e[i].format);
            std::snprintf(t, sizeof(t), "%s%s%u %s%s @%u:%u%s", i ? ", " : "", e[i].name, e[i].index, f.text, f.lanes ? "" : ("format " + std::to_string(e[i].format)).c_str(), e[i].slot, e[i].offset,
                          e[i].perInstance ? " (per instance)" : "");
            text += t;
        }
        return text.empty() ? "no vertex input at all" : text;
    }

public:
    static int Elements(const book::Page& page, InputElement (&e)[16]) {
        const int n = std::min<int>(page.elements, 16);
        for (int i = 0; i < n; ++i) e[i] = {page.element[i].name, page.element[i].index, page.element[i].slot, page.element[i].offset, page.element[i].format, page.element[i].perInstance != 0};
        FillOffsets(e, n);
        return n;
    }

private:
    static const char* MemoryText(uint64_t va) {
        uint8_t* cpu = nullptr;
        size_t avail = 0;
        return !va ? "none" : nsprobe::UploadCpu(va, &cpu, &avail) ? "upload memory" : "the card's own memory";
    }

    void SayKind(size_t index, uint64_t nowMs) {
        KindStory& k = kinds_[index];
        saidMs_ = nowMs;
        ++k.times;
        Log("wreck: KIND %zu: class +0x%X, AP %d, %.1f m wide, %.1f m high: %zu meshes%s, %.1f draws a frame (%zu enemies, %u frames)", index + 1, k.kind.classRva, k.kind.apMost,
            k.kind.radius * 2, k.kind.height, k.mesh.size(), k.said ? " by now" : "", k.enemyFrames ? static_cast<float>(k.drawn) / static_cast<float>(k.enemyFrames) : 0.0f, k.enemies.size(),
            k.enemyFrames);
        std::string layoutBefore;
        for (size_t i = k.said; i < k.mesh.size(); ++i) {
            const MeshStory& m = k.mesh[i];
            const Bound& b = m.b;
            if (!Belongs(k, m)) {
                Log("wreck:   %zu.%zu: IB %s count %u first %u: something that stands there (it went along %d times, stayed %d times)", index + 1, i + 1, HexOf(m.id.ib).c_str(), m.id.count, m.id.first, m.went, m.stayed);
                continue;
            }
            Log("wreck:   %zu.%zu: IB %s count %u first %u base %d, %s, %s, %u instance%s; IB in %s (%u bytes), VB in %s (%u bytes, stride %u%s); its enemy went %.0f m with it", index + 1,
                i + 1, HexOf(m.id.ib).c_str(), m.id.count, m.id.first, m.id.base, b.ibFormat == DXGI_FORMAT_R16_UINT ? "16 bit" : b.ibFormat == DXGI_FORMAT_R32_UINT ? "32 bit" : "format ?",
                b.topology == D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST ? "triangles" : b.topology == D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP ? "a strip" : "topology ?", m.instances, m.instances == 1 ? "" : "s",
                MemoryText(b.ib), b.ibBytes, MemoryText(b.vb[0].BufferLocation), b.vb[0].SizeInBytes, b.vb[0].StrideInBytes,
                b.vb[1].BufferLocation ? (", slot 1 stride " + std::to_string(b.vb[1].StrideInBytes) + (b.vb[2].BufferLocation ? ", slot 2 stride " + std::to_string(b.vb[2].StrideInBytes) : "")).c_str() : "",
                m.with);
            std::string bones;
            for (const Spot& s : m.spots) {
                char t[200];
                std::snprintf(t, sizeof(t), "%s%s (%u bytes): %d x %s, %.1f to %.1f m from its feet", bones.empty() ? "" : "; ", PlaceText(s.place).c_str(), s.bytes, s.entries, FormText(s.form), s.nearest,
                              s.middle);
                bones += t;
                if (s.before + s.notBefore) bones += " (the frame before's in " + std::to_string(s.before) + " of " + std::to_string(s.before + s.notBefore) + ")";
            }
            Log("wreck:     bones: %s. As the draw was recorded they were there in %u, not yet in %u, bound elsewhere in %u", bones.c_str(), m.same, m.other, m.moved);
            std::string passes;
            for (const PassSeen& p : m.passes) {
                book::Page page;
                const bool found = book::Find(p.pso, &page);
                char t[160];
                std::snprintf(t, sizeof(t), "%s%s %u target%s (format %u) %ux%u x%u vs %08X ps %08X", passes.empty() ? "" : "; ", drawhide::PassText(p.pass), p.targets, p.targets == 1 ? "" : "s", p.rtv,
                              p.width, p.height, p.draws, found ? static_cast<unsigned>(page.vs) : 0u, found ? static_cast<unsigned>(page.ps) : 0u);
                passes += t;
            }
            Log("wreck:     passes: %s", passes.c_str());
            bool readable = false;
            const std::string layout = LayoutText(b.pso, &readable);
            Log("wreck:     vertex: %s%s", layout == layoutBefore ? "as the one before" : layout.c_str(), readable ? "" : " (NOT one that can be read)");
            layoutBefore = layout;
        }
        k.said = k.mesh.size();
    }

    void SayDeath(const DeathStory& d) {
        const auto at = [&](uint64_t ms) { return static_cast<double>(static_cast<int64_t>(ms - d.who.deadMs)) / 1000.0; };
        std::string gone = "its character is still in the world";
        if (d.goneMs) {
            char t[64];
            std::snprintf(t, sizeof(t), "its character left the world at %+.2f s", at(d.goneMs));
            gone = t;
        }
        Log("wreck: AFTER THE DEATH of %08X (kind %zu): %s", static_cast<unsigned>(d.who.c.handle), d.kind + 1, gone.c_str());
        {
            Kept& k = Keep();
            std::lock_guard lock(k.mutex);
            for (const auto& l : k.live)
                if (l->handle == d.who.c.handle)
                    Log("wreck:   in pieces: the game drew them for us in %u frames, till %+.2f s (the lines below are of the time before)", l->frames.load(), at(l->drawnMs.load()));
        }
        // Its own meshes, those that ended together in one line.
        std::vector<const Life*> own, fresh;
        for (const Life& l : d.lives) (l.mesh >= 0 ? own : fresh).push_back(&l);
        std::sort(own.begin(), own.end(), [](const Life* a, const Life* b) { return a->lastMs != b->lastMs ? a->lastMs < b->lastMs : a->mesh < b->mesh; });
        for (size_t i = 0; i < own.size();) {
            std::string names;
            size_t j = i;
            float gone_ = 0, turned = 0;
            uint64_t other = 0;
            for (; j < own.size() && own[j]->lastMs - own[i]->lastMs < 60; ++j) {
                names += (names.empty() ? "" : " ") + std::to_string(d.kind + 1) + "." + std::to_string(own[j]->mesh + 1);
                gone_ = std::max(gone_, VLen(VSub(own[j]->at, own[j]->at0)));
                turned = std::max(turned, own[j]->turned);
                if (own[j]->otherPsoMs && (!other || own[j]->otherPsoMs < other)) other = own[j]->otherPsoMs;
            }
            char t[96] = "";
            if (other) std::snprintf(t, sizeof(t), ", with a pipeline not seen before from %+.2f s", at(other));
            Log("wreck:   drawn till %+.2f s: %s (went %.1f m, turned %.0f degrees%s)", at(own[j - 1]->lastMs), names.c_str(), gone_, turned, t);
            i = j;
        }
        if (own.empty()) Log("wreck:   none of its known meshes was seen again after it died");
        std::sort(fresh.begin(), fresh.end(), [](const Life* a, const Life* b) { return a->draws > b->draws; });
        for (size_t i = 0; i < fresh.size() && i < 8; ++i) {
            const Life& l = *fresh[i];
            Log("wreck:   NEW at its place: IB %s count %u first %u base %d, stride %u, %d matri%s, in the%s%s%s, %+.2f to %+.2f s (%u frames, %u draws), %.1f m from where it died, went %.1f m, turned %.0f degrees",
                HexOf(l.id.ib).c_str(), l.id.count, l.id.first, l.id.base, l.stride, l.entries, l.entries == 1 ? "x" : "ces", l.passes & 1u << static_cast<int>(Pass::View) ? " view" : "",
                l.passes & 1u << static_cast<int>(Pass::Shadow) ? " shadows" : "", l.passes & (1u << static_cast<int>(Pass::Flat) | 1u << static_cast<int>(Pass::Unknown)) ? " others" : "", at(l.firstMs),
                at(l.lastMs), l.frames, l.draws, VLen(VSub(l.at0, d.at0)), VLen(VSub(l.at, l.at0)), l.turned);
        }
        if (fresh.size() > 8) Log("wreck:   ... and %zu more new ones", fresh.size() - 8);
        if (fresh.empty()) Log("wreck:   nothing new was drawn at its place with a matrix of its own");
    }

    std::vector<Person> people_;
    std::vector<Char> chars_;
    std::vector<uint64_t> live_, told_;
    std::vector<KindStory> kinds_;
    std::vector<DeathStory> deaths_;
    std::unordered_map<uint64_t, Track> tracks_;
    std::unordered_map<uint64_t, uint32_t> frames_;
    std::unordered_map<int, int> misses_;
    static constexpr size_t kMostMeshes = 1000;              // of a kind, what stands beside it with them until it is known to stand
    uint64_t livedMs_ = 0;                                   // when some mesh's bones were last seen to have changed
    std::unordered_map<uint64_t, uint64_t> scenery_;         // meshes that never stir, until when that is taken for granted (ms)
    std::unordered_map<uint64_t, uint16_t> palettes_;        // by root signature: where the meshes with many bones have them
    std::unordered_set<uint64_t> banned_;                    // NotTheirs
    std::unordered_set<uint64_t> elsewhere_;                 // meshes that are also drawn where nobody is
    std::unordered_map<uint64_t, Pose> posing_;             // this frame's, by handle
    std::unordered_map<uint64_t, Counts> counts_;
    std::vector<M34> matrices_;
    int watched_ = 0;
    uint64_t saidMs_ = 0;
};

}  // namespace
}  // namespace rv::wreck
