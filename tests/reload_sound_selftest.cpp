// Manual reloads: the sounds (src/reload/ReloadSynth.h), their player's pure parts (ReloadSoundLogic.h) and the
// vibration patterns (ReloadFeel.h). Plays nothing. Run:
//   build\bin\reload_sound_selftest.exe [--write-wavs <folder> | --open-output]
// --write-wavs: the files of docs/reload-sounds. --open-output: also opens the default output through the player's
// own code, writes one buffer of silence and closes it, never started: no sound.
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "reload/ReloadFeel.h"
#include "reload/ReloadSound.h"
#include "reload/ReloadSoundLogic.h"
#include "reload/ReloadSynth.h"

using namespace rv::reload;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
// One line for a property of many sounds: which one broke it.
void CheckAll(const std::string& broken, const char* what) {
    std::printf("%s: %s%s%s\n", broken.empty() ? "ok  " : "FAIL", what, broken.empty() ? "" : ": ", broken.c_str());
    if (!broken.empty()) ++g_failures;
}

using Pcm = std::vector<float>;
Pcm g_all[kEvents][kWeights][synth::kTakes];

float Peak(const Pcm& s) {
    float p = 0;
    for (float v : s) p = std::max(p, std::fabs(v));
    return p;
}
double Energy(const Pcm& s, double fromS = 0, double toS = 1e9) {
    double e = 0;
    const size_t from = static_cast<size_t>(fromS * synth::kRate);
    const size_t to = std::min(s.size(), static_cast<size_t>(std::min(toS, 100.0) * synth::kRate));
    for (size_t i = from; i < to; ++i) e += static_cast<double>(s[i]) * s[i];
    return e;
}
// The part under `hz` (two one-pole filters).
Pcm Under(const Pcm& s, double hz) {
    synth::LowPass a, b;
    const double k = synth::LowPass::Coefficient(hz);
    Pcm out(s.size());
    for (size_t i = 0; i < s.size(); ++i) out[i] = static_cast<float>(b.Step(a.Step(s[i], k), k));
    return out;
}
// How bright: the slope's size against the signal's (rises with the mean frequency).
double Bright(const Pcm& s) {
    double d = 0;
    for (size_t i = 1; i < s.size(); ++i) d += (static_cast<double>(s[i]) - s[i - 1]) * (static_cast<double>(s[i]) - s[i - 1]);
    return std::sqrt(d / Energy(s));
}
double Alike(const Pcm& a, const Pcm& b) {
    double ab = 0;
    for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) ab += static_cast<double>(a[i]) * b[i];
    return ab / std::sqrt(Energy(a) * Energy(b));
}
std::string Which(int e, int w, int t) {
    return std::string(synth::Name(static_cast<Event>(e))) + " " + synth::Name(static_cast<Weight>(w)) + " " + std::to_string(t + 1);
}

