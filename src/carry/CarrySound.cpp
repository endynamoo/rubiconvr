// The holsters' sounds, the live part (carry/CarrySound.h): the switch file, the newest Carry, the log.
#include "carry/CarrySound.h"

#include <windows.h>

#include <atomic>

#if __has_include("carry/Carry.h")  // the hands' part (feat/holster-hands)
#include "carry/Carry.h"
#define RV_CARRY_HANDS 1
#else
#define RV_CARRY_HANDS 0
#endif
#include "carry/CarrySource.h"
#include "common/Log.h"
#include "sound/Player.h"

namespace rv::carrysound {
namespace {

using namespace rv::carry;

constexpr const wchar_t* kFile = L"rubiconvr_holsters.txt";

std::atomic<bool> g_started{false};

bool Newest(Carry* out) {
#if RV_CARRY_HANDS
    return Latest(out);
#else
    (void)out;
    return false;
#endif
}

// The player's thread only.
class CarrySource final : public sound::Source {
public:
    void Settings() override {
        std::string text;
        const bool has = sound::ReadSettings(kFile, &text);
        if (has == has_ && text == text_) return;
        const SoundConfig was = cfg_;
        const bool had = has_;
        has_ = has;
        text_ = text;
        std::string errors;
        cfg_ = has ? ParseSound(text, &errors) : SoundConfig{};
        if (!errors.empty()) Log("holster sound: %ls: %s", kFile, errors.c_str());
        if (!has) {
            Log("holster sound: off (%ls is gone)", kFile);
        } else if (!had || was.sound != cfg_.sound || was.made != cfg_.made || was.volume != cfg_.volume || was.near_ != cfg_.near_ || was.stow != cfg_.stow ||
                   was.draw != cfg_.draw || was.refused != cfg_.refused || was.haptics != cfg_.haptics) {
            Log("holster sound: %s, volume %.2f (near %.2f, stow %.2f, draw %.2f, refused %.2f), haptics %.2f%s", !cfg_.sound ? "off" : cfg_.made ? "the set made by the mod" : "the recorded set",
                cfg_.volume, cfg_.near_, cfg_.stow, cfg_.draw, cfg_.refused, cfg_.haptics,
                RV_CARRY_HANDS ? "" : "; this build has no holsters to listen to");
        }
    }
    bool On() const override { return has_ && RV_CARRY_HANDS; }
    bool Audible() const override { return On() && cfg_.sound && cfg_.volume > 0; }
    bool MakeOne() override {
        const bool more = voices_.MakeOne();
        if (!more) sound::Recorded();
        if (!more) Log("holster sound: its %d sounds are made", synth::kCues * synth::kTakes);
        return more;
    }
    bool Step(const sound::Turn& t) override {
        Carry c;
        const bool have = Newest(&c);
        const bool busy = voices_.Step(t, have ? &c : nullptr, cfg_, cfg_.made ? nullptr : &sound::Recorded());
        if (busy && !said_) {
            said_ = true;
            Log("holster sound: the first one plays");
        }
        return busy;
    }
    void Render(float* add, int frames) override { voices_.Render(add, frames, cfg_); }
    void Silence() override { voices_.Silence(); }
    uint32_t RestMs() const override { return voices_.Fresh() ? 10 : 100; }

private:
    CarryVoices voices_;
    SoundConfig cfg_;
    std::string text_;
    bool has_ = false, said_ = false;
};
CarrySource g_source;

}  // namespace

void Start() {
    if (g_started.exchange(true)) return;
    sound::Add(&g_source);
    sound::Start();
}

}  // namespace rv::carrysound
