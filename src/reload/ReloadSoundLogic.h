#pragma once
// The reload sounds' player without Windows (reload/ReloadSound.cpp is the rest): the settings word, the asks'
// ring between the game's thread and the player's, which take is played, and the mixer. Pure: reload_sound_selftest.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "reload/ReloadFeel.h"
#include "reload/ReloadSynth.h"

namespace rv::reload {

// ---- The word in rubiconvr_reload.txt ----------------------------------------------------------------------

inline constexpr float kSoundVolume = 0.6f;  // the file is there and says nothing of the sound

struct SoundWord {
    float volume = kSoundVolume;  // 0: no sound
    bool seen = false;
    std::string error;
};

// `sound 0..1`, `sound on` or `sound off`; '#' starts a comment. The file is shared with the reload's other parts:
// their words are theirs to judge.
inline SoundWord ParseSoundWord(std::string_view text) {
    SoundWord r;
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    int lineNo = 0;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        ++lineNo;
        line = line.substr(0, line.find('#'));
        std::vector<std::string> words;
        for (size_t i = 0; i < line.size();) {
            const size_t from = line.find_first_not_of(" \t\r", i);
            if (from == std::string_view::npos) break;
            i = std::min(line.size(), line.find_first_of(" \t\r", from));
            words.emplace_back(line.substr(from, i - from));
            for (char& c : words.back()) {
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            }
        }
        if (words.empty() || words[0] != "sound") continue;
        const std::string arg = words.size() == 2 ? words[1] : "";
        char* rest = nullptr;
        const float v = std::strtof(arg.c_str(), &rest);
        if (arg == "on") r.volume = kSoundVolume, r.seen = true;
        else if (arg == "off") r.volume = 0, r.seen = true;
        else if (!arg.empty() && !*rest && v >= 0 && v <= 1) r.volume = v, r.seen = true;
        else r.error = "line " + std::to_string(lineNo) + ": sound takes a number from 0 to 1, on or off";
    }
    return r;
}

// ---- The ring: from the camera-write thread to the player's ----------------------------------------------------

struct Ask {
    Event event = Event::None;
    Arm side = Arm::Left;
    Weight weight = Weight::Medium;
    uint32_t ms = 0;  // when, the low 24 bits of GetTickCount64
};

inline constexpr uint32_t kAskMs = 0xFFFFFFu;
// How long ago (ms); a stamp a little ahead of `now` (another thread's clock read) is now.
inline uint32_t AgeOf(const Ask& a, uint64_t now) {
    const uint32_t d = (static_cast<uint32_t>(now) - a.ms) & kAskMs;
    return d > kAskMs / 2 ? 0 : d;
}

// Any thread writes, one reads. Writing is one add and one exchange: never a wait, never an allocation. Full, the
// oldest ask is written over. Each slot is one 64-bit atomic, its ask's number in the high half, so a slot being
// written over is never read half.
class AskRing {
public:
    static constexpr uint32_t kSlots = 16;

    void Post(const Ask& a) {
        const uint32_t n = next_.fetch_add(1, std::memory_order_acq_rel);
        const uint64_t v = static_cast<uint64_t>(n + 1) << 32 | static_cast<uint64_t>(a.ms & kAskMs) << 8 |
                           static_cast<uint64_t>(a.weight) << 5 | static_cast<uint64_t>(a.side) << 4 |
                           static_cast<uint64_t>(a.event);
        // Never over a newer ask (a writer stopped here while the others went round the ring).
        std::atomic<uint64_t>& slot = slot_[n % kSlots];
        uint64_t was = slot.load(std::memory_order_relaxed);
        while (static_cast<int32_t>(static_cast<uint32_t>(was >> 32) - (n + 1)) < 0 &&
               !slot.compare_exchange_weak(was, v, std::memory_order_release, std::memory_order_relaxed)) {
        }
    }

    bool Take(Ask* out) {
        for (;;) {
            const uint32_t end = next_.load(std::memory_order_acquire);
            if (read_ == end) return false;
            if (end - read_ > kSlots) {
                lost_ += end - read_ - kSlots;
                read_ = end - kSlots;
            }
            const uint64_t v = slot_[read_ % kSlots].load(std::memory_order_acquire);
            const int32_t ahead = static_cast<int32_t>(static_cast<uint32_t>(v >> 32) - (read_ + 1));
            if (ahead < 0) return false;  // numbered, not stored yet: next time
            ++read_;
            if (ahead > 0) {  // written over just now
                ++lost_;
                continue;
            }
            out->event = static_cast<Event>(v & 0xF);
            out->side = static_cast<Arm>(v >> 4 & 1);
            out->weight = static_cast<Weight>(v >> 5 & 3);
            out->ms = static_cast<uint32_t>(v >> 8) & kAskMs;
            return true;
        }
    }

