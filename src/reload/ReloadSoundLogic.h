#pragma once
// The reload sounds' player without Windows (reload/ReloadSound.cpp is the rest): the settings word, the asks'
// ring between the game's thread and the player's, which take is played, and its voices in the mod's mixer
// (sound/Mixer.h). Pure: reload_sound_selftest.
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
#include "sound/Mixer.h"
#include "sound/Pack.h"

namespace rv::reload {

// ---- The word in rubiconvr_reload.txt ----------------------------------------------------------------------

// The recorded set, out of the pack next to rubiconvr.asi (sound/Pack.h), is what is heard (the owner chose it by ear, 2026-12-22);
// the game's own sounds go on beside it (docs/GAME-SOUNDS.md). The set made here is kept for `sound made`.
inline constexpr float kSoundVolume = 0.6f;  // `sound made`

struct SoundWord {
    bool made = false;                  // the made set, not the recorded one
    float volume = sound::kPackVolume;  // the set's; 0: silent
    bool part = true;                   // `sound_part`: a part shut, or the rack home, is heard, of the recorded set
    bool seen = false;                  // there was a `sound` that could be read
    std::string error;
};

// `sound on` (the default): the recorded set. `sound 0..1`: that, so loud. `sound made`: the made one. `sound off` or `sound game`: neither.
// `sound_part on|off`. '#' starts a comment. The file is shared with the reload's other parts: their words are theirs to judge.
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
        if (words.empty() || (words[0] != "sound" && words[0] != "sound_part")) continue;
        const std::string arg = words.size() == 2 ? words[1] : "";
        if (words[0] == "sound_part") {
            if (arg == "on" || arg == "off") r.part = arg == "on";
            else r.error = "line " + std::to_string(lineNo) + ": sound_part takes on or off";
            continue;
        }
        char* rest = nullptr;
        const float v = std::strtof(arg.c_str(), &rest);
        if (arg == "on") r.made = false, r.volume = sound::kPackVolume, r.seen = true;
        else if (arg == "made") r.made = true, r.volume = kSoundVolume, r.seen = true;
        else if (arg == "off" || arg == "game") r.made = false, r.volume = 0, r.seen = true;
        else if (!arg.empty() && !*rest && v >= 0 && v <= 1) r.made = false, r.volume = v, r.seen = true;
        else r.error = "line " + std::to_string(lineNo) + ": sound takes on, off, a number from 0 to 1 (how loud), or made";
    }
    return r;
}

// ---- Which recording ------------------------------------------------------------------------------------------------

// What an event sounds like in the recorded set (reload/ReloadFeel.h HeardAs, and what did it). kNoClip: it is silent: the game has
// its own sound for it, or it needs none.
inline sound::Clip ClipOf(Event heard, By by) {
    using sound::Clip;
    const bool rack = by == By::Rack;
    switch (heard) {
        case Event::DryFire:
        case Event::StillOpen: return Clip::Empty;
        case Event::Grabbed: return Clip::Take;
        case Event::MagnetOn: return Clip::Magnet;
        case Event::Halfway: return rack ? Clip::RackHome : by == By::Part ? Clip::Shut : Clip::Home;
        case Event::Seated: return Clip::Home;
        case Event::Perfect:
        case Event::HalfwaySlam: return Clip::Slam;
        case Event::PartUp: return rack ? Clip::RackBack : sound::kNoClip;
        case Event::PartShut:
        case Event::PerfectEnd: return rack ? Clip::RackHome : Clip::Shut;
        default: return sound::kNoClip;
    }
}
// A pack from before the rack has neither of its sounds: what was heard there then.
inline sound::Clip InPlaceOf(sound::Clip c) {
    using sound::Clip;
    return c == Clip::RackBack ? Clip::Take : c == Clip::RackHome ? Clip::Shut : c;
}
// What `sound_part off` leaves to the game.
inline bool Shuts(sound::Clip c) { return c == sound::Clip::Shut || c == sound::Clip::RackHome; }

