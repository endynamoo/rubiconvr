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

#include "reload/ReloadConfig.h"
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

// How loud its loudest tenth of a second is on a headset's speakers, which play little under 150 Hz.
double Loudest(const Pcm& s) {
    const Pcm low = Under(s, 150);
    const size_t n = synth::kRate / 10;
    double sum = 0, most = 0;
    std::vector<double> e(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        const double v = static_cast<double>(s[i]) - low[i];
        sum += e[i] = v * v;
        if (i >= n) sum -= e[i - n];
        most = std::max(most, sum);
    }
    return most;
}
const Pcm& Of(Event e, int w, int t) { return g_all[static_cast<int>(e)][w][t]; }

// The spectrum: the energy in each of the FFT's 65536 bins (a radix-2 transform, Cooley and Tukey 1965).
std::vector<double> Spectrum(const Pcm& s) {
    constexpr size_t kN = 1u << 16;
    std::vector<double> re(kN), im(kN);
    for (size_t i = 0, j = 0; i < kN; ++i) {
        if (i < s.size()) re[j] = s[i];
        size_t bit = kN >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j |= bit;
    }
    for (size_t len = 2; len <= kN; len <<= 1) {
        const double turn = -synth::kTwoPi / static_cast<double>(len), wr = std::cos(turn), wi = std::sin(turn);
        for (size_t i = 0; i < kN; i += len) {
            double cr = 1, ci = 0;
            for (size_t k = i; k < i + len / 2; ++k) {
                const size_t m = k + len / 2;
                const double tr = re[m] * cr - im[m] * ci, ti = re[m] * ci + im[m] * cr;
                re[m] = re[k] - tr;
                im[m] = im[k] - ti;
                re[k] += tr;
                im[k] += ti;
                const double next = cr * wr - ci * wi;
                ci = cr * wi + ci * wr;
                cr = next;
            }
        }
    }
    std::vector<double> e(kN / 2);
    for (size_t i = 0; i < e.size(); ++i) e[i] = re[i] * re[i] + im[i] * im[i];
    return e;
}
double Share(const std::vector<double>& e, double from, double to) {
    double in = 0, all = 0;
    for (size_t i = 0; i < e.size(); ++i) {
        const double hz = static_cast<double>(i) * synth::kRate / (2.0 * static_cast<double>(e.size()));
        all += e[i];
        if (hz >= from && hz < to) in += e[i];
    }
    return in / all;
}
// How much of it is one tone: the most within 4 % of any frequency.
double Tone(const std::vector<double>& e) {
    std::vector<double> sum(e.size() + 1);
    for (size_t i = 0; i < e.size(); ++i) sum[i + 1] = sum[i] + e[i];
    double most = 0;
    for (size_t i = 100; i < e.size() * 24 / 25; ++i) most = std::max(most, sum[i + i / 25] - sum[i - i / 25]);
    return most / sum.back();
}
// How long until it stays 40 dB under its loudest millisecond, ms.
double Lasts(const Pcm& s) {
    std::vector<double> e;
    for (size_t i = 0; i < s.size(); i += 48) e.push_back(Energy(s, static_cast<double>(i) / synth::kRate, static_cast<double>(i + 48) / synth::kRate));
    const double most = *std::max_element(e.begin(), e.end());
    size_t last = 0;
    for (size_t i = 0; i < e.size(); ++i) {
        if (e[i] > 1e-4 * most) last = i;
    }
    return static_cast<double>(last + 1);
}
// From a twentieth of its peak to half of it, ms.
double Rise(const Pcm& s) {
    const float peak = Peak(s);
    size_t from = 0, to = 0;
    while (from < s.size() && std::fabs(s[from]) < 0.05f * peak) ++from;
    while (to < s.size() && std::fabs(s[to]) < 0.5f * peak) ++to;
    return static_cast<double>(to - from) * 1000 / synth::kRate;
}