void TestSounds() {
    const auto began = std::chrono::steady_clock::now();
    for (int e = 1; e < kEvents; ++e) {
        for (int w = 0; w < kWeights; ++w) {
            for (int t = 0; t < synth::kTakes; ++t) g_all[e][w][t] = synth::Render(static_cast<Event>(e), static_cast<Weight>(w), t);
        }
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    std::string none, length, peak, ends, bad, dc, alike;
    size_t bytes = 0;
    for (int e = 1; e < kEvents; ++e) {
        for (int w = 0; w < kWeights; ++w) {
            for (int t = 0; t < synth::kTakes; ++t) {
                const Pcm& s = g_all[e][w][t];
                const std::string who = Which(e, w, t) + "; ";
                bytes += s.size() * sizeof(float);
                if (s.empty()) {
                    none += who;
                    continue;
                }
                const double seconds = static_cast<double>(s.size()) / synth::kRate;
                if (seconds < 0.15 || seconds > 1.5) length += who;
                const float want = synth::PeakOf(static_cast<Event>(e));
                if (std::fabs(Peak(s) - want) > 0.001f || want > 0.9f || want < 0.3f) peak += who;
                double sum = 0;
                for (float v : s) {
                    if (!std::isfinite(v)) {
                        bad += who;
                        break;
                    }
                    sum += v;
                }
                if (std::fabs(sum / static_cast<double>(s.size())) > 0.005) dc += who;
                // The ends: from nothing in a third of a millisecond, to nothing in the last three.
                float tail = 0;
                for (size_t i = s.size() - 144; i < s.size(); ++i) tail = std::max(tail, std::fabs(s[i]));
                if (s.front() != 0 || s.back() != 0 || std::fabs(s[1]) > 0.02f || tail > 0.003f) ends += who;
                if (t > 0 && std::fabs(Alike(s, g_all[e][w][t - 1])) > 0.97) alike += who;
            }
        }
    }
    CheckAll(none, "every event has its sounds, each weight and take");
    CheckAll(length, "each between 0.15 and 1.5 s");
    CheckAll(peak, "each at its event's peak, none over 0.9");
    CheckAll(bad, "every sample is a number");
    CheckAll(dc, "no offset");
    CheckAll(ends, "no click at either end");
    CheckAll(alike, "no take like the one before it");
    Check(synth::Render(Event::None, Weight::Medium, 0).empty(), "no event, no sound");
    Check(synth::Render(Event::Seated, Weight::Heavy, 1) == g_all[static_cast<int>(Event::Seated)][2][1], "the same sound every time it is made");
    std::printf("      made in %.0f ms, %.1f MB\n", ms, static_cast<double>(bytes) / 1e6);
    Check(bytes < 12u << 20, "under 12 MB in all");

    // Heavier: longer and darker, on average over the takes.
    std::string light;
    for (int e = 1; e < kEvents; ++e) {
        double bright[kWeights] = {};
        for (int w = 0; w < kWeights; ++w) {
            for (const Pcm& s : g_all[e][w]) bright[w] += Bright(s);
        }
        const bool longer = g_all[e][0][0].size() < g_all[e][1][0].size() && g_all[e][1][0].size() < g_all[e][2][0].size();
        if (!longer || !(bright[2] < bright[0])) light += std::string(synth::Name(static_cast<Event>(e))) + "; ";
    }
    CheckAll(light, "a heavier magazine sounds longer and darker");

    const Pcm& seat = g_all[static_cast<int>(Event::Seated)][1][0];
    bool best = true;
    for (int e = 1; e < kEvents; ++e) {
        if (e != static_cast<int>(Event::Seated) && e != static_cast<int>(Event::Perfect) && Energy(g_all[e][1][0]) >= Energy(seat)) best = false;
    }
    Check(best, "seated is the strongest of them");
    std::string weak, same;
    double least = 1e9;
    for (int w = 0; w < kWeights; ++w) {
        for (int t = 0; t < synth::kTakes; ++t) {
            const Pcm& usual = g_all[static_cast<int>(Event::Seated)][w][t];
            const Pcm& slam = g_all[static_cast<int>(Event::Perfect)][w][t];
            least = std::min(least, Energy(slam) / Energy(usual));
            if (Energy(slam) < 1.15 * Energy(usual) || slam.size() <= usual.size()) weak += Which(static_cast<int>(Event::Perfect), w, t) + "; ";
            if (std::fabs(Alike(slam, usual)) > 0.8) same += Which(static_cast<int>(Event::Perfect), w, t) + "; ";
        }
    }
    std::printf("      perfect: at least %.2f times the energy of seated\n", least);
    CheckAll(weak, "... but for the perfect one: stronger and longer");
    CheckAll(same, "... and not to be mistaken for it");
    const double low = Energy(Under(seat, 150)) / Energy(seat);
    std::printf("      seated: %.0f%% of it under 150 Hz\n", 100 * low);
    Check(low > 0.15, "seated has a low end");
    Check(low < 0.85, "... and enough over it for a headset's speakers");
    const Pcm& hum = g_all[static_cast<int>(Event::MagnetOn)][1][0];
    Check(Energy(hum, 0.24, 0.32) > 3 * Energy(hum, 0.02, 0.10), "the magnet's hum rises");
    Check(Energy(hum, 0.34, 0.42) > Energy(hum, 0.24, 0.32), "... and locks with a clank");
    const Pcm& off = g_all[static_cast<int>(Event::MagnetOff)][1][0];
    Check(Energy(off, 0.02, 0.12) > 3 * Energy(off, 0.22, 0.32), "letting go, it falls away");
}

void TestFeel() {
    std::string none, bounds, over, alone;
    for (int e = 1; e < kEvents; ++e) {
        const Feel f = FeelOf(static_cast<Event>(e));
        const std::string who = std::string(synth::Name(static_cast<Event>(e))) + "; ";
        if (!f.magazine.count && !f.weapon.count) none += who;
        for (int w = 0; w < kWeights; ++w) {
            for (const Pattern& p : {f.magazine, f.weapon}) {
                float end = -1;
                for (int i = 0; i < p.count; ++i) {
                    const Pulse one = Weighed(p.pulses[i], static_cast<Weight>(w));
                    if (one.ms < 10 || one.ms > 300 || !(one.strength > 0) || one.strength > 1 || one.atMs < 0) bounds += who;
                    if (one.atMs < end) over += who;
                    end = one.atMs + one.ms;
                    // The sound still goes on when the hand feels it.
                    if (one.atMs > 1000 * synth::SecondsOf(static_cast<Event>(e)) * Stretch(static_cast<Weight>(w))) alone += who;
                }
            }
        }
    }
    CheckAll(none, "every event is felt");
    CheckAll(bounds, "each pulse 10 to 300 ms, its strength in 0..1");
    CheckAll(over, "no two pulses of a hand overlap (the second would cut the first)");
    CheckAll(alone, "no pulse after its sound has ended");
    const Feel seat = FeelOf(Event::Seated);
    Check(seat.magazine.count && seat.weapon.count, "seated is felt in both hands");
    const Feel slam = FeelOf(Event::Perfect);
    auto felt = [](const Pattern& p) {
        float sum = 0, end = 0;
        bool apart = true;
        for (int i = 0; i < p.count; ++i) {
            sum += p.pulses[i].ms * p.pulses[i].strength;
            apart = apart && p.pulses[i].atMs >= end;
            end = p.pulses[i].atMs + p.pulses[i].ms;
        }
        return apart ? sum : -1.0f;
    };
    Check(felt(slam.magazine) > 1.5f * felt(seat.magazine) && felt(slam.weapon) > 1.2f * felt(seat.weapon) && felt(seat.weapon) > 0,
          "a perfect one is felt harder and longer, in both hands");
    Flow f;
    f.event = Event::Seated;
    const bool usual = HeardAs(f) == Event::Seated;
    f.perfect = true;
    const bool perfect = HeardAs(f) == Event::Perfect && HeardAt(Event::Perfect, Arm::Left) == Arm::Right;
    f.event = Event::Dropped;
    Check(usual && perfect && HeardAs(f) == Event::Dropped, "only a seated one is ever perfect");
    Check(!FeelOf(Event::None).magazine.count && !FeelOf(Event::Count).weapon.count, "no event, no pulse");
    // The bolt and the magnet's lock: felt where they are heard.
    auto rises = [](const Pcm& s, float atMs) {
        const double at = atMs / 1000.0;
        return Energy(s, at, at + 0.02) > 2 * Energy(s, at - 0.02, at);
    };
    const Pulse bolt = Weighed(seat.weapon.pulses[seat.weapon.count - 1], Weight::Heavy);
    Check(rises(g_all[static_cast<int>(Event::Seated)][2][0], bolt.atMs), "the bolt is felt as it is heard");
    const Feel pull = FeelOf(Event::MagnetOn);
    Check(rises(g_all[static_cast<int>(Event::MagnetOn)][0][0], Weighed(pull.weapon.pulses[0], Weight::Light).atMs), "so is the lock");
    // A frame at a time, uneven frames: each pulse once.
    int played = 0;
    float t = 0;
    for (float step : {8.3f, 13.9f, 40.0f, 8.3f, 100.0f, 13.9f, 90.0f, 200.0f, 13.9f, 400.0f}) {
        Pulse out[8];
        played += Due(pull.magazine, Weight::Medium, t, t + step, out, 8);
        t += step;
    }
    Check(played == pull.magazine.count, "played frame by frame, each pulse once");

    Ammo a;
    Check(WeightOf(a) == Weight::Medium, "nothing known: medium");
    a.magazineSize = 120;
    Check(WeightOf(a) == Weight::Light, "a machine gun's magazine: light");
    a.magazineSize = 12;
    Check(WeightOf(a) == Weight::Medium, "twelve rounds: medium");
    a.magazineSize = 3;
    Check(WeightOf(a) == Weight::Heavy, "three rounds: heavy");
    a.magazineSize = 60;
    a.feed = Feed::Single;
    Check(WeightOf(a) == Weight::Heavy, "one shell at a time: heavy");
    Check(HeardAt(Event::Seated, Arm::Left) == Arm::Right && HeardAt(Event::OldOut, Arm::Right) == Arm::Left &&
              HeardAt(Event::Grabbed, Arm::Left) == Arm::Left,
          "seated and the old one out are heard at the weapon, the rest at the hand");
}

void TestWord() {
    Check(ParseSoundWord("").volume == kSoundVolume && !ParseSoundWord("").seen, "no word: the default");
    SoundWord w = ParseSoundWord("\xEF\xBB\xBF# the reload\r\nreload on\r\nSound 0.25 # quieter\r\nmagnet 0.4\r\n");
    Check(w.seen && w.volume == 0.25f && w.error.empty(), "`sound 0.25` among the others' words");
    Check(ParseSoundWord("sound off").volume == 0 && ParseSoundWord("sound 0").volume == 0, "off and 0: no sound");
    Check(ParseSoundWord("sound off\nsound on").volume == kSoundVolume, "on: the default; the last line counts");
    for (const char* bad : {"sound", "sound 2", "sound -1", "sound loud", "sound nan", "sound 0.5 0.6"}) {
        const SoundWord b = ParseSoundWord(bad);
        Check(b.volume == kSoundVolume && !b.seen && b.error.rfind("line 1:", 0) == 0, bad);
    }
}

void TestRing() {
    AskRing r;
    Ask a;
    Check(!r.Take(&a), "ring: empty");
    r.Post({Event::DryFire, Arm::Right, Weight::Heavy, 0xABCDEFu});
    Check(r.Take(&a) && a.event == Event::DryFire && a.side == Arm::Right && a.weight == Weight::Heavy && a.ms == 0xABCDEFu, "ring: what went in comes out");
    Check(!r.Take(&a), "ring: once");
    for (uint32_t i = 0; i < 100; ++i) r.Post({Event::Grabbed, Arm::Left, Weight::Light, i});
    int n = 0;
    bool order = true;
    while (r.Take(&a)) order = order && a.ms == 84 + static_cast<uint32_t>(n++);
    Check(n == 16 && order && r.Lost() == 84, "ring: full, the newest 16 are kept, in order, the rest counted");
    Check(AgeOf({Event::None, Arm::Left, Weight::Light, 1000}, 1250) == 250, "age: 250 ms");
    Check(AgeOf({Event::None, Arm::Left, Weight::Light, 1001}, 1000) == 0, "age: a stamp a little ahead is now");
    Check(AgeOf({Event::None, Arm::Left, Weight::Light, 0xFFFFF0u}, 0x1000010ull) == 32, "age: over the clock's wrap");

    // Four writers against one reader: nothing torn, nothing twice, nothing missing uncounted.
    AskRing busy;
    constexpr uint32_t kEach = 20000;
    std::atomic<int> writing{4};
    std::vector<std::thread> writers;
    for (int id = 0; id < 4; ++id) {
        writers.emplace_back([&, id] {
            for (uint32_t i = 0; i < kEach; ++i) {
                busy.Post({static_cast<Event>(1 + id), id & 1 ? Arm::Right : Arm::Left, static_cast<Weight>(id % kWeights), i});
                if (i % 64 == 0) std::this_thread::yield();
            }
            --writing;
        });
    }
    uint32_t taken = 0;
    int64_t last[4] = {-1, -1, -1, -1};
    bool whole = true, forward = true;
    for (;;) {
        const bool done = writing.load() == 0;
        while (busy.Take(&a)) {
            ++taken;
            const int id = static_cast<int>(a.event) - 1;
            if (id < 0 || id > 3 || a.side != (id & 1 ? Arm::Right : Arm::Left) || static_cast<int>(a.weight) != id % kWeights) {
                whole = false;
                continue;
            }
            forward = forward && static_cast<int64_t>(a.ms) > last[id];
            last[id] = a.ms;
        }
        if (done) break;
    }
    for (std::thread& t : writers) t.join();
    Check(whole, "ring, four writers: every ask whole");
    Check(forward, "... each writer's in order, none twice");
    Check(taken + busy.Lost() == 4 * kEach, "... taken and written over add up");
    Check(sizeof(AskRing) <= 256, "ring: it never grows");
}

void TestTakes() {
    Takes t;
    std::set<int> seen;
    bool again = false;
    int last = -1;
    for (int i = 0; i < 200; ++i) {
        const int n = t.Next(Event::Seated);
        again = again || n == last || n < 0 || n >= synth::kTakes;
        last = n;
        seen.insert(n);
        const float r = t.Rate();
        again = again || r < 0.979f || r > 1.021f;
    }
    Check(!again && seen.size() == synth::kTakes, "takes: all of them, never one twice running");
}

struct Heard {
    double left = 0, right = 0;
    float peak = 0, step = 0;
};
Heard Run(Mixer* m, int blocks, float volume = 1.0f) {
    Heard h;
    static float before[2];
    before[0] = before[1] = 0;
    float out[2 * 480];
    for (int b = 0; b < blocks; ++b) {
        m->Render(out, 480, volume);
        for (int i = 0; i < 480; ++i) {
            h.left += static_cast<double>(out[2 * i]) * out[2 * i];
            h.right += static_cast<double>(out[2 * i + 1]) * out[2 * i + 1];
            for (int c = 0; c < 2; ++c) {
                h.peak = std::max(h.peak, std::fabs(out[2 * i + c]));
                if (b || i) h.step = std::max(h.step, std::fabs(out[2 * i + c] - before[c]));
                before[c] = out[2 * i + c];
            }
        }
    }
    return h;
}

void TestMixer() {
    const Pcm& grab = g_all[static_cast<int>(Event::Grabbed)][1][0];
    {
        Mixer m;
        Check(!m.Busy() && Run(&m, 4).peak == 0, "mixer: nothing to play, silence");
        m.Play(grab, Event::Grabbed, Arm::Left, 1.0f);
        const Heard h = Run(&m, 200);
        Check(h.left > 4 * h.right && h.right > 0, "mixer: the left hand is heard left, a little right");
        Check(!m.Busy(), "mixer: played out, idle");
        m.Play(grab, Event::Grabbed, Arm::Right, 1.02f);
        const Heard r = Run(&m, 200);
        Check(r.right > 4 * r.left, "mixer: the right hand right");
        Check(Run(&m, 1).peak == 0, "mixer: silence after it");
    }
    {
        // A steady tone as the magnet's hum: cut by the seat, smoothly.
        Pcm tone(synth::kRate * 2);
        for (size_t i = 0; i < tone.size(); ++i) tone[i] = 0.5f * static_cast<float>(std::sin(synth::kTwoPi * 100.0 * static_cast<double>(i) / synth::kRate));
        const Pcm quiet(4800, 0.0f);
        Mixer m;
        m.Play(tone, Event::MagnetOn, Arm::Left, 1.0f);
        Run(&m, 30);
        m.Play(quiet, Event::Grabbed, Arm::Left, 1.0f);
        Check(Run(&m, 12).peak > 0.3f && m.Busy(), "mixer: a grab leaves the hum alone");
        m.Play(quiet, Event::Seated, Arm::Right, 1.0f);
        const Heard h = Run(&m, 5);
        Check(h.step < 0.01f && h.peak > 0.2f, "mixer: the seat ends the hum without a click");
        Check(Run(&m, 5).peak == 0, "... within 50 ms");
    }
    {
        // More than it plays at once: bounded, never over 1, the oldest let go softly.
        Pcm loud(synth::kRate, 0.0f);
        for (size_t i = 0; i < loud.size(); ++i) loud[i] = 0.9f * static_cast<float>(std::sin(synth::kTwoPi * 60.0 * static_cast<double>(i) / synth::kRate));
        Mixer m;
        float peak = 0, step = 0;
        for (int i = 0; i < 40; ++i) {
            m.Play(loud, Event::DryFire, i & 1 ? Arm::Left : Arm::Right, 1.0f);
            const Heard h = Run(&m, 2);
            peak = std::max(peak, h.peak);
            step = std::max(step, h.step);
        }
        std::printf("      forty at once: peak %.3f, the largest step %.3f\n", peak, step);
        Check(peak <= 1.0f, "mixer: forty at once stay under 1");
        Run(&m, 130);
        Check(!m.Busy(), "... and end");
        m.Play(loud, Event::DryFire, Arm::Left, 1.0f);
        Run(&m, 20, 0.0f);
        Check(Run(&m, 5, 0.0f).peak < 0.001f, "mixer: a volume of 0 is silence");
        m.Clear();
        Check(!m.Busy(), "mixer: cleared");
    }
}

int WriteWavs(const std::string& folder) {
    int written = 0;
    for (int e = 1; e < kEvents; ++e) {
        for (int w = 0; w < kWeights; ++w) {
            // Every take of the medium weight, one of the others: enough to hear them all.
            const int takes = w == static_cast<int>(Weight::Medium) ? synth::kTakes : 1;
            for (int t = 0; t < takes; ++t) {
                const std::string path = folder + "/" + synth::Name(static_cast<Event>(e)) + "_" +
                                         synth::Name(static_cast<Weight>(w)) + "_" + std::to_string(t + 1) + ".wav";
                const Pcm& s = g_all[e][w][t];
                const std::string bytes = synth::Wav(s);
                FILE* f = std::fopen(path.c_str(), "wb");
                const bool ok = f && std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
                if (f) std::fclose(f);
                if (!ok) {
                    std::printf("FAIL: could not write %s\n", path.c_str());
                    ++g_failures;
                    continue;
                }
                std::printf("      %-24s %.2f s, peak %.2f\n", Which(e, w, t).c_str(), static_cast<double>(s.size()) / synth::kRate, Peak(s));
                ++written;
            }
        }
    }
    return written;
}
}  // namespace

int main(int argc, char** argv) {
    TestSounds();
    TestFeel();
    TestWord();
    TestRing();
    TestTakes();
    TestMixer();
    // Before Start: an ask goes nowhere, and does not wait.
    rv::reloadsound::Play(Event::Seated, Arm::Left, Ammo{});
    if (argc == 3 && std::strcmp(argv[1], "--write-wavs") == 0) std::printf("%d files written\n", WriteWavs(argv[2]));
    if (argc == 2 && std::strcmp(argv[1], "--open-output") == 0) {
        char text[128];
        const bool ok = rv::reloadsound::TryOutput(text, sizeof(text));
        std::printf("%s: the default output opens (%s)\n", ok ? "ok  " : "FAIL", text);
        if (!ok) ++g_failures;
    }
    std::printf("reload_sound_selftest: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
