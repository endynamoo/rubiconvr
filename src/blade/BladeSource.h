#pragma once
// The blade's sounds as a source of the player, without Windows (blade/BladeSound.cpp gives it the file, the clock and
// the log). Pure: carry_sound_selftest.
#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>

#include "blade/BladeFeel.h"
#include "blade/BladeSynth.h"
#include "blade/BladeVoice.h"
#include "blade/BladeWatch.h"
#include "sound/Mixer.h"
#include "sound/Player.h"
#include "sound/Words.h"

namespace rv::blade {

struct SoundConfig {
    bool sound = true;
    float volume = 1, hum = 1, swing = 1, hit = 1, power = 1, haptics = 1, hapticsBoost = 1;
};
inline SoundConfig ParseSound(std::string_view text, std::string* errors) {
    SoundConfig c;
    const sound::Word words[] = {{"volume", &c.volume, 2},         {"volume_hum", &c.hum, 2},     {"volume_swing", &c.swing, 2},
                                 {"volume_hit", &c.hit, 2},        {"volume_power", &c.power, 2}, {"haptics", &c.haptics, 2},
                                 {"haptics_boost", &c.hapticsBoost, 2}};
    *errors = sound::ReadWords(text, &c.sound, words, static_cast<int>(std::size(words)));
    return c;
}

// The arm slot it is in, once the hand's part says so (feat/blade-hand adds Blade::arm); else the left, the owner's.
template <class B>
int ArmOf(const B& b) {
    if constexpr (requires { b.arm; }) return b.arm & 1;
    else return 0;
}

class BladeVoices {
public:
    static constexpr float kGameMetres = 8.19f;  // the AC's metres in one of the player's
    static constexpr float kBeam = 9.0f / kGameMetres;

    bool MakeOne() {
        if (made_ == 0) BladeVoice::Waves();
        if (made_ >= synth::kCues * synth::kTakes) return false;
        pcm_[made_ / synth::kTakes][made_ % synth::kTakes] = synth::Render(static_cast<synth::Cue>(made_ / synth::kTakes), made_ % synth::kTakes);
        return ++made_ < synth::kCues * synth::kTakes;
    }

    // `ride`: what carries the AC (blade/BladeRide.h); `killed`: the newest hit was the enemy's last; `blow`: BladeWatch.h.
    bool Step(const sound::Turn& t, const Blade* b, uint32_t refused, const SoundConfig& cfg, const ride::Now& ride = {}, bool killed = false, float blow = 0) {
        fresh_ = b && t.now - b->tickMs < 2000;
        if (b) arm_ = ArmOf(*b);
        Heard h = watch_.Step(b, refused, t.now, t.playing, blow);
        // In something without a hit that counts: it fries, and the hand feels it saw (blade/BladeRide.h Grind).
        const float grind = t.playing && h.hum.lit > 0 ? ride.grind : 0.0f;
        h.hum.burn = std::max(h.hum.burn, 0.85f * grind);

        // Where the beam is: along the controller's ray, as long as it is out.
        const sound::Where& w = *t.where;
        sound::Ears hand = sound::SideEars(arm_), beam = hand;
        if (w.head && w.hand[arm_]) {
            const sound::Vec3 root = sound::IntoHead(w.headPose, w.handPose[arm_].p);
            const sound::Vec3 ahead = stereo::Rotate(w.handPose[arm_].q, {0, 0, -kBeam * std::max(0.1f, h.hum.lit)});
            const sound::Beam at = sound::HearBeam(root, sound::IntoHead(w.headPose, stereo::Add(w.handPose[arm_].p, ahead)));
            hand = sound::HearAt(root);
            beam = sound::EarsOf(at);
            h.hum.bend = sound::Bend(approach_.Step(at.metres, w.timeNs, t.dt));
        } else {
            approach_.Reset();
        }
        mixer_.Move(0, hand);
        mixer_.Move(1, beam);

        if (!t.playing && playing_) mixer_.FadeAll(0.06f);
        playing_ = t.playing;
        h.hum.hum = cfg.hum;
        h.hum.whoosh = cfg.swing;
        h.hum.cut = cfg.hit;
        voice_.Aim(h.hum, beam);
        const bool heard = t.output && cfg.sound;
        for (int i = 0; i < h.count; ++i) {
            const Heard::One& o = h.one[i];
            if (heard) {
                const bool out = o.cue == synth::Cue::Swing || o.cue == synth::Cue::Stab || o.cue == synth::Cue::Hit;  // out on the beam, or in the hand
                mixer_.Play(pcm_[static_cast<int>(o.cue)][takes_.Next(static_cast<int>(o.cue))], out ? 1 : 0, static_cast<int>(o.cue),
                            takes_.Rate() * o.rate, o.gain * Group(cfg, o.cue));
            }
            const bool hit = o.cue == synth::Cue::Hit;
            t.hands->Start(arm_, hit && killed ? reload::feel::Of(feel::kKill) : FeelOf(o.cue), cfg.haptics * o.gain, t.now);
            if (hit) t.hands->Start(arm_ ^ 1, reload::feel::Of(feel::kHitOther), cfg.haptics * o.gain, t.now);
        }
        t.hands->Hum(arm_, cfg.haptics * std::max(HumFeel(h.hum), GrindFeel(grind, t.now)));
        const bool boost = ride.boost && t.playing;
        const float carried = t.playing ? std::max(cfg.haptics * PullFeel(ride.pull), boost ? cfg.hapticsBoost * kBoostFeel : 0.0f) : 0.0f;
        for (int hand = 0; hand < 2; ++hand) {
            if (boost && !boost_) t.hands->Start(hand, reload::feel::Of(feel::kBoost), cfg.hapticsBoost, t.now);
            if (carried > 0) t.hands->Hum(hand, carried);
        }
        boost_ = boost;
        return heard && (mixer_.Busy() || voice_.Busy());
    }

    void Render(float* add, int frames, const SoundConfig& cfg) {
        while (frames > 0) {
            float own[2 * 256] = {};
            const int n = std::min(frames, 256);
            voice_.Render(own, n);
            bus_.Render(&mixer_, own, n, 1.0f);
            for (int i = 0; i < n; ++i) {
                volume_ += ((cfg.sound ? cfg.volume : 0.0f) - volume_) * 0.002f;
                add[2 * i] += own[2 * i] * volume_;
                add[2 * i + 1] += own[2 * i + 1] * volume_;
            }
            add += 2 * n;
            frames -= n;
        }
    }
    void Silence() {
        mixer_.Clear();
        voice_.Silence();
    }
    bool Fresh() const { return fresh_; }
    const sound::Mixer& Voices() const { return mixer_; }

private:
    static float Group(const SoundConfig& c, synth::Cue cue) {
        return cue == synth::Cue::Swing || cue == synth::Cue::Stab ? c.swing : cue == synth::Cue::Hit ? c.hit : c.power;
    }
    sound::Pcm pcm_[synth::kCues][synth::kTakes];
    int made_ = 0, arm_ = 0;
    BladeWatch watch_;
    BladeVoice voice_;
    Approach approach_;
    sound::Mixer mixer_;
    sound::Bus bus_;
    sound::TakesOf<synth::kCues, synth::kTakes> takes_;
    float volume_ = 1;
    bool fresh_ = false, playing_ = false, boost_ = false;
};

}  // namespace rv::blade