// The owner, 2026-12-22, of the first set: "more metal clunks ... click, click, click instead of boom, boom, boom". So:
// no boom under anything, steel's own range, and short. The limits are on every weight and take.
void TestSteel() {
    // The longest each may last (ms, medium), 40 dB down; a dry click's is its own check.
    auto longest = [](Event e) {
        switch (e) {
            case Event::Perfect:
            case Event::PerfectEnd: return 700.0;  // the ring
            case Event::Dropped: return 720.0;     // three bounces
            case Event::OldOut:
            case Event::MagnetOn: return 500.0;    // the way out; the ticks up to the lock
            case Event::StillOpen: return 180.0;
            case Event::PartTouched: return 40.0;
            default: return 420.0;
        }
    };
    std::string boom, range, drags, click, soft, twice, tone;
    for (int e = 1; e < kEvents; ++e) {
        const Event v = static_cast<Event>(e);
        double under = 0, most = 0, bright = 0, lasts = 0;
        for (int w = 0; w < kWeights; ++w) {
            for (int t = 0; t < synth::kTakes; ++t) {
                const Pcm& s = Of(v, w, t);
                const std::string who = Which(e, w, t) + "; ";
                const std::vector<double> f = Spectrum(s);
                const double low = Share(f, 0, 150), steel = Share(f, 300, 5000), high = Share(f, 1500, 24000), ms = Lasts(s) / Stretch(static_cast<Weight>(w));
                under = std::max(under, Share(f, 0, 200));
                most = std::max(most, low);
                bright += high / (kWeights * synth::kTakes);
                lasts = std::max(lasts, ms);
                if (low > 0.10) boom += who;
                if (ms > longest(v)) drags += who;
                if (v == Event::DryFire || v == Event::StillOpen || v == Event::PartTouched) {
                    if (Share(f, 0, 400) > 0.03 || (v == Event::DryFire && high < 0.5)) click += who;
                    if (Rise(s) >= 1) soft += who;
                } else {
                    if (steel < 0.6) range += who;
                    if (v != Event::MagnetOff && v != Event::NothingLeft && Tone(f) > 0.35) tone += who;  // those two are ticks
                }
                if (v == Event::DryFire && (ms > 40 || Energy(s, 0.015, 1) > 0.1 * Energy(s))) twice += who;
            }
        }
        std::printf("      %-14s under 200 Hz %4.1f%% at most, over 1.5 kHz %3.0f%%, 40 dB down in %3.0f ms at most\n", synth::Name(v), 100 * under, 100 * bright, lasts);
    }
    CheckAll(boom, "steel: no boom, under a tenth below 150 Hz");
    CheckAll(range, "steel: most of it from 300 Hz to 5 kHz");
    CheckAll(tone, "steel: a clunk is many tones, no single one of them a third of it");
    CheckAll(drags, "steel: short, none drags on");
    CheckAll(click, "a click has nothing under 400 Hz, a dry one half of it over 1.5 kHz");
    CheckAll(soft, "... and is there within a millisecond");
    CheckAll(twice, "a dry fire is ONE click, gone in 40 ms");
}

// The weapon's own parts: a sentence with its weight at the end.
void TestParts() {
    std::string order, slam, alone, bolt, stop, tick, blows, open;
    double least = 1e9, slams = 1e9;
    for (int w = 0; w < kWeights; ++w) {
        auto mean = [&](Event e) {
            double sum = 0;
            for (const Pcm& s : g_all[static_cast<int>(e)][w]) sum += Loudest(s);
            return sum / synth::kTakes;
        };
        const double shuts = mean(Event::PartShut);
        const std::string weight = std::string(synth::Name(static_cast<Weight>(w))) + "; ";
        if (shuts < mean(Event::Seated)) order += weight;
        if (mean(Event::PerfectEnd) < 1.15 * shuts || mean(Event::PerfectEnd) < 1.15 * mean(Event::HalfwaySlam)) slam += weight;
        for (int t = 0; t < synth::kTakes; ++t) {
            const std::string who = std::string(synth::Name(static_cast<Weight>(w))) + " " + std::to_string(t + 1) + "; ";
            const Pcm &half = Of(Event::Halfway, w, t), &shut = Of(Event::PartShut, w, t), &hard = Of(Event::HalfwaySlam, w, t),
                      &end = Of(Event::PerfectEnd, w, t), &up = Of(Event::PartUp, w, t), &touch = Of(Event::PartTouched, w, t),
                      &seat = Of(Event::Seated, w, t), &dry = Of(Event::DryFire, w, t), &knocks = Of(Event::StillOpen, w, t);
            least = std::min(least, Loudest(shut) / Loudest(half));
            slams = std::min(slams, Energy(end) / Energy(shut));
            if (Loudest(shut) < 1.6 * Loudest(half) || Energy(shut) < 1.4 * Energy(half)) order += who;
            if (Energy(end) < 1.15 * Energy(shut) || Loudest(hard) < Loudest(half) || end.size() <= shut.size()) slam += who;
            if (std::fabs(Alike(end, shut)) > 0.8 || std::fabs(Alike(end, Of(Event::Perfect, w, t))) > 0.8 || std::fabs(Alike(shut, seat)) > 0.8) alone += who;
            const double s = Stretch(static_cast<Weight>(w));
            // Where a seating has its bolt, a magazine that does not load the gun has none.
            if (Energy(half, 0.26 * s, 0.32 * s) > 0.05 * Energy(seat, 0.26 * s, 0.32 * s)) bolt += who;
            if (Energy(up, 0.110 * s, 0.140 * s) < 3 * Energy(up, 0.075 * s, 0.105 * s)) stop += who;
            for (int e = 1; e < kEvents; ++e) {
                if (e != static_cast<int>(Event::PartTouched) && Loudest(g_all[e][w][t]) < 3 * Loudest(touch)) tick += Which(e, w, t) + "; ";
            }
            // The second blow is the harder one: the bolt after the cover.
            if (Energy(shut, 0.100 * s, 0.140 * s) < 1.1 * Energy(shut, 0, 0.040 * s)) blows += who;
            // The same click, and then two knocks that a dry click has not.
            if (Energy(knocks, 0.070 * s, 0.170 * s) < 0.05 * Energy(knocks) || Energy(dry, 0.045 * s, 1) > 0.001 * Energy(dry)) open += who;
        }
    }
    std::printf("      part shut: at least %.2f times as strong as the magazine before it; after a slam %.2f times its own energy\n", least, slams);
    CheckAll(order, "parts: the magazine goes in quietly, the part shut is the end, no weaker than a seating without one");
    CheckAll(slam, "parts: slammed and struck shut: stronger and longer still");
    CheckAll(alone, "parts: no end to be mistaken for another");
    CheckAll(bolt, "parts: no bolt while a part is up");
    CheckAll(stop, "parts: one that springs up hits its stop");
    CheckAll(tick, "parts: the touch is the least of all sounds");
    CheckAll(blows, "parts: two blows, the second the harder");
    CheckAll(open, "parts: the trigger with a part up is no plain dry click");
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
                if (seconds < 0.04 || seconds > 1.05) length += who;
                const float want = synth::PeakOf(static_cast<Event>(e));
                const float least = e == static_cast<int>(Event::PartTouched) ? 0.15f : 0.3f;  // the touch is for the hand
                if (std::fabs(Peak(s) - want) > 0.001f || want > 0.9f || want < least) peak += who;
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
    CheckAll(length, "each between 0.04 and 1.05 s");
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
    // What ends a reload: the magazine, or the part shut after it; and either after a slam.
    auto last = [](Event e) { return e == Event::Seated || e == Event::PartShut || e == Event::Perfect || e == Event::PerfectEnd; };
    std::string best;
    for (int e = 1; e < kEvents; ++e) {
        if (!last(static_cast<Event>(e)) && Energy(g_all[e][1][0]) >= Energy(seat)) best += std::string(synth::Name(static_cast<Event>(e))) + "; ";
    }
    CheckAll(best, "seated is the strongest of them, but for what ends a reload as well");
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
    TestParts();
    TestSteel();
    const Pcm& pull = g_all[static_cast<int>(Event::MagnetOn)][1][0];
    Check(Energy(pull, 0.24, 0.32) > 3 * Energy(pull, 0.02, 0.10), "the magnet's ticks grow and come closer");
    Check(Energy(pull, 0.035, 0.052) < 0.05 * Energy(pull, 0, 0.017), "... with nothing between them: no hum");
    Check(Energy(pull, 0.34, 0.42) > Energy(pull, 0.24, 0.32), "... and lock with a clunk");
    const Pcm& off = g_all[static_cast<int>(Event::MagnetOff)][1][0];
    Check(Energy(off, 0.02, 0.12) > 3 * Energy(off, 0.22, 0.32), "letting go, it falls away");
}

