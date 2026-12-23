// The director (src/director/Director.h, docs/DIRECTOR.md). Run:
//   build\bin\director_selftest.exe
// First of all the way back: after every state, in every order, native stereo is there again by itself, soon, and
// without the AC having moved.
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "bridge/LifeObjects.h"
#include "bridge/SceneObjects.h"
#include "bridge_fake.h"
#include "director/Director.h"
#include "director/DirectorConfig.h"
#include "ui/IconContext.h"

using namespace rv::director;

namespace {
int g_failures = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}
void Quiet(bool ok, const std::string& what) {  // only when it fails: the loops
    if (!ok && ++g_failures < 40) std::printf("FAIL: %s\n", what.c_str());
}

// What the game really does. Each is what the signs look like when all of them can be read.
enum class True { Play, SceneNear, SceneFar, Pause, PopUp, Film, Load, LoadHere, Garage, GarageScreen, Dead, kCount };
constexpr int kTrue = static_cast<int>(True::kCount);
const char* Name(True t) {
    static const char* n[] = {"play", "a scene near the AC", "a scene far away", "a pause", "a pop-up", "a movie", "a load",
                              "an area change", "the garage", "a garage screen", "death"};
    return n[static_cast<int>(t)];
}

struct Can {  // which signs can be read at all
    bool chase = true, dead = true, scene = true, movie = true, load = true, mode = true;
};
// A stop is held, unless the game says what it is.
bool KeepsCamera(True t, const Can& can) {
    return t == True::Play || t == True::Pause || t == True::PopUp || (t == True::Film && !can.movie) || (t == True::LoadHere && !can.load);
}

Signs Look(True t, const Can& can, uint64_t inMs) {
    Signs s;
    s.player = true;
    s.playerId = 7;
    s.placed = true;
    s.frameMs = 8;
    s.cameraMs = 4;
    s.garage = Tri::No;
    s.chase = Tri::Yes;
    s.dead = s.scene = s.movie = s.load = Tri::No;
    const auto quiet = [&] {
        s.cameraMs = s.drawnMs = static_cast<uint32_t>(inMs);
        s.still = inMs > 30;
    };
    switch (t) {
        case True::Play: break;
        case True::SceneNear: s.chase = Tri::No; s.scene = Tri::Yes; break;
        case True::SceneFar: s.chase = Tri::No; s.scene = Tri::Yes; s.away = true; break;
        case True::Pause: quiet(); s.menuPressed = inMs < 1500; break;
        case True::PopUp: quiet(); break;
        case True::Film: quiet(); s.movie = Tri::Yes; break;
        case True::Load: s.player = false; s.playerId = 0; s.placed = false; quiet(); s.load = Tri::Yes; break;
        case True::LoadHere: quiet(); s.load = Tri::Yes; break;
        case True::Garage: s.garage = Tri::Yes; s.placed = false; break;
        case True::GarageScreen: s.garage = can.mode ? Tri::Yes : Tri::No; s.placed = false; break;
        case True::Dead: s.dead = Tri::Yes; break;
        case True::kCount: break;
    }
    if (!can.chase) s.chase = Tri::Unknown;
    if (!can.dead) s.dead = Tri::Unknown;
    if (!can.scene) s.scene = Tri::Unknown;
    if (!can.movie) s.movie = Tri::Unknown;
    if (!can.load) s.load = Tri::Unknown;
    return s;
}

struct Run {
    Director d;
    uint64_t now = 100000;
    Answer a;
    Can can;
    int changes = 0, back = 0, gone = 0;

    void One(Signs s, uint32_t step = 5) {
        now += step;
        s.nowMs = now;
        // Without ours in the game's cameras a stop cannot be seen (CameraWord.h), and nobody counts the draws.
        if (!a.Uses(Part::Camera)) s.cameraMs = 0, s.still = false;
        a = d.Step(s);
        changes += a.changed;
        back += a.handedBack;
        gone += a.letGo;
    }
    void For(True t, uint64_t ms, uint32_t step = 5) {
        for (uint64_t at = 0; at < ms; at += step) One(Look(t, can, at + step), step);
    }
    // How long until the camera is at the AC's eyes and the state is Play (or `most`).
    uint64_t UntilPlay(uint64_t most) {
        for (uint64_t at = 0; at < most; at += 5) {
            One(Look(True::Play, can, at + 5));
            if (a.state == State::Play && a.Uses(Part::Camera) && a.Is(Part::Stereo, Use::On)) return at + 5;
        }
        return most;
    }
    void Begin() {  // the garage, the load, the AC in its place
        For(True::Garage, 500);
        For(True::Load, 500);
        UntilPlay(5000);
        For(True::Play, 1000);
    }
};