    uint32_t Lost() const { return lost_; }  // the reader's

private:
    std::atomic<uint32_t> next_{0};
    std::atomic<uint64_t> slot_[kSlots] = {};
    uint32_t read_ = 0, lost_ = 0;
};
static_assert(std::atomic<uint64_t>::is_always_lock_free);
static_assert(static_cast<int>(Event::Count) <= 16 && kWeights <= 4);

// ---- Which take ------------------------------------------------------------------------------------------------------

// Never the take just played, and each a little faster or slower: no two the same.
class Takes {
public:
    int Next(Event e) {
        uint8_t& last = last_[static_cast<int>(e)];
        const int step = noise_.Next() < 0 ? 1 : 2;
        last = static_cast<uint8_t>((last + step) % synth::kTakes);
        return last;
    }
    float Rate() { return 1.0f + 0.02f * static_cast<float>(noise_.Next()); }

private:
    uint8_t last_[kEvents] = {};
    synth::Noise noise_;
};
static_assert(synth::kTakes == 3);

// ---- The mixer ----------------------------------------------------------------------------------------------------------

struct Gains {
    float left, right;
};
// The hand's side, never the far ear alone: a voice in one ear only is unpleasant in a headset.
inline Gains PanOf(Arm side) {
    constexpr float kNear = 0.94f, kFar = 0.34f;  // equal power, 9 dB between the ears
    return side == Arm::Left ? Gains{kNear, kFar} : Gains{kFar, kNear};
}

// What a new event cuts short: the magnet's hum, once it let go or the magazine is in.
inline bool Ends(Event next, Event playing) {
    return playing == Event::MagnetOn && (next == Event::MagnetOff || next == Event::Seated || next == Event::Dropped);
}

// Quiet passages as they are, loud ones bent under 1.
inline float Soft(float x) {
    constexpr float kKnee = 0.7f;
    const float a = std::fabs(x);
    if (a <= kKnee) return x;
    const float y = kKnee + (1 - kKnee) * std::tanh((a - kKnee) / (1 - kKnee));
    return x < 0 ? -y : y;
}

// The player's thread only. No allocation: the sounds are the player's own buffers and outlive it.
class Mixer {
public:
    static constexpr int kVoices = 12, kHeard = 8;  // the rest are fading out

    void Play(const std::vector<float>& pcm, Event e, Arm side, float rate) {
        if (pcm.size() < 2) return;
        int heard = 0;
        Voice* oldest = nullptr;
        for (Voice& v : voice_) {
            if (!v.pcm) continue;
            if (Ends(e, v.event)) v.FadeOver(0.045f);
            if (v.fadeStep > 0) continue;
            ++heard;
            if (!oldest || v.order < oldest->order) oldest = &v;
        }
        if (heard >= kHeard) oldest->FadeOver(0.006f);
        Voice* spare = &voice_[0];
        for (Voice& v : voice_) {
            if (!v.pcm) {
                spare = &v;
                break;
            }
            if (v.fade < spare->fade) spare = &v;  // none free: the quietest
        }
        *spare = Voice{&pcm, 0.0, rate, PanOf(side), 1.0f, 0.0f, ++order_, e};
    }

    bool Busy() const {
        for (const Voice& v : voice_) {
            if (v.pcm) return true;
        }
        return false;
    }

    void Clear() {
        for (Voice& v : voice_) v = Voice{};
    }

    // `frames` stereo frames into `out` (written over).
    void Render(float* out, int frames, float volume) {
        std::fill(out, out + 2 * static_cast<size_t>(frames), 0.0f);
        for (Voice& v : voice_) {
            if (!v.pcm) continue;
            const std::vector<float>& s = *v.pcm;
            const double last = static_cast<double>(s.size() - 1);
            for (int i = 0; i < frames; ++i) {
                if (v.at >= last || v.fade <= 0) {
                    v = Voice{};
                    break;
                }
                const size_t k = static_cast<size_t>(v.at);
                const float x = static_cast<float>(v.at - static_cast<double>(k));
                const float y = (s[k] + (s[k + 1] - s[k]) * x) * v.fade;
                out[2 * i] += y * v.gain.left;
                out[2 * i + 1] += y * v.gain.right;
                v.at += v.rate;
                v.fade -= v.fadeStep;
            }
        }
        if (volume_ < 0) volume_ = volume;
        for (int i = 0; i < frames; ++i) {
            volume_ += (volume - volume_) * 0.002f;  // a changed volume glides (10 ms)
            out[2 * i] = Soft(out[2 * i] * volume_);
            out[2 * i + 1] = Soft(out[2 * i + 1] * volume_);
        }
    }

private:
    struct Voice {
        const std::vector<float>* pcm = nullptr;
        double at = 0, rate = 1;
        Gains gain{0, 0};
        float fade = 1, fadeStep = 0;
        uint64_t order = 0;
        Event event = Event::None;
        void FadeOver(float seconds) { fadeStep = std::max(fadeStep, 1.0f / (seconds * synth::kRate)); }
    };
    Voice voice_[kVoices];
    uint64_t order_ = 0;
    float volume_ = -1;
};

}  // namespace rv::reload