Flow Said(Event e, int partsLeft = 0, bool perfect = false, int part = -1) {
    Flow f;
    f.event = e;
    f.hand = Arm::Left;
    f.eventWeapon = Arm::Right;
    f.partsLeft = partsLeft;
    f.perfect = perfect;
    f.part = part;
    f.byHand = e == Event::PartShut;
    return f;
}

void TestPartsFeel() {
    // How each is heard.
    Check(HeardAs(Said(Event::Seated, 1)) == Event::Halfway && HeardAs(Said(Event::Seated, 2, true)) == Event::HalfwaySlam &&
              HeardAs(Said(Event::Seated)) == Event::Seated && HeardAs(Said(Event::Seated, 0, true)) == Event::Perfect,
          "a magazine with a part still up is halfway, without one it is the end");
    Check(HeardAs(Said(Event::PartShut)) == Event::PartShut && HeardAs(Said(Event::PartShut, 0, true)) == Event::PerfectEnd &&
              HeardAs(Said(Event::PartShut, 1, true)) == Event::Halfway,
          "the last part shut is the end, perfect after a slam; one of several is halfway");
    Check(HeardAs(Said(Event::DryFire)) == Event::DryFire && HeardAs(Said(Event::DryFire, 0, false, 0)) == Event::StillOpen,
          "the trigger: nothing in it, or a part still up");
    Check(SideOf(Said(Event::PartUp)) == Arm::Right && SideOf(Said(Event::PartShut)) == Arm::Right && SideOf(Said(Event::DryFire)) == Arm::Right &&
              SideOf(Said(Event::PartTouched)) == Arm::Left && SideOf(Said(Event::Grabbed)) == Arm::Left,
          "a part is heard at its weapon, the touch at the hand");
    {
        Flow own = Said(Event::Seated, 2);
        own.own = true;
        own.eventWeapon = own.hand;
        Flow after = own;
        after.event = Event::PartShut;
        after.partsLeft = 0;
        PatternPlayer p[kArms];
        StartFeel(SensedOf(own, Ammo{}), own, 1, 10.0, p);
        StartFeel(SensedOf(after, Ammo{}), after, 1, 10.01, p);
        Check(SideOf(own) == Arm::Left && HeardAs(own) == Event::Seated && HeardAs(after) == Event::None && p[0].Busy(10.02),
              "the quick reload: one sound and one feel, and the parts that follow by themselves do not cut it off");
        Flow other = after;
        other.eventWeapon = Other(other.hand);
        Check(HeardAs(other) == Event::PartShut, "... the other gun's part, shut by itself meanwhile, is heard");
        // Let go before it was home, or lost: felt in that hand, and what ran there before it is over.
        std::string silent;
        for (const Event e : {Event::MagnetOff, Event::Dropped}) {
            Flow gone = own;
            gone.event = e;
            gone.partsLeft = 0;
            PatternPlayer q[kArms];
            StartFeel(SensedOf(Said(Event::MagnetOn), Ammo{}), Said(Event::MagnetOn), 1, 10.0, q);
            StartFeel(SensedOf(gone, Ammo{}), gone, 1, 10.01, q);
            Pulse first;
            const bool felt = q[0].Next(10.01, &first) && first.strength == FeelOf(e).magazine.pulses[0].strength;
            if (HeardAs(gone) != e || SideOf(gone) != Arm::Left || !felt) silent += std::string(synth::Name(e)) + "; ";
        }
        CheckAll(silent, "the quick reload let go or lost: heard and felt in its one hand");
        Flow alone = Said(Event::PartShut);
        alone.byHand = false;
        const Sensed s = SensedOf(alone, Ammo{});
        Check(s.heard == Event::PartShut && !s.feel.magazine.count && s.feel.weapon.count, "a part nobody came for: heard, and felt in the gun's hand alone");
    }
    Ammo big;
    big.magazineSize = 3;
    Check(SensedOf(Said(Event::PartShut), big, true).weight == Weight::Light && SensedOf(Said(Event::PartShut), big).weight == Weight::Heavy &&
              SensedOf(Said(Event::Seated, 1), big, true).weight == Weight::Heavy,
          "a part too short to push clicks lightly, whatever the weapon; its magazine is as heavy as ever");

    // Which hand feels what.
    const Feel up = FeelOf(Event::PartUp), shut = FeelOf(Event::PartShut), end = FeelOf(Event::PerfectEnd), open = FeelOf(Event::StillOpen);
    const Feel half = FeelOf(Event::Halfway), dry = FeelOf(Event::DryFire);
    auto sum = [](const Pattern& p) {
        float s = 0;
        for (int i = 0; i < p.count; ++i) s += p.pulses[i].ms * p.pulses[i].strength;
        return s;
    };
    auto two = [](const Pattern& p) { return p.count >= 2 && p.pulses[0].strength >= 0.9f && p.pulses[1].strength >= 0.9f && p.pulses[1].atMs < 130; };
    Check(!up.magazine.count && up.weapon.count, "a part springs up in the gun's hand");
    Check(two(shut.magazine) && two(shut.weapon) && two(end.magazine) && two(end.weapon), "it locks with a double blow in both hands");
    Check(sum(end.magazine) > 1.5f * sum(shut.magazine) && sum(end.weapon) > 1.5f * sum(shut.weapon), "... far more of it when it was perfect");
    Check(sum(shut.magazine) > 1.5f * sum(half.magazine) && sum(shut.weapon) > 1.5f * sum(half.weapon), "... and the magazine before it is felt less");
    bool click = dry.weapon.count == 1 && !dry.magazine.count && dry.weapon.pulses[0].atMs == 0;
    for (int w = 0; w < kWeights && click; ++w) {
        const Pulse p = Weighed(dry.weapon.pulses[0], static_cast<Weight>(w));
        click = p.ms >= 10 && p.ms <= 15 && p.strength >= 0.8f;
    }
    Check(click, "a dry fire is one short, sharp pulse");
    Check(sum(open.weapon) > sum(dry.weapon) && open.magazine.count, "a part still up: more than a dry click, and the free hand is told");
    auto rises = [](const Pcm& s, float atMs) {
        const double at = atMs / 1000.0;
        return Energy(s, at, at + 0.02) > 2 * Energy(s, at - 0.02, at);
    };
    std::string late;
    for (int w = 0; w < kWeights; ++w) {
        const Weight v = static_cast<Weight>(w);
        const std::string who = std::string(synth::Name(v)) + "; ";
        for (int t = 0; t < synth::kTakes; ++t) {
            if (!rises(Of(Event::PartUp, w, t), Weighed(up.weapon.pulses[2], v).atMs)) late += "the stop, " + who;
            if (!rises(Of(Event::PartShut, w, t), Weighed(shut.weapon.pulses[1], v).atMs)) late += "the bolt, " + who;
            if (!rises(Of(Event::StillOpen, w, t), Weighed(open.weapon.pulses[2], v).atMs)) late += "the knock, " + who;
        }
    }
    CheckAll(late, "parts: each blow is felt as it is heard");

    // Both hands through the players; `parts_haptics` is for the parts' events alone.
    auto felt = [](const Flow& f, float parts, int hand) {
        PatternPlayer p[kArms];
        StartFeel(SensedOf(f, Ammo{}), f, parts, 10.0, p);
        float s = 0;
        Pulse out;
        for (int i = 0; i < 90; ++i) {
            if (p[hand].Next(10.0 + i / 90.0, &out)) s += out.ms * out.strength;
        }
        return s;
    };
    const Flow done = Said(Event::PartShut), in = Said(Event::Seated, 1);
    Check(felt(done, 1, 0) > 0 && felt(done, 1, 1) > 0 && felt(done, 0, 0) == 0 && felt(done, 0, 1) == 0, "`parts_haptics 0`: a part is not felt");
    Check(std::fabs(felt(done, 0.5f, 0) - 0.5f * felt(done, 1, 0)) < 0.01f, "`parts_haptics 0.5`: half as strong");
    Check(felt(in, 0, 1) > 0 && felt(in, 0, 1) == felt(in, 1, 1), "... the magazine as ever");
    {
        PatternPlayer p;
        Pulse out;
        p.Start(FeelOf(Event::Seated).magazine, Weight::Medium, 5.0, true);
        const bool first = p.Next(5.0, &out), busy = p.Busy(5.05);
        const bool second = p.Next(5.09, &out);
        Check(first && busy && second && p.Busy(5.10) && !p.Busy(5.13), "a hand is busy until its pattern's last pulse has ended");
    }

    // The pull while a part is pushed.
    bool grows = true;
    for (float g = 0.02f; g <= 1.0f; g += 0.02f) grows = grows && PartPull::Level(g) > PartPull::Level(g - 0.02f);
    Check(grows && PartPull::Level(0) > 0 && PartPull::Level(1) >= 4 * PartPull::Level(0), "the pull grows all the way");
    Check(PartPull::Level(-1) == PartPull::Level(0) && PartPull::Level(7) == PartPull::Level(1), "... and is bounded");
    for (double hz : {90.0, 180.0, 40.0}) {
        PartPull p;
        Pulse out;
        int given = 0;
        float before = 0;
        double at = -1, gap = 0;
        bool rising = true;
        for (int i = 0; i <= static_cast<int>(hz * 0.5); ++i) {  // shut in half a second
            const double now = 3 + i / hz;
            if (!p.Next(true, static_cast<float>(2 * i / hz), Weight::Medium, now, &out)) continue;
            ++given;
            rising = rising && out.strength >= before && out.ms >= 10 && out.strength <= 1;
            if (at >= 0) gap = std::max(gap, now - at);
            before = out.strength;
            at = now;
        }
        Check(rising && given >= 9 && given <= 18 && gap * 1000 < PartPull::kMs, "a part pushed: one pull after the other, without a hole, 34 a second at most");
    }
    {
        PartPull p;
        Pulse out;
        float moving = 0, held = 1;
        for (int i = 0; i < 90; ++i) {
            if (p.Next(true, 0.5f, Weight::Medium, i / 90.0, &out)) (i < 10 ? moving : held) = out.strength;
        }
        Check(held < 0.5f * moving && held > 0, "a part held still: most of the pull goes");
        Check(!p.Next(false, 0.5f, Weight::Medium, 1.0, &out) && p.Next(true, 0.5f, Weight::Medium, 1.01, &out) && out.strength == moving,
              "let go: nothing; taken again: at once");
        Check(!p.Next(true, std::nanf(""), Weight::Medium, 1.2, &out), "a share that is no number: nothing");
    }
    // The rack's teeth.
    for (const double hz : {90.0, 180.0, 20.0}) {
        PartTeeth p;
        Pulse out;
        int given = 0;
        float before = 0;
        bool harder = true;
        const int steps = static_cast<int>(hz * 0.3);
        for (int i = 0; i <= steps; ++i) {  // pulled back in 0.3 s
            if (!p.Next(true, static_cast<float>(i) / static_cast<float>(steps), Weight::Medium, &out)) continue;
            ++given;
            harder = harder && out.strength > before && out.ms >= 10 && out.strength < 0.6f;
            before = out.strength;
        }
        Check(harder && (hz > 50 ? given == PartTeeth::kTeeth : given >= 4), "the rack pulled back: a tick a tooth, each harder than the last");
        const float hardest = before;
        given = 0;
        bool softer = true;
        for (int i = steps; i >= 0; --i) {
            if (!p.Next(true, static_cast<float>(i) / static_cast<float>(steps), Weight::Medium, &out)) continue;
            ++given;
            softer = softer && out.strength < before && out.strength < 0.7f * hardest;
            before = out.strength;
        }
        Check(softer && given >= 4 && given <= PartTeeth::kTeeth, "... taken home again by the hand: softer");
    }
    {
        PartTeeth p;
        Pulse out;
        int given = 0;
        for (int i = 0; i < 200; ++i) given += p.Next(true, 0.42f + (i % 2 ? 0.015f : -0.015f), Weight::Medium, &out);
        Check(given <= 1, "a hand that trembles on a tooth: no rattle");
        Check(!p.Next(false, 0.9f, Weight::Medium, &out) && !p.Next(true, 0.6f, Weight::Medium, &out) && p.Next(true, 0.72f, Weight::Medium, &out),
              "taken again on its way: nothing until the next tooth");
        Check(!p.Next(true, std::nanf(""), Weight::Medium, &out) && !p.Next(true, 7.0f, Weight::Medium, &out) && !p.Next(true, 1.0f, Weight::Medium, &out),
              "a share that is no number: nothing, and none past the last tooth");
        p.Next(false, 0, Weight::Medium, &out);
        Check(!p.Next(true, 0.0f, Weight::Medium, &out) && p.Next(true, 0.5f, Weight::Heavy, &out) && std::fabs(out.strength - 1.2f * PartTeeth::Level(3)) < 0.001f,
              "three teeth in one step: one tick; a heavy weapon's is harder");
    }
    {
        PartReminder r;
        int n = 0;
        double first = 0;
        for (int i = 0; i < 90 * 10; ++i) {
            if (r.Due(true, i / 90.0) && !n++) first = i / 90.0;
        }
        Check(n == 4 && first > 1.1 && first < 1.3, "a part nobody shuts: a reminder after 1.2 s, then every 2.5 s");
        Check(!r.Due(false, 10.0) && !r.Due(true, 10.1) && !r.Due(true, 11.0) && r.Due(true, 11.4), "... from the start again once a hand was on it");
        Check(Waits().count == 2, "... two ticks");
    }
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
    TestPartsFeel();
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
    const float kDefault = rv::sound::kPackVolume;
    SoundWord w = ParseSoundWord("");
    Check(!w.made && w.volume == kDefault && w.part && !w.seen && w.error.empty(), "no word: the recorded set");
    w = ParseSoundWord("sound on");
    Check(!w.made && w.volume == kDefault && w.seen, "on: the recorded set");
    w = ParseSoundWord("sound made\nsounds watch");
    Check(w.made && w.volume == kSoundVolume && w.error.empty() && !ParseSoundWord("sounds watch").seen, "made: the other one; `sounds` is the watch's word");
    w = ParseSoundWord("\xEF\xBB\xBF# the reload\r\nreload on\r\nSound 0.25 # quieter\r\nmagnet 0.4\r\n");
    Check(w.seen && !w.made && w.volume == 0.25f && w.error.empty(), "`sound 0.25` among the others' words: the recorded set, so loud");
    Check(ParseSoundWord("sound off").volume == 0 && ParseSoundWord("sound 0").volume == 0 && ParseSoundWord("sound game").volume == 0, "off, 0 and game: neither set");
    w = ParseSoundWord("sound made\nsound off\nsound on");
    Check(!w.made && w.volume == kDefault, "the last line counts");
    w = ParseSoundWord("sound 0.7\nsound_part off");
    Check(w.volume == 0.7f && !w.part && w.error.empty() && ParseSoundWord("sound_part off\nsound_part on").part, "`sound_part off`: only the part's");
    w = ParseSoundWord("sound_part 0");
    Check(w.part && !w.seen && w.error.rfind("line 1: sound_part", 0) == 0, "`sound_part` takes on or off");
    for (const char* bad : {"sound", "sound 2", "sound -1", "sound loud", "sound nan", "sound 0.5 0.6"}) {
        const SoundWord b = ParseSoundWord(bad);
        Check(!b.made && b.volume == kDefault && !b.seen && b.error.rfind("line 1:", 0) == 0, bad);
    }
    const auto c = hands::ParseConfig("on\nsound on\nsound_part off\n");
    Check(c.errors.empty() && c.others.empty(), "the reload leaves both words to the sounds");
}