void TheTable() {
    bool order = true, oneGate = true, panel = true;
    for (int s = 0; s < kStates; ++s) {
        order = order && kTable[s].state == static_cast<State>(s);
        const State st = static_cast<State>(s);
        // What asks camwrite::AcEyesOn() asks one question: these columns are one.
        for (Part p : {Part::Aim, Part::Reload, Part::Sword, Part::Turning}) oneGate = oneGate && InTable(st, p) == InTable(st, Part::Arms);
        panel = panel && InTable(st, Part::HudPanel) == InTable(st, Part::Stereo) && InTable(st, Part::Camera) == InTable(st, Part::Stereo);
        // The arms never work without the camera.
        oneGate = oneGate && !(InTable(st, Part::Arms) != Use::Off && InTable(st, Part::Camera) == Use::Off);
    }
    Check(order, "the table's rows stand in the states' order");
    Check(oneGate, "arms, aim, reloads, sword and turning are one column, and never without the camera");
    Check(panel, "the camera, the pair and the HUD's panel go together");
    for (State s : {State::Loading, State::Briefing, State::Scene, State::Movie, State::Leaving})
        Check(InTable(s, Part::Camera) == Use::Off && InTable(s, Part::Arms) == Use::Off, std::string(StateName(s)) + ": the game's own view, nothing of ours written");
}

// Play, `a`, `b`, play again: with everything read, with one sign missing each time, and with only the chase camera's.
void TheWayBack() {
    std::vector<std::pair<const char*, Can>> cans;
    cans.push_back({"every sign", {}});
    Can c;
    c.scene = false; cans.push_back({"no scene sign", c}); c = {};
    c.movie = false; cans.push_back({"no movie sign", c}); c = {};
    c.load = false; cans.push_back({"no load sign", c}); c = {};
    c.dead = false; cans.push_back({"no health", c}); c = {};
    c.scene = c.movie = c.load = c.dead = c.mode = false;
    cans.push_back({"the chase camera's word only", c});
    for (auto& [text, can] : cans) {
        uint64_t worst = 0;
        std::string at;
        int runs = 0, before = g_failures;
        for (int i = 1; i < kTrue; ++i)
            for (int j = 1; j < kTrue; ++j)
                for (uint64_t ms : {40u, 700u, 6000u}) {
                    Run r;
                    r.can = can;
                    r.Begin();
                    const True a = static_cast<True>(i), b = static_cast<True>(j);
                    r.For(a, 700);
                    r.For(b, ms);
                    const uint64_t took = r.UntilPlay(4000);
                    ++runs;
                    if (took > worst) worst = took, at = std::string(Name(a)) + ", then " + Name(b);
                    r.For(True::Play, 2000);
                    Quiet(r.a.state == State::Play, std::string(text) + ": play stays after " + Name(a) + ", " + Name(b));
                    Quiet(r.back == r.gone + 1, std::string(text) + ": the camera was given back once for each time it was let go");
                }
        std::printf("      %s: %d ways back, the slowest %llu ms (%s)\n", text, runs, static_cast<unsigned long long>(worst), at.c_str());
        Check(worst <= 200 && g_failures == before, std::string("back to native stereo by itself within 200 ms, without moving: ") + text);
    }
}

// Into each state: ours lets go soon, and nothing of ours works while it lasts.
void LettingGo() {
    for (int i = 1; i < kTrue; ++i) {
        const True t = static_cast<True>(i);
        Run r;
        r.Begin();
        uint64_t took = 0;
        for (; took < 3000 && r.a.Uses(Part::Arms) && !r.a.Is(Part::Arms, Use::Held); took += 5) r.One(Look(t, r.can, took + 5));
        const uint64_t arms = took;
        for (; took < 6000 && r.a.Uses(Part::Camera) && !r.a.Is(Part::Camera, Use::Held); took += 5) r.One(Look(t, r.can, took + 5));
        const uint64_t camera = took;
        r.For(t, 4000);
        std::printf("      %s: arms let go or held after %llu ms, the camera after %llu ms; then %s\n", Name(t), static_cast<unsigned long long>(arms),
                    static_cast<unsigned long long>(camera), StateName(r.a.state));
        const uint64_t most = t == True::Dead ? 1600 : t == True::Pause || t == True::PopUp || t == True::Film || t == True::LoadHere ? 250 : 80;
        Check(arms <= (most > 250 ? 80 : most) && camera <= most, std::string(Name(t)) + ": let go in time");
        if (!KeepsCamera(t, r.can)) Check(!r.a.Uses(Part::Camera) && !r.a.Uses(Part::Arms) && !r.a.Uses(Part::Stereo), std::string(Name(t)) + ": the theater screen, nothing of ours");
        else Check(r.a.state == State::Menu && r.a.Is(Part::Arms, Use::Held), std::string(Name(t)) + ": everything stays as it is");
    }
}

