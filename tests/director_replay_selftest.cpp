// The director in a world whose four cameras hand OUR picture on, as the game's do (src/director/CameraWord.h), and run68
// played again: the signs of its log, 15:14:38 to 15:27:47 of 2026-12-22. Run:
//   build\bin\director_replay_selftest.exe
// Why: director_selftest's game only ever said "chase camera: yes". Run68's log said "no" from the frame on in which the
// head camera became ours, because the camera that was compared was a copy of ours.
// Against b4cd4c2 (the code run68 ran) this file compiles too, reads slot 1 as that did, and fails.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>

#include "camwrite/CamMath.h"
#include "director/Director.h"
#include "director/DirectorConfig.h"
#if __has_include("director/CameraWord.h")
#include "director/CameraWord.h"
#define NEW_RULE 1
#else
#define NEW_RULE 0
#endif

using namespace rv::director;
using rv::camwrite::CamMatrix;
using rv::camwrite::CamPose;
using rv::camwrite::FromMatrix;
using rv::camwrite::SameBits;
using rv::camwrite::V3;

namespace {
int g_failures = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

constexpr float kRad = 1 / 57.29578f;

// A camera at `pos`, turned `yaw` and `pitch` degrees.
CamMatrix At(V3 pos, float yaw, float pitch) {
    const float cy = std::cos(yaw * kRad), sy = std::sin(yaw * kRad), cp = std::cos(pitch * kRad), sp = std::sin(pitch * kRad);
    CamMatrix m;
    const float f[16] = {cy, 0, -sy, 0, sy * sp, cp, cy * sp, 0, sy * cp, -sp, cy * cp, 0, pos.x, pos.y, pos.z, 1};
    for (int i = 0; i < 16; ++i) m.f[i] = f[i];
    return m;
}

// The game: an AC, its chase camera 27 m behind it, a scene's camera, and the four slots.
struct World {
    double ms = 0;
    bool runs = true;       // the world goes on (a pause: slot 3 is not written)
    bool copies = true;     // ... and slot 1 and 0 are still copied then (run68's first and last pause; not in the others)
    bool scene = false;     // slot 1 comes from slot 2
    bool rests = false;     // the AC stands: its chase camera is a new value in every other frame only [live, run69 15:37:11: 60 of 120]
    float sceneOff = 30, sceneTurn = 15;  // the scene's camera, from the chase camera's
    V3 ac{0, 6, 0};
    float yaw = 180;
    CamMatrix slot[4], rig;

    void Move(double dt) {
        ms += dt;
        if (!runs) return;
        const float t = static_cast<float>(ms / 1000);
        if (!rests) {
            yaw = 180 + 60 * std::sin(t * 0.7f);
            const float speed = 45 + 45 * std::sin(t * 0.31f);  // up to 90 m/s
            ac.x += std::sin(yaw * kRad) * speed * static_cast<float>(dt / 1000);
            ac.z += std::cos(yaw * kRad) * speed * static_cast<float>(dt / 1000);
        }
        rig = At({ac.x - 27 * std::sin(yaw * kRad), ac.y + 6, ac.z - 27 * std::cos(yaw * kRad)}, yaw,
                 rests ? 1 + 0.01f * std::sin(std::floor(t * 60) * 0.1f) : 1);
    }
    CamMatrix SceneCamera() const {
        const CamPose c = FromMatrix(rig);
        return At({c.pos.x + sceneOff, c.pos.y, c.pos.z}, yaw + sceneTurn, 1 + static_cast<float>(std::fmod(ms, 1000.0)) * 1e-5f);
    }
    CamMatrix Eye(int writes) const {  // ours: at the AC's head, the pilot looks round, a little newer with each write
        const float t = static_cast<float>(ms / 1000);
        return At({ac.x + 0.3f, ac.y + 3.9f, ac.z + 1}, yaw + 40 * std::sin(t * 1.3f) + writes * 0.001f, 10 * std::sin(t));
    }
};

// render/CamWrite.cpp's pass over the slots, as far as it matters here, and what it tells the director.
struct Mod {
    struct Cam {
        CamMatrix seen, base, written;
        bool haveSeen = false, haveBase = false, haveWritten = false;
    } cam[4];
    int writes = 0;
#if NEW_RULE
    CameraWord word;
    uint64_t tick = 0;
#else
    SameCam same;
    Tri chase = Tri::Unknown;
    V3 drawn;
    uint64_t tick = 0;
#endif
    Config words;