// ---- The ring: from the camera-write thread to the player's ----------------------------------------------------

struct Ask {
    Event event = Event::None;
    Arm side = Arm::Left;
    Weight weight = Weight::Medium;
    uint32_t ms = 0;  // when, the low 22 bits of GetTickCount64
    By by = By::Else;
};

inline constexpr uint32_t kAskMs = 0x3FFFFFu;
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
        const uint64_t v = static_cast<uint64_t>(n + 1) << 32 | static_cast<uint64_t>(a.by) << 30 | static_cast<uint64_t>(a.ms & kAskMs) << 8 |
                           static_cast<uint64_t>(a.weight) << 6 | static_cast<uint64_t>(a.side) << 5 |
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
            out->event = static_cast<Event>(v & 0x1F);
            out->side = static_cast<Arm>(v >> 5 & 1);
            out->weight = static_cast<Weight>(v >> 6 & 3);
            out->ms = static_cast<uint32_t>(v >> 8) & kAskMs;
            out->by = static_cast<By>(v >> 30 & 3);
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
static_assert(static_cast<int>(Event::Count) <= 32 && kWeights <= 4 && static_cast<int>(By::Rack) <= 3);

// ---- Which take ------------------------------------------------------------------------------------------------------

class Takes : public sound::TakesOf<kEvents, synth::kTakes> {
public:
    int Next(Event e) { return TakesOf::Next(static_cast<int>(e)); }
};

// ---- The mixer ----------------------------------------------------------------------------------------------------------

// What a new event cuts short: the magnet's hum, once it let go or the magazine is in.
inline bool Ends(Event next, Event playing) {
    return playing == Event::MagnetOn && (next == Event::MagnetOff || next == Event::Seated || next == Event::Perfect || next == Event::Halfway ||
                                          next == Event::HalfwaySlam || next == Event::Dropped);
}

// Quiet passages as they are, loud ones bent under 1.
inline float Soft(float x) {
    constexpr float kKnee = 0.7f;
    const float a = std::fabs(x);
    if (a <= kKnee) return x;
    const float y = kKnee + (1 - kKnee) * std::tanh((a - kKnee) / (1 - kKnee));
    return x < 0 ? -y : y;
}

// The reload's voices in the mod's mixer (sound/Mixer.h): two places, the hands, and one volume. The player's thread
// only. No allocation: the sounds are the player's own buffers and outlive it.
class Mixer {
public:
    Mixer() {
        for (int side = 0; side < 2; ++side) voices_.Move(side, sound::SideEars(side));
    }
    // Where a hand is heard now: its side, until this is called.
    void Move(Arm side, const sound::Ears& e) { voices_.Move(static_cast<int>(side), e); }

    void Play(const std::vector<float>& pcm, Event e, Arm side, float rate) {
        if (Ends(e, Event::MagnetOn)) voices_.Fade(static_cast<int>(Event::MagnetOn), 0.045f);  // also when it is silent itself
        if (pcm.size() < 2) return;
        voices_.Play(pcm, static_cast<int>(side), static_cast<int>(e), rate);
    }

    bool Busy() const { return voices_.Busy(); }
    void Clear() { voices_.Clear(); }

    // `frames` stereo frames into `out` (written over).
    void Render(float* out, int frames, float volume) {
        std::fill(out, out + 2 * static_cast<size_t>(frames), 0.0f);
        voices_.Render(out, frames);
        if (volume_ < 0) volume_ = volume;
        for (int i = 0; i < frames; ++i) {
            volume_ += (volume - volume_) * 0.002f;  // a changed volume glides (10 ms)
            out[2 * i] = Soft(out[2 * i] * volume_);
            out[2 * i + 1] = Soft(out[2 * i + 1] * volume_);
        }
    }

private:
    sound::Mixer voices_{8};
    float volume_ = -1;
};

}  // namespace rv::reload