void OddLooks() {
    struct Odd { const char* what; void (*make)(Signs&); };
    const Odd odd[] = {
        {"the chase camera", [](Signs& s) { s.chase = Tri::No; }},
        {"the garage's lens", [](Signs& s) { s.garage = Tri::Yes; }},
        {"a camera far away", [](Signs& s) { s.away = true; }},
        {"a place at the origin", [](Signs& s) { s.placed = false; }},
        {"no camera written, no scene", [](Signs& s) { s.still = true; s.cameraMs = 350; }},
    };
    for (const Odd& o : odd) {
        Run r;
        r.Begin();
        const int gone = r.gone;
        for (int i = 0; i < 200; ++i) {
            for (int k = 0; k < 8; ++k) {  // 40 ms of it, again and again
                Signs s = Look(True::Play, r.can, 5);
                o.make(s);
                r.One(s);
            }
            r.For(True::Play, 60);
        }
        Check(r.gone == gone && r.a.state == State::Play, std::string("40 ms of it never throws the player out: ") + o.what);
    }
    // Our own thread late: a gap proves nothing, and nor does the one odd look after it.
    Run r;
    r.Begin();
    const int gone = r.gone;
    for (int i = 0; i < 50; ++i) {
        r.now += 3000;
        Signs s = Look(True::Play, r.can, 5);
        s.chase = Tri::No;
        r.One(s);
        r.For(True::Play, 100);
    }
    Check(r.gone == gone, "our thread three seconds late, then one odd look: still in play");
    // The game hangs for four seconds (a shader, the disk): no frame, no camera.
    for (int i = 0; i < 800; ++i) {
        Signs s = Look(True::Play, r.can, 5);
        s.frameMs = s.cameraMs = static_cast<uint32_t>(i * 5);
        r.One(s);
    }
    Check(r.gone == gone && r.a.state == State::Play, "the game hangs in play: nothing is known, nothing changes");
    r.For(True::Play, 100);
    for (int i = 0; i < 800; ++i) {
        Signs s = Look(True::Play, r.can, 5);
        s.chase = Tri::No;  // the last camera it wrote was an odd one
        s.frameMs = s.cameraMs = static_cast<uint32_t>(101 + i * 5);
        r.One(s);
    }
    Check(r.gone == gone && r.a.state == State::Play, "... nor when the last thing seen before it was odd");
}

