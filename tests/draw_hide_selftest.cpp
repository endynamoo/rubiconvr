// The head's draws left out at the draw level (src/body/DrawHide.h, docs/HEAD-HIDE.md 9): the switch file's
// words, a world matrix found in a draw's constants in both conventions, the places ignored as the camera's,
// a key's verdict, the lock-free key table, the passes, and the head's steadiness. Run:
//   build\bin\draw_hide_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#include "body/DrawHide.h"
#include "body/HeadHide.h"

using namespace rv::drawhide;

namespace {

int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// A rotation about Y by `a` with scale `s`: three axes as rows.
void Axes3(float a, float s, float out[9]) {
    const float c = std::cos(a) * s, n = std::sin(a) * s;
    const float m[9] = {c, 0, -n, 0, s, 0, n, 0, c};
    std::memcpy(out, m, sizeof(m));
}

// Row-vector form (the game's CSCamera layout, D3D's own): rows X, Y, Z, T.
void PutRows(float* f, float a, float s, P3 t) {
    float r[9];
    Axes3(a, s, r);
    const float m[16] = {r[0], r[1], r[2], 0, r[3], r[4], r[5], 0, r[6], r[7], r[8], 0, t.x, t.y, t.z, 1};
    std::memcpy(f, m, sizeof(m));
}

// Column-vector form: the transpose (the translation in the fourth column).
void PutCols(float* f, float a, float s, P3 t, bool fourthRow) {
    float r[9];
    Axes3(a, s, r);
    const float m[16] = {r[0], r[3], r[6], t.x, r[1], r[4], r[7], t.y, r[2], r[5], r[8], t.z, 0, 0, 0, 1};
    std::memcpy(f, m, fourthRow ? sizeof(m) : 12 * sizeof(float));
}

struct Found {
    uint32_t offset;
    int form;
    P3 t;
};
std::vector<Found> All(const float* f, size_t n) {
    std::vector<Found> out;
    ForEachTransform(f, n, [&](uint32_t offset, int form, P3 t) { out.push_back({offset, form, t}); });
    return out;
}

}  // namespace

