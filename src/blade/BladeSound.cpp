// The blade's sounds, the live part (blade/BladeSound.h): the switch file, the newest Blade, the log.
#include "blade/BladeSound.h"

#include <windows.h>

#include <algorithm>
#include <atomic>

#if __has_include("blade/Blade.h")  // the hand's part (feat/blade-hand)
#include "blade/Blade.h"
#include "blade/BladeFlow.h"
#include "blade/BladeHits.h"
#define RV_BLADE_HAND 1
#else
#define RV_BLADE_HAND 0
#endif
#include "blade/BladeSource.h"
#include "blade/Sword.h"
#include "common/Log.h"
#include "sound/Player.h"

namespace rv::bladesound {
namespace {

using namespace rv::blade;

// The sword's file or the blade's (blade/Sword.h); `name` says which.
bool ReadEither(std::string* text, const wchar_t** name) {
    std::string mine, blade;
    const bool haveSword = sound::ReadSettings(sword::kFile, &mine), haveBlade = sound::ReadSettings(L"rubiconvr_blade.txt", &blade);
    const bool has = sword::Effective(haveSword, mine, haveBlade, blade, text);
    *name = sword::LinesBefore(*text) ? sword::kFile : L"rubiconvr_blade.txt";
    return has;
}

std::atomic<bool> g_started{false};
std::atomic<uint32_t> g_refused{0};

bool Newest(Blade* out) {
#if RV_BLADE_HAND
    return Latest(out);
#else
    (void)out;
    return false;
#endif
}

// The player's thread only.
class BladeSource final : public sound::Source {
public:
    void Settings() override {
        std::string text;
        const wchar_t* kFile = nullptr;
        const bool has = ReadEither(&text, &kFile);
        if (has == has_ && text == text_) return;
        const SoundConfig was = cfg_;
        const bool had = has_;
        has_ = has;
        text_ = text;
        std::string errors;
        cfg_ = has ? ParseSound(sword::OwnText(text), &errors) : SoundConfig{};
        if (!errors.empty()) Log("blade sound: %ls: %s", kFile, errors.c_str());
        if (!has) {
            Log("blade sound: off (%ls is gone)", kFile);
        } else if (!had || was.sound != cfg_.sound || was.volume != cfg_.volume || was.hum != cfg_.hum || was.swing != cfg_.swing ||
                   was.hit != cfg_.hit || was.power != cfg_.power || was.haptics != cfg_.haptics || was.hapticsBoost != cfg_.hapticsBoost) {
            Log("blade sound: %s, volume %.2f (hum %.2f, swing %.2f, hit %.2f, power %.2f), haptics %.2f, in the assault boost %.2f%s", cfg_.sound ? "on" : "off",
                cfg_.volume, cfg_.hum, cfg_.swing, cfg_.hit, cfg_.power, cfg_.haptics, cfg_.hapticsBoost,
                RV_BLADE_HAND ? "" : "; this build has no blade to listen to");
        }
    }
    bool On() const override { return has_ && RV_BLADE_HAND; }
    bool Audible() const override { return On() && cfg_.sound && cfg_.volume > 0; }
    bool MakeOne() override {
        const bool more = voices_.MakeOne();
        if (!more) Log("blade sound: its %d sounds are made", synth::kCues * synth::kTakes);
        return more;
    }
    bool Step(const sound::Turn& t) override {
        Blade b;
        const bool have = Newest(&b);
        bool killed = false;
        float blow = 0;
#if RV_BLADE_HAND
        hits::Seen seen;
        const bool hit = have && hits::Latest(b.arm & 1, &seen) && t.now - seen.tickMs < 500;
        killed = hit && seen.killed;
        blow = hit && seen.contact ? std::max(seen.level, killed ? 0.5f : 0.0f) : 0.0f;
#endif
        const bool busy = voices_.Step(t, have ? &b : nullptr, g_refused.load(std::memory_order_acquire), cfg_, ride::Latest(static_cast<uint32_t>(t.now)), killed, blow);
        if (busy && !said_) {
            said_ = true;
            Log("blade sound: the first one plays (the %s hand)", ArmOf(b) == 0 ? "left" : "right");
        }
        return busy;
    }
    void Render(float* add, int frames) override { voices_.Render(add, frames, cfg_); }
    void Silence() override { voices_.Silence(); }
    uint32_t RestMs() const override { return voices_.Fresh() ? 10 : 100; }

private:
    BladeVoices voices_;
    SoundConfig cfg_;
    std::string text_;
    bool has_ = false, said_ = false;
};
BladeSource g_source;

}  // namespace

void Start() {
    if (g_started.exchange(true)) return;
    sound::Add(&g_source);
    sound::Start();
}

#if RV_BLADE_HAND
void Tell(blade::Event e, const blade::Blade&) {
    if (e == blade::Event::NoPower) g_refused.fetch_add(1, std::memory_order_acq_rel);
}
#endif

}  // namespace rv::bladesound