void WrongSigns() {
    for (int which = 0; which < 3; ++which) {  // a scene, movie or load sign that says yes for ever
        Run r;
        r.Begin();
        uint64_t out = 0;
        for (int i = 0; i < 4000; ++i) {
            Signs s = Look(True::Play, r.can, 5);
            (which == 0 ? s.scene : which == 1 ? s.movie : s.load) = Tri::Yes;
            r.One(s);
            if (!r.a.Uses(Part::Camera)) out += 5;
        }
        const std::string name = which == 0 ? "scene" : which == 1 ? "movie" : "load";
        Check(out == 0 && r.a.state == State::Play, "the chase camera drawn in play: the game's word for a " + name + " alone does not throw the player out");
        // The same word, and one odd look at the camera.
        {
            Signs s = Look(True::Play, r.can, 5);
            (which == 0 ? s.scene : which == 1 ? s.movie : s.load) = Tri::Yes;
            s.chase = Tri::No;
            r.One(s);
            Check(r.a.Uses(Part::Camera), "... nor with one odd look at the camera: " + name);
        }
        // The camera goes with it.
        uint64_t gone = 0;
        while (r.a.Uses(Part::Camera) && gone < 1000) {
            Signs s = Look(True::SceneNear, r.can, 5);
            s.scene = s.movie = s.load = Tri::No;
            (which == 0 ? s.scene : which == 1 ? s.movie : s.load) = Tri::Yes;
            r.One(s);
            gone += 5;
        }
        Check(gone <= 100 && r.a.state == (which == 0 ? State::Scene : which == 1 ? State::Movie : State::Loading), "... and when the camera goes too, it is over at once: " + name);
        // It says yes since a real scene and never takes it back.
        r.For(True::SceneNear, 2000);
        out = 0;
        for (int i = 0; i < 4000; ++i) {
            Signs s = Look(True::Play, r.can, 5);
            (which == 0 ? s.scene : which == 1 ? s.movie : s.load) = Tri::Yes;
            r.One(s);
            if (!r.a.Uses(Part::Camera)) out += 5;
        }
        Check(out > 1900 && out <= 2300 && r.a.state == State::Play, "... stuck at yes after a scene it costs two seconds, not the mission: " + name);
        out = 0;
        for (int i = 0; i < 12000; ++i) {  // and one that comes and goes for a minute
            Signs s = Look(True::Play, r.can, 5);
            (which == 0 ? s.scene : which == 1 ? s.movie : s.load) = i % 800 < 400 ? Tri::Yes : Tri::No;
            r.One(s);
            if (!r.a.Uses(Part::Camera)) out += 5;
        }
        Check(out == 0, "... and one that comes and goes in play costs nothing");
    }
    {  // the chase camera's word flaps: 300 ms no, 700 ms yes. While the game says there is no scene, that is nothing
        Run r;
        r.Begin();
        const int gone = r.gone;
        for (int k = 0; k < 60; ++k) {
            r.For(True::Play, 700);
            for (int i = 0; i < 60; ++i) {
                Signs s = Look(True::Play, r.can, 5);
                s.chase = Tri::No;
                r.One(s);
            }
        }
        Check(r.gone == gone && r.a.state == State::Play, "the chase camera's word flaps and the game says no scene: never let go");
    }
    {  // three real scenes that end in a long glide back to the chase camera, the word still yes: no strike against it
        Run r;
        r.Begin();
        bool good = true;
        for (int k = 0; k < 6; ++k) {
            r.For(True::SceneNear, 3000);
            for (int i = 0; i < 800; ++i) {
                Signs s = Look(True::Play, r.can, 5);
                s.scene = Tri::Yes;
                r.One(s);
            }
            good = good && r.a.state == State::Play;
            r.For(True::Play, 3000);
            Signs s = Look(True::SceneNear, r.can, 5);
            for (int i = 0; i < 20; ++i) r.One(s);
            good = good && r.a.state == State::Scene && std::string(r.a.why) == "the game says it plays a scene";
            r.UntilPlay(1000);
        }
        Check(good, "six scenes whose word stays on two seconds too long: overruled each time, and believed again the next");
    }
    {  // the same without the game's word: 300 ms no, 700 ms yes
        Run r;
        r.can.scene = false;
        r.Begin();
        int late = 0;
        for (int k = 0; k < 60; ++k) {
            r.For(True::Play, 700);
            for (int i = 0; i < 60; ++i) {
                Signs s = Look(True::Play, r.can, 5);
                s.chase = Tri::No;
                r.One(s);
                if (k >= 4 && !r.a.Uses(Part::Camera)) ++late;
            }
        }
        std::printf("      flapping for a minute: let go %d times\n", r.gone);
        Check(r.gone <= 3 && late == 0 && !r.d.ChaseTrusted(), "the view goes to and fro three times at most, then stays");
        // Another sortie, another chance.
        r.For(True::Load, 1000);
        r.UntilPlay(4000);
        r.For(True::Play, 100);
        Signs s = Look(True::Play, r.can, 5);
        s.playerId = 8;
        r.One(s);
        Check(r.d.ChaseTrusted(), "the next sortie gives it its vote back");
    }
    {  // never right yet: the old rule, by moving
        Run r;
        r.can.chase = false;
        r.For(True::Garage, 500);
        r.For(True::Load, 500);
        r.For(True::Play, 5000);
        Check(!r.a.Uses(Part::Camera), "no word from the chase camera and the AC never moved: the game's view");
        uint64_t took = 0;
        for (; took < 20000 && !r.a.Uses(Part::Camera); took += 5) {
            Signs s = Look(True::Play, r.can, 5);
            s.moved = true;
            r.One(s);
        }
        Check(took >= 1000 && took <= 1010, "... it moved 3 m: a second later the head's");
        Run w;
        w.For(True::Garage, 500);
        w.For(True::Load, 500);
        for (took = 0; took < 20000 && !w.a.Uses(Part::Camera); took += 5) {
            Signs s = Look(True::Play, w.can, 5);
            s.chase = Tri::No;
            s.moved = true;
            s.scene = Tri::Unknown;
            w.One(s);
        }
        Check(took >= 8000 && took <= 8010, "its word is no from the first moment on, and it was never right: eight seconds");
        Run g;
        g.For(True::Garage, 500);
        g.For(True::Load, 500);
        for (took = 0; took < 20000 && !g.a.Uses(Part::Camera); took += 5) {
            Signs s = Look(True::Play, g.can, 5);
            s.chase = Tri::No;
            s.moved = took > 2000;
            g.One(s);
        }
        Check(took >= 3000 && took <= 3050, "... and the game says there is no scene: a second after the AC moved");
        g.For(True::SceneNear, 3000);
        for (took = 0; took < 20000 && !g.a.Uses(Part::Camera); took += 5) {
            Signs s = Look(True::Play, g.can, 5);
            s.chase = Tri::No;
            g.One(s);
        }
        Check(took >= 1000 && took <= 1050, "... after a scene that it says is over: a second, the AC at rest");
    }
}

