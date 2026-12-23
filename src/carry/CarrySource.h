#pragma once
// The holsters' sounds as a source of the player, without Windows (carry/CarrySound.cpp gives it the file, the clock
// and the log). Stowed and drawn are recorded sounds out of the pack (sound/Pack.h); a hand near a holster and a holster that is
// refused are made (CarrySynth.h), and with `sound made` all of it is. Pure: carry_sound_selftest.
#include <iterator>
#include <string>
#include <string_view>

#include "carry/CarryFeel.h"
#include "carry/CarrySynth.h"
#include "carry/CarryWatch.h"
#include "sound/Mixer.h"
#include "sound/Pack.h"
#include "sound/Player.h"
#include "sound/Words.h"

namespace rv::carry {

struct SoundConfig {
    bool sound = true, made = false;
    float volume = 1, near_ = 1, stow = 1, draw = 1, refused = 1, haptics = 1;
};
inline SoundConfig ParseSound(std::string_view text, std::string* errors) {
    SoundConfig c;
    const sound::Word words[] = {{"volume", &c.volume, 2},         {"volume_near", &c.near_, 2}, {"volume_stow", &c.stow, 2},
                                 {"volume_draw", &c.draw, 2},      {"volume_refused", &c.refused, 2}, {"haptics", &c.haptics, 2}};
    *errors = sound::ReadWords(text, &c.sound, words, static_cast<int>(std::size(words)), &c.made);
    return c;
}

class CarryVoices {
public:
    // One more of its sounds; false: all are there.
    bool MakeOne() {
        if (made_ >= synth::kCues * synth::kTakes) return false;
        pcm_[made_ / synth::kTakes][made_ % synth::kTakes] = synth::Render(static_cast<synth::Cue>(made_ / synth::kTakes), made_ % synth::kTakes);
        return ++made_ < synth::kCues * synth::kTakes;
    }

    // `pack`: the recorded sounds, and what the hand feels goes with them; what it has not got is silent. None: the made set.
    bool Step(const sound::Turn& t, const Carry* c, const SoundConfig& cfg, const sound::Pack* pack = nullptr) {
        fresh_ = c && t.now - c->tickMs < 2000;
        for (int side = 0; side < kSides; ++side) {
            const sound::Where& w = *t.where;
            mixer_.Move(side, w.head && t.shoulders->Have() ? sound::HearAt(sound::IntoHead(w.headPose, t.shoulders->At(side))) : sound::SideEars(side));
            mixer_.Move(kSides + side, w.head && w.hand[side] ? sound::HearAt(sound::IntoHead(w.headPose, w.handPose[side].p)) : sound::SideEars(side));
        }
        if (!t.playing && playing_) mixer_.FadeAll(0.06f);  // the menu: what rings is let go
        playing_ = t.playing;
        const Heard h = watch_.Step(c, t.now, t.playing);
        if (h.endPull) mixer_.Fade(static_cast<int>(synth::Cue::Pull), 0.035f);
        for (int i = 0; i < h.count; ++i) {
            const Heard::One& o = h.one[i];
            const bool heard = t.output && cfg.sound;
            if (pack && o.cue != synth::Cue::Near && o.cue != synth::Cue::Refused) {
                // One recording for each, from its first touch to its last rattle: nothing for the weapon's way, nor for its arrival in
                // the hand. A draw is heard and felt as the weapon leaves its holster, at once.
                const sound::Clip clip = o.cue == synth::Cue::Seat ? sound::Clip::Stow : o.cue == synth::Cue::Release ? sound::Clip::Draw : sound::kNoClip;
                if (heard && pack->Has(clip)) {
                    mixer_.Play(pack->pcm[static_cast<int>(clip)][clips_.Next(clip, pack->takes[static_cast<int>(clip)])], o.side + (o.holster ? 0 : kSides),
                                static_cast<int>(o.cue), clips_.Rate(), sound::kPackVolume * Group(cfg, o.cue));
                }
                if (o.cue == synth::Cue::Release) t.hands->Start(o.hand, RecordedFeelOf(Event::Drawn), cfg.haptics, t.now);
            } else if (heard) {
                mixer_.Play(pcm_[static_cast<int>(o.cue)][takes_.Next(static_cast<int>(o.cue))], o.side + (o.holster ? 0 : kSides),
                            static_cast<int>(o.cue), takes_.Rate(), Group(cfg, o.cue));
            }
        }
        if (h.felt && !pack) t.hands->Start(h.hand, FeelOf(h.event), cfg.haptics, t.now);
        else if (h.felt && h.event != Event::Drawn) t.hands->Start(h.hand, RecordedFeelOf(h.event), cfg.haptics, t.now);
        return mixer_.Busy();
    }

    void Render(float* add, int frames, const SoundConfig& cfg) { bus_.Render(&mixer_, add, frames, cfg.sound ? cfg.volume : 0.0f); }
    void Silence() { mixer_.Clear(); }
    bool Fresh() const { return fresh_; }
    const sound::Mixer& Voices() const { return mixer_; }

private:
    static float Group(const SoundConfig& c, synth::Cue cue) {
        switch (cue) {
            case synth::Cue::Near: return c.near_;
            case synth::Cue::Pull:
            case synth::Cue::Seat: return c.stow;
            case synth::Cue::Release:
            case synth::Cue::Arrive: return c.draw;
            default: return c.refused;
        }
    }
    sound::Pcm pcm_[synth::kCues][synth::kTakes];
    int made_ = 0;
    CarryWatch watch_;
    sound::Mixer mixer_;
    sound::Bus bus_;
    sound::TakesOf<synth::kCues, synth::kTakes> takes_;
    sound::ClipTakes clips_;
    bool fresh_ = false, playing_ = false;
};

}  // namespace rv::carry
