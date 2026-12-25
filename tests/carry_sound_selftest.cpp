// The holsters' and the energy blade's sounds and vibrations (docs/HOLSTERS.md, docs/BLADE.md "Sound and feel"), as the
// player's thread runs them, without a player: src/carry/CarrySource.h, src/blade/BladeSource.h, src/sound/*.h.
// Plays nothing. Run:
//   build\bin\carry_sound_selftest.exe [--preview <folder>]
// --preview: every sound as a WAV file, some whole scenes, and index.html to listen to them. Not for the repository.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "blade/BladeSource.h"
#include "carry/CarrySource.h"
#include "sound/Hands.h"
#include "sound/Mixer.h"
#include "sound/Place.h"
#include "sound/Words.h"

namespace {
using rv::sound::Ears;
using rv::sound::Pcm;
using rv::sound::Vec3;
namespace sound = rv::sound;
namespace blade = rv::blade;
namespace carry = rv::carry;
constexpr int kRate = rv::sound::synth::kRate;
constexpr float kPi = 3.14159265f;

int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
void CheckAll(const std::string& broken, const char* what) {
    std::printf("%s: %s%s%s\n", broken.empty() ? "ok  " : "FAIL", what, broken.empty() ? "" : ": ", broken.c_str());
    if (!broken.empty()) ++g_failures;
}

float Peak(const Pcm& s, size_t from = 0, size_t to = SIZE_MAX) {
    float p = 0;
    for (size_t i = from; i < std::min(s.size(), to); ++i) p = std::max(p, std::fabs(s[i]));
    return p;
}
double Energy(const Pcm& s, size_t from = 0, size_t to = SIZE_MAX) {
    double e = 0;
    for (size_t i = from; i < std::min(s.size(), to); ++i) e += static_cast<double>(s[i]) * s[i];
    return e;
}
double Rms(const Pcm& s, size_t from = 0, size_t to = SIZE_MAX) {
    to = std::min(to, s.size());
    return to > from ? std::sqrt(Energy(s, from, to) / static_cast<double>(to - from)) : 0;
}
double Db(double x) { return 20.0 * std::log10(std::max(x, 1e-9)); }
// The largest change from one sample to the next.
float Step(const Pcm& s, size_t from = 0, size_t to = SIZE_MAX) {
    float d = 0;
    for (size_t i = std::max<size_t>(from, 1); i < std::min(s.size(), to); ++i) d = std::max(d, std::fabs(s[i] - s[i - 1]));
    return d;
}
// One ear of a stereo buffer.
Pcm Ear(const Pcm& s, int ear) {
    Pcm r(s.size() / 2);
    for (size_t i = 0; i < r.size(); ++i) r[i] = s[2 * i + ear];
    return r;
}
// How strong `hz` is in it (Goertzel).
double Tone(const Pcm& s, double hz, size_t from, size_t to) {
    double re = 0, im = 0;
    for (size_t i = from; i < std::min(to, s.size()); ++i) {
        const double w = 0.5 - 0.5 * std::cos(6.283185307 * static_cast<double>(i - from) / static_cast<double>(to - from));
        re += w * s[i] * std::cos(6.283185307 * hz * static_cast<double>(i) / kRate);
        im += w * s[i] * std::sin(6.283185307 * hz * static_cast<double>(i) / kRate);
    }
    return std::sqrt(re * re + im * im) / static_cast<double>(to - from);
}
// The hum's pitch: the note whose overtones hold the most.
double Pitch(const Pcm& s, size_t from, size_t to) {
    double best = 0, at = 0;
    for (double hz = 40; hz < 140; hz += 0.5) {
        const double e = Tone(s, hz, from, to) + Tone(s, 2 * hz, from, to) + Tone(s, 3 * hz, from, to) + Tone(s, 5 * hz, from, to);
        if (e > best) best = e, at = hz;
    }
    return at;
}

// ---- The made sounds -----------------------------------------------------------------------------------------------

template <class Cue, int kCues, int kTakes, class Render, class PeakOf, class Name>
void TestMade(const char* whose, const Render& render, const PeakOf& peakOf, const Name& name) {
    std::string length, peak, ends, bad, dc, alike;
    const auto began = std::chrono::steady_clock::now();
    size_t samples = 0;
    for (int c = 0; c < kCues; ++c) {
        Pcm before;
        for (int t = 0; t < kTakes; ++t) {
            const Pcm s = render(static_cast<Cue>(c), t);
            const std::string who = std::string(name(static_cast<Cue>(c))) + " " + std::to_string(t + 1) + "; ";
            samples += s.size();
            if (s.size() < kRate / 10 || s.size() > 2 * kRate) {
                length += who;
                continue;
            }
            const float want = peakOf(static_cast<Cue>(c));
            if (std::fabs(Peak(s) - want) > 0.001f || want > 0.70f) peak += who;
            double sum = 0;
            for (float v : s) {
                if (!std::isfinite(v)) {
                    bad += who;
                    break;
                }
                sum += v;
            }
            if (std::fabs(sum / static_cast<double>(s.size())) > 0.005) dc += who;
            if (s.front() != 0 || s.back() != 0 || std::fabs(s[1]) > 0.02f || Peak(s, s.size() - 144) > 0.003f) ends += who;
            if (t > 0) {
                double ab = 0;
                for (size_t i = 0; i < std::min(s.size(), before.size()); ++i) ab += static_cast<double>(s[i]) * before[i];
                if (std::fabs(ab / std::sqrt(Energy(s) * Energy(before))) > 0.97) alike += who;
            }
            before = s;
        }
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    std::printf("      %s: %d sounds made in %.0f ms, %.1f MB\n", whose, kCues * kTakes, ms, static_cast<double>(samples * sizeof(float)) / 1e6);
    CheckAll(length, "each between 0.1 and 2 s");
    CheckAll(peak, "each at its peak, none over -3 dBFS");
    CheckAll(bad, "every sample is a number");
    CheckAll(dc, "no offset");
    CheckAll(ends, "no click at either end");
    CheckAll(alike, "no take like the one before it");
}

// ---- Places ----------------------------------------------------------------------------------------------------------

void TestPlace() {
    const Ears left = sound::HearAt({-0.5f, 0, 0}), right = sound::HearAt({0.5f, 0, 0}), ahead = sound::HearAt({0, 0, -0.5f});
    Check(left.gain[0] > 2 * left.gain[1] && left.gain[1] > 0.3f * left.gain[0] && left.late[1] > 25 && left.late[1] < 33 && left.late[0] == 0,
          "place: at the left, 9 dB louder there, the right ear 0.6 ms later");
    Check(std::fabs(left.gain[0] - right.gain[1]) < 1e-6f && std::fabs(left.late[1] - right.late[0]) < 1e-6f, "place: the right is the left's mirror");
    Check(std::fabs(ahead.gain[0] - ahead.gain[1]) < 1e-6f && ahead.late[0] == 0 && ahead.late[1] == 0, "place: ahead, both ears alike");
    std::string power, jump;
    Ears was = sound::HearAt({-0.6f, 0.1f, -0.02f});
    for (int i = -59; i <= 60; ++i) {
        const Ears e = sound::HearAt({0.01f * static_cast<float>(i), 0.1f, -0.02f});  // past the face, 1 cm at a time
        for (int ear = 0; ear < 2; ++ear) {
            if (std::fabs(e.gain[ear] - was.gain[ear]) > 0.12f || std::fabs(e.late[ear] - was.late[ear]) > 4.5f) jump += std::to_string(i) + " cm; ";
        }
        was = e;
        const Ears a = sound::EarsAcross(static_cast<float>(i) / 60.0f);
        if (std::fabs(a.gain[0] * a.gain[0] + a.gain[1] * a.gain[1] - 1.0f) > 1e-5f) power += std::to_string(i) + "; ";
    }
    CheckAll(power, "place: the same power from every side");
    CheckAll(jump, "place: past the face without a jump");
    // The head turns 90 degrees to the left: what was ahead is at the right.
    sound::Pose head;
    head.p = {0.1f, 1.6f, 0.2f};
    head.q = {0, std::sin(kPi / 4), 0, std::cos(kPi / 4)};
    const Vec3 in = sound::IntoHead(head, {0.1f, 1.6f, -0.4f});
    Check(in.x > 0.59f && std::fabs(in.z) < 0.01f, "place: the head turns left, what was ahead is right");
    sound::Shoulders shoulders;
    sound::Pose level;
    level.p = {0, 1.6f, 0};
    shoulders.Step(level, 0.01f);
    const Vec3 l = shoulders.At(0), r = shoulders.At(1);
    Check(l.x < -0.15f && r.x > 0.15f && l.z > 0.2f && r.z > 0.2f && l.y > 1.2f && l.y < 1.6f, "place: behind the shoulders, left and right, a little under the eyes");
    Check(sound::HearAt(sound::IntoHead(level, l)).gain[0] < 1.3f && sound::HearAt(sound::IntoHead(level, l)).gain[0] > 1.5f * sound::HearAt(sound::IntoHead(level, l)).gain[1],
          "... in that side's ear, and not much louder than in the hand");
    level.q = {0, std::sin(0.25f), 0, std::cos(0.25f)};
    for (int i = 0; i < 20; ++i) shoulders.Step(level, 0.01f);
    Check(rv::stereo::Length(rv::stereo::Sub(shoulders.At(0), l)) < 0.05f, "place: a glance does not turn them");
    const sound::Beam b = sound::HearBeam({-0.3f, -0.3f, -0.4f}, {-0.3f, 0.5f, -0.9f});
    Check(b.metres > 0.4f && b.metres < 0.9f && b.at.x < 0, "place: a beam is heard where it is nearest");
    Check(sound::Bend(4) > 1.05f && sound::Bend(-4) < 0.95f && sound::Bend(1000) <= 1.1251f, "place: nearer bends up, away down, an eighth at most");
}

// ---- The limiter and the mixer --------------------------------------------------------------------------------------------

void TestLimiter() {
    sound::Limiter lim;
    Pcm in(2 * 4800), quiet;
    for (size_t i = 0; i < in.size() / 2; ++i) in[2 * i] = in[2 * i + 1] = 0.6f * std::sin(0.05f * static_cast<float>(i));
    quiet = in;
    lim.Process(quiet.data(), 4800);
    bool same = true;
    for (size_t i = sound::Limiter::kAhead; i < 4800; ++i) same = same && std::fabs(quiet[2 * i] - in[2 * (i - sound::Limiter::kAhead + 1)]) < 1e-4f;
    Check(same, "limiter: under the ceiling it changes nothing (1.5 ms late)");
    // A shout out of silence, and noise at five times full scale.
    sound::synth::Noise n;
    Pcm loud(2 * 48000);
    for (size_t i = 0; i < loud.size() / 2; ++i) {
        const float at = i > 9000 && i < 30000 ? 5.0f : 0.05f;
        loud[2 * i] = at * static_cast<float>(n.Next());
        loud[2 * i + 1] = 0.5f * loud[2 * i];
    }
    lim.Process(loud.data(), 48000);
    Check(Peak(loud) <= 0.7001f, "limiter: five times full scale stays under -3 dBFS");
    Check(Rms(loud, 2 * 20000, 2 * 30000) > 0.2, "... and is still loud");
    Check(Rms(loud, 2 * 46000) > 0.02, "... and it lets go again");
}

struct Sounds {
    carry::CarryVoices carry;
    blade::BladeVoices blade;
    Sounds() {
        while (carry.MakeOne()) {
        }
        while (blade.MakeOne()) {
        }
    }
};
Sounds& Made() {
    static Sounds s;
    return s;
}

// ---- The scene: the player's thread as Player.cpp runs it, 10 ms a turn -------------------------------------------------------

// An event of this weapon's own arm behind its own shoulder.
template <class C>
void By(C* c, carry::Event e, uint8_t weapon) {
    c->event = e;
    c->eventWeapon = c->eventSide = weapon;
    if constexpr (requires { c->eventHand; }) c->eventHand = weapon;  // feat/holster-hands
    ++c->events;
}

struct Given {
    uint64_t ms;
    int hand;
    float strength, forMs;
};
struct Scene {
    carry::CarryVoices holsters = Made().carry;
    blade::BladeVoices sword = Made().blade;
    carry::SoundConfig holsterWords;
    const sound::Pack* pack = nullptr;  // the holsters' recorded sounds
    blade::SoundConfig swordWords;
    carry::Carry c;
    blade::Blade b;
    bool haveCarry = true, haveBlade = true, stamp = true;
    uint32_t refused = 0;
    bool playing = true, killed = false;
    blade::ride::Now ride;
    sound::Where where;
    sound::Shoulders shoulders;
    sound::Hands hands;
    sound::Limiter limiter;
    uint64_t now = 100000;
    Pcm out;
    std::vector<Given> given;
    int busy = 0;

    Scene() {
        where.head = true;
        where.headPose.p = {0, 1.6f, 0};
        for (int i = 0; i < 2; ++i) {
            where.hand[i] = true;
            where.handPose[i].p = {i == 0 ? -0.25f : 0.25f, 1.25f, -0.4f};
        }
        b.there = true;
        b.energyShare = 1;
    }
    void Turn() {
        now += 10;
        where.timeNs += 10000000;
        if (stamp) c.tickMs = b.tickMs = now;
        sound::Turn t;
        t.now = now;
        t.dt = 0.01f;
        t.playing = playing;
        t.output = true;
        shoulders.Step(where.headPose, t.dt);
        t.where = &where;
        t.shoulders = &shoulders;
        t.hands = &hands;
        busy = holsters.Step(t, haveCarry ? &c : nullptr, holsterWords, pack);
        busy += sword.Step(t, haveBlade ? &b : nullptr, refused, swordWords, ride, killed);
        if (!playing) hands.Stop();
        for (int hand = 0; hand < 2; ++hand) {
            sound::Pulse p;
            if (hands.Next(hand, now, &p)) given.push_back({now, hand, p.strength, p.ms});
        }
        float block[2 * 480] = {};
        holsters.Render(block, 480, holsterWords);
        sword.Render(block, 480, swordWords);
        limiter.Process(block, 480);
        out.insert(out.end(), block, block + 2 * 480);
    }
    void Run(float seconds) {
        for (int i = 0; i < static_cast<int>(seconds * 100 + 0.5f); ++i) Turn();
    }
    void Light() {
        b.on = true;
        b.why = blade::Off::None;
        for (int i = 1; i <= 12; ++i) {
            b.lit = static_cast<float>(i) / 12;
            Turn();
        }
    }
    void PutOut(blade::Off why) {
        b.on = false;
        b.why = why;
        for (int i = 19; i >= 0; --i) {
            b.lit = static_cast<float>(i) / 20;
            Turn();
        }
    }
    // One stroke of the arm, `way` +1 to the right, at `most` of a full swing; `cuts`: it hits.
    void Stroke(int hand, float way, float most, bool cuts, float seconds = 0.34f) {
        const int n = static_cast<int>(seconds * 100);
        for (int i = 0; i < n; ++i) {
            const float x = (static_cast<float>(i) + 0.5f) / static_cast<float>(n), speed = std::sin(kPi * x);
            const float across = -std::cos(kPi * x) * way;
            where.handPose[hand].p = {(hand == 0 ? -0.15f : 0.15f) + 0.38f * across, 1.35f, -0.38f};
            const float yaw = -1.1f * across;
            where.handPose[hand].q = {0, std::sin(yaw / 2), 0, std::cos(yaw / 2)};
            b.swing = most * speed;
            b.tipSpeed = 110 * most * speed;
            if (i == n / 4) ++b.swings;
            if (cuts && i == n / 2) ++b.hits;
            Turn();
        }
        b.swing = 0;
        b.tipSpeed = 0;
    }
    void Go(int weapon, carry::Place to, carry::Event e, float seconds = 0.2f) {
        c.weapon[weapon].place = to;
        const int n = static_cast<int>(seconds * 100);
        for (int i = 0; i <= n; ++i) {
            c.weapon[weapon].way = n ? static_cast<float>(i) / static_cast<float>(n) : 1.0f;
            if (i == n) Tell(e, weapon);
            Turn();
        }
    }
    void Tell(carry::Event e, int weapon) { By(&c, e, static_cast<uint8_t>(weapon)); }
    size_t At() const { return out.size() / 2; }
};

void TestHum() {
    Scene s;
    s.haveCarry = false;
    s.Run(0.2f);
    Check(Peak(s.out) == 0 && !s.busy, "blade: off, nothing is heard");
    s.Light();
    s.Run(1.5f);
    const size_t rest = s.At();
    s.Run(1.0f);
    const size_t swung = s.At();
    s.b.swing = 1;
    s.b.tipSpeed = 110;
    s.Run(1.0f);
    const size_t back = s.At();
    s.b.swing = s.b.tipSpeed = 0;
    s.Run(1.5f);
    const Pcm l = Ear(s.out, 0);
    const double low = Rms(l, rest, swung), high = Rms(l, swung + 14400, back), after = Rms(l, back + 48000);
    std::printf("      the hum: %.1f dBFS at rest (peak %.1f), %.1f in a full swing (peak %.1f)\n", Db(low), Db(Peak(l, rest, swung)), Db(high),
                Db(Peak(l, swung, back)));
    Check(Db(low) > -34 && Db(low) < -27, "blade: at rest the hum is there, under everything else");
    Check(high > 3.5 * low && Db(high) < -12, "blade: a full swing is far louder, and not too loud");
    Check(std::fabs(Db(after / low)) < 1.5, "blade: and it comes back down");
    const double slow = Pitch(l, rest, swung), fast = Pitch(l, swung + 14400, back);
    std::printf("      its pitch: %.1f Hz at rest, %.1f in a full swing\n", slow, fast);
    Check(slow > 57 && slow < 67 && fast > 98 && fast < 120, "blade: deep, 60 to 120 Hz, higher with the swing");
    Check(Energy(Ear(s.out, 0), rest, swung) > 1.3 * Energy(Ear(s.out, 1), rest, swung), "blade: heard at the left hand");

    // It beats: the level breathes, slowly.
    double most = 0, least = 1e9;
    for (size_t i = rest; i + 4800 < swung; i += 4800) {
        const double r = Rms(l, i, i + 4800);
        most = std::max(most, r);
        least = std::min(least, r);
    }
    std::printf("      it breathes: %.1f dB between the loudest and the quietest tenth of a second\n", Db(most / least));
    Check(most > 1.15 * least && most < 4 * least, "blade: its voices beat");
}

void TestClicks() {
    // A minute of hum: there is no seam to hear, so no step larger than in its first seconds.
    Scene s;
    s.haveCarry = false;
    s.Light();
    s.Run(3);
    const size_t from = s.At();
    s.Run(60);
    const Pcm l = Ear(s.out, 0);
    const float first = Step(l, from - 2 * kRate, from), all = Step(l, from);
    std::printf("      the largest step: %.4f in two seconds of hum, %.4f in the minute after\n", first, all);
    Check(all < 1.6f * first && all < 0.03f, "clicks: a minute of hum has no seam");

    // Every number jumps from one turn to the next: compared with the steady sound before and after.
    struct Jump {
        const char* what;
        void (*to)(Scene*, bool on);
    };
    const Jump jumps[] = {
        {"the swing", [](Scene* x, bool on) { x->b.swing = on ? 1.0f : 0.0f; }},
        {"the light", [](Scene* x, bool on) { x->b.lit = on ? 0.2f : 1.0f; }},
        {"the hand's place", [](Scene* x, bool on) { x->where.handPose[0].p.x = on ? 0.4f : -0.4f; }},
        {"tracking lost", [](Scene* x, bool on) { x->where.hand[0] = !on; }},
        {"the volume", [](Scene* x, bool on) { x->swordWords.volume = on ? 0.2f : 1.0f; }},
        {"the hum's volume", [](Scene* x, bool on) { x->swordWords.hum = on ? 0.0f : 1.0f; }},
        {"a stale value", [](Scene* x, bool on) { x->haveBlade = !on; }},
        {"the menu", [](Scene* x, bool on) { x->playing = !on; }},
    };
    std::string broken;
    for (const Jump& j : jumps) {
        Scene t;
        t.haveCarry = false;
        t.Light();
        t.Run(1.5f);
        const size_t a = t.At();
        j.to(&t, true);
        t.Run(1.5f);
        const size_t b = t.At();
        j.to(&t, false);
        t.Run(1.5f);
        float steady = 0, change = 0;
        for (int ear = 0; ear < 2; ++ear) {
            const Pcm e = Ear(t.out, ear);
            steady = std::max({steady, Step(e, a - 24000, a), Step(e, a + 36000, b), Step(e, b + 36000)});
            change = std::max({change, Step(e, a - 100, a + 24000), Step(e, b - 100, b + 24000)});
        }
        if (change > 1.7f * steady) broken += std::string(j.what) + " (" + std::to_string(change / steady) + " times); ";
    }
    CheckAll(broken, "clicks: no value that jumps leaves a step in the sound");
}

void TestStale() {
    Scene s;
    s.haveCarry = false;
    s.Light();
    s.Run(2);
    s.stamp = false;  // our thread is late: the last value stays, and ages
    s.Run(0.2f);
    const size_t late = s.At();
    Check(Rms(s.out, 2 * (late - 2000)) > 0.005, "stale: a fifth of a second late, it hums on");
    s.Run(0.12f);  // 0.25 s are over, and the fade's 30 ms
    const size_t gone = s.At();
    s.Run(0.2f);
    Check(Peak(s.out, 2 * gone) == 0 && !s.busy, "stale: 0.25 s old, silent 30 ms later");
    s.stamp = true;
    s.Run(0.3f);
    Check(Rms(s.out, 2 * (s.At() - 4800)) > 0.005, "stale: a fresh value, and it hums again");
    int ignitions = s.sword.Voices().Plays(static_cast<int>(blade::synth::Cue::Ignite));
    Check(ignitions == 0, "... without lighting again");
    s.haveBlade = false;
    s.Run(0.5f);
    const size_t none = s.At();
    s.Run(0.2f);
    Check(Peak(s.out, 2 * none) == 0, "stale: no blade at all, silence");
    s.haveBlade = true;
    s.Run(0.5f);
    s.playing = false;
    s.Run(0.2f);
    const size_t menu = s.At();
    s.Run(0.5f);
    Check(Peak(s.out, 2 * menu) == 0, "menu: silence");
    const size_t felt = s.given.size();
    s.b.swings += 3;
    s.b.hits += 2;
    s.Run(0.2f);
    Check(s.given.size() == felt, "menu: nothing in the hand either");
    s.playing = true;
    s.Run(0.05f);
    Check(!s.sword.Voices().Busy(), "menu: what was counted meanwhile is not played after it");
}

int Count(const blade::Heard& h, blade::synth::Cue c) {
    int n = 0;
    for (int i = 0; i < h.count; ++i) n += h.one[i].cue == c;
    return n;
}

void TestBladeWatch() {
    using blade::Off;
    using Cue = blade::synth::Cue;
    blade::Blade b;
    b.there = true;
    b.swings = 40;
    b.hits = 7;
    b.on = true;
    b.lit = 1;
    uint64_t now = 5000;
    blade::BladeWatch w;
    uint32_t refused = 3;
    auto step = [&](bool playing = true) {
        now += 10;
        b.tickMs = now;
        return w.Step(&b, refused, now, playing);
    };
    blade::Heard h = step();
    Check(h.count == 0 && h.hum.alive && h.hum.lit == 1, "watch: a late start hears the hum and nothing old");
    ++b.swings;
    h = step();
    Check(h.count == 1 && Count(h, Cue::Swing) == 1 && step().count == 0, "watch: a swing, once");
    ++b.swings;
    b.stab = true;
    h = step();
    Check(h.count == 1 && Count(h, Cue::Stab) == 1 && step().count == 0, "watch: a stab has a sound of its own, once");
    b.stab = false;
    b.hits += 3;
    b.swing = 0.8f;
    h = step();
    Check(h.count == 1 && Count(h, Cue::Hit) == 1 && h.hum.burn == 1 && step().count == 0, "watch: three hits in one frame are one cut");
    for (int i = 0; i < 50; ++i) step();
    Check(step().hum.burn == 0, "watch: the burn ends");
    // Held in an enemy, a hit every 60 ms: one cut, then it burns.
    b.swing = 0.05f;
    int cuts = 0;
    bool burns = true;
    for (int i = 0; i < 120; ++i) {
        if (i % 6 == 0) ++b.hits;
        h = step();
        cuts += Count(h, Cue::Hit);
        burns = burns && h.hum.burn == 1;
    }
    Check(cuts == 1 && burns, "watch: a blade held in something burns, it does not cut again and again");
    b.on = false;
    b.why = Off::Toggle;
    h = step();
    Check(h.count == 1 && Count(h, Cue::Out) == 1 && step().count == 0, "watch: out, once");
    ++refused;
    h = step();
    Check(h.count == 1 && Count(h, Cue::Refused) == 1, "watch: refused, told by the hand's event");
    b.why = Off::NoEnergy;  // the same refusal, a frame later in the Blade
    Check(step().count == 0, "... and not a second time from the Blade");
    for (int i = 0; i < 30; ++i) step();
    ++refused;
    Check(Count(step(), Cue::Refused) == 1, "watch: refused again, heard again");
    b.on = true;
    b.why = Off::None;
    h = step();
    Check(h.count == 1 && Count(h, Cue::Ignite) == 1, "watch: lit, once");
    b.on = false;
    b.why = Off::NotInPlay;
    Check(step().count == 0, "watch: a menu puts it out without a sound");
    b.on = true;
    step();
    b.on = false;
    b.why = Off::NoEnergy;
    h = step();
    Check(h.count == 1 && Count(h, Cue::Out) == 1, "watch: out of energy, it goes out (no click on top)");
    // Away for two seconds, with everything counted on.
    now += 2000;
    b.swings += 5;
    ++b.hits;
    b.on = true;
    Check(step().count == 0, "watch: away for two seconds, nothing of it is played");
    // One missed frame, 60 ms: what happened in it is heard.
    now += 60;
    ++b.swings;
    Check(Count(step(), Cue::Swing) == 1, "watch: a missed frame loses nothing");
    b.lit = std::nanf("");
    b.swing = std::nanf("");
    b.tipSpeed = 1e9f;
    h = step();
    Check(h.hum.lit == 0 && h.hum.swing >= 0 && h.hum.swing <= 1, "watch: a number that is none is nothing");
    // At 200 m/s of boost the world's places rush by; the sound looks at none of them.
    b.lit = 1;
    b.swing = b.tipSpeed = 0;
    step();
    b.root.x += 20;
    b.tip.x += 20;
    h = step();
    Check(h.count == 0 && h.hum.swing == 0, "watch: a boost at 200 m/s is no swing");
}

void TestLowEnergy() {
    auto dips = [](float share) {
        Scene s;
        s.haveCarry = false;
        s.b.energyShare = share;
        s.Light();
        s.Run(1.5f);
        const size_t from = s.At();
        s.Run(6);
        const Pcm l = Ear(s.out, 0);
        const double whole = Rms(l, from);
        int n = 0;
        bool low = false;
        for (size_t i = from; i + 960 < l.size(); i += 480) {
            const bool now = Rms(l, i, i + 960) < 0.40 * whole;
            n += now && !low;
            low = now;
        }
        return n;
    };
    const int full = dips(1), unread = dips(-1), some = dips(0.10f), nearly = dips(0.01f);
    std::printf("      the hum drops out in 6 s: %d times at full energy, %d not read, %d at 10%%, %d at 1%%\n", full, unread, some, nearly);
    Check(full == 0 && unread == 0, "energy: enough, or not read: it hums on");
    Check(some >= 4 && nearly > some, "energy: under 15% it stutters, more the less there is");
}

void TestCarry() {
    using carry::Event;
    using carry::Place;
    using Cue = carry::synth::Cue;
    uint64_t now = 9000;
    carry::Carry c;
    c.events = 12;
    c.event = Event::Stowed;
    carry::CarryWatch w;
    auto step = [&](bool playing = true) {
        now += 10;
        c.tickMs = now;
        return w.Step(&c, now, playing);
    };
    auto tell = [&](Event e, uint8_t weapon) { By(&c, e, weapon); };
    Check(step().count == 0, "holsters: a late start plays nothing old");
    // As the hands publish it: the place changes, the weapon flies 0.2 s, the event as it arrives.
    c.weapon[0] = {Place::Holster, 0, 0.0f};
    carry::Heard h = step();
    Check(h.count == 1 && h.Count(Cue::Pull) == 1 && !h.felt, "holsters: on its way to the back, the magnet is heard");
    int more = 0;
    for (int i = 1; i < 20; ++i) {
        c.weapon[0].way = 0.05f * static_cast<float>(i);
        more += step().count;
    }
    c.weapon[0].way = 1;
    tell(Event::Stowed, 0);
    h = step();
    Check(more == 0 && h.count == 1 && h.Count(Cue::Seat) == 1 && h.endPull && h.felt && h.hand == 0, "holsters: it arrives: one clunk, felt");
    Check(step().count == 0, "... once");
    // The other way.
    c.weapon[0] = {Place::Hand, 0, 0.0f};
    h = step();
    Check(h.count == 1 && h.Count(Cue::Release) == 1, "holsters: drawn: the clamps let go");
    for (int i = 0; i < 19; ++i) more += step().count;
    c.weapon[0].way = 1;
    tell(Event::Drawn, 0);
    h = step();
    Check(more == 0 && h.count == 1 && h.Count(Cue::Arrive) == 1 && !h.one[0].holster && h.felt, "holsters: it locks into the hand");
    // Without a way at all.
    c.weapon[1] = {Place::Holster, 1, 1.0f};
    tell(Event::Stowed, 1);
    h = step();
    Check(h.count == 1 && h.Count(Cue::Seat) == 1, "holsters: at once: one clunk");
    now += 300;
    c.weapon[1] = {Place::Hand, 1, 1.0f};
    tell(Event::Drawn, 1);
    h = step();
    Check(h.count == 1 && h.Count(Cue::Release) == 1, "holsters: drawn at once: the whole sound, once");
    // Told early.
    c.weapon[1] = {Place::Holster, 1, 0.0f};
    tell(Event::Stowed, 1);
    h = step();
    Check(h.Count(Cue::Seat) == 0 && !h.felt, "holsters: told early, the clunk waits for the weapon");
    c.weapon[1].way = 1;
    h = step();
    Check(h.count == 1 && h.Count(Cue::Seat) == 1 && h.felt, "... and comes with it");
    // Turned back half-way.
    c.weapon[0] = {Place::Holster, 0, 0.0f};
    step();
    c.weapon[0] = {Place::Hand, 0, 0.5f};
    h = step();
    Check(h.endPull && h.Count(Cue::Release) == 1 && h.Count(Cue::Seat) == 0, "holsters: turned back, the magnet stops, no clunk");
    // A hand at the edge of a holster's reach.
    int near = 0;
    for (int i = 0; i < 100; ++i) {
        if (i % 5 == 0) tell(Event::Near, 1);
        near += step().Count(Cue::Near);
    }
    Check(near == 2, "holsters: a hand at the edge ticks twice a second at most");
    tell(Event::Refused, 0);
    h = step();
    Check(h.count == 1 && h.Count(Cue::Refused) == 1 && h.felt, "holsters: refused");
    step(false);
    tell(Event::Stowed, 0);
    Check(step(false).count == 0 && step().count == 0, "holsters: nothing in a menu, nor after it");
    c.tickMs = now - 400;
    tell(Event::Drawn, 0);
    Check(w.Step(&c, now, true).count == 0, "holsters: an old value says nothing");
}

void TestTogether() {
    // Both holsters, a blade lit, swinging and cutting, ten sounds and more on top of each other.
    Scene s;
    s.holsterWords.volume = s.swordWords.volume = 2;
    s.Light();
    for (int round = 0; round < 6; ++round) {
        s.Go(1, round & 1 ? carry::Place::Hand : carry::Place::Holster, round & 1 ? carry::Event::Drawn : carry::Event::Stowed, 0.05f);
        s.Tell(carry::Event::Refused, 0);
        s.Stroke(0, round & 1 ? -1.0f : 1.0f, 1, true, 0.2f);
        ++s.b.hits;
        s.Run(0.03f);
    }
    s.Run(0.5f);
    std::printf("      all at once at twice the volume: peak %.1f dBFS\n", Db(Peak(s.out)));
    Check(Peak(s.out) <= 0.7001f, "together: never over -3 dBFS, nothing clips");
    s.PutOut(blade::Off::Toggle);
    s.Run(2.5f);
    Check(!s.busy && Peak(s.out, s.out.size() - 960) == 0, "together: then it is quiet, and the output can stop");

    Scene one;
    one.Light();
    one.Run(1);
    const size_t a = one.At();
    one.Stroke(0, 1, 1, false);
    one.Run(0.4f);
    const size_t b = one.At();
    one.Stroke(0, -1, 1, true);
    one.Run(0.8f);
    const double swing = Rms(Ear(one.out, 0), a, b), cut = Rms(Ear(one.out, 0), b, b + (b - a));
    std::printf("      a full swing %.1f dBFS (peak %.1f), one that cuts %.1f (peak %.1f)\n", Db(swing), Db(Peak(one.out, 2 * a, 2 * b)), Db(cut),
                Db(Peak(one.out, 2 * b)));
    Check(cut > 1.41 * swing, "together: a cut is 3 dB and more over a swing");
    // From left to right it goes from ear to ear.
    const Pcm l = Ear(one.out, 0), r = Ear(one.out, 1);
    const size_t quarter = 34 * 480 / 3;
    Check(Energy(l, a, a + quarter) > Energy(r, a, a + quarter) && Energy(r, a + 2 * quarter, a + 3 * quarter) > Energy(l, a + 2 * quarter, a + 3 * quarter),
          "together: a stroke to the right goes from the left ear to the right");
}

void TestFeel() {
    std::string bounds, over;
    auto look = [&](const rv::reload::Pattern& p, const char* who) {
        float end = -1;
        for (int i = 0; i < p.count; ++i) {
            const rv::reload::Pulse& one = p.pulses[i];
            if (one.ms < 10 || one.ms > 300 || !(one.strength > 0) || one.strength > 1) bounds += std::string(who) + "; ";
            if (one.atMs < end) over += std::string(who) + "; ";
            end = one.atMs + one.ms;
        }
    };
    int felt = 0;
    for (int e = 1; e <= static_cast<int>(carry::Event::Refused); ++e) {
        const auto p = carry::FeelOf(static_cast<carry::Event>(e));
        felt += p.count > 0;
        look(p, "a holster");
    }
    for (int c = 0; c < blade::synth::kCues; ++c) look(blade::FeelOf(static_cast<blade::synth::Cue>(c)), blade::synth::Name(static_cast<blade::synth::Cue>(c)));
    Check(felt == 4, "feel: every holster event is felt");
    CheckAll(bounds, "feel: each pulse 10 to 300 ms, its strength in 0..1");
    CheckAll(over, "feel: no two of a pattern overlap");

    Scene s;
    s.Light();
    s.Run(1);
    s.given.clear();
    s.Run(1);
    float rest = 0;
    bool left = true, steady = true;
    uint64_t last = 0;
    for (const Given& g : s.given) {
        rest = std::max(rest, g.strength);
        left = left && g.hand == 0;
        if (last && g.ms - last > static_cast<uint64_t>(g.forMs)) steady = false;
        last = g.ms;
    }
    Check(!s.given.empty() && left && steady && rest > 0.03f && rest < 0.09f, "feel: a lit blade hums in its hand, lightly, without gaps");
    s.given.clear();
    s.Stroke(0, 1, 1, false);
    float swung = 0, kick = 0;
    for (const Given& g : s.given) (g.forMs == 45 ? kick : swung) = std::max(g.forMs == 45 ? kick : swung, g.strength);
    Check(swung > 4 * rest && swung < 0.6f, "feel: it grows with the swing");
    Check(kick > 0.6f, "feel: a swing that counts kicks");
    s.given.clear();
    s.Stroke(0, -1, 1, true);
    float hit = 0;
    for (const Given& g : s.given) hit = std::max(hit, g.strength);
    Check(hit > 0.95f, "feel: a hit kicks");
    float other = 0;
    for (const Given& g : s.given)
        if (g.hand == 1) other = std::max(other, g.strength);
    Check(other > 0.5f && other < hit, "feel: ... and the other hand gets its share");
    // Carried to the enemy: both hands, and more the nearer it comes. Then nothing is left of it.
    auto most = [&](int hand) {
        float m = 0;
        for (const Given& g : s.given)
            if (g.hand == hand) m = std::max(m, g.strength);
        return m;
    };
    s.Run(1);
    s.given.clear();
    s.ride.pull = 0.1f;
    s.Run(0.15f);
    const float early = most(1);
    s.given.clear();
    s.ride.pull = 1.0f;
    s.Run(0.15f);
    Check(early > 0.3f && most(1) > early + 0.3f && most(0) > early + 0.3f, "feel: the pull grows in both hands");
    s.ride.pull = -1;
    s.Run(0.2f);
    s.given.clear();
    s.Run(0.5f);
    Check(most(1) == 0, "feel: there: the other hand is still");
    // The assault boost: a kick, then a low rumble in both; none in a menu, none with its word at 0.
    s.ride.boost = true;
    s.Run(0.05f);
    Check(most(0) > 0.7f && most(1) > 0.7f, "feel: the assault boost kicks both hands");
    s.Run(0.5f);
    s.given.clear();
    s.Run(1);
    Check(most(1) > 0.08f && most(1) < 0.2f, "feel: ... and rumbles low");
    s.playing = false;
    s.given.clear();
    s.Run(0.5f);
    Check(s.given.empty(), "feel: a menu: nothing");
    s.ride.boost = false;
    s.playing = true;
    s.Run(0.5f);
    s.swordWords.hapticsBoost = 0;
    s.ride.boost = true;
    s.given.clear();
    s.Run(0.5f);
    Check(most(1) == 0, "feel: haptics_boost 0: no rumble");
    s.ride.boost = false;
    s.swordWords.hapticsBoost = 1;
    // A kill rolls on for longer than a hit.
    auto lasts = [&](bool kill) {
        s.Run(1);
        s.given.clear();
        s.killed = kill;
        const uint64_t from = s.now;
        ++s.b.hits;
        s.Run(1.2f);
        s.killed = false;
        uint64_t end = from;
        for (const Given& g : s.given)
            if (g.hand == 0 && g.forMs != sound::Hands::kHumMs) end = std::max(end, g.ms + static_cast<uint64_t>(g.forMs));
        return end - from;
    };
    const uint64_t cut = lasts(false), kill = lasts(true);
    Check(cut > 400 && kill > cut + 300, "feel: a kill rolls on");
    // What the parts say to each other, and that it is over by itself.
    blade::ride::Pull(0.5f, 1000);
    blade::ride::Boost(true, 1000);
    const blade::ride::Now a = blade::ride::Latest(1050), gone = blade::ride::Latest(1200);
    Check(std::fabs(a.pull - 0.5f) < 0.002f && a.boost && gone.pull < 0 && !gone.boost, "feel: the pull and the boost are told, and forgotten");
    blade::ride::Boost(false, 1210);
    blade::ride::Pull(NAN, 0xFFFFFFF0u);
    Check(blade::ride::Latest(0x10).pull == 0 && !blade::ride::Latest(1211).boost, "... over the clock's edge as well");
    // The other hand, at once.
    s.given.clear();
    s.Go(1, carry::Place::Holster, carry::Event::Stowed);
    s.Run(0.2f);
    float right = 0;
    int hums = 0;
    for (const Given& g : s.given) {
        if (g.hand == 1) right = std::max(right, g.strength);
        else ++hums;
    }
    Check(right > 0.95f && hums > 5, "feel: the right hand stows while the left one hums");
    // A reload's own vibration in the blade's hand: the hum waits.
    s.given.clear();
    s.hands.Hold(0, s.now + 500);
    auto inLeft = [&] {
        int n = 0;
        for (const Given& g : s.given) n += g.hand == 0;
        return n;
    };
    s.Run(0.45f);
    Check(inLeft() == 0, "feel: while a reload has the hand, the hum waits");
    s.Run(0.2f);
    Check(inLeft() > 0, "... and comes back");
    s.PutOut(blade::Off::Toggle);
    s.Run(1);
    s.given.clear();
    s.Run(1);
    Check(s.given.empty(), "feel: the blade is out, the hand is still");
    s.swordWords.haptics = 0;
    s.Light();
    s.Run(0.3f);
    Check(s.given.empty(), "feel: haptics 0: nothing");
}

void TestWords() {
    std::string errors;
    blade::SoundConfig b = blade::ParseSound("\xEF\xBB\xBF# the blade\r\non\r\nlength 12\r\nVolume 0.5 # quieter\r\nvolume_hum 0\r\nhaptics 1.5\r\nsound on\r\n", &errors);
    Check(b.sound && b.volume == 0.5f && b.hum == 0 && b.swing == 1 && b.haptics == 1.5f && errors.empty(), "words: the blade's, among the others'");
    carry::SoundConfig c = carry::ParseSound("holsters on\nsound off\nvolume_stow 2\nzone_size 26", &errors);
    Check(!c.sound && c.stow == 2 && c.volume == 1 && errors.empty(), "words: the holsters'");
    c = carry::ParseSound("volume 3\nsound loud\nvolume_near\nvolume_draw nan", &errors);
    Check(c.sound && c.volume == 1 && c.near_ == 1 && c.draw == 1 && errors.find("line 1:") != std::string::npos && errors.find("line 2:") != std::string::npos &&
              errors.find("line 3:") != std::string::npos && errors.find("line 4:") != std::string::npos,
          "words: what cannot be read is said, and the default stays");
    c = carry::ParseSound("", &errors);
    Check(c.sound && c.volume == 1 && errors.empty(), "words: none: on");
    // Off: silent, and the hand still feels.
    Scene s;
    s.haveCarry = false;
    s.swordWords.sound = false;
    s.Light();
    s.Run(0.5f);
    Check(!s.busy && Rms(s.out, s.out.size() - 9600) < 1e-3 && !s.given.empty(), "words: sound off: silent, still felt");
}

// The recorded sounds in place of the made ones: a weapon stowed and drawn, each one sound and one pattern.
void TestRecorded() {
    sound::Pack pack;
    for (const auto clip : {sound::Clip::Stow, sound::Clip::Draw}) {
        Pcm& p = pack.pcm[static_cast<int>(clip)][0];
        p.resize(static_cast<size_t>(rv::sound::synth::kRate) * 3 / 10);
        const double hz = clip == sound::Clip::Stow ? 500 : 2000;
        for (size_t i = 0; i < p.size(); ++i) p[i] = 0.3f * static_cast<float>(std::sin(6.283185307 * hz * static_cast<double>(i) / rv::sound::synth::kRate));
        pack.takes[static_cast<int>(clip)] = 1;
    }
    auto fly = [](Scene* s, carry::Place to, uint8_t side, bool event) {
        carry::Weapon& w = s->c.weapon[1];
        w.from = w.side;
        w.place = to;
        w.side = side;
        for (int i = 0; i < 20; ++i) {
            w.way = static_cast<float>(i) / 20;
            s->Turn();
        }
        w.way = 1;
        if (event) By(&s->c, to == carry::Place::Holster ? carry::Event::Stowed : carry::Event::Drawn, 1);
        s->Turn();
    };
    for (const bool there : {true, false}) {
        Scene s;
        const sound::Pack none;
        s.pack = there ? &pack : &none;
        s.Run(0.2f);
        const size_t before = s.out.size();
        fly(&s, carry::Place::Holster, 1, true);
        const size_t home = s.out.size() - 2 * 480;
        const size_t felt = s.given.size();
        s.Run(0.6f);
        const std::string who = there ? "recorded: " : "no pack: ";
        Check(Rms(s.out, before, home) < 1e-5, (who + "on its way to the holster a weapon is silent").c_str());
        Check((Rms(s.out, home, home + 2 * 9600) > 0.02) == there, (who + (there ? "in it, the clamp" : "silent in it too")).c_str());
        Check(felt == 1 && s.given.size() == 6 && s.given[0].hand == 1 && s.given[2].strength == 1.0f && s.given[2].ms - s.given[0].ms >= 90 && s.given[2].ms - s.given[0].ms <= 110,
              (who + "the hand feels the clamp's blows, the hard one a tenth of a second in").c_str());
        s.given.clear();
        const size_t draw = s.out.size();
        const uint64_t began = s.now;
        fly(&s, carry::Place::Hand, 1, true);
        s.Run(0.6f);
        Check((Rms(s.out, draw, draw + 2 * 4800) > 0.02) == there, (who + (there ? "drawn, it is heard as it leaves" : "silent as it is drawn")).c_str());
        Check(s.given.size() == 4 && s.given[0].ms - began <= 20 && s.given[0].hand == 1, (who + "and felt then, once").c_str());
        Check(Rms(s.out, s.out.size() - 2 * 4800) < 1e-5 && !s.busy, (who + "then it is still").c_str());
    }
    // Without any way there is nothing to be heard leaving: the draw is one step.
    Scene s;
    s.pack = &pack;
    s.c.weapon[1] = {carry::Place::Holster, 1, 1.0f};
    s.Run(0.2f);
    s.c.weapon[1] = {carry::Place::Hand, 1, 1.0f};
    By(&s.c, carry::Event::Drawn, 1);
    const size_t at = s.out.size();
    s.Run(0.5f);
    Check(Rms(s.out, at, at + 2 * 4800) > 0.02 && s.given.size() == 4, "recorded: a draw without a way: heard and felt once");
    // The hand near a holster is still the made tick.
    s.out.clear();
    s.given.clear();
    By(&s.c, carry::Event::Near, 1);
    s.Run(0.3f);
    Check(Rms(s.out) > 1e-4 && s.given.size() == 1, "recorded: a hand near a holster ticks as before");
    std::string errors;
    carry::SoundConfig c = carry::ParseSound("sound made", &errors);
    Check(c.sound && c.made && errors.empty(), "words: the holsters' made set");
    c = carry::ParseSound("sound made\nsound on", &errors);
    Check(c.sound && !c.made && !carry::ParseSound("", &errors).made, "... the recorded one is the default");
    blade::ParseSound("sound made", &errors);
    Check(!errors.empty(), "... the blade has only one set");
}

void TestCost() {
    Scene s;
    s.Light();
    s.b.swing = 0.7f;
    s.b.energyShare = 0.1f;
    const auto began = std::chrono::steady_clock::now();
    for (int i = 0; i < 1000; ++i) {
        if (i % 25 == 0) ++s.b.hits, ++s.b.swings;
        s.Turn();
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    std::printf("      ten seconds of fighting take %.0f ms of one core (%.1f%%)\n", ms, ms / 100);
    Check(ms < 1500, "cost: a small part of one core");
}

// ---- The preview ------------------------------------------------------------------------------------------------------

bool Save(const std::string& folder, const std::string& name, const Pcm& s, int channels) {
    const std::string bytes = sound::synth::Wav(s, channels), path = folder + "/" + name + ".wav";
    FILE* f = std::fopen(path.c_str(), "wb");
    const bool ok = f && std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
    if (f) std::fclose(f);
    if (!ok) {
        std::printf("FAIL: could not write %s\n", path.c_str());
        ++g_failures;
    }
    return ok;
}

void Preview(const std::string& folder) {
    std::string rows;
    int files = 0;
    auto row = [&](const std::string& title, const std::string& what, const std::vector<std::string>& names) {
        rows += "<section><h3>" + title + "</h3><p>" + what + "</p>";
        for (const std::string& n : names) rows += "<audio controls preload=\"none\" src=\"" + n + ".wav\"></audio>";
        rows += "</section>\n";
        files += static_cast<int>(names.size());
    };
    auto scene = [&](const std::string& name, const std::string& title, const std::string& what, void (*play)(Scene*)) {
        Scene s;
        s.Run(0.1f);
        play(&s);
        Save(folder, name, s.out, 2);
        row(title, what, {name});
    };
    rows += "<h2>As it plays in the headset (use headphones)</h2>\n";
    scene("scene_blade", "The blade, from on to off", "Lit, at rest, a slow sweep, three hard strokes left and right, two that cut, then off.", [](Scene* s) {
        s->Run(0.2f);
        s->Light();
        s->Run(1.8f);
        s->Stroke(0, 1, 0.30f, false, 0.7f);
        s->Run(0.5f);
        s->Stroke(0, -1, 0.8f, false);
        s->Run(0.15f);
        s->Stroke(0, 1, 1, false);
        s->Run(0.15f);
        s->Stroke(0, -1, 1, false);
        s->Run(0.6f);
        s->Stroke(0, 1, 0.8f, true);
        s->Run(0.5f);
        s->Stroke(0, -1, 1, true);
        s->Run(1.6f);
        s->PutOut(blade::Off::Toggle);
        s->Run(1.2f);
    });
    scene("scene_burn", "Held in something", "A cut, then the blade stays in and burns for a second and a half.", [](Scene* s) {
        s->Light();
        s->Run(0.8f);
        s->Stroke(0, 1, 0.7f, true);
        for (int i = 0; i < 150; ++i) {
            if (i % 6 == 0) ++s->b.hits;
            s->Turn();
        }
        s->Run(1.2f);
        s->PutOut(blade::Off::Toggle);
        s->Run(1);
    });
    scene("scene_energy", "The energy runs out", "From 15 percent down to nothing: it stutters, dies, and two tries to light it are refused.", [](Scene* s) {
        s->b.energyShare = 0.2f;
        s->Light();
        for (int i = 0; i < 500; ++i) {
            s->b.energyShare = 0.2f * (1 - static_cast<float>(i) / 500);
            s->Turn();
        }
        s->PutOut(blade::Off::NoEnergy);
        s->Run(1.2f);
        ++s->refused;
        s->Run(0.5f);
        ++s->refused;
        s->Run(0.6f);
    });
    scene("scene_past", "Past the head", "The beam sweeps slowly past the face, there and back: it bends.", [](Scene* s) {
        s->Light();
        s->Run(1);
        for (int i = 0; i < 260; ++i) {
            const float x = std::cos(kPi * static_cast<float>(i) / 65.0f);
            s->where.handPose[0].p = {-0.55f * x, 1.45f, -0.22f};
            s->where.handPose[0].q = {std::sin(0.6f), 0, 0, std::cos(0.6f)};  // pointing up
            s->b.swing = 0.25f * std::fabs(std::sin(kPi * static_cast<float>(i) / 65.0f));
            s->Turn();
        }
        s->b.swing = 0;
        s->Run(0.5f);
        s->PutOut(blade::Off::Toggle);
        s->Run(1);
    });
    scene("scene_holsters", "Both holsters", "The left hand comes near and stows, then the right; both are drawn again; the last try is refused.", [](Scene* s) {
        s->haveBlade = false;
        s->Run(0.2f);
        s->Tell(carry::Event::Near, 0);
        s->Run(0.5f);
        s->Go(0, carry::Place::Holster, carry::Event::Stowed);
        s->Run(1.6f);
        s->Tell(carry::Event::Near, 1);
        s->Run(0.4f);
        s->Go(1, carry::Place::Holster, carry::Event::Stowed);
        s->Run(1.8f);
        s->Go(0, carry::Place::Hand, carry::Event::Drawn);
        s->Run(1.2f);
        s->Go(1, carry::Place::Hand, carry::Event::Drawn);
        s->Run(1.4f);
        s->Tell(carry::Event::Refused, 1);
        s->Run(0.8f);
    });
    auto each = [&](const std::string& prefix, const std::string& name, const std::string& title, const std::string& what, const Pcm (&takes)[3]) {
        std::vector<std::string> names;
        for (int t = 0; t < 3; ++t) {
            names.push_back(prefix + name + "_" + std::to_string(t + 1));
            Save(folder, names.back(), takes[t], 1);
        }
        row(title, what, names);
    };
    rows += "<h2>The blade's sounds, one by one (three takes each)</h2>\n";
    const char* bladeWhat[] = {"Lit: a hard electric crack into a rising roar.", "A swing: the air torn open, over the hum's own swell.",
                               "A hit: the thump, the hissing cut, sparks raining off.", "Out: the roar falls, with a fizz.", "No energy: a dry click."};
    for (int c = 0; c < blade::synth::kCues; ++c) {
        const auto cue = static_cast<blade::synth::Cue>(c);
        const Pcm takes[3] = {blade::synth::Render(cue, 0), blade::synth::Render(cue, 1), blade::synth::Render(cue, 2)};
        each("blade_", blade::synth::Name(cue), blade::synth::Name(cue), bladeWhat[c], takes);
    }
    rows += "<h2>The holsters' sounds, one by one (three takes each)</h2>\n";
    const char* carryWhat[] = {"A hand comes near: a soft servo tick.", "The magnet takes the weapon to the back (cut short when it arrives).",
                               "It is in: clamp, clunk, the frame rings, the servo locks it.", "Drawn: the clamps let go, steel slides, a servo rises.",
                               "The weapon locks into the hand.", "Refused: a dull double knock."};
    for (int c = 0; c < carry::synth::kCues; ++c) {
        const auto cue = static_cast<carry::synth::Cue>(c);
        const Pcm takes[3] = {carry::synth::Render(cue, 0), carry::synth::Render(cue, 1), carry::synth::Render(cue, 2)};
        each("holster_", carry::synth::Name(cue), carry::synth::Name(cue), carryWhat[c], takes);
    }
    const std::string page =
        "<!DOCTYPE html>\n<html lang=\"en\">\n<meta charset=\"utf-8\">\n<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
        "<title>Holster and blade sounds</title>\n<style>\n"
        "  body { font: 16px/1.5 system-ui, sans-serif; max-width: 56rem; margin: 2rem auto; padding: 0 1rem; background: #14171a; color: #e6e3dc; }\n"
        "  h1 { font-size: 1.5rem; margin: 0; } h2 { font-size: 1.15rem; margin: 2rem 0 .5rem; } h3 { font-size: 1rem; margin: 0; text-transform: capitalize; }\n"
        "  p { color: #a9a69e; margin: 0 0 .5rem; } section { border-top: 1px solid #30353a; padding: .75rem 0; }\n"
        "  audio { height: 2.2rem; margin: 0 .5rem .25rem 0; max-width: 100%; }\n</style>\n"
        "<h1>Holster and energy blade sounds</h1>\n<p>All made by arithmetic in the mod, no recordings. The scenes are the mod's own mixer, "
        "with the left hand's blade moving as in the headset; nobody has heard them in the game yet.</p>\n" +
        rows + "</html>\n";
    FILE* f = std::fopen((folder + "/index.html").c_str(), "wb");
    if (!f || std::fwrite(page.data(), 1, page.size(), f) != page.size()) ++g_failures;
    if (f) std::fclose(f);
    std::printf("%d files and index.html written to %s\n", files, folder.c_str());
}

}  // namespace

int main(int argc, char** argv) {
    std::printf("--- the holsters' sounds\n");
    TestMade<carry::synth::Cue, carry::synth::kCues, carry::synth::kTakes>("holsters", carry::synth::Render, carry::synth::PeakOf,
                                                                           [](carry::synth::Cue c) { return carry::synth::Name(c); });
    std::printf("--- the blade's sounds\n");
    TestMade<blade::synth::Cue, blade::synth::kCues, blade::synth::kTakes>("blade", blade::synth::Render, blade::synth::PeakOf,
                                                                           [](blade::synth::Cue c) { return blade::synth::Name(c); });
    TestPlace();
    TestLimiter();
    TestCarry();
    TestBladeWatch();
    TestHum();
    TestClicks();
    TestStale();
    TestLowEnergy();
    TestTogether();
    TestFeel();
    TestWords();
    TestRecorded();
    TestCost();
    if (argc == 3 && std::strcmp(argv[1], "--preview") == 0) Preview(argv[2]);
    std::printf("carry_sound_selftest: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