void DeathAndRetry() {
    Run r;
    r.Begin();
    r.For(True::Dead, 10);
    Check(r.a.state == State::Dead && !r.a.Uses(Part::Arms) && !r.a.Uses(Part::Sword) && !r.a.Uses(Part::Aim), "down: arms, aim and sword let go at once");
    Check(r.a.Uses(Part::Camera) && r.a.Is(Part::Stereo, Use::On), "... the head stays on the wreck");
    r.For(True::Dead, 1600);
    Check(!r.a.Uses(Part::Camera) && !r.a.Uses(Part::Stereo), "... for a second and a half, then the theater screen");
    r.For(True::Dead, 20000);
    Check(r.a.state == State::Dead && !r.a.Uses(Part::Camera), "... and stays there");
    Check(r.UntilPlay(4000) <= 200, "the retry: back in the AC by itself");
    Run s;
    s.Begin();
    s.For(True::SceneNear, 1000);
    const int back = s.back;
    s.For(True::Dead, 3000);
    Check(s.back == back, "an AC that dies in a scene: the view does not jump to the wreck");
    Run g;
    g.Begin();
    g.For(True::Dead, 300);
    Signs cut = Look(True::Dead, g.can, 5);
    cut.chase = Tri::No;
    for (int i = 0; i < 20; ++i) g.One(cut);
    Check(!g.a.Uses(Part::Camera), "the game turns its camera round the wreck: let go at once");
}

void Pauses() {
    Run r;
    r.Begin();
    const int gone = r.gone;
    for (int i = 0; i < 5; ++i) {
        r.For(True::Pause, 60000, 20);
        Check(r.a.state == State::Menu && r.a.Is(Part::Holsters, Use::Held), "a minute's pause: held");
        Check(r.UntilPlay(1000) <= 10, "... and on again at once");
        r.For(True::Play, 500);
    }
    Check(r.gone == gone, "a pause never lets the camera go: nothing is recentred after it");
    r.For(True::PopUp, 60000);
    Check(r.a.state == State::Menu && r.gone == gone, "a pop-up of the game's, nobody pressed Menu: like a pause, however long");
    Check(r.UntilPlay(1000) <= 10, "... and on again at once");
    r.For(True::Play, 1000);
    r.For(True::Pause, 3000);
    r.For(True::Film, 500);
    Check(r.a.state == State::Movie && !r.a.Uses(Part::Stereo), "a pause that turns into a movie: the theater screen");
    // Menu pressed to skip a film does not make a pause of it.
    r.For(True::Play, 2000);
    r.For(True::Film, 3000);
    Signs s = Look(True::Film, r.can, 3000);
    s.menuPressed = true;
    for (int i = 0; i < 300; ++i) r.One(s);
    Check(r.a.state == State::Movie, "Menu pressed in a movie: still a movie");
}

