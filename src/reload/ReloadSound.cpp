// The reload's sounds (reload/ReloadSound.h): one source of the mod's player (sound/Player.h has the thread and the
// output). Which sound, and the mixing, are pure (ReloadSoundLogic.h; sound/Pack.h, ReloadSynth.h).
#include "reload/ReloadSound.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <string>
#include <vector>

#include "common/Exiting.h"
#include "common/Log.h"
#include "reload/ReloadSoundLogic.h"
#include "sound/Pack.h"
#include "sound/Player.h"

namespace rv::reloadsound {
namespace {

using namespace rv::reload;

constexpr const wchar_t* kFile = L"rubiconvr_reload.txt";
constexpr uint32_t kStaleMs = 300;  // a sound this late would be a lie: left out

std::atomic<bool> g_started{false};
std::atomic<bool> g_on{false};  // the file is there, its volume is not 0 and the sounds are ready
std::atomic<bool> g_made{false};
AskRing g_ring;

// The player's thread only.
class ReloadSource final : public sound::Source {
public:
    void Settings() override {
        std::string text;
        const bool has = sound::ReadSettings(kFile, &text);
        if (has == hadFile_ && text == text_) return;
        const SoundWord was = word_;
        const float wasLoud = volume_;
        const bool had = hadFile_;
        hadFile_ = has;
        text_ = text;
        const SoundWord w = word_ = has ? ParseSoundWord(text) : SoundWord{};
        volume_ = has ? w.volume : 0;
        g_made.store(w.made, std::memory_order_release);
        if (w.made != was.made) mixer_.Clear();
        if (!w.error.empty()) Log("reload sound: %ls: %s", kFile, w.error.c_str());
        if (volume_ == wasLoud && has == had && w.made == was.made && w.part == was.part) return;  // another part's word changed
        if (!has) Log("reload sound: off (%ls is gone)", kFile);
        else if (volume_ <= 0) Log("reload sound: SILENT (`sound off`): only the game's own sounds are heard");
        else if (w.made) Log("reload sound: the set made by the mod (`sound made`), volume %.2f", volume_);
        else Log("reload sound: the recorded set, volume %.2f%s%s", volume_, w.seen ? "" : " (no `sound` word in the file: the default)",
                 w.part ? "" : "; a part shut, or the rack home, is left to the game (`sound_part off`)");
    }
    bool On() const override { return volume_ > 0; }
    bool Audible() const override { return volume_ > 0; }

    // The recorded set is one file, read once; the other is made only when it is asked for.
    bool Lacks() const override { return word_.made && !madeAll_; }
    bool MakeOne() override {
        if (!word_.made) {
            sound::Recorded();
            return false;
        }
        if (next_ == 0) {
            began_ = GetTickCount64();
            next_ = kWeights * synth::kTakes;  // Event::None has none
        }
        const int e = next_ / (kWeights * synth::kTakes), w = next_ / synth::kTakes % kWeights, take = next_ % synth::kTakes;
        if (e < kEvents) {
            sound_[e][w][take] = synth::Render(static_cast<Event>(e), static_cast<Weight>(w), take);
            ++next_;
            return true;
        }
        size_t samples = 0;
        for (const auto& event : sound_) {
            for (const auto& weight : event) {
                for (const auto& one : weight) samples += one.size();
            }
        }
        Log("reload sound: %d sounds made in %llu ms, %.1f MB", (kEvents - 1) * kWeights * synth::kTakes,
            GetTickCount64() - began_, static_cast<double>(samples * sizeof(float)) / 1e6);
        madeAll_ = true;
        return false;
    }

    bool Step(const sound::Turn& t) override {
        g_on.store(true, std::memory_order_release);
        for (int side = 0; side < 2; ++side) {
            const sound::Where& w = *t.where;
            mixer_.Move(static_cast<Arm>(side), w.head && w.hand[side] ? sound::HearAt(sound::IntoHead(w.headPose, w.handPose[side].p))
                                                                      : sound::SideEars(side));
        }
        Ask a;
        while (g_ring.Take(&a)) {
            if (!t.output) continue;
            if (AgeOf(a, t.now) > kStaleMs) {
                if (!late_++) Log("reload sound: one was asked for more than %u ms too late: left out", kStaleMs);
                continue;
            }
            if (word_.made) {
                const Event e = MadeAs(a.event, a.by);
                mixer_.Play(sound_[static_cast<int>(e)][static_cast<int>(a.weight)][takes_.Next(e)], e, a.side, takes_.Rate());
                continue;
            }
            // One without a recording still ends the magnet's.
            static const sound::Pcm kNothing;
            const sound::Pack& pack = sound::Recorded();
            sound::Clip clip = ClipOf(a.event, a.by);
            if (!pack.Has(clip)) clip = InPlaceOf(clip);
            const bool heard = pack.Has(clip) && (word_.part || !Shuts(clip));
            mixer_.Play(heard ? pack.pcm[static_cast<int>(clip)][clips_.Next(clip, pack.takes[static_cast<int>(clip)])] : kNothing, a.event, a.side, clips_.Rate());
        }
        return mixer_.Busy();
    }

    void Render(float* add, int frames) override {
        while (frames > 0) {
            float own[2 * 256];
            const int n = std::min(frames, 256);
            mixer_.Render(own, n, volume_);
            for (int i = 0; i < 2 * n; ++i) add[i] += own[i];
            add += 2 * n;
            frames -= n;
        }
    }

    void Silence() override {
        if (volume_ <= 0) g_on.store(false, std::memory_order_release);
        mixer_.Clear();
    }

private:
    std::vector<float> sound_[kEvents][kWeights][synth::kTakes];
    int next_ = 0;
    bool madeAll_ = false;
    uint64_t began_ = 0;
    Mixer mixer_;
    Takes takes_;
    sound::ClipTakes clips_;
    SoundWord word_;
    float volume_ = 0;
    std::string text_;
    bool hadFile_ = false;
    uint32_t late_ = 0;
};
ReloadSource g_source;

}  // namespace

void Start() {
    if (g_started.exchange(true)) return;
    sound::Add(&g_source);
    sound::Start();
}

bool Recorded() { return !g_made.load(std::memory_order_acquire); }

void Play(const Sensed& s) {
    if (s.heard == Event::None || s.heard >= Event::Count || exiting::Quiet()) return;
    // The reload's own vibration for this event: the blade's hum in that hand waits.
    if (const float ms = std::max(EndOf(s.feel.magazine, s.weight), EndOf(s.feel.weapon, s.weight)); ms > 0) {
        for (int hand = 0; hand < 2; ++hand) sound::HoldHand(hand, static_cast<uint32_t>(ms));
    }
    if (!g_on.load(std::memory_order_acquire)) return;
    g_ring.Post({s.heard, s.side, s.weight, static_cast<uint32_t>(GetTickCount64()) & kAskMs, s.by});
    sound::Kick();
}

bool TryOutput(char* text, size_t size) { return sound::TryOutput(text, size); }

}  // namespace rv::reloadsound