void TestRing() {
    AskRing r;
    Ask a;
    Check(!r.Take(&a), "ring: empty");
    r.Post({Event::DryFire, Arm::Right, Weight::Heavy, 0x2BCDEFu});
    Check(r.Take(&a) && a.event == Event::DryFire && a.side == Arm::Right && a.weight == Weight::Heavy && a.ms == 0x2BCDEFu && a.by == By::Else, "ring: what went in comes out");
    Check(!r.Take(&a), "ring: once");
    bool every = true;
    for (int e = 1; e < kEvents; ++e) {
        for (int s = 0; s < 6 * kWeights; ++s) {
            const By by = static_cast<By>(s / (2 * kWeights));
            const int w = s / 2 % kWeights;
            const uint32_t ms = by == By::Else ? kAskMs : 0;  // no bit of one is another's
            r.Post({static_cast<Event>(e), static_cast<Arm>(s & 1), static_cast<Weight>(w), ms, by});
            const bool got = r.Take(&a);
            every = every && got && static_cast<int>(a.event) == e && static_cast<int>(a.side) == (s & 1) && static_cast<int>(a.weight) == w && a.ms == ms && a.by == by;
        }
    }
    Check(every, "ring: every event, side and weight, by a part, a rack or neither");
    for (uint32_t i = 0; i < 100; ++i) r.Post({Event::Grabbed, Arm::Left, Weight::Light, i});
    int n = 0;
    bool order = true;
    while (r.Take(&a)) order = order && a.ms == 84 + static_cast<uint32_t>(n++);
    Check(n == 16 && order && r.Lost() == 84, "ring: full, the newest 16 are kept, in order, the rest counted");
    Check(AgeOf({Event::None, Arm::Left, Weight::Light, 1000}, 1250) == 250, "age: 250 ms");
    Check(AgeOf({Event::None, Arm::Left, Weight::Light, 1001}, 1000) == 0, "age: a stamp a little ahead is now");
    Check(AgeOf({Event::None, Arm::Left, Weight::Light, 0x3FFFF0u}, 0x400010ull) == 32, "age: over the clock's wrap");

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

// The recorded set: which sound, and the vibrations at its blows. The times are what tools/make_sound_pack.py printed for the set the owner
// chose (2026-12-22): the sounds themselves cannot be here.
void TestRecorded() {
    using rv::sound::Clip;
    struct Struck {
        Clip clip;
        float ms;  // the whole sound
        std::vector<float> at;
    };
    const Struck kStruck[] = {{Clip::Empty, 100, {0, 24}}, {Clip::Take, 200, {0, 38, 78, 116}}, {Clip::Magnet, 375, {0, 18, 30, 56, 176, 276}},
                              {Clip::Home, 370, {0, 58, 106, 208}}, {Clip::Slam, 480, {0, 114, 168, 252, 284}}, {Clip::Shut, 350, {0, 90, 150}},
                              {Clip::RackBack, 245, {0, 12, 40, 106, 142}}, {Clip::RackHome, 360, {0, 28, 82, 136, 178, 232, 254}}};
    std::string wrong, late, order;
    int clips = 0;
    for (int e = 1; e < kEvents; ++e) {
        for (const By by : {By::Else, By::Part, By::Rack}) {
            const Event event = static_cast<Event>(e);
            const Clip clip = ClipOf(event, by);
            const Feel f = RecordedFeelOf(event, by);
            const std::string who = std::string(synth::Name(event)) + "; ";
            if (!f.magazine.count && !f.weapon.count) wrong += who + "not felt; ";
            for (const Pattern& p : {f.magazine, f.weapon}) {
                float end = 0;
                for (int i = 0; i < p.count; ++i) {
                    const Pulse one = p.pulses[i];
                    if (one.atMs < end || one.ms < 10 || one.ms > 300 || !(one.strength > 0) || one.strength > 1) order += who;
                    end = one.atMs + one.ms;
                }
            }
            if (clip == rv::sound::kNoClip) continue;
            ++clips;
            for (const Struck& s : kStruck) {
                if (s.clip != clip) continue;
                for (const Pattern& p : {f.magazine, f.weapon}) {
                    if (p.count && !p.fixed) wrong += who + "stretched; ";
                    for (int i = 0; i < p.count; ++i) {
                        const Pulse one = p.pulses[i];
                        // What is meant to be a knock is where one is heard; the soft ones between are the ring and the pull.
                        bool struck = one.strength < 0.5f && one.atMs < s.ms;
                        for (const float at : s.at) struck = struck || std::fabs(one.atMs - at) <= 6;
                        if (!struck) late += who;
                    }
                }
            }
        }
    }
    CheckAll(wrong, "recorded: every event is felt, and a heavy weapon does not stretch it");
    CheckAll(order, "recorded: no two pulses of a hand overlap, each 10 to 300 ms, its strength in 0..1");
    CheckAll(late, "recorded: each knock is felt where it is heard");
    Check(clips == 31, "recorded: ten events have a sound, and a rack one more");
    Check(ClipOf(Event::DryFire, By::Else) == Clip::Empty && ClipOf(Event::StillOpen, By::Else) == Clip::Empty && ClipOf(Event::Seated, By::Else) == Clip::Home &&
              ClipOf(Event::Perfect, By::Else) == Clip::Slam && ClipOf(Event::HalfwaySlam, By::Else) == Clip::Slam && ClipOf(Event::PartUp, By::Part) == rv::sound::kNoClip,
          "recorded: an empty gun clicks, home is home and a slam is a slam; the cover springing up is the game's");
    Check(ClipOf(Event::Halfway, By::Else) == Clip::Home && ClipOf(Event::Halfway, By::Part) == Clip::Shut, "recorded: the magazine in and a part shut are two sounds, also with more to do");
    // One part of two is shut: what the flow says is heard as a part, and felt as one.
    Flow f = Said(Event::PartShut, 1);
    const Sensed next = SensedOf(f, Ammo{}, false, true), in = SensedOf(Said(Event::Seated, 1), Ammo{}, false, true);
    Check(next.by == By::Part && next.heard == Event::Halfway && in.by == By::Else && in.heard == Event::Halfway && next.feel.weapon.pulses != in.feel.weapon.pulses, "... by hand as well");
    Ammo heavy;
    heavy.magazineSize = 3;
    PatternPlayer q[kArms];
    const Flow shut = Said(Event::PartShut);
    StartFeel(SensedOf(shut, heavy, false, true), shut, 1, 10.0, q);
    Pulse one;
    const bool first = q[1].Next(10.0, &one), soon = q[1].Next(10.080, &one), second = q[1].Next(10.0905, &one);
    Check(first && !soon && second && one.ms == 58, "recorded: a heavy weapon's part locks 90 ms after it is touched, as every one does");
    Check(std::fabs(EndOf(RecordedFeelOf(Event::PartShut, By::Part).weapon, Weight::Heavy) - 220) < 0.01f && EndOf(Pattern{}, Weight::Heavy) == 0, "... and its hand is held until the last has ended");
    // The rack: pulled all the way back, let go, home.
    Flow back = Said(Event::PartUp, 1), up = back;
    back.byHand = true;
    const auto rack = [&](const Flow& g, bool recorded = true) { return SensedOf(g, Ammo{}, false, recorded, true); };
    const auto clip = [&](const Sensed& s) { return ClipOf(s.heard, s.by); };
    Check(clip(rack(back)) == Clip::RackBack && rack(back).side == Arm::Right && rack(back).feel.magazine.count && rack(back).feel.weapon.count &&
              clip(SensedOf(up, Ammo{}, false, true)) == rv::sound::kNoClip,
          "the rack: the end of its pull is heard at the gun and felt in both hands; a cover that springs up is not a rack");
    const Sensed home = rack(Said(Event::PartShut)), slammed = rack(Said(Event::PartShut, 0, true)), more = rack(Said(Event::PartShut, 1));
    Check(clip(home) == Clip::RackHome && clip(slammed) == Clip::RackHome && clip(more) == Clip::RackHome && clip(SensedOf(shut, Ammo{}, false, true)) == Clip::Shut,
          "... let go, it is heard home, perfect or not; a part that is pressed keeps its own sound");
    const auto kicks = [](const Pattern& p) {
        int n = 0;
        for (int i = 0; i < p.count; ++i) n += p.pulses[i].strength >= 1;
        return n;
    };
    Check(kicks(home.feel.magazine) == 2 && kicks(home.feel.weapon) == 2 && kicks(slammed.feel.magazine) == 2 && kicks(slammed.feel.weapon) == 2 &&
              kicks(more.feel.magazine) == 0 && kicks(more.feel.weapon) == 0 && home.ends,
          "... two hard kicks in both hands; softer while there is more to do");
    Flow alone = Said(Event::PartShut);
    alone.byHand = false;
    const Sensed self = rack(alone);
    Check(clip(self) == Clip::RackHome && !self.feel.magazine.count && self.feel.weapon.count, "... home by itself: heard, and felt in the gun's hand alone");
    alone.own = true;
    alone.hand = alone.eventWeapon;
    Check(rack(alone).heard == Event::None, "... and in the quick reload not at all");
    Check(MadeAs(Event::PartUp, By::Rack) == Event::Grabbed && MadeAs(Event::PartUp, By::Part) == Event::PartUp && MadeAs(Event::PartShut, By::Rack) == Event::PartShut &&
              rack(back, false).feel.magazine.pulses == FeelOf(Event::Grabbed).magazine.pulses,
          "the made set: its catches are the end of the pull, its last part is home");
    Check(InPlaceOf(Clip::RackBack) == Clip::Take && InPlaceOf(Clip::RackHome) == Clip::Shut && InPlaceOf(Clip::Slam) == Clip::Slam && Shuts(Clip::Shut) && Shuts(Clip::RackHome) &&
              !Shuts(Clip::RackBack) && !Shuts(Clip::Home),
          "a pack from before the rack: what was heard there then; `sound_part off` leaves both ways of shutting to the game");

    // An event with no sound of its own still ends the magnet's.
    Pcm tone(synth::kRate);
    for (size_t i = 0; i < tone.size(); ++i) tone[i] = 0.5f * static_cast<float>(std::sin(synth::kTwoPi * 100.0 * static_cast<double>(i) / synth::kRate));
    Mixer m;
    m.Play(tone, Event::MagnetOn, Arm::Left, 1.0f);
    Run(&m, 10);
    m.Play(Pcm{}, Event::MagnetOff, Arm::Left, 1.0f);
    Run(&m, 6);
    Check(!m.Busy(), "recorded: let go in silence, the magnet's sound ends");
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
    TestRecorded();
    TestRing();
    TestTakes();
    TestMixer();
    // Before Start: an ask goes nowhere, and does not wait.
    rv::reloadsound::Play(SensedOf(Said(Event::Seated), Ammo{}, false, true));
    Check(rv::reloadsound::Recorded(), "the vibrations go with the recorded set before any file is read");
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