    void Pass(World& w, bool gate) {
        bool seen[4] = {};
        for (int c = 0; c < 4; ++c) {
            Cam& st = cam[c];
            CamMatrix& now = w.slot[c];
            const bool ours = st.haveWritten && SameBits(now, st.written);
            if (!ours && !(st.haveSeen && SameBits(now, st.seen))) {
                seen[c] = true;
                st.seen = st.base = now;
                st.haveSeen = st.haveBase = true;
            }
            if (gate && seen[c] && rv::camwrite::IsLiveCamera(st.base)) {
                now = st.written = st.seen = w.Eye(++writes);
                st.haveWritten = true;
            } else if (!gate && st.haveWritten) {
                if (SameBits(now, st.written)) now = st.seen = st.base;
                st.haveWritten = false;
            }
        }
        const uint64_t t = static_cast<uint64_t>(w.ms + 1000000);
#if NEW_RULE
        Cameras c;
        for (int i = 0; i < 4; ++i) c.slot[i].have = cam[i].haveBase, c.slot[i].seen = seen[i], c.slot[i].game = cam[i].base;
        c.ours = cam[kChaseSlot].haveWritten;
        c.written = cam[kChaseSlot].written;
        c.haveRig = true;
        c.rig = w.rig;
        if (word.Note(c, t, words)) tick = t;
#else
        if (!seen[1]) return;
        tick = t;
        drawn = FromMatrix(cam[1].base).pos;
        chase = same.Look(FromMatrix(cam[1].base), FromMatrix(w.rig), words);
#endif
    }
    void Tell(const World& w, Signs* s) const {
        const uint64_t t = static_cast<uint64_t>(w.ms + 1000000);
#if NEW_RULE
        s->chase = word.chase;
        s->cameraMs = word.SilentMs(t);
        s->drawnMs = tick ? static_cast<uint32_t>(t - tick) : 1u << 30;
        s->away = word.haveDrawn && rv::camwrite::Len(word.drawn.pos - w.ac) >= 100;
#else
        s->chase = chase;
        s->cameraMs = tick ? static_cast<uint32_t>(t - tick) : 1u << 30;
        s->away = rv::camwrite::Len(drawn - w.ac) >= 100;
#endif
    }
};

struct Play {
    World w;
    Mod mod;
    Director d;
    Answer a;
    bool watch = false, todaysGate = false;  // `watch`: the head camera is today's gate's, whatever the director says
    bool missEarly = false;                  // now and then our write comes too late and the game copies its own value on
    int frames = 0, changes = 0;
    std::string story;
    std::function<void(Signs&)> more;

