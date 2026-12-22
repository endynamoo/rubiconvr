#pragma once
// The mod's mixer (sound/Player.h plays it): made sounds, each at a place that moves with the head, and the limiter
// every sound of ours goes through last. The player's thread only; no allocation, no lock. Pure: reload_sound_selftest,
// carry_sound_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "sound/Place.h"
#include "sound/Synth.h"

namespace rv::sound {

using Pcm = std::vector<float>;

// Never the take just played, and each a little faster or slower: no two the same.
template <int kKinds, int kTakes>
class TakesOf {
public:
    int Next(int kind) {
        uint8_t& last = last_[kind];
        const int step = noise_.Next() < 0 ? 1 : kTakes - 1;
        last = static_cast<uint8_t>((last + step) % kTakes);
        return last;
    }
    float Rate() { return 1.0f + 0.02f * static_cast<float>(noise_.Next()); }

private:
    uint8_t last_[kKinds] = {};
    synth::Noise noise_;
};

class Mixer {
public:
    static constexpr int kSpots = 6;
    // `heard`: at once; one more lets the oldest go. The places over it are for what is fading out.
    explicit Mixer(int heard = 10) : heard_(std::min(heard, kVoices - 4)) {}

    // Where spot `i` is now: what plays there glides over (5 ms).
    void Move(int i, const Ears& e) { spot_[i] = e; }

    // `pcm` is the caller's and outlives the mixer. `tag`: what Fade ends it by.
    void Play(const Pcm& pcm, int spot, int tag, float rate = 1.0f, float gain = 1.0f) {
        if (pcm.size() < 2 || !(gain > 0)) return;
        int heard = 0;
        Voice* oldest = nullptr;
        for (Voice& v : voice_) {
            if (!v.pcm || v.fadeStep > 0) continue;
            ++heard;
            if (!oldest || v.order < oldest->order) oldest = &v;
        }
        if (heard >= heard_) oldest->FadeOver(0.006f);
        Voice* spare = &voice_[0];
        for (Voice& v : voice_) {
            if (!v.pcm) {
                spare = &v;
                break;
            }
            if (v.fade < spare->fade) spare = &v;  // none free: the quietest
        }
        *spare = Voice{&pcm, 0.0, rate, gain, spot_[spot], spot, 1.0f, 0.0f, ++order_, tag};
    }

    void Fade(int tag, float seconds) {
        for (Voice& v : voice_) {
            if (v.pcm && v.tag == tag) v.FadeOver(seconds);
        }
    }
    void FadeAll(float seconds) {
        for (Voice& v : voice_) {
            if (v.pcm) v.FadeOver(seconds);
        }
    }

    bool Busy() const {
        for (const Voice& v : voice_) {
            if (v.pcm) return true;
        }
        return false;
    }
    bool Plays(int tag) const {
        for (const Voice& v : voice_) {
            if (v.pcm && v.tag == tag && v.fadeStep <= 0) return true;
        }
        return false;
    }

    void Clear() {
        for (Voice& v : voice_) v = Voice{};
    }

    // `frames` stereo frames added to `out`.
    void Render(float* out, int frames) {
        for (Voice& v : voice_) {
            if (!v.pcm) continue;
            const Pcm& s = *v.pcm;
            const double last = static_cast<double>(s.size() - 1);
            const Ears& to = spot_[v.spot];
            for (int i = 0; i < frames; ++i) {
                if (v.at >= last + kMostLate || v.fade <= 0) {
                    v = Voice{};
                    break;
                }
                for (int ear = 0; ear < 2; ++ear) {
                    v.now.gain[ear] += (to.gain[ear] - v.now.gain[ear]) * 0.004f;
                    v.now.late[ear] += (to.late[ear] - v.now.late[ear]) * 0.004f;
                    const double at = v.at - v.now.late[ear];
                    if (at < 0 || at >= last) continue;  // silent at both ends
                    const size_t k = static_cast<size_t>(at);
                    const float x = static_cast<float>(at - static_cast<double>(k));
                    out[2 * i + ear] += (s[k] + (s[k + 1] - s[k]) * x) * v.fade * v.gain * v.now.gain[ear];
                }
                v.at += v.rate;
                v.fade -= v.fadeStep;
            }
        }
    }

private:
    static constexpr int kVoices = 16;
    struct Voice {
        const Pcm* pcm = nullptr;
        double at = 0, rate = 1;
        float gain = 1;
        Ears now;
        int spot = 0;
        float fade = 1, fadeStep = 0;
        uint64_t order = 0;
        int tag = 0;
        void FadeOver(float seconds) { fadeStep = std::max(fadeStep, 1.0f / (seconds * synth::kRate)); }
    };
    Voice voice_[kVoices];
    Ears spot_[kSpots];
    uint64_t order_ = 0;
    int heard_;
};

// One part's mixer at one volume, which glides (10 ms) when it is changed.
class Bus {
public:
    void Render(Mixer* m, float* add, int frames, float volume) {
        while (frames > 0) {
            float own[2 * 256] = {};
            const int n = std::min(frames, 256);
            m->Render(own, n);
            for (int i = 0; i < n; ++i) {
                volume_ += (volume - volume_) * 0.002f;
                add[2 * i] += own[2 * i] * volume_;
                add[2 * i + 1] += own[2 * i + 1] * volume_;
            }
            add += 2 * n;
            frames -= n;
        }
    }
    void Set(float volume) { volume_ = volume; }

private:
    float volume_ = 1;
};

// The last thing before the output: nothing over kCeiling, however many sounds there are, and nothing bent to get
// there. It sees each peak 1.5 ms before it is heard and has turned down by then (the least gain needed over the
// window, averaged over the window), and lets go again in a tenth of a second.
class Limiter {
public:
    static constexpr float kCeiling = 0.70f;  // -3.1 dBFS
    static constexpr int kAhead = 72;

    void Reset() { *this = Limiter{}; }

    void Process(float* io, int frames) {
        for (int i = 0; i < frames; ++i) {
            const float l = io[2 * i], r = io[2 * i + 1];
            const float peak = std::max(std::fabs(l), std::fabs(r));
            const float need = peak > kCeiling ? kCeiling / peak : 1.0f;
            const float gone = need_[at_];
            need_[at_] = need;
            if (need <= least_) least_ = need;
            else if (gone <= least_) least_ = *std::min_element(need_, need_ + kAhead);
            held_ = std::min(least_, held_ + (1.0f - held_) * 0.0002f);
            sum_ += static_cast<double>(held_) - gain_[at_];
            gain_[at_] = held_;
            late_[at_][0] = l;
            late_[at_][1] = r;
            at_ = at_ + 1 == kAhead ? 0 : at_ + 1;
            const float g = static_cast<float>(sum_ / kAhead);
            io[2 * i] = std::clamp(late_[at_][0] * g, -kCeiling, kCeiling);
            io[2 * i + 1] = std::clamp(late_[at_][1] * g, -kCeiling, kCeiling);
        }
    }
    float Gain() const { return static_cast<float>(sum_ / kAhead); }

private:
    Limiter& operator=(const Limiter&) = default;
    float late_[kAhead][2] = {};
    float need_[kAhead], gain_[kAhead];
    float least_ = 1, held_ = 1;
    double sum_ = kAhead;
    int at_ = 0;

public:
    Limiter() {
        std::fill(need_, need_ + kAhead, 1.0f);
        std::fill(gain_, gain_ + kAhead, 1.0f);
    }
    Limiter(const Limiter&) = default;
};

}  // namespace rv::sound
