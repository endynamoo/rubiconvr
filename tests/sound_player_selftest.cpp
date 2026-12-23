// The mod's one sound thread (src/sound/Player.h), run for a few seconds with sources that play SILENCE: who gets a
// turn and when, making only while nothing plays, the output opened, stopped and left alone, the vibrations, the end.
// Without a sound output (a build server) the parts that need one are skipped, with --no-output here too. Run: build\bin\sound_player_selftest.exe
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>

#include "common/Exiting.h"
#include "sound/Player.h"

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

struct Fake final : rv::sound::Source {
    std::atomic<bool> on{false}, audible{false}, busy{false}, feels{false}, slowMake{false};
    std::atomic<int> settings{0}, made{0}, steps{0}, rendered{0}, silenced{0}, madeWhilePlaying{0};
    std::atomic<bool> output{false}, playing{false};
    std::atomic<uint64_t> renderAt{0};
    int toMake = 3;

    void Settings() override { ++settings; }
    bool On() const override { return on; }
    bool Audible() const override { return audible; }
    bool MakeOne() override {
        if (GetTickCount64() - renderAt < 100) ++madeWhilePlaying;
        if (slowMake) Sleep(20);
        return ++made < toMake;
    }
    bool Step(const rv::sound::Turn& t) override {
        ++steps;
        output = t.output;
        playing = t.playing;
        if (feels) t.hands->Hum(1, 0.5f);
        return busy;
    }
    void Render(float*, int frames) override {  // adds nothing: silence
        rendered += frames;
        renderAt = GetTickCount64();
    }
    void Silence() override { ++silenced; }
    uint32_t RestMs() const override { return 10; }
};
Fake g_a, g_b;

std::atomic<int> g_given{0}, g_hand{-1};
std::atomic<bool> g_play{true};
void Give(int hand, float, float, float) {
    ++g_given;
    g_hand = hand;
}
bool Playing() { return g_play; }

bool Until(const std::atomic<int>& n, int atLeast, int ms) {
    for (int i = 0; i < ms / 10 && n < atLeast; ++i) Sleep(10);
    return n >= atLeast;
}
}  // namespace

int main(int argc, char** argv) {
    char text[128];
    const bool device = rv::sound::TryOutput(text, sizeof(text)) && !(argc > 1 && std::strcmp(argv[1], "--no-output") == 0);
    std::printf("      the default output: %s\n", text);

    rv::sound::ConnectPlaying(&Playing);
    rv::sound::ConnectVibration(&Give);
    rv::sound::Add(&g_a);
    rv::sound::Start();
    rv::sound::Start();  // the second call does nothing
    rv::sound::Add(&g_b);
    Check(Until(g_a.settings, 1, 1500) && Until(g_b.settings, 1, 1500), "every source reads its settings, added before or after the start");
    Sleep(300);
    Check(g_a.steps == 0 && g_a.made == 0, "off: no turn, nothing made");

    g_a.on = true;  // felt, not heard
    Check(Until(g_a.made, 3, 3000) && Until(g_a.steps, 20, 3000), "on: its sounds are made, then its turns come");
    Check(!g_a.output && g_a.rendered == 0, "nobody audible: no output is opened");
    g_a.feels = true;
    Check(Until(g_given, 5, 1500) && g_hand == 1, "a vibration goes out without an output");
    g_play = false;
    Sleep(100);
    const int menu = g_given;
    Sleep(200);
    Check(g_given == menu && !g_a.playing, "in a menu: none");
    g_play = true;
    g_a.feels = false;

    g_a.audible = true;
    if (device) {
        for (int i = 0; i < 300 && !g_a.output; ++i) Sleep(10);
        Check(g_a.output, "audible: the output is open");
        Sleep(200);
        Check(g_a.rendered == 0, "... and not running while nobody plays");
        g_a.busy = true;
        Check(Until(g_a.rendered, 48000 / 2, 3000), "something to play: it runs");
        const int from = g_a.rendered, steps = g_a.steps;
        Sleep(1000);
        const int second = g_a.rendered - from, turns = g_a.steps - steps;
        std::printf("      in a second: %d frames, %d turns\n", second, turns);
        Check(second > 43000 && second < 53000, "... at 48000 frames a second");
        Check(turns >= 45, "... with a turn for each");
        // Another part switched on meanwhile: its sounds wait until this one is done.
        g_b.on = true;
        g_b.slowMake = true;
        Sleep(1500);
        Check(g_b.made == 0, "nothing is made while something plays");
        g_a.busy = false;
        Sleep(700);
        const int stopped = g_a.rendered;
        Sleep(300);
        Check(g_a.rendered == stopped, "quiet for 0.4 s: the output stops");
        Check(Until(g_b.made, 3, 3000) && g_b.madeWhilePlaying == 0, "... and the other's sounds are made");
        g_a.busy = true;
        Check(Until(g_a.rendered, stopped + 4800, 2000), "it starts again");
    } else {
        std::printf("      no output here: its part is skipped\n");
        // The thread asks a source once a second whether it is audible; it must have seen that it was, or there is nothing to silence. The
        // second look counts: the first may have asked before.
        const int looks = g_a.settings, turns = g_a.steps;
        Check(Until(g_a.settings, looks + 2, 5000) && g_a.steps > turns, "audible: its turns go on without an output");
    }
    const int silenced = g_a.silenced;
    g_a.audible = false;
    Check(Until(g_a.silenced, silenced + 1, 2500), "switched off: silenced");
    g_a.on = g_b.on = false;
    Sleep(1300);
    const int off = g_a.steps;
    Sleep(300);
    Check(g_a.steps == off, "... and no more turns");

    rv::exiting::OnExitCalled();
    const uint64_t began = GetTickCount64();
    while (rv::exiting::Count().workers && GetTickCount64() - began < 2000) Sleep(5);
    std::printf("      the thread was gone after %llu ms\n", GetTickCount64() - began);
    Check(!rv::exiting::Count().workers && GetTickCount64() - began < 500, "the game closes: the thread is gone at once");
    std::printf("sound_player_selftest: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