// Everything at once: any order, any length, signs missing, late by up to 400 ms each way, and one look in 50 wrong.
void AnyOrder() {
    std::mt19937 rng(20261222);
    const auto pick = [&](int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); };
    uint64_t worst = 0, worstOut = 0;
    int plays = 0, before = g_failures;
    for (int run = 0; run < 3000; ++run) {
        Run r;
        r.can.scene = pick(2);
        r.can.movie = pick(2);
        r.can.load = pick(2);
        r.can.dead = pick(4) != 0;
        r.can.mode = pick(2);
        r.Begin();
        const uint64_t late = static_cast<uint64_t>(pick(5)) * 100;
        True was = True::Play;
        for (int part = 0; part < 8; ++part) {
            const True t = part % 2 ? True::Play : static_cast<True>(1 + pick(kTrue - 1));
            const uint64_t ms = t == True::Play ? 2500 : static_cast<uint64_t>(5 + pick(3000));
            uint64_t took = ms, strange = 0;
            for (uint64_t at = 0; at < ms; at += 5) {
                Signs s = Look(t, r.can, at + 5);
                if (at < late) {  // the game's own words come late
                    const Signs o = Look(was, r.can, 1000);
                    if (r.can.scene) s.scene = o.scene;
                    if (r.can.movie) s.movie = o.movie;
                    if (r.can.load) s.load = o.load;
                }
                if (pick(50) == 0) s.chase = s.chase == Tri::Yes ? Tri::No : Tri::Yes;
                r.One(s);
                if (t == True::Play) {
                    if (took == ms && r.a.state == State::Play) took = at + 5;
                    if (took != ms && r.a.state != State::Play) strange += 5;
                } else if (!KeepsCamera(t, r.can) && (t != True::Dead || r.can.dead) && r.a.Uses(Part::Arms) && !r.a.Is(Part::Arms, Use::Held)) {
                    strange += 5;
                }
            }
            if (t == True::Play) {
                ++plays;
                if (took > worst) worst = took;
                Quiet(took <= late + 400, std::string("late ") + std::to_string(took) + " ms back after " + Name(was));
                Quiet(strange == 0, std::string("thrown out of play after ") + Name(was));
            } else {
                if (strange > worstOut) worstOut = strange;
                Quiet(strange <= 600, std::string("ours for ") + std::to_string(strange) + " ms in " + Name(t));
            }
            was = t;
        }
    }
    std::printf("      %d times back to play: the slowest %llu ms; ours at work in another state for %llu ms at most\n", plays,
                static_cast<unsigned long long>(worst), static_cast<unsigned long long>(worstOut));
    Check(g_failures == before, "any order, any length, signs missing, late and odd: always back, never thrown out, never left in");
}

void Starts() {
    Run r;
    Check(!r.a.Uses(Part::Camera), "before the first look: the game's view");
    r.For(True::Garage, 3000);
    Check(r.a.state == State::Briefing, "the garage");
    r.For(True::Load, 3000);
    Signs s = Look(True::Play, r.can, 5);
    s.placed = false;  // the load: the AC at 0, 0, 0 and the chase camera already behind it [live, run35 07:52:19]
    for (int i = 0; i < 600; ++i) r.One(s);
    Check(!r.a.Uses(Part::Camera), "a sortie being loaded, the AC not in its place: the game's view");
    s = Look(True::Play, r.can, 5);
    s.away = true;  // the AC in its place, the camera not there yet [live, runs 61, 64, 65]
    for (int i = 0; i < 60; ++i) r.One(s);
    Check(!r.a.Uses(Part::Camera), "... the camera not with it yet: still");
    r.For(True::SceneNear, 20000);
    Check(r.a.state == State::Scene && r.back == 0, "the first mission's start scene, the camera beside the AC: the theater screen");
    Check(r.UntilPlay(2000) <= 200, "... and then the AC's head, without a step");
    s = Look(True::Play, r.can, 5);
    s.leaving = true;
    r.One(s);
    Check(r.a.state == State::Leaving && !r.a.Uses(Part::Camera) && r.a.letGo, "the game closes: everything let go in that step");
}