int main() {
    const P3 head{0.0f, 15.73f, 1.0f};  // run42's 'Head' bone

    // ---- The words ----
    {
        Config c = ParseConfig("");
        Check(!c.learn && !c.draws && !c.hideShadows && c.radius == kDefaultRadius && !c.Active() && c.error.empty(),
              "words: an empty file is off, radius 1.2, shadows kept");
        c = ParseConfig("learn\nDraws ON\r\nradius 0.8 shadows hide");
        Check(c.learn && c.draws && c.hideShadows && std::fabs(c.radius - 0.8f) < 1e-6f && c.error.empty() && c.rest.empty(),
              "words: learn, draws on, radius, shadows hide (any case, any spacing)");
        c = ParseConfig("draws off shadows keep");
        Check(!c.draws && !c.hideShadows && !c.Active(), "words: draws off, shadows keep");
        c = ParseConfig("state all 2 learn all coloralpha 0.5 draws on");
        Check(c.learn && c.draws && c.rest == "state all 2 all coloralpha 0.5", "words: the entity toggle's words pass through in order");
        Check(rv::headhide::ParseHideConfig(c.rest).error.empty() && rv::headhide::ParseHideConfig(c.rest).fields.size() == 5,
              "words: the entity toggle reads the rest without an error");
        Check(!rv::headhide::ParseHideConfig("learn").error.empty() &&
                  rv::headhide::ParseHideConfig(ParseConfig("learn draws on radius 2").rest).error.empty(),
              "words: draw words alone leave the entity toggle nothing (and no error)");
        Check(!ParseConfig("draws maybe").error.empty() && !ParseConfig("radius 0").error.empty() &&
                  !ParseConfig("radius 50").error.empty() && !ParseConfig("shadows").error.empty() &&
                  !ParseConfig("radius").error.empty(),
              "words: bad values are named");
        Check(ParseConfig("radius 50").radius == kDefaultRadius, "words: a bad radius keeps the default");
        c = ParseConfig("key 0x2013A0000 3456 key 7ff0 12 draws on");
        Check(c.forced.size() == 2 && c.forced[0].ib == 0x2013A0000ull && c.forced[0].count == 3456 && c.forced[1].ib == 0x7ff0 &&
                  c.forced[1].count == 12 && c.draws && c.error.empty(),
              "words: forced keys (hex index buffer, count)");
        Check(!ParseConfig("key 12").error.empty() && !ParseConfig("key zz 3").error.empty(), "words: a bad key is named");
        c = ParseConfig("keep 2013b0000 36 key 10 3");
        Check(c.kept.size() == 1 && c.kept[0].ib == 0x2013B0000ull && c.kept[0].count == 36 && c.forced.size() == 1 && c.error.empty() &&
                  !c.SameMatching(ParseConfig("key 10 3")) && !ParseConfig("keep 5").error.empty(),
              "words: kept keys (never skipped)");
        Check(ParseConfig("radius 1.2").SameMatching(ParseConfig("learn draws on")) &&
                  !ParseConfig("radius 1.0").SameMatching(ParseConfig("")) && !ParseConfig("key 10 3").SameMatching(ParseConfig("")),
              "words: only the radius and the keys change the matching");
    }

    // ---- A world matrix in the constants ----
    {
        alignas(16) float f[64] = {};
        const P3 t{0.2f, 15.9f, 1.1f};
        PutRows(f + 16, 0.7f, 1.0f, t);
        std::vector<Found> all = All(f, 64);
        Check(all.size() == 1 && all[0].offset == 64 && all[0].form == kRows && Dist(all[0].t, t) < 1e-6f,
              "matrix: row vectors (rows X, Y, Z, T), translation in the fourth row, at +0x40");
        Check(Dist(all[0].t, head) < 0.3f, "matrix: its distance to the head bone");

        std::memset(f, 0, sizeof(f));
        PutCols(f + 4, 0.7f, 1.0f, t, true);
        all = All(f, 64);
        Check(all.size() == 1 && all[0].offset == 16 && all[0].form == kCols && Dist(all[0].t, t) < 1e-6f,
              "matrix: column vectors, translation in the fourth column");

        std::memset(f, 0, sizeof(f));
        PutCols(f + 8, -1.2f, 1.0f, t, false);
        f[20] = 0.5f, f[21] = 3.0f, f[22] = 7.0f, f[23] = 0.25f;  // other data after the three rows
        all = All(f, 64);
        Check(all.size() == 1 && all[0].offset == 32 && all[0].form == kCols3 && Dist(all[0].t, t) < 1e-6f,
              "matrix: three rows (float3x4), other data in the fourth");

        std::memset(f, 0, sizeof(f));
        PutRows(f, 0.3f, 2.5f, t);
        Check(All(f, 16).size() == 1 && All(f, 16)[0].form == kRows, "matrix: a scaled one is still a transform");
        Check(All(f, 15).empty(), "matrix: 15 floats are not a 4x4");

        // The same floats are never read in the other convention (a row-vector matrix as 3 rows has no translation).
        Check(All(f, 16).size() == 1, "matrix: one convention per matrix");

        std::memset(f, 0, sizeof(f));
        PutRows(f, 0.0f, 1.0f, {0, 0, 0});
        Check(All(f, 64).empty(), "matrix: an identity (no translation) is refused, and so are zeros");

        // run42's dump: a projection, a view-projection and vectors are no transforms.
        const float proj[16] = {1.5966f, 0, 0, 0, 0, 0.89809f, 0, -0.00014f, 0, 0, 0, 1, 0, 0, 1, 0};
        Check(All(proj, 16).empty(), "matrix: a projection is not one");
        const float vp[16] = {-0.6259f, 0.00031f, 0.0232f, 0, 0.00509f, 1.10669f, 0.12259f, 0,
                              0,        0,        0,       1, -0.03655f, 0.11005f, -0.99325f, 0};
        Check(All(vp, 16).empty(), "matrix: a view-projection is not one");
        const float sheared[16] = {1, 0.5f, 0, 0, 0.5f, 1, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1};
        Check(All(sheared, 16).empty(), "matrix: axes not at right angles are refused");
        float nan[16];
        PutRows(nan, 0.1f, 1.0f, t);
        nan[13] = std::nanf("");
        Check(All(nan, 16).empty(), "matrix: a translation that is not a number is refused");

        // The camera's view (column vectors, translation -R.P): a transform, but far from the head.
        const float view[16] = {-0.9842f, 0.05375f, 0.1687f,   -0.97407f, 0.06162f, 0.99722f, 0.0418f, -15.70851f,
                                -0.16598f, 0.05153f, -0.98478f, -0.08393f, 0,        0,        0,       1};
        all = All(view, 16);
        Check(all.size() == 1 && all[0].form == kCols && Dist(all[0].t, head) > 20.0f,
              "matrix: the view's own translation is far from the head");
    }

    // ---- Places and one look ----
    {
        Check(PlaceText(PlaceOf(SourceOfRoot(3), 0x40, kRows)) == "root CBV 3 +0x40 rows" &&
                  PlaceText(PlaceOf(SourceOfTable(2, 1), 0x130, kCols3)) == "table 2 CBV 1 +0x130 3 rows",
              "places: named by source, offset and form");
        Check(SourceOfTable(kRoots - 1, kTableCbvs - 1) == kSources - 1 &&
                  PlaceOf(kSources - 1, kReadBytes - 16, kForms - 1) == kPlaces - 1,
              "places: the last one is in range");
        Check(!CommonPlace(31, 31) && CommonPlace(17, 32) && !CommonPlace(16, 32) && !CommonPlace(3, 400),
              "places: common once ripe and in over half the looks");

        auto places = std::make_unique<PlaceStats>();
        // Every draw's buffer: the camera's world (AT the head bone) at +0x00; the object's own matrix at +0x40.
        alignas(16) float f[64];
        const int source = SourceOfRoot(2);
        int counted = 0, uncounted = 0;
        for (int i = 0; i < 40; ++i) {
            std::memset(f, 0, sizeof(f));
            PutRows(f, 0.2f, 1.0f, {head.x + 0.01f, head.y, head.z});
            PutRows(f + 16, 0.0f, 1.0f, {30.0f + static_cast<float>(i), 2.0f, -40.0f});  // the world's meshes
            Look look;
            LookAt(f, 64, source, head, 1.2f, nullptr, 0, places.get(), &look);
            (Counts(look) ? counted : uncounted)++;
            if (Counts(look)) Check(!IsHit(look, 1.2f), "look: a far mesh is no hit once the camera's place is ignored");
        }
        Check(uncounted == 31 && counted == 9, "look: a source's first 31 looks only teach its places");
        Check(CommonPlace(places->hits[PlaceOf(source, 0, kRows)].load(), places->sourceLooks[source].load()),
              "look: the camera's place is common");

        // The head's own draw: its matrix near the head bone at +0x40.
        std::memset(f, 0, sizeof(f));
        PutRows(f, 0.2f, 1.0f, {head.x + 0.01f, head.y, head.z});
        PutRows(f + 16, 1.0f, 1.0f, {head.x, head.y - 0.35f, head.z + 0.1f});
        Look look;
        LookAt(f, 64, source, head, 1.2f, nullptr, 0, places.get(), &look);
        Check(Counts(look) && IsHit(look, 1.2f) && look.place == PlaceOf(source, 0x40, kRows) && std::fabs(look.nearest - 0.364f) < 0.01f,
              "look: the head's matrix is a hit, 0.36 m from the bone, at +0x40");
        Check(!IsHit(look, 0.2f), "look: not within a smaller radius");

        // The core, 2.4 m under the head: seen, not a hit.
        PutRows(f + 16, 1.0f, 1.0f, {head.x, head.y - 2.4f, head.z});
        look = Look{};
        LookAt(f, 64, source, head, 1.2f, nullptr, 0, places.get(), &look);
        Check(Counts(look) && !IsHit(look, 1.2f) && std::fabs(look.nearest - 2.4f) < 0.01f, "look: the core is seen at 2.4 m, no hit");

        // Nothing readable: counted, as no hit (the key becomes 'not the head' and stops costing looks).
        look = Look{};
        Check(Counts(look) && !IsHit(look, 1.2f), "look: a draw with no readable constants counts as no hit");

        // A new source that hits while it is still learning: the look is not counted.
        look = Look{};
        LookAt(f, 64, source, head, 1.2f, nullptr, 0, places.get(), &look);
        PutRows(f + 16, 1.0f, 1.0f, {head.x, head.y, head.z});
        LookAt(f, 64, SourceOfTable(0, 0), head, 1.2f, nullptr, 0, places.get(), &look);
        Check(!Counts(look), "look: a hit at a place still being learned does not count yet");
        // The camera's own matrix is known by its position, wherever it is and before any place is learned: with
        // the head 27 cm from the camera (run42), a sky dome centred on the camera is not the head.
        {
            auto fresh = std::make_unique<PlaceStats>();
            for (int i = 0; i < 40; ++i) {
                Look none;
                LookAt(f, 64, SourceOfRoot(5), head, 1.2f, nullptr, 0, fresh.get(), &none);  // ripen the source
            }
            fresh->Clear();
            fresh->sourceLooks[SourceOfRoot(5)].store(kRipeLooks);
            const P3 cam{-0.004f, 15.709f, 0.728f};
            const P3 cams[2] = {{5, 5, 5}, cam};
            alignas(16) float g[32] = {};
            PutRows(g, 0.4f, 1.0f, cam);
            PutCols(g + 16, 0.4f, 50.0f, {cam.x + 0.001f, cam.y, cam.z}, true);  // a sky dome, scaled, at the camera
            Look sky;
            LookAt(g, 32, SourceOfRoot(5), head, 1.2f, cams, 2, fresh.get(), &sky);
            Check(Counts(sky) && !IsHit(sky, 1.2f) && sky.place < 0, "look: matrices at a written camera's position are the camera's");
            Look without;
            LookAt(g, 32, SourceOfRoot(5), head, 1.2f, cams, 1, fresh.get(), &without);
            Check(IsHit(without, 1.2f), "look: (without that camera known they would be hits)");
            Check(AtCamera({1, 2, 3.001f}, cams, 0) == false && AtCamera({5, 5, 5.001f}, cams, 2) && !AtCamera({5, 5, 5.01f}, cams, 2),
                  "look: the same position to 2 mm");
        }
        LookAt(nullptr, 64, -1, head, 1.2f, nullptr, 0, places.get(), &look);
        LookAt(f, 8, source, head, 1.2f, nullptr, 0, places.get(), &look);
        Check(look.blocks == 2, "look: a bad source or a short block is left out");
    }

    // ---- Verdicts ----
    {
        Check(Judge(3, 3) == Verdict::Undecided && Judge(4, 3) == Verdict::Head && Judge(4, 4) == Verdict::Head &&
                  Judge(4, 2) == Verdict::NotHead && Judge(8, 6) == Verdict::Head && Judge(8, 5) == Verdict::NotHead,
              "verdict: the head's in 3 of 4 looks, never before 4");
        Check(WantsLook(0, 7) && WantsLook(kFlagForced, 7), "looks: an undecided key always");
        Check(SkipKey(kFlagHead) && SkipKey(kFlagHead | kFlagDecided) && SkipKey(kFlagForced) && !SkipKey(kFlagDecided) && !SkipKey(0) &&
                  !SkipKey(kFlagHead | kFlagKept) && !SkipKey(kFlagForced | kFlagKept),
              "skip: the head's and the forced keys, never a kept one");
        Check(WantsLook(kFlagDecided | kFlagHead, kRecheckHead * 3) && !WantsLook(kFlagDecided | kFlagHead, kRecheckHead * 3 + 1),
              "looks: the head's keys every 16th draw");
        Check(WantsLook(kFlagDecided, kRecheckOther) && !WantsLook(kFlagDecided, kRecheckHead),
              "looks: any other decided key rarely");
    }

    // ---- The key table ----
    {
        auto table = std::make_unique<KeyTable>();
        Check(KeyId(0x1000, 36, 0) != KeyId(0x1000, 36, 6) && KeyId(0x1000, 36, 0) != KeyId(0x1000, 30, 0) &&
                  KeyId(0x1000, 36, 0) != KeyId(0x2000, 36, 0) && KeyId(0, 0, 0) != 0,
              "keys: index buffer, count and first index all tell keys apart; never 0");
        bool made = false;
        const uint64_t id = KeyId(0x2013A0000ull, 3456, 0);
        const int at = table->Find(id, &made);
        Check(at >= 0 && made && table->Used() == 1 && table->Flags(at) == 0, "keys: a new key is made, undecided");
        made = false;
        Check(table->Find(id, &made) == at && !made && table->Used() == 1, "keys: found again in its slot");
        for (int i = 0; i < 3; ++i) table->Count(at, true);
        Check(!(table->Flags(at) & kFlagDecided), "keys: 3 looks decide nothing");
        table->Count(at, true);
        Check(table->Flags(at) == (kFlagDecided | kFlagHead), "keys: 4 hits of 4: the head's");
        table->Count(at, false);
        Check(table->Flags(at) == (kFlagDecided | kFlagHead), "keys: 4 of 5 still");
        table->Count(at, false);
        Check(table->Flags(at) == kFlagDecided, "keys: 4 of 6: not the head's any more (a reused buffer is let go)");
        table->OrFlags(at, kFlagForced);
        table->Count(at, false);
        Check(table->Flags(at) == (kFlagDecided | kFlagForced), "keys: a forced key stays forced through a verdict");
        const int far = table->Find(KeyId(0x3000, 12, 0));
        for (int i = 0; i < 200; ++i) table->Count(far, i % 2 == 0);
        Check(table->Stat(far).looks.load() < kHalveAt && table->Flags(far) == kFlagDecided, "keys: the counts are halved, the verdict kept");

        // Full around a slot: refused, never a wrong slot.
        auto full = std::make_unique<KeyTable>();
        int refused = 0;
        for (uint64_t i = 1; i <= KeyTable::kSize * 2; ++i) refused += full->Find(i * 0x9E3779B97F4A7C15ull | 1) < 0 ? 1 : 0;
        Check(refused > 0 && full->Used() <= KeyTable::kSize, "keys: a full table refuses new keys");

        // Rebuild keeps the head's and the forced keys with their verdicts.
        const uint64_t headId = KeyId(0x5000, 900, 0), forcedId = KeyId(0x6000, 300, 0), otherId = KeyId(0x7000, 60, 0);
        int h = table->Find(headId);
        table->Stat(h).ib.store(0x5000);
        table->Stat(h).count.store(900);
        for (int i = 0; i < 4; ++i) table->Count(h, true);
        table->OrFlags(table->Find(forcedId), kFlagForced);
        table->Find(otherId);
        const size_t kept = table->Rebuild();
        h = table->Find(headId, &(made = false));
        Check(kept == 3 && table->Used() == 3 && !made && table->Flags(h) == (kFlagDecided | kFlagHead) &&
                  table->Stat(h).ib.load() == 0x5000 && table->Stat(h).count.load() == 900 && table->Stat(h).looks.load() == 4,
              "keys: a rebuild keeps the head's keys, their verdicts and counts");
        Check((table->Flags(table->Find(forcedId)) & kFlagForced) != 0, "keys: and the forced ones");
        table->Find(otherId, &(made = false));
        Check(made, "keys: every other key is learned again");
        table->Clear();
        Check(table->Used() == 0 && table->Find(headId, &(made = false)) >= 0 && made, "keys: cleared");

        // Several threads making the same keys: one slot each.
        auto shared = std::make_unique<KeyTable>();
        std::vector<std::thread> threads;
        std::atomic<int> bad{0};
        for (int t = 0; t < 4; ++t) {
            threads.emplace_back([&] {
                for (uint32_t i = 0; i < 2000; ++i) {
                    const int a = shared->Find(KeyId(0x9000, i + 1, 0));
                    if (a < 0 || shared->Id(a) != KeyId(0x9000, i + 1, 0)) bad.fetch_add(1);
                    else shared->Count(a, true);
                }
            });
        }
        for (auto& t : threads) t.join();
        Check(bad.load() == 0 && shared->Used() == 2000, "keys: four threads, 2000 keys, one slot each");
    }

    // ---- Passes ----
    {
        Check(ClassifyPass(1, true, true, 3840, 2160, 3840, 2160) == Pass::View && ClassifyPass(4, true, false, 0, 0, 0, 0) == Pass::View,
              "pass: colour and depth is the view (the scene, its G-buffer)");
        Check(ClassifyPass(1, false, false, 0, 0, 3840, 2160) == Pass::Flat && ClassifyPass(0, false, false, 0, 0, 3840, 2160) == Pass::Unknown,
              "pass: colour without depth is flat (post-processing, the HUD); no targets is unknown");
        Check(ClassifyPass(0, true, true, 3840, 2160, 3840, 2160) == Pass::View &&
                  ClassifyPass(0, true, true, 1920, 1080, 3840, 2160) == Pass::View,
              "pass: depth only in the screen's shape is the view's depth (the pre-pass, its halves)");
        Check(ClassifyPass(0, true, true, 4096, 4096, 3840, 2160) == Pass::Shadow &&
                  ClassifyPass(0, true, true, 2048, 2048, 3840, 2160) == Pass::Shadow,
              "pass: depth only at another shape is a shadow map");
        Check(ClassifyPass(0, true, false, 0, 0, 3840, 2160) == Pass::Unknown && ClassifyPass(0, true, true, 4096, 4096, 0, 0) == Pass::Unknown,
              "pass: an unknown depth target or screen is unknown");
        Check(SkipIn(Pass::View, false) && !SkipIn(Pass::Shadow, false) && !SkipIn(Pass::Unknown, false),
              "skip: the view only, so the head's shadow stays");
        Check(SkipIn(Pass::Shadow, true) && !SkipIn(Pass::Unknown, true) && Watched(Pass::View, false) && !Watched(Pass::Shadow, false),
              "skip: `shadows hide` takes the shadow too; an unknown pass never");
        Check(!SkipIn(Pass::Flat, false) && !SkipIn(Pass::Flat, true) && !Watched(Pass::Flat, true),
              "skip: a flat pass is never looked at (a full-screen pass is never the head)");
    }

    // ---- The head's steadiness ----
    {
        Check(Steady(0.0f, 50, 1.2f) && Steady(0.5f, 50, 1.2f), "steady: standing, and walking at 10 m/s");
        Check(!Steady(2.0f, 50, 1.2f), "steady: not while boosting at 40 m/s (the constants may be a frame old)");
        Check(!Steady(0.5f, 50, 0.3f) && !Steady(0.0f, 0, 1.2f), "steady: a small radius asks for less speed; no time is no answer");
    }

    std::printf("%s (%d failure(s))\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures ? 1 : 0;
}
