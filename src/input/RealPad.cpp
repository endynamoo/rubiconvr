#include "input/RealPad.h"

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "common/Exiting.h"
#include "common/Log.h"
#include "common/Switches.h"
#include "input/PadSnapshot.h"
#include "input/StickMap.h"
#include "input/StickReader.h"

namespace rv::realpad {
namespace {

struct Held {
    padmap::XPad pad;
    uint64_t tickMs = 0;  // 0: no pad
};
constexpr uint64_t kOldMs = 250;     // a read that hangs lets go of every button
constexpr DWORD kReadEveryMs = 4;    // 250 times a second
constexpr DWORD kLookEveryMs = 1000; // for a pad that is not there

padsnapshot::SeqSnapshot<Held> g_held;
std::atomic<switches::With> g_with{switches::With::Motion};
std::atomic<bool> g_running{false};
std::thread g_thread;

// The XInput pads. False: none there. All that are there play, laid over each other: headset software and drivers put pads of their own beside the player's,
// often in the first slot, where they lie still. An empty slot is slow to ask, so it is asked once a second.
class Pad {
public:
    explicit Pad(Reader read) : read_(read) {}
    bool Read(uint64_t now, padmap::XPad* out) {
        const bool look = !lookedAt_ || now - lookedAt_ >= kLookEveryMs;
        if (look) lookedAt_ = now;
        *out = {};
        bool any = false;
        for (unsigned i = 0; i < 4; ++i) {
            if (!there_[i] && !look) continue;
            padmap::XPad one;
            const bool answers = read_(i, &one);
            if (answers != there_[i]) Log(answers ? "pad: a gamepad in slot %u" : "pad: the gamepad in slot %u is gone", i);
            there_[i] = answers;
            if (!answers) continue;
            *out = any ? padmap::Merge(*out, one) : one;
            any = true;
        }
        return any;
    }
    void Forget() { *this = Pad(read_); }

private:
    Reader read_;
    bool there_[4] = {};
    uint64_t lookedAt_ = 0;
};

// The flight sticks. False: none there.
class Flight {
public:
    bool Read(const std::string& ini, uint64_t now, padmap::XPad* out) {
        bool again = ini != ini_;
        if (!reader_) reader_ = std::make_unique<sticks::Reader>();
        if (!lookedAt_ || now - lookedAt_ >= 1000) {
            lookedAt_ = now;
            again |= reader_->Look();
        }
        const std::vector<sticks::Device> devices = again ? reader_->Devices() : std::vector<sticks::Device>();
        if (again) {
            ini_ = ini;
            const sticks::Loaded l = sticks::Load(ini, devices);
            map_ = l.map;
            count_ = devices.size();
            std::string text;
            for (const sticks::Device& d : devices) {
                char one[140];
                std::snprintf(one, sizeof(one), "%s%04x-%04x-%d \"%s\", axes 0x%02X, %d button(s), %d hat(s)", text.empty() ? "" : "; ", d.id.vendor, d.id.product, d.id.nth, d.name.c_str(), d.axes, d.buttons, d.hats);
                text += one;
            }
            Log("pad: flight sticks: %zu device(s)%s%s", devices.size(), text.empty() ? "" : ": ", text.c_str());
            text.clear();
            for (int a = 0; a < sticks::kActs; ++a) text += std::string(a ? ", " : "") + sticks::kActWords[a] + " " + sticks::TextOf(map_[static_cast<size_t>(a)]);
            if (!devices.empty()) Log("pad: flight sticks: %s%s%s", text.c_str(), l.errors.empty() ? "" : "; NOT understood: ", l.errors.c_str());
        }
        if (!count_) return false;
        *out = sticks::ToPad(map_, reader_->Read());
        return true;
    }
    void Forget() {
        reader_.reset();
        lookedAt_ = 0;
        ini_.clear();
        count_ = 0;
    }

private:
    std::unique_ptr<sticks::Reader> reader_;
    sticks::Map map_{};
    std::string ini_;
    uint64_t lookedAt_ = 0;
    size_t count_ = 0;
};

void Main(Reader read) {
    using switches::With;
    const exiting::ThreadScope scope("pad");
    Pad pad(read);
    Flight flight;
    With was = With::Motion;
    bool saidNone = false;
    uint64_t askedAt = 0;
    std::shared_ptr<const std::string> ini;
    while (g_running.load(std::memory_order_relaxed) && !exiting::Leaving()) {
        const uint64_t now = GetTickCount64();
        if (!askedAt || now - askedAt >= 250) {
            askedAt = now;
            ini = switches::detail::Ini();
            const With with = switches::PlaysWith(*ini);
            if (with != was) {
                was = with;
                saidNone = false;
                g_held.Write(Held{});
                pad.Forget();
                flight.Forget();
                Log("pad: %s (launcher.ini motion.mode, motion.with)",
                    with == With::Motion ? "Motion mode: motion controls on" : with == With::Gamepad ? "HYBRID mode: a gamepad plays, you aim by looking, and the VR controllers are a gamepad too"
                    : with == With::Sticks ? "HYBRID mode: flight sticks play, you aim by looking, and the VR controllers are a gamepad too"
                                           : "HYBRID mode: keyboard and mouse play, you aim by looking, and the VR controllers are a gamepad too");
            }
            g_with.store(with, std::memory_order_relaxed);
        }
        if (was == With::Motion || was == With::Keyboard) {
            Sleep(250);
            continue;
        }
        Held h;
        if (!(was == With::Gamepad ? pad.Read(now, &h.pad) : flight.Read(*ini, now, &h.pad))) {
            g_held.Write(Held{});
            if (!saidNone) Log("pad: no %s yet: looking every second", was == With::Gamepad ? "gamepad" : "flight stick");
            saidNone = true;
            for (DWORD ms = 0; ms < kLookEveryMs && g_running.load(std::memory_order_relaxed) && !exiting::Leaving(); ms += 100) Sleep(100);
            continue;
        }
        h.tickMs = now;
        g_held.Write(h);
        Sleep(kReadEveryMs);
    }
    g_held.Write(Held{});
}

}  // namespace

void Start(Reader read) {
    if (!read || g_running.exchange(true)) return;
    g_thread = std::thread(Main, read);
}

void Stop() {
    if (!g_running.exchange(false)) return;
    if (g_thread.joinable()) g_thread.join();
}

switches::With Plays() { return g_with.load(std::memory_order_relaxed); }

padmap::XPad Now() {
    Held h;
    const uint64_t now = GetTickCount64();
    if (!Off() || !g_held.Read(h) || !h.tickMs || (now > h.tickMs && now - h.tickMs > kOldMs)) return {};
    return h.pad;
}

}  // namespace rv::realpad