void TheChaseCamera() {
    using rv::camwrite::CamPose;
    const Config words;
    SameCam same;
    CamPose chase;
    chase.pos = {100, 20, 50};
    Check(same.Look(chase, chase, words) == Tri::Yes, "the camera the game wrote is its chase camera's");
    CamPose shaken = rv::camwrite::YawWorld(chase, 3 / 57.29578f);
    shaken.pos.y += 0.5f;
    Check(same.Look(shaken, chase, words) == Tri::Yes, "... shaken by half a metre and 3 degrees: still");
    CamPose other = chase;
    other.pos.x += 4;
    Check(same.Look(other, chase, words) == Tri::No, "4 m beside it, and it stands still: another camera");
    Check(same.Look(rv::camwrite::YawWorld(chase, 20 / 57.29578f), chase, words) == Tri::No, "at its place, turned by 20 degrees: another");
    // A quick boost: 5 m a frame, the drawn camera a frame behind.
    bool all = true;
    for (int i = 0; i < 20; ++i) {
        CamPose next = chase;
        next.pos.z += 5;
        same.Look(next, next, words);
        const CamPose behind = next;
        next.pos.z += 5;
        all = all && same.Look(behind, next, words) == Tri::Yes;
        chase = next;
    }
    Check(all, "at 5 m a frame, one frame behind: the same");
    CamPose cut = chase;
    cut.pos.x += 500;
    Check(same.Look(chase, cut, words) == Tri::No, "the chase camera cuts away by 500 m: that is no excuse for one it left");
}

void Alive() {
    using namespace rv::bridge;
    bridgetest::FakeSpace space;
    Memory m(&space, bridgetest::Ac6Layout());
    const uint64_t chr = 0x20000000, modules = 0x20010000, data = 0x20020000;
    space.Add(chr, 0x1000, true, true, false);
    space.Add(modules, 0x1000, true, true, false);
    space.Add(data, 0x1000, true, true, false);
    space.Put<uint64_t>(chr + layout::kChrModules, modules);
    space.Put<uint64_t>(modules + layout::kModuleData, data);
    const auto ap = [&](int32_t now, int32_t most) {
        space.Put(data + layout::kDataAp, now);
        space.Put(data + layout::kDataApMax, most);
    };
    ap(9000, 10480);
    Check(!ReadLife(m, chr).ok, "a data module that does not point back at the AC: not believed");
    space.Put<uint64_t>(data + layout::kModuleChr, chr);
    Life l = ReadLife(m, chr);
    Check(l.ok && l.ap == 9000 && l.most == 10480 && !l.Down(), "the AC's AP");
    LifeWatch w;
    ap(0, 10480);
    Check(w.Look(chr, ReadLife(m, chr)) == -1 && w.Look(chr, ReadLife(m, chr)) == -1, "no AP while a sortie loads: not known, not dead");
    ap(10480, 10480);
    Check(w.Look(chr, ReadLife(m, chr)) == 0, "alive");
    ap(0, 10480);
    Check(w.Look(chr, ReadLife(m, chr)) == 0 && w.Look(chr, ReadLife(m, chr)) == 1, "no AP at two looks: down");
    ap(10480, 10480);
    Check(w.Look(chr, ReadLife(m, chr)) == 0, "the retry: alive again");
    space.Put<uint8_t>(chr + layout::kChrDying, 1);
    w.Look(chr, ReadLife(m, chr));
    Check(w.Look(chr, ReadLife(m, chr)) == 1, "AP left, but the game has it die: down");
    Check(w.Look(chr + 8, Life{}) == -1, "another AC that is not read: not known");
    ap(5, 0);
    Check(!ReadLife(m, chr).ok, "no most: not an AC's data");
}

