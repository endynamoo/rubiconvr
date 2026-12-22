// The reload's sounds (reload/ReloadSound.h): one source of the mod's player (sound/Player.h has the thread and the
// output). The sounds and the mixing are pure (ReloadSynth.h, ReloadSoundLogic.h).
#include "reload/ReloadSound.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <string>
#include <vector>

#include "common/Exiting.h"
#include "common/Log.h"
#include "reload/ReloadSoundLogic.h"
#include "sound/Player.h"

namespace rv::reloadsound {
namespace {

using namespace rv::reload;

constexpr const wchar_t* kFile = L"rubiconvr_reload.txt";
constexpr uint32_t kStaleMs = 300;  // a sound this late would be a lie: left out

std::atomic<bool> g_started{false};
std::atomic<bool> g_on{false};  // the file is there, its volume is not 0 and the sounds are made
AskRing g_ring;

// The player's thread only.
class ReloadSource final : public sound::Source {
public:
    void Settings() override {
        std::string text;
        const bool has = sound::ReadSettings(kFile, &text);
        if (has == hadFile_ && text == text_) return;
        const float was = volume_;
        const bool had = hadFile_;
        hadFile_ = has;
        text_ = text;
        const SoundWord w = ParseSoundWord(text);
        volume_ = has ? w.volume : 0;
        if (!w.error.empty()) Log("reload sound: %ls: %s", kFile, w.error.c_str());
        if (volume_ == was && has == had) return;  // another part's word changed
        if (!has) Log("reload sound: off (%ls is gone)", kFile);
        else if (volume_ <= 0) Log("reload sound: off (%ls says sound 0)", kFile);
        else Log("reload sound: on, volume %.2f%s", volume_, w.seen ? "" : " (no `sound` word in the file: the default)");
    }
    bool On() const override { return volume_ > 0; }
    bool Audible() const override { return volume_ > 0; }

    bool MakeOne() override {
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
            const std::vector<float>& pcm = sound_[static_cast<int>(a.event)][static_cast<int>(a.weight)][takes_.Next(a.event)];
            mixer_.Play(pcm, a.event, a.side, takes_.Rate());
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
    uint64_t began_ = 0;
    Mixer mixer_;
    Takes takes_;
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

void Play(Event event, Arm side, const Ammo& weapon) {
    if (event == Event::None || event >= Event::Count || exiting::Quiet()) return;
    // The reload's own vibration for this event: the blade's hum in that hand waits.
    const Feel feel = FeelOf(event);
    const Weight weight = WeightOf(weapon);
    auto end = [&](const Pattern& p) {
        if (!p.count) return 0.0f;
        const Pulse last = Weighed(p.pulses[p.count - 1], weight);
        return last.atMs + last.ms;
    };
    if (const float ms = std::max(end(feel.magazine), end(feel.weapon)); ms > 0) {
        for (int hand = 0; hand < 2; ++hand) sound::HoldHand(hand, static_cast<uint32_t>(ms));
    }
    if (!g_on.load(std::memory_order_acquire)) return;
    g_ring.Post({event, side, weight, static_cast<uint32_t>(GetTickCount64()) & kAskMs});
    sound::Kick();
}

bool TryOutput(char* text, size_t size) { return sound::TryOutput(text, size); }

}  // namespace rv::reloadsound