    bool Gate() const { return watch ? todaysGate : a.Uses(Part::Camera); }
    void Look() {
        Signs s;
        s.nowMs = static_cast<uint64_t>(w.ms + 1000000);
        s.player = s.placed = true;
        s.playerId = 7;
        s.garage = s.dead = s.scene = s.movie = Tri::No;  // the load sign is not read
        s.frameMs = 4;
        mod.Tell(w, &s);
        if (more) more(s);
        a = d.Step(s);
        if (a.changed) {
            ++changes;
            story += (story.empty() ? "" : " ") + std::string(StateName(a.state));
        }
    }
    void Frame() {  // 120 a second; the director looks twice in it
        w.Move(1000.0 / 240);
        Look();
        w.Move(1000.0 / 240);
        const bool late = missEarly && ++frames % 90 == 0;
        if (w.runs) {
            w.slot[3] = w.rig;
            if (!late) mod.Pass(w, Gate());
            if (w.scene) {
                w.slot[2] = w.SceneCamera();
                mod.Pass(w, Gate());
            }
        }
        if (w.runs || w.copies) {
            w.slot[1] = w.slot[w.scene ? 2 : 3];
            mod.Pass(w, Gate());
            w.slot[0] = w.slot[1];
            mod.Pass(w, Gate());
        }
        Look();
    }
    void For(double ms) {
        for (const double end = w.ms + ms; w.ms < end;) Frame();
    }
    double UntilPlay(double most) {
        const double from = w.ms;
        while (w.ms - from < most && !(a.state == State::Play && a.Uses(Part::Camera))) Frame();
        return w.ms - from;
    }
};

// ---- Run68 -----------------------------------------------------------------------------------------------------------
// Milliseconds after 15:14:38.000. From the log's `director`, `native: the game draws no scene`, `lock` and `cam:` lines.
void Run68(bool watch) {
    const std::string way = watch ? "watching, today's gate has the head camera: " : "deciding: ";
    Play p;
    p.watch = watch;
    struct Stop { double from, to; bool copies; } const stops[] = {
        {65300, 133389, true},    // 15:15:43.3 to 15:16:51.4
        {154594, 161100, false},  // 15:17:12.6: no camera written at all
        {199222, 225050, false},  // 15:17:57.2
        {387800, 1e9, true},      // 15:21:05.8 to the end: "no scene drawn" for a moment only
    };
    p.more = [&](Signs& s) {
        const double t = p.w.ms;
        s.player = t < 71 || t >= 1331;
        s.playerId = s.player ? 7 : 0;
        s.placed = t < 71 || t >= 1900;
        s.garage = Of(t < 1500);  // mode 7
        s.scene = Of(t >= 1950 && t < 7399);
        s.movie = Of(t >= 2323 && t < 6511);
        for (const Stop& x : stops) {
            if (t >= x.from - 150 && t < x.from + 1350) s.menuPressed = true;
            if (x.from == 65300 && t >= 65565 && t < x.to) s.still = !(t >= 65574 + 250 && t < 65582 + 250);
            if (x.from == 387800 && t >= 387905 && t < 388160) s.still = true;
        }
        s.leaving = t >= 589365;
    };
    p.w.ms = -2000;
    int wrong = 0, inPlay = 0;
    double back = 0, first = -1;
    std::string where;
    while (p.w.ms < 589500) {
        const double t = p.w.ms;
        p.todaysGate = t >= 8641;
        p.w.scene = t >= 2300 && t < 7390;
        p.w.sceneOff = t < 6511 ? 30.49f : t < 7296 ? 0.47f * static_cast<float>(7296 - t) / 785 + 0.03f : 0.03f;
        p.w.sceneTurn = t < 6511 ? 14.8f : 0.1f;
        const Stop* stop = nullptr;
        for (const Stop& x : stops)
            if (t >= x.from && t < x.to) stop = &x;
        p.w.runs = !stop;
        p.w.copies = !stop || stop->copies;
        p.Frame();
        if (t < 7399 || t >= 589300) continue;
        if (first < 0 && p.a.state == State::Play) first = t;
        // What it should be; 250 ms to see a stop, 60 to see it go on.
        const Stop* was = nullptr;
        for (const Stop& x : stops)
            if ((t >= x.from && t < x.from + 250) || (t >= x.to && t < x.to + 60)) was = &x;
        if (was || t < 7600) continue;
        const State want = stop ? State::Menu : State::Play;
        if (want == State::Play) ++inPlay;
        if (p.a.state != want || !p.a.Uses(Part::Camera)) {
            if (!wrong++) where = std::string(StateName(p.a.state)) + " " + std::to_string(static_cast<int>(t - 7399)) + " ms after control";
        }
    }
    back = first - 7399;
    std::printf("      %s%s\n", way.c_str(), p.story.size() > 300 ? (p.story.substr(0, 300) + " ...").c_str() : p.story.c_str());
    Check(first >= 0 && back <= 200, way + "native stereo " + std::to_string(static_cast<int>(back)) + " ms after the intro ends");
    Check(wrong == 0, way + "PLAY or MENU in each of the " + std::to_string(inPlay) + " frames of play and in the four pauses" + (wrong ? "; first wrong: " + where + ", " + std::to_string(wrong) + " frames" : ""));
    Check(p.story == "BRIEFING LOADING BRIEFING LOADING SCENE MOVIE SCENE PLAY MENU PLAY MENU PLAY MENU PLAY MENU LEAVING", way + "one line in the log for each thing that happened");
}

// ---- The same world, other scenes --------------------------------------------------------------------------------------

void Scenes() {
    struct { const char* what; float off, turn; bool rests; } const kinds[] = {
        {"far from the chase camera", 30, 15, false}, {"beside the chase camera, turned", 3, 40, false}, {"while nothing moves", 12, 20, true}};
    for (const auto& k : kinds) {
        for (bool miss : {false, true}) {
            Play p;
            p.missEarly = miss;
            bool word = false;
            p.more = [&](Signs& s) { s.scene = Of(word); };
            p.w.rests = k.rests;
            p.UntilPlay(3000);
            p.For(20000);
            const int before = p.changes;
            const bool stays = p.a.state == State::Play && before == 1;
            p.w.sceneOff = k.off, p.w.sceneTurn = k.turn;
            p.w.scene = word = true;
            const double from = p.w.ms;
            while (p.a.Uses(Part::Camera) && p.w.ms - from < 3000) p.Frame();
            const double gone = p.w.ms - from;
            p.For(8000);
            const bool out = p.a.state == State::Scene && p.changes == before + 1;
            p.w.scene = word = false;
            const double took = p.UntilPlay(5000);
            p.For(20000);
            std::printf("      a scene %s%s: gone after %.0f ms, back after %.0f ms\n", k.what, miss ? ", our write late now and then" : "", gone, took);
            Check(stays && out && gone <= 150 && took <= 200 && p.a.state == State::Play && p.changes == before + 2, std::string("a scene ") + k.what + ": out once, back once, at once");
        }
    }
}

void OurOwnPicture() {
    Play p;
    p.more = [&](Signs& s) { s.scene = Tri::Unknown, s.movie = Tri::Unknown; };  // the chase camera alone must do
    p.UntilPlay(3000);
    p.missEarly = true;
    p.For(120000);
    Check(p.changes == 1 && p.a.state == State::Play, "two minutes in the AC with ours in every slot and no other sign: never thrown out");
    p.w.scene = true;
    p.For(500);
    Check(p.a.state == State::Scene, "... and a scene is still seen, by the slot it comes from");
}

void Movie() {
    // A movie in the mission: the world stands still under it, the camera last seen is the chase camera's.
    for (bool copies : {false, true}) {
        Play p;
        bool word = false;
        p.more = [&](Signs& s) { s.movie = Of(word); };
        p.UntilPlay(3000);
        p.For(5000);
        p.w.runs = false;
        p.w.copies = copies;
        word = true;
        const double from = p.w.ms;
        while (p.a.Uses(Part::Stereo) && !p.a.Is(Part::Stereo, Use::Held) && p.w.ms - from < 3000) p.Frame();
        const double gone = p.w.ms - from;
        p.For(90000);
        const bool held = p.a.state == State::Movie && p.changes <= 3;
        const int before = p.changes;
        p.w.runs = p.w.copies = true;
        word = false;
        const double took = p.UntilPlay(3000);
        p.For(5000);
        // 150 ms until the stop is seen, 60 ms more before it counts, a frame.
        Check(gone <= 250 && held && took <= 200 && p.changes == before + 1, std::string("a movie over a world that stands still") + (copies ? ", its cameras still copied on" : "") +
              ": gone after " + std::to_string(static_cast<int>(gone)) + " ms, a minute and a half of it, back after " + std::to_string(static_cast<int>(took)) + " ms");
    }
}

void AnotherCamera() {
    // The game says there is no scene, and something else is drawn: a wrong SCENE in play is worse than none.
    Play p;
    p.UntilPlay(3000);
    p.For(2000);
    p.w.scene = true;
    p.For(30000);
    Check(p.a.state == State::Play && p.changes == 1, "another camera for 30 s and the game says no scene: still in the AC");
    p.w.scene = false;
    p.For(2000);
    Check(p.a.state == State::Play && p.changes == 1, "... and after it");
}

void Stops() {
    // A page of the game's own over the picture, for minutes, without Menu; the AC at rest before and after.
    Play p;
    p.w.rests = true;
    p.UntilPlay(3000);
    p.For(5000);
    p.w.runs = p.w.copies = false;
    p.For(400);
    const bool held = p.a.state == State::Menu && p.a.Is(Part::Stereo, Use::Held);
    p.For(120000);
    Check(held && p.a.state == State::Menu && p.changes == 2, "the game stands still and nobody pressed Menu: held, however long, no to and fro");
    p.w.runs = p.w.copies = true;
    p.For(100);
    Check(p.a.state == State::Play && p.changes == 3, "... and on again at once, nothing moving");
    // A scene ends into such a page.
    p.w.scene = true;
    bool word = true;
    p.more = [&](Signs& s) { s.scene = Of(word); };
    p.For(3000);
    p.w.scene = word = false;
    p.For(20);
    p.w.runs = p.w.copies = false;
    const int before = p.changes;
    p.For(60000);
    // No camera of ours is in the game's yet, so that it stands still cannot be seen: PLAY, and that is all right.
    Check(p.a.state != State::Scene && p.changes <= before + 2, "a scene that ends in a page: once into the AC, no to and fro");
    p.w.runs = p.w.copies = true;
    p.For(2000);
    Check(p.a.state == State::Play, "... and play after it");
}

}  // namespace

int main() {
    Run68(true);
    Run68(false);
    Scenes();
    OurOwnPicture();
    Movie();
    AnotherCamera();
    Stops();
    std::printf("director_replay_selftest: %d failure(s)%s\n", g_failures, NEW_RULE ? "" : " (the old rule: slot 1 against the chase camera)");
    return g_failures == 0 ? 0 : 1;
}