void TheGamesWord() {
    using namespace rv::bridge;
    bridgetest::FakeSpace space;
    const ImageLayout image = bridgetest::Ac6Layout();
    Memory m(&space, image);
    AddressTable t;
    const uint64_t B = image.base, remo = 0x30000000, man = 0x30010000, movies = 0x30020000, main = 0x30030000;
    const auto put = [&](Addr a, uint32_t rva) { t.at[static_cast<int>(a)].state = AddrState::Ok, t.at[static_cast<int>(a)].rva = rva; };
    put(Addr::CSRemo, rva1900::kCSRemo);
    put(Addr::CSRemoVtable, rva1900::kCSRemoVtable);
    put(Addr::CSRemoManVtable, rva1900::kCSRemoManVtable);
    put(Addr::CSMovie, rva1900::kCSMovie);
    put(Addr::CSMovieVtable, rva1900::kCSMovieVtable);
    put(Addr::CSMovieInsVtable, rva1900::kCSMovieInsVtable);
    t.base = B;
    space.Add(B + (rva1900::kCSRemo & ~0xFFFu), 0x1000, true, true, false);
    space.Add(B + (rva1900::kCSMovie & ~0xFFFu), 0x1000, true, true, false);
    for (uint64_t at : {remo, man, movies, main}) space.Add(at, 0x1000, true, true, false);
    SceneWord w = ReadScenes(m, t);
    Check(w.scene == -1 && w.movie == -1, "the managers are not there yet: no word");
    space.Put<uint64_t>(B + rva1900::kCSRemo, remo);
    space.Put<uint64_t>(remo, B + rva1900::kCSRemoVtable);
    space.Put<uint64_t>(remo + 8, man);
    space.Put<uint32_t>(man + 0x150, 1);
    Check(ReadScenes(m, t).scene == -1, "the scene manager holds something else: no word");
    space.Put<uint64_t>(man, B + rva1900::kCSRemoManVtable);
    Check(ReadScenes(m, t).scene == 1, "a scene plays");
    space.Put<uint32_t>(man + 0x150, 0x80002);
    w = ReadScenes(m, t);
    Check(w.scene == 0 && w.flags == 0x80002, "its other bits are not that one");
    space.Put<uint64_t>(B + rva1900::kCSMovie, movies);
    space.Put<uint64_t>(movies, B + rva1900::kCSMovieVtable);
    Check(ReadScenes(m, t).movie == 0, "no full-screen movie: no");
    space.Put<uint64_t>(movies + 0xF0, main);
    space.Put<uint64_t>(main, B + rva1900::kCSMovieInsVtable);
    space.Put<uint8_t>(main + 0x168, 1);
    Check(ReadScenes(m, t).movie == 1, "a movie plays");
    // The button pictures' question (ui/IconContext.h): a message with a clip, over play.
    const uint64_t world = 0x30040000, player = 0x30060000;
    put(Addr::WorldChrMan, rva1900::kWorldChrMan);
    put(Addr::WorldChrManVtable, rva1900::kWorldChrManVtable);
    put(Addr::PlayerInsVtable, rva1900::kPlayerInsVtable);
    space.Add(B + (rva1900::kWorldChrMan & ~0xFFFu), 0x1000, true, true, false);
    space.Add(world, 0x10000, true, true, false);
    space.Add(player, 0x1000, true, true, false);
    Check(!rv::icons::MessageOverPlay(m, t), "a movie without the player's AC: the ones before the title, no message");
    space.Put<uint64_t>(B + rva1900::kWorldChrMan, world);
    space.Put<uint64_t>(world, B + rva1900::kWorldChrManVtable);
    space.Put<uint64_t>(world + layout::kWorldChrManPlayer, player);
    space.Put<uint64_t>(player, B + rva1900::kPlayerInsVtable);
    Check(rv::icons::MessageOverPlay(m, t), "with the AC and no scene: a training's message");
    space.Put<uint32_t>(man + 0x150, 0x377);
    Check(!rv::icons::MessageOverPlay(m, t), "with a scene: a mission's movie, no message");
    space.Put<uint32_t>(man + 0x150, 0);
    space.Put<uint8_t>(main + 0x168, 0);
    Check(!rv::icons::MessageOverPlay(m, t), "no movie: the pause menu, or play");
    space.Put<uint8_t>(main + 0x168, 0x7F);
    Check(ReadScenes(m, t).movie == -1, "neither yes nor no: no word");
}

void TheWords() {
    ConfigParse p = ParseConfig("");
    Check(p.config.on && !p.config.watch && p.errors.empty() && p.config.times.backMs == 150, "an empty file: on, as built");
    p = ParseConfig("watch\ncut 100 # longer\nsame 3 12\nchase off\n");
    Check(!p.config.on && p.config.watch && p.config.Runs() && p.config.times.cutMs == 100 && p.config.sameM == 3 && p.config.sameDeg == 12 && !p.config.chase &&
              p.errors.empty(),
          "watch and the tuning words");
    p = ParseConfig("off");
    Check(!p.config.Runs(), "off");
    p = ParseConfig("back fast\nhello\nsame 3\nwreck 99999999\n");
    Check(p.config.on && p.config.times.backMs == 150 && p.config.times.wreckMs == 1500 && p.config.sameM == 1.5f && !p.errors.empty(),
          "what is not understood changes nothing, and is said: " + p.errors);
}
}  // namespace

int main() {
    TheWords();
    TheChaseCamera();
    Alive();
    TheGamesWord();
    TheTable();
    TheWayBack();
    LettingGo();
    OddLooks();
    WrongSigns();
    DeathAndRetry();
    Pauses();
    Starts();
    AnyOrder();
    std::printf("director_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
